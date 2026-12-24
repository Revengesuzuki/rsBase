@echo off
rem Copyright (C) 2026 Revengesuzuki
rem SPDX-License-Identifier: GPL-3.0-or-later
rem Additional terms: see NOTICE
setlocal
cd /d "%~dp0"
rem Packs what Kaggle needs (engine source, tools, rsengine.rsnnue and, when it is here, the net with threat inputs) into kaggle_upload\rsengine-src.zip.
rem Upload the file to kaggle.com as a private dataset named rsengine-src; see docs\KAGGLE_GPU_TRAINING.md.
rem Only reads files and writes the zip; nothing is built or run. Needs Windows 10 or newer for its built-in tar.
set THREATS=
if exist rs_lichess_all_512_threats128.rsnnue set THREATS=rs_lichess_all_512_threats128.rsnnue
if not exist kaggle_upload mkdir kaggle_upload
if exist kaggle_upload\rsengine-src.zip del kaggle_upload\rsengine-src.zip
tar -a -c -f kaggle_upload\rsengine-src.zip --exclude=*.o --exclude=*.d --exclude=*.exe --exclude=__pycache__ src tools Makefile rsfeatures.mk rsengine.rsnnue %THREATS%
if errorlevel 1 ( echo Packing failed. See the error above. & pause & exit /b 1 )
echo.
echo Done: %~dp0kaggle_upload\rsengine-src.zip
echo Next: kaggle.com - Datasets - New Dataset - drop this zip - title rsengine-src - keep it Private - Create.
pause
