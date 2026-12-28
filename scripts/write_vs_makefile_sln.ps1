param(
    [Parameter(Mandatory = $true)][string]$Root,
    [Parameter(Mandatory = $true)][string]$BuildDirDebug,
    [Parameter(Mandatory = $true)][string]$BuildDirRelease,
    [Parameter(Mandatory = $true)][string]$GdbPath
)

$ErrorActionPreference = "Stop"
$Root = (Resolve-Path $Root).Path
$BuildDirDebug = (Resolve-Path $BuildDirDebug).Path
$BuildDirRelease = (Resolve-Path $BuildDirRelease).Path
$GdbPath = (Resolve-Path $GdbPath).Path
$projDir = Join-Path $Root "vs2022"
New-Item -ItemType Directory -Force -Path $projDir | Out-Null
# VS .sln / .vcxproj expect UTF-8 (no BOM) + CRLF
$utf8NoBom = New-Object System.Text.UTF8Encoding $false
$mingwBin = Split-Path $GdbPath -Parent
$incCommon = ""

function Save-TextCrlf([string]$Path, [string]$Text) {
    $normalized = $Text -replace "`r`n", "`n" -replace "`n", "`r`n"
    [System.IO.File]::WriteAllText($Path, $normalized, $utf8NoBom)
}

# Stable, valid GUIDs (do not use C100000x-0000-... style; some VS builds treat them oddly)
$guidFolderType = "{2150E333-8FDC-42A3-9474-1A3956D46DE8}"
$guidFolderLibs = "{6F2A1B10-8C3E-4D91-9A22-11AA00000001}"
$guidFolderPlugins = "{6F2A1B10-8C3E-4D91-9A22-11AA00000002}"
$guidFolderHost = "{6F2A1B10-8C3E-4D91-9A22-11AA00000003}"
# 解决方案虚拟文件夹 Test：嵌套 src/tests 下自动发现的 exe（与 app 分开，避免当宿主启动）
$guidFolderTest = "{6F2A1B10-8C3E-4D91-9A22-11AA00000004}"
# Test 下面的 GTest：名字以 test_gtest_ 开头的工程都放这里
$guidFolderGTest = "{6F2A1B10-8C3E-4D91-9A22-11AA00000005}"
$guidSimfw = "{6F2A1B10-8C3E-4D91-9A22-22BB00000001}"
$guidSimapi = "{6F2A1B10-8C3E-4D91-9A22-22BB00000006}"
$guidSimengine = "{6F2A1B10-8C3E-4D91-9A22-22BB00000002}"
$guidSimHost = "{6F2A1B10-8C3E-4D91-9A22-22BB00000005}"
$guidSolution = "{6F2A1B10-8C3E-4D91-9A22-33CC00000001}"

function New-PluginGuid([string]$name) {
    $known = @{
        'SimEnginePlugin'  = '{6F2A1B10-8C3E-4D91-9A22-22BB00000003}'
        'SampleEchoPlugin' = '{6F2A1B10-8C3E-4D91-9A22-22BB00000004}'
    }
    if ($known.ContainsKey($name)) { return $known[$name] }
    $md5 = [System.Security.Cryptography.MD5]::Create()
    $hash = $md5.ComputeHash([System.Text.Encoding]::UTF8.GetBytes("SimEngine.Plugin.$name"))
    $node = ($hash[10..15] | ForEach-Object { $_.ToString('X2') }) -join ''
    return "{6F2A1B10-8C3E-4D91-9A22-$node}"
}

function Get-CmakeCallBodies([string]$text, [string]$fn) {
    $list = @()
    $re = [regex]::new([regex]::Escape($fn) + '\s*\(', [Text.RegularExpressions.RegexOptions]::IgnoreCase)
    foreach ($m in $re.Matches($text)) {
        $start = $m.Index + $m.Length
        $depth = 1
        $i = $start
        while ($i -lt $text.Length -and $depth -gt 0) {
            $c = $text[$i]
            if ($c -eq '(') { $depth++ }
            elseif ($c -eq ')') { $depth-- }
            $i++
        }
        $body = $text.Substring($start, [Math]::Max(0, ($i - 1) - $start))
        if ($body -match '(?s)^\s*([A-Za-z0-9_]+)(.*)$') {
            $list += [pscustomobject]@{ Name = $Matches[1]; Body = $Matches[2] }
        }
    }
    return $list
}

function Get-DiscoveredPlugins {
    $list = @()
    $cmakeList = Join-Path $Root 'src\plugins\CMakeLists.txt'
    if (-not (Test-Path $cmakeList)) { return $list }

    $text = Get-Content -LiteralPath $cmakeList -Raw
    # if/else 里会对同一个插件写两次 simengine_add_plugin。解决方案里只能留一份。
    $seenPlugin = New-Object 'System.Collections.Generic.HashSet[string]' ([StringComparer]::OrdinalIgnoreCase)
    foreach ($call in @(Get-CmakeCallBodies $text 'simengine_add_plugin')) {
        $name = $call.Name
        if ($seenPlugin.Contains($name)) { continue }
        $body = $call.Body
        $dirName = $name
        if ($body -match 'DIR\s+([A-Za-z0-9_\\/\.\-]+)') {
            $dirName = $Matches[1].Trim().Trim('"')
        }
        $defsD = '_DEBUG'
        $defsR = 'NDEBUG'
        if ($body -match 'OMNETPPLIBS_IMPORT') {
            $defsD = 'OMNETPPLIBS_IMPORT;WITH_NETBUILDER;_DEBUG'
            $defsR = 'OMNETPPLIBS_IMPORT;WITH_NETBUILDER;NDEBUG'
        }

        $dir = Join-Path (Join-Path $Root 'src\plugins') $dirName
        if (-not (Test-Path $dir)) {
            Write-Warning "Plugin ${name}: dir not found $dir"
            continue
        }

        $compile = @(Get-TreeFiles $dir '^\.(cpp|cc|cxx|c)$' @())
        if ($compile.Count -eq 0) {
            Write-Warning "Plugin ${name}: no sources in $dir"
            continue
        }
        $includes = @(Get-TreeFiles $dir '^\.(h|hpp|hh)$' @())

        $list += [pscustomobject]@{
            Name           = $name
            Dir            = $dir
            CompileFiles   = $compile
            IncludeFiles   = $includes
            DefinesDebug   = $defsD
            DefinesRelease = $defsR
            Guid           = (New-PluginGuid $name)
        }
        [void]$seenPlugin.Add($name)
    }

    $usedDirs = New-Object 'System.Collections.Generic.HashSet[string]' ([StringComparer]::OrdinalIgnoreCase)
    foreach ($p in $list) {
        [void]$usedDirs.Add([IO.Path]::GetFileName($p.Dir.TrimEnd('\', '/')))
    }
    $pluginsRoot = Join-Path $Root 'src\plugins'
    if (Test-Path -LiteralPath $pluginsRoot) {
        foreach ($d in @(Get-ChildItem -LiteralPath $pluginsRoot -Directory | Sort-Object Name)) {
            if ($usedDirs.Contains($d.Name)) { continue }
            $compile = @(Get-TreeFiles $d.FullName '^\.(cpp|cc|cxx|c)$' @())
            if ($compile.Count -eq 0) { continue }
            $includes = @(Get-TreeFiles $d.FullName '^\.(h|hpp|hh)$' @())
            $list += [pscustomobject]@{
                Name           = $d.Name
                Dir            = $d.FullName
                CompileFiles   = $compile
                IncludeFiles   = $includes
                DefinesDebug   = '_DEBUG'
                DefinesRelease = 'NDEBUG'
                Guid           = (New-PluginGuid $d.Name)
            }
            [void]$usedDirs.Add($d.Name)
        }
    }
    return $list
}

function New-LibGuid([string]$name) {
    $known = @{
        'simfw'     = $guidSimfw
        'simengine' = $guidSimengine
    }
    if ($known.ContainsKey($name)) { return $known[$name] }
    $md5 = [System.Security.Cryptography.MD5]::Create()
    $hash = $md5.ComputeHash([System.Text.Encoding]::UTF8.GetBytes("SimEngine.Lib.$name"))
    $node = ($hash[10..15] | ForEach-Object { $_.ToString('X2') }) -join ''
    return "{6F2A1B10-8C3E-4D91-9A22-$node}"
}

function New-AppGuid([string]$name) {
    if ($name -eq 'SimHost' -or $name -eq 'simhost') { return $guidSimHost }
    $md5 = [System.Security.Cryptography.MD5]::Create()
    $hash = $md5.ComputeHash([System.Text.Encoding]::UTF8.GetBytes("SimEngine.App.$name"))
    $node = ($hash[10..15] | ForEach-Object { $_.ToString('X2') }) -join ''
    return "{6F2A1B10-8C3E-4D91-9A22-$node}"
}

function New-TestGuid([string]$name) {
    $md5 = [System.Security.Cryptography.MD5]::Create()
    $hash = $md5.ComputeHash([System.Text.Encoding]::UTF8.GetBytes("SimEngine.Test.$name"))
    $node = ($hash[10..15] | ForEach-Object { $_.ToString('X2') }) -join ''
    return "{6F2A1B10-8C3E-4D91-9A22-$node}"
}

# 从测试目录的 CMakeLists 取出可执行目标名。没有则返回空。
function Get-TestTargetName([string]$text) {
    if ([string]::IsNullOrWhiteSpace($text)) { return $null }
    if ($text -match 'simengine_add_acceptance_engine\s*\(\s*([A-Za-z0-9_]+)') { return $Matches[1] }
    if ($text -match 'simengine_add_gtest\s*\(\s*([A-Za-z0-9_]+)') { return $Matches[1] }
    if ($text -match 'simengine_add_executable\s*\(\s*([A-Za-z0-9_]+)') { return $Matches[1] }
    if ($text -match 'add_executable\s*\(\s*([A-Za-z0-9_]+)') { return $Matches[1] }
    return $null
}

# 一个带 CMake 测试目标的目录对应一个可 F5 的 Makefile 工程。
function New-DiscoveredTest([System.IO.DirectoryInfo]$d) {
    $compile = @(Get-TreeFiles $d.FullName '^\.(cpp|cc|cxx|c)$' @())
    $includes = @(Get-TreeFiles $d.FullName '^\.(h|hpp|hh)$' @())
    $name = $d.Name
    $defsD = '_DEBUG'
    $defsR = 'NDEBUG'
    $text = ''
    $cm = Join-Path $d.FullName 'CMakeLists.txt'
    if (Test-Path -LiteralPath $cm) {
        $text = Get-Content -LiteralPath $cm -Raw
        $found = Get-TestTargetName $text
        if ($found) { $name = $found }
        # 链了 OMNeT++ 头的测试必须 dllimport，并与 SDK 的 WITH_NETBUILDER 一致
        if ($text -match 'OMNETPPLIBS_IMPORT' -or $text -match 'engine_test\.cmake') {
            $defsD = 'OMNETPPLIBS_IMPORT;WITH_NETBUILDER;_DEBUG'
            $defsR = 'OMNETPPLIBS_IMPORT;WITH_NETBUILDER;NDEBUG'
        }
    }
    # 验收探针在上一级 engine/，三个内核测试共用。放进工程里才能对它下断点。
    if ($text -match 'engine_test\.cmake' -and $d.Parent) {
        $engine = Join-Path $d.Parent.FullName 'engine'
        $support = Join-Path $d.Parent.FullName 'support'
        if (Test-Path -LiteralPath $engine) {
            $compile += @(Get-TreeFiles $engine '^\.(cpp|cc|cxx|c)$' @())
            $includes += @(Get-TreeFiles $engine '^\.(h|hpp|hh)$' @())
        }
        if (Test-Path -LiteralPath $support) {
            $includes += @(Get-TreeFiles $support '^\.(h|hpp|hh)$' @())
        }
    }
    if ($compile.Count -eq 0) { return $null }
    return [pscustomobject]@{
        Name           = $name
        Dir            = $d.FullName
        CompileFiles   = $compile
        IncludeFiles   = $includes
        DefinesDebug   = $defsD
        DefinesRelease = $defsR
        Guid           = (New-TestGuid $name)
    }
}

# 扫描 src/tests 下一层子目录，生成 VS「Test」文件夹里的 Makefile 工程。
# 目录自己有测试目标时，一个目录一个工程。目录只做 add_subdirectory（验收的 gtest）
# 时，每个子目录各成为一个工程，启动项是真正的 exe，而不是不存在的 gtest.exe。
# GUID 由 "SimEngine.Test.<名字>" 的 MD5 稳定生成，增删其它测试不会改已有 GUID。
function Get-DiscoveredTests {
    $list = @()
    $testsRoot = Join-Path $Root 'src\tests'
    if (-not (Test-Path -LiteralPath $testsRoot)) { return $list }
    foreach ($d in @(Get-ChildItem -LiteralPath $testsRoot -Directory | Sort-Object Name)) {
        $cm = Join-Path $d.FullName 'CMakeLists.txt'
        $text = ''
        if (Test-Path -LiteralPath $cm) { $text = Get-Content -LiteralPath $cm -Raw }
        $ownTarget = Get-TestTargetName $text
        if (-not $ownTarget -and $text -match 'add_subdirectory') {
            foreach ($child in @(Get-ChildItem -LiteralPath $d.FullName -Directory | Sort-Object Name)) {
                $childCm = Join-Path $child.FullName 'CMakeLists.txt'
                if (-not (Test-Path -LiteralPath $childCm)) { continue }
                $childText = Get-Content -LiteralPath $childCm -Raw
                if (-not (Get-TestTargetName $childText)) { continue }
                $item = New-DiscoveredTest $child
                if ($null -ne $item) { $list += $item }
            }
            continue
        }
        $item = New-DiscoveredTest $d
        if ($null -ne $item) { $list += $item }
    }
    return $list
}

function Get-DiscoveredApps {
    $list = @()
    $appsRoot = Join-Path $Root 'src\apps'
    if (-not (Test-Path -LiteralPath $appsRoot)) { return $list }
    foreach ($d in @(Get-ChildItem -LiteralPath $appsRoot -Directory | Sort-Object Name)) {
        if ($d.Name -eq 'simhost') { continue }
        $compile = @(Get-TreeFiles $d.FullName '^\.(cpp|cc|cxx|c)$' @())
        if ($compile.Count -eq 0) { continue }
        $includes = @(Get-TreeFiles $d.FullName '^\.(h|hpp|hh)$' @())
        $name = $d.Name
        $cm = Join-Path $d.FullName 'CMakeLists.txt'
        if (Test-Path -LiteralPath $cm) {
            $text = Get-Content -LiteralPath $cm -Raw
            if ($text -match 'add_executable\s*\(\s*([A-Za-z0-9_]+)') {
                $exe = $Matches[1]
                if ($exe -ne 'SimHost') { $name = $exe }
            }
        }
        $list += [pscustomobject]@{
            Name           = $name
            Dir            = $d.FullName
            CompileFiles   = $compile
            IncludeFiles   = $includes
            DefinesDebug   = '_DEBUG'
            DefinesRelease = 'NDEBUG'
            Guid           = (New-AppGuid $name)
        }
    }
    return $list
}

function Get-TreeFiles {
    param(
        [string]$Dir,
        [string]$ExtRegex,
        [string[]]$ExcludeRegex = @()
    )
    if (-not (Test-Path -LiteralPath $Dir)) { return @() }
    $files = @(Get-ChildItem -LiteralPath $Dir -Recurse -File | Where-Object {
            $ok = $_.Extension -match $ExtRegex
            if ($ok) {
                foreach ($re in $ExcludeRegex) {
                    if ($_.FullName -match $re) { $ok = $false; break }
                }
            }
            $ok
        } | Sort-Object FullName | ForEach-Object { $_.FullName })
    return $files
}

function New-FilterGuid([string]$name) {
    $md5 = [System.Security.Cryptography.MD5]::Create()
    $hash = $md5.ComputeHash([System.Text.Encoding]::UTF8.GetBytes("SimEngine.Filter.$name"))
    $h = ($hash | ForEach-Object { $_.ToString('x2') }) -join ''
    return "{$($h.Substring(0,8))-$($h.Substring(8,4))-4$($h.Substring(13,3))-8$($h.Substring(16,3))-$($h.Substring(20,12))}"
}

function Get-RelDirFilter([string]$file) {
    $full = [IO.Path]::GetFullPath($file)
    $rootFull = [IO.Path]::GetFullPath($Root)
    if (-not $full.StartsWith($rootFull, [StringComparison]::OrdinalIgnoreCase)) {
        return 'Other'
    }
    $rel = $full.Substring($rootFull.Length).TrimStart('\', '/')
    $dir = [IO.Path]::GetDirectoryName($rel)
    if ([string]::IsNullOrEmpty($dir)) { return 'Other' }
    $dir = $dir -replace '/', '\'
    # src\models\platform\Foo.cc → models\platform
    if ($dir.StartsWith('src\models', [StringComparison]::OrdinalIgnoreCase)) {
        return $dir.Substring(4)
    }
    # src\libs\simengine\adapter\Foo.cpp → adapter（工程本身已是 simengine）
    if ($dir.StartsWith('src\libs\', [StringComparison]::OrdinalIgnoreCase)) {
        $rest = $dir.Substring(9)
        $slash = $rest.IndexOf('\')
        if ($slash -lt 0) { return $rest }
        return $rest.Substring($slash + 1)
    }
    if ($dir.StartsWith('src\include\', [StringComparison]::OrdinalIgnoreCase)) {
        return $dir.Substring(13)
    }
    if ($dir.StartsWith('src\plugins\', [StringComparison]::OrdinalIgnoreCase)) {
        $rest = $dir.Substring(12)
        $slash = $rest.IndexOf('\')
        if ($slash -lt 0) { return $rest }
        return $rest.Substring($slash + 1)
    }
    if ($dir.StartsWith('src\apps\', [StringComparison]::OrdinalIgnoreCase)) {
        $rest = $dir.Substring(9)
        $slash = $rest.IndexOf('\')
        if ($slash -lt 0) { return $rest }
        return $rest.Substring($slash + 1)
    }
    if ($dir.StartsWith('src\tests\', [StringComparison]::OrdinalIgnoreCase)) {
        $rest = $dir.Substring(10)
        $slash = $rest.IndexOf('\')
        if ($slash -lt 0) { return $rest }
        return $rest.Substring($slash + 1)
    }
    if ($dir.StartsWith('src\', [StringComparison]::OrdinalIgnoreCase)) {
        return $dir.Substring(4)
    }
    return $dir
}

function Add-FilterAncestors([System.Collections.Generic.HashSet[string]]$set, [string]$filter) {
    if ([string]::IsNullOrWhiteSpace($filter)) { return }
    $acc = $null
    foreach ($part in ($filter -split '[\\/]')) {
        if ([string]::IsNullOrWhiteSpace($part)) { continue }
        if ($null -eq $acc) { $acc = $part } else { $acc = "$acc\$part" }
        [void]$set.Add($acc)
    }
}

function Write-VcxprojFilters([string]$vcxPath, [string[]]$filterNames, [string]$itemXml) {
    $filterItems = ($filterNames | Sort-Object | ForEach-Object {
        $g = New-FilterGuid $_
        "    <Filter Include=`"$_`">`r`n      <UniqueIdentifier>$g</UniqueIdentifier>`r`n    </Filter>"
    }) -join "`r`n"
    $xml = @"
<?xml version="1.0" encoding="utf-8"?>
<Project ToolsVersion="4.0" xmlns="http://schemas.microsoft.com/developer/msbuild/2003">
  <ItemGroup>
$filterItems
  </ItemGroup>
$itemXml
</Project>
"@
    Save-TextCrlf $vcxPath $xml
}

function Get-LibDefines([string]$name) {
    $known = @{
        'simfw'     = @{ D = 'SIMFW_BUILD;_DEBUG'; R = 'SIMFW_BUILD;NDEBUG' }
        'simengine' = @{ D = 'SIMENGINE_BUILD;OMNETPPLIBS_IMPORT;WITH_NETBUILDER;_DEBUG'; R = 'SIMENGINE_BUILD;OMNETPPLIBS_IMPORT;WITH_NETBUILDER;NDEBUG' }
    }
    if ($known.ContainsKey($name)) { return $known[$name] }
    # 主机登录库和显控库共用 SIMSESSION_BUILD，导出宏相同。
    if ($name -eq 'simsession_host') {
        return @{ D = 'SIMSESSION_BUILD;_DEBUG'; R = 'SIMSESSION_BUILD;NDEBUG' }
    }
    $u = $name.ToUpperInvariant()
    return @{ D = "${u}_BUILD;_DEBUG"; R = "${u}_BUILD;NDEBUG" }
}

function Get-DiscoveredLibs {
    $list = @()
    $libsRoot = Join-Path $Root 'src\libs'
    if (-not (Test-Path -LiteralPath $libsRoot)) { return $list }

    $ordered = New-Object System.Collections.Generic.List[string]
    foreach ($preferred in @('simfw', 'simengine')) {
        if (Test-Path -LiteralPath (Join-Path $libsRoot $preferred)) {
            $ordered.Add($preferred)
        }
    }
    Get-ChildItem -LiteralPath $libsRoot -Directory | Sort-Object Name | ForEach-Object {
        if (-not $ordered.Contains($_.Name)) { $ordered.Add($_.Name) }
    }

    foreach ($name in $ordered) {
        $dir = Join-Path $libsRoot $name
        $exclude = @('[\\/]opp_common[\\/]')
        $compile = @(Get-TreeFiles $dir '^\.(cpp|cc|cxx|c)$' $exclude)
        $includes = @(Get-TreeFiles $dir '^\.(h|hpp|hh)$' $exclude)
        $none = @()
        if ($name -eq 'simengine') {
            $modelDir = Join-Path $Root 'src\models'
            $compile += @(Get-TreeFiles $modelDir '^\.(cc|cpp|cxx|c)$' @())
            $includes += @(Get-TreeFiles $modelDir '^\.(h|hpp|hh)$' @())
        }
        if ($compile.Count -eq 0) {
            Write-Warning "Lib ${name}: no sources in $dir"
            continue
        }
        $defs = Get-LibDefines $name
        $list += [pscustomobject]@{
            Name           = $name
            Dir            = $dir
            CompileFiles   = $compile
            IncludeFiles   = $includes
            NoneFiles      = $none
            DefinesDebug   = $defs.D
            DefinesRelease = $defs.R
            Guid           = (New-LibGuid $name)
        }
    }
    # 主机登录库和显控库共用 src/libs/simsession 的源文件，目录扫描只会得到 simsession。
    $session = $list | Where-Object { $_.Name -eq 'simsession' } | Select-Object -First 1
    if ($null -ne $session) {
        $hostDefs = Get-LibDefines 'simsession_host'
        $list += [pscustomobject]@{
            Name           = 'simsession_host'
            Dir            = $session.Dir
            CompileFiles   = $session.CompileFiles
            IncludeFiles   = $session.IncludeFiles
            NoneFiles      = $session.NoneFiles
            DefinesDebug   = $hostDefs.D
            DefinesRelease = $hostDefs.R
            Guid           = (New-LibGuid 'simsession_host')
        }
    }
    return $list
}

function Write-MakefileVcxproj {
    param(
        [string]$FileBaseName,
        [string]$DisplayName,
        [string]$Guid,
        [string]$CmakeTarget,
        [string]$OutDebug,
        [string]$OutRelease,
        [string]$DefinesDebug,
        [string]$DefinesRelease,
        [string[]]$CompileFiles,
        [string[]]$IncludeFiles,
        [string[]]$NoneFiles,
        [string]$DependsOnFile = "",
        [string]$DependsOnGuid = "",
        [switch]$IsStartup,
        # 测试 exe：写入调试命令与工作目录 bin/（F5 能加载同目录 DLL，cMessage 测试还能找到 ../config/ned）
        [switch]$WriteDebugger,
        [switch]$HeaderOnly
    )

    if ($HeaderOnly) {
        # 头文件工程也要按磁盘同步 VS 列表，否则删掉的 .h 会留在解决方案里。
        $lockPs = "powershell -NoProfile -ExecutionPolicy Bypass -File `"$Root\scripts\vs_cmake_build.ps1`""
        $buildD = "$lockPs -BuildDir `"$BuildDirDebug`" -Action refresh"
        $rebuildD = $buildD
        $cleanD = "exit /b 0"
        $buildR = "$lockPs -BuildDir `"$BuildDirRelease`" -Action refresh"
        $rebuildR = $buildR
        $cleanR = "exit /b 0"
    } else {
        # 同一 Ninja 目录不能并行跑多个 cmake --build（VS 生成解决方案会同时编各工程）。
        $lockPs = "powershell -NoProfile -ExecutionPolicy Bypass -File `"$Root\scripts\vs_cmake_build.ps1`""
        $buildD = "$lockPs -BuildDir `"$BuildDirDebug`" -Target $CmakeTarget"
        $rebuildD = $buildD
        $cleanD = "$lockPs -BuildDir `"$BuildDirDebug`" -Action clean"
        $buildR = "$lockPs -BuildDir `"$BuildDirRelease`" -Target $CmakeTarget"
        $rebuildR = $buildR
        $cleanR = "$lockPs -BuildDir `"$BuildDirRelease`" -Action clean"
    }

    $filterSet = New-Object 'System.Collections.Generic.HashSet[string]' ([StringComparer]::OrdinalIgnoreCase)
    $projRefXml = ""
    if (-not [string]::IsNullOrWhiteSpace($DependsOnFile) -and -not [string]::IsNullOrWhiteSpace($DependsOnGuid)) {
        $projRefXml = @"
  <ItemGroup>
    <ProjectReference Include="$DependsOnFile">
      <Project>$DependsOnGuid</Project>
      <ReferenceOutputAssembly>false</ReferenceOutputAssembly>
    </ProjectReference>
  </ItemGroup>
"@
    }
    # Makefile 工程必须逐文件写 Filter，通配符会把文件平铺到工程根下。
    $clCompile = ($CompileFiles | ForEach-Object {
        $filt = Get-RelDirFilter $_
        Add-FilterAncestors $filterSet $filt
        "    <ClCompile Include=`"$_`">`r`n      <Filter>$filt</Filter>`r`n    </ClCompile>"
    }) -join "`r`n"
    $clInclude = ($IncludeFiles | ForEach-Object {
        $filt = Get-RelDirFilter $_
        Add-FilterAncestors $filterSet $filt
        "    <ClInclude Include=`"$_`">`r`n      <Filter>$filt</Filter>`r`n    </ClInclude>"
    }) -join "`r`n"
    $filterItemXml = @"
  <ItemGroup>
$clCompile
  </ItemGroup>
  <ItemGroup>
$clInclude
  </ItemGroup>
"@

    $debugDebugger = ""
    $releaseDebugger = ""
    $dbgCmd = ""
    $relCmd = ""
    if ($IsStartup) {
        $dbgCmd = "$BuildDirDebug\bin\SimHost.exe"
        $relCmd = "$BuildDirRelease\bin\SimHost.exe"
    } elseif ($WriteDebugger) {
        $dbgCmd = $OutDebug
        $relCmd = $OutRelease
    }
    if (-not [string]::IsNullOrWhiteSpace($dbgCmd)) {
        $debugDebugger = @"
    <LocalDebuggerCommand>$dbgCmd</LocalDebuggerCommand>
    <LocalDebuggerWorkingDirectory>$BuildDirDebug\bin</LocalDebuggerWorkingDirectory>
    <LocalDebuggerDebuggerType>NativeOnly</LocalDebuggerDebuggerType>
    <DebuggerFlavor>WindowsLocalDebugger</DebuggerFlavor>
    <LocalDebuggerEnvironment>SIMENGINE_KEEP_CONSOLE=1
PATH=$mingwBin;`$(LocalDebuggerEnvironment)</LocalDebuggerEnvironment>
"@
        $releaseDebugger = @"
    <LocalDebuggerCommand>$relCmd</LocalDebuggerCommand>
    <LocalDebuggerWorkingDirectory>$BuildDirRelease\bin</LocalDebuggerWorkingDirectory>
    <DebuggerFlavor>WindowsLocalDebugger</DebuggerFlavor>
    <LocalDebuggerEnvironment>SIMENGINE_KEEP_CONSOLE=1
PATH=$mingwBin;`$(LocalDebuggerEnvironment)</LocalDebuggerEnvironment>
"@
    }

    $vcx = @"
<?xml version="1.0" encoding="utf-8"?>
<Project DefaultTargets="Build" xmlns="http://schemas.microsoft.com/developer/msbuild/2003">
  <ItemGroup Label="ProjectConfigurations">
    <ProjectConfiguration Include="Debug|x64">
      <Configuration>Debug</Configuration>
      <Platform>x64</Platform>
    </ProjectConfiguration>
    <ProjectConfiguration Include="Release|x64">
      <Configuration>Release</Configuration>
      <Platform>x64</Platform>
    </ProjectConfiguration>
  </ItemGroup>
  <PropertyGroup Label="Globals">
    <VCProjectVersion>17.0</VCProjectVersion>
    <ProjectGuid>$Guid</ProjectGuid>
    <Keyword>MakeFileProj</Keyword>
    <WindowsTargetPlatformVersion>10.0</WindowsTargetPlatformVersion>
    <ProjectName>$DisplayName</ProjectName>
    <BuildInParallel>false</BuildInParallel>
  </PropertyGroup>
  <Import Project="`$(VCTargetsPath)\Microsoft.Cpp.Default.props" />
  <PropertyGroup Condition="'`$(Configuration)|`$(Platform)'=='Debug|x64'" Label="Configuration">
    <ConfigurationType>Makefile</ConfigurationType>
    <UseDebugLibraries>true</UseDebugLibraries>
    <PlatformToolset>v143</PlatformToolset>
  </PropertyGroup>
  <PropertyGroup Condition="'`$(Configuration)|`$(Platform)'=='Release|x64'" Label="Configuration">
    <ConfigurationType>Makefile</ConfigurationType>
    <UseDebugLibraries>false</UseDebugLibraries>
    <PlatformToolset>v143</PlatformToolset>
  </PropertyGroup>
  <Import Project="`$(VCTargetsPath)\Microsoft.Cpp.props" />
  <PropertyGroup Condition="'`$(Configuration)|`$(Platform)'=='Debug|x64'">
    <NMakeBuildCommandLine>$buildD</NMakeBuildCommandLine>
    <NMakeReBuildCommandLine>$rebuildD</NMakeReBuildCommandLine>
    <NMakeCleanCommandLine>$cleanD</NMakeCleanCommandLine>
    <NMakeOutput>$OutDebug</NMakeOutput>
    <NMakePreprocessorDefinitions>$DefinesDebug</NMakePreprocessorDefinitions>
    <NMakeIncludeSearchPath>$incCommon</NMakeIncludeSearchPath>
    <OutDir>$BuildDirDebug\</OutDir>
    <IntDir>$BuildDirDebug\int\$FileBaseName\Debug\</IntDir>
$debugDebugger
  </PropertyGroup>
  <PropertyGroup Condition="'`$(Configuration)|`$(Platform)'=='Release|x64'">
    <NMakeBuildCommandLine>$buildR</NMakeBuildCommandLine>
    <NMakeReBuildCommandLine>$rebuildR</NMakeReBuildCommandLine>
    <NMakeCleanCommandLine>$cleanR</NMakeCleanCommandLine>
    <NMakeOutput>$OutRelease</NMakeOutput>
    <NMakePreprocessorDefinitions>$DefinesRelease</NMakePreprocessorDefinitions>
    <NMakeIncludeSearchPath>$incCommon</NMakeIncludeSearchPath>
    <OutDir>$BuildDirRelease\</OutDir>
    <IntDir>$BuildDirRelease\int\$FileBaseName\Release\</IntDir>
$releaseDebugger
  </PropertyGroup>
  <ItemGroup>
$clCompile
  </ItemGroup>
  <ItemGroup>
$clInclude
  </ItemGroup>
$projRefXml
  <ItemGroup>
    <Natvis Include="libstdcxx.natvis" />
  </ItemGroup>
  <Import Project="`$(VCTargetsPath)\Microsoft.Cpp.targets" />
</Project>
"@

    Save-TextCrlf (Join-Path $projDir "$FileBaseName.vcxproj") $vcx
    Write-Host "Wrote $FileBaseName.vcxproj"
    if ($filterSet.Count -gt 0) {
        Write-VcxprojFilters (Join-Path $projDir "$FileBaseName.vcxproj.filters") (@($filterSet) | Sort-Object) $filterItemXml
        Write-Host "Wrote $FileBaseName.vcxproj.filters"
    }

    if ($IsStartup -or $WriteDebugger) {
        $userDbg = if ($IsStartup) { "$BuildDirDebug\bin\SimHost.exe" } else { $OutDebug }
        $userRel = if ($IsStartup) { "$BuildDirRelease\bin\SimHost.exe" } else { $OutRelease }
        $user = @"
<?xml version="1.0" encoding="utf-8"?>
<Project ToolsVersion="Current" xmlns="http://schemas.microsoft.com/developer/msbuild/2003">
  <PropertyGroup Condition="'`$(Configuration)|`$(Platform)'=='Debug|x64'">
    <LocalDebuggerCommand>$userDbg</LocalDebuggerCommand>
    <LocalDebuggerWorkingDirectory>$BuildDirDebug\bin</LocalDebuggerWorkingDirectory>
    <LocalDebuggerDebuggerType>NativeOnly</LocalDebuggerDebuggerType>
    <DebuggerFlavor>WindowsLocalDebugger</DebuggerFlavor>
    <LocalDebuggerEnvironment>SIMENGINE_KEEP_CONSOLE=1
PATH=$mingwBin;`$(LocalDebuggerEnvironment)</LocalDebuggerEnvironment>
  </PropertyGroup>
  <PropertyGroup Condition="'`$(Configuration)|`$(Platform)'=='Release|x64'">
    <LocalDebuggerCommand>$userRel</LocalDebuggerCommand>
    <LocalDebuggerWorkingDirectory>$BuildDirRelease\bin</LocalDebuggerWorkingDirectory>
    <DebuggerFlavor>WindowsLocalDebugger</DebuggerFlavor>
    <LocalDebuggerEnvironment>SIMENGINE_KEEP_CONSOLE=1
PATH=$mingwBin;`$(LocalDebuggerEnvironment)</LocalDebuggerEnvironment>
  </PropertyGroup>
</Project>
"@
        Save-TextCrlf (Join-Path $projDir "$FileBaseName.vcxproj.user") $user
    }
}

$discoveredPlugins = @(Get-DiscoveredPlugins)
$discoveredLibs = @(Get-DiscoveredLibs)
$discoveredApps = @(Get-DiscoveredApps)
$discoveredTests = @(Get-DiscoveredTests)

$incParts = New-Object System.Collections.Generic.List[string]
[void]$incParts.Add("$Root\src\include")
[void]$incParts.Add("$Root\src\models")
[void]$incParts.Add("$Root\third_party\eventpp\include")
[void]$incParts.Add("$Root\third_party\omnetpp-6.0.3\include")
[void]$incParts.Add("$Root\third_party\googletest\googletest\include")
$libsRoot = Join-Path $Root 'src\libs'
if (Test-Path -LiteralPath $libsRoot) {
    Get-ChildItem -LiteralPath $libsRoot -Directory | ForEach-Object {
        [void]$incParts.Add($_.FullName)
        $incDir = Join-Path $_.FullName 'include'
        if (Test-Path -LiteralPath $incDir) { [void]$incParts.Add($incDir) }
    }
}
$pluginsRoot = Join-Path $Root 'src\plugins'
if (Test-Path -LiteralPath $pluginsRoot) {
    Get-ChildItem -LiteralPath $pluginsRoot -Directory | ForEach-Object {
        [void]$incParts.Add($_.FullName)
    }
}
$appsRootInc = Join-Path $Root 'src\apps'
if (Test-Path -LiteralPath $appsRootInc) {
    Get-ChildItem -LiteralPath $appsRootInc -Directory | ForEach-Object {
        [void]$incParts.Add($_.FullName)
    }
}
$testsRootInc = Join-Path $Root 'src\tests'
if (Test-Path -LiteralPath $testsRootInc) {
    Get-ChildItem -LiteralPath $testsRootInc -Directory | ForEach-Object {
        [void]$incParts.Add($_.FullName)
    }
}
$incCommon = ($incParts | Select-Object -Unique) -join ';'

$simapiHeaders = @(Get-TreeFiles (Join-Path $Root 'src\include\simapi') '^\.(h|hpp|hh)$' @())
$hostDir = Join-Path $Root 'src\apps\simhost'
$hostCompile = @(Get-TreeFiles $hostDir '^\.(cpp|cc|cxx|c)$' @())
$hostInclude = @(Get-TreeFiles $hostDir '^\.(h|hpp|hh)$' @())

$fp = New-Object System.Collections.Generic.List[string]
[void]$fp.Add("layout:explicit-v4")
[void]$fp.Add("dbg:$BuildDirDebug")
[void]$fp.Add("rel:$BuildDirRelease")
foreach ($f in $simapiHeaders) { [void]$fp.Add("sa:$f") }
foreach ($lib in $discoveredLibs) {
    [void]$fp.Add("lib:$($lib.Name)")
    foreach ($f in @($lib.CompileFiles)) { [void]$fp.Add("c:$f") }
    foreach ($f in @($lib.IncludeFiles)) { [void]$fp.Add("i:$f") }
}
foreach ($plug in $discoveredPlugins) {
    [void]$fp.Add("plug:$($plug.Name)")
    foreach ($f in @($plug.CompileFiles)) { [void]$fp.Add("c:$f") }
    foreach ($f in @($plug.IncludeFiles)) { [void]$fp.Add("i:$f") }
}
foreach ($app in $discoveredApps) {
    [void]$fp.Add("app:$($app.Name)")
    foreach ($f in @($app.CompileFiles)) { [void]$fp.Add("c:$f") }
    foreach ($f in @($app.IncludeFiles)) { [void]$fp.Add("i:$f") }
}
foreach ($test in $discoveredTests) {
    [void]$fp.Add("test:$($test.Name)")
    foreach ($f in @($test.CompileFiles)) { [void]$fp.Add("c:$f") }
    foreach ($f in @($test.IncludeFiles)) { [void]$fp.Add("i:$f") }
}
foreach ($f in $hostCompile) { [void]$fp.Add("hc:$f") }
foreach ($f in $hostInclude) { [void]$fp.Add("hi:$f") }
foreach ($rel in @('src\apps', 'src\libs', 'src\plugins', 'src\models', 'src\include', 'src\tests')) {
    $tree = Join-Path $Root $rel
    [void]$fp.Add("tree:$rel")
    if (Test-Path -LiteralPath $tree) {
        Get-ChildItem -LiteralPath $tree -Directory -Recurse -ErrorAction SilentlyContinue | ForEach-Object {
            [void]$fp.Add("d:$($_.FullName)")
        }
    }
}
$fpText = ($fp | Sort-Object) -join "`n"
$sha = [System.Security.Cryptography.SHA256]::Create()
$fpHash = ($sha.ComputeHash([System.Text.Encoding]::UTF8.GetBytes($fpText)) | ForEach-Object { $_.ToString('x2') }) -join ''
$stampPath = Join-Path $projDir 'vs_sync.stamp'

$keepVcx = New-Object 'System.Collections.Generic.HashSet[string]' ([StringComparer]::OrdinalIgnoreCase)
[void]$keepVcx.Add('simapi.vcxproj')
[void]$keepVcx.Add('SimHost.vcxproj')
foreach ($lib in $discoveredLibs) { [void]$keepVcx.Add("$($lib.Name).vcxproj") }
foreach ($plug in $discoveredPlugins) { [void]$keepVcx.Add("$($plug.Name).vcxproj") }
foreach ($app in $discoveredApps) { [void]$keepVcx.Add("$($app.Name).vcxproj") }
foreach ($test in $discoveredTests) { [void]$keepVcx.Add("$($test.Name).vcxproj") }

function Add-PathSet([System.Collections.Generic.HashSet[string]]$set, $files) {
    foreach ($f in @($files)) {
        if ([string]::IsNullOrWhiteSpace($f)) { continue }
        [void]$set.Add([IO.Path]::GetFullPath($f))
    }
}

function Get-ExpectedVcxFiles([string]$vcxName) {
    $set = New-Object 'System.Collections.Generic.HashSet[string]' ([StringComparer]::OrdinalIgnoreCase)
    $base = [IO.Path]::GetFileNameWithoutExtension($vcxName)
    if ($base -eq 'simapi') {
        Add-PathSet $set $simapiHeaders
        return $set
    }
    if ($base -eq 'SimHost') {
        Add-PathSet $set $hostCompile
        Add-PathSet $set $hostInclude
        return $set
    }
    foreach ($lib in $discoveredLibs) {
        if ($lib.Name -eq $base) {
            Add-PathSet $set $lib.CompileFiles
            Add-PathSet $set $lib.IncludeFiles
            return $set
        }
    }
    foreach ($plug in $discoveredPlugins) {
        if ($plug.Name -eq $base) {
            Add-PathSet $set $plug.CompileFiles
            Add-PathSet $set $plug.IncludeFiles
            return $set
        }
    }
    foreach ($app in $discoveredApps) {
        if ($app.Name -eq $base) {
            Add-PathSet $set $app.CompileFiles
            Add-PathSet $set $app.IncludeFiles
            return $set
        }
    }
    foreach ($test in $discoveredTests) {
        if ($test.Name -eq $base) {
            Add-PathSet $set $test.CompileFiles
            Add-PathSet $set $test.IncludeFiles
            return $set
        }
    }
    return $set
}

function Test-HasStaleVsProjects {
    $slnCheck = Join-Path $Root 'SimEngine.sln'
    if (Test-Path -LiteralPath $slnCheck) {
        $raw = Get-Content -LiteralPath $slnCheck -Raw -ErrorAction SilentlyContinue
        if ($raw) {
            foreach ($m in [regex]::Matches($raw, 'vs2022\\([A-Za-z0-9_\-]+)\.vcxproj')) {
                $name = $m.Groups[1].Value + '.vcxproj'
                if (-not $keepVcx.Contains($name)) { return $true }
            }
            foreach ($name in $keepVcx) {
                if ($raw -notmatch [regex]::Escape("vs2022\$name")) { return $true }
            }
        } else {
            return $true
        }
    } else {
        return $true
    }
    if (Test-Path -LiteralPath $projDir) {
        foreach ($f in @(Get-ChildItem -LiteralPath $projDir -Filter '*.vcxproj' -File)) {
            if (-not $keepVcx.Contains($f.Name)) { return $true }
        }
    }
    foreach ($name in $keepVcx) {
        $path = Join-Path $projDir $name
        if (-not (Test-Path -LiteralPath $path)) { return $true }
        $expected = Get-ExpectedVcxFiles $name
        $listed = New-Object 'System.Collections.Generic.HashSet[string]' ([StringComparer]::OrdinalIgnoreCase)
        $xml = Get-Content -LiteralPath $path -Raw -ErrorAction SilentlyContinue
        if (-not $xml) { return $true }
        foreach ($m in [regex]::Matches($xml, '<(?:ClCompile|ClInclude)\s+Include="([^"]+)"')) {
            [void]$listed.Add([IO.Path]::GetFullPath($m.Groups[1].Value))
        }
        if ($expected.Count -ne $listed.Count) { return $true }
        foreach ($f in $expected) {
            if (-not $listed.Contains($f)) { return $true }
        }
        foreach ($f in $listed) {
            if (-not $expected.Contains($f)) { return $true }
        }
    }
    return $false
}

$staleProjects = Test-HasStaleVsProjects
if ((-not $staleProjects) -and (Test-Path -LiteralPath $stampPath) -and (Test-Path -LiteralPath (Join-Path $projDir 'simengine.vcxproj'))) {
    $oldHash = (Get-Content -LiteralPath $stampPath -Raw -ErrorAction SilentlyContinue)
    if ($null -ne $oldHash -and $oldHash.Trim() -eq $fpHash) {
        Write-Host "VS projects up to date"
        exit 0
    }
}

$prevFile = ""
$prevGuid = ""

Write-MakefileVcxproj -FileBaseName "simapi" -DisplayName "simapi" -Guid $guidSimapi -CmakeTarget "simapi" `
    -OutDebug "$BuildDirDebug\simapi.stamp" -OutRelease "$BuildDirRelease\simapi.stamp" `
    -DefinesDebug "_DEBUG" -DefinesRelease "NDEBUG" -HeaderOnly `
    -CompileFiles @() `
    -IncludeFiles $simapiHeaders
$prevFile = "simapi.vcxproj"
$prevGuid = $guidSimapi

foreach ($lib in $discoveredLibs) {
    Write-MakefileVcxproj -FileBaseName $lib.Name -DisplayName $lib.Name -Guid $lib.Guid `
        -CmakeTarget $lib.Name `
        -OutDebug "$BuildDirDebug\bin\lib$($lib.Name).dll" `
        -OutRelease "$BuildDirRelease\bin\lib$($lib.Name).dll" `
        -DefinesDebug $lib.DefinesDebug -DefinesRelease $lib.DefinesRelease `
        -CompileFiles $lib.CompileFiles `
        -IncludeFiles $lib.IncludeFiles `
        -NoneFiles $lib.NoneFiles `
        -DependsOnFile $prevFile -DependsOnGuid $prevGuid
    $prevFile = "$($lib.Name).vcxproj"
    $prevGuid = $lib.Guid
}

foreach ($plug in $discoveredPlugins) {
    Write-MakefileVcxproj -FileBaseName $plug.Name -DisplayName $plug.Name -Guid $plug.Guid `
        -CmakeTarget $plug.Name `
        -OutDebug "$BuildDirDebug\bin\plugins\$($plug.Name).dll" `
        -OutRelease "$BuildDirRelease\bin\plugins\$($plug.Name).dll" `
        -DefinesDebug $plug.DefinesDebug -DefinesRelease $plug.DefinesRelease `
        -CompileFiles $plug.CompileFiles `
        -IncludeFiles $plug.IncludeFiles `
        -DependsOnFile $prevFile -DependsOnGuid $prevGuid
    $prevFile = "$($plug.Name).vcxproj"
    $prevGuid = $plug.Guid
}

foreach ($app in $discoveredApps) {
    Write-MakefileVcxproj -FileBaseName $app.Name -DisplayName $app.Name -Guid $app.Guid `
        -CmakeTarget $app.Name `
        -OutDebug "$BuildDirDebug\bin\$($app.Name).exe" `
        -OutRelease "$BuildDirRelease\bin\$($app.Name).exe" `
        -DefinesDebug $app.DefinesDebug -DefinesRelease $app.DefinesRelease `
        -CompileFiles $app.CompileFiles `
        -IncludeFiles $app.IncludeFiles `
        -DependsOnFile $prevFile -DependsOnGuid $prevGuid `
        -WriteDebugger
    $prevFile = "$($app.Name).vcxproj"
    $prevGuid = $app.Guid
}

Write-MakefileVcxproj -FileBaseName "SimHost" -DisplayName "SimHost" -Guid $guidSimHost -CmakeTarget "SimHost" `
    -OutDebug "$BuildDirDebug\bin\SimHost.exe" -OutRelease "$BuildDirRelease\bin\SimHost.exe" `
    -DefinesDebug "_DEBUG" -DefinesRelease "NDEBUG" -IsStartup `
    -CompileFiles $hostCompile `
    -IncludeFiles $hostInclude `
    -DependsOnFile $prevFile -DependsOnGuid $prevGuid
$prevFile = "SimHost.vcxproj"
$prevGuid = $guidSimHost

# 测试工程排在 SimHost 之后：cMessage 测试依赖 SimHost POST_BUILD 拷 config/ned。
# -WriteDebugger：生成 .vcxproj.user，工作目录设为 bin/，F5 能找到 DLL 与 config。
foreach ($test in $discoveredTests) {
    Write-MakefileVcxproj -FileBaseName $test.Name -DisplayName $test.Name -Guid $test.Guid `
        -CmakeTarget $test.Name `
        -OutDebug "$BuildDirDebug\bin\$($test.Name).exe" `
        -OutRelease "$BuildDirRelease\bin\$($test.Name).exe" `
        -DefinesDebug $test.DefinesDebug -DefinesRelease $test.DefinesRelease `
        -CompileFiles $test.CompileFiles `
        -IncludeFiles $test.IncludeFiles `
        -DependsOnFile $prevFile -DependsOnGuid $prevGuid `
        -WriteDebugger
    $prevFile = "$($test.Name).vcxproj"
    $prevGuid = $test.Guid
}

# Solution folders (virtual grouping in Solution Explorer).
# Type GUID 2150E333-... is the standard VS "solution folder" project type.
$libProjectParts = New-Object System.Collections.Generic.List[string]
$slnDep = $guidSimapi
foreach ($lib in $discoveredLibs) {
    $depXml = "`r`n`tProjectSection(ProjectDependencies) = postProject`r`n`t`t$slnDep = $slnDep`r`n`tEndProjectSection"
    [void]$libProjectParts.Add("Project(`"{8BC9CEB8-8B4A-11D0-8D11-00A0C91BC942}`") = `"$($lib.Name)`", `"vs2022\$($lib.Name).vcxproj`", `"$($lib.Guid)`"$depXml`r`nEndProject")
    $slnDep = $lib.Guid
}
$libProjectBlocks = $libProjectParts -join "`r`n"

$libCfgBlocks = ($discoveredLibs | ForEach-Object {
    $g = $_.Guid
    "		$g.Debug|x64.ActiveCfg = Debug|x64`r`n		$g.Debug|x64.Build.0 = Debug|x64`r`n		$g.Release|x64.ActiveCfg = Release|x64`r`n		$g.Release|x64.Build.0 = Release|x64"
}) -join "`r`n"

$libNestBlocks = ($discoveredLibs | ForEach-Object {
    "		$($_.Guid) = $guidFolderLibs"
}) -join "`r`n"

$pluginProjectParts = New-Object System.Collections.Generic.List[string]
foreach ($plug in $discoveredPlugins) {
    $depXml = "`r`n`tProjectSection(ProjectDependencies) = postProject`r`n`t`t$slnDep = $slnDep`r`n`tEndProjectSection"
    [void]$pluginProjectParts.Add("Project(`"{8BC9CEB8-8B4A-11D0-8D11-00A0C91BC942}`") = `"$($plug.Name)`", `"vs2022\$($plug.Name).vcxproj`", `"$($plug.Guid)`"$depXml`r`nEndProject")
    $slnDep = $plug.Guid
}
$pluginProjectBlocks = $pluginProjectParts -join "`r`n"

$pluginCfgBlocks = ($discoveredPlugins | ForEach-Object {
    $g = $_.Guid
    "		$g.Debug|x64.ActiveCfg = Debug|x64`r`n		$g.Debug|x64.Build.0 = Debug|x64`r`n		$g.Release|x64.ActiveCfg = Release|x64`r`n		$g.Release|x64.Build.0 = Release|x64"
}) -join "`r`n"

$pluginNestBlocks = ($discoveredPlugins | ForEach-Object {
    "		$($_.Guid) = $guidFolderPlugins"
}) -join "`r`n"

$extraAppProjectParts = New-Object System.Collections.Generic.List[string]
foreach ($app in $discoveredApps) {
    $depXml = "`r`n`tProjectSection(ProjectDependencies) = postProject`r`n`t`t$slnDep = $slnDep`r`n`tEndProjectSection"
    [void]$extraAppProjectParts.Add("Project(`"{8BC9CEB8-8B4A-11D0-8D11-00A0C91BC942}`") = `"$($app.Name)`", `"vs2022\$($app.Name).vcxproj`", `"$($app.Guid)`"$depXml`r`nEndProject")
    $slnDep = $app.Guid
}
$extraAppProjectBlocks = $extraAppProjectParts -join "`r`n"

$extraAppCfgBlocks = ($discoveredApps | ForEach-Object {
    $g = $_.Guid
    "		$g.Debug|x64.ActiveCfg = Debug|x64`r`n		$g.Debug|x64.Build.0 = Debug|x64`r`n		$g.Release|x64.ActiveCfg = Release|x64`r`n		$g.Release|x64.Build.0 = Release|x64"
}) -join "`r`n"

$extraAppNestBlocks = ($discoveredApps | ForEach-Object {
    "		$($_.Guid) = $guidFolderHost"
}) -join "`r`n"

$slnDepBeforeHost = $slnDep
# sln 里测试工程依赖 SimHost（保证先编宿主、拷运行时），彼此再串成链以免并行抢同一 Makefile
$testProjectParts = New-Object System.Collections.Generic.List[string]
$testSlnDep = $guidSimHost
foreach ($test in $discoveredTests) {
    $depXml = "`r`n`tProjectSection(ProjectDependencies) = postProject`r`n`t`t$testSlnDep = $testSlnDep`r`n`tEndProjectSection"
    [void]$testProjectParts.Add("Project(`"{8BC9CEB8-8B4A-11D0-8D11-00A0C91BC942}`") = `"$($test.Name)`", `"vs2022\$($test.Name).vcxproj`", `"$($test.Guid)`"$depXml`r`nEndProject")
    $testSlnDep = $test.Guid
}
$testProjectBlocks = $testProjectParts -join "`r`n"

$testCfgBlocks = ($discoveredTests | ForEach-Object {
    $g = $_.Guid
    "		$g.Debug|x64.ActiveCfg = Debug|x64`r`n		$g.Debug|x64.Build.0 = Debug|x64`r`n		$g.Release|x64.ActiveCfg = Release|x64`r`n		$g.Release|x64.Build.0 = Release|x64"
}) -join "`r`n"

$testNestBlocks = ($discoveredTests | ForEach-Object {
    $parent = $guidFolderTest
    if ($_.Name -like 'test_gtest_*') { $parent = $guidFolderGTest }
    "		$($_.Guid) = $parent"
}) -join "`r`n"
$gtestNames = @($discoveredTests | Where-Object { $_.Name -like 'test_gtest_*' } | ForEach-Object { $_.Name })
$gtestNamesText = ($gtestNames -join ', ')
if ([string]::IsNullOrWhiteSpace($gtestNamesText)) { $gtestNamesText = '(none)' }

$libNames = @('simapi') + @($discoveredLibs | ForEach-Object { $_.Name })
$pluginNames = ($discoveredPlugins | ForEach-Object { $_.Name }) -join ', '
$libNamesText = $libNames -join ', '
$extraAppNames = @($discoveredApps | ForEach-Object { $_.Name })
$appFolderText = (@('SimHost') + $extraAppNames) -join ', '
$testNamesText = (@($discoveredTests | ForEach-Object { $_.Name }) -join ', ')
if ([string]::IsNullOrWhiteSpace($testNamesText)) { $testNamesText = '(none)' }

$sln = @"
Microsoft Visual Studio Solution File, Format Version 12.00
# Visual Studio Version 17
VisualStudioVersion = 17.0.31903.59
MinimumVisualStudioVersion = 10.0.40219.1
Project("$guidFolderType") = "01_Libraries", "01_Libraries", "$guidFolderLibs"
EndProject
Project("$guidFolderType") = "02_Plugins", "02_Plugins", "$guidFolderPlugins"
EndProject
Project("$guidFolderType") = "app", "app", "$guidFolderHost"
EndProject
Project("$guidFolderType") = "Test", "Test", "$guidFolderTest"
EndProject
Project("$guidFolderType") = "GTest", "GTest", "$guidFolderGTest"
EndProject
Project("{8BC9CEB8-8B4A-11D0-8D11-00A0C91BC942}") = "simapi", "vs2022\simapi.vcxproj", "$guidSimapi"
EndProject
$libProjectBlocks
$pluginProjectBlocks
$extraAppProjectBlocks
Project("{8BC9CEB8-8B4A-11D0-8D11-00A0C91BC942}") = "SimHost", "vs2022\SimHost.vcxproj", "$guidSimHost"
	ProjectSection(ProjectDependencies) = postProject
		$slnDepBeforeHost = $slnDepBeforeHost
	EndProjectSection
EndProject
$testProjectBlocks
Global
	GlobalSection(SolutionConfigurationPlatforms) = preSolution
		Debug|x64 = Debug|x64
		Release|x64 = Release|x64
	EndGlobalSection
	GlobalSection(ProjectConfigurationPlatforms) = postSolution
		$guidSimapi.Debug|x64.ActiveCfg = Debug|x64
		$guidSimapi.Debug|x64.Build.0 = Debug|x64
		$guidSimapi.Release|x64.ActiveCfg = Release|x64
		$guidSimapi.Release|x64.Build.0 = Release|x64
$libCfgBlocks
$pluginCfgBlocks
$extraAppCfgBlocks
		$guidSimHost.Debug|x64.ActiveCfg = Debug|x64
		$guidSimHost.Debug|x64.Build.0 = Debug|x64
		$guidSimHost.Release|x64.ActiveCfg = Release|x64
		$guidSimHost.Release|x64.Build.0 = Release|x64
$testCfgBlocks
	EndGlobalSection
	GlobalSection(SolutionProperties) = preSolution
		HideSolutionNode = FALSE
	EndGlobalSection
	GlobalSection(NestedProjects) = preSolution
		$guidSimapi = $guidFolderLibs
$libNestBlocks
$pluginNestBlocks
$extraAppNestBlocks
		$guidSimHost = $guidFolderHost
		$guidFolderGTest = $guidFolderTest
$testNestBlocks
	EndGlobalSection
	GlobalSection(ExtensibilityGlobals) = postSolution
		SolutionGuid = $guidSolution
	EndGlobalSection
EndGlobal
"@

$slnPath = Join-Path $Root "SimEngine.sln"
Save-TextCrlf $slnPath $sln
Write-Host "Wrote $slnPath"

Get-ChildItem -LiteralPath $projDir -Filter '*.vcxproj' -File | ForEach-Object {
    if (-not $keepVcx.Contains($_.Name)) {
        Remove-Item -LiteralPath $_.FullName -Force
        $filters = "$($_.FullName).filters"
        if (Test-Path -LiteralPath $filters) { Remove-Item -LiteralPath $filters -Force }
        $user = "$($_.FullName).user"
        if (Test-Path -LiteralPath $user) { Remove-Item -LiteralPath $user -Force }
        Write-Host "Removed stale $($_.Name)"
    }
}

[System.IO.File]::WriteAllText($stampPath, $fpHash, $utf8NoBom)

Write-Host ""
Write-Host "Solution folders:"
Write-Host "  01_Libraries   - $libNamesText"
Write-Host "  02_Plugins     - $pluginNames"
Write-Host "  app            - $appFolderText (SimHost startup, F5)"
Write-Host "  Test           - $testNamesText"
Write-Host "  Test\GTest     - $gtestNamesText"
