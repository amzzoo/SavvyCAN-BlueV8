# D2 build validation and the customer portable ZIP (Package). Requires Windows x64, PowerShell 7, MSVC, Qt 6.8.3.
# The workflow prepares the pinned SDK separately; no PEAK driver is installed.
[CmdletBinding()]
param(
    [Parameter(Mandatory)][string]$QtRoot,
    [string]$BuildRoot = 'build/d2-windows',
    [ValidateSet('All','Prepare','BuildApp','BuildTests','TestD2','TestD1','TestP1','SoakAfm','RepeatAfm','Finalize','Package','CacheStats')]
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
        Invoke-Logged 'configure-app' 'cmake' (@('-S','.','-B',$appPath) + $commonArgs + @(
            '-DBLUEV8_NATIVE_PCAN=ON',"-DPCAN_BASIC_INCLUDE_DIR=$sdkInclude",'-DUSE_LIBUSB=OFF'))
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
        'traceStorageFinalMetadata(query-failure)','traceStorageStopDuringQuery','traceStorageSlowQueryCooldown',
        'traceStorageEmptyVolumeDoesNotProveGrowth','traceStorageLockedVolumeIsQueryFailure',
        'traceReadySnapshotAndRecordingInterval','stopRequestRecordedWhileWorkerBlocked',
        'traceRetryPersistsFinalEvidence','diagnosticsFinalRefreshFailureRetainsOriginal',
        'shutdownFileFailureStillRequiresSafeOwnership(release-unknown)',
        'shutdownFileFailureStillRequiresSafeOwnership(diagnostics-blocked)','liveInputSession',
        'liveInputSessionFault(busoff-read)','liveInputSessionFault(busoff-status)','liveInputSessionFault(read-error)',
        'liveInputRefusesTraceAlreadyOn','liveInputSinkIndependentOfDisplay') }
    if (-not $Focused -and $Stage -in @('All','TestD1')) { Invoke-QtTest 'd1' $d1Path @('queueSpsc') }
    if ($Stage -in @('All','TestP1')) {
        $p1Cases = if ($Focused) { @('logging','isolation','afm','afm_isolation') }
            else { @('protocol','network','ui','logging','isolation','afm','afm_isolation') }
        foreach ($case in $p1Cases) {
            $required = if ($case -eq 'isolation') { @('csvFailureKeepsPcanCapture(row)',
                'csvFailureKeepsPcanCapture(filtered-row)','csvFailureKeepsPcanCapture(flush)',
                'csvFailureKeepsPcanCapture(header)','captureControlsStartStopAndScenario','captureNonFatalFailureHeadline','captureErrorSlotNeverBlocksEmitter',
                'captureControlFailures(initialize)','captureControlFailures(trace-enable)',
                'captureControlFailures(release)','captureControlFailures(filename-conflict)',
                'captureAsyncStopBlockedSdk(Read)','captureAsyncStopBlockedSdk(Uninitialize)',
                'captureExitUsesAsyncRetirement(Read)','captureExitUsesAsyncRetirement(Uninitialize)','captureExitFailureRetainsOwner',
                'captureCloseCancellation(DBC-No)','captureCloseCancellation(CSV-flush)','captureClosePreflightRunsOnce',
                'captureCloseRevalidatesDBC(new-edit)','captureCloseRevalidatesDBC(approved-then-edited)',
                'captureCloseReopenedCSV','captureCloseCSVFailureAcknowledgement',
                'captureCloseCompletionRace(Start)','captureCloseCompletionRace(Stop)','captureCloseCompletionRace(Retirement)',
                'captureSettingsRemainResponsive(blocked-Read)','captureSettingsRemainResponsive(blocked-restart)',
                'captureRemovalRestoresDisplayToggle','captureStopDuringContinuousInput',
                'captureExitWithIncompleteTraceFiles(missing)','captureExitWithIncompleteTraceFiles(empty)',
                'captureExitWithIncompleteTraceFiles(collision)') } elseif ($case -eq 'logging') { @(
                'signalBitfieldDirtyRevision(integer-clean)','signalBitfieldDirtyRevision(integer-dirty)',
                'signalBitfieldDirtyRevision(single-clamped)','signalBitfieldDirtyRevision(double-clamped)',
                'signalEmptyUndoPreservesDirty','multipleCSVFailuresAcknowledgement(no-new-failure)',
                'multipleCSVFailuresAcknowledgement(new-C-during-confirmation)',
                'multipleCSVFailuresAcknowledgement(same-file-during-confirmation)') } elseif ($case -eq 'afm') { @(
                'ed25519Rfc8032Vectors','pythonSignedPackageVerifies','updateInstallsRejectsAndKeepsPrevious',
                'replayVectors(threshold-example.test.json)','replayVectors(threshold-example-stale.test.json)',
                'offlineReplayRecordsAndCounts','repeatedStartStop',
                'longCallsAreInterrupted(onFrame)','longCallsAreInterrupted(caught)','shadowModeNeverSends',
                'benchVirtualSendsAndIgnoresEcho','liveAndReplayNeverMix','frameTypesAreSeparated',
                'outputQueueIsBoundedAndCounted','liveClockSeesSilence','stopWaitsForPcanRelease(start-in-flight)',
                'stopWaitsForPcanRelease(release-unknown)','stuckThreadIsNotIdle','blockedThreadStillEndsTheRun',
                'hungCallStopsTheRun','startRefusedUntilCaptureEnded(active)',
                'startRefusedUntilCaptureEnded(trace-unknown)','startRefusedUntilCaptureEnded(clean)',
                'startRefusedUntilCaptureEnded(two-pcan)','startRefusedUntilCaptureEnded(live-refused)',
                'liveInputEndStopsTheRun(start-failed)','liveInputEndStopsTheRun(device-fault)',
                'liveInputEndStopsTheRun(taken-over)','liveInputEndStopsTheRun(display-dropped)',
                'mainWindowCaptureExclusion','liveChannelUpdate','backlogKeepsTheLogicClock',
                'startRecordFailureReleasesTheSession','benchVirtualPluginRoundTrip','logicFaultsStopTheRun(onTick)','logicFaultsStopTheRun(error)') } elseif ($case -eq 'afm_isolation') { @(
                'pcanCaptureAndSimulationExclusive','sustainedLiveLoad','shadowModeNeverSends','mainWindowCaptureExclusion',
                'liveAndReplayNeverMix','frameTypesAreSeparated','healthHistoryStopsGrowing',
                'pcanActiveBench(normal)','pcanActiveBench(write-failure)',
                'pcanActiveBench(stop-during-write)','pcanActiveBench(disconnect)',
                'pcanActiveBench(release-unknown)') } elseif ($case -eq 'ui') { @(
                'senderGetsCopiesNotTheLiveList') } else { @() }
            # Only the afm case downloads the published package from the public update channel (issue #4).
            if ($case -eq 'afm') { $env:BLUEV8_AFM_LIVE_CHANNEL = '1' } else { Remove-Item Env:BLUEV8_AFM_LIVE_CHANNEL -ErrorAction SilentlyContinue }
            Invoke-QtTest "p1-$case" $p1Path $required "^bluev8_p1_${case}$" "$case-qt"
        }
        Remove-Item Env:BLUEV8_AFM_LIVE_CHANNEL -ErrorAction SilentlyContinue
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
        $repeatCases = @('shadowModeNeverSends','benchVirtualSendsAndIgnoresEcho','connectionChangesStopTheRun')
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
        $run = if ($env:GITHUB_RUN_ID) { "$env:GITHUB_SERVER_URL/$env:GITHUB_REPOSITORY/actions/runs/$env:GITHUB_RUN_ID" } else { 'local build' }
        @"
BlueV8 SavvyCAN - Windows x64 portable package
==============================================

Build: commit $commit, Qt 6.8.3 (MSVC 2022 x64), MSVC tools $env:VCToolsVersion, Release.
CI run: $run

What it is
- SavvyCAN with the BlueV8 native PEAK PCAN-Basic backend for passive (listen-only) CAN capture,
  recorded with the official PEAK Trace (.trc). It does not transmit on the bus.
- No installer: unzip once and run SavvyCAN.exe. Captures are saved in the "captures" folder next to
  SavvyCAN.exe; "Change..." in the main window picks another folder (remembered). If this folder is not
  writable (e.g. under C:\Program Files), BlueV8 says so before any capture starts.
- At start the main window shows "System Readiness": PCAN driver/DLL, adapter, capture folder, free disk
  space and battery/AC. "Details..." explains each item and what to do.
- Connections are saved as soon as they are added or changed, and restored at the next start (not
  started automatically: press Start to capture).

Requirements
- Windows 10 or 11, 64-bit.
- A PEAK PCAN USB interface and the official PEAK "Device Driver Setup" installed:
  https://www.peak-system.com/quick/DrvSetup (it installs the driver and the PCAN-Basic API).
- PCANBasic.dll is NOT included and does not need to be copied: BlueV8 uses the x64 PCANBasic.dll that
  PEAK's setup installs in Windows\System32 (a copy placed next to SavvyCAN.exe takes precedence). If it is
  missing, the wrong architecture, missing a dependency or a required function, the System Readiness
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
        $result = [ordered]@{ package = "$name.zip"; zip_sha256 = $zipHash; files = $files.Count
                              zip_bytes = (Get-Item $zip).Length; alive_after_15s = $alive }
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
        $result | ConvertTo-Json -Depth 4 | Set-Content -Encoding utf8 (Join-Path $logPath 'package-start-check.json')
        $ok = $alive -and $result.qwindows_from_package -and $result.qt6core_from_package -and
              $result.vcruntime_from_package -and $result.modules_from_qt_install.Count -eq 0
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
} finally {
    Pop-Location
}
# A tolerated cache setup failure must not leak its native exit code to pwsh's wrapper.
exit 0
