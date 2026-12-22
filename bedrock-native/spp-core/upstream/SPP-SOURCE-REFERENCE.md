# Upstream SPP reference

Source archive inspected: `SoundPhysicsPerfected-Master (1).zip`.

- Gradle property `mod.version`: `1.18.0`
- Main class package: `com.redsmods.sound_physics_perfected`
- Source license: MIT; see `../licenses/SPP-MIT-LICENSE.txt`
- Port target: Bedrock 1.26.62.1 / Android arm64-v8a / LeviLauncher
- Supplied source archive SHA-256: `a0299e8ff17f9a95095c1230874be712138d1e13f66889e681c1eab4d0da8d47`
- Config coverage check: 72/72 `@SerialEntry` properties represented in `SppConfig.hpp`; verify with `scripts/check_spp_source_coverage.py`

The original Java source archive is intentionally not duplicated into this repository. The `docs/SOURCE-AUDIT.md` and `docs/SPP-FEATURE-PARITY.md` files identify the relevant source classes and behavioural requirements.
