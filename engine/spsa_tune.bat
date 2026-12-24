@echo off
rem Copyright (C) 2026 Revengesuzuki
rem SPDX-License-Identifier: GPL-3.0-or-later
rem Additional terms: see NOTICE
setlocal
cd /d "%~dp0"
echo ============================================================
echo  rsengine - SPSA parameter tuning (tools\spsa_params.txt)
echo  Plays short games (4+0.04) between slightly changed versions of the engine and moves the
echo  search numbers towards the better side. Close the window any time; it resumes where it stopped.
echo  At the end it prints a line to check the new values with the SPRT queue.
echo ============================================================
echo.
echo Don't run it while the SPRT queue or another match is running (both need all cores).
echo.
where make >nul 2>nul
if errorlevel 1 goto nomake
make
if errorlevel 1 goto buildfail
where python >nul 2>nul
if errorlevel 1 goto nopython
rem Games at a time: the number of physical cores minus 2, at least 2 and at most 14.
set /a CONC=%NUMBER_OF_PROCESSORS%/2-2
if %CONC% LSS 2 set CONC=2
if %CONC% GTR 14 set CONC=14
echo %CONC% games at a time.
python tools\spsa.py --engine rsengine.exe --pairs 3000 --tc 4+0.04 --concurrency %CONC%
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
