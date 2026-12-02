CXX      := g++
CC       := gcc
CLANG    := clang

CXXFLAGS := -std=c++17 -O2 -Wall -Wextra -pthread
CFLAGS   := -O2 -Wall -Wextra
LDFLAGS  := -pthread -lbpf
BPF_FLAGS := -O2 -g -target bpf -mcpu=v3 -Wall -Wextra -I/usr/include/$(shell uname -m)-linux-gnu

SRC_DIR  := src
BPF_DIR  := bpf
NET_DIR  := net
BUILD_DIR := build

BENCH_BIN  := bench
BENCH_SRC  := $(SRC_DIR)/bench.cpp
BENCH_HDR  := $(SRC_DIR)/timing.h $(SRC_DIR)/pinning.h $(SRC_DIR)/locks.h $(SRC_DIR)/control_plane.h $(BPF_DIR)/shared_structs.h

BPF_OBJ    := $(BPF_DIR)/irq_mon.bpf.o
BPF_SRC    := $(BPF_DIR)/irq_mon.bpf.c
BPF_HDR    := $(BPF_DIR)/shared_structs.h

SENDER_BIN := $(NET_DIR)/udp_burst_sender
SINK_BIN   := $(NET_DIR)/udp_sink

.PHONY: all gate1 gate2 clean verify-gate1 verify-gate2

all: gate2

gate1: $(BENCH_BIN)

gate2: $(BPF_OBJ) $(BENCH_BIN) $(SENDER_BIN) $(SINK_BIN)

$(BPF_OBJ): $(BPF_SRC) $(BPF_HDR)
	$(CLANG) $(BPF_FLAGS) -I$(BPF_DIR) -c $(BPF_SRC) -o $(BPF_OBJ)

$(BENCH_BIN): $(BENCH_SRC) $(BENCH_HDR)
	$(CXX) $(CXXFLAGS) -I$(SRC_DIR) -I$(BPF_DIR) $(BENCH_SRC) -o $(BENCH_BIN) $(LDFLAGS)

$(SENDER_BIN): $(NET_DIR)/udp_burst_sender.c
	$(CC) $(CFLAGS) $(NET_DIR)/udp_burst_sender.c -o $(SENDER_BIN) -lm

$(SINK_BIN): $(NET_DIR)/udp_sink.c
	$(CC) $(CFLAGS) $(NET_DIR)/udp_sink.c -o $(SINK_BIN)

verify-gate1: $(BENCH_BIN)
	@echo "Run with root privileges on Ubuntu 24.04 VM (6 vCPUs):"
	@echo "  sudo bash scripts/verify_gate1.sh --skip-build"

verify-gate2: gate2
	@echo "Run with root privileges on Ubuntu 24.04 VM (6 vCPUs):"
	@echo "  sudo bash scripts/verify_gate2.sh --skip-build"

clean:
	rm -f $(BENCH_BIN) $(BPF_OBJ) $(SENDER_BIN) $(SINK_BIN)
	rm -rf $(BUILD_DIR)
