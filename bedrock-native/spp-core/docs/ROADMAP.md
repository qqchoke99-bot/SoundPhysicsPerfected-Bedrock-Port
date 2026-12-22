# Port roadmap

## Phase 0 — clean source separation (done)
- SPP is the only product source.
- SPZR is kept outside the source tree and used only as tooling/reference.
- SPP source inventory, licence notice, settings defaults and feature-parity ledger are recorded.

## Phase 1 — SPP algorithm core (in progress)
- Listener-origin ray directions and reflection.
- Green/direct, blue/reverb and red/permeation ray passes.
- Weighted averaging and playback solution.
- Doppler and EAX reverb parameter calculation.
- Tickable/permeated wrapper lifecycle, position/volume/muffle smoothing, and wrapper gain compensation.
- Sound capture policy, case-insensitive blacklists, proc-range and max-sound checks.
- Legacy reverb 1.4/1.0 formula ports and the direct low-pass muffle formula.
- Host tests for deterministic math, trace semantics and wrapper lifecycle.
- Remaining: differential Java-vs-C++ fixtures and final review of every branch/edge case.

## Phase 2 — exact Bedrock 1.26.62.1 world adapter
- Listener eye/player bounds and source-instance capture.
- Real collider raycast and collision-shape bounds.
- Block material, vibration-dampening tag and explosion-resistance mapping.
- Differential test fixtures for partial blocks, doors, trapdoors, glass, fluids and barriers.

## Phase 3 — FMOD audio backend
- Sound/source interception and stable source identity.
- Gain, pitch, direct low-pass, wet reverb send and source lifecycle.
- EAX-to-FMOD DSP mapping, or custom DSP if stock FMOD effects do not expose required controls.
- Cleanup across sound stop, pause, world unload, device/context loss and process shutdown.

## Phase 4 — settings and SPP completeness
- Persist all 72 SPP config settings, build the settings UI, and wire debug chat/action-bar telemetry.
- Connect already-ported tickable and permeated lifecycle logic to Bedrock sound objects.
- Complete stop/stop-all cleanup and source identity maps.
- Simple Voice Chat compatibility decision (likely platform-specific; do not silently omit it).

## Phase 5 — Android native delivery
- NDK arm64-v8a build.
- Exact-version runtime gate and PreLoader registration.
- `.levipack` packaging, ELF and manifest validation.
- Device tests on Minecraft 1.26.62.1 / LeviLauncher.

## Phase 6 — 1:1 parity sign-off
- Java-vs-C++ differential tests using identical scene fixtures.
- Reverb/occlusion/Doppler listening tests in repeatable rooms and outdoor spaces.
- Performance profiling at the default 200 rays and upper supported configuration.
- No feature marked complete until the runtime integration and test condition in `SPP-FEATURE-PARITY.md` has passed.

## Milestone: EFX contract expansion

- [x] Add SPP-owned EAX Reverb, Echo and Low-pass effect data contracts.
- [x] Add auxiliary-send routing contract.
- [x] Expand the external bridge ABI to v2 and fail closed on incompatible ABI versions.
- [x] Add mock bridge coverage for all exposed effect families.
- [ ] Implement concrete OpenAL Soft EFX resource adapter.
- [ ] Implement FMOD wet-PCM route with exact frame alignment and dry fallback.
- [ ] Validate DSP create/attach/detach and effect audibility on Minecraft 1.26.62.1 device.
