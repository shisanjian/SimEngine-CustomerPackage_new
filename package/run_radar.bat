@echo off
setlocal
cd /d "%~dp0bin"
SimHost.exe models RadarScenario 20
endlocal
