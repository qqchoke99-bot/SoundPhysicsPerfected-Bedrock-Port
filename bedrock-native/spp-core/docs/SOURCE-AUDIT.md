# Supplied SPP source audit

## Input

- Archive: `SoundPhysicsPerfected-Master (1).zip`
- Mod version in `gradle.properties`: `1.18.0`
- License: MIT; copyright notice `Copyright (c) 2025 RedLifeDev`
- Main package: `com.redsmods.sound_physics_perfected`

## Main implementation files

| Source file | Behaviour inspected |
|---|---|
| `RaycastingHelper.java` | Listener-origin Fibonacci rays, multi-bounce traversal, green/blue/red ray passes, permeation stepping, reflection, weighted averaging and playback repositioning |
| `OpenALEffectsHandler.java` | EAX reverb parameter derivation, legacy presets, direct low-pass muffle, EFX resource lifecycle |
| `DopplerHelper.java` | Listener/emitter velocity samples, smoothing, radial velocity, pitch ratio and semitone clamp |
| `wrappers/RedTickableInstance.java` | Moving emitter wrapper, position and volume smoothing, Doppler and resampling tick queue; portable lifecycle logic is now ported |
| `wrappers/RedPermeatedSoundInstance.java` | Permeation gain/filter smoothing and EFX source attachment; smoothing logic is now ported to the core |
| `config/Config.java` | Complete SPP settings/defaults copied to `SppConfig.hpp` |
| `mixin/client/SoundSystemMixin.java` | Sound interception, queueing, replay, stop cleanup and update cadence; core capture-policy logic is now ported |
| `integration/SVC.java` | Simple Voice Chat events, external OpenAL source treatment and own-voice category |

## Known translation boundaries

The Java code relies on Minecraft client `SoundInstance`, `Level.clip`, `VoxelShape`, block tags, explosion resistance, sound-channel internals, and LWJGL OpenAL EFX. These do not have direct C++ equivalents in Bedrock. The native implementation therefore has narrow interfaces for collider queries, source events, audio processing, and runtime lifecycle. Implementing those adapters is still outstanding; the algorithm core must not fabricate them.
