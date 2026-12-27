#ifndef ARM64EMU_RUST_CORE_H
#define ARM64EMU_RUST_CORE_H

#include <stdint.h>

struct rust_masks { uint64_t write, top, valid; };
struct rust_arithmetic { uint64_t result, flags; };

struct rust_masks arm64emu_bitmasks(uint32_t n, uint32_t imms, uint32_t immr, uint32_t is64);
struct rust_arithmetic arm64emu_add_sub_immediate(uint32_t insn, uint64_t source);

#endif
