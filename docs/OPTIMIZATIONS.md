# Post-Lift Kernel Optimizations (`G3QEA4`)

## Why these live outside the stock lifter pass

During `v0.1.0` bring-up, hot CPU functions in *Teenage Mutant Ninja Turtles 3: Mutant Nightmare* (`G3QEA4`) were sped up with hand-written C fast-path kernels applied directly to the lifted C tree outside the stock [Nimbus Lifter](https://github.com/thebabyhippo303/Nimbus-Lifter) pass, plus `#define NIMBUS_OWN_DRAWS 1` in `nimbus_hand_gx.h` (because `G3QEA4` uses `GXBegin` and also writes shadow draw headers directly at `0x803D4E9C` / `0x803D5F1C`).

To keep the repository 100% reproducible from a legally dumped USA `G3QEA4` disc — with zero game code or lifted output stored in Git — every one of those changes is packaged cleanly under [`lift/optimizations/`](../lift/optimizations/) and applied automatically by [`build.py`](../build.py) immediately after Nimbus Lifter emits `source/` from your disc.

Running `lift/optimizations/apply.py` on a clean stock Nimbus Lifter (`3afce85`) lift of `G3QEA4` reproduces the exact optimized source tree used to build `v0.1.0` (18,629 files, including updated `SOURCE-SHA256SUMS`).

## What `lift/optimizations/apply.py` applies

- **Added headers** (`source/funcs/`):
  - `tmnt3_os.h` — inline fast paths for `OSDisableInterrupts` (`80310E0C`), `OSRestoreInterrupts` (`80310E34`), `OSGetTime` (`80314A5C`), their direct-call leaf thunks, and inline `nimbus_ppc_mftb` / MMIO read helpers.
  - `tmnt3_loop.h` — whole-pass fast-path kernel for the background reset-button / DVD drive-status polling thread (`func_8007EB40`).
  - `tmnt3_rest.h` — inline `ppc_fctiw` fast path for finite values fitting `s32`.
- **Modified emitted files** (16 files; every fast path validates all preconditions before touching state and falls back to the unmodified lifted body otherwise):
  - `nimbus_hand_gx.h` — adds `#define NIMBUS_OWN_DRAWS 1` and lifts open draws at `ngx_scope_exit` so shadow draw headers emitted after a `GXBegin` leave as typed draws rather than dropped raw bytes.
  - `direct.c` — splits `sagas_dispatch` into a compact hot lookup path and `noinline, cold` fallback helpers (`sd_dispatch_general`, `sd_dispatch_alias`).
  - `funcs/sagas_dc.h` — includes `tmnt3_os.h` and `tmnt3_rest.h` and maps `nimbus_ppc_mftb`.
  - `funcs/sagas_dc_thunks.c` — routes the 3 hot OS leaf thunks (`80310E0C`, `80310E34`, `80314A5C`) through their inline `tmnt3_dct_*` helpers.
  - `funcs/func_800054F4.c` — block-copy (`memmove`) fast paths for forward (`loop_8000550C`) and backward (`loop_80005530`) byte-copy loops of 8+ bytes.
  - `funcs/func_8007E274.c`, `func_8007EB40.c`, `func_80101414.c`, `func_80310E0C.c`, `func_80310E34.c`, `func_80312678.c`, `func_80314A5C.c`, `func_80314A7C.c`, `func_80318A58.c`, `func_804379DC.c` — native fast-path wrappers preserving exact guest registers, flags, memory, stack frames, MMIO read ordering, and cycle downcount.
  - `funcs/func_8038B658.c` — vectorized CRI Sofdec YCbCr 4:2:0 → RGBA8 4×4 texel tile kernel (reduces 640×448 movie frame conversion from 9.13 ms to 0.43 ms — ~21× faster).

## Verification & Microbenchmarks

Timed function-by-function against the unmodified lifted code with identical compiler flags (`clang-20 -O2 -mfma`), and checked for exact register, memory, cycle downcount, exit PC, and MMIO read equivalence across **424,424 test cases (0 differences)**, with all 16 deliberately mutated negative tests caught:

| Symbol | Role | Stock lifted | Optimized |
| :--- | :--- | ---: | ---: |
| `func_8038B658` | CRI Sofdec YCbCr → RGBA8 (640×448 frame) | 9.13 ms | **0.43 ms** |
| `func_8007EB40` | Reset/drive poll loop (not pressed / held) | 94.6 / 102.3 ns/pass | **7.4 / 9.3 ns/pass** |
| `loop_8000550C` | Forward byte-copy loop (64 bytes) | 118.7 ns | **10.8 ns** |
| `loop_80005530` | Backward byte-copy loop (64 bytes) | 123.2 ns | **9.9 ns** |
| `func_8007E274` | Reset-button poll helper | 65.4 ns | **36.9 ns** |
| `func_80312678` | `OSGetResetButtonState` (idle / held) | 54.2 / 59.6 ns | **28.4 / 32.3 ns** |
| `func_80101414` | Quad vertex setup | 48.8 ns | **28.4 ns** |
| `func_80314A7C` | `__OSGetSystemTime` | 27.8 ns | **11.8 ns** |
| `func_80318A58` | `DVDGetDriveStatus` | 20.0 ns | **14.3 ns** |
| `func_80314A5C` | `OSGetTime` | 7.5 ns | **2.9 ns** |
| `nimbus_ppc_fctiw` | Float-to-int helper (inlined) | 7.2 ns | **5.0 ns** |
| `sagas_dispatch` | Indirect call dispatcher | 7.0 ns | **5.2 ns** |
| `func_804379DC` | Getter wrapper | 6.8 ns | **5.4 ns** |
| `func_80310E34` | `OSRestoreInterrupts` | 4.3 ns | **3.9 ns** |
| `func_80310E0C` | `OSDisableInterrupts` | 3.9 ns | **2.7 ns** |
| `sagas_dct_80310E0C` / `E34` / `4A5C` | Leaf call thunks | 6.1 / 6.8 / 9.7 ns | **4.1 / 5.0 / 4.3 ns** |

## Future upstream Nimbus Lifter improvements

The patterns identified here are good candidates to generalize directly into [Nimbus Lifter](https://github.com/thebabyhippo303/Nimbus-Lifter) so future games benefit automatically:

1. Avoid forcing tiny interrupt-toggle functions (`OSDisableInterrupts` / `OSRestoreInterrupts`) through slow uncached copies.
2. Inline or specialize call thunks for hot tiny leaf functions.
3. Recognize and lift byte-copy loops into guarded block copies across all games.
4. Allow `NIMBUS_OWN_DRAWS` alongside `GXBegin` for games that emit both.
5. Detect polling idle loops built out of SDK calls (like `func_8007EB40`).
