@echo off
setlocal
rem Open SimEngine as a folder in VS2022 (CMake + GDB debugging)

set "ROOT=%~dp0.."
for %%I in ("%ROOT%") do set "ROOT=%%~fI"

set "VSDEV=%ProgramFiles%\Microsoft Visual Studio\2022\Community\Common7\IDE\devenv.exe"
if not exist "%VSDEV%" set "VSDEV=%ProgramFiles(x86)%\Microsoft Visual Studio\2022\Community\Common7\IDE\devenv.exe"
if not exist "%VSDEV%" (
  echo ERROR: devenv.exe not found
  exit /b 1
)

echo Opening folder in VS2022:
echo   %ROOT%
echo.
echo Next steps in VS:
echo   1. CMake preset = windows-mingw-debug
echo   2. Wait for CMake configure
echo   3. Startup item = SimEngine Debug (GDB)
echo   4. Press F5
echo.

start "" "%VSDEV%" "%ROOT%"
endlocal
