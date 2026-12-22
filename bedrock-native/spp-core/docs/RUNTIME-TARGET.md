# Runtime target lock

- Minecraft Bedrock version: **1.26.62.1 only**
- ABI: Android `arm64-v8a`
- Launcher: LeviLauncher Native Mod / PreLoader
- Candidate `ClientInstance::update(bool, bool)` RVA recorded in the separate SPZR 1.26.62.1 research: `0x09b7b338` (not validated for this build yet)

The current host-side `acceptsRuntime()` gate accepts only the exact version string and exact RVA. It is a guard function, not proof that a live hook has been installed or that the target binary is identical. Before Android deployment, the runtime adapter must:

1. Read the mapped `libminecraftpe.so` identity without guessing a nearby patch release.
2. Resolve and validate the real update entry and its ABI.
3. Refuse attachment if either identity or RVA differs.
4. Ensure hook registration/unregistration follows the current PreLoader ABI and handles an existing hook chain safely.
5. Confirm the exact installed game binary fingerprint on the test device.

No other Bedrock release is enabled by this project at this stage.
