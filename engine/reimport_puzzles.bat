@echo off
rem Copyright (C) 2026 Revengesuzuki
rem SPDX-License-Identifier: GPL-3.0-or-later
rem Additional terms: see NOTICE
rem Builds databases\Puzzles.rspz again from the Lichess puzzle file, so that every puzzle carries its opening and
rem the game it comes from. Run it after `make`, with rsBase closed and zstd.exe in this folder. It needs about 2 GB of free disk space while
rem it runs and about a minute on the import itself.
rem
rem The file lichess_db_puzzle.csv.zst (about 310 MB, CC0) is taken from engine\runs\puzzles\ if it is there,
rem otherwise it is downloaded from database.lichess.org into that folder. The unpacked .csv (1.2 GB) is deleted
rem at the end; the .zst stays and can be deleted by hand.
rem The old Puzzles.rspz is replaced only when the import has succeeded.
setlocal
cd /d "%~dp0"

if not exist rsengine.exe (
    echo rsengine.exe is missing. Run make in this folder first.
    exit /b 1
)
if not exist zstd.exe (
    echo zstd.exe is missing in this folder.
    exit /b 1
)

set "WORK=runs\puzzles"
set "ZST=%WORK%\lichess_db_puzzle.csv.zst"
set "CSV=%WORK%\lichess_db_puzzle.csv"
set "OUT=..\databases\Puzzles.rspz"
set "LOG=logs\reimport_puzzles.log"
if not exist logs mkdir logs
if not exist "%WORK%" mkdir "%WORK%"

if not exist "%ZST%" (
    echo Downloading lichess_db_puzzle.csv.zst, about 310 MB...
    curl -L --fail -o "%ZST%.part" https://database.lichess.org/lichess_db_puzzle.csv.zst
    if errorlevel 1 (
        del "%ZST%.part" 2>nul
        echo The download failed. Nothing was changed.
        exit /b 1
    )
    move /y "%ZST%.part" "%ZST%" >nul
)

echo Unpacking...
zstd.exe -d -f -q "%ZST%" -o "%CSV%"
if errorlevel 1 (
    del "%CSV%" 2>nul
    echo Unpacking failed. Nothing was changed.
    exit /b 1
)

echo Importing, about a minute...
rem the commands go through a file: in a pipe, cmd.exe adds a space to each line and the engine knows no "rsdb "
> "%WORK%\commands.txt" echo rsdb
>>"%WORK%\commands.txt" echo 1 pzimport %CSV% %OUT% 6000000
>>"%WORK%\commands.txt" echo quit
rsengine.exe < "%WORK%\commands.txt" > "%LOG%"
del "%WORK%\commands.txt" 2>nul
del "%CSV%" 2>nul

rem the line "1 <tab> end <tab> ok <tab> kept <tab> good <tab> lines" means success
findstr /r /c:"^1.end.ok" "%LOG%" >nul
if errorlevel 1 (
    echo The import failed. The old Puzzles.rspz is unchanged. See engine\%LOG%
    exit /b 1
)
for /f "tokens=4" %%k in ('findstr /r /c:"^1.end.ok" "%LOG%"') do echo %%k puzzles written to databases\Puzzles.rspz
echo SHA-256 of the new file, for databases\README.md:
certutil -hashfile "%OUT%" SHA256 | findstr /v /c:"hash" /c:"CertUtil"
endlocal
