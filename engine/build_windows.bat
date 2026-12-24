@echo off
rem Copyright (C) 2026 Revengesuzuki
rem SPDX-License-Identifier: GPL-3.0-or-later
rem Additional terms: see NOTICE
rem Rebuilds rsengine.exe from scratch for Windows (MinGW).
rem GCC for MinGW cannot align the stack to 32 or 64 bytes, so with AVX2/AVX-512 an aligned vector move on a local
rem variable can crash the program at once (GCC bug 54412). -Wa,-muse-unaligned-vector-move makes the assembler use
rem the unaligned instructions, which are just as fast on current CPUs.
cd /d "%~dp0"
where make >nul 2>nul
if errorlevel 1 ( echo make was not found. & pause & exit /b 1 )
echo Rebuilding rsengine.exe (all files, a few minutes)...
make -B "CXX=g++ -Wa,-muse-unaligned-vector-move"
if errorlevel 1 ( echo Build failed. See the error above. & pause & exit /b 1 )
echo.
echo Done.
pause
