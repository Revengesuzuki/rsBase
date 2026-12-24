# Copyright (C) 2026 Revengesuzuki
# SPDX-License-Identifier: GPL-3.0-or-later
# Additional terms: see NOTICE
# Tests for the commentary (src/explain): hand-made cases and the set of reference positions.
# Run from engine\ after `make`, together with the main Makefile, whose objects and flags it uses:
#   make -f Makefile -f tests/explain-tests.mk explain-tests
TESTFLAGS := $(filter-out -MMD -MP,$(CXXFLAGS))

# Number of random games for the sweep and the claim checker. Plans are checked with short MultiPV searches in every
# position, so 300 games take about an hour for each of the two. 40 is for everyday use; explain-full runs all 300.
SWEEP_GAMES ?= 40

explain-tests: $(LIB_OBJS)
	$(CXX) $(TESTFLAGS) $(LDFLAGS) -Isrc -o test_explain$(EXE) tests/test_explain.cpp $(LIB_OBJS) $(LDLIBS)
	$(CXX) $(TESTFLAGS) $(LDFLAGS) -Isrc -o test_explain_ref$(EXE) tests/test_explain_ref.cpp $(LIB_OBJS) $(LDLIBS)
	$(CXX) $(TESTFLAGS) $(LDFLAGS) -Isrc -o test_explain_claims$(EXE) tests/test_explain_claims.cpp $(LIB_OBJS) $(LDLIBS)
	$(CXX) $(TESTFLAGS) $(LDFLAGS) -Isrc -o test_explain_compare$(EXE) tests/test_explain_compare.cpp $(LIB_OBJS) $(LDLIBS)
	$(CXX) $(TESTFLAGS) $(LDFLAGS) -Isrc -o test_complexity$(EXE) tests/test_complexity.cpp $(LIB_OBJS) $(LDLIBS)
	$(CXX) $(TESTFLAGS) $(LDFLAGS) -Isrc -o test_score$(EXE) tests/test_score.cpp $(LIB_OBJS) $(LDLIBS)
	$(CXX) $(TESTFLAGS) $(LDFLAGS) -Isrc -o test_facts$(EXE) tests/test_facts.cpp $(LIB_OBJS) $(LDLIBS)
	$(CXX) $(TESTFLAGS) $(LDFLAGS) -Isrc -o test_motif$(EXE) tests/test_motif.cpp $(LIB_OBJS) $(LDLIBS)
	./test_motif$(EXE)
	./test_complexity$(EXE)
	./test_score$(EXE)
	./test_facts$(EXE)
	./test_explain$(EXE)
	./test_explain_ref$(EXE)
	./test_explain_ref$(EXE) sweep $(SWEEP_GAMES)
	./test_explain_claims$(EXE) $(SWEEP_GAMES)
	./test_explain_compare$(EXE)
	@rm -f test_motif$(EXE) test_complexity$(EXE) test_score$(EXE) test_facts$(EXE) test_explain$(EXE) test_explain_ref$(EXE) test_explain_claims$(EXE) test_explain_compare$(EXE)

# Only the claim checker, which compares every fact in the text with the board, on more games
explain-claims: $(LIB_OBJS)
	$(CXX) $(TESTFLAGS) $(LDFLAGS) -Isrc -o test_explain_claims$(EXE) tests/test_explain_claims.cpp $(LIB_OBJS) $(LDLIBS)
	./test_explain_claims$(EXE) -v 1000

# How often the classical evaluation terms agree with the search, on the reference positions
explain-terms: $(LIB_OBJS)
	$(CXX) $(TESTFLAGS) $(LDFLAGS) -Isrc -o measure_terms$(EXE) tests/measure_terms.cpp $(LIB_OBJS) $(LDLIBS)
	grep -o '"[^"]* [wb] [-KQkq]* [-a-h0-9]* [0-9]* [0-9]*"' tests/test_explain_ref.cpp | tr -d '"' | sort -u | ./measure_terms$(EXE) 10 30
	@rm -f measure_terms$(EXE)

# The same tests with 300 games for the sweep and the claim checker (slow)
explain-full:
	$(MAKE) -f Makefile -f tests/explain-tests.mk explain-tests SWEEP_GAMES=300

.PHONY: explain-tests explain-full explain-claims explain-terms
