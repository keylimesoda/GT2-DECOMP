# Port Principles — GT2 PC port

Governing principle for this fork:

> **Recover GT2's game logic faithfully, then progressively lift each
> PS1-facing subsystem into a native engine interface until the PS1
> abstraction disappears.**

## 1. Cut above the PS1 hardware boundary

The final port must cut **above** the PS1 hardware boundary — not merely
replace PS1 hardware emulation with faster modern implementations.

Target architecture:

```text
               GT2 game logic
          reconstructed native C/C++
                    |
        +-----------+-----------+
        v           v           v
   Renderer API   Audio API    VFS/API
        |           |           |
    Vulkan/D3D    WASAPI/etc   native files
        |
        v
   modern host platform
```

Non-goal (still an emulator runtime, even with native CPU code):

```text
GT2 game logic
      |
      v
PS1 GP0 packets / SPU registers / CD MMIO
      |
      v
"modern" implementations of PS1 hardware
```

## 2. Never freeze the transitional architecture into the final one

PSXRecomp / GT2Recomp and DuckStation remain **correctness oracles and
migration aids — never architectural dependencies** of the port.

```text
Original GT2 / DuckStation
          |
          +---- behavior oracle
          |
GT2Recomp / PSXRecomp
          |
          +---- readable hardware/runtime reference
          |
GT2-DECOMP (this fork's faithful core)
          |
          +---- reconstructed game logic
                     v
                Modern GT2
```

Concretely: a shim that emulates `Cd*()` semantics on top of a native VFS
is scaffolding. It must be possible — and planned — to delete it once
callers move to the native interface.

## 3. Subsystem boundaries

| PS1 subsystem | Transitional implementation      | Desired final implementation           |
| ------------- | -------------------------------- | -------------------------------------- |
| CD-ROM        | emulate `Cd*()` semantics        | native VFS / async file I/O            |
| Memory card   | emulate card blocks              | normal save-file API                   |
| Pad           | emulate pad protocol             | SDL/GameInput/etc.                     |
| VSync/timers  | emulate PS1 timing               | native game clock / scheduler          |
| GTE           | native implementation of GTE ops | eventually ordinary vector/matrix math |
| SPU           | emulate voices/registers         | GT2 sound-engine -> modern mixer       |
| GPU           | decode PS1 GPU packets           | GT2 renderer -> modern scene renderer  |
| MDEC          | PS1 decoder semantics            | normal video playback                  |
| DMA           | emulate DMA                      | **eliminate entirely**                 |

The right column is what distinguishes a real port from a
recomp-with-emulated-hardware.

## 4. Storage rule: shim, then delete

Instead of:

```c
CdControl(...);
CdRead(...);
CdSync(...);
```

the end state is conceptually:

```cpp
auto data = assets.read("cars/xxx.dat");
```

The compatibility layer may initially implement the old calls on the new VFS:

```text
CdRead(...)
   v
GT2 compatibility shim
   v
VFS::read()
```

Then, as more source is understood, replace callers with VFS operations
directly. Eventually `CdRead` disappears.

GT2 already helps here: its own VOL/GTFS layer (`gt2_ovr0_vol_gtfs_init`,
`gt2_ovr0_vol_build_file_indices_cache`, `gt2_ovr0_vol_search_vol_dir`,
dispatch through `gt2_main_task0b1100` with injected `gt2_main_cd_read`)
sits above raw CD access, so the VFS seam has a natural home.

## 5. GPU is the hard one — three stages

### Stage 1 — PS1 packet compatibility

Keep GT2 generating ordering tables and GPU packets; translate them:

```text
GT2 renderer
    v
PS1 POLY_FT4 / POLY_G3 / sprites / etc.
    v
packet translator
    v
Vulkan/D3D
```

Useful for initial correctness. **Not the final port.**

### Stage 2 — lift the boundary

Reverse-engineer enough of GT2's renderer to intercept above packet
construction (`DrawCar` / `DrawTrack` / `DrawSky` / `DrawHUD`-equivalents):

```text
DrawCar()
    v
ModernRenderer::submit(mesh, material, transform)
```

Now the PS1 GPU is escaped.

### Stage 3 — restructure

```cpp
renderer.drawCar(carModel, transform, material);
```

with real Z buffer, arbitrary resolution, proper perspective correction,
modern texture formats, anisotropic filtering, HDR, arbitrary FOV, modern
lighting if desired — no ordering-table hacks, no polygon-budget constraints.

## 6. Same story for audio

Initially `GT2 sound engine -> SPU voice commands -> native SPU
implementation`. Eventually identify the higher-level meaning
(`PlayEngineSound(car, rpm, throttle)` / `PlayMusic` / `PlaySFX`-equivalents)
and drive a modern mixer directly. Then 24 SPU voices, SPU RAM, ADPCM voice
registers, and transfer DMA disappear.

## 7. Many "patches" cease being patches

| Today (recomp patch)                              | Native end state                              |
| ------------------------------------------------- | --------------------------------------------- |
| 8 MB polygon buffers                              | no polygon buffer limit                       |
| widescreen (FOV/culling hacks)                    | `camera.aspect = window.width / window.height` + understood HUD layout |
| 60 FPS (timing patches + virtual overclock)       | simulation tick != render tick; separate them |
| full-detail AI cars (LOD patch + bigger buffers)  | LOD policy as a renderer setting              |

In this fork these capabilities belong to the native runtime profiles
(`enhanced` default, `original` for preservation/regression) — not to
`.cht` cheat-file loading.

## 8. Project shape over time

```text
Day 1
-------------------------------------
GT2 source -> PS1 APIs -> PS1 hardware compatibility -> modern host

Intermediate
-------------------------------------
GT2 source -> native platform facade ->+- PS1 compat (for unknowns)
                                       +- modern subsystem

Goal
-------------------------------------
GT2 source -> modern engine/platform interfaces -> GPU / audio / IO / input / timing

           NO PS1
```

## 9. Modernization order

1. **Storage / disc I/O** — proves the strategy on the cleanest seam (VOL/GTFS).
2. **Input / memory card / save system** — pad buffers + file-backed cards.
3. **Timing / VSync / scheduler** — native game clock; load-bearing, so emulate first, abstract second.
4. **Audio** — sound engine -> modern mixer.
5. **Rendering** — largest and most consequential cut; packet translator first, boundary lift second.
6. **GTE/math cleanup** — COP2 ops become ordinary vector/matrix math.
7. **Remove residual DMA/MMIO/PS1 memory-model assumptions** — DMA disappears entirely.

Rendering goes late deliberately: storage/input/timing expose whether the
overall strategy works before taking on the biggest cut.

## 10. Working rules for this fork

- Fidelity first for the game core; the PS1 release is the reference.
- Keep the **faithful core vs. future host/runtime** boundary explicit in every change.
- Prefer shim-then-delete over permanent emulation layers.
- No copyrighted game data in Git (user discs stay in ignored paths).
- Community-patch capabilities become native `enhanced`-profile options, not bundled patch data.
- Validate against the original game and the oracles before modernizing.
