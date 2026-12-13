@echo off
setlocal

gcc -Wall -Wextra -std=c11 -finput-charset=UTF-8 -fexec-charset=UTF-8 -static -shared -o PhoneDb.dll PhoneDb.c -Wl,--add-stdcall-alias
if errorlevel 1 goto fail

gcc -Wall -Wextra -std=c11 -finput-charset=UTF-8 -fexec-charset=UTF-8 -static -o lab.exe lab.c
if errorlevel 1 goto fail

echo Build completed: PhoneDb.dll and lab.exe
exit /b 0

:fail
echo Build failed
exit /b 1
