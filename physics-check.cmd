@echo off
setlocal
cd /d "%~dp0"
if not exist results mkdir results
start "" /wait "build\LeWorld.exe" --physics-check --seed 742 --report results\physics-local.txt
set "RESULT=%ERRORLEVEL%"
type results\physics-local.txt
pause
exit /b %RESULT%
