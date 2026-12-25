# PV2 internal sample type (plan.md, Phase 1 step 2)

Status: proposed, 2026-12-21.

## Decision
PV2 pictures are stored as **half float RGBA, linear, 1.0 = diffuse white**. Passes keep
computing in float32, one block of rows at a time. PV1 keeps `Image16`, unchanged.

## Why
- Same memory as uint16 (192 MB per 24 MP stage; float32 is 384 MB).
- Holds values far above white, and the negative values a camera matrix can produce.
- Fine precision in the shadows, where exposure pushes show errors.
- With F16C it converts as fast as SIMD uint16.

## Measurements
`spikes/sample_type_spike.cpp`: 24 MP, one thread, GCC 13 -O3 -mavx2 -mf16c, Xeon 2.1 GHz.
Not yet measured with MSVC or on the target Windows machine.

| Storage | MB | load+store | with a sample pass |
|---|---|---|---|
| uint16, SIMD | 192 | ~65 ms | ~250 ms |
| half, F16C | 192 | ~65-70 ms | ~245-260 ms |
| half, software | 192 | ~330 ms | ~530 ms |
| float32 | 384 | ~95 ms | ~280 ms |

Worst quantization error, in 8-bit sRGB levels:

| Storage | shadows +3 EV | shadows +5 EV | holds 6x white |
|---|---|---|---|
| uint16, 2 stops headroom | 0.80 | 3.22 | no (clips at 4x) |
| uint16, 3 stops headroom | 1.61 | 6.43 | yes |
| half | 0.02 | 0.04 | yes |

## Consequences
- The half sample must be its own C++ type. A bare `uint16_t` would pick the `Image16`
  overloads and be silently misread as 0..65535 levels.
- F16C needs a runtime check with a software (or SSE) fallback, or a stated CPU requirement.
- PV2 passes must not use the 0..255 clamps (`clampRgb` and the clamps inside the effects).
- PV1 must not be routed through half: 58367 of 65536 16-bit values change in a round trip.
