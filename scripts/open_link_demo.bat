@echo off
rem ===========================================================================
rem  built-in link demo - one click, self-contained, self-restoring, PASS/FAIL
rem
rem  Chain under test (monitor.status connects OUT by itself - MonitorLink):
rem
rem    SimHost.exe (monitor.status + MonitorLink)
rem        --HELLO(role=peer_monitor, name=<hostId>)------------->   peer endpoint
rem        <--HELLO_ACK(code=0, "ok:<peer id>")--
rem        --HEALTH_TABLE(targetRole == link.reportRole, 1/s)-->    peer endpoint
rem        <-->PING / PONG       --BYE-->       <--ERROR(reject)--
rem
rem    The "peer endpoint" is tools\external_sim\fake_peer_monitor.py: it counts
rem    the tables it got and ends with [PASS] / [FAIL] (exit code 0 / 1).
rem
rem    No new bus topic is involved: the outbound side reads the routed table
rem    (monitor/plugin_health_routed, targetRole == link.reportRole) and the
rem    inbound side injects simfw/peer_health_table - the very same path used by
rem    net.bridge when it receives a whole peer table.
rem
rem  What this launcher does - no manual config editing, no leftover state:
rem    [0] restore a leftover backup, if any (an earlier run was interrupted?)
rem    [1] pick a free peer port (6200 upward, or --port)
rem    [2] backup  <prod>\config\monitor.json -> monitor.json.linkdemo.bak
rem    [3] patch   link.enabled=true, link.peers=[{id,127.0.0.1,port}]
rem    [4] start   SimHost.exe in <prod>\bin (background; stdout -> link_demo_*.log)
rem    [5] run     fake_peer_monitor.py in this console (live [PASS] at the end)
rem    [6] stream  the link lines of today's runtime.log (skip: --no-tail)
rem    [7] stop    the host started in [4]; restore monitor.json (keep: --keep)
rem
rem  Usage
rem    scripts\open_link_demo.bat                      default vs2022-mingw
rem    scripts\open_link_demo.bat vs2022-mingw-debug   Debug build
rem    scripts\open_link_demo.bat --port 6204          peer port (default: auto)
rem    scripts\open_link_demo.bat --tables 5           tables = pass (default 3)
rem    scripts\open_link_demo.bat --seconds 30         peer time budget (default 24)
rem    scripts\open_link_demo.bat --quiet              no per-table dump
rem    scripts\open_link_demo.bat --keep               leave monitor.json patched
rem    scripts\open_link_demo.bat --keep-host          leave SimHost.exe running
rem    scripts\open_link_demo.bat --no-tail            no live runtime.log window
rem    scripts\open_link_demo.bat --force              run even if SimHost.exe is up
rem    scripts\open_link_demo.bat --restore-only       only restore monitor.json
rem    scripts\open_link_demo.bat --dry-run            print the plan, start nothing
rem
rem  Exit code: 0 = [PASS] (peer got the expected tables), 1 = [FAIL]
rem             - usable as a CI gate, no log scraping needed.
rem
rem  Live show tip: monitor.json is patched only for the duration of the run;
rem  host-side evidence lives in <prod>\config\logs\<today>\runtime.log and the
rem  peer rows land in <prod>\config\logs\health_table.log.
rem
rem  Keep this file ASCII-only: cmd.exe parses .bat with the OEM code page
rem  (GBK on zh-CN); UTF-8 Chinese inside a .bat merges lines and breaks it
rem  - same rule as scripts\open_routed_demo.bat (doc section 8.6).
rem ===========================================================================
if "%~1"=="" set "NO_ARGS=1"
setlocal EnableExtensions

rem ---- console code page: UTF-8, so the python side prints Chinese correctly
rem      (cmd would otherwise render it with GBK and produce mojibake) ------
for /f "tokens=2 delims=:" %%C in ('chcp') do set "OLDCP=%%C"
set "OLDCP=%OLDCP: =%"
chcp 65001 > nul
rem ---- the python side (peer endpoint) must speak UTF-8 in both cases: on a
rem      real console (chcp 65001 already says so) and when its stdout is a
rem      file/pipe (python would otherwise fall back to the ANSI code page)
set "PYTHONIOENCODING=utf-8"

rem ---- repo root, from this script's location -----------------------------
set "ROOT=%~dp0.."
for %%I in ("%ROOT%") do set "ROOT=%%~fI"

rem ---- argument 1: build directory under build\ (optional) ----------------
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

rem ---- remaining arguments: launcher switches -----------------------------
set "PEER_PORT="
set "TABLES=3"
set "SECONDS=24"
set "QUIET=0"
set "KEEP_CFG=0"
set "KEEP_HOST=0"
set "OPEN_TAIL=1"
set "FORCE=0"
set "RESTORE_ONLY=0"
set "DRY_RUN=0"
:collect_args
if "%~1"=="" goto args_done
if /i "%~1"=="--port"         goto want_port
if /i "%~1"=="--tables"       goto want_tables
if /i "%~1"=="--seconds"      goto want_seconds
if /i "%~1"=="--quiet"        goto want_quiet
if /i "%~1"=="--keep"         goto want_keep
if /i "%~1"=="--keep-host"    goto want_keephost
if /i "%~1"=="--no-tail"      goto want_notail
if /i "%~1"=="--force"        goto want_force
if /i "%~1"=="--restore-only" goto want_restore
if /i "%~1"=="--dry-run"      goto want_dryrun
echo [ERROR] unknown switch: %~1
echo         see the usage block at the top of this file
exit /b 2
:want_port
set "PEER_PORT=%~2"
shift
shift
goto collect_args
:want_tables
set "TABLES=%~2"
shift
shift
goto collect_args
:want_seconds
set "SECONDS=%~2"
shift
shift
goto collect_args
:want_quiet
set "QUIET=1"
shift
goto collect_args
:want_keep
set "KEEP_CFG=1"
shift
goto collect_args
:want_keephost
set "KEEP_HOST=1"
shift
goto collect_args
:want_notail
set "OPEN_TAIL=0"
shift
goto collect_args
:want_force
set "FORCE=1"
shift
goto collect_args
:want_restore
set "RESTORE_ONLY=1"
shift
goto collect_args
:want_dryrun
set "DRY_RUN=1"
shift
goto collect_args
:args_done
if "%TABLES%"==""  set "TABLES=3"
if "%SECONDS%"=="" set "SECONDS=24"

rem ---- paths -------------------------------------------------------------
set "PROD=%ROOT%\build\%BUILDDIR%"
set "BIN=%PROD%\bin"
set "CFG=%PROD%\config\monitor.json"
set "BAK=%CFG%.linkdemo.bak"
set "TOOLS=%ROOT%\tools\external_sim"
set "PEER=%TOOLS%\fake_peer_monitor.py"
set "LOGDIR=%PROD%\config\logs"
set "HOSTOUT=%LOGDIR%\link_demo_simhost_stdout.log"
set "HOSTERR=%LOGDIR%\link_demo_simhost_stderr.log"

if "%RESTORE_ONLY%"=="1" goto restore_only

if not exist "%BIN%\SimHost.exe" (
    echo [ERROR] not found: "%BIN%\SimHost.exe"
    echo         build it first: powershell -File scripts\vs_cmake_build.ps1 -BuildDir build\%BUILDDIR%
    exit /b 1
)
if not exist "%CFG%" (
    echo [ERROR] not found: "%CFG%"
    echo         the product config is staged by the build, re-run the build script
    exit /b 1
)
if not exist "%PEER%" (
    echo [ERROR] not found: "%PEER%"
    exit /b 1
)
where python >nul 2>nul
if errorlevel 1 (
    echo [ERROR] python not found in PATH
    exit /b 1
)

rem ---- [1] peer port: the given one, or the first free one from 6200 up ---
if not "%PEER_PORT%"=="" goto port_ready
for /f "usebackq delims=" %%P in (`powershell -NoProfile -Command "$p=6200; while ($p -lt 6300) { try { $l=[Net.Sockets.TcpListener]::new([Net.IPAddress]::Loopback,$p); $l.Start(); $l.Stop(); $p; break } catch { $p++ } }"`) do set "PEER_PORT=%%P"
if "%PEER_PORT%"=="" set "PEER_PORT=6200"
:port_ready

rem ---- a host already up? a second one would fight for bridge port 6100 ---
set "HOST_UP=0"
tasklist /fi "imagename eq SimHost.exe" 2>nul | find /i "SimHost.exe" >nul
if not errorlevel 1 set "HOST_UP=1"
if "%HOST_UP%"=="1" if "%FORCE%"=="0" (
    echo [ERROR] SimHost.exe is already running.
    echo         A second host would fight for bridge port 6100 and for
    echo         monitor.json. Close it first, or re-run with --force ^(the
    echo         built-in link itself does not need port 6100^).
    exit /b 1
)

rem ---- today's runtime.log (kept in a variable for the tail and the summary)
for /f "usebackq delims=" %%D in (`powershell -NoProfile -Command "Get-Date -Format yyyy-MM-dd"`) do set "TODAY=%%D"
set "RUNTIME=%LOGDIR%\%TODAY%\runtime.log"
set "PEER_ARGS=--host 127.0.0.1 --port %PEER_PORT% --expect-tables %TABLES% --duration %SECONDS%"

echo ===========================================================================
echo  built-in link demo      build\%BUILDDIR%      peer 127.0.0.1:%PEER_PORT%
echo ===========================================================================
echo  host            %BIN%\SimHost.exe
echo  config patched  link.enabled=true, link.peers=[{PEER-MONITOR,127.0.0.1,%PEER_PORT%}]
echo  peer endpoint   fake_peer_monitor.py  (pass = %TABLES% tables, budget %SECONDS%s)
echo  gate            exit code 0 = [PASS], 1 = [FAIL]
echo.

if "%DRY_RUN%"=="1" goto plan

rem ---- [0] a leftover backup means the previous run did not finish -------
if exist "%BAK%" (
    echo [warn] leftover backup found - restoring it before we start
    copy /y "%BAK%" "%CFG%" >nul
)

rem ---- [2] backup the current config -------------------------------------
copy /y "%CFG%" "%BAK%" >nul
if errorlevel 1 (
    echo [ERROR] cannot write "%BAK%"
    exit /b 1
)

rem ---- [3] patch monitor.json: enable the link, point it at the peer -----
rem      two exact text edits (both patterns are unique in the file) and no
rem      JSON parsing at all - monitor.json carries // comments on purpose
call :patch_cfg
if errorlevel 1 (
    echo [ERROR] could not patch "%CFG%" - restoring the backup
    copy /y "%BAK%" "%CFG%" >nul
    exit /b 1
)
echo [1] monitor.json patched - link.enabled=true, peer 127.0.0.1:%PEER_PORT%

rem ---- [4] start the host: background, stdout/stderr to log files --------
rem      the pid travels through a small file on purpose: piping Start-Process
rem      through "for /f" would hang here, because the new process inherits the
rem      pipe handle and never releases it (seen on the first live run)
if not exist "%LOGDIR%" mkdir "%LOGDIR%" >nul 2>nul
set "PIDFILE=%LOGDIR%\link_demo_simhost.pid"
if exist "%PIDFILE%" del /q "%PIDFILE%" >nul 2>nul
powershell -NoProfile -Command "$p = Start-Process -FilePath '%BIN%\SimHost.exe' -WorkingDirectory '%BIN%' -PassThru -RedirectStandardOutput '%HOSTOUT%' -RedirectStandardError '%HOSTERR%'; [IO.File]::WriteAllText('%PIDFILE%', [string]$p.Id)"
set "HOST_PID="
if exist "%PIDFILE%" for /f "usebackq delims=" %%P in ("%PIDFILE%") do set "HOST_PID=%%P"
if "%HOST_PID%"=="" (
    echo [ERROR] failed to start "%BIN%\SimHost.exe"
    goto cleanup_fail
)
echo [2] SimHost.exe started, pid %HOST_PID%   (stdout: "%HOSTOUT%")
echo     waiting 3 s for monitor.status + MonitorLink to come up ...
powershell -NoProfile -Command "Start-Sleep -Seconds 3" >nul
tasklist /fi "pid eq %HOST_PID%" 2>nul | find "%HOST_PID%" >nul
if errorlevel 1 (
    echo [ERROR] SimHost.exe exited right away - see "%HOSTOUT%" and "%HOSTERR%"
    goto cleanup_fail
)

rem ---- [6] live window on the host-side link lines (optional) -----------
if "%OPEN_TAIL%"=="0" goto no_tail
echo [3] opening a window on the link lines of "%RUNTIME%"
start "runtime.log - built-in link (live)" powershell -NoProfile -NoExit -Command "chcp 65001 > $null; Write-Host 'runtime.log - built-in link lines (HELLO / PEER-MONITOR / port %PEER_PORT%)' -ForegroundColor Cyan; Get-Content -LiteralPath '%RUNTIME%' -Wait -Tail 60 -Encoding UTF8 | Select-String -Pattern 'HELLO|PEER-MONITOR|%PEER_PORT%' | ForEach-Object { $_.Line }"
:no_tail

rem ---- [5] the peer endpoint: prints [PASS]/[FAIL]; its exit code is ours --
if "%QUIET%"=="1" set "PEER_ARGS=%PEER_ARGS% --quiet"
if not "%QUIET%"=="1" set "PEER_ARGS=%PEER_ARGS% --verbose"
echo [4] running the peer endpoint - it answers HELLO_ACK and counts tables
echo.
pushd "%TOOLS%"
python -u fake_peer_monitor.py %PEER_ARGS%
set "PEER_RC=%errorlevel%"
popd
echo.

rem ---- [7] stop the host we started, then restore the config -------------
if "%KEEP_HOST%"=="1" goto keep_host
echo [5] stopping SimHost.exe (pid %HOST_PID%) ...
taskkill /pid %HOST_PID% /t /f >nul 2>nul
goto host_done
:keep_host
echo [5] SimHost.exe left running on purpose (--keep-host), pid %HOST_PID%
:host_done
if exist "%PIDFILE%" del /q "%PIDFILE%" >nul 2>nul

if "%KEEP_CFG%"=="1" goto keep_cfg
copy /y "%BAK%" "%CFG%" >nul
del /q "%BAK%" >nul 2>nul
echo [6] monitor.json restored (link.enabled back to its previous value)
goto cfg_done
:keep_cfg
echo [6] monitor.json left patched (--keep), backup kept at "%BAK%"
:cfg_done

echo.
echo ===========================================================================
if "%PEER_RC%"=="0" (
    echo  [PASS] built-in link OK - the peer endpoint received the health tables
) else (
    echo  [FAIL] the peer endpoint did not get the tables it expected
)
echo  host stdout      "%HOSTOUT%"
echo  host runtime log "%RUNTIME%"
echo  peer summary     printed above: [done] ... [PASS]/[FAIL]
echo ===========================================================================
echo  next: scripts\open_routed_demo.bat  (route tables to a display + a peer)
echo.
if "%NO_ARGS%"=="1" (
    echo press any key to close this launcher console ...
    pause > nul
)
endlocal & chcp %OLDCP% > nul & exit /b %PEER_RC%

rem ===========================================================================
rem  alternate entries and subroutines - never reached by falling through
rem ===========================================================================
:cleanup_fail
if not "%HOST_PID%"=="" taskkill /pid %HOST_PID% /t /f >nul 2>nul
if exist "%PIDFILE%" del /q "%PIDFILE%" >nul 2>nul
if exist "%BAK%" (
    copy /y "%BAK%" "%CFG%" >nul
    del /q "%BAK%" >nul 2>nul
    echo     monitor.json restored
)
echo     nothing left running, the config is clean
if "%NO_ARGS%"=="1" pause > nul
endlocal & chcp %OLDCP% > nul & exit /b 1

:plan
echo [dry-run] nothing is started and nothing is patched; the plan is:
echo   1  backup "%CFG%"  -^>  "%BAK%"
echo   2  patch  link.enabled=true, link.peers=[{PEER-MONITOR,127.0.0.1,%PEER_PORT%}]
echo   3  start  "%BIN%\SimHost.exe"   cwd "%BIN%"   stdout "%HOSTOUT%"
echo   4  run    cd "%TOOLS%" ^&^& python -u fake_peer_monitor.py --host 127.0.0.1 --port %PEER_PORT% --expect-tables %TABLES% --duration %SECONDS%
echo   5  tail   "%RUNTIME%"   (lines matching HELLO / PEER-MONITOR / %PEER_PORT%)
echo   6  stop   the host started in step 3, then restore "%CFG%"
echo   gate : exit code 0 = [PASS], 1 = [FAIL]
endlocal & chcp %OLDCP% > nul & exit /b 0

:restore_only
if not exist "%BAK%" (
    echo nothing to restore - no "%BAK%" ^(the config was never patched^)
    endlocal & chcp %OLDCP% > nul & exit /b 0
)
copy /y "%BAK%" "%CFG%" >nul
del /q "%BAK%" >nul 2>nul
echo [ok] "%CFG%" restored from the backup
endlocal & chcp %OLDCP% > nul & exit /b 0

:patch_cfg
rem  two unique text edits inside monitor.json; no JSON parsing at all (the file
rem  carries // comments on purpose). chr(34) keeps double quotes off the
rem  command line, so cmd.exe never sees a nested quote. exit /b 1 = no pattern
rem  matched (the field naming changed?), the caller then restores the backup.
python -c "import io,sys; q=chr(34); p=r'%CFG%'; t=io.open(p,encoding='utf-8',newline='').read(); a=q+'enabled'+q+': false,'; b=q+'enabled'+q+': true,'; c=q+'peers'+q+': [],'; d=q+'peers'+q+': [ { '+q+'id'+q+': '+q+'PEER-MONITOR'+q+', '+q+'host'+q+': '+q+'127.0.0.1'+q+', '+q+'port'+q+': %PEER_PORT% } ],'; n=t.replace(a,b).replace(c,d); sys.exit(1) if ('PEER-MONITOR' not in n or a in n) else io.open(p,'w',encoding='utf-8',newline='').write(n)"
exit /b %errorlevel%
