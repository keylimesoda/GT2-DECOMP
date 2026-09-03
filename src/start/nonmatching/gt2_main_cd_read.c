// Storage decomp reference: absolute-offset transport for GT2.VOL reads.
//
// Behavior (exact, verified against vanilla US 1.2 SCUS_944.88 @0x8005D7D0):
//   int off = sector_offset << 11;
//   gt2_main_task0900(data, ((D_801C93E8 + (off >> 11)) << 11) | (off & 0x7FF), size);
//
// The low 11 bits are always zero here (all callers pass sector LBAs), so the
// mask is vestigial — but the original preserves it, and so must we.
//
// Matching status: NOT wired into the build (stays INCLUDE_ASM via
// autogen/start_0). Best reconstruction below assembles to 14/15 identical
// instructions; only the cycle-0 pair is swapped (addiu sp vs sll a1).
// Two facts point at hand-written asm rather than a missing compiler flag:
//   1. The `& 0x7FF` fold is invisible-proof: any C dataflow exposing
//      `off == sector_offset << 11` lets this toolchain fold the mask away
//      entirely (verified); hiding it needs an asm value barrier, which in
//      turn perturbs the scheduler.
//   2. The `+4` tail-call pattern (task2001 -> task0900, task70 -> body) is a
//      human size optimization — compilers do not emit "skip my first
//      instruction" entry points, and both reader pairs share the idiom.
//
// Keep the original assembly for the matching build (same treatment as
// nonmatching/func_8005DAD8.c). The VFS shim needs behavior, not bytes:
// Phase A implements this exact function on host files.
// builds only with GCC 2.8.1
#include "common.h"

extern int D_801C93E8;                            /* VOL base sector */
void gt2_main_task0900(unsigned char*, int, int); /* extern */

void gt2_main_cd_read(unsigned char* data, int sector_offset, int size) {
    int base;
    int lba;
    base = D_801C93E8;
    sector_offset <<= 11;
    /* Hide the value equivalence so the build keeps the andi/or.
       Deliberately NOT volatile: a scheduling barrier pins the prologue
       early, while the original interleaves it (sw ra lands late). */
    __asm__("" : "+r"(sector_offset));
    lba = sector_offset >> 11;
    gt2_main_task0900(data, ((base + lba) << 11) | (sector_offset & 0x7FF), size);
}
