@echo off
setlocal

set "ROOT=%~dp0"
set "EXE=%ROOT%build\dino\dino.exe"
set "ROM_ZIP1=%ROOT%rom\dino_zipdir\dino.zip"
set "ROM_ZIP2=%ROOT%rom\dino.zip"
set "ROM_FALLBACK=%ROOT%rom\dino"
set "WORK=%ROOT%work\dino"

if not exist "%EXE%" (
    echo [ERROR] Native binary not found: %EXE%
    echo Build with MSYS2 UCRT64: make GAME=dino ROM=rom/dino
    exit /b 1
)

if not exist "%WORK%" mkdir "%WORK%"

set "ROM_ARG=%ROM_FALLBACK%"
if exist "%ROM_ZIP2%" set "ROM_ARG=%ROM_ZIP2%"
if exist "%ROM_ZIP1%" set "ROM_ARG=%ROM_ZIP1%"

rem Pass extra args through, e.g.: play_dino_cpp.bat --features hello_hook,free_play
"%EXE%" --rom "%ROM_ARG%" --eeprom "%WORK%\eeprom.bin" --settings "%WORK%\settings.ini" --scale 3 %*
exit /b %ERRORLEVEL%
