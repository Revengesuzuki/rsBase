@echo off
rem Copyright (C) 2026 Revengesuzuki
rem SPDX-License-Identifier: GPL-3.0-or-later
rem Additional terms: see NOTICE
setlocal
cd /d "%~dp0"
rem Usage: match_nets.bat NET_A NET_B [GAMES]
rem Plays two NNUE nets against each other at 10+0.1, both with the same rsengine.exe.
rem Example: match_nets.bat rs_lichess_160m_512.rsnnue rs_lichess_160m_q.rsnnue 400
set NET_A=%~1
set NET_B=%~2
set GAMES=%~3
if "%NET_A%"=="" goto usage
if "%NET_B%"=="" goto usage
if "%GAMES%"=="" set GAMES=400
set RESULT=logs\match_%~n1_vs_%~n2.txt
echo ============================================================
echo  rsengine - %NET_A% vs %NET_B%, %GAMES% games, 10+0.1
echo ============================================================
if not exist logs mkdir logs
where make >nul 2>nul
if errorlevel 1 goto nomake
make
if errorlevel 1 goto buildfail
if not exist "%NET_A%" goto nonet
if not exist "%NET_B%" goto nonet
where python >nul 2>nul
if errorlevel 1 goto nopython
set /a CONC=%NUMBER_OF_PROCESSORS%/2-2
if %CONC% LSS 2 set CONC=2
if %CONC% GTR 8 set CONC=8
echo %CONC% games at a time. Keep the window open and don't let the computer sleep.
python tools\match.py --a rsengine.exe --a-opt EvalFile=%NET_A% --b rsengine.exe --b-opt EvalFile=%NET_B% --games %GAMES% --tc 10+0.1 --concurrency %CONC% > "%RESULT%" 2>&1
type "%RESULT%" | findstr /C:"Elo difference" /C:"wins"
echo.
echo Done. Result: %RESULT%
goto end
:usage
echo Usage: match_nets.bat NET_A NET_B [GAMES]
goto end
:nomake
echo ERROR: make was not found.
goto end
:buildfail
echo ERROR: the build failed. See the output above.
goto end
:nonet
echo ERROR: net file not found.
goto end
:nopython
echo ERROR: Python was not found.
:end
echo.
pause
