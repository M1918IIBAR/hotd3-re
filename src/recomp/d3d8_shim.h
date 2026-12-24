// hotd3-re — The House of the Dead III: Reverse Engineered
// SPDX-License-Identifier: GPL-3.0-or-later
//
// Direct3D 8 (d3d8.dll) COM vtable & device shim backed by IRenderer (DX11).

#pragma once

#include "recomp/recomp_cpu.h"
#include "core/types.h"
#include <unordered_map>
#include <vector>

namespace hotd3 {
class IRenderer;
}

namespace hotd3::recomp {

struct D3D8TextureData {
    u32 width  = 0;
    u32 height = 0;
    u32 format = 0; // D3DFORMAT
    u32 levels = 1;
    u32 surface_va = 0;
    u32 lock_buf_va = 0;
    u32 lock_pitch = 0;
    std::vector<u8> pixels;
    TextureHandle gpu_tex;
    bool dirty = false;
};

struct D3D8BufferData {
    u32 length = 0;
    u32 fvf    = 0;
    u32 format = 0; // D3DFMT_INDEX16 / 32
    u32 guest_buf_va = 0;
    std::vector<u8> bytes;
};

struct D3D8ShimContext {
    u32 d3d8_va    = 0;
    u32 device_va  = 0;
    u32 backbuf_va = 0;
    u32 width      = 640;
    u32 height     = 480;
    bool in_scene  = false;
    bool frame_open = false;

    // D3D8 pipeline state
    Mat4 world_mat = Mat4::identity();
    Mat4 view_mat  = Mat4::identity();
    Mat4 proj_mat  = Mat4::identity();
    u32  active_fvf = 0x112u;
    u32  stream0_vb_va = 0;
    u32  stream0_stride = 0;
    u32  active_ib_va = 0;
    u32  active_ib_base = 0;
    std::array<u32, 8> bound_tex_va{};
    std::array<u32, 256> render_states{};

    std::unordered_map<u32, D3D8TextureData> textures;
    std::unordered_map<u32, u32> surface_to_texture;
    std::unordered_map<u32, D3D8BufferData> vertex_buffers;
    std::unordered_map<u32, D3D8BufferData> index_buffers;
    std::unordered_map<u32, TextureHandle> rt_textures;

    void init_vtable_factories(RecompEnv& env);
    u32 create_d3d8(RecompEnv& env);
};

// Direct3DCreate8(UINT SDKVersion) -> IDirect3D8*
void thunk_Direct3DCreate8(RecompEnv& env);

} // namespace hotd3::recomp
