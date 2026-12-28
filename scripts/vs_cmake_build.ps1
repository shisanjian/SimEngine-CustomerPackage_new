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

# ---------------------------------------------------------------------------
# 陈旧构建树自愈（产品目录被“移动/复制”后）：
#   CMakeCache 里记录的是旧绝对路径（build dir / source dir / clang.exe），
#   直接 cmake --build 会报 "CMakeCache.txt directory ... is different" 或
#   找不到 clang++.exe。此处检测到即只清 CMake/Ninja 状态（保留 bin\、config\
#   等产物）后重新 configure，无需手工删 build 目录。
# ---------------------------------------------------------------------------

function Normalize-PathKey([string]$p) {
    if ([string]::IsNullOrWhiteSpace($p)) { return "" }
    $t = $p.Trim().Trim('"').Replace('\', '/')
    while ($t.Length -gt 1 -and $t.EndsWith('/')) { $t = $t.Substring(0, $t.Length - 1) }
    return $t.ToLowerInvariant()
}

function Get-CacheValue([string]$cachePath, [string]$key) {
    $m = Select-String -LiteralPath $cachePath -Pattern ('^' + [regex]::Escape($key) + ':[^=]*=(.*)$') -List
    if ($null -eq $m) { return "" }
    return $m.Matches[0].Groups[1].Value.Trim()
}

function Get-StaleCacheReason([string]$cachePath, [string]$buildDir, [string]$root) {
    $own = ""
    $header = Get-Content -LiteralPath $cachePath -TotalCount 3 -ErrorAction SilentlyContinue |
        Where-Object { $_ -like '# For build in directory:*' }
    if ($header) { $own = ($header -replace '^# For build in directory:\s*', '').Trim() }
    if ($own -and (Normalize-PathKey $own) -ne (Normalize-PathKey $buildDir)) {
        return "cache was generated in '$own'"
    }
    $src = Get-CacheValue $cachePath 'CMAKE_HOME_DIRECTORY'
    if ($src -and (Normalize-PathKey $src) -ne (Normalize-PathKey $root)) {
        return "cache points to source dir '$src'"
    }
    foreach ($k in @('CMAKE_COMMAND', 'CMAKE_CXX_COMPILER', 'CMAKE_MAKE_PROGRAM')) {
        $v = Get-CacheValue $cachePath $k
        if ($v -and ($v -match '^[A-Za-z]:[\\/]' -or $v.StartsWith('/'))) {
            if (-not (Test-Path -LiteralPath $v)) { return "cached $k is missing: $v" }
        }
    }
    return ""
}

function Reset-CmakeState([string]$dir) {
    foreach ($name in @('CMakeCache.txt', 'build.ninja', 'rules.ninja', 'cmake_install.cmake',
                        '.ninja_deps', '.ninja_log', 'CMakeScripts')) {
        $p = Join-Path $dir $name
        if (Test-Path -LiteralPath $p) { Remove-Item -LiteralPath $p -Recurse -Force }
    }
    $cmakeFiles = Join-Path $dir 'CMakeFiles'
    if (Test-Path -LiteralPath $cmakeFiles) { Remove-Item -LiteralPath $cmakeFiles -Recurse -Force }
    Write-Host "Cleaned stale CMake/Ninja state in $dir (bin/ and config/ outputs kept)"
}

function Ensure-CmakeConfigured {
    $cachePath = Join-Path $BuildDir 'CMakeCache.txt'
    if (Test-Path -LiteralPath $cachePath) {
        $reason = Get-StaleCacheReason $cachePath $BuildDir (Get-ProductRoot)
        if ($reason) {
            Write-Host "Stale build tree detected: $reason"
            Write-Host "This happens after moving/copying the product folder; the cache will be rebuilt."
            Reset-CmakeState $BuildDir
            if ($Action -eq 'clean') {
                Write-Host "Cleaned stale build tree in $BuildDir"
                exit 0
            }
        } else {
            return
        }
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

# 工具链自带的 cmake.exe 在 tools\...\mingw64\bin：缓存已存在时不会走上面的配置分支，
# 这里统一前置到 PATH，避免直接调用 cmake 时报 CommandNotFound（VS 生成解决方案时同理由此受益）。
$toolchainBin = Join-Path (Get-ProductRoot) "tools\win32.x86_64\mingw64\bin"
if (Test-Path -LiteralPath $toolchainBin) {
    $env:PATH = "$toolchainBin;$env:PATH"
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
        # simapi 只有头文件。VS 用这个标记判断生成是否成功，不写出来解决方案会计失败。
        $stamp = Join-Path $BuildDir 'simapi.stamp'
        New-Item -ItemType File -Force -Path $stamp | Out-Null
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
