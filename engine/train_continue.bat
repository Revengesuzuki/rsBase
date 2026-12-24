@echo off
rem Copyright (C) 2026 Revengesuzuki
rem SPDX-License-Identifier: GPL-3.0-or-later
rem Additional terms: see NOTICE
setlocal
cd /d "%~dp0"
rem Usage: train_continue.bat [START_NET] [OUT_NET] [POSITIONS] [FT_DIM]
rem Continues the training of START_NET on the Lichess evaluations and then plays the new net against it (400 games at
rem 10+0.1). FT_DIM (e.g. 512 or 1024) widens the net; leave it empty to keep the width.
rem Example: train_continue.bat rsengine.rsnnue rs_lichess_next.rsnnue 320000000
set START_NET=%~1
set OUT_NET=%~2
set POSITIONS=%~3
set FT_DIM=%~4
if "%START_NET%"=="" set START_NET=rsengine.rsnnue
if "%OUT_NET%"=="" set OUT_NET=rs_lichess_next.rsnnue
if "%POSITIONS%"=="" set POSITIONS=160000000
set EPOCHS=5
set LR=0.003
set WIDEN=
if not "%FT_DIM%"=="" set WIDEN= ft_dim %FT_DIM%
if not exist logs mkdir logs
set LOG=logs\training_%OUT_NET:.rsnnue=%.txt
set MATCH=logs\match_%OUT_NET:.rsnnue=%_vs_%START_NET:.rsnnue=%.txt
echo ============================================================
echo  rsengine - continue NNUE training
echo  %START_NET% ^> %OUT_NET%, %POSITIONS% positions, %EPOCHS% epochs, lr %LR% %WIDEN%
echo ============================================================
echo.
echo Close rsBase; wait for any other match or training to finish.
echo.
rem Training threads: half of the logical cores, so the computer stays usable.
set /a THREADS=%NUMBER_OF_PROCESSORS%/2
if %THREADS% LSS 1 set THREADS=1
set /a CONC=%NUMBER_OF_PROCESSORS%/2-2
if %CONC% LSS 2 set CONC=2
if %CONC% GTR 8 set CONC=8

echo [1/3] Building...
where make >nul 2>nul
if errorlevel 1 goto nomake
make
if errorlevel 1 goto buildfail
if not exist rsengine.exe goto noexe
if not exist %START_NET% goto nonet
echo.
echo Memory: about 5 GB for the data + 0.5-1 GB. Training uses %THREADS% threads; each epoch prints its time (time=...s).
echo The data is streamed from the internet. Keep the computer plugged in and awake; don't close the window.
echo.
echo [2/3] Training...
powershell -NoProfile -Command "& { @('setoption name EvalFile value %START_NET%', 'ingest lichess_eval max_positions %POSITIONS% nnue %OUT_NET% epochs %EPOCHS% lr %LR% threads %THREADS%%WIDEN%', 'quit') | .\rsengine.exe 2>&1 | Tee-Object -FilePath %LOG% }"
if not exist %OUT_NET% goto trainfail
echo.
echo [3/3] New net (%OUT_NET%) vs %START_NET%, 400 games, %CONC% at a time...
where python >nul 2>nul
if errorlevel 1 goto nopython
python tools\match.py --a rsengine.exe --a-opt EvalFile=%OUT_NET% --b rsengine.exe --b-opt EvalFile=%START_NET% --games 400 --tc 10+0.1 --concurrency %CONC% > %MATCH% 2>&1
type %MATCH% | findstr /C:"Elo difference" /C:"wins"
goto done

:nomake
echo ERROR: make was not found. Run "make" in this folder from an MSYS2/MinGW terminal, then open this file again.
goto end
:buildfail
echo ERROR: the build failed. See the output above.
goto end
:nopython
echo   Python was not found; skipped the match test.
goto done
:noexe
echo ERROR: rsengine.exe was not found.
goto end
:nonet
echo ERROR: %START_NET% was not found.
goto end
:trainfail
echo ERROR: training did not finish. See %LOG%.
goto end
:done
echo.
echo Done. New net: %OUT_NET%   Log: %LOG%   Match: %MATCH%
echo If the new net won: copy /y %OUT_NET% rsengine.rsnnue
:end
echo.
pause
