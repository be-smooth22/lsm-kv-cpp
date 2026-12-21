# Convenience wrapper around CMake + Ninja. `make`, `make test`, `make fuzz`, `make bench`.
BUILD ?= build
CMAKE ?= cmake

.PHONY: all configure test fuzz bench clean
all: configure
	$(CMAKE) --build $(BUILD)
configure:
	@test -f $(BUILD)/build.ninja || $(CMAKE) -S . -B $(BUILD) -G Ninja -DCMAKE_BUILD_TYPE=Release
test: all
	$(BUILD)/lsm_tests
fuzz: all
	$(BUILD)/fuzz_powercut --iterations=1000 --seed=1
bench: all
	scripts/run_bench.sh
clean:
	rm -rf $(BUILD)
