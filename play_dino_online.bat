@echo off
setlocal
set "ROOT=%~dp0"
if "%ROOT:~-1%"=="\" set "ROOT=%ROOT:~0,-1%"
set "EXE=%ROOT%\build\dino\dino.exe"
if not exist "%EXE%" (
    echo [ERROR] Native binary not found: %EXE%
    echo Rebuild with MSYS2 UCRT64: ninja -C build/dino dino
    pause
    exit /b 1
)
powershell -NoProfile -ExecutionPolicy Bypass -WindowStyle Hidden -STA -File "%ROOT%\tools\dino_pc_launcher.ps1" -Root "%ROOT%"
if errorlevel 1 (
    powershell -NoProfile -ExecutionPolicy Bypass -STA -File "%ROOT%\tools\dino_pc_launcher.ps1" -Root "%ROOT%"
    pause
)
exit /b %ERRORLEVEL%
