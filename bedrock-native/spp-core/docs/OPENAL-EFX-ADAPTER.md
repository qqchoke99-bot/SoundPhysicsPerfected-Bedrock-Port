# SPP-owned OpenAL Soft EFX adapter

Status: **host-tested only.** The adapter is not wired into the shipped mod.
The FMOD-to-OpenAL PCM transport does not exist yet, so nothing audible
changes on device. Do not describe this as EFX parity or as working occlusion
or reverb until the transport is built and verified on device.

## Where it lives

- `bedrock-native/android/src/audio/OpenAlEfxAdapter.hpp` / `.cpp`: the adapter.
  It implements SPP core's `ExternalAudioBridgeV1` table (ABI v2) using only the
  public OpenAL / ALC / EFX API. It contains no SPZR code and no FMOD headers.
  SPP core never includes it.
- `bedrock-native/android/tests/OpenAlEfxAdapterTest.cpp`: host test against a
  real OpenAL Soft library, using the null backend (`ALSOFT_DRIVERS=null`). It
  runs in the `host-tests` CI job against `libopenal-dev`.
- `bedrock-native/android/CMakeLists.txt`: option `SPP_ENABLE_OPENAL_EFX`
  (default OFF). When ON, it fetches OpenAL Soft 1.25.2, builds it as a
  **shared** `libopenal.so`, and builds `spp_efx_adapter`. Only the host configure
  and build of this block were checked. The Android/NDK build is not verified.
  The mod library does not link `spp_efx_adapter` yet.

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

## Threading

Every call must come from one control thread. Nothing here may run in an audio
or mixer callback. Effect reloads allocate nothing per call. Source creation
allocates three filters per source.

## Coordinates

`setSpatialState` writes positions as given. The OpenAL listener and source
convention must match what the transport layer provides. That axis mapping is a
transport concern and is not checked by the host test.

## Not done (blocks on-device use)

1. The FMOD-channel PCM transport into OpenAL sources, which is the reuse-audit
   "FmodSourceTap / FmodChannelTap" path. Its ABI, block alignment, and
   lifecycle are still unverified on 1.26.62.1.
2. Android NDK build of the `SPP_ENABLE_OPENAL_EFX` target. Not built in this
   sandbox.
3. The real device send count (`ALC_MAX_AUXILIARY_SENDS`) on Android.
4. On-device listening test for occlusion, reverb level (see item 3 above), and
   echo.
5. Whether OpenAL Soft's Android backend (OpenSL/AAudio) can run alongside FMOD's
   output without contention. Until it is shown, the mod must not open this
   device.

## Licensing

These files are written against OpenAL Soft's public headers. No SPZR source was
copied, so the SPZR `GPL-3.0-only AND MIT` notice requirement does not apply to
them. OpenAL Soft 1.25.2 is fetched and built as a dependency, not copied. Its
`COPYING` file is the GNU Library General Public License, Version 2 (LGPL-2.0).
The shared build is the chosen route. Ship the unmodified `libopenal.so` with
its licence text and source offer. Packaging `libopenal.so` next to the mod, and
making the dynamic linker find it from the mod's directory, is not verified. Do
that on device before the adapter is linked into the mod.
