# SPZR port: vendored source

Source: SPZR-EFX-0.2.0.0-mc26.70-experimental, from `/tmp/arena-coding-uploads/SPZR-EFX-0.2.0.0-mc26.70-experimental-source.zip.txt` (a zip with a `.txt` suffix). sha256 `ef5bf94ab687d01306a68a056423e1aff00d57aa0b0c0b518562fd5792e70e68`.

## What is vendored

Byte-identical copies of the SPZR tree at the same relative paths:

- `src/` (all 49 files: `audio/`, `bedrock/`, `diag/`, `launcher/`, `spr/`)
- `include/` (`spr/`, `spzr/`)
- `tests/` (all 79 test files, `CMakeLists.txt`, `fake_fmod_runtime.cpp`, `host_shim/`)
- `newer-support/` (5 files, the 26.60/26.62 edition headers used by `newer_support_2660_test`)
- `host_shim/` (copied from `tests/host_shim` so the layout matches the tests)
- `vendor/openal-soft-full/` (OpenAL Soft with SPZR's patches, plus `fmt-11.2.0`). Excluded: `examples/` except `examples/common/` (required by OpenAL's CMake), `utils/`, `tests/`, `docs/`.
- `LICENSE-GPL-3.0.txt`, `LICENSE-SPZR-NOTICE.txt`

`MANIFEST.sha256` lists every vendored file. CI verifies it. Do not edit a vendored file in place.

## Files that are not byte-identical

- `CMakeLists.txt` (root): written for SPP. It mirrors SPZR's OpenAL option setup and vendored `add_subdirectory`, and enables tests. It does not build the Android mod.

## Not vendored

- `vendor/openal-soft` (the second OpenAL copy in SPZR's tree). Not used by the host tests or the top-level build.
- The `third_party/preloader` headers and the Android mod target. Those belong to the device build, which is a later slice.
- SPZR's `tools/`, `research/`, `docs/`, `artwork/`, `assets/`, and `scripts/`. Not needed for the build or tests.

## Licence

Files carry `SPDX-License-Identifier: GPL-3.0-only AND MIT`, and OpenAL Soft is LGPL-2.0-or-later. The repository owner accepted GPL-3.0 for this work. The full GPL-3.0 text is in `LICENSE-GPL-3.0.txt`.

## Test results

- Plain build (RelWithDebInfo, vendored OpenAL): 87 of 87 pass.
- ASan/UBSan build: 71 of 87 pass. See `../spp-core/docs/SPZR-FULL-PORT-PLAN.md`.
