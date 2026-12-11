@echo off
rem 460x460 SGL player demo - double click to run
cd /d "%~dp0build\output"
if not exist sgl_player.exe (
    echo sgl_player.exe not found, build it first:
    echo   cmake --build build -j 8
    pause
    exit /b 1
)
echo Starting the 460x460 player demo...
echo   mouse = finger: click / long press / drag / swipe
echo   ESC = quit, F12 = save the current frame as player.bmp
echo.
sgl_player.exe %*
