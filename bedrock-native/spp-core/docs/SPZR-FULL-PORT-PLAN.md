# SPZR full port: plan and status

## Decisions (user, 2026-12-22)

- Scope: "Full acoustic port now since the SPZR is already working." This supersedes the structure-only scope in `SPZR-TRANSPORT-PORT.md` for the audio layer.
- Licence: the user confirmed GPL-3.0 is acceptable for the SPZR code vendored here. The repo is MIT. Any distributed binary that contains the vendored files is GPL-3.0 as a whole.

## Source facts that constrain the port

- SPZR's own handoff (`HANDOFF-AND-ROADMAP.md`, 26.70 section) says the build is "not verified in-game". It also says "a successful build or host test does not prove device behavior". The "already working" premise does not match the handoff. Device evidence is needed before the port is called working.
- SPZR's game-memory hooks are version-specific. `bedrock/SignatureResolver`, `InlineHook`, and `BedrockBlockWorld` use RVAs for Bedrock 26.62 (SHA-verified) and 26.70 (four observed RVAs, not a hash check). SPP's device build is not yet confirmed against either binary.
- SPZR targets FMOD 2.03.15 (per its handoff). Device logs show `libfmod.so` 26.62 exports. The DSP ABI offsets agree (read 72, parameters 104, userData 184, size 216). `pluginsdkversion` is still unverified.
- SPZR's vendored OpenAL differs from upstream 1.25.2 in 235 files. SPP's static OpenAL build is upstream 1.25.2. Both must be reconciled before the device build.

## Closure vendored (slice 1, done)

`bedrock-native/spzr-port/` holds 36 files: the 33 that the audio translation units reach by `#include`, plus `host_shim/` (the SPZR host logger stand-in), `vendor/fmt` (header-only fmt 11.2.0), and `vendor/openal/include` (SPZR's OpenAL headers).

- Files are byte-identical to the SPZR 26.70 tree. `MANIFEST.sha256` lists all 60 files. CI checks it.
- `tools/closure.py` regenerates the closure from the SPZR tree.
- Seven translation units pass `-fsyntax-only` on the host with SPZR's test defines (`SPZR_HOST_TEST`, `AL_LIBTYPE_STATIC`, `AL_ALEXT_PROTOTYPES`, `FMT_HEADER_ONLY`). CI runs this check.
- Not yet compiled into the mod. Not yet run.

## Remaining slices

| Slice | Content | Gate |
|---|---|---|
| 2 | Port SPZR's host tests for the closure (a subset of the 79 test files, count not yet measured, plus `fake_fmod_runtime.cpp` and `spzr_test_support`). | Host tests pass under ASan/UBSan in CI. |
| 3 | Runtime integration. Replace SPP's `FmodDspProbe`, `ChannelWetPath`, `ChannelWetWorker`, `WetRenderer`, and `PcmBridge` with SPZR's `FmodChannelTap`, `FmodSourceTap`, `PushSourceRenderer`, and `OpenAlSoftEfx`. Decide which SPP modules are retired. | Host tests plus device logs for both sides. |
| 4 | World inputs: `bedrock/` (`BedrockBlockWorld`, `SignatureResolver`, `InlineHook`, `BedrockRuntime`). Bind only to the exact game build the device runs. Fail closed otherwise. | Device build ID recorded. Negative test for a wrong binary. |
| 5 | Settings and presentation: `launcher/`, `diag/`, `FeatureState`. Reconcile with SPP's `pl::config` schema. | Config round trip on device. |
| 6 | Java bridge (`tools/java-bridge`, `include/spr/Java*`). SPZR's handoff marks this unfinished. | Not started. Needs a separate design. |

## Open decisions before slice 3

- Acoustic source of truth: SPZR's `spr::` model or SPP's `spp-core` (`RoomReverb`, `ListenerRayTracer`). A full port means `spr` drives and `spp-core` output is retired on the audio path. Confirm before slice 3.
- Device game build: confirm the exact Bedrock version and library hash on the test device (needed for slice 4).
- Echo policy: SPZR's `OpenAlEchoEligibility` gates echo on a known screen, HUD, enclosed space, and no UI sound within 600 ms. This is SPZR product policy and is adopted as-is in the port unless the user says otherwise.
