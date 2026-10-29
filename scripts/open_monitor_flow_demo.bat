@echo off
rem ===========================================================================
rem  State monitor outbound flow demo - the three-step live show
rem
rem    One window, one picture: tools\external_sim\demo_monitor_flow.py draws the
rem    "terminal view" (one ROLE_PEER_MONITOR connection) and grows it step by step:
rem
rem      [1] host up -> monitor.status collects local heartbeats, groups a health
rem          table, publishes monitor/plugin_health_routed; net.bridge forwards it
rem          by connection role -> the terminal receives HEALTH_TABLE once a second
rem      [2] a display (ROLE_DISPLAY) joins -> one DISPLAY_BEAT per second
rem          -> a NEW Display row shows up in the terminal view
rem      [3] a peer (ROLE_PEER) joins    -> one dynamic PEER_TABLE per second
rem          -> PeerHost / PeerPlugin / PeerDisplay rows show up and keep changing
rem
rem    The script owns the host lifecycle: it spawns SimHost.exe and its last step
rem    sends Ctrl+C so the plugins run onStop/onUnload.
rem
rem  Usage
rem    scripts\open_monitor_flow_demo.bat                      default vs2022-mingw
rem    scripts\open_monitor_flow_demo.bat vs2022-mingw-debug   Debug build
rem    scripts\open_monitor_flow_demo.bat vs2022-mingw --quick            no Enter
rem    scripts\open_monitor_flow_demo.bat vs2022-mingw --watch-seconds 30
rem    scripts\open_monitor_flow_demo.bat vs2022-mingw --display-id DISPLAY-DEMO
rem    scripts\open_monitor_flow_demo.bat vs2022-mingw --attach           no spawn
rem    scripts\open_monitor_flow_demo.bat --dry-run                       rehearse
rem
rem  Switches consumed here; every other argument goes to demo_monitor_flow.py:
rem    --attach    do not start a host; attach to the one already listening on the
rem                bridge port (python flag: --no-spawn)
rem    --dry-run   print the window command and exit (rehearse before going on
rem                stage); the build dir argument is optional with it
rem    (python -u demo_monitor_flow.py --help lists every python-side switch)
rem
rem  Notes
rem    * a host already listening on the bridge port is attached to; this launcher
rem      never starts a second one;
rem    * keep this file ASCII-only: cmd.exe parses .bat with the OEM code page
rem      (GBK on zh-CN), UTF-8 Chinese inside a .bat merges lines and breaks it -
rem      same rule as scripts\open_health_demo.bat, see doc 8.5;
rem    * the demo ends with a summary; the PASS/FAIL + exit-code gate lives in
rem      smoke_bridge.py, not here.
rem ===========================================================================
if "%~1"=="" set "NO_ARGS=1"
setlocal EnableExtensions

rem ---- repo root, from this script's location -----------------------------
set "ROOT=%~dp0.."
for %%I in ("%ROOT%") do set "ROOT=%%~fI"

rem ---- argument 1: build directory under build\ (optional) --------------
rem      a leading "--" means the caller passed switches only, keep the default
set "BUILDDIR="
set "FIRST=%~1"
if "%FIRST%"=="" goto builddir_ready
if "%FIRST:~0,2%"=="--" goto builddir_ready
set "BUILDDIR=%FIRST%"
if /i "%BUILDDIR:~0,6%"=="build\" set "BUILDDIR=%BUILDDIR:~6%"
shift
:builddir_ready
if "%BUILDDIR%"=="" set "BUILDDIR=vs2022-mingw"

rem ---- remaining arguments: launcher switches + demo_monitor_flow.py args ---
set "DEMO_ARGS="
set "ATTACH=0"
set "DRY_RUN=0"
:collect_args
if "%~1"=="" goto args_done
if /i "%~1"=="--attach"  goto want_attach
if /i "%~1"=="--dry-run" goto want_dryrun
set "DEMO_ARGS=%DEMO_ARGS% %~1"
shift
goto collect_args
:want_attach
set "ATTACH=1"
shift
goto collect_args
:want_dryrun
set "DRY_RUN=1"
shift
goto collect_args
:args_done

rem default for a live show: stop after every step and wait for Enter
set "PAUSE_DEFAULT="
if "%DEMO_ARGS%"=="" set "PAUSE_DEFAULT=--pause"

rem ---- paths -------------------------------------------------------------
set "PROD=%ROOT%\build\%BUILDDIR%"
set "BIN=%PROD%\bin"
set "TOOLS=%ROOT%\tools\external_sim"
set "BRIDGE_HOST=127.0.0.1"

rem ---- bridge port from the product config; netbridge.json carries //
rem      comments, so strip them before ConvertFrom-Json ----------------
set "BRIDGE_PORT="
if exist "%PROD%\config\netbridge.json" (
    for /f "usebackq delims=" %%P in (`powershell -NoProfile -Command "$t = Get-Content -LiteralPath '%PROD%\config\netbridge.json' -Raw -Encoding UTF8; $t = $t -replace '(?m)//.*$', ''; try { ($t | ConvertFrom-Json).listenPort } catch { }"`) do set "BRIDGE_PORT=%%P"
)
if "%BRIDGE_PORT%"=="" set "BRIDGE_PORT=6100"

rem ---- sanity checks -----------------------------------------------------
if "%DRY_RUN%"=="0" if not exist "%BIN%\SimHost.exe" (
    echo [ERROR] not found: "%BIN%\SimHost.exe"
    echo         build it first, for example:
    echo             scripts\vs_cmake_build.ps1 -BuildDir build\%BUILDDIR%
    pause
    exit /b 1
)
if not exist "%TOOLS%\demo_monitor_flow.py" (
    echo [ERROR] not found: "%TOOLS%\demo_monitor_flow.py"
    pause
    exit /b 1
)
where python >nul 2>nul
if errorlevel 1 (
    echo [ERROR] python not found in PATH - install Python 3 or add it to PATH.
    pause
    exit /b 1
)

rem ---- host mode: spawn it (default) or attach to one already listening ---
set "HOSTMODE=--spawn '%BIN%\SimHost.exe' --show-host-console"
set "HOST_UP=0"
powershell -NoProfile -Command "try { $c = New-Object Net.Sockets.TcpClient; $c.Connect('%BRIDGE_HOST%', %BRIDGE_PORT%); $c.Close(); exit 0 } catch { exit 1 }" >nul 2>nul
if not errorlevel 1 set "HOST_UP=1"
if "%HOST_UP%"=="1" set "HOSTMODE=--no-spawn"
if "%ATTACH%"=="1" set "HOSTMODE=--no-spawn"

rem ---- the command the demo window gets (built first: --dry-run prints it) ---
set "CMD_DEMO=chcp 65001 > $null; Set-Location -LiteralPath '%TOOLS%'; python -u demo_monitor_flow.py --host %BRIDGE_HOST% --port %BRIDGE_PORT% --product-root '%PROD%' %HOSTMODE% %DEMO_ARGS% %PAUSE_DEFAULT%"

echo ===========================================================================
echo  state monitor outbound flow demo  -  build\%BUILDDIR%  -  bridge %BRIDGE_HOST%:%BRIDGE_PORT%
echo ===========================================================================
if "%HOST_UP%"=="1" echo  [i] something already listens on the bridge port - attaching to it
if "%DRY_RUN%"=="1" (
    echo  [dry-run] nothing is started, this is the window command:
    echo    window 1 : powershell -NoExit -Command "%CMD_DEMO%"
    echo.
    goto done
)

echo [1/1] opening the demo console - the terminal view grows one step at a time ...
start "monitor flow demo (terminal view)" powershell -NoExit -Command "%CMD_DEMO%"

:done
if defined NO_ARGS (
    echo.
    echo press any key to close this launcher ...
    pause >nul
)
endlocal
