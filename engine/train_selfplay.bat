@echo off
rem Copyright (C) 2026 Revengesuzuki
rem SPDX-License-Identifier: GPL-3.0-or-later
rem Additional terms: see NOTICE
setlocal
cd /d "%~dp0"
rem Trains a net on the data from selfplay_data.bat, starting from START_NET. The target of every position mixes
rem rsengine's own evaluation (75%) with the real result of the game (25%).
rem Only trains; use match_nets.bat to play the new net against the old one.
rem Usage: train_selfplay.bat [START_NET] [OUT_NET] [DATA_FILE] [THREADS]
rem Example: train_selfplay.bat rsengine.rsnnue rs_selfplay_1.rsnnue selfplay.pgn 8
set START_NET=%~1
set OUT_NET=%~2
set DATA=%~3
set THREADS=%~4
if "%START_NET%"=="" set START_NET=rsengine.rsnnue
if "%OUT_NET%"=="" set OUT_NET=rs_selfplay_1.rsnnue
if "%DATA%"=="" set DATA=selfplay.pgn
if "%THREADS%"=="" set /a THREADS=%NUMBER_OF_PROCESSORS%/4
if %THREADS% LSS 1 set THREADS=1
rem The epoch with the lowest val_loss is kept, so extra epochs cost time but not quality.
set EPOCHS=4
set LR=0.002
if not exist logs mkdir logs
set LOG=logs\training_%OUT_NET:.rsnnue=%.txt

echo ============================================================
echo  rsengine - NNUE training on self-play data
echo  %START_NET% + %DATA% ^> %OUT_NET%
echo  %EPOCHS% epochs, lr %LR%, %THREADS% threads
echo ============================================================
echo.
echo Close rsBase and stop selfplay_data.bat first. Memory: about 32 bytes per position (50 million = 1.6 GB).
echo.
if exist %OUT_NET% goto exists
if not exist %START_NET% goto nonet
if not exist %DATA% goto nodata

echo [1/2] Building...
where make >nul 2>nul
if errorlevel 1 goto nomake
make "CXX=g++ -Wa,-muse-unaligned-vector-move"
if errorlevel 1 goto buildfail
if not exist rsengine.exe goto noexe

echo.
echo [2/2] Training... each epoch prints its time and val_loss.
powershell -NoProfile -Command "& { @('setoption name EvalFile value %START_NET%', 'ingest file %DATA% max_positions 0 stride 1 nnue %OUT_NET% epochs %EPOCHS% lr %LR% threads %THREADS%', 'quit') | .\rsengine.exe 2>&1 | Tee-Object -FilePath %LOG% }"
if not exist %OUT_NET% goto trainfail
echo.
echo Done. New net: %OUT_NET%   Log: %LOG%
echo Next: play the new net against %START_NET%: match_nets.bat %OUT_NET% %START_NET%
echo Do NOT copy it over rsengine.rsnnue before the match result.
goto end

:exists
echo %OUT_NET% already exists. Give another output name (2nd argument) or move the old file away.
goto end
:nonet
echo ERROR: %START_NET% was not found in the engine folder.
goto end
:nodata
echo ERROR: %DATA% was not found. Run selfplay_data.bat first.
goto end
:nomake
echo ERROR: make was not found. Run "make" in this folder from an MSYS2/MinGW terminal, then open this file again.
goto end
:buildfail
echo ERROR: the build failed. See the output above.
goto end
:noexe
echo ERROR: rsengine.exe was not found.
goto end
:trainfail
echo ERROR: training did not finish. See %LOG%.
goto end
:end
echo.
pause
