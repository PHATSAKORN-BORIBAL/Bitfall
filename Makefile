# Bitfall build. Needs only clang/lld/llvm (18+), make and python3.
CLANG    ?= clang
CXX      := $(CLANG)++
B        := build
export LLVM_OBJCOPY := $(shell command -v llvm-objcopy || ls /usr/lib/llvm-*/bin/llvm-objcopy 2>/dev/null | tail -1)
export LLVM_NM      := $(shell command -v llvm-nm || ls /usr/lib/llvm-*/bin/llvm-nm 2>/dev/null | tail -1)

CORE_H   := $(wildcard core/*.h)
FW_C     := kernel nav gnc tlm
FW_H     := $(wildcard firmware/*.h firmware/*.inc)
GEN      := $(B)/gen/firmware_images.h

WARN     := -Wall -Wextra -Wshadow -Wconversion -Wno-sign-conversion -Werror
CXXFLAGS := -std=c++20 -O3 $(WARN) -ffp-contract=off -Icore -I$(B)/gen -Ihost
RVTARGET := --target=riscv32-unknown-elf -mabi=ilp32e -ffreestanding -fno-pic -mno-relax
# The compiler sees RV32E (16 registers); the assembler accepts all 32.
RVCFLAGS := $(RVTARGET) -march=rv32em_zicsr -std=c11 -Os -fno-jump-tables -fno-asynchronous-unwind-tables \
            -Wall -Wextra -Werror
RVASFLAGS := $(RVTARGET) -march=rv32im_zicsr -Ifirmware

.PHONY: all test web campaign clean firmware ci tidy
all: $(B)/bitfall web

# ---- Firmware: one source, two images ----
$(B)/fw/%.s: firmware/%.c $(FW_H)
	@mkdir -p $(@D)
	$(CLANG) $(RVCFLAGS) -S $< -o $@
$(B)/fw/base/%.s: $(B)/fw/%.s
	@mkdir -p $(@D)
	grep -v '^[[:space:]]*\.attribute' $< > $@
$(B)/fw/shadow/%.s: $(B)/fw/%.s tools/harden.py
	@mkdir -p $(@D)
	python3 tools/harden.py $< $@
$(B)/fw/base/%.o: $(B)/fw/base/%.s
	$(CLANG) $(RVASFLAGS) -c $< -o $@
$(B)/fw/shadow/%.o: $(B)/fw/shadow/%.s
	$(CLANG) $(RVASFLAGS) -c $< -o $@
$(B)/fw/base/start.o: firmware/start.S $(FW_H)
	@mkdir -p $(@D)
	$(CLANG) $(RVASFLAGS) -c $< -o $@
$(B)/fw/shadow/start.o: firmware/start.S $(FW_H)
	@mkdir -p $(@D)
	$(CLANG) $(RVASFLAGS) -DSHADOW -c $< -o $@
$(B)/fw/%.elf: $(B)/fw/%/start.o $(foreach f,$(FW_C),$(B)/fw/%/$(f).o) firmware/link.ld
	$(CLANG) $(RVTARGET) -march=rv32im_zicsr -nostdlib -fuse-ld=lld -Wl,-T,firmware/link.ld $(filter %.o,$^) -o $@
$(GEN): $(B)/fw/base.elf $(B)/fw/shadow.elf tools/embed.py
	@mkdir -p $(@D)
	python3 tools/embed.py $@ $(B)/fw/base.elf $(B)/fw/shadow.elf
firmware: $(GEN)
.SECONDARY:

# ---- Host tools ----
HOST_SRC := host/main.cpp host/campaign.cpp host/bench.cpp
$(B)/bitfall: $(HOST_SRC) $(CORE_H) host/campaign.h $(GEN)
	$(CXX) $(CXXFLAGS) $(HOST_SRC) -pthread -o $@

# ---- Tests ----
TESTFLAGS := $(CXXFLAGS) -Itests
$(B)/tests/unit: tests/unit.cpp tests/check.h $(CORE_H) $(GEN)
	@mkdir -p $(@D)
	$(CXX) $(TESTFLAGS) $< -o $@
$(B)/tests/cosim: tests/cosim.cpp tests/iss.h tests/check.h $(CORE_H) $(GEN)
	@mkdir -p $(@D)
	$(CXX) $(TESTFLAGS) $< -o $@
$(B)/tests/campaign: tests/campaign.cpp host/campaign.cpp host/campaign.h tests/check.h $(CORE_H) $(GEN)
	@mkdir -p $(@D)
	$(CXX) $(TESTFLAGS) tests/campaign.cpp host/campaign.cpp -pthread -o $@
test: $(B)/tests/unit $(B)/tests/cosim $(B)/tests/campaign $(B)/bitfall $(B)/bitfall.wasm
	$(B)/tests/unit
	$(B)/tests/cosim
	$(B)/tests/campaign
	python3 tests/test_tools.py
	node tests/wasm.mjs
	node tests/web_sim.mjs

# ---- Published numbers (about 40 minutes on two cores) ----
N    ?= 2000
RUNS ?= 200
campaign: $(B)/bitfall
	$(B)/bitfall campaign --config all --n $(N) --json results/campaign.json > results/campaign.txt
	$(B)/bitfall campaign --config isolated,ecc,hardened,lockstep --n $(N) --double --json results/campaign-double.json > results/campaign-double.txt
	$(B)/bitfall storm --config all --flux 1,3,10,30,100,300,1000,3000,10000 --runs $(RUNS) --json results/storm.json > results/storm.txt
	$(B)/bitfall bench --json results/bench.json > results/bench.txt

# ---- Browser build: same core, freestanding WebAssembly ----
WASMFLAGS := --target=wasm32 -std=c++20 -O3 $(WARN) -ffp-contract=off -ffreestanding -fno-exceptions -fno-rtti -nostdlib \
             -mbulk-memory -fvisibility=hidden -fuse-ld=lld -Wl,--no-entry -Wl,--export-dynamic -Wl,--strip-all -Wl,-z,stack-size=65536
$(B)/bitfall.wasm: web/wasm.cpp $(CORE_H) $(GEN)
	$(CXX) $(WASMFLAGS) -Icore -I$(B)/gen $< -o $@
web: dist/index.html
dist/index.html: $(B)/bitfall.wasm web/index.html web/style.css web/app.js web/text.js tools/build_web.py $(wildcard results/*.json results/history/*.json)
	python3 tools/build_web.py $@

# ---- Quality gates ----
# GCC here: Ubuntu ships its sanitizer runtimes with the compiler, and a second
# compiler front end is a check in itself.
SAN_CXX   ?= g++
SAN_FLAGS := -std=c++20 -O1 -g -Wall -Wextra -ffp-contract=off -Icore -I$(B)/gen -Ihost -Itests
SAN_MEM   := $(SAN_FLAGS) -fsanitize=address,undefined -fno-sanitize-recover=all
sanitize: $(GEN)
	@mkdir -p $(B)/san
	$(SAN_CXX) $(SAN_MEM) tests/unit.cpp -o $(B)/san/unit
	$(SAN_CXX) $(SAN_MEM) -DQUICK tests/cosim.cpp -o $(B)/san/cosim
	$(SAN_CXX) $(SAN_MEM) $(HOST_SRC) -pthread -o $(B)/san/bitfall
	$(SAN_CXX) $(SAN_FLAGS) -fsanitize=thread $(HOST_SRC) -pthread -o $(B)/san/bitfall-tsan
	$(B)/san/unit
	$(B)/san/cosim
	$(B)/san/bitfall campaign --config all --n 12 --missions 1 > /dev/null
	$(B)/san/bitfall campaign --config all --n 12 --missions 1 --double > /dev/null
	$(B)/san/bitfall storm --config bare,hardened,lockstep --flux 300,3000 --runs 4 --mbu 0.3 > /dev/null
	$(B)/san/bitfall-tsan campaign --config isolated --n 12 --missions 2 --threads 4 > /dev/null
	@echo "  ok   no memory, undefined-behaviour or data-race findings"
mutants:
	python3 tools/mutation_test.py
e2e: dist/index.html
	node tests/e2e.mjs
tidy: $(GEN)
	clang-tidy --quiet host/*.cpp -- $(filter-out -Werror,$(CXXFLAGS))
ci: all test sanitize
clean:
	rm -rf $(B)
.PHONY: sanitize mutants e2e
