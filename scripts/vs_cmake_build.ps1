param(
    [Parameter(Mandatory = $true)][string]$BuildDir,
    [string]$Target = "",
    [ValidateSet('build', 'clean', 'refresh')][string]$Action = 'build'
)

$ErrorActionPreference = "Stop"

if (-not (Test-Path -LiteralPath $BuildDir)) {
    if ($Action -eq 'clean') {
        Write-Host "No build directory $BuildDir; nothing to clean"
        exit 0
    }
    New-Item -ItemType Directory -Force -Path $BuildDir | Out-Null
}
$BuildDir = (Resolve-Path -LiteralPath $BuildDir).Path

function Get-ProductRoot {
    Split-Path -Parent (Split-Path -Parent $BuildDir)
}

function Ensure-CmakeConfigured {
    if (Test-Path -LiteralPath (Join-Path $BuildDir 'CMakeCache.txt')) {
        return
    }
    if ($Action -eq 'clean') {
        Write-Host "No CMake cache in $BuildDir; nothing to clean"
        exit 0
    }

    $root = Get-ProductRoot
    $mingwBin = Join-Path $root "tools\win32.x86_64\mingw64\bin"
    $clang = Join-Path $mingwBin "clang++.exe"
    $ninja = Join-Path $mingwBin "ninja.exe"
    $toolchain = Join-Path $root "cmake\mingw-clang-toolchain.cmake"
    $omnet = Join-Path $root "third_party\omnetpp-6.0.3"
    $tools = Join-Path $root "tools\win32.x86_64"
    if (-not (Test-Path -LiteralPath $clang) -or -not (Test-Path -LiteralPath $ninja)) {
        throw "Bundled toolchain missing. Extract tools\win32.x86_64 and run scripts\generate_vs2022.bat"
    }

    $bt = 'Release'
    if ($BuildDir -match '(?i)debug') { $bt = 'Debug' }
    $env:PATH = "$mingwBin;$env:PATH"
    Write-Host "CMake cache missing; configuring $bt in $BuildDir ..."
    & cmake -S $root -B $BuildDir -G Ninja `
        "-DCMAKE_BUILD_TYPE=$bt" `
        "-DCMAKE_MAKE_PROGRAM=$ninja" `
        "-DCMAKE_TOOLCHAIN_FILE=$toolchain" `
        "-DOMNETPP_ROOT=$omnet" `
        "-DOMNETPP_TOOLS=$tools"
    if ($LASTEXITCODE -ne 0) {
        throw "cmake configure failed ($LASTEXITCODE). If this persists, run scripts\generate_vs2022.bat"
    }
}

function Invoke-RefreshVsProjects {
    $root = Get-ProductRoot
    $scriptPath = Join-Path $root "scripts\write_vs_makefile_sln.ps1"
    $gdb = Join-Path $root "tools\win32.x86_64\mingw64\bin\gdb.exe"
    $dbg = Join-Path $root "build\vs2022-mingw-debug"
    $rel = Join-Path $root "build\vs2022-mingw"
    if (-not (Test-Path -LiteralPath $scriptPath) -or -not (Test-Path -LiteralPath $gdb)) {
        return
    }
    if (-not (Test-Path -LiteralPath $dbg) -or -not (Test-Path -LiteralPath $rel)) {
        return
    }
    if (-not (Test-Path -LiteralPath (Join-Path $dbg 'CMakeCache.txt'))) { return }
    if (-not (Test-Path -LiteralPath (Join-Path $rel 'CMakeCache.txt'))) { return }
    & $scriptPath -Root $root -BuildDirDebug $dbg -BuildDirRelease $rel -GdbPath $gdb
    if ($LASTEXITCODE -ne 0 -and $null -ne $LASTEXITCODE) {
        throw "write_vs_makefile_sln.ps1 failed ($LASTEXITCODE)"
    }
}

$md5 = [System.Security.Cryptography.MD5]::Create()
$hash = ($md5.ComputeHash([System.Text.Encoding]::UTF8.GetBytes($BuildDir.ToLowerInvariant())) |
    ForEach-Object { $_.ToString('x2') }) -join ''
$mutexName = "Global\SimEngineNinja_$hash"
$mutex = New-Object System.Threading.Mutex($false, $mutexName)
try {
    try {
        [void]$mutex.WaitOne()
    } catch [System.Threading.AbandonedMutexException] {
        # Previous VS/cmake --build crashed; we still own the lock.
    }

    Ensure-CmakeConfigured
    if ($Action -ne 'clean') {
        Invoke-RefreshVsProjects
    }
    if ($Action -eq 'refresh') {
        exit 0
    }

    $cmakeArgs = @('--build', $BuildDir)
    if ($Action -eq 'clean') {
        $cmakeArgs += @('--target', 'clean')
    } else {
        if (-not [string]::IsNullOrWhiteSpace($Target)) {
            $cmakeArgs += @('--target', $Target)
        }
        $cmakeArgs += '-j'
    }
    & cmake @cmakeArgs
    exit $LASTEXITCODE
} finally {
    try { [void]$mutex.ReleaseMutex() } catch { }
    $mutex.Dispose()
}
