# Sound Physics Perfected — Bedrock Native Edition

**Target:** Minecraft Bedrock `1.26.62.1` · Android `arm64-v8a` · LeviLauncher Native Mod

This repository is a new, independent native reimplementation/port of **Sound Physics Perfected (SPP)**. SPP is the product being ported. Sound Physics Zero Remastered (SPZR) is not the product and is not the acoustic implementation being ported. Its existing OpenAL × FMOD connection may be selectively reused where technically necessary, behind an SPP-owned backend interface; SPZR acoustic algorithms and controllers must not become the SPP core.

## Porting rules

1. SPP's Java source is the behavioural specification. Preserve its algorithms, defaults, settings, sound lifecycle, and edge-case behaviour unless a Bedrock/FMOD incompatibility requires a documented adapter.
2. The listener-origin ray architecture is mandatory: the ray fan originates at the **player eye/listener**, not at each sound emitter.
3. Do not substitute SPZR's source-origin reflection, room-probe, or occlusion algorithms for SPP algorithms.
4. Do not claim 1:1 parity from a successful compile. Parity requires source-to-port differential tests and live in-game listening/telemetry on the exact target version.
5. Fail closed on any Minecraft version other than `1.26.62.1`.

## Meaning of 1:1

The goal is 1:1 **feature and algorithm parity** with the supplied SPP source. Bit-identical audio is not a realistic guarantee because SPP's original output path uses OpenAL EFX/EAX Reverb while Bedrock uses FMOD on this target. The FMOD backend must therefore implement a documented parameter mapping or a custom DSP equivalent and must be A/B validated. Platform integrations that do not exist in Bedrock (for example the original Simple Voice Chat plugin API) will be recorded as platform-specific compatibility work, not silently marked complete.

## Current state

This is the new, independent project foundation. The first implementation milestone contains SPP-derived ray/acoustic math, room and EAX parameter calculation, sound-capture policy, tickable/permeated lifecycle logic, Doppler handling, legacy reverb formulas, and host-testable core tests. The Bedrock world adapter, FMOD backend, LeviLauncher entrypoint, Android `.so`, `.levipack`, and device validation remain separate gates and are not claimed complete.

## Build host core

```sh
cmake -S . -B build -DSPP_BUILD_TESTS=ON
cmake --build build --parallel
ctest --test-dir build --output-on-failure
```

The SPP-owned `ExternalAudioBridgeV1` boundary is implemented and host-tested. It is not yet bound to the real SPZR FMOD/OpenAL bridge; see `docs/AUDIO-BACKEND-REUSE-AUDIT.md` for the audited candidates, API mismatches, and license conditions. No SPZR implementation source is currently vendored in this repository.


### EFX backend update
The SPP-owned backend boundary now exposes the three EFX families present across the supplied SPP and SPZR audio paths: EAX Reverb, Echo, and Low-pass filtering, plus auxiliary-send routing. This does not claim support for unused optional EFX types. See `docs/AUDIO-BACKEND-REUSE-AUDIT.md` for exact FMOD/OpenAL translation limits and runtime validation requirements.
