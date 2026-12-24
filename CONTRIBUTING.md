# Contributing to hotd3-re

Thank you for your interest in contributing to **hotd3-re**!

## Goal, verification, and legal guidelines

This project is a capture-backed native rewrite of *The House of the Dead III* PC. Phase 2 rewrites the pinned `hod3pc.exe` as original C++20 host code and checks that rewrite against captures of the original. 1:1 gameplay comes first. Modern controls, widescreen, quality-of-life options, mod support, online co-op, and *The Typing of the Dead 2* come after that match.

The pinned executable is `assets\game_data\hod3pc.exe`:

- MD5 `e4819dcf2105b85a7e7bc9dc66159f5c`
- SHA-256 `0e1ee71f7f93554f91c4bfc5fc9298522f6ff440818ab41dc3e5fcf82bb7a8e4`

The local lifter (`hod3-recomp` and `src/recomp/`) is a reference for analyzing that binary. The playable runtime is the native rewrite.

To keep the repository legally sound:

1. **Never commit copyrighted assets** — Do not include game data (`assets/`, `*.afs`, `*.dat`, `*.adx`, `*.sfd`, `*.xmx`, `*.dds`, `*.aif`), ISOs, installers, original executables/DLLs (`hod3pc.exe`, etc.), generated lift shards, or captures of the original game in commits or pull requests. Players supply their own legal copy.
2. **Write original host code** — Use Ghidra/IDA analysis, the pinned binary, and captures to understand data structures, state machines, file formats, and algorithms, then implement that behavior as original C++20. Do not paste verbatim decompiled output or lifted shards into the repository.
3. **License** — All contributions are licensed under the **GNU General Public License v3.0 or later** (`GPL-3.0-or-later`). Include the standard SPDX header in new source files:
   ```cpp
   // hotd3-re — The House of the Dead III: Reverse Engineered
   // SPDX-License-Identifier: GPL-3.0-or-later
   ```

## Areas Where Help Is Needed

1. **Reverse engineering** — Analyzing the pinned `hod3pc.exe` in Ghidra/IDA and documenting addresses, structs, and functions in `docs/` (see [docs/memory_map.md](docs/memory_map.md)). Addresses should be checked against this hash; older estimates and other ArcadeMod builds may not match.
2. **Capture and verification** — Recording repeatable runs of the pinned original and comparing rewrite state and frames against those captures.
3. **Native rewrite** — Gameplay, rail camera, enemy AI, hitboxes, HUD, scripts, and bosses as host code that matches the original.
4. **Data format research** — Extending parsers in `src/formats/` (`.xmx`, `.afs`, `.dat`, `.sfd`, etc.).
5. **Rendering** — Completing and testing the DirectX 11 (`src/render/dx11/`) and Vulkan (`src/render/vulkan/`) backends.

Later features (modern controls, widescreen, QoL, mods, online co-op, *Typing of the Dead 2*) wait until the rewrite matches the original.

## Code Conventions

- **Standard**: C++20
- **Fixed-width types**: Use `s8`, `s16`, `s32`, `s64`, `u8`, `u16`, `u32`, `u64`, `f32`, `f64` from `src/core/types.h`.
- **Handles**: Check resource handles (`TextureHandle`, `MeshHandle`, `ShaderHandle`) with `.valid()`.
- **Matrices**: `Mat4` is row-major (`f32 m[4][4]`) with row-vector multiplication (`v * M`).

## Building Locally (Windows)

Prerequisites:
- **Visual Studio 2022** or **Visual Studio 2022 Build Tools** (*Desktop development with C++* workload)
- **CMake** (3.20+)
- **SDL2** (e.g. via `vcpkg install sdl2:x64-windows`)
- **Zydis** *(optional)* if building the reference lifter `hod3-recomp` (`vcpkg install zydis:x64-windows`)
- *(Optional)* **Vulkan SDK** if building with `-DHOTD3_BUILD_VULKAN=ON`

```powershell
cmake -B build -DCMAKE_TOOLCHAIN_FILE=C:/vcpkg/scripts/buildsystems/vcpkg.cmake
cmake --build build --config Release
```

## Pull Request Process

1. Fork the repository and create a branch from `main`.
2. Keep changes focused and modular.
3. Verify your changes compile cleanly without introducing warnings or committing ignored asset files (`git status`).
4. Open a pull request describing what was changed, how it was tested, and any relevant `hod3pc.exe` addresses, captures, or format notes.
