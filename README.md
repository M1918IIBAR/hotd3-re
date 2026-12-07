# hotd3-re — The House of the Dead III: Modern Port

<p align="center">
  <strong>An open-source modern port & static-recompilation runtime for The House of the Dead III (PC, 2005)</strong><br>
  <em>64-bit native · DirectX 11 / SDL2 · Static Recompilation + Native Engine Shims</em>
</p>

---

Completing the trilogy alongside:
- 🧟 [**ReWrithe**](https://github.com/TawhidI-602/The-House-of-the-Dead-ReWrithe) — *The House of the Dead* (1996/1998)
- 🧟 [**hotd2-re**](https://github.com/GitFist/hotd2-re) — *The House of the Dead 2* & *The Typing of the Dead*

## About

**hotd3-re** aims to be a faithful, modern native port of *The House of the Dead III* PC (`hod3pc.exe`)—built using **static recompilation paired with modern OS/GPU shims** (the same approach pioneered by `hotd2-re`), rather than a loose fan remake.

Because the core game logic is lifted directly from `hod3pc.exe` onto our reusable SDL2 / DirectX 11 / ADX / Sofdec shim layer, the port targets 1:1 original gameplay, animations, AI, bosses, scripts, and presentation while unlocking modern enhancements:

- 🖥️ **Modern Windows (x64) native host** with DirectX 11 rendering (plus experimental Vulkan scaffolding)
- 🎬 **Native `.SFD` & `.ADX` media pipeline** (custom CRI Sofdec MPEG-1 + ADX demuxer—no legacy codecs or overlays required)
- 🎮 **Modern controls** — raw mouse, light guns (Sinden, GUN4IR, AimTrak), gamepads, and keyboard
- 📺 **Widescreen, high-resolution scaling, and unlocked/smoothed frame pacing**
- 🌐 **LAN / Online Co-op (long-term goal)** — deterministic UDP lockstep/rollback networking instead of legacy DirectPlay
- ⌨️ ***The Typing of the Dead 2* Bundle (long-term goal)** — run the 2008 Japan-exclusive PC title (built on the *HOTD3* engine) on the same shared shim runtime alongside *HOTD3*

## ⚠️ Legal Notice

This repository contains **only original source code, shims, format parsers, and reverse-engineering documentation**. **No copyrighted game assets, binaries, textures, models, sounds, or videos from Sega are included.**

To run `hotd3-re`, you must supply your own legally obtained copy of *The House of the Dead III* for PC (or ISO/disc files). The built-in setup installer validates and extracts your local data files at runtime.

## Building

### Prerequisites

- **CMake** 3.20+
- **C++20** compiler (MSVC 2022+ on Windows)
- **SDL2** development libraries (`vcpkg install sdl2:x64-windows` or system SDL2)
- **DirectX 11** SDK (included with Windows SDK)
- **Vulkan SDK** *(optional, experimental)*

### Build Steps (Windows)

```powershell
# Clone the repository
git clone https://github.com/M1918IIBAR/hotd3-re.git
cd hotd3-re

# Configure (DX11 on Windows)
cmake -B build -DCMAKE_BUILD_TYPE=Release

# Build
cmake --build build --config Release

# First-time Setup GUI (or just run hotd3-re.exe — the Setup GUI opens automatically if files aren't configured yet)
.\build\Release\hotd3-setup.exe

# Or launch the game directly
.\build\Release\hotd3-re.exe
```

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
├── tools/                   # Asset extractor & Ghidra analysis scripts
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
│   └── formats/             # Clean-room parsers (AFS, DDS, XMX, FCV, EVTBL, MOT)
├── assets/                  # Local game files only (gitignored, never committed)
├── CMakeLists.txt
└── README.md
```

## Architecture & Roadmap

### Phase 1 — Host Shims, Format Tooling, & Prototype Bring-Up *(Completed)*
- [x] Binary analysis & format documentation ([docs/formats_re.md](docs/formats_re.md), [docs/file_formats.md](docs/file_formats.md), [docs/memory_map.md](docs/memory_map.md))
- [x] Legal-copy asset installer & AFS/InstallShield extraction ([src/core/asset_installer.cpp](src/core/asset_installer.cpp))
- [x] Clean-room parsers for `AFS`, `DDS`, `XMX` (`RTAM`/`MNXT`), `FCV`, `EVTBL.BIN`, `MOT`, and `ADX`
- [x] DirectX 11 rendering backend with dynamic texture streaming & `--verify-frames` screenshot harness
- [x] Fullscreen `.SFD` FMV playback (`TITLE_US_CS.SFD` + `CHAPTER0..5_US.SFD`) with mixed 48 kHz ADX audio
- [x] Prototype engine bring-up validating asset loading, audio mixing, menus, and multi-stage rendering

### Phase 2 — Static Recompilation Runtime & OS/D3D8 Shims *(Next)*
> Pivoting from prototype gameplay scripts to a true **static-recompilation port** of `hod3pc.exe` (x86 PE: ~1.32 MB `.text`, 8 DLL imports: `d3d8`, `DINPUT8`, `DSOUND`, `WINMM`, `KERNEL32`, `USER32`, `GDI32`, `ADVAPI32`).

- [ ] Host baseline fixes: `.aif` audio decoding for `assets/game_data/media/*.aif` and double-shutdown guard
- [ ] Static recompilation pipeline lifting `hod3pc.exe` into native code with an isolated guest `.data`/heap arena
- [ ] `IDirect3D8` / `IDirect3DDevice8` -> DirectX 11 shim (fixed-function transforms, lighting, fog, alpha test/blend, FVF streams)
- [ ] `IDirectInput8` / Win32 input -> SDL2 shim backed by a 2-player deterministic input buffer
- [ ] `IDirectSound` / `WINMM` timers / file & registry VFS -> `AudioManager` & `ConfigManager`
- [ ] Hook `PSFD*` Sofdec playback calls directly to `VideoPlayer` / `SfdDemuxer`

### Phase 3 — 1:1 Game Bring-Up & Verification
- [ ] Boot through original Sega logo -> Attract FMV -> Title -> Main Menu -> Story Chapters 1–5 -> Bosses -> Rankings
- [ ] Verify frame-accurate camera curves, skeletal `MOT` animations, `EVTBL` scripts, `SPRTBL` UI, and gore/weak-spots

### Phase 4 — Modern QoL & LAN / Online Co-op
- [ ] Deterministic tick/RNG lock + guest `.data` state CRC check for desync detection
- [ ] UDP LAN / P2P lockstep co-op (no DirectPlay)
- [ ] True widescreen FOV & aspect-correct HUD, internal resolution scaling, light-gun / gyro calibration, extra modes

### Phase 5 — *The Typing of the Dead 2* Integration
- [ ] Lift *The Typing of the Dead 2* (2008 JP PC) onto the shared static-recomp shim runtime
- [ ] Add Shift-JIS / locale virtualization and raw keyboard typing bridge + optional translation hooks
- [ ] Unified game selector launcher (*HOTD3* + *TotD2*)

## Acknowledgements

- [**Hotd3pc_ArcadeMod**](https://github.com/argonlefou/Hotd3pc_ArcadeMod) by argonlefou — Prior RE work on the *HOTD3* PC binary
- [**ReWrithe**](https://github.com/TawhidI-602/The-House-of-the-Dead-ReWrithe) by TawhidI-602 — Inspiration and reference for *HOTD1*
- [**hotd2-re**](https://github.com/GitFist/hotd2-re) by GitFist — Reference for static recompilation, online co-op, and *TotD* bundling

## License

This project is licensed under the **GNU General Public License v3.0** — see [LICENSE](LICENSE) for details. `third_party/pl_mpeg.h` is MIT-licensed.
