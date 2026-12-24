@echo off
rem Copyright (C) 2026 Revengesuzuki
rem SPDX-License-Identifier: GPL-3.0-or-later
rem Additional terms: see NOTICE
setlocal
cd /d "%~dp0"
echo ============================================================
echo  rsengine - gauntlet against the anchors in tools\anchors.txt
echo  400 games per anchor at 10+0.1. Stops by itself at 18:00; run it again the next day
echo  and it continues where it stopped. Result: runs\gauntlet_base\result.txt
echo ============================================================
echo.
echo Don't run training or another match at the same time (it skews the results).
echo.
where python >nul 2>nul
if errorlevel 1 goto nopython
if not exist rsengine.exe goto noengine
if not exist ..\..\stockfish (
    echo NOTE: the folder stockfish next to rsBase was not found. Edit tools\anchors.txt so the paths point to the anchor engines.
)
rem Games at a time: a quarter of the logical processors, at most 6, because each game runs two engines.
if not "%~1"=="" (set CONC=%~1) else (set /a CONC=%NUMBER_OF_PROCESSORS%/4)
if %CONC% LSS 2 set CONC=2
if %CONC% GTR 6 set CONC=6
echo %CONC% games at a time.
python tools\gauntlet.py --engine rsengine.exe --anchors tools\anchors.txt --games 400 --tc 10+0.1 --concurrency %CONC% --until 18:00 --out runs\gauntlet_base
goto end
:nopython
echo ERROR: Python was not found.
goto end
:noengine
echo ERROR: rsengine.exe is missing; build it first (make).
:end
echo.
pause
