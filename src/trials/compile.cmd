@echo off
setlocal
for /f "usebackq tokens=*" %%i in (`"%ProgramFiles(x86)%\Microsoft Visual Studio\Installer\vswhere.exe" -latest -products * -requires Microsoft.VisualStudio.Component.VC.Tools.x86.x64 -property installationPath`) do set "VS=%%i"
if not defined VS exit /b 1
call "%VS%\VC\Auxiliary\Build\vcvars64.bat" || exit /b 1
if "%~1"=="" exit /b 2
pushd "%~1" || exit /b 2
if not exist noise.lib exit /b 3
if not exist KeyVeil.obj exit /b 3
cl /nologo /O2 /MD /utf-8 /std:c++17 /EHsc /DNOMINMAX /I . /I rnnoise-0.2\include "%~dp0render.cpp" KeyVeil.obj noise.lib crypt32.lib /Fe:trial-render.exe
set "RESULT=%ERRORLEVEL%"
popd
exit /b %RESULT%
