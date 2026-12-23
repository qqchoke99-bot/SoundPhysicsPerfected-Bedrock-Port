# SPP-owned OpenAL Soft EFX adapter

Status: **host-tested, plus an opt-in device probe.** The adapter and a host-verified
PCM transport core exist. The shipped mod does not include either. The EFX
variant (`SPP_ENABLE_OPENAL_EFX=ON`, CI artifact `spp-bedrock-0.1.0-android-arm64-efx`)
links OpenAL Soft 1.25.2 statically into `libspp_bedrock.so` and includes a device
probe. The levipack stays a single shared library. Nothing audible changes on device. The FMOD DSP pass-through probe (see below) is built into the EFX variant only. It runs a pass-through DSP and does not feed OpenAL. Do not describe this as EFX parity or as working occlusion
or reverb until the transport is built and verified on device.

## Where it lives

- `bedrock-native/android/src/audio/OpenAlEfxAdapter.hpp` / `.cpp`: the adapter.
  It implements SPP core's `ExternalAudioBridgeV1` table (ABI v2) using only the
  public OpenAL / ALC / EFX API. It contains no SPZR code and no FMOD headers.
  SPP core never includes it.
- `bedrock-native/android/tests/OpenAlEfxAdapterTest.cpp`: host test against a
  real OpenAL Soft library, using the null backend (`ALSOFT_DRIVERS=null`). It
  runs in the `host-tests` CI job against `libopenal-dev`.
- `bedrock-native/android/src/audio/PcmBridge.hpp` / `.cpp`: pure C++ transport
  core, with no OpenAL or FMOD. `SpscBlockRing` is a bounded single-producer
  single-consumer block ring. It drops and counts when full. `BlockAligner`
  runs on the mixer thread. It never allocates, locks, or logs.
- `bedrock-native/android/src/audio/WetRenderer.hpp` / `.cpp`: renders one
  source's dry blocks through the adapter's EFX chain on an
  `ALC_SOFT_loopback` device, and returns the processed samples. `pump()` is the
  worker loop. It runs on a worker thread, never on the mixer thread.
- `bedrock-native/android/src/audio/OpenAlProbe.cpp`: compiled into the mod in the
  EFX variant only. The mod calls it at load. It runs the renderer passthrough on a
  loopback device and reports the OpenAL version it found. It does not touch FMOD.
  It runs in-process, so a crash inside OpenAL would take the game down.
- EFX variant package: one shared library, `spp_bedrock/libspp_bedrock.so`, with
  OpenAL Soft linked statically. LeviLauncher accepts one `.so` per levipack, and
  `scripts/check_levipack.sh` enforces that in CI for both variants. The EFX link
  uses `--exclude-libs,ALL`, so OpenAL's symbols are not exported from the mod.
- `bedrock-native/android/tests/PcmBridgeTest.cpp` and `WetRendererTest.cpp`:
  host tests, run in the same CI job. The bridge test also runs under
  ThreadSanitizer.
- `bedrock-native/android/CMakeLists.txt`: option `SPP_ENABLE_OPENAL_EFX`
  (default OFF). When ON, it fetches OpenAL Soft 1.25.2 as a **static** library,
  builds `spp_efx_adapter`, and links both into the mod. The NDK build of this
  variant passes in CI. The device load is not verified.

## Parameter mapping

| SPP field | OpenAL target | Clamp range source | Notes |
|---|---|---|---|
| `EaxReverbParameters` density … lfReference (20 fields) | `AL_EAXREVERB_*` on the shared reverb effect | `AL_EAXREVERB_MIN/MAX_*` macros | Out-of-range values are clamped and counted in `clampedParams`. |
| `sendFilterGain`, `sendFilterGainHF` | per-source reverb send filter `AL_LOWPASS_GAIN` / `GAINHF` | `AL_LOWPASS_*` | These are EAX send-filter values, not reverb-effect values. |
| `EfxSendState.sendGain` (reverb route) | multiplied into the reverb send filter gain | `[0,1]` | |
| `EchoParameters` delay, lrDelay, damping, feedback, spread | `AL_ECHO_*` on the shared echo effect | `AL_ECHO_MIN/MAX_*` | |
| `EfxSendState.sendGain` (echo route) | echo send filter gain | `[0,1]` | |
| `MuffleFilterParameters` (applyDirectMuffle) | per-source direct filter, multiplied with low-pass | `[0,1]` | Muffle and low-pass are stored separately and multiplied, so neither overwrites the other. |
| `LowPassParameters` (applyLowPass) | per-source direct filter, multiplied with muffle | `[0,1]` | Gated by `directLowPassEnabled`. |
| `SpatialSourceState` | `AL_POSITION`, `AL_GAIN`, `AL_PITCH`, `AL_SOURCE_RELATIVE` | gain clamped to the source's `AL_MAX_GAIN`; pitch must be > 0 | Non-positive or non-finite pitch is rejected, not clamped. |

Routing: reverb goes to `AuxiliarySend0` and echo to `AuxiliarySend1` by
default. A `Direct` route cannot be a send. A route beyond the device's send
count, a route with the wrong effect kind, or two routes on one send index is
rejected and counted. The send count comes from `ALC_MAX_AUXILIARY_SENDS`. It is
not assumed to be six. The host test device reported 2.

## Controls that are not mapped

These EAX properties have no SPP control, so they stay at the OpenAL default.
They are listed in code as `kUnmappedEaxProperties`.

- `AL_EAXREVERB_REFLECTIONS_PAN`
- `AL_EAXREVERB_LATE_REVERB_PAN`
- `AL_EAXREVERB_DECAY_HFLIMIT`

`EfxEffectKind::LowPassFilter` as a send is not supported and is rejected.

## Semantics that differ from a per-source model

1. **Shared reverb and echo slots.** OpenAL effect slots are global, and SPP's
   `applyReverb`/`applyEcho` are called per source. The adapter keeps one reverb
   slot and one echo slot. Each parameter change reloads the slot and is counted
   in `sharedReverbUpdates` / `sharedEchoUpdates`. If sources ask for different
   parameter sets in the same frame, the last one wins. That is a real limit, not
   a per-source reverb.
2. **Single writer for effect values.** Only `applyReverb`, `applyEcho`, and
   `applyLowPass` write effect values. `setEfxRouting` writes routes, route gains,
   and `directLowPassEnabled`. If the graph's `eaxReverb`, `echo`, or
   `directLowPass` payload differs from what is loaded, `setEfxRouting` returns
   false and counts a rejection. It does **not** overwrite. Routes in that call
   are still applied, so a `false` return means partial application. The caller
   must treat it as a failure.
3. **Send auto-gain is off.** Both aux slots set
   `AL_EFFECTSLOT_AUXILIARY_SEND_AUTO = AL_FALSE`. SPP sets send gain explicitly,
   so OpenAL must not add its own distance-based send gain. SPP's modern path
   sets both reverb `gain` and send-filter `sendFilterGain` to the same overall
   gain. The wet level is therefore gain × send gain. That is SPP's EAX-shaped
   intent. It must be checked by ear on device, not assumed correct.
4. **Clamp to 1.** OpenAL filter gains are limited to `[0,1]`. Any SPP value
   above 1 is clamped and counted.

## OpenAL readback limit

OpenAL Soft returns `AL_INVALID_ENUM` when you query `AL_AUXILIARY_SEND_FILTER`
or `AL_DIRECT_FILTER` with `alGetSource*`. Those can be set but not read back.
The host test therefore checks send routing through the adapter's own record
(`reverbSendIndexForTest` / `echoSendIndexForTest`) and asserts that the set
calls raised no AL error. Device-side routing is **not** verified by this test.

## Transport core (host-tested, not wired)

Path: FMOD mixer block → `BlockAligner` → `SpscBlockRing` → worker `pump()` →
`WetRenderer` (OpenAL loopback + EFX chain) → `SpscBlockRing` → `BlockAligner`
→ FMOD output.

- **Latency is fixed at two FMOD blocks.** Output for block N is the processed
  block N-2, or the dry block N-2 when the processed block is not ready. Output
  is never a mix of the two inside one block. The dry fallback has the same
  latency, so it does not shift timing.
- **Why two blocks.** OpenAL stops a source whose queue runs dry during a render,
  and a stopped source produces no effect tail. The renderer therefore keeps one
  block queued ahead. The first render per source primes with silence. Each later
  render returns the previous block. Found by test: without the lead, reverb tails
  were silent.
- **Gaps reset the source.** If a dry block is dropped upstream (ring full), the
  worker sees a sequence gap, resets the source, and primes again. The output
  falls back to dry, and nothing is misaligned.
- **Single active source.** The loopback device mixes every playing source into
  one output, so one source must render at a time. Per-source isolation needs a
  per-source render path and is not built.
- **Verified by host test.** Pass-through keeps level. A direct low-pass
  attenuates 8 kHz on the rendered output. Direct gain 0 silences it. A reverb
  tail appears only when the reverb is routed, and a control with the route off
  is exactly zero after the reverb has decayed. Every wet block carries the tag of
  the block it belongs to. The end-to-end path (aligner, pump, loopback) gives
  exact alignment over 200 blocks.
- **Not verified.** Threaded coverage (wet vs. fallback ratio) depends on
  scheduling, so the threaded test reports it and does not assert it.

## Threading

Every call must come from one control thread. Nothing here may run in an audio
or mixer callback. Effect reloads allocate nothing per call. Source creation
allocates three filters per source.

## Coordinates

`setSpatialState` writes positions as given. The OpenAL listener and source
convention must match what the transport layer provides. That axis mapping is a
transport concern and is not checked by the host test.

## FMOD DSP pass-through probe (EFX variant only)

`src/runtime/FmodDspProbe.{h,cpp}`, compiled only with `SPP_FMOD_DSP_PROBE`
(set alongside `SPP_ENABLE_OPENAL_EFX`).

- The FMOD system pointer is taken from the first successful `playSound` call, so
  the attach happens only after the game plays a sound.
- The watcher thread calls `tick()` once per second. It attaches once: create the
  DSP, get the master channel group, add the DSP at index 0, and confirm that the
  group's DSP count rose by exactly one. A failure at any step releases what was
  created, reports the FMOD result, and is not retried.
- The DSP `read` callback copies input to output unchanged. It counts calls,
  non-silent calls, bad arguments, and peak level. It does not log, allocate,
  lock, or touch OpenAL. Bad arguments zero the output.
- `disable()` and `unload()` call `shutdown()`, which removes and releases the DSP.
  The probe then stays disabled until `enable()` calls `resume()`.
- The status line appears once when an attach finishes, then every 30 seconds:
  `FMOD DSP probe: state=... fmod=... createRc=... addRc=... members=before->after ... reads=... nonSilent=... peak=...`.
- Host tests: `tests/FmodDspProbeTest.cpp` (callback and error paths, ASan clean) and
  `tests/FmodDspProbeLifecycleTest.cpp` (attach, pass-through, detach, re-attach,
  failed create, against `tests/FmodDspFakeFmod.cpp`). The fake checks the probe's
  call order only. It does not prove FMOD's ABI.
- Symbols used: `FMOD_System_{CreateDSP,LockDSP,UnlockDSP,GetMasterChannelGroup,GetVersion}`,
  `FMOD_ChannelGroup_{AddDSP,RemoveDSP,GetNumDSPs}`, `FMOD_DSP_Release`. All are
  exported by the 26.62 `libfmod.so`.
- Unverified on device: the description layout (read 72, paramdesc 104, userdata 184,
  padded to 512 bytes), `pluginsdkversion` 110, and the callback semantics. A wrong
  layout can crash the game. The status line shows how far the attach got. Device
  evidence is the FMOD result codes and a non-zero `reads` count with `nonSilent`
  rising while game audio plays.

## Per-channel DSP pass-through (EFX variant only, not yet device-run)

`src/runtime/FmodDspProbe.{h,cpp}` (`attachChannel`/`detachChannel`) and
`src/runtime/ChannelDspPool.h`. This is the per-channel routing model the user
chose (SPZR's model: one DSP per explicit 3D channel). The master-bus probe above
is not replaced.

- A pool of 32 pass-through DSPs is built once, under the FMOD graph lock, on the
  first attach. Each pooled DSP's create callback writes `slot + 1` into
  `FMOD_DSP_STATE` plugindata (offset 8). The read callback reads it back. A zero
  or out-of-range value counts as `unroutedReads`. Audio is copied unchanged either way.
- `FmodTap`'s `playSound` detour attaches the DSP only to channels it classifies
  as World3D. UI, 2D, and unknown channels never get one. `reapFinished` detaches
  finished channels, outside the registry lock.
- The attach call is `ChannelControl::addDSP(-1, dsp)` on the exported C++
  symbol, with the graph lock held. The detach call is `removeDSP`. A removal that
  fails is counted, and the slot is freed anyway, so the pool cannot leak.
- Off until `setChannelTapEnabled(true)`. The mod turns it on in `enable()` in the
  EFX variant. `shutdown()` turns it off. Channels already attached keep their
  pass-through DSP until they finish. The DSP only copies audio, so this is harmless.
- Removal semantics changed. A slot whose `removeDSP` fails is now kept
  reserved, not reused. The DSP may still be on the old channel, and reusing its
  slot would mix two channels in one bridge slot. Such slots are counted in
  `removeFailed` and are not reclaimed.
- Device evidence to collect: the `FMOD channel DSP:` status line. `creates=32`,
  `attached` rising with 3D sounds, `unrouted=0` (this checks plugindata offset 8),
  `removeFail` near zero, and `reads`/`nonSilent` rising.
- Host tests: `tests/ChannelDspPoolTest.cpp` (pool logic) and the channel section of
  `tests/FmodDspProbeLifecycleTest.cpp` (routing, reuse, failed add, exhaustion,
  shutdown), run against the fake. The fake checks call order, not the ABI.

## Per-channel wet path (EFX variant on by default, shipped build off)

Config key `efxChannelWetPath`. Default `true` in the EFX build and `false` in the
shipped build. Read when the mod is enabled. It was renamed from `channelWetPath`
because a config file written by the earlier build kept the old `false` value.
A file without the new key picks up the build default. `enable()` logs
`Channel wet path: requested=... started=...` every time. Per-channel DSPs are
attached only while the wet path is running. With the switch off, the EFX build
attaches no channel DSPs at all, so its audio path matches the `ff30812` master
probe build, which was reported normal on device.

With the switch on:

- `runtime/FmodDspProbe` calls a lifecycle hook under the FMOD DSP lock. The
  bridge slot is activated before `addDSP` and deactivated before `removeDSP`.
  The routed channel read calls a wet hook, which writes the aligned OpenAL block
  for that slot. Output is that block, or the dry block from two blocks earlier
  when the block is not ready. FMOD dry is therefore replaced on 3D world
  channels (the `openal_full` design). UI, 2D, and unknown channels never get a DSP.
- `runtime/ChannelWetPath` owns the bridge and worker, and applies per trace:
  the shared reverb send (`eaxReverbParameters(trace.reverb)`) and the direct-path
  muffle (`directMuffleFilter(1 - permeation)`) to each channel's OpenAL source.
  Gain and pitch stay on FMOD (`applyGainPitch`), so the OpenAL source is not
  given its own gain.
- Stop removes the hooks first, then stops the worker. Channels still attached
  pass their audio through unchanged.
- Not verified on device: whether FMOD applies its channel volume and 3D pan
  after the DSP. If it does, the output has FMOD's attenuation on top of the
  OpenAL block. The stereo 3D downmix to mono also drops panning in this path.
  Both need listening tests in the EFX build.

## Per-channel wet path, host side



- `src/audio/ChannelBridge.{hpp,cpp}`: one `BlockAligner` (lag 2), a dry ring and a
  wet ring per slot. Stereo 3D voices are downmixed to mono and written to every
  output channel. Counters: `blocks`, `aligned`, `startupSilence`, `passThrough`,
  `shapeMismatch`.
- `src/audio/ChannelWetWorker.{hpp,cpp}`: one thread renders the slots in turn
  through `WetRenderer`. Each tick pauses the previous source before it pumps the
  next, so one source is mixed at a time. `configure()` runs a function on the
  adapter under the worker lock, for effect and send setup.
- Measured OpenAL Soft behaviour. Pausing a voice fades it over about 96 samples
  (2 ms at 48 kHz). The fade lands at the start of the next source's block in the
  same tick. It was reproduced with plain OpenAL (`alSourcePause`, then a loopback
  render) and does not come from the reverb or echo slot. It is wet-only and
  bounded. `ChannelWetWorkerTest` requires the quiet slot to be silent after 128
  samples and its head to stay below the dry level.
- `ChannelWetPathTest` (host, fake FMOD, OpenAL null backend) runs the wiring:
  pass-through before start, attach and activation, wet output with the worker
  ticking (`ticks > 20` under a paced feed), applyFrame clamping, detach,
  stop returning to pass-through, and restart.
- Limit: this is one active source per tick. The per-tick budget is not measured
  for many concurrent 3D sources.

## Not done (blocks on-device use)

1. The FMOD DSP that feeds the transport core. The master and per-channel
   pass-through DSPs above are built. Their device runs must confirm the ABI and
   the plugindata routing before the feed is connected. The transport core is
   host-built and not wired.
2. Android NDK build of the `SPP_ENABLE_OPENAL_EFX` target. Not built in this
   sandbox.
3. The real device send count (`ALC_MAX_AUXILIARY_SENDS`) on Android.
4. On-device listening test for occlusion, reverb level (see item 3 above), and
   echo.
5. Whether OpenAL Soft's Android backend (OpenSL/AAudio) can run alongside FMOD's
   output without contention. Until it is shown, the mod must not open this
   device. The probe uses a loopback device and does not open the output device.
6. The EFX levipack has not been loaded on a device yet. Loading the mod with
   OpenAL linked in is the first real test. The probe output is the evidence.

## Licensing

These files are written against OpenAL Soft's public headers. No SPZR source was
copied, so the SPZR `GPL-3.0-only AND MIT` notice requirement does not apply to
them. OpenAL Soft 1.25.2 is fetched and built as a dependency, not copied. Its
`COPYING` file is the GNU Library General Public License, Version 2 (LGPL-2.0).
**The EFX variant links OpenAL Soft statically into `libspp_bedrock.so`.** LeviLauncher
accepts one `.so` per levipack, so a separate `libopenal.so` is not possible. An
LGPL-2.0 library linked statically makes the combined mod subject to LGPL-2.0's
relinking terms. The release must therefore ship the OpenAL Soft source (or the
object files) and the build scripts, so users can relink with a modified OpenAL.
The public repository and pinned 1.25.2 tag meet this only if the release
actually includes them. Confirm this with the project's licence owner before
any EFX release is published.
