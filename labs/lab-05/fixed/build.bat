@echo off
setlocal
cd /d "%~dp0"
set "ARCH=%~1"
if "%ARCH%"=="" set "ARCH=x64"
if /i "%ARCH%"=="x64" goto arch_ok
if /i "%ARCH%"=="ARM64" goto arch_ok
echo Usage: build.bat x64 ^| ARM64
exit /b 1
:arch_ok
if /i "%ARCH%"=="ARM64" set "ARCH=ARM64"
if /i "%ARCH%"=="x64" set "ARCH=x64"
if /i not "%VSCMD_ARG_TGT_ARCH%"=="%ARCH%" (
    echo Open a VS Developer Command Prompt targeting %ARCH% first.
    echo Current target: %VSCMD_ARG_TGT_ARCH%
    exit /b 1
)
where cl >nul 2>nul
if errorlevel 1 exit /b 1
where msbuild >nul 2>nul
if errorlevel 1 exit /b 1
if not exist "bin\%ARCH%" mkdir "bin\%ARCH%"
cl /nologo /std:c++17 /EHsc /W4 /utf-8 controller.cpp /Fe:"bin\%ARCH%\controller.exe" /Fo:"bin\%ARCH%\controller.obj"
if errorlevel 1 exit /b 1
cl /nologo /std:c++17 /EHsc /W4 /utf-8 /D UNICODE /D _UNICODE /D LAB5_PROCESS_X demo.cpp user32.lib /Fe:"bin\%ARCH%\Lab5X.exe" /Fo:"bin\%ARCH%\Lab5X.obj" /link /SUBSYSTEM:WINDOWS
if errorlevel 1 exit /b 1
cl /nologo /std:c++17 /EHsc /W4 /utf-8 /D UNICODE /D _UNICODE demo.cpp user32.lib /Fe:"bin\%ARCH%\Lab5Y.exe" /Fo:"bin\%ARCH%\Lab5Y.obj" /link /SUBSYSTEM:WINDOWS
if errorlevel 1 exit /b 1
msbuild Lab5Driver.vcxproj /m /p:Configuration=Release /p:Platform=%ARCH%
if errorlevel 1 exit /b 1
echo Built in bin\%ARCH%. Sign Lab5Driver.sys before loading it.
