# HOTD3 Binary Format Reverse Engineering Notes (`hod3pc.exe`)

Derived from clean-room static analysis of `hod3pc.exe` (ImageBase `0x00400000`) and inspection of extracted PC/Chihiro assets (`FCV.AFS`, `EVTBL.BIN`, `MOT.AFS`).

---

## 1. Key Executable Addresses (`hod3pc.exe`)

| Virtual Address | Symbol / Role | Evidence |
|---|---|---|
| `0x005EED90..0x005EEE50` | AFS Archive Table | Entries map archive ID (`0=MDL`, `1=X3D`, `2=MOT`, `7=FCV`, `14=BGM`, `15=VOICE_US`) to filename string and runtime buffer pointer |
| `0x0071B5D0` | `g_fcv_afs_buffer` | Buffer pointer for `FCV.AFS` (entry ID `7`) |
| `0x0071BC08` | `g_mot_afs_buffer` | Buffer pointer for `MOT.AFS` (entry ID `2`) |
| `0x00466D10` | `EVTBL_Load` | Opens `FS\EVTBL.BIN` (`0x005BFD90`) into static buffer `0x00767B90` and stores base pointer at `0x007B7B90` |
| `0x00463612` | `EVTBL_SelectArea` | Indexes `evtbl_base[chapter]` (`0x007B8B60`), sub-area (`ebx`), and step (`0x007B8B58`) to initialize `evtbl_ip` (`0x007B7BB4`) |
| `0x00450CD0` | `EVTBL_Dispatch` | Reads bytecode node at `evtbl_base + *evtbl_ip` and jumps via opcode table `0x006026C8` |
| `0x00450EB0` | `EVTBL_WaitFcvFrame` | Syncs script execution against active rail slot (`0x007B8790 + slot * 0x490`): checks FCV curve index `+0xD4` (`u16`) and FCV frame time `+0xD8` (`f32`) |
| `0x00467260..0x00467604` | `EVTBL_CameraParam` | Switch-table readers pulling curve/float/color parameters from `EVTBL` into active camera state (`0x00767B14..`) |

---

## 2. `FCV` (Camera & Transform Animation Curves, `FCV.AFS`)

Each `FCV` AFS entry holds a collection of 9-channel cubic Hermite spline curves:

1. **Header Table**: `u32 curve_offsets[N]` (file-relative offsets; ends at `curve_offsets[0]` / EOF).
2. **Per-Curve Header** (`curve_offsets[i]`):
   - `f32 channel_counts[9]` (36 bytes): number of keyframes in channels `0..8` (`posX, posY, posZ, rotX/targetX, rotY/targetY, rotZ/targetZ, scaleX, scaleY, scaleZ`).
   - Followed immediately by `sum(channel_counts)` keyframe records, concatenated channel by channel.
3. **Keyframe Record (`20` bytes = `5 x f32`)**:
   - `+0x00` `f32 frame`: keyframe frame number at 60 Hz (`-1` allowed as pre-start key).
   - `+0x04` `f32 time_sec`: `(frame + 1.0f) / 60.0f`.
   - `+0x08` `f32 tangent_in`: incoming Hermite slope.
   - `+0x0C` `f32 tangent_out`: outgoing Hermite slope.
   - `+0x10` `f32 value`: channel scalar value (`-1000.0f` marks an inactive/parked coordinate key prior to cut-in).

Cubic Hermite evaluation on `[t0, t1]` (`s = (t - t0) / (t1 - t0)`):
$$v(s) = h_{00}(s) v_0 + h_{10}(s) m_0 + h_{01}(s) v_1 + h_{11}(s) m_1$$

---

## 3. `EVTBL.BIN` (Chapter, Route Branching & Wave Event Table)

1. **Top-Level Header (`0x00..0x37`)**:
   - `0x00..0x18`: `u32 chapter_offsets[7]` pointing to sections `[0..6]` (`0x03AAC, 0x7EA4, 0x10CAC, 0x20AF4, 0x2E578, 0x41974, 0x4AEC8`).
   - `0x1C..0x34`: shared global stage/script lookup offsets.
2. **Chapter Sub-Tables**:
   - Each chapter lists area/room script offsets terminated by `0xFFFFFFFF`.
   - Chapters with path selection (Chapters 2–5) contain a **Path A** list before `0xFFFFFFFF` and a **Path B** list immediately following it.
3. **Timeline & Spawn Nodes**:
   - Timeline wait triggers pair `(curve_id: u16, marker: u16 = 3)` with trigger `frame` and event opcode IDs (`op 7, 8, 13, ...`).
   - Spawn/wave parameter blocks store 32-bit floats for world offsets, radii, and spawn timings alongside entity/model IDs.

---

## 4. `MOT` (Skeletal Keyframe Animations, `MOT.AFS`)

Each `MOT` AFS entry contains multiple animation clips for an actor rig:

1. **Header Table**: `u32 clip_offsets[]` ascending byte offsets (`clip_offsets[k]`..`clip_offsets[k+1]`, ending at file size or zero padding).
2. **Per-Frame Pose Record** (fixed stride per skeleton, e.g. `192` bytes for 30-bone humanoid zombies, `180` bytes for 28-bone rigs, `132` bytes for 20-bone rigs):
   - `+0x00..+0x0B`: `Vec3 root_translation` (`f32 x, y, z` — root pelvis displacement per frame, e.g. walk cycle `(0.0, 9.257, 0.0) -> (0.234, 9.169, 6.424)`).
   - `+0x0C..+0x0F`: `u32 flags / 0`.
   - `+0x10..end`: Packed `s16` bone Euler angles (3 signed 16-bit components per bone, scaled by $\pi / 32768$ radians).
