@echo off
rem Copyright (C) 2026 Revengesuzuki
rem SPDX-License-Identifier: GPL-3.0-or-later
rem Additional terms: see NOTICE
setlocal
cd /d "%~dp0"
echo ============================================================
echo  rsengine - SPRT candidate queue (tools\candidates.txt)
echo  Each candidate plays the defaults at 10+0.1; when SPRT decides, the next one starts.
echo  Results: tools\sprt_results.md  -  Close the window any time; it resumes where it stopped.
echo ============================================================
echo.
echo Don't run training or another match at the same time (it skews the results).
echo.
where make >nul 2>nul
if errorlevel 1 goto nomake
make
if errorlevel 1 goto buildfail
where python >nul 2>nul
if errorlevel 1 goto nopython
if not exist tools\openings.txt (
    echo Generating the opening book, 3000 openings, a few minutes...
    python tools\make_openings.py --engine rsengine.exe --out tools\openings.txt --count 3000
)
rem Games at a time: a quarter of the logical processors, at most 6, because each game runs two engines and a laptop
rem should stay well below its temperature limit. Faster but hotter: sprt_candidates.bat 10
if not "%~1"=="" (set CONC=%~1) else (set /a CONC=%NUMBER_OF_PROCESSORS%/4)
if %CONC% LSS 2 set CONC=2
if %CONC% GTR 14 set CONC=14
if "%~1"=="" if %CONC% GTR 6 set CONC=6
echo %CONC% games at a time.
python tools\sprt_queue.py --engine rsengine.exe --tc 10+0.1 --concurrency %CONC%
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
