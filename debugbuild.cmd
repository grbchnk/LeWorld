@echo off
setlocal
cd /d "%~dp0"
if /i "%VSCMD_ARG_TGT_ARCH%"=="x64" goto ready
set "FINDER=%ProgramFiles(x86)%\Microsoft Visual Studio\Installer\vswhere.exe"
for /f "usebackq tokens=*" %%I in (`"%FINDER%" -latest -products * -requires Microsoft.VisualStudio.Component.VC.Tools.x86.x64 -property installationPath`) do set "VS=%%I"
if not defined VS if exist "%ProgramFiles(x86)%\Microsoft Visual Studio\2022\BuildTools\VC\Tools\MSVC" set "VS=%ProgramFiles(x86)%\Microsoft Visual Studio\2022\BuildTools"
if not defined VS (echo Install Visual Studio C++ Build Tools and Windows SDK & exit /b 1)
call "%VS%\Common7\Tools\VsDevCmd.bat" -no_logo -arch=x64 -host_arch=x64
if errorlevel 1 exit /b 1
:ready
if not exist build mkdir build
copy /Y third_party\entasis\entasis.dll build\entasis.dll >nul || exit /b 1
rc /nologo /I src /fo build\leworld.res src\leworld.rc || exit /b 1
cl /nologo /Ithird_party\entasis\include /DENTASIS_USE_SHARED /std:c++20 /utf-8 /permissive- /EHsc /O2 /MD /Zi /W4 /MP3 /DNOMINMAX /DUNICODE /D_UNICODE /DWIN32_LEAN_AND_MEAN /Fo:build\ src\*.cpp build\leworld.res /Fe:build\Test.exe /link /SUBSYSTEM:WINDOWS /STACK:4194304 /DELAYLOAD:entasis.dll delayimp.lib /ENTRY:wmainCRTStartup third_party\entasis\entasis.lib user32.lib gdi32.lib d3d11.lib dxgi.lib d3dcompiler.lib windowscodecs.lib ole32.lib
exit /b %errorlevel%
