# Contributing to hotd3-re

Thank you for your interest in contributing to **hotd3-re**!

## Clean-Room & Legal Guidelines

This project is an original, clean-room reimplementation of *The House of the Dead III* (2004 PC port). To keep the repository legally sound:

1. **Never commit copyrighted assets** — Do not include game data (`assets/`, `*.afs`, `*.dat`, `*.adx`, `*.sfd`, `*.xmx`, `*.dds`, `*.aif`), ISOs, installers, or original executables/DLLs (`hod3pc.exe`, etc.) in commits or pull requests.
2. **No verbatim decompiled code** — Use Ghidra/IDA analysis to understand data structures, state machines, file formats, and algorithms, then write clean, original C++20 code from that specification.
3. **License** — All contributions are licensed under the **GNU General Public License v3.0 or later** (`GPL-3.0-or-later`). Include the standard SPDX header in new source files:
   ```cpp
   // hotd3-re — The House of the Dead III: Reverse Engineered
   // SPDX-License-Identifier: GPL-3.0-or-later
   ```

## Areas Where Help Is Needed

1. **Reverse engineering** — Analyzing `hod3pc.exe` in Ghidra/IDA and documenting addresses, structs, and functions in `docs/` (see [docs/memory_map.md](docs/memory_map.md)).
2. **Data format research** — Extending parsers in `src/formats/` (`.xmx`, `.afs`, `.dat`, `.sfd`, etc.).
3. **Rendering** — Completing and testing the DirectX 11 (`src/render/dx11/`) and Vulkan (`src/render/vulkan/`) backends.
4. **Gameplay & Testing** — Enemy AI, rail camera waypoints, hitboxes, HUD, and side-by-side behavior verification against the original PC port.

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
- *(Optional)* **Vulkan SDK** if building with `-DHOTD3_BUILD_VULKAN=ON`

```powershell
cmake -B build -DCMAKE_TOOLCHAIN_FILE=C:/vcpkg/scripts/buildsystems/vcpkg.cmake
cmake --build build --config Release
```

## Pull Request Process

1. Fork the repository and create a branch from `main`.
2. Keep changes focused and modular.
3. Verify your changes compile cleanly without introducing warnings or committing ignored asset files (`git status`).
4. Open a pull request describing what was changed, how it was tested, and any relevant `hod3pc.exe` addresses or format notes.
