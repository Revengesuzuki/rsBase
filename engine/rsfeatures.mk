# Copyright (C) 2026 Revengesuzuki
# SPDX-License-Identifier: GPL-3.0-or-later
# Additional terms: see NOTICE
# Shared library for the GPU trainer. tools/gpu_train.py loads it with ctypes; see docs/KAGGLE_GPU_TRAINING.md.
#   make -f rsfeatures.mk ARCH=x86-64-avx2
# It uses the compiler settings and source list of the main Makefile. The objects are compiled position-independent
# (*.pic.o) next to the engine's own objects, so the engine build is not affected.
include Makefile
.DEFAULT_GOAL := rsfeatures

ifeq ($(EXE),.exe)
RSFEAT_LIB := rsfeatures.dll
else ifeq ($(shell uname -s 2>/dev/null),Darwin)
RSFEAT_LIB := librsfeatures.dylib
else
RSFEAT_LIB := librsfeatures.so
endif
PIC_OBJS := $(filter-out src/main.$(OBJTAG).pic.o,$(SRCS:%.cpp=%.$(OBJTAG).pic.o))

rsfeatures: $(RSFEAT_LIB)
$(RSFEAT_LIB): $(PIC_OBJS)
	$(CXX) $(CXXFLAGS) -shared $(LDFLAGS) -o $@ $^ $(LDLIBS)
	@echo "Built $@"
%.$(OBJTAG).pic.o: %.cpp
	$(CXX) $(CXXFLAGS) -fPIC -Isrc -c -o $@ $<
-include $(PIC_OBJS:.o=.d)
.PHONY: rsfeatures
