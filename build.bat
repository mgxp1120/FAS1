@echo off
cmake -B build -A x64 || exit /b 1
cmake --build build --config Release || exit /b 1
build\Release\FAS1.exe --selftest
if errorlevel 1 exit /b 1
echo Pronto: build\Release\FAS1.exe
