# hotd3-re — The House of the Dead III: Modern Port

<p align="center">
  <strong>An open-source native rewrite of The House of the Dead III (PC, 2005)</strong><br>
  <em>64-bit native · DirectX 11 / SDL2 · Capture-backed rewrite of the pinned hod3pc.exe</em>
</p>

---

Completing the trilogy alongside:
- 🧟 [**ReWrithe**](https://github.com/TawhidI-602/The-House-of-the-Dead-ReWrithe) — *The House of the Dead* (1996/1998), a shipped native rewrite
- 🧟 [**hotd2-re**](https://github.com/GitFist/hotd2-re) — *The House of the Dead 2* & *The Typing of the Dead*, a shipped native rewrite

## About

**hotd3-re** is a faithful native rewrite of *The House of the Dead III* PC. Gameplay, camera, AI, bosses, scripts, and presentation are rewritten as original host code and checked against captures of one pinned original executable.

**Pinned executable:** `assets\game_data\hod3pc.exe`

| | |
|---|---|
| MD5 | `e4819dcf2105b85a7e7bc9dc66159f5c` |
| SHA-256 | `0e1ee71f7f93554f91c4bfc5fc9298522f6ff440818ab41dc3e5fcf82bb7a8e4` |
| Size | 2,228,224 bytes |
| Image base | `0x00400000` |
| `.data` start | `0x005C5000` |

This is the ArcadeMod build `e4819dcf2105b85a7e7bc9dc66159f5c`. Captures and rewrite checks use that hash only.

**Phase 2 is the rewrite.** The first playable goal is 1:1 original gameplay. After the rewrite matches the original, later work adds:

- 🖥️ **Modern Windows (x64) native host** with DirectX 11 rendering (plus experimental Vulkan scaffolding)
- 🎬 **Native `.SFD` & `.ADX` media pipeline** (custom CRI Sofdec MPEG-1 + ADX demuxer)
- 🎮 **Modern controls** — raw mouse, light guns (Sinden, GUN4IR, AimTrak), gamepads, and keyboard
- 📺 **Widescreen, high-resolution scaling, and unlocked/smoothed frame pacing**
- 🛠️ **Quality-of-life options and mod support**
- 🌐 **Online co-op**
- ⌨️ ***The Typing of the Dead 2***

The local lifter (`hod3-recomp`, `src/recomp/`) is a reference for analysis of the pinned binary. The playable runtime is the native rewrite on the existing SDL2 / DirectX 11 / ADX / Sofdec host.

## ⚠️ Legal Notice

This repository contains **only original source code, host code, format parsers, and reverse-engineering documentation**. **No copyrighted game assets, binaries, textures, models, sounds, or videos from Sega are included.**

To run `hotd3-re`, you must supply your own legally obtained copy of *The House of the Dead III* for PC (or ISO/disc files). The built-in setup installer validates and extracts your local data files at runtime.

## Building

### Prerequisites

- **CMake** 3.20+
- **C++20** compiler (MSVC 2022+ on Windows)
- **SDL2** development libraries (`vcpkg install sdl2:x64-windows` or system SDL2)
- **DirectX 11** SDK (included with Windows SDK)
- **Zydis** *(optional)* — required only to build the reference lifter `hod3-recomp` (`vcpkg install zydis:x64-windows`)
- **Vulkan SDK** *(optional, experimental)*

### Build Steps (Windows)

```powershell
# Clone the repository
git clone https://github.com/M1918IIBAR/hotd3-re.git
cd hotd3-re

# Configure (DX11 on Windows). If SDL2 comes from vcpkg:
# cmake -B build -DCMAKE_TOOLCHAIN_FILE=C:/vcpkg/scripts/buildsystems/vcpkg.cmake
cmake -B build -DCMAKE_BUILD_TYPE=Release

# Build
cmake --build build --config Release

# First-time Setup GUI (or just run hotd3-re.exe — the Setup GUI opens automatically if files aren't configured yet)
.\build\Release\hotd3-setup.exe

# Or launch the game directly
.\build\Release\hotd3-re.exe
```

Default launch uses the current prototype host loop. Generated lift shards, if present, stay out of git under `build/generated/`.

### Setup & Asset Verification GUI

No command-line flags or manual config edits are required:

1. Run **`hotd3-setup.exe`** (or run **`hotd3-re.exe`** directly on first launch—the Setup GUI opens automatically if game data isn't found, or pass `--setup` anytime).
2. Choose one of three options in the Setup window:
   - **Install from `.ISO`...** — Automatically mounts a legal *HOTD3* PC disc image, extracts InstallShield `data1.cab` via `unshield.exe`, copies `hod3pc.exe` / `fs/` / `mvi/` / `media/`, and unpacks AFS archives.
   - **Browse Folder...** — Point to an existing *HOTD3* PC installation folder (containing `hod3pc.exe` and `fs\*.AFS`).
   - **Auto-Scan** — Searches default locations, `Program Files`, `%APPDATA%`, and nearby folders automatically.
3. Confirm all checks pass in the verification checklist (`hod3pc.exe`, `fs/` archives, `mvi/` `.SFD` movies, `media/` `.aif` audio, and `extracted/` cache), then click **Save & Launch HOTD3-RE**.

## Project Structure

```
hotd3-re/
├── docs/                    # hod3pc.exe RE notes, memory map, binary format specs
├── tools/                   # Asset extractor, Ghidra scripts, and the reference lifter
├── third_party/             # MIT libraries (pl_mpeg.h extended for CRI IDCPREC=3 SFD)
├── src/
│   ├── main.cpp             # Entry point
│   ├── core/                # Host loop, Setup GUI wizard, asset installer, config
│   ├── render/              # Abstract renderer + DirectX 11 backend (+ Vulkan WIP)
│   ├── audio/               # SDL2 mixer, CRI ADX decoder, AIFF/WAV loaders
│   ├── input/               # Mouse, keyboard, light-gun & controller abstraction
│   ├── physics/             # Raycasting & collider helpers
│   ├── scene/               # Early prototype stage loader & FCV/EVTBL driver
│   ├── gameplay/            # Early prototype enemy & MOT driver
│   ├── ui/                  # HUD & SPR/DAT_009 bitmap font loader
│   ├── video/               # CRI Sofdec (.SFD) MPEG-1 + ADX demuxer & VideoPlayer
│   ├── formats/             # Parsers (AFS, DDS, XMX, FCV, EVTBL, MOT)
│   └── recomp/              # Reference guest arena, Win32/D3D8 shims, and runner
├── assets/                  # Local game files only (gitignored, never committed)
├── CMakeLists.txt
└── README.md
```

## Architecture & Roadmap

### Phase 1 — Host, Format Tooling, & Prototype Bring-Up *(Completed)*
- [x] Binary analysis & format documentation ([docs/formats_re.md](docs/formats_re.md), [docs/file_formats.md](docs/file_formats.md), [docs/memory_map.md](docs/memory_map.md))
- [x] Legal-copy asset installer & AFS/InstallShield extraction ([src/core/asset_installer.cpp](src/core/asset_installer.cpp))
- [x] Parsers for `AFS`, `DDS`, `XMX` (`RTAM`/`MNXT`), `FCV`, `EVTBL.BIN`, `MOT`, and `ADX`
- [x] DirectX 11 rendering backend with dynamic texture streaming & `--verify-frames` screenshot harness
- [x] Fullscreen `.SFD` FMV playback (`TITLE_US_CS.SFD` + `CHAPTER0..5_US.SFD`) with mixed 48 kHz ADX audio
- [x] Prototype engine bring-up validating asset loading, audio mixing, menus, and multi-stage rendering

### Phase 2 — Capture-backed native rewrite *(In progress)*
> Rewrite the pinned `hod3pc.exe` as native host code and check that rewrite against captures of the original. 1:1 gameplay comes first.

Host work already in the tree:
- [x] `.aif` files under `media/` that contain RIFF WAVE PCM now load
- [x] Shutdown re-entry guard, with video/HUD/scene released before the renderer

Rewrite work still open:
- [ ] Pin check: refuse a `hod3pc.exe` whose MD5/SHA-256 differ from the hashes above
- [ ] Capture boot, menus, chapters, bosses, and rankings from the pinned original
- [ ] Rewrite gameplay, camera curves, skeletal `MOT` animation, `EVTBL` scripts, `SPRTBL` UI, and presentation as native host code
- [ ] Verify the rewrite against those captures until it matches the original

Reference tooling already in the tree (not the Phase 2 runtime):
- Local PE analyzer / x86-to-C++ lifter (`hod3-recomp`)
- Guest arena, Win32 import shims, D3D8 shim, and the optional `--run-recomp` runner

### Phase 3 — Modern controls, widescreen, QoL, and mods
- [ ] Modern controls: raw mouse, light guns, gamepads, and keyboard
- [ ] True widescreen FOV and aspect-correct HUD, internal resolution scaling, light-gun / gyro calibration
- [ ] Quality-of-life options and extra modes
- [ ] Mod support

### Phase 4 — Online co-op
- [ ] Deterministic tick/RNG and state comparison for desync detection
- [ ] Online / LAN co-op on the native host

### Phase 5 — *The Typing of the Dead 2*
- [ ] Bring *The Typing of the Dead 2* (2008 JP PC) onto the rewritten host
- [ ] Shift-JIS / locale handling and a raw keyboard typing bridge, with optional translation hooks
- [ ] Unified game selector launcher (*HOTD3* + *TotD2*)

## Acknowledgements

- [**Hotd3pc_ArcadeMod**](https://github.com/argonlefou/Hotd3pc_ArcadeMod) by argonlefou — Prior RE work on the *HOTD3* PC binary, including the hash list that identifies the pinned executable
- [**ReWrithe**](https://github.com/TawhidI-602/The-House-of-the-Dead-ReWrithe) by TawhidI-602 — Reference native rewrite of *HOTD1*, checked against captures of the original
- [**hotd2-re**](https://github.com/GitFist/hotd2-re) by GitFist — Reference native rewrite of *HOTD2*, with online co-op and *TotD* bundling after the original game was matched

## License

This project is licensed under the **GNU General Public License v3.0**. `third_party/pl_mpeg.h` is MIT-licensed.
