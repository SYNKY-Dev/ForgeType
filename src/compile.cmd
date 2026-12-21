@echo off
setlocal
for /f "usebackq tokens=*" %%i in (`"%ProgramFiles(x86)%\Microsoft Visual Studio\Installer\vswhere.exe" -latest -products * -requires Microsoft.VisualStudio.Component.VC.Tools.x86.x64 -property installationPath`) do set "VS=%%i"
if not defined VS exit /b 1
call "%VS%\VC\Auxiliary\Build\vcvars64.bat" || exit /b 1
set "R=rnnoise-0.2\src"
set "O=obs-studio-32.2.2"
set "COMMON=/nologo /O2 /MD /utf-8 /D_CRT_SECURE_NO_WARNINGS /I rnnoise-0.2\include"
if not exist noise.lib (
cl %COMMON% /std:c11 /D__SSE2__ /Drestrict=__restrict /D_USE_MATH_DEFINES /I %R% /c %R%\denoise.c %R%\rnn.c %R%\pitch.c %R%\kiss_fft.c %R%\celt_lpc.c %R%\nnet.c %R%\nnet_default.c %R%\parse_lpcnet_weights.c %R%\rnnoise_data.c %R%\rnnoise_tables.c || exit /b 1
lib /nologo /out:noise.lib denoise.obj rnn.obj pitch.obj kiss_fft.obj celt_lpc.obj nnet.obj nnet_default.obj parse_lpcnet_weights.obj rnnoise_data.obj rnnoise_tables.obj || exit /b 1
)
set "CPP=%COMMON% /std:c++17 /EHsc /I . /I %O%\libobs /I %O%\frontend\api /I %O%\deps\w32-pthreads /DNOMINMAX"
if not exist obs.lib (
echo LIBRARY obs.dll> obs.def
echo EXPORTS>> obs.def
for /f "tokens=4" %%s in ('dumpbin /nologo /exports "%ProgramFiles%\obs-studio\bin\64bit\obs.dll" ^| findstr /R /C:" [0-9A-F][0-9A-F]* [0-9A-F][0-9A-F]* [a-zA-Z_]"') do echo %%s>> obs.def
lib /nologo /machine:x64 /def:obs.def /out:obs.lib || exit /b 1
)
cl %CPP% activity.cpp user32.lib /Fe:ForgeType-Activity-0140B1.exe /link /SUBSYSTEM:WINDOWS || exit /b 1
set "ACTIVITY_HASH="
for /f %%h in ('pwsh.exe -NoProfile -Command "(Get-FileHash -LiteralPath ForgeType-Activity-0140B1.exe).Hash"') do set "ACTIVITY_HASH=%%h"
if not defined ACTIVITY_HASH exit /b 1
echo inline constexpr char activitySHA[]="%ACTIVITY_HASH%";> activity_hash.hpp
cl %CPP% /c keyveil\KeyVeil.cpp || exit /b 1
cl %CPP% keyboard.cpp KeyVeil.obj noise.lib ole32.lib user32.lib gdi32.lib uuid.lib winmm.lib comctl32.lib crypt32.lib /Fe:ForgeType-Keyboard-0140B1.exe /link /SUBSYSTEM:WINDOWS || exit /b 1
set "KEYBOARD_HASH="
for /f %%h in ('pwsh.exe -NoProfile -Command "(Get-FileHash -LiteralPath ForgeType-Keyboard-0140B1.exe).Hash"') do set "KEYBOARD_HASH=%%h"
if not defined KEYBOARD_HASH exit /b 1
echo inline constexpr char keyboardSHA[]="%KEYBOARD_HASH%";>> activity_hash.hpp
cl %CPP% /LD plugin.cpp KeyVeil.obj obs.lib noise.lib user32.lib crypt32.lib /Fe:typing-privacy.dll || exit /b 1
cl %CPP% test.cpp KeyVeil.obj obs.lib noise.lib user32.lib crypt32.lib /Fe:test.exe /link /delayload:obs.dll delayimp.lib || exit /b 1
cl %CPP% calls.cpp KeyVeil.obj noise.lib ole32.lib user32.lib gdi32.lib shell32.lib uuid.lib crypt32.lib /Fe:ForgeType-Calls.exe /link /SUBSYSTEM:WINDOWS || exit /b 1
set "LOCALAPPDATA=%CD%\test-user-%RANDOM%-%RANDOM%"
mkdir "%LOCALAPPDATA%" || exit /b 1
ForgeType-Keyboard-0140B1.exe --self-test
if errorlevel 1 exit /b 1
echo Wizard controls and skip without opening microphone OK
ForgeType-Calls.exe --self-test
if errorlevel 1 exit /b 1
echo Call routing offline tests OK
set "PATH=%ProgramFiles%\obs-studio\bin\64bit;%PATH%"
test.exe || exit /b 1
