# SPZR tooling boundary

SPZR is a reference/toolbox only. It is not the implementation being ported and is not part of the SPP algorithm pipeline.

## Allowed SPZR reference use

- LeviLauncher `preload-native` package/manifest shape and ELF packaging checks.
- Android NDK `arm64-v8a` build configuration patterns.
- Runtime-version identification and the audited Bedrock `ClientInstance::update` target information for 1.26.62.1.
- Preloader hook ABI and safe module-loading concepts, subject to independent re-verification.
- FMOD library discovery and runtime diagnostics as an integration reference.
- Test/CI workflow design and device-validation checklist structure.

## Not reused as the SPP implementation

- SPZR ray direction generation, environment probes, source-origin reflection paths, room controllers, room modes, occlusion, diffraction, or other acoustic models.
- SPZR FMOD DSP processing algorithms or its effect tuning as a substitute for SPP EAX parameters.
- SPZR user-facing feature set or branding.

This project currently contains no vendored SPZR source files. The target RVA below is recorded as an integration lead from the supplied SPZR 1.26.62.1 audit; it must be rechecked against the exact runtime library installed by LeviLauncher before enabling any hook.

## Selective audio bridge reuse (approved integration direction)

The user has explicitly approved selective reuse of the supplied SPZR OpenAL × FMOD
connection code where necessary. This does not make SPZR the SPP architecture or
acoustic engine. The SPP Core talks only through `ExternalAudioBridgeV1` and the
`AudioBackend` contract; a separately compiled Android adapter may bind those calls
to the existing SPZR audio bridge.

Audited candidate responsibilities in the supplied SPZR source:

- `FmodMasterEfxBridge`: master-bus wet EFX bridge (room reverb/echo path).
- `OpenAlSoftEfx`: OpenAL Soft EFX device/context and effect-slot management.
- `FmodSourceOcclusion`: per-channel FMOD source processing; its current semantics
  are SPZR occlusion/Doppler and must not replace SPP's own per-source calculations.
- `FmodSourceTap` / `FmodChannelTap`: FMOD channel observation/tapping; use only if
  the Bedrock runtime needs this route and the ABI is independently verified.

Important compatibility boundary: `FmodMasterEfxBridge` accepts SPZR acoustic data
and room-shape values, not SPP's complete EAX parameter object. It therefore cannot
be called as a drop-in implementation of `AudioBackend::applyReverb`. The platform
adapter must explicitly map only the controls supported by the bridge, or add a
small SPP-owned OpenAL EFX path for the remaining SPP controls. No silent parameter
loss or claim of 1:1 parity is permitted.

License audit: the inspected SPZR audio files declare
`SPDX-License-Identifier: GPL-3.0-only AND MIT`; SPZR's `src/LICENSE` explains that
both licenses apply conjunctively to those original contributions. Any actual source
reuse must preserve the corresponding notices and satisfy both terms. The current
SPP Core adapter does not copy SPZR implementation files.
