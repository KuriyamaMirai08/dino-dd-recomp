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
    echo Rebuild with MSYS2 UCRT64: ninja -C build/dino dino
    pause
    exit /b 1
)

if not exist "%WORK%" mkdir "%WORK%"

set "ROM_ARG=%ROM_FALLBACK%"
if exist "%ROM_ZIP2%" set "ROM_ARG=%ROM_ZIP2%"
if exist "%ROM_ZIP1%" set "ROM_ARG=%ROM_ZIP1%"

rem Default pause menu language to Simplified Chinese (also auto-detected on Chinese Windows)
if "%RECOMP_LANGUAGE%"=="" set "RECOMP_LANGUAGE=zh-CN"

rem Launch native Windows Cadillacs & Dinosaurs with ALL 12 Double Dragon (1995) fighters enabled on P1!
rem Press F8 in-game at any time to toggle seamlessly between Double Dragon fighters and original Dino heroes.
"%EXE%" --rom "%ROM_ARG%" --eeprom "%WORK%\eeprom.bin" --settings "%WORK%\settings.ini" --features jimmy_dd,free_play,skip_intro --scale 3 %*
exit /b %ERRORLEVEL%
