# D2 build validation only. Requires Windows x64, PowerShell 7, VS 2022, Qt 6.8.3.
# The workflow prepares the pinned SDK separately; no PEAK driver is installed.
[CmdletBinding()]
param(
    [Parameter(Mandatory)][string]$QtRoot,
    [string]$BuildRoot = 'build/d2-windows'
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
$lock = Get-Content -Raw (Join-Path $PSScriptRoot 'pcan-sdk-lock.json') | ConvertFrom-Json
foreach ($entry in $lock.files.PSObject.Properties) {
    $path = Join-Path $sdkPath $entry.Name
    if ((Get-FileHash -Algorithm SHA256 $path).Hash.ToLowerInvariant() -ne $entry.Value) {
        throw "Prepared SDK file does not match lock: $($entry.Name)"
    }
}
[ordered]@{
    utc = [DateTime]::UtcNow.ToString('o')
    powershell = $PSVersionTable.PSVersion.ToString()
    os = [Runtime.InteropServices.RuntimeInformation]::OSDescription
    processArchitecture = [Runtime.InteropServices.RuntimeInformation]::ProcessArchitecture.ToString()
} | ConvertTo-Json | Set-Content -Encoding utf8 (Join-Path $logPath 'host.json')
Copy-Item (Join-Path $sdkPath 'sdk-inputs.json') (Join-Path $logPath 'sdk-inputs.json')
$signature = Get-AuthenticodeSignature $dllPath
[ordered]@{
    status = $signature.Status.ToString()
    message = $signature.StatusMessage
    scope = 'observed Windows trust result; not redistribution approval'
} | ConvertTo-Json | Set-Content -Encoding utf8 (Join-Path $logPath 'dll-signature.json')

function Invoke-Logged {
    param([string]$Name, [string]$Program, [string[]]$CommandArgs)
    [ordered]@{ program=$Program; args=$CommandArgs } | ConvertTo-Json -Compress |
        Add-Content -Encoding utf8 (Join-Path $logPath 'commands.jsonl')
    & $Program @CommandArgs 2>&1 | Tee-Object -FilePath (Join-Path $logPath "$Name.log")
    $commandExit = $LASTEXITCODE
    [ordered]@{ name=$Name; exit=$commandExit } | ConvertTo-Json -Compress |
        Add-Content -Encoding utf8 (Join-Path $logPath 'exits.jsonl')
    if ($commandExit -ne 0) { throw "$Name failed with exit $commandExit; original log retained" }
}
function Invoke-QtTest {
    param([string]$Name, [string]$TestPath, [string[]]$RequiredPass)
    $ctestFailure = $null
    try {
        Invoke-Logged "test-$Name" 'ctest' @('--test-dir',$TestPath,'-C','Release','--output-on-failure','-V',
            '--output-junit',(Join-Path $logPath "$Name-junit.xml"))
    } catch { $ctestFailure = $_ }
    # Preserve and print the actual Qt logger output even when CTest failed.
    foreach ($extension in @('txt','xml')) {
        $source = Join-Path $TestPath "qt-test.$extension"
        if (Test-Path $source) { Copy-Item $source (Join-Path $logPath "$Name-qt.$extension") }
    }
    $textFile = Join-Path $logPath "$Name-qt.txt"
    if (Test-Path $textFile) { Get-Content $textFile | Write-Output }
    $summaryArgs = @('tools/ci/qt_test_results.py',(Join-Path $logPath "$Name-qt.xml"),
        '--json-output',(Join-Path $logPath "$Name-qt-summary.json"))
    foreach ($caseName in $RequiredPass) { $summaryArgs += @('--required-pass',$caseName) }
    $summaryFailure = $null
    try { Invoke-Logged "summarize-$Name-qt" 'python' $summaryArgs }
    catch { $summaryFailure = $_ }
    if ($ctestFailure) { throw $ctestFailure }
    if ($summaryFailure) { throw $summaryFailure }
}
Push-Location $repoRoot
try {
    Invoke-Logged 'source-commit' 'git' @('rev-parse','HEAD')
    Invoke-Logged 'qt-version' (Join-Path $qtPath 'bin/qmake.exe') @('-query','QT_VERSION')
    Invoke-Logged 'cmake-version' 'cmake' @('--version')
    Invoke-Logged 'ctest-version' 'ctest' @('--version')
    $appPath = Join-Path $buildPath 'app'
    $fakePath = Join-Path $buildPath 'fake'
    $d1Path = Join-Path $buildPath 'd1'
    $commonArgs = @('-G','Visual Studio 17 2022','-A','x64',"-DCMAKE_PREFIX_PATH=$qtPath")
    Invoke-Logged 'configure-app' 'cmake' (@('-S','.','-B',$appPath) + $commonArgs + @(
        '-DBLUEV8_NATIVE_PCAN=ON',"-DPCAN_BASIC_INCLUDE_DIR=$sdkInclude",'-DUSE_LIBUSB=OFF'))
    Invoke-Logged 'build-app' 'cmake' @('--build',$appPath,'--config','Release','--parallel','2')
    Invoke-Logged 'configure-fake' 'cmake' (@('-S','unit_tests/d2','-B',$fakePath) + $commonArgs + @(
        "-DPCAN_BASIC_INCLUDE_DIR=$sdkInclude"))
    Invoke-Logged 'build-fake' 'cmake' @('--build',$fakePath,'--config','Release','--parallel','2')
    Invoke-Logged 'configure-d1' 'cmake' (@('-S','unit_tests/d1','-B',$d1Path) + $commonArgs)
    Invoke-Logged 'build-d1' 'cmake' @('--build',$d1Path,'--config','Release','--parallel','2')
    # Provide the actual official x64 DLL to the application-local loader smoke test.
    # The smoke test creates the adapter but does NOT start/connect a CAN channel.
    Copy-Item $dllPath (Join-Path $appPath 'Release/PCANBasic.dll')
    Copy-Item $dllPath (Join-Path $fakePath 'Release/PCANBasic.dll')
    $env:BLUEV8_PCAN_DLL_SMOKE = '1'
    Invoke-QtTest 'fake' $fakePath @('windowsReceiveEvent','windowsNativeDllLoader')
    Invoke-QtTest 'd1' $d1Path @('queueSpsc')
    Copy-Item (Join-Path $appPath 'CMakeCache.txt') (Join-Path $logPath 'app-CMakeCache.txt')
    # Only these application/test binary hashes are retained. The workflow uploads logs,
    # not SDK/Qt DLLs, installers or a distribution package.
    @((Join-Path $appPath 'Release/SavvyCAN.exe'), (Join-Path $fakePath 'Release/bluev8_d2_fake.exe'),
      (Join-Path $d1Path 'Release/bluev8_d1_qt.exe')) | ForEach-Object {
        Get-FileHash -Algorithm SHA256 $_ | Select-Object Path, Hash
    } | ConvertTo-Json | Set-Content -Encoding utf8 (Join-Path $logPath 'build-hashes.json')
} finally {
    Pop-Location
}
