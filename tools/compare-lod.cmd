@echo off
setlocal
cd /d "%~dp0"
set "game=LeWorld.exe"
if not exist "%game%" set "game=..\build\LeWorld.exe"
if not exist "%game%" exit /b 1
set "out=lod-742-%RANDOM%-%RANDOM%"
mkdir "%out%" || exit /b 1
set "options=--seed 742 --width 1280 --height 720 --msaa 4 --quality 2 --view-distance 832 --aim --no-hud --no-vsync"
for %%V in (1 3 4 10 13 14 17) do (
    for %%M in (distance screen) do (
        echo View %%V, %%M
        start "" /wait "%game%" %options% --lod %%M --view %%V --fixed --bench 90 --shot "%out%\%%V-%%M.png" --csv "%out%\%%V-%%M.csv" --report "%out%\%%V-%%M.txt"
        if errorlevel 1 goto failed
    )
)
for %%M in (screen distance) do (
    echo Flight, %%M
    start "" /wait "%game%" %options% --lod %%M --path 0 --bench 240 --csv "%out%\flight-%%M.csv" --report "%out%\flight-%%M.txt"
    if errorlevel 1 goto failed
    echo Panorama without joints, %%M
    start "" /wait "%game%" %options% --lod %%M --view 4 --fixed --bench 90 --no-far-detail --shot "%out%\plain-%%M.png" --report "%out%\plain-%%M.txt"
    if errorlevel 1 goto failed
)
echo Finished. See %out%
pause
exit /b 0
:failed
echo Failed. See %out% for details.
pause
exit /b 1
