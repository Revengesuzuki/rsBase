@echo off
rem Copyright (C) 2026 Revengesuzuki
rem SPDX-License-Identifier: GPL-3.0-or-later
rem Additional terms: see NOTICE
rem Builds rsBase (the native Rust interface in app\native) and puts rsbase.exe in the rsBase folder.
setlocal
cd /d "%~dp0native"

where cargo >nul 2>nul
if errorlevel 1 (
  echo Rust was not found. Install it from https://rustup.rs ^(MSVC^), then run this file again.
  pause
  exit /b 1
)

rem egui needs Rust 1.95 or newer
for /f "tokens=2" %%v in ('rustc --version') do set RUSTV=%%v
for /f "tokens=1,2 delims=." %%a in ("%RUSTV%") do (
  if %%a LSS 2 if %%b LSS 95 (
    echo Your Rust is %RUSTV%; rsBase needs 1.95 or newer. Run:  rustup update stable
    pause
    exit /b 1
  )
)

echo Building rsBase (the first build downloads the libraries and takes a few minutes)...
cargo build --release
if errorlevel 1 (
  echo.
  echo The build failed. See the messages above.
  pause
  exit /b 1
)

copy /y "target\release\rsbase.exe" "..\..\rsbase.exe" >nul
if errorlevel 1 (
  echo The build succeeded but rsbase.exe could not be copied to the rsBase folder. Close rsBase and run this file again.
  echo Built file: app\native\target\release\rsbase.exe
  pause
  exit /b 1
)
echo.
echo Done: rsbase.exe is in the rsBase folder.
pause
