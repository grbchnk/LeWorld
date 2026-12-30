@echo off
setlocal
cd /d "%~dp0"
if not exist "build\LeWorld.exe" call build.cmd
if not exist "build\LeWorld.exe" goto failed
set "OUT=results\local-%RANDOM%-%RANDOM%"
mkdir "%OUT%" || goto failed
for %%A in (test physics-check smoke quick stream-check flight-check caves) do (
    echo Running %%A
    start "" /wait "build\LeWorld.exe" --%%A --seed 742 --width 1280 --height 720 --view-distance 960 --report "%OUT%\%%A.txt"
    if errorlevel 1 goto failed
)
for %%A in (0 3) do (
    start "" /wait "build\LeWorld.exe" --seed 742 --view 10 --grid %%A --width 1280 --height 720 --shot "%OUT%\cave-%%A.png" --report "%OUT%\cave-%%A.txt"
    if errorlevel 1 goto failed
)
type "%OUT%\flight-check.txt"
echo Completed. Logs and screenshots in %OUT%
pause
exit /b 0
:failed
echo Failed. See the latest report in %OUT%
pause
exit /b 1
