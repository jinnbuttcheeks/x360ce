@echo off
:: Builds x360ce Lite and its tests into Lite\build, and runs the tests that need no controller or driver.
:: Needs the C++ tools of Visual Studio 2022 or later, and nothing else.
setlocal EnableExtensions
cd /d "%~dp0"

set "VS="
for /f "usebackq delims=" %%i in (`"%ProgramFiles(x86)%\Microsoft Visual Studio\Installer\vswhere.exe" -latest -products * -requires Microsoft.VisualStudio.Component.VC.Tools.x86.x64 -property installationPath`) do set "VS=%%i"
if not defined VS (
    echo ERROR: The C++ tools of Visual Studio were not found.
    exit /b 1
)
call "%VS%\VC\Auxiliary\Build\vcvars64.bat" >nul || exit /b 1
if not exist build\obj mkdir build\obj

set "CFLAGS=/nologo /std:c++latest /O1 /GL /Gy /Gw /GS /guard:cf /W4 /WX /permissive- /utf-8 /MT /EHs-c- /GR- /DUNICODE /D_UNICODE /DNOMINMAX /DWIN32_LEAN_AND_MEAN /D_WIN32_WINNT=0x0A00 /D_HAS_EXCEPTIONS=0 /Fobuild\obj\"
set "LFLAGS=/nologo /LTCG /OPT:REF /OPT:ICF /DYNAMICBASE /HIGHENTROPYVA /NXCOMPAT /CETCOMPAT /GUARD:CF"

cl %CFLAGS% tests\sens_tests.cpp /Fe:build\sens_tests.exe /link %LFLAGS% /SUBSYSTEM:CONSOLE || exit /b 1
build\sens_tests.exe || exit /b 1

rc /nologo /fo build\obj\lite.res src\lite.rc || exit /b 1
cl %CFLAGS% src\main.cpp src\pad_loop.cpp src\hidhide.cpp build\obj\lite.res /Fe:build\x360ce-lite.exe /link %LFLAGS% /MANIFEST:NO /SUBSYSTEM:WINDOWS user32.lib shell32.lib comctl32.lib cfgmgr32.lib || exit /b 1
if exist tests\e2e.cpp (
    cl %CFLAGS% tests\e2e.cpp /Fe:build\lite_e2e.exe /link %LFLAGS% /SUBSYSTEM:CONSOLE user32.lib || exit /b 1
)

copy /y ..\App.v4\Resources\ViGEmClient\x64\ViGEmClient.dll build\ >nul || exit /b 1
copy /y ..\Resources\Licenses\ViGEm\LICENSE build\ViGEmClient.LICENSE.txt >nul || exit /b 1
echo Built %~dp0build\x360ce-lite.exe
