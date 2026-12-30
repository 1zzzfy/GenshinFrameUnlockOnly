@echo off
setlocal EnableExtensions

set "ROOT=%~dp0"
if "%ROOT:~-1%"=="\" set "ROOT=%ROOT:~0,-1%"

set "VSWHERE=%ProgramFiles(x86)%\Microsoft Visual Studio\Installer\vswhere.exe"
if not exist "%VSWHERE%" (
    echo [ERROR] vswhere.exe not found. Install Visual Studio 2022 with the C++ x64 toolchain.
    exit /b 1
)

set "VSROOT="
for /f "usebackq delims=" %%I in (`"%VSWHERE%" -latest -products * -requires Microsoft.VisualStudio.Component.VC.Tools.x86.x64 -property installationPath`) do set "VSROOT=%%I"
if not defined VSROOT (
    echo [ERROR] No Visual Studio installation with the C++ x64 toolchain was found.
    exit /b 1
)

call "%VSROOT%\Common7\Tools\VsDevCmd.bat" -arch=x64 -host_arch=x64 -no_logo >nul
if errorlevel 1 (
    echo [ERROR] Failed to initialize the Visual Studio x64 environment.
    exit /b 1
)

set "MHINC=%ROOT%\third_party\minhook\include"
set "MHSRC=%ROOT%\third_party\minhook\src"
set "DIST=%ROOT%\dist\bin"
set "TEST=%ROOT%\build\tests"
set "OBJ=%ROOT%\build\obj"
set "MHLIB=%OBJ%\minhook\minhook.lib"
set "COMMON=/nologo /std:c++17 /EHsc /O2 /MT /utf-8 /DUNICODE /D_UNICODE /W4"

for %%D in ("%DIST%" "%TEST%" "%OBJ%\minhook" "%OBJ%\core" "%OBJ%\gui" "%OBJ%\test-core" "%OBJ%\test-target" "%OBJ%\smoke" "%OBJ%\unit") do (
    if not exist %%D mkdir %%D
)

echo [1/7] Building MinHook from source with the active MSVC toolchain...
pushd "%OBJ%\minhook"
cl /nologo /O2 /MT /W4 /TC /I"%MHSRC%" /I"%MHINC%" /c "%MHSRC%\buffer.c" "%MHSRC%\hook.c" "%MHSRC%\trampoline.c" "%MHSRC%\hde\hde64.c"
if errorlevel 1 (
    popd
    goto :build_failed
)
lib /nologo /OUT:"%MHLIB%" buffer.obj hook.obj trampoline.obj hde64.obj
if errorlevel 1 (
    popd
    goto :build_failed
)
popd

echo [2/7] Building release core DLL...
pushd "%OBJ%\core"
cl %COMMON% /LD /I"%MHINC%" "%ROOT%\src\FrameUnlockCore\FrameUnlockCore.cpp" /Fe:"%DIST%\FrameUnlockCore.dll" /link /SUBSYSTEM:WINDOWS /MACHINE:X64 "%MHLIB%"
if errorlevel 1 (
    popd
    goto :build_failed
)
popd

echo [3/7] Building release launcher GUI...
pushd "%OBJ%\gui"
rc /nologo /I "%ROOT%\src\FrameUnlocker" /fo resources.res "%ROOT%\src\FrameUnlocker\resources.rc"
if errorlevel 1 (
    popd
    goto :build_failed
)
cl %COMMON% "%ROOT%\src\FrameUnlocker\main.cpp" /Fe:"%DIST%\FrameUnlocker.exe" /link /SUBSYSTEM:WINDOWS /MACHINE:X64 /MANIFEST:EMBED /MANIFESTUAC:"level='requireAdministrator' uiAccess='false'" user32.lib gdi32.lib d2d1.lib dwrite.lib dwmapi.lib ole32.lib windowscodecs.lib resources.res
if errorlevel 1 (
    popd
    goto :build_failed
)
popd

echo [4/7] Building test-only DLL...
pushd "%OBJ%\test-core"
cl %COMMON% /DFRAMEUNLOCK_TESTING /LD /I"%MHINC%" "%ROOT%\src\FrameUnlockCore\FrameUnlockCore.cpp" /Fe:"%TEST%\FrameUnlockCoreTest.dll" /link /SUBSYSTEM:WINDOWS /MACHINE:X64 "%MHLIB%"
if errorlevel 1 (
    popd
    goto :build_failed
)
popd

echo [5/7] Building mock target and injector smoke test...
pushd "%OBJ%\test-target"
cl %COMMON% "%ROOT%\src\tests\TestTarget.cpp" /Fe:"%TEST%\TestTarget.exe" /link /SUBSYSTEM:CONSOLE /MACHINE:X64
if errorlevel 1 (
    popd
    goto :build_failed
)
popd

pushd "%OBJ%\smoke"
cl %COMMON% "%ROOT%\src\tests\InjectSmoke.cpp" /Fe:"%TEST%\InjectSmokeTest.exe" /link /SUBSYSTEM:CONSOLE /MACHINE:X64
if errorlevel 1 (
    popd
    goto :build_failed
)
popd

echo [6/7] Building unit test...
pushd "%OBJ%\unit"
cl %COMMON% "%ROOT%\src\tests\FrameUnlockTests.cpp" /Fe:"%TEST%\FrameUnlockTests.exe" /link /SUBSYSTEM:CONSOLE /MACHINE:X64 bcrypt.lib
if errorlevel 1 (
    popd
    goto :build_failed
)
popd

echo [7/7] Staging test configuration...
copy /Y "%ROOT%\config.example.ini" "%TEST%\FrameUnlock.ini" >nul
if errorlevel 1 goto :build_failed

echo.
echo Build succeeded:
echo   %DIST%\FrameUnlocker.exe
echo   %DIST%\FrameUnlockCore.dll
echo.
echo Run "run-tests.ps1" to execute the offline checks.
exit /b 0

:build_failed
echo.
echo [ERROR] Build failed. See the compiler output above.
exit /b 1
