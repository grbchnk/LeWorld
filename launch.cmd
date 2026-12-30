@echo off
setlocal
cd /d "%~dp0"
if exist "build\LeWorld.exe" goto run
:compile
call build.cmd
if errorlevel 1 goto failed
:run
if /i "%~1"=="quick" goto quick
start "" "build\LeWorld.exe" %*
exit /b 0
:quick
if not exist results mkdir results
start "" /wait "build\LeWorld.exe" --quick --width 1920 --height 1080 --report results\quick-d3d11.txt
if errorlevel 1 goto failed
type results\quick-d3d11.txt
pause
exit /b 0
:failed
echo Check the errors above.
if /i "%~1"=="quick" if exist results\quick-d3d11.txt type results\quick-d3d11.txt
pause
exit /b 1
