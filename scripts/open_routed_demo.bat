@echo off
rem ===========================================================================
rem  routed health demo launcher - one click, whole chain, new duty split
rem
rem  What it shows: "who gets which health table" is decided by monitor.status
rem  (monitor/plugin_health_routed + targetRole), and net.bridge only forwards
rem  by connection role, without any business filtering of its own.
rem
rem    Window 1  SimHost console
rem              cwd <root>\build\<builddir>\bin - boot log + plugin onLoad/onStart
rem    Window 2  routed demo (client side) - tools\external_sim\demo_bridge.py
rem              [1] display handshake/PING/beat AND a HEALTH_TABLE coming back
rem                  (emitToDisplay=true -> targetRole=1)
rem              [2] peer_monitor keeps receiving tables
rem              [3] peer table goes up, monitor merges; the newest table the
rem                  monitor software sees carries no peer row (monitor cut it)
rem                  and the peer itself gets no downstream table
rem              [4] loopback guards  [5] rejects  [6] BYE  [7] Ctrl+C teardown
rem    Window 3  health_table.log live tail - 1 s snapshots; a Display row is
rem              expected here (displayIds + displayAutoRegister in
rem              <product root>\config\monitor.json)
rem    Window 4  runtime.log live tail - net.bridge lines plus the monitor
rem              "per destination" lines (matched by "role="): bridge forwards
rem              as-is, the strip/cut happens in monitor, not in the bridge
rem    Window 5  error.log live tail (opt) - net.bridge WARN lines only
rem
rem  Usage
rem    scripts\open_routed_demo.bat                        default vs2022-mingw
rem    scripts\open_routed_demo.bat vs2022-mingw-debug     Debug build
rem    scripts\open_routed_demo.bat vs2022-mingw --quick   no pause, run through
rem    scripts\open_routed_demo.bat vs2022-mingw --self-host
rem                                                        demo spawns the host,
rem                                                        step [7] sends Ctrl+C
rem    scripts\open_routed_demo.bat vs2022-mingw --self-host --smoke
rem                                                        then run the PASS/FAIL
rem                                                        gate in window 2
rem    scripts\open_routed_demo.bat vs2022-mingw --no-tail host + demo only
rem    scripts\open_routed_demo.bat vs2022-mingw --with-error-log
rem    scripts\open_routed_demo.bat --dry-run               rehearse: print the
rem                                                        window commands and
rem                                                        start nothing
rem
rem  Switches consumed here; every other argument goes to demo_bridge.py:
rem    --self-host        do not open window 1, the demo owns the host lifecycle
rem    --smoke            after the demo, run "smoke_bridge.py -v" in window 2
rem                       (needs a free bridge port - pair it with --self-host)
rem    --no-tail          skip windows 3..5
rem    --with-error-log   also open window 5 (error.log, net.bridge WARN lines)
rem    --dry-run          print what would be launched, start nothing
rem    pass-through examples: --quick  --keep-running  --port 6200
rem    (python -u demo_bridge.py --help lists them all)
rem
rem  On stage
rem    1) window 2 prints steps [0]..[7]; press Enter to advance (unless --quick)
rem    2) windows 3..4 are the host-side evidence shown next to every step:
rem       window 3 = the table content (look for the Display row),
rem       window 4 = who forwarded what (bridge) and what got stripped (monitor)
rem    3) shutdown: Ctrl+C in window 1 - graceful onStop/onUnload and the port
rem       closes; a hang afterwards is the known host-side static-destruction
rem       issue in libsimfw ThreadPool (after onUnload), not net.bridge
rem    4) gate version with PASS/FAIL + exit code: python -u smoke_bridge.py -v
rem       (expect PASS 45 / FAIL 0 / SKIP 2)
rem
rem  Notes
rem    * a host already listening on the bridge port is reused (attach mode);
rem      this launcher never starts a second one;
rem    * started from Explorer (no arguments at all)? the launcher console waits
rem      for a key at the end, so the window map above stays readable;
rem    * keep this file ASCII-only: cmd.exe parses .bat with the OEM code page
rem      (GBK on zh-CN), UTF-8 Chinese inside a .bat merges lines and breaks it
rem      - same rule as scripts\open_bridge_demo.bat (see doc section 8.5/8.6/8.7).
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
rem accept the "build\vs2022-mingw" spelling too
if /i "%BUILDDIR:~0,6%"=="build\" set "BUILDDIR=%BUILDDIR:~6%"
shift
:builddir_ready
if "%BUILDDIR%"=="" set "BUILDDIR=vs2022-mingw"

rem ---- remaining arguments: launcher switches + demo_bridge.py arguments ---
set "DEMO_ARGS="
set "SELF_HOST=0"
set "RUN_SMOKE=0"
set "DRY_RUN=0"
set "OPEN_TAIL=1"
set "OPEN_ERRLOG=0"
:collect_args
if "%~1"=="" goto args_done
if /i "%~1"=="--self-host"      goto want_selfhost
if /i "%~1"=="--smoke"          goto want_smoke
if /i "%~1"=="--dry-run"        goto want_dryrun
if /i "%~1"=="--no-tail"        goto want_notail
if /i "%~1"=="--with-error-log" goto want_errlog
set "DEMO_ARGS=%DEMO_ARGS% %~1"
shift
goto collect_args
:want_selfhost
set "SELF_HOST=1"
shift
goto collect_args
:want_smoke
set "RUN_SMOKE=1"
shift
goto collect_args
:want_dryrun
set "DRY_RUN=1"
shift
goto collect_args
:want_notail
set "OPEN_TAIL=0"
shift
goto collect_args
:want_errlog
set "OPEN_ERRLOG=1"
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
set "LOGDIR=%PROD%\config\logs"
set "TBL=%LOGDIR%\health_table.log"
set "BRIDGE_HOST=127.0.0.1"

rem ---- bridge port from the product config; netbridge.json carries // comments,
rem      so strip them before ConvertFrom-Json ----------------------------
set "BRIDGE_PORT="
if exist "%PROD%\config\netbridge.json" (
    for /f "usebackq delims=" %%P in (`powershell -NoProfile -Command "$t = Get-Content -LiteralPath '%PROD%\config\netbridge.json' -Raw -Encoding UTF8; $t = $t -replace '(?m)//.*$', ''; try { ($t | ConvertFrom-Json).listenPort } catch { }"`) do set "BRIDGE_PORT=%%P"
)
if "%BRIDGE_PORT%"=="" set "BRIDGE_PORT=6100"

rem ---- display baseline from monitor.json: show it, and use its first id as the
rem      demo client id so window 2 and window 3 talk about the same display ---
set "DISPLAY_IDS="
if exist "%PROD%\config\monitor.json" (
    for /f "usebackq delims=" %%D in (`powershell -NoProfile -Command "$t = Get-Content -LiteralPath '%PROD%\config\monitor.json' -Raw -Encoding UTF8; $t = $t -replace '(?m)//.*$', ''; try { @(($t | ConvertFrom-Json).displayIds) -join ',' } catch { }"`) do set "DISPLAY_IDS=%%D"
)
set "DISPLAY_ID_ARG="
if not "%DISPLAY_IDS%"=="" for /f "tokens=1 delims=," %%D in ("%DISPLAY_IDS%") do set "DISPLAY_ID_ARG=--display-id %%D"

rem ---- sanity checks -----------------------------------------------------
if not exist "%BIN%\SimHost.exe" (
    echo [ERROR] not found: "%BIN%\SimHost.exe"
    echo         build it first, for example:
    echo             scripts\vs_cmake_build.ps1 -BuildDir build\%BUILDDIR%
    pause
    exit /b 1
)
if not exist "%TOOLS%\demo_bridge.py" (
    echo [ERROR] not found: "%TOOLS%\demo_bridge.py"
    pause
    exit /b 1
)
where python >nul 2>nul
if errorlevel 1 (
    echo [ERROR] python not found in PATH - install Python 3 or add it to PATH.
    pause
    exit /b 1
)

rem ---- window mode: attach to window 1, or let the demo own the host ------
set "HOSTMODE=--no-spawn"
if "%SELF_HOST%"=="1" set "HOSTMODE=--spawn '%BIN%\SimHost.exe' --show-host-console"

rem ---- is a host already listening on the bridge port? -------------------
set "HOST_UP=0"
powershell -NoProfile -Command "try { $c = New-Object Net.Sockets.TcpClient; $c.Connect('%BRIDGE_HOST%', %BRIDGE_PORT%); $c.Close(); exit 0 } catch { exit 1 }" >nul 2>nul
if not errorlevel 1 set "HOST_UP=1"

if "%SELF_HOST%"=="1" if "%HOST_UP%"=="1" (
    echo [WARN] %BRIDGE_HOST%:%BRIDGE_PORT% is already listening - --self-host cannot
    echo        start a second host, falling back to attach mode. Close that host
    echo        first if you want the demo to own the lifecycle.
    set "SELF_HOST=0"
    set "HOSTMODE=--no-spawn"
)

rem ---- today's log files must exist before the tail windows open ---------
rem      Get-Content -Wait returns immediately on a missing path, the window
rem      would flash and close (same trick as scripts\open_bridge_demo.bat)
for /f "usebackq delims=" %%D in (`powershell -NoProfile -Command "Get-Date -Format yyyy-MM-dd"`) do set "TODAY=%%D"
set "RTDIR=%LOGDIR%\%TODAY%"
set "RUNTIME=%RTDIR%\runtime.log"
set "ERRLOG=%RTDIR%\error.log"
if "%DRY_RUN%"=="1" goto logs_ready
if not exist "%LOGDIR%" mkdir "%LOGDIR%"
if not exist "%TBL%" type nul > "%TBL%"
if not exist "%RTDIR%" mkdir "%RTDIR%"
if not exist "%RUNTIME%" type nul > "%RUNTIME%"
if not exist "%ERRLOG%" type nul > "%ERRLOG%"
:logs_ready

rem ---- the command line each window gets (built first: --dry-run prints it) ---
set "CMD_HOST=chcp 65001 > nul & SimHost.exe"
set "CMD_TBL=chcp 65001 > $null; Write-Host 'health_table.log - look for the Display row and for what the peer table no longer has' -ForegroundColor Cyan; Get-Content -LiteralPath '%TBL%' -Wait -Tail 40 -Encoding UTF8"
set "CMD_RT=chcp 65001 > $null; Write-Host 'runtime.log - bridge forwarding lines + monitor per-destination lines (role=)' -ForegroundColor Cyan; Get-Content -LiteralPath '%RUNTIME%' -Wait -Tail 40 -Encoding UTF8 | Select-String -Pattern 'net\.bridge|role=|\[routed\]' | ForEach-Object { $_.Line }"
set "CMD_ERR=chcp 65001 > $null; Get-Content -LiteralPath '%ERRLOG%' -Wait -Tail 40 -Encoding UTF8 | Select-String -Pattern 'net\.bridge' | ForEach-Object { $_.Line }"
set "SMOKE_CMD="
if "%RUN_SMOKE%"=="1" set "SMOKE_CMD=; Write-Host ''; Write-Host '== smoke gate: PASS/FAIL + exit code ==' -ForegroundColor Cyan; python -u smoke_bridge.py -v"
set "CMD_DEMO=chcp 65001 > $null; Set-Location -LiteralPath '%TOOLS%'; python -u demo_bridge.py --host %BRIDGE_HOST% --port %BRIDGE_PORT% --product-root '%PROD%' %DISPLAY_ID_ARG% %HOSTMODE% %DEMO_ARGS% %PAUSE_DEFAULT% %SMOKE_CMD%"

echo ===========================================================================
echo  routed health demo      build\%BUILDDIR%    bridge %BRIDGE_HOST%:%BRIDGE_PORT%
echo ===========================================================================
if not "%DISPLAY_IDS%"=="" echo  monitor.json displayIds : %DISPLAY_IDS%   ^(window 2 client id = first one^)
if "%DISPLAY_IDS%"=="" echo  monitor.json displayIds : ^(none read - window 2 falls back to DISPLAY-DEMO + auto register^)
if "%DRY_RUN%"=="1" (
    echo  [dry-run] nothing is started, these are the window commands:
    echo    window 1 : cmd /k "%CMD_HOST%"
    echo    window 2 : powershell -NoExit -Command "%CMD_DEMO%"
    if "%OPEN_TAIL%"=="1" echo    window 3 : powershell -NoExit -Command "%CMD_TBL%"
    if "%OPEN_TAIL%"=="1" echo    window 4 : powershell -NoExit -Command "%CMD_RT%"
    if "%OPEN_ERRLOG%"=="1" echo    window 5 : powershell -NoExit -Command "%CMD_ERR%"
    echo.
)

rem ---- window 1: SimHost console ------------------------------------------
if "%SELF_HOST%"=="1" goto win1_demo_owns
if "%HOST_UP%"=="1" goto win1_skip
echo [1] window 1: SimHost console       %BIN%
if "%DRY_RUN%"=="0" start "SimHost (routed health demo)" /D "%BIN%" cmd /k "%CMD_HOST%"
goto win1_done
:win1_skip
echo [1] window 1: SKIPPED - something already listens on %BRIDGE_HOST%:%BRIDGE_PORT%
echo              attaching to it; the log windows read %LOGDIR%
goto win1_done
:win1_demo_owns
echo [1] window 1: SimHost console       opened by window 2 (--self-host)
:win1_done

if "%DRY_RUN%"=="1" goto port_ready
if "%HOST_UP%"=="1" goto port_ready
if "%SELF_HOST%"=="1" goto port_ready
echo     waiting for %BRIDGE_HOST%:%BRIDGE_PORT% to accept connections ...
powershell -NoProfile -Command "for ($i = 0; $i -lt 60; $i++) { try { $c = New-Object Net.Sockets.TcpClient; $c.Connect('%BRIDGE_HOST%', %BRIDGE_PORT%); $c.Close(); exit 0 } catch { Start-Sleep -Milliseconds 500 } }; exit 1" >nul 2>nul
if errorlevel 1 echo [WARN] port %BRIDGE_PORT% not up after 30 s - check window 1 for load errors
:port_ready

rem ---- windows 3..5: the host-side evidence -------------------------------
if "%OPEN_TAIL%"=="0" goto tails_done
echo [2] window 3: health table tail      %TBL%
if "%DRY_RUN%"=="0" start "health_table.log (display + peer rows)" powershell -NoExit -Command "%CMD_TBL%"
echo [3] window 4: forward/strip tail     %RUNTIME%
if "%DRY_RUN%"=="0" start "runtime.log - bridge + monitor (live)" powershell -NoExit -Command "%CMD_RT%"
if "%OPEN_ERRLOG%"=="0" goto tails_done
echo [4] window 5: net.bridge WARN tail   %ERRLOG%
if "%DRY_RUN%"=="0" start "error.log - net.bridge (live)" powershell -NoExit -Command "%CMD_ERR%"
:tails_done

rem ---- window 2: the demo itself ------------------------------------------
echo [5] window 2: routed health demo     %TOOLS%
if "%DRY_RUN%"=="0" start "routed health demo (Enter = next step)" powershell -NoProfile -NoExit -Command "%CMD_DEMO%"

echo.
echo  window map
echo    1  SimHost console     boot log + plugin onLoad/onStart; Ctrl+C here to stop
echo    2  demo, client side   steps [0]..[7], Enter per step (unless --quick)
if "%OPEN_TAIL%"=="1" echo    3  health_table.log    1 s snapshots: Display + PeerHost rows
if "%OPEN_TAIL%"=="1" echo    4  runtime.log         net.bridge + monitor per-destination (role=)
if "%OPEN_ERRLOG%"=="1" echo    5  error.log           net.bridge WARN lines only
echo.
echo  read it like this
echo    window 3  the display (role 1) shows up as a Display row - monitor.json baseline
echo    window 3  a PeerHost row means the peer hot standby is feeding rows in
echo    window 4  the "role=" lines are monitor deciding the destinations: the role=2
echo              line tells how many peer rows it stripped out of the peer table
echo    window 4  bridge lines stay plain forward lines - no filtering lives in net.bridge
echo.
echo  shutdown : Ctrl+C in window 1 - watch window 4 for "onStop / onUnload" and the
echo             port closing; if the process then hangs it is the known host-side
echo             static-destruction issue (libsimfw ThreadPool), kill it in Task Manager
echo  gate     : python -u smoke_bridge.py -v   (PASS 45 / FAIL 0 / SKIP 2)
echo.
if "%NO_ARGS%"=="1" (
    echo press any key to close this launcher console ...
    pause > nul
)
endlocal
