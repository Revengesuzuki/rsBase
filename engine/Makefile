# Copyright (C) 2026 Revengesuzuki
# SPDX-License-Identifier: GPL-3.0-or-later
# Additional terms: see NOTICE
# rsengine - cross-platform Makefile (Windows MinGW/MSYS2, Linux, macOS Intel + Apple Silicon)
#
#   make                     -> optimized for THIS computer (ARCH=native). Best if you build it yourself.
#   make ARCH=x86-64-avx2    -> portable build for a CPU family (see list below), e.g. to share the exe
#   make release             -> all portable builds for this platform, named rsengine-<arch>[.exe]
#   make clean
#
# Minimum requirement: 64-bit x86 with AVX2 (Intel Haswell 2013+, AMD Zen 2017+) or 64-bit ARM.
# ARCH values
#   native         this machine (x86: -march=native, ARM: -mcpu=native)
#   x86-64-avx2    AVX2 + FMA + BMI: the minimum supported x86 CPU (default for shared builds)
#   x86-64-avx512  AVX-512 (Intel Ice Lake+/Xeon, AMD Zen 4+): faster on those CPUs
#   armv8          64-bit ARM with NEON (Apple Silicon, ARM Linux)
# PEXT=1 uses the BMI2 PEXT instruction for sliding attacks. Only worth it on Intel Haswell+ and
# AMD Zen 3+; it is very slow on AMD Zen 1/2, so it is off by default.
CXX      ?= g++
ARCH     ?= native
PEXT     ?= 0
NATIVE   ?= 1
ifeq ($(NATIVE),0)
    ifeq ($(ARCH),native)
        ARCH := portable
    endif
endif

ifeq ($(OS),Windows_NT)
    PLATFORM := windows
    EXE      := .exe
    LDLIBS   :=
    LDFLAGS  += -static
else
    UNAME_S := $(shell uname -s)
    UNAME_M := $(shell uname -m)
    EXE     :=
    ifeq ($(UNAME_S),Darwin)
        PLATFORM := macos
        CXX      := clang++
        LDLIBS   :=
    else
        PLATFORM := linux
        LDLIBS   := -ldl
        # bundle the C++ runtime so the binary also runs on distributions with an older libstdc++
        LDFLAGS  += -static-libstdc++ -static-libgcc
    endif
endif

# "portable" = the minimum build for this kind of CPU (AVX2 on x86, NEON on ARM)
ifeq ($(ARCH),portable)
    ifneq (,$(filter arm64 aarch64,$(UNAME_M)))
        ARCH := armv8
    else
        ARCH := x86-64-avx2
    endif
endif

ARCHFLAGS :=
ifeq ($(ARCH),native)
    ifneq (,$(filter arm64 aarch64,$(UNAME_M)))
        ARCHFLAGS := -mcpu=native
    else
        ARCHFLAGS := -march=native
    endif
else ifeq ($(ARCH),x86-64-avx512)
    ARCHFLAGS := -march=x86-64 -mpopcnt -msse4.2 -mavx2 -mfma -mbmi -mbmi2 -mlzcnt -mavx512f -mavx512bw -mavx512dq -mavx512vl -mtune=generic
else ifeq ($(ARCH),x86-64-avx2)
    ARCHFLAGS := -march=x86-64 -mpopcnt -msse4.2 -mavx2 -mfma -mbmi -mbmi2 -mlzcnt -mtune=generic
else ifeq ($(ARCH),armv8)
    ifeq ($(PLATFORM),macos)
        ARCHFLAGS := -arch arm64
    else
        ARCHFLAGS := -march=armv8-a
    endif
else
    $(error Unknown ARCH=$(ARCH). See the list at the top of the Makefile)
endif
ifeq ($(PEXT),1)
    ARCHFLAGS += -mbmi2 -DRS_PEXT=1
endif

CXXFLAGS := -std=c++20 -O3 $(ARCHFLAGS) -Wall -Wextra -Wno-unused-parameter -pthread -MMD -MP
ifeq ($(PLATFORM),windows)
    CXXFLAGS += -Wa,-muse-unaligned-vector-move
endif
ifeq ($(PLATFORM),macos)
    LDFLAGS += $(filter -arch arm64,$(ARCHFLAGS))
endif

# Each ARCH gets its own object names (file.<arch>.o next to the source), so switching ARCH never
# mixes incompatible objects and no extra folders (mkdir) are needed on Windows.
OBJTAG := $(ARCH)$(if $(filter 1,$(PEXT)),-pext,)

# Output name: rsengine[.exe] for native builds, rsengine-<arch>[.exe] otherwise (override with TARGET=...)
ifeq ($(ARCH),native)
    TARGET ?= rsengine$(EXE)
else
    TARGET ?= rsengine-$(ARCH)$(if $(filter 1,$(PEXT)),-pext,)$(EXE)
endif
DATAGEN := datagen$(EXE)

# Every .cpp in src/<folder>/ is built, so new source files need no Makefile change
SRCS := src/main.cpp $(sort $(wildcard src/*/*.cpp))

OBJS     := $(SRCS:%.cpp=%.$(OBJTAG).o)
LIB_OBJS := $(filter-out src/main.$(OBJTAG).o,$(OBJS))
# The exe details that Windows shows (version, product name)
ifeq ($(PLATFORM),windows)
    RES := src/version.res.o
endif
WINDRES ?= windres
DEPS     := $(OBJS:.o=.d) tools/datagen.$(OBJTAG).d

all: $(TARGET)
	@echo "Built $(TARGET) for $(PLATFORM) (ARCH=$(ARCH))"

# Link to a temporary file first, then swap it in. On Windows a running exe (for example the engine the rsBase
# app started) cannot be overwritten ("cannot open output file rsengine.exe: Permission denied"), but it can be
# renamed: the running copy is moved to rsengine.exe.old-<n> and the new build takes its name. The app picks the
# new engine up the next time it starts the engine; old copies are removed once nothing uses them.
TMPOUT := $(patsubst %$(EXE),%,$(TARGET)).tmp$(EXE)

$(TARGET): $(OBJS) $(RES)
	$(CXX) $(CXXFLAGS) $(LDFLAGS) -o $(TMPOUT) $^ $(LDLIBS)
	@rm -f $@.old-* 2>/dev/null || true
	@if [ -f $@ ] && ! rm -f $@ 2>/dev/null; then mv -f $@ $@.old-$$$$ && echo "$@ was in use (rsBase app running?): the running copy was renamed, the new build is $@"; fi
	@mv -f $(TMPOUT) $@

# The trainer spends its time in sums over float arrays, which the compiler only vectorizes when it may reorder them.
src/data/nnue_trainer.$(OBJTAG).o: CXXFLAGS += -fno-math-errno -fno-trapping-math -fno-signed-zeros -fassociative-math

%.$(OBJTAG).o: %.cpp
	$(CXX) $(CXXFLAGS) -Isrc -c -o $@ $<

src/version.res.o: src/version.rc src/version.h
	$(WINDRES) -Isrc -o $@ $<

# Offline NNUE training-data generator:  make datagen
datagen: $(DATAGEN)
$(DATAGEN): tools/datagen.$(OBJTAG).o $(LIB_OBJS)
	$(CXX) $(CXXFLAGS) $(LDFLAGS) -o $@ $^ $(LDLIBS)

# All portable builds for this platform (for publishing pre-built binaries)
ifneq (,$(filter arm64 aarch64,$(UNAME_M)))
RELEASE_ARCHS := armv8
else
RELEASE_ARCHS := x86-64-avx2 x86-64-avx512
endif
release:
	@for a in $(RELEASE_ARCHS); do $(MAKE) --no-print-directory ARCH=$$a || exit 1; done

clean:
	rm -f src/*.o src/*/*.o src/*.d src/*/*.d tools/*.o tools/*.d
	rm -f rsengine rsengine.exe rsengine-* rsengine.tmp rsengine.tmp.exe rsengine*.old-* datagen datagen.exe

-include $(DEPS)

.PHONY: all clean datagen release
