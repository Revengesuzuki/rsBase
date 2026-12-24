@echo off
rem Copyright (C) 2026 Revengesuzuki
rem SPDX-License-Identifier: GPL-3.0-or-later
rem Additional terms: see NOTICE
setlocal
cd /d "%~dp0"
echo ============================================================
echo  rsengine - NNUE training on the Lichess open database
echo  Source: database.lichess.org/lichess_db_eval.jsonl.zst
echo  (positions scored by Stockfish, CC0-licensed open data)
echo ============================================================
echo.
set POSITIONS=3000000
set EPOCHS=4
if not exist logs mkdir logs

echo [1/4] Building...
where make >nul 2>nul
if errorlevel 1 goto nomake
make
if errorlevel 1 goto buildfail
goto built
:nomake
echo   WARNING: make was not found; could not build.
echo   If rsengine.exe is out of date the trained net will be broken. First run "make clean" and "make"
echo   in this folder from an MSYS2/MinGW terminal, then open this file again.
choice /C YN /M "Is rsengine.exe up to date? Continue anyway?"
if errorlevel 2 goto end
:built
if not exist rsengine.exe goto noexe

echo.
echo [2/4] Checking zstd...
if exist zstd.exe goto zstdok
if exist libzstd.dll goto zstdok
where zstd >nul 2>nul
if not errorlevel 1 goto zstdok
echo   zstd is missing; downloading facebook/zstd v1.5.6 from GitHub - about 2 MB
curl.exe -L --fail -o zstd_win64.zip https://github.com/facebook/zstd/releases/download/v1.5.6/zstd-v1.5.6-win64.zip
if errorlevel 1 goto zstdfail
tar -xf zstd_win64.zip
if not exist zstd-v1.5.6-win64\zstd.exe goto zstdfail
copy /y zstd-v1.5.6-win64\zstd.exe . >nul
del zstd_win64.zip
:zstdok
echo   zstd is ready.

echo.
echo [3/4] Training: %POSITIONS% positions, %EPOCHS% epochs.
echo   This can take a few hours. Don't close the window.
echo   Progress is also written to logs\training_lichess.txt
echo.
powershell -NoProfile -Command "& { .\rsengine.exe ingest lichess_eval max_positions %POSITIONS% nnue rs_lichess.rsnnue epochs %EPOCHS% lr 0.01 2>&1 | Tee-Object -FilePath logs\training_lichess.txt }"
if not exist rs_lichess.rsnnue goto trainfail

echo.
echo [4/4] Testing the new net against the current evaluation...
where python >nul 2>nul
if errorlevel 1 goto nopython
python tools\match.py --a rsengine.exe --a-opt EvalFile=rs_lichess.rsnnue --b rsengine.exe --games 200 --tc 10+0.1 --concurrency 2 > logs\match_lichess.txt 2>&1
type logs\match_lichess.txt | findstr /C:"Elo difference" /C:"wins"
goto done
:nopython
echo   Python was not found; skipped the match test. Install Python and run it again.
goto done

:buildfail
echo ERROR: the build failed. See the output above.
goto end
:noexe
echo ERROR: rsengine.exe was not found. Build it with make first.
goto end
:zstdfail
echo ERROR: could not download zstd. You can put zstd.exe next to rsengine.exe by hand.
goto end
:trainfail
echo ERROR: training did not finish. See logs\training_lichess.txt.
goto end
:done
echo.
echo Done. Trained net: rs_lichess.rsnnue
echo To use it: setoption name EvalFile value rs_lichess.rsnnue
echo Results: logs\training_lichess.txt and logs\match_lichess.txt
:end
echo.
pause
