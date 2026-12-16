# D2 build validation, the customer portable ZIP (Package) and the per-user installer (Installer). Requires Windows x64, PowerShell 7, MSVC, Qt 6.8.3.
# The workflow prepares the pinned SDK separately; no PEAK driver is installed.
[CmdletBinding()]
param(
    [Parameter(Mandatory)][string]$QtRoot,
    [string]$BuildRoot = 'build/d2-windows',
    [ValidateSet('All','Prepare','BuildApp','BuildTests','TestD2','TestD1','TestP1','SoakAfm','RepeatAfm','R2Live','Finalize','Package','Installer','CacheStats')]
    [string]$Stage = 'All',
    [switch]$Focused = ($env:BLUEV8_D2_FOCUSED_VALIDATION -eq 'true')
)
$ErrorActionPreference = 'Stop'
Set-StrictMode -Version Latest
if (-not $IsWindows -or -not [Environment]::Is64BitProcess) {
    throw 'D2 Windows validation requires a Windows x64 process; macOS cannot validate this stage.'
}
$repoRoot = (Resolve-Path (Join-Path $PSScriptRoot '../..')).Path
$buildPath = [IO.Path]::GetFullPath($BuildRoot, $repoRoot)
$logPath = Join-Path $buildPath 'logs'
$null = New-Item -ItemType Directory -Force $logPath
$qtPath = (Resolve-Path $QtRoot).Path
$env:PATH = (Join-Path $qtPath 'bin') + [IO.Path]::PathSeparator + $env:PATH
$env:QT_PLUGIN_PATH = Join-Path $qtPath 'plugins'
$env:QT_QPA_PLATFORM = 'offscreen'
# Pass the private channel credential only to the P1 AFM test.
$afmChannelToken = $env:AFM_CHANNEL_TOKEN
Remove-Item Env:AFM_CHANNEL_TOKEN -ErrorAction SilentlyContinue
$sdkPath = Join-Path $repoRoot 'build/pcan-sdk'
$sdkInclude = Join-Path $sdkPath 'Include'
$dllPath = Join-Path $sdkPath 'x64/PCANBasic.dll'
$appPath = Join-Path $buildPath 'app'
$fakePath = Join-Path $buildPath 'fake'
$d1Path = Join-Path $buildPath 'd1'
$p1Path = Join-Path $buildPath 'p1'
$parallel = [Environment]::ProcessorCount

function Invoke-Logged {
    param([string]$Name, [string]$Program, [string[]]$CommandArgs)
    [ordered]@{ name=$Name; program=$Program; args=$CommandArgs } | ConvertTo-Json -Compress |
        Add-Content -Encoding utf8 (Join-Path $logPath 'commands.jsonl')
    $started = [DateTime]::UtcNow
    $timer = [Diagnostics.Stopwatch]::StartNew()
    & $Program @CommandArgs > (Join-Path $logPath "$Name.log") 2>&1
    $commandExit = $LASTEXITCODE
    $timer.Stop()
    [ordered]@{ name=$Name; exit=$commandExit; started_utc=$started.ToString('o'); seconds=$timer.Elapsed.TotalSeconds } |
        ConvertTo-Json -Compress | Add-Content -Encoding utf8 (Join-Path $logPath 'exits.jsonl')
    Write-Output ("{0}: exit {1}, {2:N2}s" -f $Name,$commandExit,$timer.Elapsed.TotalSeconds)
    if ($commandExit -ne 0) {
        Get-Content (Join-Path $logPath "$Name.log") -Tail 80 | Write-Output
        throw "$Name failed with exit $commandExit; original log retained"
    }
}
function Test-PackageStart {
    # Starts SavvyCAN.exe from $Dir with a minimal environment (no Qt/MSVC on PATH) and checks that it stays up
    # for 15 s and loads Qt and the MSVC runtime from $Dir only. Returns the evidence; .ok is the verdict.
    param([string]$Dir)
    $dir = $Dir
    $psi = [Diagnostics.ProcessStartInfo]::new((Join-Path $dir 'SavvyCAN.exe'))
    $psi.UseShellExecute = $false
    $psi.WorkingDirectory = $dir
    $keep = @('SystemRoot','windir','SystemDrive','TEMP','TMP','USERPROFILE','APPDATA','LOCALAPPDATA','ProgramData',
              'USERNAME','USERDOMAIN','COMPUTERNAME','HOMEDRIVE','HOMEPATH','PROCESSOR_ARCHITECTURE','NUMBER_OF_PROCESSORS','OS')
    $psi.Environment.Clear()
    foreach ($k in $keep) { $v = [Environment]::GetEnvironmentVariable($k); if ($v) { $psi.Environment[$k] = $v } }
    $psi.Environment['PATH'] = "$env:SystemRoot\System32;$env:SystemRoot"
    $proc = [Diagnostics.Process]::Start($psi)
    $alive = -not $proc.WaitForExit(15000)
    $result = [ordered]@{ alive_after_15s = $alive }
    try {
        if ($alive) {
            $proc.Refresh()
            $mods = @($proc.Modules | ForEach-Object { $_.FileName })
            $inPkg = { param($leaf) @($mods | Where-Object { (Split-Path $_ -Leaf) -ieq $leaf -and $_.StartsWith($dir, 'OrdinalIgnoreCase') }).Count -gt 0 }
            $result.window_title = $proc.MainWindowTitle
            $result.qwindows_from_package = & $inPkg 'qwindows.dll'
            $result.qt6core_from_package = & $inPkg 'Qt6Core.dll'
            $result.vcruntime_from_package = & $inPkg 'vcruntime140.dll'
            $result.modules_from_qt_install = @($mods | Where-Object { $_.StartsWith($qtPath, 'OrdinalIgnoreCase') })
            $result.modules = $mods
        } else { $result.exit_code = $proc.ExitCode }
    } finally {
        if (-not $proc.HasExited) { $proc.Kill(); $null = $proc.WaitForExit(10000) }
    }
    $result.ok = [bool]($alive -and $result.Contains('qwindows_from_package') -and $result.qwindows_from_package -and
        $result.qt6core_from_package -and $result.vcruntime_from_package -and $result.modules_from_qt_install.Count -eq 0)
    return $result
}
function Get-BuildVersion {
    # Issue #22 7780720498: "V242.244", SavvyCAN's VERSION and the CI run number; the same as BlueV8Build::label().
    $base = [regex]::Match((Get-Content -Raw (Join-Path $repoRoot 'config.h')), '#define\s+VERSION\s+(\d+)').Groups[1].Value
    if (-not $base) { throw 'VERSION not found in config.h' }
    $number = if ($env:GITHUB_RUN_NUMBER) { $env:GITHUB_RUN_NUMBER } else { 'local' }
    return "V$base.$number"
}
function Save-NinjaTiming {
    param([string]$Name, [string]$TestPath)
    # Diagnostic only. Work intervals overlap; their sum is not build wall time.
    try {
        $source = Join-Path $TestPath '.ninja_log'
        Copy-Item $source (Join-Path $logPath "$Name-ninja.log")
        $lines = @(Get-Content $source)
        # Both versions store five tab-separated fields with start/end milliseconds.
        # Treat mtime and command hashes as opaque; only use the hash to deduplicate.
        if ($lines[0] -notin @('# ninja log v5', '# ninja log v7')) { throw 'Unsupported Ninja log format' }
        $commands = @{}
        foreach ($line in $lines | Select-Object -Skip 1) {
            $fields = $line -split "`t"
            if ($fields.Count -ne 5) { throw 'Malformed Ninja log entry' }
            $key = "$($fields[0]):$($fields[1]):$($fields[4])"
            if ($commands.ContainsKey($key)) { continue } # Multi-output commands run once.
            $kind = if ($fields[3] -match '\.obj$') { 'compile' }
                elseif ($fields[3] -match '\.exe$') { 'link' }
                elseif ($fields[3] -match '_autogen[/\\]') { 'qt-autogen' }
                else { 'generate-or-other' }
            $commands[$key] = [pscustomobject]@{
                kind = $kind
                output = $fields[3]
                started_ms = [long]$fields[0]
                finished_ms = [long]$fields[1]
                seconds = ([long]$fields[1] - [long]$fields[0]) / 1000.0
            }
        }
        $entries = @($commands.Values)
        if ($entries.Count -eq 0) { throw 'No Ninja timing entries' }
        [ordered]@{
            scope = 'Ninja command intervals; concurrent work sums are not wall time; compile includes cache lookup'
            command_count = $entries.Count
            command_span_seconds = (($entries | Measure-Object finished_ms -Maximum).Maximum -
                ($entries | Measure-Object started_ms -Minimum).Minimum) / 1000.0
            groups = @($entries | Group-Object kind | Sort-Object Name | ForEach-Object {
                [ordered]@{ kind=$_.Name; commands=$_.Count
                    work_seconds=($_.Group | Measure-Object seconds -Sum).Sum
                    longest_command_seconds=($_.Group | Measure-Object seconds -Maximum).Maximum }
            })
            longest_commands = @($entries | Sort-Object seconds -Descending | Select-Object -First 8)
        } | ConvertTo-Json -Depth 5 | Set-Content -Encoding utf8 (Join-Path $logPath "$Name-ninja-timing.json")
    } catch { Write-Warning "Ninja timing unavailable for $Name : $_" }
}
function Invoke-QtTest {
    param([string]$Name, [string]$TestPath, [string[]]$RequiredPass, [string]$TestRegex = '', [string]$QtPrefix = 'qt-test')
    $ctestFailure = $null
    try {
        $testArgs = @('--test-dir',$TestPath,'-C','Release','--output-on-failure',
            '--output-junit',(Join-Path $logPath "$Name-junit.xml"))
        if ($TestRegex) { $testArgs += @('-R',$TestRegex) }
        Invoke-Logged "test-$Name" 'ctest' $testArgs
    } catch { $ctestFailure = $_ }
    foreach ($extension in @('txt','xml')) {
        $source = Join-Path $TestPath "$QtPrefix.$extension"
        if (Test-Path $source) { Copy-Item $source (Join-Path $logPath "$Name-qt.$extension") }
    }
    # Keep complete Qt output in the artifact; surface only failure context here.
    $textFile = Join-Path $logPath "$Name-qt.txt"
    if ($ctestFailure -and (Test-Path $textFile)) {
        Select-String -Path $textFile -Pattern 'FAIL!|QFATAL|SKIP' -Context 2,6 | Write-Output
    }
    # Measured load figures (issue #4 AFM-LOAD lines) are shown whether or not the run passed.
    if (Test-Path $textFile) {
        $measured = @(Select-String -Path $textFile -Pattern 'AFM-LOAD' | ForEach-Object { $_.Line.Trim() })
        $measured | Write-Output
        if ($measured.Count -and $env:GITHUB_STEP_SUMMARY) {
            (($measured -join "`n") + "`n") | Add-Content -Encoding utf8 $env:GITHUB_STEP_SUMMARY
        }
    }
    $summaryArgs = @('tools/ci/qt_test_results.py',(Join-Path $logPath "$Name-qt.xml"),'--quiet',
        '--json-output',(Join-Path $logPath "$Name-qt-summary.json"))
    foreach ($caseName in $RequiredPass) { $summaryArgs += @('--required-pass',$caseName) }
    $summaryFailure = $null
    try { Invoke-Logged "summarize-$Name-qt" 'python' $summaryArgs }
    catch { $summaryFailure = $_ }
    if (-not $summaryFailure) {
        Get-Content (Join-Path $logPath "summarize-$Name-qt.log") | Write-Output
        if ($env:GITHUB_STEP_SUMMARY) {
            $summary = Get-Content -Raw (Join-Path $logPath "$Name-qt-summary.json") | ConvertFrom-Json
            "QtTest $Name : $($summary.counts.PASS) PASS / $($summary.counts.FAIL) FAIL / $($summary.counts.SKIP) SKIP`n" |
                Add-Content -Encoding utf8 $env:GITHUB_STEP_SUMMARY
        }
    }
    if ($ctestFailure) { throw $ctestFailure }
    if ($summaryFailure) { throw $summaryFailure }
}
function Save-CacheStats {
    # Cache observability must never replace or hide a failed build/test result.
    if (-not (Get-Command sccache -ErrorAction SilentlyContinue)) {
        Write-Warning 'sccache unavailable; compiler ran without launcher'
        return
    }
    try {
        Invoke-Logged 'sccache-stats-json' 'sccache' @('--show-stats','--stats-format','json')
        Invoke-Logged 'sccache-stats' 'sccache' @('--show-stats')
        Get-Content (Join-Path $logPath 'sccache-stats.log') | Write-Output
        if ($env:GITHUB_STEP_SUMMARY) {
            Get-Content (Join-Path $logPath 'sccache-stats.log') | Add-Content -Encoding utf8 $env:GITHUB_STEP_SUMMARY
        }
    } catch { Write-Warning "sccache statistics unavailable: $_" }
}
Push-Location $repoRoot
try {
    if ($Stage -eq 'CacheStats') { Save-CacheStats; exit 0 }
    if ($Stage -in @('All','Prepare')) {
        $lock = Get-Content -Raw (Join-Path $PSScriptRoot 'pcan-sdk-lock.json') | ConvertFrom-Json
        foreach ($entry in $lock.files.PSObject.Properties) {
            $path = Join-Path $sdkPath $entry.Name
            if ((Get-FileHash -Algorithm SHA256 $path).Hash.ToLowerInvariant() -ne $entry.Value) {
                throw "Prepared SDK file does not match lock: $($entry.Name)"
            }
        }
        if ($env:VSCMD_ARG_TGT_ARCH -ne 'x64') { throw 'Initialize the MSVC x64 developer environment first' }
        [ordered]@{
            utc = [DateTime]::UtcNow.ToString('o')
            powershell = $PSVersionTable.PSVersion.ToString()
            os = [Runtime.InteropServices.RuntimeInformation]::OSDescription
            processArchitecture = [Runtime.InteropServices.RuntimeInformation]::ProcessArchitecture.ToString()
            cpu_count = $parallel
            generator = 'Ninja Multi-Config'
            configuration = 'Release'
            msvc_tools_version = $env:VCToolsVersion
            runner_name = $env:RUNNER_NAME
            runner_image = $env:ImageVersion
        } | ConvertTo-Json | Set-Content -Encoding utf8 (Join-Path $logPath 'host.json')
        Copy-Item (Join-Path $sdkPath 'sdk-inputs.json') (Join-Path $logPath 'sdk-inputs.json')
        $signature = Get-AuthenticodeSignature $dllPath
        [ordered]@{
            status = $signature.Status.ToString()
            message = $signature.StatusMessage
            scope = 'observed Windows trust result; not redistribution approval'
        } | ConvertTo-Json | Set-Content -Encoding utf8 (Join-Path $logPath 'dll-signature.json')
        Invoke-Logged 'source-commit' 'git' @('rev-parse','HEAD')
        Invoke-Logged 'qt-version' (Join-Path $qtPath 'bin/qmake.exe') @('-query','QT_VERSION')
        Invoke-Logged 'cmake-version' 'cmake' @('--version')
        Invoke-Logged 'ctest-version' 'ctest' @('--version')
        Invoke-Logged 'ninja-version' 'ninja' @('--version')
        Invoke-Logged 'python-version' 'python' @('--version')
        $env:BLUEV8_SCCACHE_READY = 'false'
        if (Get-Command sccache -ErrorAction SilentlyContinue) {
            try {
                Invoke-Logged 'sccache-version' 'sccache' @('--version')
                if ((Get-Content -Raw (Join-Path $logPath 'sccache-version.log')).Trim() -ne 'sccache 0.16.0') {
                    throw 'Unexpected sccache version'
                }
                Invoke-Logged 'sccache-start' 'sccache' @('--start-server')
                Invoke-Logged 'sccache-zero-stats' 'sccache' @('--zero-stats')
                $env:BLUEV8_SCCACHE_READY = 'true'
            } catch { Write-Warning "Cache setup failed; using the normal compiler: $_" }
        }
        if ($env:GITHUB_ENV) { "BLUEV8_SCCACHE_READY=$env:BLUEV8_SCCACHE_READY" | Add-Content -Encoding utf8 $env:GITHUB_ENV }
        Write-Output "MSVC x64 Release; Ninja Multi-Config; parallel=$parallel; sccache=$env:BLUEV8_SCCACHE_READY"
    }
    $commonArgs = @('-G','Ninja Multi-Config',"-DCMAKE_PREFIX_PATH=$qtPath",'-DCMAKE_CONFIGURATION_TYPES=Release',
        '-DCMAKE_C_COMPILER=cl','-DCMAKE_CXX_COMPILER=cl')
    if ($env:BLUEV8_SCCACHE_READY -eq 'true') {
        $commonArgs += @('-DCMAKE_C_COMPILER_LAUNCHER=sccache','-DCMAKE_CXX_COMPILER_LAUNCHER=sccache')
    }
    function Assert-PcanCompileDefinitions {
        param([string]$BuildPath, [string]$Target, [bool]$TestHooks)
        $rules = Get-Content (Join-Path $BuildPath 'CMakeFiles/impl-Release.ninja')
        $inside = $false; $matched = 0
        foreach ($line in $rules) {
            $rule = $line.Replace('\','/')
            if ($rule -match '^build ') {
                $inside = $rule -match ('^build CMakeFiles/' + [regex]::Escape($Target) + '\.dir/Release/.*connections/pcan(basicconnection|diagnostics)\.cpp\.obj:')
            }
            if ($inside -and $line -match '^  DEFINES =') {
                if ($line -notmatch '(?:^|\s)-DBLUEV8_NATIVE_PCAN(?:\s|$)') { throw "$Target lacks native PCAN definition" }
                $hooks = $line -match '(?:^|\s)-DBLUEV8_PCAN_TEST_HOOKS(?:\s|$)'
                if ($hooks -ne $TestHooks) { throw "$Target PCAN test hook definition mismatch" }
                "$Target $line" | Add-Content -Encoding utf8 (Join-Path $logPath 'pcan-compile-definitions.txt')
                ++$matched
            }
        }
        if ($matched -ne 2) {
            $rules | Select-String -Pattern 'pcanbasicconnection|pcandiagnostics' | Write-Output
            throw "$Target PCAN implementation compile rules missing: $matched"
        }
        Write-Output "$Target PCAN compile definitions verified; test hooks=$TestHooks"
    }
    # Release keeps CMake's /O2 /Ob2 /DNDEBUG /MD defaults, with no /Zi or shared compile PDB.
    # Do not change production CMake policies or the Debug/RelWithDebInfo configurations.
    if ($Stage -in @('All','BuildApp')) {
        # #21: fork-build.yml makes this file (encrypted default credentials).
        $credentialArgs = @(if ($env:BLUEV8_SEALED_CREDENTIALS_FILE) { "-DBLUEV8_SEALED_CREDENTIALS_FILE=$env:BLUEV8_SEALED_CREDENTIALS_FILE" })
        Invoke-Logged 'configure-app' 'cmake' (@('-S','.','-B',$appPath) + $commonArgs + @(
            '-DBLUEV8_NATIVE_PCAN=ON',"-DPCAN_BASIC_INCLUDE_DIR=$sdkInclude",'-DUSE_LIBUSB=OFF') + $credentialArgs)
        Invoke-Logged 'build-app' 'cmake' @('--build',$appPath,'--config','Release','--parallel',"$parallel")
        Save-NinjaTiming 'app' $appPath
        Copy-Item (Join-Path $appPath 'CMakeFiles/impl-Release.ninja') (Join-Path $logPath 'app-Release.ninja')
        Assert-PcanCompileDefinitions $appPath 'SavvyCAN' $false
        Copy-Item $dllPath (Join-Path $appPath 'Release/PCANBasic.dll')
        Copy-Item (Join-Path $appPath 'CMakeCache.txt') (Join-Path $logPath 'app-CMakeCache.txt')
        [ordered]@{
            cmake = @(Get-Content (Join-Path $appPath 'CMakeCache.txt') | Where-Object {
                $_ -match '^CMAKE_(CXX_COMPILER|CXX_FLAGS|CXX_FLAGS_RELEASE|CXX_COMPILER_LAUNCHER|GENERATOR|CONFIGURATION_TYPES):'
            })
            ninja_compile = @(Get-Content (Join-Path $appPath 'CMakeFiles/impl-Release.ninja') | Where-Object {
                $_ -match '^  (FLAGS|DEFINES) ='
            } | Sort-Object -Unique)
        } | ConvertTo-Json -Depth 4 | Set-Content -Encoding utf8 (Join-Path $logPath 'compiler-settings.json')
    }
    if ($Stage -in @('All','BuildTests')) {
        Invoke-Logged 'configure-fake' 'cmake' (@('-S','unit_tests/d2','-B',$fakePath) + $commonArgs + @(
            "-DPCAN_BASIC_INCLUDE_DIR=$sdkInclude"))
        Invoke-Logged 'build-fake' 'cmake' @('--build',$fakePath,'--config','Release','--parallel',"$parallel")
        Save-NinjaTiming 'fake' $fakePath
        Assert-PcanCompileDefinitions $fakePath 'bluev8_d2_fake' $true
        if (-not $Focused) {
        Invoke-Logged 'configure-d1' 'cmake' (@('-S','unit_tests/d1','-B',$d1Path) + $commonArgs)
        Invoke-Logged 'build-d1' 'cmake' @('--build',$d1Path,'--config','Release','--parallel',"$parallel")
        Save-NinjaTiming 'd1' $d1Path
        }
        Invoke-Logged 'configure-p1' 'cmake' (@('-S','.','-B',$p1Path) + $commonArgs + @(
            '-DBLUEV8_NATIVE_PCAN=ON',"-DPCAN_BASIC_INCLUDE_DIR=$sdkInclude",'-DUSE_LIBUSB=OFF',
            '-DBLUEV8_P1_TESTS=ON','-DBLUEV8_P1_SANITIZERS=OFF','-DBLUEV8_PCAN_ISOLATION_TESTS=ON'))
        $p1Targets = if ($Focused) { @('bluev8_p1_logging','bluev8_p1_isolation','bluev8_p1_afm','bluev8_p1_afm_isolation') }
            else { @('bluev8_p1_protocol','bluev8_p1_network','bluev8_p1_ui','bluev8_p1_logging','bluev8_p1_isolation',
                'bluev8_p1_afm','bluev8_p1_afm_isolation') }
        Invoke-Logged 'build-p1' 'cmake' (@('--build',$p1Path,'--config','Release','--target') +
            $p1Targets + @('--parallel',"$parallel"))
        Save-NinjaTiming 'p1' $p1Path
        Assert-PcanCompileDefinitions $p1Path 'bluev8_p1_core' $true
        # Native DLL constructor/export smoke only; no CAN start/connect.
        Copy-Item $dllPath (Join-Path $fakePath 'Release/PCANBasic.dll')
    }
    $env:BLUEV8_PCAN_DLL_SMOKE = '1'
    if ($Stage -in @('All','TestD2')) { Invoke-QtTest 'fake' $fakePath @('windowsReceiveEvent','windowsNativeDllLoader','asyncStopSlowDiagnostics','asyncStopBlocksOwnershipActions','fatalReleaseBeforeDiagnostics','traceRetryWhileReleaseUnknown','stopTraceConfirmation(set-sync)',
        'stopTraceConfirmation(get-queued)','stopTraceConfirmation(on-queued)','guiLifecycleBlocked(remove-read)',
        'guiLifecycleBlocked(reset-uninit)','guiLifecycleBlocked(destructor-read)','guiLifecycleSlowDiagnostics',
        'guiBlockedReaderBackpressure(1s)','guiBlockedReaderBackpressure(5s)',
        'traceStorageBarrier(Stop)','traceStorageBarrier(fatal-drain)','traceStorageFinalMetadata(normal)',
        'traceStorageFinalMetadata(query-failure)','traceStorageStopDuringQuery','traceStorageSlowQueryCooldown','storageContextForErrorRecord','captureFailureRecordsStorageContext',
        'traceStorageEmptyVolumeDoesNotProveGrowth','traceStorageLockedVolumeIsQueryFailure',
        'traceReadySnapshotAndRecordingInterval','stopRequestRecordedWhileWorkerBlocked',
        'traceRetryPersistsFinalEvidence','diagnosticsFinalRefreshFailureRetainsOriginal','failedStartDoesNotReportPreviousSession',
        'acceptanceVolumeValid','acceptanceVolumeProblems','acceptanceHeaderProblemNamesTheCause(empty)','acceptanceHeaderProblemNamesTheCause(version)','acceptanceSessionReport','acceptancePanelAfterStop',
        'sessionZipPackAndVerify','sessionZipFailuresKeepOriginals','traceSegmentSizeIsASetting','captureStateReceivedCount','captureStateFrameStats',
        'sendEchoConfirmsFrames','sentFramesAreForDisplayOnly','ackErrorsStopSendSession',
        'acceptanceMissingFieldsNotPass','acceptanceVolumePeakExample','preflightCaptureFolderFixedForSession',
        'sessionZipAcceptanceLink','sessionZipFinalOnly','acceptancePanelZipOwnership',
        'captureSessionsRestoreAfterRestart','captureSessionsUploadChain','captureSessionsUploadAsksForThePassword','captureSessionsRecheckAfterFail',
        'captureSessionsRepackPartial','captureSessionsResumeUpload','captureSessionsLogsDroppedZip','captureSessionsStaleResumeKept','captureSessionsResumeAfterCaptureChecks','captureSessionsUploadedOnlyAfterVerify','captureSessionsUploadSelected','captureSessionsUploadSelectedAfterFailure','captureSessionsUploadSelectedAndCapture','captureSessionsWindow','batteryNoticeBlocksNothing','captureSessionsDelete','captureSessionsLeaveFolderZip',
        'systemLoadUnknownIsNeverSafe','systemLoadSamplerMapsCaptureDisk','systemLoadSingleSamplerAndFolderChange','systemLoadOnOffSyntheticCapture',
        'shutdownFileFailureStillRequiresSafeOwnership(release-unknown)',
        'shutdownFileFailureStillRequiresSafeOwnership(diagnostics-blocked)',
        'finalDrainReleasePublishedBeforeStopRequest','applicationCheckKeepsEarlierSdkError',
        'startFailures(trace_location_unterminated)','startFailures(trace_location_full)',
        'healthSummaryStorageUnknownNotPartial','traceStorageLongPathProbe(drive)',
        'liveInputSession','liveInputSessionFault(busoff-read)','liveInputSessionFault(busoff-status)',
        'liveInputSessionFault(read-error)','liveInputRefusesTraceAlreadyOn','captureWithJsInput',
        'liveInputSinkIndependentOfDisplay',
        'sendRecordsAppendedToJsonl','sendSettingsRangesAndPersistence','sendQueueAndRateBounds','sendRateLimit','sendUnknownGoesOnWhenStopOff','sendWritesPacedAfterBacklog','sendBacklogPacedOnTheBus','sendRefusedWithoutSession','sendThroughActiveSession',
        'sendRetriesOnlyWhenNotTaken','sendRetryLimitAndHardErrors(qxmtfull-exhausted)','sendRetryLimitAndHardErrors(no-retries)',
        'sendRetryLimitAndHardErrors(busoff-not-retried)','sendRetryLimitAndHardErrors(unknown-status-not-retried)',
        'sendUnknownIsNeverResent(late-accepted)','sendUnknownIsNeverResent(late-not-taken)','sendUnknownIsNeverResent(late-error)',
        'sendStopDuringRetryBackoff','sendSessionWindowModesAndUnknownStop',
        'sendDiagnosticAnswersBypassDisplay','sendDeliveryIsBounded','sendTicketsCarryFinalState','sendDequeuedTicketSettledOnce',
        'obd2ReplyTimeoutStartsWhenDriverTakesRequest','obd2RequestAnswerLoopThroughSession',
        'diagnosticsLogBoundedAndFinal','acceptanceSendSessionRecords','diagnosticsRecordedBySendSession','sendSessionRecordsWithoutActiveTick',
        'diagnosticsAnswerAttribution','isotpLateAnswerOfReplacedRequest','isotpResponseWindowFromDriverResult',
        'isotpFlowControlWaitTimeoutAndAbort','isotpMultiFrameWindowsAndFlowControl','isotpFlowControlOwnerAndSession','isotpEchoOrderAndFlowOwnership','diagnosticsRedaction','diagnosticsRecordStuckDiskBoundedClose',
        'sessionFolderNames','sessionFolderNameTaken','sessionFolderRenameFailureKeepsName','sendSessionFolderWaitsForItsRecords','sessionFolderFinalSaveFailedKeepsName',
        'captureSessionsListOldAndNewNames','diagnosticsRecoveryStartName') '^bluev8_d2_fake$'
        # Issue #2 R2 upload against the in-process fake S3 (no internet, no real credentials).
        Invoke-QtTest 'r2' $fakePath @('sigv4AwsExamples','builtInCredentialsPrecedence','sealedCredentialsUnlock','unlockDialog','settingsKeysAndCredentialStore','uploadRecordSaveRetriesWhileOpen','singlePutThenAlreadyUploaded',
            'existingDifferentObjectIsNotOverwritten','multipartParallelBoundedMemory','cancelRestartResumesOnlyMissingParts',
            'transientFailuresAreRetried','retriesExhaustedKeepState','rejectedCredentialsStopThenResume',
            'completionAnswerLostAndUploadLost','multipartCompletionNeverOverwrites','repeatedStartWhileBusyIsIgnored','connectionTestTouchesOnlyItsOwnObject',
            'downloadCheckAndAbandon','missingCredentialsAndChangedFile','settingsDialogSaveTestClear',
            'uploadDialogUploadVerifyCancelDiscard','uploadPausesForCaptureOneAtATime','uploadThreadRetiresAndConnectionTestIsAdmitted','sameSizeChangeIsNeverUploaded','redirectIsNotFollowed') '^bluev8_d2_r2$' 'r2-qt' }
    if (-not $Focused -and $Stage -in @('All','TestD1')) { Invoke-QtTest 'd1' $d1Path @('queueSpsc') }
    if ($Stage -in @('All','TestP1')) {
        $p1Cases = if ($Focused) { @('logging','isolation','afm','afm_isolation') }
            else { @('protocol','network','ui','logging','isolation','afm','afm_isolation') }
        foreach ($case in $p1Cases) {
            $required = if ($case -eq 'isolation') { @('csvFailureKeepsPcanCapture(row)',
                'csvFailureKeepsPcanCapture(filtered-row)','csvFailureKeepsPcanCapture(flush)',
                'csvFailureKeepsPcanCapture(header)','captureControlsStartStopAndScenario','captureRefusedStartShowsPreviousSessionAsPrevious','captureNonFatalFailureHeadline','captureErrorSlotNeverBlocksEmitter',
                'captureControlFailures(initialize)','captureControlFailures(trace-enable)',
                'captureControlFailures(release)','captureControlFailures(filename-conflict)',
                'captureAsyncStopBlockedSdk(Read)','captureAsyncStopBlockedSdk(Uninitialize)',
                'captureExitUsesAsyncRetirement(Read)','captureExitUsesAsyncRetirement(Uninitialize)','captureExitFailureRetainsOwner',
                'captureCloseCancellation(DBC-No)','captureCloseCancellation(CSV-flush)','captureClosePreflightRunsOnce',
                'captureCloseRevalidatesDBC(new-edit)','captureCloseRevalidatesDBC(approved-then-edited)',
                'captureCloseReopenedCSV','captureCloseCSVFailureAcknowledgement',
                'captureCloseCompletionRace(Start)','captureCloseCompletionRace(Stop)','captureCloseCompletionRace(Retirement)',
                'captureSettingsRemainResponsive(blocked-Read)','captureSettingsRemainResponsive(blocked-restart)',
                'captureRemovalRestoresDisplayToggle','captureBusyCountsEveryConnection','systemLoadFollowsRootChangedAfterStop','captureStopDuringContinuousInput',
                'captureExitWithIncompleteTraceFiles(missing)','captureExitWithIncompleteTraceFiles(empty)',
                'captureExitWithIncompleteTraceFiles(collision)') } elseif ($case -eq 'logging') { @(
                'stopNotesDialogFollowsCaptureSetting',
                'signalBitfieldDirtyRevision(integer-clean)','signalBitfieldDirtyRevision(integer-dirty)',
                'signalBitfieldDirtyRevision(single-clamped)','signalBitfieldDirtyRevision(double-clamped)',
                'signalEmptyUndoPreservesDirty','multipleCSVFailuresAcknowledgement(no-new-failure)',
                'multipleCSVFailuresAcknowledgement(new-C-during-confirmation)',
                'multipleCSVFailuresAcknowledgement(same-file-during-confirmation)') } elseif ($case -eq 'afm') { @(
                'builtInKeysDuringRotation','configuredSigningKeyReplacesBuiltIns','upstreamToolsKept','updateDuringRunAppliesNextStart','captureAsksWithoutVerifiedLogic','updateAgainDropsStaleAnswer','logicDownloadTimesOut','logicDownloadDeadlineWhileAnswering','logicInMemoryOnly','updateAsksForThePassword','ed25519Rfc8032Vectors','pythonSignedPackageVerifies','updateInstallsRejectsAndKeepsPrevious',
                'replayVectors(filter-example.test.json)','replayVectors(threshold-example.test.json)','replayVectors(threshold-example-stale.test.json)',
                'onFrameFilterRulesAndBoundaries','onFrameFilterReplayKeepsTicksAndCounts','onFrameFilterShadowLiveInput',
                'offlineReplayRecordsAndCounts','onTickPeriodIsASetting','logicSetsTickPeriod','repeatedStartStop',
                'longCallsAreInterrupted(onFrame)','longCallsAreInterrupted(caught)','shadowModeNeverSends',
                'liveAndReplayNeverMix','frameTypesAreSeparated',
                'outputQueueIsBoundedAndCounted','liveClockSeesSilence',
                'stuckThreadIsNotIdle','blockedThreadStillEndsTheRun',
                'hungCallStopsTheRun','startRefusedUntilCaptureEnded(active)',
                'startRefusedUntilCaptureEnded(trace-unknown)','startRefusedUntilCaptureEnded(clean)',
                'startRefusedUntilCaptureEnded(two-pcan)',
                'liveInputEndStopsTheRun(start-failed)','liveInputEndStopsTheRun(device-fault)',
                'liveInputEndStopsTheRun(taken-over)','liveInputEndStopsTheRun(display-dropped)',
                'mainWindowCaptureExclusion','mainWindowCaptureWithJs','dailyViewAndUpdateDuringCapture','captureDeviceChangedDuringQuestion','liveChannelUpdate','backlogKeepsTheLogicClock',
                'startRecordFailureReleasesTheSession','mainWindowLayoutOrder','leftStatsPcanFramesPerSecond','leftStatsNotAvailableAndClear','mainWindowLiveTableOneRowPerId','leftStatsRefreshIsASetting','leftStatsLogicFollowsRefresh','displaySettingsApplyOnSave',
                'leftStatsDroppedAndFilterDetails','leftStatsLogicStatsFromRun','logicFaultsStopTheRun(onTick)','logicFaultsStopTheRun(error)') } elseif ($case -eq 'afm_isolation') { @(
                'pcanCaptureAndSimulationExclusive','onFrameFilterPcanSessionRecordsEveryFrame','captureWithJsPcanSession','captureDuringUpdateKeepsCurrentLogic','sustainedLiveLoad','shadowModeNeverSends','mainWindowCaptureExclusion','mainWindowCaptureWithJs','dailyViewAndUpdateDuringCapture','captureDeviceChangedDuringQuestion',
                'liveAndReplayNeverMix','frameTypesAreSeparated','healthHistoryStopsGrowing','sendSessionDiagnosticRetry','sendSessionMultiFrameRetryNeedsLastEcho') } elseif ($case -eq 'ui') { @(
                'senderGetsCopiesNotTheLiveList','frameColoursByKind','liveViewOneRowPerId','liveViewTimesAndColours','liveViewShowsSentFrames','frameListStartsWhenMaximumCannotBeReserved') } else { @() }
            try {
                if ($case -eq 'afm') {
                    $env:BLUEV8_AFM_LIVE_CHANNEL = '1'
                    $env:AFM_CHANNEL_TOKEN = $afmChannelToken
                }
                Invoke-QtTest "p1-$case" $p1Path $required "^bluev8_p1_${case}$" "$case-qt"
            } finally {
                Remove-Item Env:BLUEV8_AFM_LIVE_CHANNEL, Env:AFM_CHANNEL_TOKEN -ErrorAction SilentlyContinue
            }
        }
    }
    # Issue #7: the opt-in real Cloudflare R2 test of the product upload code. Never part of All or of
    # a normal CI run; the workflow gives this step (and only this step) the maintainer's R2 secrets as
    # BLUEV8_R2_ID / BLUEV8_R2_KEY. Nothing secret is printed or written: the tool reports sizes, times,
    # counts and object keys, and deletes everything under its own ci-r2live/<run>/ prefix at the end.
    if ($Stage -eq 'R2Live') {
        if (-not $env:BLUEV8_R2_ID -or -not $env:BLUEV8_R2_KEY) { throw 'R2Live needs BLUEV8_R2_ID and BLUEV8_R2_KEY' }
        Invoke-Logged 'build-r2-live' 'cmake' @('--build',$fakePath,'--config','Release','--target','bluev8_r2_live','--parallel',"$parallel")
        $liveExe = Get-ChildItem -Path $fakePath -Recurse -Filter 'bluev8_r2_live.exe' | Select-Object -First 1
        if (-not $liveExe) { throw 'bluev8_r2_live.exe not found' }
        $work = Join-Path ($env:RUNNER_TEMP ?? [IO.Path]::GetTempPath()) 'bluev8-r2live'
        $report = Join-Path $logPath 'r2-live'
        $liveFailure = $null
        try { Invoke-Logged 'test-r2-live' $liveExe.FullName @('run',$work,$report) }
        catch { $liveFailure = $_ }
        finally { Remove-Item -Recurse -Force $work -ErrorAction SilentlyContinue }
        Get-Content (Join-Path $logPath 'test-r2-live.log') -ErrorAction SilentlyContinue | Write-Output
        $md = Join-Path $report 'r2-live.md'
        if ((Test-Path $md) -and $env:GITHUB_STEP_SUMMARY) { Get-Content -Raw $md | Add-Content -Encoding utf8 $env:GITHUB_STEP_SUMMARY }
        if ($liveFailure) { throw $liveFailure }
    }
    # Issue #4: the opt-in long run of sustainedLiveLoad (BLUEV8_AFM_SOAK_SECONDS of load, Fake PCAN
    # API). Never part of All or of a normal CI run; the workflow runs it only when asked to.
    if ($Stage -eq 'SoakAfm') {
        $soakSeconds = [int]$env:BLUEV8_AFM_SOAK_SECONDS
        if ($soakSeconds -le 0) { throw 'SoakAfm needs BLUEV8_AFM_SOAK_SECONDS greater than 0' }
        $soakExe = Get-ChildItem -Path $p1Path -Recurse -Filter 'bluev8_p1_afm_isolation.exe' | Select-Object -First 1
        if (-not $soakExe) { throw 'bluev8_p1_afm_isolation.exe not found; run BuildTests first' }
        # Qt Test ends a test function after 5 minutes by default.
        $env:QTEST_FUNCTION_TIMEOUT = [string](($soakSeconds + 600) * 1000)
        $soakText = Join-Path $logPath 'afm-soak-qt.txt'
        $soakXml = Join-Path $logPath 'afm-soak-qt.xml'
        $soakFailure = $null
        Push-Location $soakExe.DirectoryName
        try { Invoke-Logged 'test-afm-soak' $soakExe.FullName @('sustainedLiveLoad','-o',"$soakText,txt",'-o',"$soakXml,junitxml") }
        catch { $soakFailure = $_ }
        finally { Pop-Location }
        if (Test-Path $soakText) {
            $measured = @(Select-String -Path $soakText -Pattern 'AFM-LOAD|AFM-SOAK|FAIL!|QFATAL|Totals' | ForEach-Object { $_.Line.Trim() })
            $measured | Write-Output
            if ($measured.Count -and $env:GITHUB_STEP_SUMMARY) { (($measured -join "`n") + "`n") | Add-Content -Encoding utf8 $env:GITHUB_STEP_SUMMARY }
        }
        if ($soakFailure) { throw $soakFailure }
    }
    # Issue #4 audit: the opt-in repeat of the main-window AFM tests, BLUEV8_AFM_REPEAT runs in each of
    # three arms, to show where the rare crash of bluev8_p1_afm comes from (Qt Test 6.8.3's JUnit logger
    # is not safe for qDebug from another thread; see the message handler in tst_afm.cpp):
    #   raw-junit      Qt Test's own logging with the JUnit logger: failures are counted, not fatal here
    #   raw-txt        Qt Test's own logging, text logger only: failures are counted, not fatal here
    #   guarded-junit  what the normal run uses: any failure fails the stage
    # Output of failed runs is kept. Never part of All or of a normal CI run.
    if ($Stage -eq 'RepeatAfm') {
        $repeat = [int]$env:BLUEV8_AFM_REPEAT
        if ($repeat -le 0) { throw 'RepeatAfm needs BLUEV8_AFM_REPEAT greater than 0' }
        $repeatExe = Get-ChildItem -Path $p1Path -Recurse -Filter 'bluev8_p1_afm.exe' | Select-Object -First 1
        if (-not $repeatExe) { throw 'bluev8_p1_afm.exe not found; run BuildTests first' }
        $repeatCases = @('shadowModeNeverSends','connectionChangesStopTheRun')
        $repeatPath = Join-Path $logPath 'afm-repeat'
        $null = New-Item -ItemType Directory -Force $repeatPath
        $guardedFailures = 0
        $repeatLines = @()
        $env:QTEST_FUNCTION_TIMEOUT = '60000' # a run that hangs is ended and counted, not waited on for 5 minutes
        Push-Location $repeatExe.DirectoryName
        try {
            foreach ($arm in @('raw-junit','raw-txt','guarded-junit')) {
                if ($arm -like 'raw-*') { $env:BLUEV8_TEST_RAW_QT_LOG = '1' }
                else { Remove-Item Env:BLUEV8_TEST_RAW_QT_LOG -ErrorAction SilentlyContinue }
                $failed = @()
                $timer = [Diagnostics.Stopwatch]::StartNew()
                for ($run = 1; $run -le $repeat; $run++) {
                    $prefix = Join-Path $repeatPath "$arm-$run"
                    $runArgs = $repeatCases + @('-o',"$prefix.txt,txt")
                    if ($arm -like '*-junit') { $runArgs += @('-o',"$prefix.xml,junitxml") }
                    & $repeatExe.FullName @runArgs > "$prefix.log" 2>&1
                    $runExit = $LASTEXITCODE
                    if ($runExit -ne 0) { $failed += ('run {0}: exit 0x{1:X8}' -f $run,$runExit) }
                    else { Remove-Item "$prefix.txt","$prefix.xml","$prefix.log" -ErrorAction SilentlyContinue }
                }
                $timer.Stop()
                $line = "AFM-REPEAT ${arm}: $repeat runs, $($failed.Count) failed, $([int]$timer.Elapsed.TotalSeconds) s"
                if ($failed.Count) { $line += ' (' + (($failed | Select-Object -First 20) -join '; ') + ')' }
                $repeatLines += $line
                Write-Output $line
                if ($arm -eq 'guarded-junit') { $guardedFailures = $failed.Count }
            }
        } finally {
            Pop-Location
            Remove-Item Env:BLUEV8_TEST_RAW_QT_LOG,Env:QTEST_FUNCTION_TIMEOUT -ErrorAction SilentlyContinue
        }
        $repeatLines | Set-Content -Encoding utf8 (Join-Path $logPath 'afm-repeat-summary.txt')
        if ($env:GITHUB_STEP_SUMMARY) { (($repeatLines -join "`n") + "`n") | Add-Content -Encoding utf8 $env:GITHUB_STEP_SUMMARY }
        if ($guardedFailures) { throw "RepeatAfm: $guardedFailures guarded run(s) failed; their output is kept in $repeatPath" }
    }
    if ($Stage -in @('All','Finalize')) {
        # Hash binaries. Only the Package stage ships executables/Qt DLLs; never the PCAN SDK or PCANBasic.dll.
        $binaries = @((Join-Path $appPath 'Release/SavvyCAN.exe'), (Join-Path $fakePath 'Release/bluev8_d2_fake.exe'))
        if (-not $Focused) { $binaries += Join-Path $d1Path 'Release/bluev8_d1_qt.exe' }
        $binaries | ForEach-Object {
            Get-FileHash -Algorithm SHA256 $_ | Select-Object Path, Hash
        } | ConvertTo-Json | Set-Content -Encoding utf8 (Join-Path $logPath 'build-hashes.json')
    }
    if ($Stage -in @('All','Package')) {
        # Customer portable ZIP (issue #3): SavvyCAN.exe + Qt runtime (windeployqt) + app-local MSVC runtime +
        # licences and an English README. Never the PCAN SDK or PCANBasic.dll: redistribution is UNKNOWN.
        $commit = if ($env:GITHUB_SHA) { $env:GITHUB_SHA } else { (git rev-parse HEAD).Trim() }
        $name = "BlueV8-SavvyCAN-win64-$($commit.Substring(0,7))"
        $pkgRoot = Join-Path $buildPath 'package'
        $stageDir = Join-Path $pkgRoot $name
        if (Test-Path $pkgRoot) { Remove-Item -Recurse -Force $pkgRoot }
        $null = New-Item -ItemType Directory -Force $stageDir
        Copy-Item (Join-Path $appPath 'Release/SavvyCAN.exe') $stageDir
        Invoke-Logged 'windeployqt' (Join-Path $qtPath 'bin/windeployqt.exe') @('--release','--no-translations',
            '--no-compiler-runtime','--no-system-d3d-compiler','--no-opengl-sw',(Join-Path $stageDir 'SavvyCAN.exe'))
        $crt = Get-ChildItem (Join-Path $env:VCINSTALLDIR 'Redist/MSVC') -Directory | Sort-Object Name -Descending |
            ForEach-Object { Join-Path $_.FullName 'x64/Microsoft.VC143.CRT' } | Where-Object { Test-Path $_ } | Select-Object -First 1
        if (-not $crt) { throw 'MSVC x64 CRT redistributable directory not found' }
        Copy-Item (Join-Path $crt '*.dll') $stageDir
        Copy-Item LICENSE (Join-Path $stageDir 'LICENSE-SavvyCAN-MIT.txt')
        Copy-Item THIRD_PARTY_NOTICES.md $stageDir
        Copy-Item -Recurse LICENSES (Join-Path $stageDir 'LICENSES')
        Copy-Item third_party/miniz/LICENSE (Join-Path $stageDir 'LICENSES/miniz-LICENSE.txt')
        Copy-Item third_party/monocypher/LICENCE.md (Join-Path $stageDir 'LICENSES/monocypher-LICENCE.md')
        $run = if ($env:GITHUB_RUN_ID) { "$env:GITHUB_SERVER_URL/$env:GITHUB_REPOSITORY/actions/runs/$env:GITHUB_RUN_ID" } else { 'local build' }
        @"
BlueV8 SavvyCAN - Windows x64
=============================

Version: $(Get-BuildVersion)
Build: commit $commit, Qt 6.8.3 (MSVC 2022 x64), MSVC tools $env:VCToolsVersion, Release.
CI run: $run

What it is
- SavvyCAN with the BlueV8 native PEAK PCAN-Basic backend for passive (listen-only) CAN capture,
  recorded with the official PEAK Trace (.trc). It does not transmit on the bus.
- Install with BlueV8-Setup-x64.exe (no admin rights; installs for the current user under
  %LOCALAPPDATA%\Programs\BlueV8 SavvyCAN, with Start menu and optional desktop shortcuts), or unzip the
  portable package once and run SavvyCAN.exe. Captures are saved in the "captures" folder next to
  SavvyCAN.exe; "Change..." in the main window picks another folder (remembered). If this folder is not
  writable (e.g. under C:\Program Files), BlueV8 says so before any capture starts.
- At start the main window shows "Ready: Yes" or "Ready: No" (with an alert icon), the System Readiness
  check of the PCAN driver/DLL, adapter, capture folder, free disk space and battery/AC (no alert at 60%
  battery or more). "Details..." explains each item and what to do.
- Connections are saved as soon as they are added or changed, and restored at the next start (not
  started automatically: press Start to capture).
- Upgrading: run the newer BlueV8-Setup-x64.exe; settings and captures are kept. Uninstalling (Windows
  Settings > Apps) removes the program files only: the captures folder and settings are left in place.

Requirements
- Windows 10 or 11, 64-bit.
- A PEAK PCAN USB interface and the official PEAK "Device Driver Setup" installed:
  https://www.peak-system.com/quick/DrvSetup (it installs the driver and the PCAN-Basic API).
- PCANBasic.dll is NOT included and does not need to be copied: BlueV8 uses the x64 PCANBasic.dll that
  PEAK's setup installs in Windows\System32 (a copy next to SavvyCAN.exe is only a fallback). Either is used
  only if it carries a valid PEAK-System signature. If it is
  missing, unsigned, the wrong architecture, missing a dependency or a required function, the System Readiness
  line and the Add Connection dialog say so, with the path that was checked; the rest of SavvyCAN still
  starts.

Not yet verified (state as of this build)
- Capture with real PCAN hardware, and the integrity and durability of real Trace files, have not been
  verified. Software tests (Fake PCAN API, native DLL load smoke test) passed in CI; they do not replace a
  hardware test. Check each capture with the in-app status before relying on it.
- The package start check ran on a GitHub Windows Server 2022 runner, not on a fresh Windows install.

Licences
- SavvyCAN: MIT (LICENSE-SavvyCAN-MIT.txt). BlueV8 changes are in a private repository.
- Qt 6.8.3 is used under the GNU LGPL v3 (LICENSES/LGPL-3.0-only.txt, LICENSES/GPL-3.0-only.txt) and is
  dynamically linked: the Qt DLLs in this folder can be replaced with compatible builds. Qt source code:
  https://download.qt.io/archive/qt/6.8/6.8.3/
- The Microsoft Visual C++ runtime DLLs are redistributed under the Visual Studio licence terms.
- Other components: THIRD_PARTY_NOTICES.md (Chinese) and LICENSES/.
- Redistribution outside the project has not been cleared: confirm licences and do a hardware pre-check
  before handing this package to anyone else.

Integrity
- SHA256SUMS.txt lists every file in this folder.
"@ | Set-Content -Encoding utf8 (Join-Path $stageDir 'README.txt')
        if (Test-Path (Join-Path $stageDir 'PCANBasic.dll')) { throw 'PCANBasic.dll must not be packaged' }
        $files = Get-ChildItem -Recurse -File $stageDir | Sort-Object FullName
        $files | ForEach-Object {
            '{0}  {1}' -f (Get-FileHash -Algorithm SHA256 $_.FullName).Hash.ToLowerInvariant(),
                [IO.Path]::GetRelativePath($stageDir, $_.FullName).Replace('\','/')
        } | Set-Content -Encoding ascii (Join-Path $stageDir 'SHA256SUMS.txt')
        $zip = Join-Path $pkgRoot "$name.zip"
        # This ZIP is verified below. The customer download is the GitHub artifact, which is itself a ZIP:
        # it carries the verified folder (package-artifact/), never this ZIP, so there is no ZIP inside a ZIP.
        Compress-Archive -Path $stageDir -DestinationPath $zip -CompressionLevel Optimal
        $zipHash = (Get-FileHash -Algorithm SHA256 $zip).Hash.ToLowerInvariant()
        "$zipHash  $name.zip" | Set-Content -Encoding ascii "$zip.sha256"

        # Start check from the ZIP alone: fresh folder, minimal environment without Qt/MSVC on PATH.
        $checkRoot = Join-Path ([IO.Path]::GetTempPath()) "bluev8-start-$([Guid]::NewGuid().ToString('N'))"
        Expand-Archive -Path $zip -DestinationPath $checkRoot
        $dir = Join-Path $checkRoot $name
        $bad = Get-Content (Join-Path $dir 'SHA256SUMS.txt') | Where-Object {
            $h, $rel = $_ -split '  ', 2
            (Get-FileHash -Algorithm SHA256 (Join-Path $dir $rel)).Hash.ToLowerInvariant() -ne $h
        }
        if ($bad) { throw "Extracted files do not match SHA256SUMS: $($bad -join '; ')" }
        $check = Test-PackageStart $dir
        $alive = $check.alive_after_15s
        $result = [ordered]@{ package = "$name.zip"; zip_sha256 = $zipHash; files = $files.Count
                              zip_bytes = (Get-Item $zip).Length }
        foreach ($k in $check.Keys) { $result[$k] = $check[$k] }
        $result | ConvertTo-Json -Depth 4 | Set-Content -Encoding utf8 (Join-Path $logPath 'package-start-check.json')
        $ok = $result.ok
        Write-Output ("package {0}.zip: {1} files, {2:N1} MiB, sha256 {3}; start check {4}" -f
            $name, $files.Count, ((Get-Item $zip).Length / 1MB), $zipHash, ($(if ($ok) { 'PASS' } else { 'FAIL' })))
        if ($env:GITHUB_STEP_SUMMARY) {
            "Portable package ``$name.zip`` sha256 ``$zipHash``; clean start check: $(if ($ok) { 'PASS' } else { 'FAIL' })" |
                Add-Content -Encoding utf8 $env:GITHUB_STEP_SUMMARY
        }
        if (-not $ok) { throw 'Portable package start check failed; see package-start-check.json' }
        # Customer artifact (issue #2): the folder expanded from the verified ZIP, checked again
        # against SHA256SUMS. GitHub zips it once for download: one ZIP, one folder inside.
        $artifactRoot = Join-Path $buildPath 'package-artifact'
        if (Test-Path $artifactRoot) { Remove-Item -Recurse -Force $artifactRoot }
        Expand-Archive -Path $zip -DestinationPath $artifactRoot
        $artifactDir = Join-Path $artifactRoot $name
        $bad = Get-Content (Join-Path $artifactDir 'SHA256SUMS.txt') | Where-Object {
            $h, $rel = $_ -split '  ', 2
            (Get-FileHash -Algorithm SHA256 (Join-Path $artifactDir $rel)).Hash.ToLowerInvariant() -ne $h
        }
        if ($bad) { throw "Artifact folder does not match SHA256SUMS: $($bad -join '; ')" }
        if (Get-ChildItem -Recurse -File $artifactRoot -Include '*.zip') { throw 'The customer artifact must not contain a ZIP' }
    }

    if ($Stage -in @('All','Installer')) {
        # Per-user NSIS installer (issue #2, maintainer 2026-12-07) built from the verified package folder, then checked on
        # this runner: silent install → SHA256SUMS → start check → upgrade keeps user data → uninstall keeps user data.
        $commit = if ($env:GITHUB_SHA) { $env:GITHUB_SHA } else { (git rev-parse HEAD).Trim() }
        $short = $commit.Substring(0,7)
        $src = Join-Path $buildPath "package-artifact/BlueV8-SavvyCAN-win64-$short"
        if (-not (Test-Path (Join-Path $src 'SHA256SUMS.txt'))) { throw "Package folder $src not found: run -Stage Package first" }
        # NSIS (maintainer 2026-12-07: free for commercial use; Inno Setup no longer used).
        $findNsis = { @("${env:ProgramFiles(x86)}\NSIS\makensis.exe", "$env:ProgramFiles\NSIS\makensis.exe") |
                      Where-Object { Test-Path $_ } | Select-Object -First 1 }
        $makensis = & $findNsis
        if (-not $makensis) {
            Invoke-Logged 'choco-nsis' 'choco' @('install','nsis','-y','--no-progress')
            $makensis = & $findNsis
            if (-not $makensis) { throw 'NSIS (makensis.exe) not found after installation' }
        }
        $nsisVersion = (& $makensis '/VERSION' | Select-Object -First 1).Trim()
        $outDir = Join-Path $buildPath 'installer'
        if (Test-Path $outDir) { Remove-Item -Recurse -Force $outDir }
        $null = New-Item -ItemType Directory -Force $outDir
        $work = Join-Path $buildPath 'installer-work'
        if (Test-Path $work) { Remove-Item -Recurse -Force $work }
        $null = New-Item -ItemType Directory -Force $work
        # NSIS reads a text page as UTF-8 only with a BOM.
        $info = Join-Path $work 'README-installer.txt'
        [IO.File]::WriteAllText($info, [IO.File]::ReadAllText((Join-Path $src 'README.txt')), [Text.UTF8Encoding]::new($true))
        # Uninstall list: exactly the shipped files (SHA256SUMS.txt plus itself), then their folders deepest first,
        # removed only when empty. Never a recursive delete, so captures\ and other user files stay.
        $shippedFiles = @(Get-Content (Join-Path $src 'SHA256SUMS.txt') | ForEach-Object { ($_ -split '  ', 2)[1] }) + @('SHA256SUMS.txt')
        $dirs = @($shippedFiles | ForEach-Object { $d = Split-Path $_ -Parent; while ($d) { $d; $d = Split-Path $d -Parent } } |
                  Sort-Object -Unique | Sort-Object { $_.Length } -Descending)
        $nsisPath = { param([string]$Rel) $Rel.Replace('/','\').Replace('$','$$') } # '$' starts an NSIS variable
        $lines = @($shippedFiles | ForEach-Object { 'Delete "$INSTDIR\' + (& $nsisPath $_) + '"' }) +
                 @($dirs | ForEach-Object { 'RMDir "$INSTDIR\' + (& $nsisPath $_) + '"' })
        $uninstallList = Join-Path $work 'uninstall-files.nsh'
        [IO.File]::WriteAllLines($uninstallList, [string[]]$lines, [Text.UTF8Encoding]::new($true))
        $version = Get-BuildVersion
        $appVer = $version.Substring(1).Replace('local', '0') + '.0.0' # Windows file versions are four numbers
        $win = { param([string]$Path) [IO.Path]::GetFullPath($Path) }
        Invoke-Logged 'makensis' $makensis @('/V3', "/DSrcDir=$(& $win $src)", "/DOutDir=$(& $win $outDir)", "/DAppVer=$appVer", "/DAppLabel=$version",
            "/DCommit=$short", "/DInfoFile=$(& $win $info)", "/DUninstallList=$(& $win $uninstallList)",
            (Join-Path $repoRoot 'tools/ci/bluev8-setup.nsi'))
        $setup = Join-Path $outDir 'BlueV8-Setup-x64.exe'
        if (-not (Test-Path $setup)) { throw 'makensis did not produce BlueV8-Setup-x64.exe' }
        $setupHash = (Get-FileHash -Algorithm SHA256 $setup).Hash.ToLowerInvariant()
        "$setupHash  BlueV8-Setup-x64.exe" | Set-Content -Encoding ascii "$setup.sha256"

        $runSetup = { param([string]$Exe, [string[]]$SetupArgs, [string]$Log)
            $p = Start-Process -FilePath $Exe -ArgumentList $SetupArgs -Wait -PassThru
            if ($p.ExitCode -ne 0) {
                if ($Log -and (Test-Path $Log)) { Get-Content $Log -Tail 60 | Write-Output }
                throw "$(Split-Path $Exe -Leaf) exited with $($p.ExitCode)"
            }
        }
        $inst = Join-Path ([IO.Path]::GetTempPath()) "bluev8-install-$([Guid]::NewGuid().ToString('N'))"
        # NSIS silent install: /S, and /D=<dir> last and unquoted (it may contain spaces).
        & $runSetup $setup @('/S', "/D=$inst") $null
        $bad = Get-Content (Join-Path $inst 'SHA256SUMS.txt') | Where-Object {
            $h, $rel = $_ -split '  ', 2
            -not (Test-Path (Join-Path $inst $rel)) -or (Get-FileHash -Algorithm SHA256 (Join-Path $inst $rel)).Hash.ToLowerInvariant() -ne $h
        }
        if ($bad) { throw "Installed files do not match SHA256SUMS: $($bad -join '; ')" }
        $uninstaller = Join-Path $inst 'uninstall.exe'
        $result = [ordered]@{ setup = 'BlueV8-Setup-x64.exe'; setup_sha256 = $setupHash; setup_bytes = (Get-Item $setup).Length
                              nsis = $nsisVersion; install_dir = $inst; installed_files_match = $true
                              uninstaller_present = (Test-Path $uninstaller) }
        $check = Test-PackageStart $inst
        foreach ($k in $check.Keys) { $result["start_$k"] = $check[$k] }
        # Issue #22: the window title, Windows' installed apps list and the setup's properties name the same build.
        $label = "$version ($short)"
        $result.title_shows_build = "$($result.start_window_title)".Contains($label)
        $result.registered_version = (Get-ItemProperty 'HKCU:\Software\Microsoft\Windows\CurrentVersion\Uninstall\BlueV8 SavvyCAN' -ErrorAction SilentlyContinue).DisplayVersion
        $result.setup_version = "$((Get-Item $setup).VersionInfo.ProductVersion)".Trim()
        $result.versions_match = $result.title_shows_build -and $result.registered_version -eq $label -and $result.setup_version -eq $label

        # User data stand-ins: a capture and a file in captures\ must survive upgrade and uninstall.
        $captures = Join-Path $inst 'captures'
        $null = New-Item -ItemType Directory -Force (Join-Path $captures 'session-ci')
        $marker = Join-Path $captures 'session-ci/trace.trc'
        Set-Content -Encoding ascii $marker 'BlueV8 installer check: user data must survive upgrade and uninstall'
        $markerHash = (Get-FileHash -Algorithm SHA256 $marker).Hash
        # Upgrade: no /D, so the folder recorded by the first install must be used.
        & $runSetup $setup @('/S') $null
        $result.upgrade_keeps_capture = (Test-Path $marker) -and (Get-FileHash -Algorithm SHA256 $marker).Hash -eq $markerHash
        $result.upgrade_exe_present = Test-Path (Join-Path $inst 'SavvyCAN.exe')

        $result.registered_install_dir = (Get-ItemProperty 'HKCU:\Software\BlueV8\SavvyCAN Installer' -ErrorAction SilentlyContinue).InstallDir
        $result.registered_uninstall = [bool](Get-ItemProperty 'HKCU:\Software\Microsoft\Windows\CurrentVersion\Uninstall\BlueV8 SavvyCAN' -ErrorAction SilentlyContinue)
        & $runSetup $uninstaller @('/S') $null
        # The uninstaller re-launches itself from %TEMP%; wait for it to finish removing files.
        $deadline = [DateTime]::UtcNow.AddSeconds(90)
        while ((Test-Path (Join-Path $inst 'SavvyCAN.exe')) -and [DateTime]::UtcNow -lt $deadline) { Start-Sleep -Seconds 2 }
        Start-Sleep -Seconds 3
        $result.uninstall_removed_exe = -not (Test-Path (Join-Path $inst 'SavvyCAN.exe'))
        $result.uninstall_removed_uninstaller = -not (Test-Path $uninstaller)
        $result.uninstall_cleared_registry = -not (Test-Path 'HKCU:\Software\Microsoft\Windows\CurrentVersion\Uninstall\BlueV8 SavvyCAN')
        $result.uninstall_keeps_capture = (Test-Path $marker) -and (Get-FileHash -Algorithm SHA256 $marker).Hash -eq $markerHash
        # Anything the app wrote itself (captures, logs) is user data and may stay; no installed file may stay.
        $shipped = $shippedFiles + @('uninstall.exe')
        $result.left_after_uninstall = @(Get-ChildItem -Recurse -File $inst -ErrorAction SilentlyContinue |
            ForEach-Object { [IO.Path]::GetRelativePath($inst, $_.FullName).Replace('\','/') })
        $result.installed_files_left = @($result.left_after_uninstall | Where-Object { $shipped -contains $_ })
        $result | ConvertTo-Json -Depth 4 | Set-Content -Encoding utf8 (Join-Path $logPath 'installer-check.json')
        $ok = $result.start_ok -and $result.versions_match -and $result.uninstaller_present -and $result.upgrade_keeps_capture -and $result.upgrade_exe_present -and
              $result.registered_install_dir -eq $inst -and $result.registered_uninstall -and
              $result.uninstall_removed_exe -and $result.uninstall_removed_uninstaller -and $result.uninstall_cleared_registry -and
              $result.uninstall_keeps_capture -and
              $result.installed_files_left.Count -eq 0
        Write-Output ("installer BlueV8-Setup-x64.exe: {0:N1} MiB, sha256 {1}, NSIS {2}; install/start/upgrade/uninstall check {3}" -f
            ((Get-Item $setup).Length / 1MB), $setupHash, $nsisVersion, ($(if ($ok) { 'PASS' } else { 'FAIL' })))
        if ($env:GITHUB_STEP_SUMMARY) {
            "Installer ``BlueV8-Setup-x64.exe`` sha256 ``$setupHash``; install/start/upgrade/uninstall check: $(if ($ok) { 'PASS' } else { 'FAIL' })" |
                Add-Content -Encoding utf8 $env:GITHUB_STEP_SUMMARY
        }
        if (-not $ok) { throw 'Installer check failed; see installer-check.json' }
    }
} finally {
    Pop-Location
}
# A tolerated cache setup failure must not leak its native exit code to pwsh's wrapper.
exit 0
