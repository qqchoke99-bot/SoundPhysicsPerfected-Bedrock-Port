# Selective SPZR OpenAL × FMOD reuse audit

Audit inputs: supplied `SPZR-EFX-0.2.0.0-mc26.70-experimental-source.zip` and supplied SPP Java source.

## Decision

SPP owns the acoustic model, all ray logic, sound classification, weighting, muffle targets, Doppler math, and SPP configuration. The existing SPZR audio connection may be reused selectively as a transport/rendering layer. SPP Core must not include SPZR acoustic headers or call SPZR acoustic controllers.

## Candidate components

| SPZR component | What it currently does | SPP integration decision |
|---|---|---|
| `FmodMasterEfxBridge` | FMOD master DSP boundary plus OpenAL Soft loopback wet-return worker; room reverb/echo | Candidate for environment/master wet path. Its public API takes SPZR acoustic result/room-shape inputs, so an explicit SPP-owned mapping layer is required. |
| `OpenAlSoftEfx` | Owns OpenAL Soft device/context, EFX effects/slots, filters, sends, echo and reverb configuration | Candidate for OpenAL EFX resource management if SPP needs a direct OpenAL path. Do not import its SPZR room voicing as SPP tuning. |
| `FmodSourceOcclusion` | Per-channel SPZR occlusion and Doppler processing | Do not use its acoustic calculations. Potentially reuse low-level DSP/channel attachment mechanics only after extracting or wrapping them behind SPP parameter callbacks. |
| `FmodSourceTap` | Observes FMOD source/listener/channel data and 3D kinematics | Candidate for source/listener telemetry if exact target ABI is verified. |
| `FmodChannelTap` | Copies per-channel audio into a bounded ring for a worker renderer | Candidate only if per-source wet rendering is needed; validate channel lifecycle and real-time safety. |

## Key incompatibilities found

1. `FmodMasterEfxBridge::publishAcoustics` accepts `spr::AcousticResult`, which belongs to SPZR's acoustic model. SPP must not manufacture this structure just to call the bridge.
2. `publishRoomShape` exposes only a subset of SPP's EAX controls (decay, density, HF gain, optional mode/material shaping). It is not a complete EAX parameter transport.
3. Master-bus processing cannot preserve per-source SPP muffle and per-source reverb distinctions by itself. A per-channel path or source-specific filter mapping is needed.
4. `FmodSourceOcclusion` currently computes SPZR occlusion/Doppler targets. Calling it as-is would violate SPP parity. Only its low-level channel/DSP attachment infrastructure may be reused after separating the target-setting API.
5. OpenAL Soft EFX and FMOD DSP have different parameter models. SPP EAX values need a documented mapping, and unsupported values must be reported rather than silently discarded.
6. Mixer callbacks must remain real-time safe: no allocation, blocking locks, logging, or world queries. World/acoustic work belongs on the game/update side and is published through bounded snapshots/queues.

## SPP-owned boundary implemented in this milestone

`ExternalAudioBridgeV1` is a narrow callback table in `include/spp/runtime/ExternalAudioBridge.hpp`. It allows a platform adapter to bind a backend without exposing FMOD/OpenAL or SPZR types to SPP Core. The adapter validates ABI version and source validity and fails closed if a required callback is absent.

This milestone does not yet bind real SPZR functions. It proves the SPP-owned seam with mock backend tests. A later platform integration will provide concrete callbacks after verifying the exact FMOD ABI and mapping each SPP parameter.

## Licensing

The inspected SPZR audio files declare `GPL-3.0-only AND MIT`. The SPZR `src/LICENSE` says both licenses apply conjunctively to SPZR-original contributions in those files. Any copied or adapted implementation must retain required notices and comply with both licenses. No SPZR implementation source is copied into this SPP repository in the current milestone. SPP source retains its separate MIT attribution.

## EFX coverage added in the next bridge milestone

The SPP source itself creates and configures **EAX Reverb** effects and **Low-pass** filters (direct muffle and reverb-send filtering). The inspected SPZR OpenAL Soft EFX backend additionally creates a dedicated **Echo** effect. The SPP-owned backend contract now explicitly carries all three effect families and auxiliary-send routing:

- `EaxReverb`: full SPP `EaxReverbParameters` payload (including decay, HF/LF ratios, early/late reflections, air absorption, echo/modulation fields and references).
- `Echo`: delay, left/right delay, damping, feedback and spread, matching OpenAL Soft `AL_EFFECT_ECHO` controls.
- `LowPassFilter`: gain and gainHF, matching OpenAL Soft `AL_FILTER_LOWPASS` controls.
- `EfxSendState`: effect-to-send routing and send gain, including the six-send layout used by the inspected OpenAL Soft implementation. Runtime must query actual device capacity and disable unsupported routes rather than assume six sends are available.

This is the full EFX set currently used by the supplied SPP source plus the additional Echo effect in SPZR's reusable bridge. It is **not** a claim to implement every optional OpenAL EFX extension (chorus, distortion, flanger, frequency shifter, etc.); neither supplied project uses those effects in the inspected audio path.

### FMOD translation policy

- EAX Reverb: preserve exact EAX parameter processing in OpenAL Soft and return wet PCM through a verified FMOD bridge. FMOD's built-in reverb is only an explicitly marked approximation because its parameter model is not identical to EAX.
- Echo: use OpenAL Soft EFX Echo in the same wet path; an FMOD Echo DSP is a fallback only after measured parameter mapping.
- Low-pass: use OpenAL Soft's gain/gainHF filter for exact EFX semantics. A native FMOD Lowpass DSP is not assumed equivalent; per-source routing and frequency-response tests are required.
- All effect updates must be applied outside the real-time mixer callback. Mixer callbacks may only perform bounded, preallocated PCM transfer and must retain a deterministic dry fallback.

### Runtime evidence and limits

The SPZR `BEDROCK_26_62_RE.md` report records the Minecraft 1.26.62 `libfmod.so` as byte-identical to its audited 1.26.52 binary (Build ID `4b8a6d0f35523701689a1db408d649a9`). This supports using that binary's symbol/ABI research as a candidate for 1.26.62.1, but does not prove the custom DSP callback route is audible or lifecycle-safe on 1.26.62.1. A target-device pass-through probe and exact block-alignment test remain mandatory.
