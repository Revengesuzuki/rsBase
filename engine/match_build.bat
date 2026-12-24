@echo off
rem Copyright (C) 2026 Revengesuzuki
rem SPDX-License-Identifier: GPL-3.0-or-later
rem Additional terms: see NOTICE
setlocal
cd /d "%~dp0"
rem Plays the current rsengine.exe (saved as rsengine_old.exe) against a fresh build of the code:
rem 300 games at 10+0.1, both sides with the default net (rsengine.rsnnue).
echo ============================================================
echo  rsengine - new build vs previous build, 300 games, 10+0.1
echo ============================================================
echo.
echo Close rsBase; wait for any other match or training to finish.
echo.
if not exist logs mkdir logs
if not exist rsengine.exe goto noexe
if not exist rsengine_old.exe (
    echo [1/3] Copying the current rsengine.exe to rsengine_old.exe...
    copy /y rsengine.exe rsengine_old.exe >nul
) else (
    echo [1/3] rsengine_old.exe already exists; using it.
)
echo [2/3] Building the new code...
where make >nul 2>nul
if errorlevel 1 goto nomake
make
if errorlevel 1 goto buildfail
set /a CONC=%NUMBER_OF_PROCESSORS%/2-2
if %CONC% LSS 2 set CONC=2
if %CONC% GTR 8 set CONC=8
where python >nul 2>nul
if errorlevel 1 goto nopython
echo [3/3] New (A) vs old (B), 300 games, %CONC% at a time...
python tools\match.py --a rsengine.exe --b rsengine_old.exe --games 300 --tc 10+0.1 --concurrency %CONC% > logs\match_build.txt 2>&1
type logs\match_build.txt | findstr /C:"Elo difference"
echo.
echo Done. Result: logs\match_build.txt
goto end
:noexe
echo ERROR: rsengine.exe was not found.
goto end
:nomake
echo ERROR: make was not found.
goto end
:buildfail
echo ERROR: the build failed. See the output above.
goto end
:nopython
echo ERROR: Python was not found.
:end
echo.
pause
