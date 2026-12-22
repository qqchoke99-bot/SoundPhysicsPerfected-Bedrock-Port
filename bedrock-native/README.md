# Sound Physics Perfected — Bedrock Native Edition

A LeviLauncher native mod port of **Sound Physics Perfected (SPP)** for
Minecraft Bedrock **1.26.62.1** on Android `arm64-v8a`.

## Layout

```
bedrock-native/
├── spp-core/      # Platform-independent SPP algorithm core (ChatGPT-authored
│                  # port of the Java mod, host-tested). See spp-core/README.md.
└── android/       # LeviLauncher mod: entrypoint, config, runtime adapters,
                   # manifest, packaging. Builds libspp_bedrock.so + .levipack.
```

The Java mod at the repository root is unchanged and remains the behavioural
specification for the port.

## What 0.1.0 does

- Hooks `ClientInstance::update(bool, bool)` (primary vtable slot 24) after a
  strict gate: RTTI vtable resolution cross-checked against the byte
  signature, plus the exact-build RVA check (`0x09b7b338`) and version parsed
  from the mapped library path. Anything else → the mod stays inactive and
  logs why (fail open).
- Observes FMOD 3D sources through the exported wrappers in `libfmod.so`
  (`playSound`, `set3DAttributes`, `set3DListenerAttributes`) — no game
  signatures needed for the audio side.
- Runs SPP's listener-origin ray tracer (Fibonacci fan, bouncing rays,
  green/blue/red passes, permeation, weighted averaging, Doppler) against a
  `WorldQuery` backed by the game's own `BlockSource::isSolidBlockingBlock`.
- Applies the SPP playback solution per source as FMOD gain + pitch, so
  occlusion (including permeation muffling as volume) and Doppler are audible.
- Settings via the preloader typed config (`config/config.json`) and the
  LeviLauncher Mod Menu (rays, range, volume, permeation, Doppler, reverb
  toggle, blacklists).

## Known limitations (0.1.0)

- **Reverb / low-pass DSP output is not wired yet.** SPP's EAX parameters are
  computed by the core, but the FMOD custom-DSP route (needed for per-source
  wet reverb and true muffle filtering) is the next milestone. The `reverb`
  toggle currently gates telemetry only.
- **No reflected repositioning yet.** SPP moves the audible source to the
  weighted reflected direction; 0.1.0 keeps the game's 3D position and only
  adjusts gain/pitch.
- **Partial blocks are full cubes.** The world adapter tests
  `isSolidBlockingBlock` per voxel, so slabs/stairs/fences occlude as full
  blocks. True collision-shape raycasts need the `getBlock` + shape mapping.
- **Block materials are defaults.** Explosion resistance / vibration tags are
  not yet mapped from `Block*`, so permeation uses the balanced default.
- **Single exact build.** Only 1.26.62.1 (`RVA 0x09b7b338`) is enabled; the
  gate refuses everything else.

## Build

Host core tests (no NDK needed):

```sh
g++ -std=c++20 -I bedrock-native/spp-core/include \
  bedrock-native/spp-core/src/acoustics/*.cpp \
  bedrock-native/spp-core/src/runtime/*.cpp \
  bedrock-native/spp-core/tests/spp_core_tests.cpp -o /tmp/spp_core_tests
/tmp/spp_core_tests
```

Android `.levipack` (needs Android NDK 28.2.13676358, CMake 3.22+, Ninja):

```sh
export ANDROID_NDK_HOME=/path/to/ndk
./bedrock-native/android/scripts/package.sh arm64-v8a
# → bedrock-native/android/build-arm64-v8a/spp_bedrock-0.1.0-arm64-v8a.levipack
```

CI (`.github/workflows/build-bedrock.yml`) runs the host tests and builds the
`.levipack` on every push touching `bedrock-native/`.

## Install & test

1. Import the `.levipack` in LeviLauncher's mod manager and enable
   **Sound Physics Perfected — Bedrock**.
2. Launch Minecraft **1.26.62.1** through LeviLauncher.
3. Check logcat for the SPP banner and watcher lines:

```sh
adb logcat -s "Sound Physics Perfected — Bedrock:*" Preloader:*
```

Expected: `Loading ...`, `Watcher: ... mapped, settling`,
`ClientInstance::update hook installed at RVA 0x9b7b338`,
`FMOD tap installed`. If the gate rejects the build, the log names the RVA
it found — that means the game build differs from 1.26.62.1.

## Method

Built following the BedrockTools skill workflow (feature → game function →
locate → verify → hook → build) and the LeviLauncher Android mod template
(manifest, `PL_REGISTER_MOD` lifecycle, typed config, `.levipack` packaging).
Key safety rules applied: poll-then-settle attach (never hook the loader),
every hook target proven inside the game image, detours call the original
first and never throw, fail open everywhere.
