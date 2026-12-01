CXX      := g++
CXXFLAGS := -std=c++17 -O2 -Wall -Wextra -pthread
LDFLAGS  := -pthread

SRC_DIR  := src
BUILD_DIR := build

BENCH_BIN := bench
BENCH_SRC := $(SRC_DIR)/bench.cpp
BENCH_HDR := $(SRC_DIR)/timing.h $(SRC_DIR)/pinning.h $(SRC_DIR)/locks.h

.PHONY: all gate1 clean verify-gate1

all: gate1

gate1: $(BENCH_BIN)

$(BENCH_BIN): $(BENCH_SRC) $(BENCH_HDR)
	$(CXX) $(CXXFLAGS) -I$(SRC_DIR) $(BENCH_SRC) -o $(BENCH_BIN) $(LDFLAGS)

verify-gate1: $(BENCH_BIN)
	@echo "Run with root privileges on Ubuntu 24.04 VM (6 vCPUs):"
	@echo "  sudo bash scripts/verify_gate1.sh"

clean:
	rm -f $(BENCH_BIN)
	rm -rf $(BUILD_DIR)
