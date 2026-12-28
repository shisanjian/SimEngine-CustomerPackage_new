# 跑 GTest 示例和验收协议功能项。默认用 Debug 产物；没有再试 Release。
# 验收项里标了【未通过】的用例会使对应程序返回非零，脚本最后一并退出。
param(
    [string]$BuildDir = ""
)

$ErrorActionPreference = "Stop"
$root = Split-Path -Parent $PSScriptRoot
if ([string]::IsNullOrEmpty($BuildDir)) {
    $debugBin = Join-Path $root "build\vs2022-mingw-debug\bin"
    $releaseBin = Join-Path $root "build\vs2022-mingw\bin"
    if (Test-Path (Join-Path $debugBin "test_gtest_tutorial.exe")) {
        $bin = $debugBin
    } else {
        $bin = $releaseBin
    }
} else {
    $candidate = Join-Path $BuildDir "bin"
    if (Test-Path $candidate) {
        $bin = $candidate
    } else {
        $bin = $BuildDir
    }
}

$mingw = Join-Path $root "tools\win32.x86_64\mingw64\bin"
$env:PATH = "$mingw;$env:PATH"

$names = @(
    "test_gtest_tutorial", "test_gtest_minijson", "test_gtest_wire",
    "test_gtest_acc_event", "test_gtest_acc_plugin", "test_gtest_acc_time",
    "test_gtest_acc_pubsub", "test_gtest_acc_thread", "test_gtest_acc_login",
    "test_gtest_acc_log", "test_gtest_acc_perf"
)
$failed = $false
foreach ($name in $names) {
    $exe = Join-Path $bin ($name + ".exe")
    Write-Host "===== $name ====="
    if (-not (Test-Path $exe)) {
        Write-Host "找不到 $exe"
        Write-Host "先在本目录执行 scripts\generate_vs2022.bat ，或 cmake --build 对应目录。"
        exit 1
    }
    & $exe
    if ($LASTEXITCODE -ne 0) {
        $failed = $true
    }
}

if ($failed) {
    exit 1
}
