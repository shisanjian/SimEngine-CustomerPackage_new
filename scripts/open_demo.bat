@echo off
rem Open customer demo notes and the prebuilt package folder
set "ROOT=%~dp0.."
cd /d "%ROOT%"
for %%I in ("%ROOT%") do set "ROOT=%%~fI"

start "" "%ROOT%\doc\客户演示说明.md"
explorer "%ROOT%\package"
