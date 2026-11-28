@echo off
net session >nul 2>&1
if %errorlevel% neq 0 (
    echo Zapusti etot fail ot imeni administratora: PKM - Run as administrator
    pause
    exit /b 1
)

set "SRC=%~dp0build\FilmOverlook.ofx.bundle"
set "DST=C:\Program Files\Common Files\OFX\Plugins\FilmOverlook.ofx.bundle"

if not exist "%SRC%" (
    echo Snachala sobery plagin - papka build\FilmOverlook.ofx.bundle ne naidena
    pause
    exit /b 1
)

xcopy "%SRC%" "%DST%\" /E /I /Y
echo.
echo Gotovo. Perezapusti DaVinci Resolve.
pause
