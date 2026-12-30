@echo off
setlocal EnableExtensions
set "ROOT=%~dp0.."
for %%I in ("%ROOT%") do set "ROOT=%%~fI"
set "VSWHERE=%ProgramFiles(x86)%\Microsoft Visual Studio\Installer\vswhere.exe"
set "VSROOT="
for /f "usebackq delims=" %%I in (`"%VSWHERE%" -latest -products * -requires Microsoft.VisualStudio.Component.VC.Tools.x86.x64 -property installationPath`) do set "VSROOT=%%I"
if not defined VSROOT exit /b 1
call "%VSROOT%\Common7\Tools\VsDevCmd.bat" -arch=x64 -host_arch=x64 -no_logo >nul
if not exist "%ROOT%\build\ui-preview" mkdir "%ROOT%\build\ui-preview"
pushd "%ROOT%\build\ui-preview"
rc /nologo /I "%ROOT%\src\FrameUnlocker" /fo resources.res "%ROOT%\src\FrameUnlocker\resources.rc"
if errorlevel 1 exit /b 1
cl /nologo /std:c++17 /EHsc /O2 /MT /utf-8 /DUNICODE /D_UNICODE /W4 "%ROOT%\src\FrameUnlocker\main.cpp" /Fe:"%ROOT%\build\ui-preview\FrameUnlockerPreview.exe" /link /SUBSYSTEM:WINDOWS /MACHINE:X64 /MANIFEST:EMBED /MANIFESTUAC:"level='asInvoker' uiAccess='false'" user32.lib gdi32.lib d2d1.lib dwrite.lib dwmapi.lib ole32.lib windowscodecs.lib comdlg32.lib resources.res
if errorlevel 1 exit /b 1
popd
echo Preview GUI ready: %ROOT%\build\ui-preview\FrameUnlockerPreview.exe
