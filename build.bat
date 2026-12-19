@echo off
rem Build USB Master.exe with MinGW-w64 (must be in PATH).
setlocal
cd /d "%~dp0"
x86_64-w64-mingw32-windres src\app.rc -O coff -o src\app.res || exit /b 1
x86_64-w64-mingw32-g++ -std=c++17 -O2 -municode -mwindows -static ^
  src\main.cpp src\app.res -o "USB Master.exe" -lcomctl32 -lgdi32 -luser32 -lkernel32 -ladvapi32 -lshell32 -luxtheme -ldwmapi || exit /b 1
echo Built "USB Master.exe"
