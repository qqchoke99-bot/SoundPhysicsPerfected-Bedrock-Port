# SPZR full port: plan and status

## Decisions (user, 2026-12-22)

- Scope: "Full acoustic port now since the SPZR is already working." This supersedes the structure-only scope in `SPZR-TRANSPORT-PORT.md` for the audio layer.
- Licence: the user confirmed GPL-3.0 is acceptable for the SPZR code vendored here. The repo is MIT. Any distributed binary that contains the vendored files is GPL-3.0 as a whole.

## Source facts that constrain the port

- SPZR's own handoff (`HANDOFF-AND-ROADMAP.md`, 26.70 section) says the build is "not verified in-game". It also says "a successful build or host test does not prove device behavior". The "already working" premise does not match the handoff. Device evidence is needed before the port is called working.
- SPZR's game-memory hooks are version-specific. `bedrock/SignatureResolver`, `InlineHook`, and `BedrockBlockWorld` use RVAs for Bedrock 26.62 (SHA-verified) and 26.70 (four observed RVAs, not a hash check). SPP's device build is not yet confirmed against either binary.
- SPZR targets FMOD 2.03.15 (per its handoff). Device logs show `libfmod.so` 26.62 exports. The DSP ABI offsets agree (read 72, parameters 104, userData 184, size 216). `pluginsdkversion` is still unverified.
- SPZR's vendored OpenAL differs from upstream 1.25.2 in 235 files. SPP's static OpenAL build is upstream 1.25.2. Both must be reconciled before the device build.

## Vendored tree (slice 1 and 2)

`bedrock-native/spzr-port/` now holds the whole SPZR 26.70 `src/`, `include/`, `tests/`, `newer-support/`, and `vendor/openal-soft-full/` (see `PROVENANCE.md`). 607 files are checked by `MANIFEST.sha256` in CI. Root `CMakeLists.txt` builds the host test suite.

## Host test results (slice 2)

| Build | Result | Notes |
|---|---|---|
| Plain RelWithDebInfo, vendored OpenAL Soft (SPZR's patched tree) | 87 of 87 pass | CI step `Build and run the SPZR host test suite`. |
| ASan + UBSan, same tree | 71 of 87 pass, 16 fail | See below. |

Earlier I used upstream OpenAL Soft 1.25.2. It caps `AL_EAXREVERB_MAX_DECAY_TIME` at 20 s. SPZR's vendored tree uses 30 s. Only the vendored tree matches SPZR, so the port uses it.

ASan/UBSan failures, grouped by cause:

- `newer_support_2660_test`: a real global-buffer-overflow in the test's unbounded `readWord` lambda. It reads 4 bytes past the end of a 56-byte decoy array. This is a bug in the test. Production memory reads are not affected. Left as-is because the vendored tree must stay byte-identical. Fix in a patch file in a later slice.
- `fmod_lookup_test`, `fmod_openal_efx_bridge_test`, `streaming_disc_toggle_test` ("master EFX bridge attached" and the DSP process checks), `acoustic_balance`, `efx_gate_lifecycle_integration_test`, `per_source_render_test` (wet/hrtf modes), `efx_reverb_audible_test_menugate`: the FMOD bridge does not attach under ASan. The in-memory ELF symbol resolver in `FmodLookup.hpp` returns a different address for libc symbols (`resolved == dlsym(RTLD_DEFAULT, "malloc")` fails). Likely ASan's interposition of symbols. Not yet proven, and it is the audio path, so it needs a follow-up.
- Timing-budget and geometry assertions (`directional_room_controller_test`, `spp_stage1_test`, `sound_visualization_test`): pass in the plain build. Treated as sanitizer-sensitive.

CI runs the plain build. The sanitizer lane is not yet in CI.

## Remaining slices

| Slice | Content | Gate |
|---|---|---|
| 2 | Host tests. Done: whole SPZR suite (87 tests) builds and passes in the plain build. ASan lane has known failures (above). | Plain suite in CI (done). ASan lane: triage in slice 3. |
| 3 | Runtime integration. Replace SPP's `FmodDspProbe`, `ChannelWetPath`, `ChannelWetWorker`, `WetRenderer`, and `PcmBridge` with SPZR's `FmodChannelTap`, `FmodSourceTap`, `PushSourceRenderer`, and `OpenAlSoftEfx`. Decide which SPP modules are retired. | Host tests plus device logs for both sides. |
| 4 | World inputs: `bedrock/` (`BedrockBlockWorld`, `SignatureResolver`, `InlineHook`, `BedrockRuntime`). Bind only to the exact game build the device runs. Fail closed otherwise. | Device build ID recorded. Negative test for a wrong binary. |
| 5 | Settings and presentation: `launcher/`, `diag/`, `FeatureState`. Reconcile with SPP's `pl::config` schema. | Config round trip on device. |
| 6 | Java bridge (`tools/java-bridge`, `include/spr/Java*`). SPZR's handoff marks this unfinished. | Not started. Needs a separate design. |

## Open decisions before slice 3

- Acoustic source of truth: SPZR's `spr::` model or SPP's `spp-core` (`RoomReverb`, `ListenerRayTracer`). A full port means `spr` drives and `spp-core` output is retired on the audio path. Confirm before slice 3.
- Device game build: confirm the exact Bedrock version and library hash on the test device (needed for slice 4).
- Echo policy: SPZR's `OpenAlEchoEligibility` gates echo on a known screen, HUD, enclosed space, and no UI sound within 600 ms. This is SPZR product policy and is adopted as-is in the port unless the user says otherwise.

## Target (user, 2026-12-28)

- Minecraft Bedrock **1.26.62.1** on arm64. SPZR's **Newer Support** edition is the 26.62 path (`SPZR_NEWER_SUPPORT=ON`, `SPZR_TARGET_2670=OFF`). Its 26.62 bindings (`kRequestLeaveGameDecoy2662`, `copyBlockShape2662`) apply. The 26.70 path is not the target.

## Device fix in progress (2026-12-28)

- Device logcat (screenshot 20261223_123315): `Channel wet path: requested=false started=false` and `FMOD wet path: running=0 ticks=0`. The EFX build was installed, but a persisted config value turned the wet path off.
- Fix: the EFX build always requests the wet path. The persisted `efxChannelWetPath` is no longer read in `SppBedrockMod::enable()`. The log line says `(forced in EFX build)`.
- Tombstone `..._1.7.3__org.levimc.launcher.native.xcrash.txt` (22 Dec 18:21) is a SIGSEGV in `pl::modmenu::registerModule`. It predates the preloader pin `cc08b40`, which is the fix recorded in `CMakeLists.txt`.
