@echo off
rem ===========================================================================
rem  State monitor demo launcher - opens TWO console windows
rem
rem    Window 1  SimHost monitor console
rem                cwd: <root>\build\<builddir>\bin
rem                loads 6 plugins, prints the colored runtime log
rem
rem    Window 2  Health table live tail
rem                <root>\build\<builddir>\config\logs\health_table.log
rem                written every second by test.health.sink (diff lines + snapshot)
rem
rem  Usage:
rem    scripts\open_health_demo.bat                        default vs2022-mingw
rem    scripts\open_health_demo.bat vs2022-mingw-debug     Debug build
rem    scripts\open_health_demo.bat vs2022-mingw models CombatScenario 40
rem                                                        extra args go to SimHost.exe
rem
rem  Expected in window 2:
rem    test.heartbeat.a / test.health.sink : online=1 reason=Online  (always)
rem    test.heartbeat.b                    : every 10 s a ~5 s silent window ->
rem                                          online=0 reason=HeartbeatTimeout ->
rem                                          back to online=1 reason=Online
rem    sample.echo / simengine.core        : online=0 reason=NeverSeen (not instrumented)
rem
rem  Stop the demo: press Ctrl+C in window 1 (host quits, plugins run onStop/onUnload)
rem
rem  NOTE: keep this file ASCII-only. cmd.exe parses .bat with the OEM code page
rem        (GBK on zh-CN); UTF-8 Chinese inside a .bat merges lines and breaks it.
rem ===========================================================================
setlocal
set "ROOT=%~dp0.."
for %%I in ("%ROOT%") do set "ROOT=%%~fI"

rem ---- argument 1: build directory name under build\ --------------------
set "BUILDDIR=%~1"
if "%BUILDDIR%"=="" set "BUILDDIR=vs2022-mingw"
shift

rem ---- remaining arguments: passed through to SimHost.exe ---------------
set "HOST_ARGS="
:collect_args
if "%~1"=="" goto args_done
set "HOST_ARGS=%HOST_ARGS% %~1"
shift
goto collect_args
:args_done

set "BIN=%ROOT%\build\%BUILDDIR%\bin"
set "LOGDIR=%ROOT%\build\%BUILDDIR%\config\logs"
set "TBL=%LOGDIR%\health_table.log"

if not exist "%BIN%\SimHost.exe" (
    echo [ERROR] not found: "%BIN%\SimHost.exe"
    echo         build it first, for example:
    echo             scripts\vs_cmake_build.ps1 -BuildDir build\%BUILDDIR%
    pause
    exit /b 1
)

rem The tailed file MUST exist before window 2 starts: Get-Content -Wait returns
rem immediately when the path is missing, so the window would flash and close.
rem Create an empty file here; test.health.sink then opens it in append mode.
if not exist "%LOGDIR%" mkdir "%LOGDIR%"
if not exist "%TBL%" type nul > "%TBL%"

echo [1/2] window 1: SimHost console      %BIN%
start "SimHost monitor console" /D "%BIN%" cmd /k "chcp 65001 > nul & SimHost.exe%HOST_ARGS%"

echo [2/2] window 2: health table tail    %TBL%
rem -Encoding UTF8 is explicit so the result does not depend on the console code
rem page; the file itself is plain ASCII (see the sink plugin's design notes).
start "health_table.log (live)" powershell -NoExit -Command "chcp 65001 > $null; Get-Content -LiteralPath '%TBL%' -Wait -Tail 40 -Encoding UTF8"

endlocal
