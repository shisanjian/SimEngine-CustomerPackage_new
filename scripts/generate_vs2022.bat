@echo off
setlocal EnableDelayedExpansion

rem ============================================================
rem  客户演示包：一键配置 + 编译 + 生成 VS2022 解决方案
rem  依赖：本机已安装 CMake、VS2022；工具链使用本目录 tools\ 下的 MinGW clang
rem ============================================================

set "ROOT=%~dp0.."
cd /d "%ROOT%"
for %%I in ("%ROOT%") do set "ROOT=%%~fI"
set "ROOT_CMAKE=%ROOT:\=/%"

set "OMNETPP_TOOLS=%ROOT%\tools\win32.x86_64"
set "MINGW_BIN=%OMNETPP_TOOLS%\mingw64\bin"
set "GDB=%MINGW_BIN%\gdb.exe"
set "OMNETPP_TOOLS_CMAKE=%OMNETPP_TOOLS:\=/%"

if not exist "%MINGW_BIN%\clang++.exe" (
  echo [错误] 找不到捆绑工具链：%MINGW_BIN%\clang++.exe
  echo 请确认 tools\win32.x86_64\mingw64 已完整解压。
  exit /b 1
)
if not exist "%ROOT%\third_party\omnetpp-6.0.3\include\omnetpp.h" (
  echo [错误] 找不到 OMNeT++ SDK：%ROOT%\third_party\omnetpp-6.0.3
  exit /b 1
)

where cmake >nul 2>&1
if errorlevel 1 (
  echo [错误] 未找到 cmake，请先安装 CMake 并加入 PATH。
  exit /b 1
)

set "PATH=%MINGW_BIN%;%PATH%"

set "BUILD_DEBUG=%ROOT%\build\vs2022-mingw-debug"
set "BUILD_RELEASE=%ROOT%\build\vs2022-mingw"
if not exist "%BUILD_DEBUG%" mkdir "%BUILD_DEBUG%"
if not exist "%BUILD_RELEASE%" mkdir "%BUILD_RELEASE%"
set "BUILD_DEBUG_CMAKE=%BUILD_DEBUG:\=/%"
set "BUILD_RELEASE_CMAKE=%BUILD_RELEASE:\=/%"

echo [1/4] Configuring Debug...
cmake -S "%ROOT_CMAKE%" -B "%BUILD_DEBUG_CMAKE%" -G "Ninja" ^
  -DCMAKE_BUILD_TYPE=Debug ^
  -DCMAKE_MAKE_PROGRAM="%OMNETPP_TOOLS_CMAKE%/mingw64/bin/ninja.exe" ^
  -DCMAKE_TOOLCHAIN_FILE="%ROOT_CMAKE%/cmake/mingw-clang-toolchain.cmake" ^
  -DOMNETPP_ROOT="%ROOT_CMAKE%/third_party/omnetpp-6.0.3" ^
  -DOMNETPP_TOOLS="%OMNETPP_TOOLS_CMAKE%"
if errorlevel 1 exit /b 1

echo [2/4] Configuring Release...
cmake -S "%ROOT_CMAKE%" -B "%BUILD_RELEASE_CMAKE%" -G "Ninja" ^
  -DCMAKE_BUILD_TYPE=Release ^
  -DCMAKE_MAKE_PROGRAM="%OMNETPP_TOOLS_CMAKE%/mingw64/bin/ninja.exe" ^
  -DCMAKE_TOOLCHAIN_FILE="%ROOT_CMAKE%/cmake/mingw-clang-toolchain.cmake" ^
  -DOMNETPP_ROOT="%ROOT_CMAKE%/third_party/omnetpp-6.0.3" ^
  -DOMNETPP_TOOLS="%OMNETPP_TOOLS_CMAKE%"
if errorlevel 1 exit /b 1

echo [3/4] Building Debug + Release...
cmake --build "%BUILD_DEBUG%" -j
if errorlevel 1 exit /b 1
cmake --build "%BUILD_RELEASE%" -j
if errorlevel 1 exit /b 1

echo [4/4] Writing Visual Studio 2022 solution...
powershell -NoProfile -ExecutionPolicy Bypass -File "%ROOT%\scripts\write_vs_makefile_sln.ps1" ^
  -Root "%ROOT%" -BuildDirDebug "%BUILD_DEBUG%" -BuildDirRelease "%BUILD_RELEASE%" -GdbPath "%GDB%"
if errorlevel 1 exit /b 1

echo.
echo Done.
echo   Demo: package\run_radar.bat  package\run_tutorial.bat  package\run_combat.bat
echo   Debug exe: %BUILD_DEBUG%\bin\SimHost.exe
echo   VS2022 sln: %ROOT%\SimEngine.sln
echo     Working dir: %BUILD_DEBUG%\bin
echo     config is sibling: %BUILD_DEBUG%\config\plugins.json
echo     Folders: 01_Libraries, 02_Plugins, app
echo     Libraries/plugins auto-discovered from src/libs and src/plugins
echo     simengine Solution Explorer: files stay in models/platform 等 folders
echo     After adding sources: re-run this bat (or scripts\write_vs_makefile_sln.ps1) then reload the sln
echo     Set SimHost as startup project, then F5
echo     Build Solution compiles all projects in order: simapi -> libs -> plugins -> SimHost
echo.
endlocal
