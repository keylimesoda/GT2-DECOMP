# Storage seam trace + VFS shim sketch

Status: design doc. **Zero impact on the matching build** — no source files
touched, no yaml changes. Assumes `docs/PORT_PRINCIPLES.md` (PR #1) merges.

## 1. End-to-end trace (all cites US 1.2 Simdisk tree)

### Boot: VOL discovery

```text
gt2_ovr0_task0
  v  src/ovr0/gt2_ovr0_task0.c:40
gt2_ovr0_vol_gtfs_init
  v  src/ovr0/gt2_ovr0_vol_gtfs_init.c:13-22
gt2_main_cd_read(buf, 0, 280*0x800)   // raw LBA read of GT2.VOL head
memcpy header (24*0x800) -> gt2_vol_header_ptr (0x801E35F0)
memcpy entries via D_801E3604 & 0xFFFFF800 -> gt2_vol_buffer (0x800A97D0)
gt2_ovr0_vol_build_file_indices_cache // 248 paths -> gt2_vol_cached_dir_indices[256]
```

`search_vol_dir` (`src/ovr0/gt2_ovr0_vol_search_vol_dir.c:8`) is a pure
in-memory path walk over `gt2_vol_buffer` — GT2's own `CdSearchFile`
replacement. No SDK calls anywhere in this path.

### Runtime: slot -> sector -> reader

```text
slot (stable asset ID, docs/GT2_VOL_CACHE.md)
  v
gt2_vol_cached_dir_indices[slot]                      // cache lookup
  v
gt2_main_task0b11(slot,dst)                           // src/start/gt2_main_task0b11.c:7
  |  -OR- gt2_main_shared_gtracemenu_func0(slot,dst)  // .../gt2_main_shared_gtracemenu_func0.c:8
  v                                          v
gt2_main_task0b110(idx,dst)                  gt2_main_shared_racegtarcade_func6(idx,dst)
  binds &gt2_main_cd_read                    binds &gt2_main_shared_racegtarcade_func60
  v                                          v
gt2_main_task0b1100(idx, dst, reader)                 // src/start/gt2_main_task0b1100.c:8
  packed = hdr[(idx<<2)+0x10 .. entry[4]]             // GTFS extent math (archive format, portable)
  reader(dst, packed >> 11, (next[4] & ~0x7FF) - packed)
```

Query-only variants never touch the disc: `func32 -> sector offset`
(`gt2_main_vol_get_file_data_sector_offset.c:8`), `func33/task0b2101 ->
span`, `task0b7` derives replay count from slots `0xE4/0xE5`
(`src/ovr0/gt2_main_task0b7.c:9-10`).

### OVL bootstrap (separate path, same disc)

```text
gt2_ovr0_task0a_ovr_func0                             // src/ovr0/gt2_ovr0_task0a_ovr_func0.c:22
  gt2_main_task0a_ovr_func1("gt2.ovl")                // src/ovr0/gt2_main_task0a_ovr_func1.c:8
    gt2_main_task082_file_loader(name, ...)           // 0x80011154, STILL ASM
  parse boot header (load_base, payload_size) -> gt2_overlay_archive_state
  alloc (task0a_ovr_func2) / copy (task2001) / memcpy entries
```

### What is still asm (the only three unknowns on the storage path)

| Function | Addr | Role |
| -------- | ---- | ---- |
| `gt2_main_cd_read` | `0x8005D7D0` | normal `(dst, lba, size)` transport |
| `gt2_main_shared_racegtarcade_func60` | `0x8005D80C` | alternate transport, same signature (purpose TBD) |
| `gt2_main_task082_file_loader` | `0x80011154` | by-name loader for `GT2.OVL` (semantics TBD) |

No `CdRead` / `CdSearchFile` / `CdSync` references exist in recovered `src/`;
the SDK side only shows `CdInit/CdControl/CdGetSector(+ GT2-owned
`CdGetSector_thunk` at `0x8007CFD4`, caller TBD). The 248-entry
`gt2_vol_cached_paths` table (`0x8009118C`) is still rodata, not C.

## 2. The seam the game invented

`src/start/gt2_main_task0b1100.c:6` already declares the cut point:

```c
typedef void (*gt2_vol_reader)(unsigned int, unsigned int, unsigned int);
/* reader(dst, sector_lba, byte_size) */
```

Both transports share this signature. **Phase A keeps it.**

## 3. Shim sketch

### Phase A — host transport, game untouched (matching-preserving)

```c
/* host_vfs.c — native side, never compiled into the matching PS1 build */
void host_vfs_cd_read(u8 *dst, int lba, int size);   // sections of GT2.VOL from
                                                     // workspace/discs/<id>/files or raw .bin
void host_vfs_cd_read_alt(u8 *dst, int lba, int size); // stands in for func60 until
                                                     // its real difference is understood
```

Bind `&host_vfs_cd_read` / `&host_vfs_cd_read_alt` where `task0b110` /
`func6` bind the originals. GTFS parsing, cache, slots, OVL header logic:
all untouched. Validation: boot-compare `gt2_vol_buffer` + `header_ptr`
against a DuckStation memdump; GTFS math unit-testable on host from an
extracted header dump (no PS1 needed).

### Phase B — populate from host dir, retire the cache build

Pre-fill `gt2_vol_header_ptr` / `gt2_vol_buffer` /
`gt2_vol_cached_dir_indices` from the ingested host tree
(`tools/ingest_disc.py -> workspace/discs/<id>/files/`); derive the 248
resolutions by walking the host dir instead of the in-RAM table. `search /
build_cache` then run unchanged against host-supplied tables.

### Phase C — final: slots become asset handles, transport deleted

```cpp
auto data = assets.read(slot_path(slot));  // e.g. slot 0xC4 -> "/gtmenu/commonpic.idx"
```

Delete `gt2_main_cd_read`, `func60`, and the `task0b1100` dispatch. **Keep
the GTFS extent math** — `>> 11`, `& ~0x7FF`, adjacent-entry spans — as the
VFS's GTFS-archive backend: it is file-format knowledge, not a PS1-ism. The
only PS1-ism ever was LBA transport.

## 4. Next decomp targets, in order — RESOLVED 2026-09-03

Disassembled from vanilla US 1.2 `SCUS_944.88` (`t_addr 0x80010000`,
`md5 50796867335a4a53f1ee9a7b652953a5`) with rabbitizer; all callees
resolved against `mainexe_symbol_addrs.txt`.

### `gt2_main_cd_read` (`0x8005D7D0`, 15 instrs)

```c
extern int D_801C93E8; /* VOL base sector (also referenced by OVL placement) */
void gt2_main_task0900(u8 *dst, int byte_offset, int size); /* 0x8007AB78 */

void gt2_main_cd_read(u8 *dst, int lba, int size)
{
    int off = lba << 11;
    gt2_main_task0900(dst, ((D_801C93E8 + lba) << 11) | (off & 0x7FF), size);
}
```

Absolute disc byte offset = `((VOL_base + lba) << 11) | sub-sector`.
(Note: VOL-layer callers always pass sector-aligned `lba`, so `& 0x7FF`
is currently vestigial — kept for fidelity.)

### `gt2_main_shared_racegtarcade_func60` (`0x8005D80C`, 15 instrs)

Byte-identical shape to `cd_read` except the tail call:

```c
void gt2_main_gtmode_task70_body(u8 *dst, int byte_offset, int size); /* 0x8007AD20 */

void gt2_main_shared_racegtarcade_func60(u8 *dst, int lba, int size)
{
    int off = lba << 11;
    gt2_main_gtmode_task70_body(dst, ((D_801C93E8 + lba) << 11) | (off & 0x7FF), size);
}
```

So the "alternate reader" mystery is solved at this level: same offset
math, different low-level primitive.

### One level down: the two primitives differ in staging, not addressing

- `gt2_main_task0900` (`0x8007AB78` = `task2001+4`): `sector = off >> 11`;
  `gt2_main_task20010(dst, sector, size, 0)` (issue, `0x8007CFDC`) then
  `gt2_main_task20011(0, ...)` (wait/sync, `0x8007AB14`); records
  `off & 0x7FF` at `*(u16 *)0x801F0548`. (`task2001` entry just does the
  `lba << 11` shift and falls in — the shared `sll` explains the `+4`
  tail-call pattern.)
- `gt2_main_gtmode_task70+4` (`0x8007AD20`): stages through a **~28 KB
  stack frame** (`sp-0x7028`, descriptor `{8, sp+0x4020, 0x3000}` at
  `sp+0x10`) and delegates to `gt2_main_gtmode_task700` (`0x8007ABFC`).
  Buffered/copy path — for VFS purposes both collapse to host `memcpy`.

Next asm below: `task20010` / `task20011` hold the actual CD issue/wait
(CdRead/CdSync-equivalents). They are the only remaining unknowns before
Phase A can emulate exact completion semantics.

### `gt2_main_task082_file_loader` (`0x80011154`, 62 instrs)

By-name navigator over the volume, writing through a caller handle (`a0`):

```c
void *gt2_main_task082_file_loader(void *handle, char *path)
{
    handle[0x44] = 0;
    if (!strcmp(path, "/")) return handle;
    first = gt2_ovr0_strchr(path, '/');           /* 0x80011B3C, GT2-owned */
    /* single component -> */ return gt2_ovr0_vol_loader_task3(handle, ...);
    /* multi-component  -> */ walk components while (result[0x19] & 2);
    handle[0x44] = 3;
    return 0;
}
```

`gt2_ovr0_vol_loader_task3` (`0x8001124C`, 81 instrs) does per-component
lookup with GT2-owned string helpers (`strcpy_slim`, `strcat`,
`vol_loader_task30`, `bcopy`) against handle fields (`+0x22/+0x24` context,
`+0x45` name area, `+0x44` status: `0` = fresh/fail, `3` = walked).
`"gt2.ovl"` has no `/`, so OVL bootstrap takes the single-component path
and gets back a direct pointer (parsed as `gt2_ovl_boot_header` by
`gt2_ovr0_task0a_ovr_func0`).

### VFS consequence (update)

- Phase A needs **two** host transports with the `gt2_vol_reader` signature
  (normal + buffered), plus a by-name resolver for the `task082` path.
  Completion semantics (what `task20010/20011` guarantee) is the last open
  question — one more disassembly round.
- `CdGetSector_thunk` (`0x8007CFD4`) still has no recovered caller; keep on
  the watch list as a possible VOL bypass.

### Matching attempt: `cd_read` lands in `nonmatching/` (2026-09-03)

Tried to wire the `cd_read` C reconstruction into the build
(`src/start/gt2_main_cd_read.c` + yaml split of `autogen/start_0`, keeping
`func60`'s remainder under the same autogen name — no build-list changes
needed). Result: **14/15 instructions identical, one cycle-0 pair swapped**
(`addiu sp` vs `sll a1` order). Findings:

- The `& 0x7FF` mask is provably dead (callers pass sector LBAs), so this
  toolchain folds it away from any transparent dataflow. Hiding the
  equivalence needs an asm value barrier (repo idiom, cf.
  `gt2_ovr0_task0a_ovr_func0.c:48`); a `volatile` barrier pins the prologue
  early, a plain `asm("" : "+r"(x))` preserves the original scheduling —
  except cycle 0, which is invariantly `addiu`-first across ~8 source
  shapes/flag variants tried (including `-fschedule-insns2`).
- The `+4` tail-call pattern (`task2001 -> task0900`, `task70 -> body`) in
  both reader pairs reads like a human size optimization, not compiler
  output.

Verdict: treat as (likely) hand-written asm. Reconstruction preserved at
`src/start/nonmatching/gt2_main_cd_read.c` (precedent:
`nonmatching/func_8005DAD8.c`); build keeps the original assembly; tree
rebuilds byte-identical (`md5 50796867335a4a53f1ee9a7b652953a5`).
The VFS work is unaffected — Phase A needs this behavior, not these bytes.

Workflow note: splat does not refresh existing generated outputs — after any
yaml subsegment change, delete the affected `src/autogen/...` +
`asm/nonmatchings/...` artifacts before re-splitting (fresh clones are
immune; only iterative checkouts bite).
