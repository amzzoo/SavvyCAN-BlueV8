# D2 build validation only. Requires Windows x64, PowerShell 7, MSVC, Qt 6.8.3.
# The workflow prepares the pinned SDK separately; no PEAK driver is installed.
[CmdletBinding()]
param(
    [Parameter(Mandatory)][string]$QtRoot,
    [string]$BuildRoot = 'build/d2-windows',
    [ValidateSet('All','Prepare','BuildApp','BuildTests','TestD2','TestD1','TestP1','Finalize','CacheStats')]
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
        $p1Targets = if ($Focused) { @('bluev8_p1_logging','bluev8_p1_isolation') }
            else { @('bluev8_p1_protocol','bluev8_p1_network','bluev8_p1_ui','bluev8_p1_logging','bluev8_p1_isolation') }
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
        'shutdownFileFailureStillRequiresSafeOwnership(diagnostics-blocked)') }
    if (-not $Focused -and $Stage -in @('All','TestD1')) { Invoke-QtTest 'd1' $d1Path @('queueSpsc') }
    if ($Stage -in @('All','TestP1')) {
        $p1Cases = if ($Focused) { @('logging','isolation') } else { @('protocol','network','ui','logging','isolation') }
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
                'multipleCSVFailuresAcknowledgement(same-file-during-confirmation)') } else { @() }
            Invoke-QtTest "p1-$case" $p1Path $required "^bluev8_p1_${case}$" "$case-qt"
        }
    }
    if ($Stage -in @('All','Finalize')) {
        # Hash binaries, never upload SDK/Qt DLLs, executables or an installer.
        $binaries = @((Join-Path $appPath 'Release/SavvyCAN.exe'), (Join-Path $fakePath 'Release/bluev8_d2_fake.exe'))
        if (-not $Focused) { $binaries += Join-Path $d1Path 'Release/bluev8_d1_qt.exe' }
        $binaries | ForEach-Object {
            Get-FileHash -Algorithm SHA256 $_ | Select-Object Path, Hash
        } | ConvertTo-Json | Set-Content -Encoding utf8 (Join-Path $logPath 'build-hashes.json')
    }
} finally {
    Pop-Location
}
# A tolerated cache setup failure must not leak its native exit code to pwsh's wrapper.
exit 0
