# 把 bin 里预编译的 MinGW / OMNeT / OpenSSL DLL 收到 0x10000000 以下，并关掉 ASLR。
# 这些 DLL 出厂基址在 0x180000000 以上，系统再一随机就到 0x7FFxxxxxxxxx。
# 我们自己的模块固定在 0x20000000 一带，两边超过 2GB 时，MinGW 的 32 位伪重定位会直接终止进程。
# 不依赖 Visual Studio 的 editbin。对已经收过基址的文件再跑一次是空操作。
param(
    [Parameter(Mandatory = $true)]
    [string]$BinDir
)

$ErrorActionPreference = 'Stop'
# VS 生成时会带上 LIB=...\lib\um\x64。路径对不上时，Add-Type 用的 C# 编译器把这条搜索路径当成错误。
# 下面这段只是托管代码，不链接本地库，清掉 LIB 即可。
Remove-Item Env:LIB -ErrorAction SilentlyContinue
Remove-Item Env:LIBPATH -ErrorAction SilentlyContinue
Add-Type -TypeDefinition @'
using System;
public static class SimEnginePe {
    public static ulong Add(ulong value, long delta) {
        unchecked { return (ulong)((long)value + delta); }
    }
}
'@

function Read-U16([byte[]]$b, [int]$o) { [BitConverter]::ToUInt16($b, $o) }
function Read-U32([byte[]]$b, [int]$o) { [BitConverter]::ToUInt32($b, $o) }
function Read-U64([byte[]]$b, [int]$o) { [BitConverter]::ToUInt64($b, $o) }

function Get-PeLayout([byte[]]$b, [string]$path) {
    if ($b.Length -lt 0x40) { throw "文件太小: $path" }
    $lfanew = [BitConverter]::ToInt32($b, 0x3C)
    if ($lfanew -le 0 -or ($lfanew + 24) -ge $b.Length) { throw "DOS 头损坏: $path" }
    if ((Read-U32 $b $lfanew) -ne 0x4550) { throw "不是 PE: $path" }
    $coff = $lfanew + 4
    $sections = Read-U16 $b ($coff + 2)
    $optSize = Read-U16 $b ($coff + 16)
    $opt = $coff + 20
    if ((Read-U16 $b $opt) -ne 0x20B) { throw "不是 64 位 PE: $path" }
    $secStart = $opt + $optSize
    $list = New-Object System.Collections.Generic.List[object]
    for ($i = 0; $i -lt $sections; $i++) {
        $o = $secStart + ($i * 40)
        $list.Add([pscustomobject]@{
            VA = Read-U32 $b ($o + 12)
            VirtualSize = Read-U32 $b ($o + 8)
            Raw = Read-U32 $b ($o + 20)
            RawSize = Read-U32 $b ($o + 16)
        }) | Out-Null
    }
    [pscustomobject]@{
        Opt = $opt
        ImageBase = Read-U64 $b ($opt + 24)
        SizeOfImage = Read-U32 $b ($opt + 56)
        DllCharacteristics = Read-U16 $b ($opt + 70)
        Sections = $list
        RelocRva = Read-U32 $b ($opt + 152)
        RelocSize = Read-U32 $b ($opt + 156)
    }
}

function Convert-RvaToOffset($layout, [uint32]$rva) {
    foreach ($s in $layout.Sections) {
        $span = $s.VirtualSize
        if ($s.RawSize -gt $span) { $span = $s.RawSize }
        if ($rva -ge $s.VA -and $rva -lt ($s.VA + $span)) {
            $delta = [uint32]($rva - $s.VA)
            if ($delta -ge $s.RawSize) { return $null }
            return [int]($s.Raw + $delta)
        }
    }
    return $null
}

function Align-64K([uint32]$value) {
    $align = [uint32]65536
    return [uint32]((([uint64]$value + $align - 1) -band (-bnot ([uint64]$align - 1))))
}

function Rebase-OneDll([string]$path, [uint32]$newBase) {
    $b = [System.IO.File]::ReadAllBytes($path)
    $layout = Get-PeLayout $b $path
    $flagsOk = ($layout.DllCharacteristics -band 0x0060) -eq 0
    if ($layout.ImageBase -eq [uint64]$newBase -and $flagsOk) {
        return $false
    }
    if ($layout.RelocSize -lt 8) { throw "没有重定位表，不能改基址: $path" }
    $relocOff = Convert-RvaToOffset $layout $layout.RelocRva
    if ($null -eq $relocOff) { throw "重定位表不在文件里: $path" }
    $delta = [int64]$newBase - [int64]$layout.ImageBase
    $p = $relocOff
    $end = $relocOff + [int]$layout.RelocSize
    while (($p + 8) -le $end) {
        $page = Read-U32 $b $p
        $block = Read-U32 $b ($p + 4)
        if ($block -lt 8 -or ($p + $block) -gt $end) { throw "重定位块损坏: $path" }
        $count = [int](($block - 8) / 2)
        for ($i = 0; $i -lt $count; $i++) {
            $e = Read-U16 $b ($p + 8 + ($i * 2))
            $type = $e -shr 12
            if ($type -eq 0) { continue }
            $rva = [uint32]($page + ($e -band 0x0FFF))
            $fo = Convert-RvaToOffset $layout $rva
            if ($null -eq $fo) { continue }
            if ($type -eq 10) {
                $n = [SimEnginePe]::Add((Read-U64 $b $fo), $delta)
                [Array]::Copy([BitConverter]::GetBytes([uint64]$n), 0, $b, $fo, 8)
            } elseif ($type -eq 3) {
                $n = [SimEnginePe]::Add([uint64](Read-U32 $b $fo), $delta)
                $n32 = [uint32]($n -band 0xFFFFFFFF)
                [Array]::Copy([BitConverter]::GetBytes($n32), 0, $b, $fo, 4)
            } else {
                throw "不认识的重定位类型 ${type}: $path"
            }
        }
        $p += [int]$block
    }
    [Array]::Copy([BitConverter]::GetBytes([uint64]$newBase), 0, $b, ($layout.Opt + 24), 8)
    $ch = [uint16]((Read-U16 $b ($layout.Opt + 70)) -band 0xFF9F)
    [Array]::Copy([BitConverter]::GetBytes($ch), 0, $b, ($layout.Opt + 70), 2)
    $zero = [BitConverter]::GetBytes([uint32]0)
    [Array]::Copy($zero, 0, $b, ($layout.Opt + 64), 4)
    $tmp = "$path.rebase"
    [System.IO.File]::WriteAllBytes($tmp, $b)
    Move-Item -Force -LiteralPath $tmp -Destination $path
    return $true
}

if (-not (Test-Path -LiteralPath $BinDir)) { throw "目录不存在: $BinDir" }
$wanted = @(
    'libgcc_s_seh-1.dll',
    'libstdc++-6.dll',
    'libwinpthread-1.dll',
    'libcrypto-1_1-x64.dll',
    'libssl-1_1-x64.dll'
)
$paths = New-Object System.Collections.Generic.List[string]
foreach ($name in $wanted) {
    $p = Join-Path $BinDir $name
    if (Test-Path -LiteralPath $p) { $paths.Add($p) | Out-Null }
}
Get-ChildItem -LiteralPath $BinDir -Filter 'libopp*.dll' | ForEach-Object {
    if (-not $paths.Contains($_.FullName)) { $paths.Add($_.FullName) | Out-Null }
}
if ($paths.Count -eq 0) { throw "目录里没有要处理的运行库: $BinDir" }

$items = foreach ($p in $paths) {
    $bytes = [System.IO.File]::ReadAllBytes($p)
    $layout = Get-PeLayout $bytes $p
    [pscustomobject]@{
        Path = $p
        Name = [IO.Path]::GetFileName($p)
        Size = (Align-64K $layout.SizeOfImage)
        Old = $layout.ImageBase
    }
}
$items = @($items | Sort-Object Size, Name -Descending)
$cursor = [uint32]0x10000000
foreach ($item in $items) {
    if ($cursor -le $item.Size) { throw "低地址空间不够放 $($item.Name)" }
    $cursor = [uint32]($cursor - $item.Size)
    if ($cursor -lt 0x10000) { throw "基址落到了保留区: $($item.Name)" }
    $changed = Rebase-OneDll $item.Path $cursor
    $verb = 'kept'
    if ($changed) { $verb = 'moved' }
    Write-Output ("{0} {1} 0x{2:X8} -> 0x{3:X8}" -f $verb, $item.Name, $item.Old, $cursor)
}
