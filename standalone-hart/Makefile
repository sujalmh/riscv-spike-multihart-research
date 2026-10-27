# standalone-hart Makefile — Step-1 driver against third_party Spike libs.
#   make            — build driver
#   make check      — selftest + run 02/03/04 lab ELFs (must exist; see below)
#   make clean
#
# Lab ELFs: cd ../lab && make all   (needs riscv gcc on PATH)
ROOT := $(abspath $(dir $(lastword $(MAKEFILE_LIST)))/..)
SPIKE := $(ROOT)/third_party/riscv-isa-sim
SBLD := $(SPIKE)/build
BOOSTLIB := $(HOME)/riscv-env/boost/usr/lib/x86_64-linux-gnu
LAB := $(ROOT)/lab

CXX := g++
CXXFLAGS := -std=gnu++20 -O2 -Wall -Wextra -I. \
  -I$(SPIKE)/riscv -I$(SPIKE)/softfloat -I$(SPIKE)/fdt -I$(SBLD)
LDFLAGS := -L$(BOOSTLIB) -Wl,-rpath,$(BOOSTLIB)
LDLIBS := $(SBLD)/libriscv.a $(SBLD)/libdisasm.a $(SBLD)/libsoftfloat.a \
  $(SBLD)/libfesvr.a $(SBLD)/libfdt.a -lpthread -lboost_system -lboost_regex

BUILD := build
SRCS := driver.cc sim_if_adapter.cc minimal_bus.cc elf_loader.cc

all: $(BUILD)/driver

$(BUILD)/driver: $(SRCS) | $(BUILD)
	$(CXX) $(CXXFLAGS) -o $@ $(SRCS) $(LDFLAGS) $(LDLIBS)

$(BUILD):
	mkdir -p $(BUILD)

selftest: $(BUILD)/driver
	./$(BUILD)/driver --selftest

check: $(BUILD)/driver
	./$(BUILD)/driver --selftest
	./$(BUILD)/driver $(LAB)/build/02-four-harts-independent | tee $(BUILD)/out02.txt | grep -q "PASS: all 4 independent harts completed"
	./$(BUILD)/driver $(LAB)/build/03-hello-each-hart | tee $(BUILD)/out03.txt | grep -q "all harts said hello: PASS"
	./$(BUILD)/driver $(LAB)/build/04-matmul-fp | tee $(BUILD)/out04.txt | grep -q "PASS: checksums match"
	./$(BUILD)/driver $(LAB)/build/05-reduce-display | tee $(BUILD)/out05.txt | grep -q "PASS: hart0 processed and displayed all results"
	./$(BUILD)/driver $(LAB)/build/06-md5-parallel | tee $(BUILD)/out06.txt | grep -q "PASS: 4-hart MD5 OK"
	./$(BUILD)/driver $(LAB)/build/07-sha256-parallel | tee $(BUILD)/out07.txt | grep -q "PASS: 4-hart SHA-256 OK"
	@echo "CHECK PASS: 02 + 03 + 04 + 05 + 06 + 07"

clean:
	rm -rf $(BUILD)

.PHONY: all selftest check clean
