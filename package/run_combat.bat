@echo off
setlocal
cd /d "%~dp0bin"
SimHost.exe models CombatScenario 40
endlocal
