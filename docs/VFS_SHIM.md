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

## 4. Next decomp targets, in order

1. `gt2_main_cd_read` (`0x8005D7D0`) — exact CD primitive sequence; tells us
   what the host transport must emulate (sync? callback? retry?).
2. `gt2_main_shared_racegtarcade_func60` (`0x8005D80C`) — diff vs #1.
3. `gt2_main_task082_file_loader` (`0x80011154`) — by-name semantics; gates
   OVL bootstrap freedom.
4. `CdGetSector_thunk` (`0x8007CFD4`) caller — who still bypasses the VOL layer?

After 1–3, no asm stands between storage and a native VFS.
