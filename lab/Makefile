# Lab Makefile — builds C demos for Spike.
# Detects brew toolchain (riscv64-elf-gcc) or classic (riscv64-unknown-elf-gcc).
#   make pk      — user-mode programs run under `spike pk ...`
#   make bare    — bare-metal 4-hart image run as `spike -p4 ...`
#   make all

CC_CANDIDATES := riscv64-unknown-elf-gcc riscv64-elf-gcc
CC := $(shell for c in $(CC_CANDIDATES); do command -v $$c >/dev/null 2>&1 && echo $$c && break; done)

ifeq ($(CC),)
$(error No RISC-V gcc found. Install with: brew install riscv64-elf-gcc)
endif

ARCH := rv64imac_zicsr_zifencei
ABI  := lp64
CFLAGS_PK   := -march=$(ARCH) -mabi=$(ABI) -O2 -Wall -Wextra
CFLAGS_BARE := -march=$(ARCH) -mabi=$(ABI) -O2 -Wall -Wextra -nostdlib -static -ffreestanding -fno-builtin -mcmodel=medany

BUILD := build

all: pk bare hello matmul reduce usermode hashes

pk: $(BUILD)/01-hello-single

bare: $(BUILD)/02-four-harts-independent

usermode: $(BUILD)/05-four-harts-user-mode

hello: $(BUILD)/03-hello-each-hart

matmul: $(BUILD)/04-matmul-fp

hashes: $(BUILD)/06-md5-parallel $(BUILD)/07-sha256-parallel

md5: $(BUILD)/06-md5-parallel

sha256: $(BUILD)/07-sha256-parallel

reduce: $(BUILD)/05-reduce-display

$(BUILD)/01-hello-single: 01-hello-single.c
	@mkdir -p $(BUILD)
	$(CC) $(CFLAGS_PK) -o $@ $<
	@echo "built $@ with $(CC)"

ARCH_FP := rv64imafdc_zicsr_zifencei
ABI_FP  := lp64d
CFLAGS_FPBARE := -march=$(ARCH_FP) -mabi=$(ABI_FP) -O2 -Wall -Wextra -nostdlib -static -ffreestanding -fno-builtin -mcmodel=medany

$(BUILD)/04-matmul-fp: 04-matmul-fp.c link.ld
	@mkdir -p $(BUILD)
	$(CC) $(CFLAGS_FPBARE) -T link.ld -o $@ $<
	@echo "built $@ with $(CC)"

$(BUILD)/06-md5-parallel: 06-md5-parallel.c link.ld
	@mkdir -p $(BUILD)
	$(CC) $(CFLAGS_BARE) -T link.ld -o $@ $<
	@echo "built $@ with $(CC)"

$(BUILD)/07-sha256-parallel: 07-sha256-parallel.c link.ld
	@mkdir -p $(BUILD)
	$(CC) $(CFLAGS_BARE) -T link.ld -o $@ $<
	@echo "built $@ with $(CC)"

$(BUILD)/02-four-harts-independent: 02-four-harts-independent.c link.ld
	@mkdir -p $(BUILD)
	$(CC) $(CFLAGS_BARE) -T link.ld -o $@ $<
	@echo "built $@ with $(CC)"

$(BUILD)/05-reduce-display: 05-reduce-display.c link.ld
	@mkdir -p $(BUILD)
	$(CC) $(CFLAGS_BARE) -T link.ld -o $@ $<
	@echo "built $@ with $(CC)"

$(BUILD)/03-hello-each-hart: 03-hello-each-hart.c link.ld
	@mkdir -p $(BUILD)
	$(CC) $(CFLAGS_BARE) -T link.ld -o $@ $<
	@echo "built $@ with $(CC)"

$(BUILD)/05-four-harts-user-mode: 05-four-harts-user-mode.c link.ld
	@mkdir -p $(BUILD)
	$(CC) $(CFLAGS_BARE) -T link.ld -o $@ $<
	@echo "built $@ with $(CC)"

dump: bare
	riscv64-elf-objdump -d $(BUILD)/02-four-harts-independent | head -n 60 || riscv64-unknown-elf-objdump -d $(BUILD)/02-four-harts-independent | head -n 60

clean:
	rm -rf $(BUILD)

info:
	@echo "CC=$(CC)"
	@$(CC) --version | head -n 2
