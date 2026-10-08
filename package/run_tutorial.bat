@echo off
setlocal
cd /d "%~dp0bin"
SimHost.exe models TutorialScenario 5
endlocal
