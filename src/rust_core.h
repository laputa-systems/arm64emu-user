#ifndef ARM64EMU_RUST_CORE_H
#define ARM64EMU_RUST_CORE_H

#include <stdint.h>

struct rust_masks { uint64_t write, top, valid; };
struct rust_arithmetic { uint64_t result, flags; };

struct rust_masks arm64emu_bitmasks(uint32_t n, uint32_t imms, uint32_t immr, uint32_t is64);
struct rust_arithmetic arm64emu_add_with_carry(uint64_t x, uint64_t y, uint32_t carry, uint32_t is64);

#endif
