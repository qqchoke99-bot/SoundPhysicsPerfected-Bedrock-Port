# SPZR transport structure → SPP 1:1 port (plan and cut lines)

Status: **plan only. No SPZR code is copied yet.** Written after the user approved
using SPZR's structure for the EFX variant, with the goal of a 1:1 SPP port.

## Licence (decided)

The user accepted this on the licence question: SPZR audio files are
`GPL-3.0-only AND MIT` (conjunctive). Any copied or adapted file keeps that SPDX
header and the SPZR notice (`src/LICENSE`, full GPL-3.0 text in `LICENSE`). The
EFX `.so` that includes them is GPL-3.0 distribution. The default build and the
repo `LICENSE` (MIT) are unchanged for code that is not copied. The OpenAL Soft
LGPL-2.0 relink requirement still applies before any EFX release.

## What SPP takes from SPZR (structure only)

| SPZR file | Role | SPP treatment |
|---|---|---|
| `audio/FmodDspAbi.hpp` (61) | FMOD DSP description ABI, offsets asserted | Take. Already matches SPP's own probe (read 72, paramdesc 104, userdata 184, size 216). |
| `audio/FmodChannelTap.{hpp,cpp}` (457) | Per-channel DSP, bounded ring per tap, pause-aware add | Take the structure. Remove the `FmodSourceOcclusion`/`PushSourceRenderer` calls. Keep the per-channel ring, dry fallback, and max-taps cap. |
| `audio/FmodSourceTap.{hpp,cpp}` (131/894) | playSound/3D hooks, classification, channel registry | Take the structure. Keep SPP's `classify::` rules (the 0x08/0x10 bits are still unverified). Drop the occlusion adoption path. |
| `audio/FmodLookup.hpp` (460) | RTLD_NOLOAD module and symbol lookup | Take. It resolves the same `libfmod.so` as our `FmodTap::findLibrary`. |
| `audio/PushSourceRenderer.{hpp,cpp}` | Per-source wet renderer, one OpenAL source per tap | **Rewrite.** Its header includes `spr/AcousticEvaluator.hpp`. Move our `WetRenderer` to this shape, and feed it SPP's `EaxReverbParameters` from `eaxReverbParameters()`. |
| `audio/OpenAlSoftEfx.{hpp,cpp}` (214/1028) | Device, context, EFX slots, sends, echo | **Map, don't copy.** Our `OpenAlEfxAdapter` already owns these. Replace `applySource(spr::AcousticResult)` with `applyReverb`/`applyEcho`/`applyLowPass`. |
| `audio/FmodMasterEfxBridge.{hpp,cpp}` (95/1206) | Master DSP + wet return, `publishAcoustics(spr::AcousticResult)` | **Rewrite** its input to SPP's `EaxReverbParameters` and `EfxGraphState`. Its 500 ms UI-sound mute is SPZR's behaviour, not SPP's, so it is not carried over. |
| `audio/FmodSourceOcclusion.{hpp,cpp}` (113/1757) | SPZR occlusion and Doppler targets | **Do not take.** It is SPZR's acoustic model (71 `spr::`/`spzr::` references). SPP's own occlusion and Doppler stay. |
| `audio/OpenAlEchoEligibility.hpp` (89) | Echo eligibility rule | Read it and compare with SPP's echo rule before taking it. |
| `bedrock/InlineHook.hpp` (SPZR) | Hook helper | Do not take. SPP already uses `pl/memory/Hook.hpp` through LeviLauncher's preloader. |
| `spzr/Log.hpp` | Logging | Do not take. Use SPP's logger. |

## Dependency closure (why this is a rewrite, not a copy)

- `FmodChannelTap.cpp` → `FmodSourceTap.hpp`, `PushSourceRenderer.hpp`, `FmodLookup.hpp`, `spzr/Log.hpp`
- `FmodSourceTap.cpp` → `FmodSourceOcclusion.hpp` (acoustic), `OpenAlEchoEligibility.hpp`, `bedrock/InlineHook.hpp`
- `PushSourceRenderer.hpp` → `spr/AcousticEvaluator.hpp` (acoustic)
- `FmodMasterEfxBridge.cpp` → `spr::AcousticResult` (21 references)
- `OpenAlSoftEfx` → `spr::SoundPhysicsConfig`, `spr::AcousticResult`, `spr::EnvironmentProbe`, `spr::AirAbsorption`

So the SPZR file cannot be compiled as-is. Each acoustic input has to be cut and
replaced by SPP's own data, one file at a time, with a host test per cut.

## Order of work

1. `FmodDspAbi` and `FmodLookup` (take as is, with the SPZR notice). Compare the
   ABI asserts with our `FmodDspProbe` description.
2. `FmodChannelTap` (structure), with the occlusion calls removed. Host test with the
   fake FMOD: attach, dry fallback when the ring is full, pause-aware add, cap.
3. `FmodSourceTap` (structure) with SPP `classify::`. Host test for UI exclusion.
4. Per-source wet renderer, fed by SPP `EaxReverbParameters` through
   `OpenAlEfxAdapter` (not `spr::AcousticResult`). Host test with the null backend.
5. Master bridge rewrite, if still needed after step 4.
6. Device run (EFX variant): dry audio normal, UI sounds dry, wet audible, clean detach.

## Not in this plan

- SPZR's acoustic model (`spr::`, `FmodSourceOcclusion` targets, `AcousticEvaluator`).
  SPZR is a structure reference only.
- The 500 ms master mute that SPZR applies after UI sounds.
