@echo off
setlocal
pushd "%~dp0" || exit /b 1
set "VCVARS=D:\Program Files\Microsoft Visual Studio\2022\Community\VC\Auxiliary\Build\vcvars64.bat"
if exist "%VCVARS%" goto setup
set "WHEREVS=%ProgramFiles(x86)%\Microsoft Visual Studio\Installer\vswhere.exe"
if not exist "%WHEREVS%" goto missing
pushd "%ProgramFiles(x86)%\Microsoft Visual Studio\Installer" || goto missing
for /f "usebackq delims=" %%i in (`vswhere.exe -latest -products * -version "[17.0,18.0)" -requires Microsoft.VisualStudio.Component.VC.Tools.x86.x64 -property installationPath`) do set "VCVARS=%%i\VC\Auxiliary\Build\vcvars64.bat"
popd
if not exist "%VCVARS%" goto missing
:setup
call "%VCVARS%" || goto fail
if not exist build mkdir build
rc.exe /nologo /c65001 /I resources /fo build\app.res resources\app.rc || goto fail
set "FLAGS=/nologo /MP /std:c++20 /permissive- /utf-8 /EHsc /W4 /O2 /MT /GL /DUNICODE /D_UNICODE /D_WIN32_WINNT=0x0A00"
set "LIBS=user32.lib gdi32.lib gdiplus.lib shell32.lib comdlg32.lib comctl32.lib advapi32.lib dwmapi.lib setupapi.lib hid.lib version.lib ole32.lib winhttp.lib bcrypt.lib"
set "LINKFLAGS=/LTCG /OPT:REF /OPT:ICF /INCREMENTAL:NO /MACHINE:X64 /MANIFEST:NO"
cl.exe %FLAGS% /DNDEBUG /Fo"build\\" /Fe"build\LogiBatteryTray_v2.6.1.exe" src\*.cpp build\app.res /link %LINKFLAGS% /SUBSYSTEM:WINDOWS %LIBS% || goto fail
if /i not "%~1"=="test" goto success
cl.exe %FLAGS% /Isrc /Fo"build\\" /Fe"build\native_tests.exe" tests\native_tests.cpp build\appearance_dialog.obj build\device_manager_dialog.obj build\taskbar_bar.obj build\settings.obj build\renderer.obj build\native_hid.obj build\hidpp_client.obj build\updater.obj build\upgrade_manager.obj build\app.res /link %LINKFLAGS% /SUBSYSTEM:CONSOLE %LIBS% || goto fail
build\native_tests.exe || goto fail
:success
popd
exit /b 0
:missing
echo Visual Studio 2022 with MSVC x64 and Windows SDK is required.
:fail
popd
exit /b 1
