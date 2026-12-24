@echo off
rem Copyright (C) 2026 Revengesuzuki
rem SPDX-License-Identifier: GPL-3.0-or-later
rem Additional terms: see NOTICE
setlocal
cd /d "%~dp0"
rem Training data from self-play: rsengine plays itself (5000 nodes per move) and writes the games with its
rem evaluations and the results to a PGN file. You can stop at any time by closing the window, or cleanly by creating
rem the file selfplay.pgn.stop. The next start continues until the file holds POSITIONS positions.
rem Usage: selfplay_data.bat [POSITIONS] [THREADS] [OUT_FILE]
rem Example: selfplay_data.bat 50000000 4
set POSITIONS=%~1
set THREADS=%~2
set OUT=%~3
if "%POSITIONS%"=="" set POSITIONS=50000000
if "%THREADS%"=="" set /a THREADS=%NUMBER_OF_PROCESSORS%/4
if %THREADS% LSS 1 set THREADS=1
if "%OUT%"=="" set OUT=selfplay.pgn

echo ============================================================
echo  rsengine - self-play data
echo  %OUT%: up to %POSITIONS% positions, %THREADS% games at a time
echo ============================================================
echo.
echo Runs at low priority, so the computer stays usable. More threads = more data per hour and more heat.
echo About 1.2 GB of disk per 50 million positions. Nothing is downloaded.
echo Stop: close this window (only the games in progress are lost), or create %OUT%.stop
echo.
if exist %OUT%.stop del %OUT%.stop

echo [1/2] Building datagen...
where make >nul 2>nul
if errorlevel 1 goto nomake
make datagen "CXX=g++ -Wa,-muse-unaligned-vector-move"
if errorlevel 1 goto buildfail
if not exist datagen.exe goto buildfail
if not exist rsengine.rsnnue goto nonet

echo.
echo [2/2] Playing... a progress line every 30 seconds.
datagen.exe %OUT% positions %POSITIONS% threads %THREADS% net rsengine.rsnnue
if exist %OUT%.stop del %OUT%.stop
echo.
echo When the file is big enough (see docs\NNUE.md, "Self-play data"), train with train_selfplay.bat.
goto end

:nomake
echo ERROR: make was not found. Run "make datagen" in this folder from an MSYS2/MinGW terminal.
goto end
:buildfail
echo ERROR: the build failed. See the output above.
goto end
:nonet
echo ERROR: rsengine.rsnnue was not found in the engine folder.
goto end
:end
echo.
pause
