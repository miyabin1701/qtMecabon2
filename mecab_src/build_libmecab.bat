@echo off
set "VSWHERE=C:\Program Files (x86)\Microsoft Visual Studio\Installer\vswhere.exe"
set "VSINSTALLDIR="
if not exist "%VSWHERE%" goto novswhere
for /f "usebackq tokens=*" %%i in (`"%VSWHERE%" -latest -products * -requires Microsoft.VisualStudio.Component.VC.Tools.x86.x64 -property installationPath`) do set "VSINSTALLDIR=%%i"
if not defined VSINSTALLDIR goto novsinstall
call "%VSINSTALLDIR%\VC\Auxiliary\Build\vcvars64.bat" >nul 2>&1
cd /d "%~dp0MeCab"
MSBuild.exe MeCab.sln /p:Configuration=Release /p:Platform=x64 /t:Build /nologo /verbosity:minimal
exit /b %ERRORLEVEL%

:novswhere
echo vswhere.exe not found, cannot locate Visual Studio installation
exit /b 1

:novsinstall
echo No Visual Studio installation with C++ toolset found via vswhere
exit /b 1
