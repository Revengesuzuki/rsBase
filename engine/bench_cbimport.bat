@echo off
rem Copyright (C) 2026 Revengesuzuki
rem SPDX-License-Identifier: GPL-3.0-or-later
rem Additional terms: see NOTICE
rem Measures the ChessBase import on this computer: writes a ChessBase database of ten million games from the
rem titled-players PGN (repeated 35 times, each pass with its own players and years), imports it, and checks every
rem move that came back. It does this for the classic format (.cbh) and for the newer one (.2cbh).
rem
rem   bench_cbimport.bat            ten million games
rem   bench_cbimport.bat 1000000    one million, for a quick look
rem
rem Run it after `make`. It uses one processor core. With ten million games it needs about 15 GB of free disk space
rem in engine\runs\cbbench while it runs and deletes the big files at the end; the numbers stay in
rem engine\logs\bench_cbimport.log.
setlocal enabledelayedexpansion
cd /d "%~dp0"

set "GAMES=10000000"
if not "%~1"=="" set "GAMES=%~1"
set "PGN=..\databases\rsBase_Titled_2020-02_2026-11.pgn"
set "WORK=runs\cbbench"
set "LOG=logs\bench_cbimport.log"

where g++ >nul 2>nul
if errorlevel 1 (
    echo g++ was not found. Run this from the same window you run make in.
    exit /b 1
)
if not exist src\db\cbimport.native.o (
    echo The engine is not built yet. Run make in this folder first.
    exit /b 1
)
if not exist "%PGN%" (
    echo %PGN% is missing.
    exit /b 1
)
if not exist logs mkdir logs
if not exist "%WORK%" mkdir "%WORK%"

rem the engine's object files, without the one that holds main()
del "%WORK%\objs.rsp" 2>nul
for /r src %%f in (*.native.o) do (
    if /i not "%%~nxf"=="main.native.o" (
        set "p=%%f"
        echo "!p:\=/!">>"%WORK%\objs.rsp"
    )
)
echo Building bench_cbimport.exe...
g++ -std=c++20 -O2 -march=native -pthread -Isrc -o bench_cbimport.exe tests\bench_cbimport.cpp @"%WORK%\objs.rsp" -static
if errorlevel 1 (
    echo The build failed.
    exit /b 1
)

echo %DATE% %TIME%  %GAMES% games > "%LOG%"
for %%F in (cbh 2cbh) do (
    echo.
    echo === %%F: writing the database ===
    bench_cbimport.exe make "%PGN%" "%WORK%\%%F" %GAMES% %%F
    if errorlevel 1 goto failed
    echo === %%F: importing ===
    del "%WORK%\%%F.pgn" "%WORK%\%%F.pgn.cbsync" 2>nul
    bench_cbimport.exe run "%WORK%\%%F\bench.%%F" "%WORK%\%%F.pgn" > "%WORK%\run.txt"
    if errorlevel 1 goto failed
    type "%WORK%\run.txt"
    echo %%F>> "%LOG%"
    type "%WORK%\run.txt" >> "%LOG%"
    echo === %%F: checking every move ===
    bench_cbimport.exe check "%WORK%\%%F.pgn" "%WORK%\%%F" > "%WORK%\check.txt"
    type "%WORK%\check.txt"
    type "%WORK%\check.txt" >> "%LOG%"
    del "%WORK%\%%F.pgn" "%WORK%\%%F.pgn.cbsync" 2>nul
    rmdir /s /q "%WORK%\%%F"
)
del "%WORK%\run.txt" "%WORK%\check.txt" "%WORK%\objs.rsp" 2>nul
echo.
echo Done. The numbers are in engine\%LOG%
endlocal
exit /b 0

:failed
echo.
echo It stopped with an error. The files in engine\%WORK% can be deleted by hand.
endlocal
exit /b 1
