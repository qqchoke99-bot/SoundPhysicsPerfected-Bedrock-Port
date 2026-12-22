# SPP feature-parity ledger

The reference is the supplied `SoundPhysicsPerfected-Master` source (`mod.version=1.18.0`, MIT). A feature is not complete merely because a corresponding C++ type exists: it must be connected to the Bedrock runtime/audio backend and checked against the Java implementation.

| Original SPP behaviour | Source of truth | New native port state | Completion condition |
|---|---|---|---|
| Listener-eye origin for the ray fan | `RaycastingHelper.castBouncingRaysAndDetectSFX` | **Core implemented** | Live Bedrock listener position/eye-height adapter verified |
| Fibonacci-sphere ray direction generation | `RaycastingHelper.generateRayDirections` | **Core implemented** | Differential test against Java output for counts 0, 1, 200, 2000 |
| Bouncing ray segments, reflection and bounce absorption | `RaycastingHelper.castBouncingRay` | **Core implemented, world adapter pending** | Collider hit points/normals match Bedrock geometry |
| Green/direct rays and line-of-sight acceptance | `castGreenRay` | **Core implemented, source capture pending** | All eligible SPP sound instances are captured/replayed correctly |
| Blue return rays, early/late reflection counters | `castBlueRay` | **Core implemented, live telemetry pending** | Indoor/outdoor and bounce tests on real worlds |
| Red permeation rays | `castRedRay` | **Core implemented, block adapter pending** | Differential block traversal for full, partial, and empty collision shapes |
| Block-by-block permeation and explosion-resistance absorption | `countBlocksBetween`, `getAbsorptionCoeficient` | **Core stepping implemented, material adapter pending** | Bedrock resistance/tag mapping established and tested |
| Weighted direction, distance, muffle, and confidence | `calculateWeightedAverages`, playback functions | **Core implemented** | Differential Java-vs-C++ trace fixtures |
| Four attenuation modes and their current quirks | `RedsAttenuationType`, `getWeight`, playback functions | **Core implemented** | Exact formula fixture coverage |
| Enhanced room estimate and Sabine RT60 fallback | `calculateEnhancedReverb`, `OpenALEffectsHandler.applyReverbToSource` | **Core implemented** | Numeric parity fixtures for room cases |
| EAX reverb fields and send-filter values | `OpenALEffectsHandler.applyReverbToSource` | **Core calculation implemented; FMOD mapping pending** | FMOD DSP mapping measured and A/B compared |
| Legacy reverb modes (`MODERN`, `VERSION140`, `VERSION100`) | `applyLegacyReverbToSource`, `applyInitalLegacyReverbToSource` | **1.4/1.0 formulas ported to core; FMOD application pending** | Compare all legacy parameters against Java fixtures and map to FMOD |
| Direct low-pass muffling | `applyMuffleToSource` | **SPP filter formula ported; FMOD DSP pending** | FMOD direct-filter equivalent validated |
| Tickable sound lifecycle, position/volume smoothing | `RedTickableInstance` | **Core lifecycle ported; Bedrock source lifecycle pending** | Moving emitter and disappearing emitter tests through real adapter |
| Permeated tickable lifecycle and muffle smoothing | `RedPermeatedSoundInstance` | **Core lifecycle and tick cadence ported; FMOD filter lifecycle pending** | Filter transition and stop/cleanup tests through real adapter |
| Doppler listener/emitter velocity and pitch clamp | `DopplerHelper` | **Core math, velocity sampling and pitch update ported** | Runtime position sampling and sound pitch hook verified |
| Blacklists, sound-tick blacklists, max queued sounds, UI bypass, proc range | `Config`, `SoundSystemMixin` | **Core capture decision and blacklist matching ported; event hook/persistence pending** | All switches work from persisted config in Bedrock |
| Stop/stop-all cleanup and source maps | `SoundSystemMixin` | **Not ported to Bedrock source registry** | Stop, stop-all, world unload and orphan cleanup tests |
| Wrapper volume compensation and attenuation mode behaviour | `RedTickableInstance.getVolume` | **Core volume compensation ported** | Compare reported gain at all four attenuation modes in a live backend |
| Debug chat/action bar and reverb tuning diagnostics | `DebugType`, `SoundSystemMixin`, `OpenALEffectsHandler` | **Not ported** | Native debug panel/log equivalents |
| Simple Voice Chat integration (including own voice category) | `integration/SVC.java` | **Platform-specific; not ported** | Only possible with a Bedrock voice-chat API or a documented external bridge |
| OpenAL context, EFX slot/filter lifecycle, cleanup | `OpenALEffectsHandler`, `SoundSystemMixin` | **Not portable as-is** | FMOD DSP lifecycle, context loss, world unload, and shutdown handled safely |
| Configuration UI and JSON5 persistence | `config/Config.java` | **All 72 settings/defaults represented in C++; UI/persistence pending** | User-editable config with every SPP setting/default |
| Sound queue capture rules (blacklist, UI bypass, proc range, max sounds) | `SoundSystemMixin` | **Core decision policy ported; Bedrock event interception pending** | Exercise the policy against actual Bedrock sound event classes |

## Important source behaviours intentionally preserved

- The README describes player-origin ray casting. The core always starts rays at the listener eye; it does not originate rays from each emitter.
- `VERCIDIUM_LINEAR` currently uses inverse-square weighting inside `getWeight`, but uses inverse-distance attenuation in the playback function. This mismatch is preserved for strict parity and called out for testing; it is not silently “fixed”.
- In the red/permeation path, the absorption multiplier is applied inside `getWeight` and then multiplied again in `castRedRay`. This double application is preserved pending an explicit decision to deviate from SPP.
- The room surface estimate in SPP increments a sample counter per surface hit and uses a distance-weighted absorption sum. It is not a true polygon-area measurement. The port does not replace it with a different acoustic model.
- Green/direct and Blue/reverb return rays use the ordinary collider query and do **not** apply the `barrierAsAir` override. The white reflection ray and RedRay permeation traversal do apply it. The port keeps those different query flags.
- In RedRay, ordinary queued sound entries are created even when they are out of range or receive no ray hits; already-permeated tickable entries are created only after passing the range test. The port preserves this asymmetry.
- The original SPP path uses OpenAL EFX/EAX. Bedrock on the target uses FMOD, so the EAX parameter computation can be ported 1:1 but the final DSP rendering cannot be assumed identical.

## Audio EFX backend coverage

| Effect family | SPP source | SPZR reusable backend | SPP native contract | Status |
|---|---|---|---|---|
| EAX Reverb | Yes | Yes | Full parameter payload | Contract + host tests |
| Low-pass filter | Yes | Yes | Gain + HF gain | Contract + host tests |
| Echo | EAX echo controls; no separate `AL_EFFECT_ECHO` in SPP source | Yes, separate EFX Echo | Delay/LR delay/damping/feedback/spread | Contract + host tests |
| Auxiliary send routing | Yes, reverb send | Yes | Effect/route/gain/enabled | Contract + host tests |
| Other optional EFX (chorus, distortion, flanger, etc.) | Not used by supplied SPP source | Not used by inspected SPZR EFX path | Not in current parity scope | Intentionally not claimed |

Contract coverage is not the same as audible integration. Real OpenAL Soft resource creation and FMOD PCM routing remain platform integration work.
