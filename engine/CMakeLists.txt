# Copyright (C) 2026 Revengesuzuki
# SPDX-License-Identifier: GPL-3.0-or-later
# Additional terms: see NOTICE
cmake_minimum_required(VERSION 3.16)
project(rsengine LANGUAGES CXX)

# Builds on Windows (MSVC / MinGW), Linux (GCC / Clang) and macOS (Apple Clang, Intel and Apple Silicon):
#   cmake -B build -DCMAKE_BUILD_TYPE=Release
#   cmake --build build --config Release
# Options:
#   -DRS_NATIVE=OFF   portable binary for the minimum supported CPU (x86-64 with AVX2, or ARM64)

set(CMAKE_CXX_STANDARD 20)
set(CMAKE_CXX_STANDARD_REQUIRED ON)
set(CMAKE_CXX_EXTENSIONS OFF)
if(NOT CMAKE_BUILD_TYPE AND NOT CMAKE_CONFIGURATION_TYPES)
    set(CMAKE_BUILD_TYPE Release CACHE STRING "" FORCE)
endif()

option(RS_NATIVE "Optimize for the CPU of this machine (AVX2/AVX-512/BMI2 or NEON)" ON)

find_package(Threads REQUIRED)
include(CheckCXXCompilerFlag)

set(RS_LIB_SOURCES
    src/core/bitboard.cpp
    src/core/zobrist.cpp
    src/core/position.cpp
    src/core/movegen.cpp
    src/core/tt.cpp
    src/core/pgn.cpp
    src/core/timeman.cpp
    src/eval/nnue.cpp
    src/gpu/gpu_bridge.cpp
    src/gpu/rsfeatures_c.cpp
    src/eval/eval.cpp
    src/explain/explain.cpp
    src/explain/complexity.cpp
    src/explain/kpk.cpp
    src/explain/refute.cpp
    src/explain/motif.cpp
    src/explain/score.cpp
    src/explain/facts.cpp
    src/book/polyglot.cpp
    src/book/ctg.cpp
    src/tb/syzygy.cpp
    src/tb/kbnk.cpp
    src/board/serial.cpp
    src/board/dgt.cpp
    src/search/search.cpp
    src/search/tune.cpp
    src/search/strength.cpp
    src/search/deep.cpp
    src/search/practical.cpp
    src/az/tensor.cpp
    src/az/resnet.cpp
    src/az/mcts.cpp
    src/az/trainer.cpp
    src/data/zstd_stream.cpp
    src/data/dataset.cpp
    src/data/stream_parser.cpp
    src/data/book_builder.cpp
    src/data/nnue_trainer.cpp
    src/data/pipeline.cpp
    src/uci/uci.cpp
    src/db/rsdb.cpp
    src/db/posquery.cpp
    src/db/charset.cpp
    src/db/cbimport.cpp
    src/db/scidimport.cpp
    src/db/pgnpack.cpp
    src/db/epdimport.cpp
    src/db/unpack.cpp
    src/db/des.cpp
    src/db/safefile.cpp
    src/db/titled.cpp
    src/db/puzzles.cpp
    src/db/pzmine.cpp
    src/db/repbuild.cpp
    src/db/glicko2.cpp
    src/db/names.cpp
    src/db/timecontrol.cpp
    src/update/json.cpp
    src/update/update.cpp
)

add_library(rscore STATIC ${RS_LIB_SOURCES})
target_include_directories(rscore PUBLIC src)
add_executable(rsengine src/main.cpp)
add_executable(datagen tools/datagen.cpp)   # generates training data for the NNUE


if(MSVC)
    # the sources are UTF-8; without /utf-8 the letters in them are read with the code page of the computer
    target_compile_options(rscore PUBLIC /utf-8 /O2 /W3 /permissive- /EHsc /Zc:__cplusplus)
    target_link_options(rscore PUBLIC /STACK:8388608)   # 1 MB is the default
    target_compile_definitions(rscore PUBLIC _CRT_SECURE_NO_WARNINGS NOMINMAX WIN32_LEAN_AND_MEAN)
    # MSVC has no "native" option. AVX2 is also the minimum supported x86 CPU.
    if(NOT CMAKE_SYSTEM_PROCESSOR MATCHES "^(arm64|aarch64|ARM64)$")
        target_compile_options(rscore PUBLIC /arch:AVX2)
    endif()
else()
    target_compile_options(rscore PUBLIC -O3 -Wall -Wextra -Wno-unused-parameter)
    if(RS_NATIVE)
        check_cxx_compiler_flag("-march=native" RS_HAS_MARCH_NATIVE)
        check_cxx_compiler_flag("-mcpu=native"  RS_HAS_MCPU_NATIVE)
        if(CMAKE_SYSTEM_PROCESSOR MATCHES "^(arm64|aarch64|ARM64)$" AND RS_HAS_MCPU_NATIVE)
            target_compile_options(rscore PUBLIC -mcpu=native)   # Apple Silicon and ARM Linux (NEON)
        elseif(RS_HAS_MARCH_NATIVE)
            target_compile_options(rscore PUBLIC -march=native)  # x86: AVX2 or AVX-512
        endif()
    elseif(NOT CMAKE_SYSTEM_PROCESSOR MATCHES "^(arm64|aarch64|ARM64)$")
        # minimum supported x86 CPU: AVX2 + FMA + BMI (Intel Haswell 2013+, AMD Zen 2017+)
        target_compile_options(rscore PUBLIC -mpopcnt -msse4.2 -mavx2 -mfma -mbmi -mbmi2 -mlzcnt)
    endif()
endif()

if(WIN32 AND MINGW)
    # GCC for MinGW cannot align the stack beyond 16 bytes (GCC bug 54412), so with AVX2 or AVX-512 an aligned vector
    # move on a local variable crashes at once. The unaligned instructions cost nothing on current CPUs.
    target_compile_options(rscore PUBLIC -Wa,-muse-unaligned-vector-move)
    target_link_options(rsengine PRIVATE -static)
    target_link_options(datagen PRIVATE -static)  # do not depend on the libstdc++ and winpthread DLLs
endif()

target_link_libraries(rscore PUBLIC Threads::Threads ${CMAKE_DL_LIBS})
target_link_libraries(rsengine PRIVATE rscore)
target_link_libraries(datagen PRIVATE rscore)
