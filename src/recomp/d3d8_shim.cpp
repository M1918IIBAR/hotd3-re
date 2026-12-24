// hotd3-re — The House of the Dead III: Reverse Engineered
// SPDX-License-Identifier: GPL-3.0-or-later

#include "recomp/d3d8_shim.h"
#include "recomp/win32_shims.h"
#include "render/renderer.h"

#include <algorithm>
#include <cstdio>
#include <cstring>

namespace hotd3::recomp {

namespace {

constexpr u32 kD3dOk = 0u;
constexpr u32 kD3dErrInvalidCall = 0x8876086Cu;

// Standard D3DFORMAT values
constexpr u32 kD3dFmtX8R8G8B8 = 22u;
constexpr u32 kD3dFmtA8R8G8B8 = 21u;
constexpr u32 kD3dFmtR5G6B5   = 23u;
constexpr u32 kD3dFmtA1R5G5B5 = 25u;
constexpr u32 kD3dFmtA4R4G4B4 = 26u;
constexpr u32 kD3dFmtIndex16  = 101u;
constexpr u32 kD3dFmtIndex32  = 102u;
constexpr u32 kD3dFmtDxt1     = 0x31545844u; // 'DXT1'
constexpr u32 kD3dFmtDxt3     = 0x33545844u; // 'DXT3'
constexpr u32 kD3dFmtDxt5     = 0x35545844u; // 'DXT5'

// Standard D3D8 FVF flags
constexpr u32 kFvfXyz     = 0x002u;
constexpr u32 kFvfXyzRhw  = 0x004u;
constexpr u32 kFvfNormal  = 0x010u;
constexpr u32 kFvfDiffuse = 0x040u;
constexpr u32 kFvfSpecular= 0x080u;
constexpr u32 kFvfTexMask = 0xF00u;

D3D8ShimContext& d3d(RecompEnv& env) {
    return *host_ctx(env).d3d8;
}

IRenderer* get_renderer(RecompEnv& env) {
    return host_ctx(env).renderer;
}

void ensure_frame_started(RecompEnv& env) {
    auto& ctx = d3d(env);
    if (!ctx.frame_open) {
        if (auto* r = get_renderer(env)) {
            r->begin_frame(Color::black());
        }
        ctx.frame_open = true;
    }
}

u32 bytes_per_pixel_or_block(u32 fmt, u32 w, u32 h, u32& out_pitch, u32& out_total) {
    if (fmt == kD3dFmtDxt1) {
        const u32 bw = (std::max)(1u, (w + 3u) / 4u);
        const u32 bh = (std::max)(1u, (h + 3u) / 4u);
        out_pitch = bw * 8u;
        out_total = bw * bh * 8u;
        return 0;
    }
    if (fmt == kD3dFmtDxt3 || fmt == kD3dFmtDxt5) {
        const u32 bw = (std::max)(1u, (w + 3u) / 4u);
        const u32 bh = (std::max)(1u, (h + 3u) / 4u);
        out_pitch = bw * 16u;
        out_total = bw * bh * 16u;
        return 0;
    }
    u32 bpp = 4u;
    if (fmt == kD3dFmtR5G6B5 || fmt == kD3dFmtA1R5G5B5 || fmt == kD3dFmtA4R4G4B4) bpp = 2u;
    out_pitch = w * bpp;
    out_total = out_pitch * h;
    return bpp;
}

void upload_d3d8_texture(RecompEnv& env, D3D8TextureData& tex) {
    auto* r = get_renderer(env);
    if (!r || tex.width == 0 || tex.height == 0) return;

    u32 pitch = 0, total = 0;
    bytes_per_pixel_or_block(tex.format, tex.width, tex.height, pitch, total);
    if (tex.lock_buf_va != 0 && total > 0) {
        tex.pixels.resize(total);
        const u8* src = env.ptr(tex.lock_buf_va);
        if (src) std::memcpy(tex.pixels.data(), src, total);
    }
    if (tex.pixels.empty()) return;

    std::vector<u8> rgba;
    TextureFormat out_fmt = TextureFormat::RGBA8;
    const u8* upload_ptr = tex.pixels.data();

    if (tex.format == kD3dFmtDxt1) {
        out_fmt = TextureFormat::DXT1;
    } else if (tex.format == kD3dFmtDxt3) {
        out_fmt = TextureFormat::DXT3;
    } else if (tex.format == kD3dFmtDxt5) {
        out_fmt = TextureFormat::DXT5;
    } else if (tex.format == kD3dFmtA8R8G8B8 || tex.format == kD3dFmtX8R8G8B8) {
        out_fmt = TextureFormat::BGRA8;
        if (tex.format == kD3dFmtX8R8G8B8) {
            rgba = tex.pixels;
            for (size_t i = 3; i < rgba.size(); i += 4) rgba[i] = 255;
            upload_ptr = rgba.data();
        }
    } else if (tex.format == kD3dFmtR5G6B5) {
        rgba.resize(static_cast<size_t>(tex.width) * tex.height * 4);
        for (size_t i = 0; i < static_cast<size_t>(tex.width) * tex.height; ++i) {
            const u16 p = static_cast<u16>(tex.pixels[i * 2] | (tex.pixels[i * 2 + 1] << 8));
            rgba[i * 4 + 0] = static_cast<u8>(((p >> 11) & 0x1F) * 255 / 31);
            rgba[i * 4 + 1] = static_cast<u8>(((p >> 5) & 0x3F) * 255 / 63);
            rgba[i * 4 + 2] = static_cast<u8>((p & 0x1F) * 255 / 31);
            rgba[i * 4 + 3] = 255;
        }
        upload_ptr = rgba.data();
    } else if (tex.format == kD3dFmtA1R5G5B5) {
        rgba.resize(static_cast<size_t>(tex.width) * tex.height * 4);
        for (size_t i = 0; i < static_cast<size_t>(tex.width) * tex.height; ++i) {
            const u16 p = static_cast<u16>(tex.pixels[i * 2] | (tex.pixels[i * 2 + 1] << 8));
            rgba[i * 4 + 0] = static_cast<u8>(((p >> 10) & 0x1F) * 255 / 31);
            rgba[i * 4 + 1] = static_cast<u8>(((p >> 5) & 0x1F) * 255 / 31);
            rgba[i * 4 + 2] = static_cast<u8>((p & 0x1F) * 255 / 31);
            rgba[i * 4 + 3] = (p & 0x8000) ? 255 : 0;
        }
        upload_ptr = rgba.data();
    } else if (tex.format == kD3dFmtA4R4G4B4) {
        rgba.resize(static_cast<size_t>(tex.width) * tex.height * 4);
        for (size_t i = 0; i < static_cast<size_t>(tex.width) * tex.height; ++i) {
            const u16 p = static_cast<u16>(tex.pixels[i * 2] | (tex.pixels[i * 2 + 1] << 8));
            rgba[i * 4 + 0] = static_cast<u8>(((p >> 8) & 0xF) * 17);
            rgba[i * 4 + 1] = static_cast<u8>(((p >> 4) & 0xF) * 17);
            rgba[i * 4 + 2] = static_cast<u8>((p & 0xF) * 17);
            rgba[i * 4 + 3] = static_cast<u8>(((p >> 12) & 0xF) * 17);
        }
        upload_ptr = rgba.data();
    }

    if (tex.gpu_tex.valid()) {
        r->destroy_texture(tex.gpu_tex);
        tex.gpu_tex = {};
    }
    tex.gpu_tex = r->load_texture(upload_ptr, tex.width, tex.height, out_fmt);
    tex.dirty = false;
}

template <u32 Args>
void stub_d3d_ok(RecompEnv& env) {
    ret_stdcall<Args>(env, kD3dOk);
}

void stub_com_addref(RecompEnv& env) { ret_stdcall<1>(env, 2); }
void stub_com_release(RecompEnv& env) { ret_stdcall<1>(env, 1); }
void stub_com_qi(RecompEnv& env) {
    const u32 self = arg_u32(env, 0);
    const u32 out_ptr = arg_u32(env, 2);
    if (out_ptr) env.write32(out_ptr, self);
    ret_stdcall<3>(env, kD3dOk);
}

// ── IDirect3D8 methods ───────────────────────────────────────────────────────
u32 g_d3d8_vtbl_va   = 0;
u32 g_dev8_vtbl_va   = 0;
u32 g_tex8_vtbl_va   = 0;
u32 g_surf8_vtbl_va  = 0;
u32 g_vb8_vtbl_va    = 0;
u32 g_ib8_vtbl_va    = 0;

void d3d8_get_adapter_count(RecompEnv& env) { ret_stdcall<1>(env, 1); }

void d3d8_get_adapter_id(RecompEnv& env) {
    const u32 id_ptr = arg_u32(env, 3);
    if (id_ptr) {
        env.write_cstr(id_ptr + 0,   "dx11shim.dll", 512);
        env.write_cstr(id_ptr + 512, "HOTD3-RE DirectX 11 Shim", 512);
    }
    ret_stdcall<4>(env, kD3dOk);
}

void d3d8_get_mode_count(RecompEnv& env) { ret_stdcall<2>(env, 4); }

void d3d8_enum_modes(RecompEnv& env) {
    const u32 idx = arg_u32(env, 2);
    const u32 mode_ptr = arg_u32(env, 3);
    static constexpr u32 kW[4] = { 640, 800, 1024, 1280 };
    static constexpr u32 kH[4] = { 480, 600,  768,  960 };
    if (idx >= 4 || !mode_ptr) {
        ret_stdcall<4>(env, kD3dErrInvalidCall);
        return;
    }
    env.write32(mode_ptr + 0,  kW[idx]);
    env.write32(mode_ptr + 4,  kH[idx]);
    env.write32(mode_ptr + 8,  60);
    env.write32(mode_ptr + 12, kD3dFmtX8R8G8B8);
    ret_stdcall<4>(env, kD3dOk);
}

void d3d8_get_display_mode(RecompEnv& env) {
    const u32 mode_ptr = arg_u32(env, 2);
    if (mode_ptr) {
        env.write32(mode_ptr + 0,  d3d(env).width);
        env.write32(mode_ptr + 4,  d3d(env).height);
        env.write32(mode_ptr + 8,  60);
        env.write32(mode_ptr + 12, kD3dFmtX8R8G8B8);
    }
    ret_stdcall<3>(env, kD3dOk);
}

void fill_d3d8_caps(RecompEnv& env, u32 caps_ptr, u32 dev_type) {
    if (!caps_ptr) return;
    std::memset(env.ptr(caps_ptr), 0, 304);
    env.write32(caps_ptr + 0x00, dev_type);
    env.write32(caps_ptr + 0x04, 0);               // AdapterOrdinal
    env.write32(caps_ptr + 0x08, 0x00020000u);     // Caps
    env.write32(caps_ptr + 0x0C, 0x000B0000u);     // Caps2 (CANRENDERWINDOWED | FULLSCREENGAMMA | ...)
    env.write32(caps_ptr + 0x10, 0x00000000u);     // Caps3
    env.write32(caps_ptr + 0x14, 0x00000001u);     // PresentationIntervals: ONE
    env.write32(caps_ptr + 0x1C, 0x001BBEF0u);     // DevCaps (HW T&L, pure device, VB/IB in sys/vid)
    env.write32(caps_ptr + 0x20, 0x000001FFu);     // PrimitiveMiscCaps
    env.write32(caps_ptr + 0x24, 0x00030180u);     // RasterCaps (ZTest, Fog)
    env.write32(caps_ptr + 0x28, 0x000000FFu);     // ZCmpCaps
    env.write32(caps_ptr + 0x2C, 0x00001FFFu);     // SrcBlendCaps
    env.write32(caps_ptr + 0x30, 0x00001FFFu);     // DestBlendCaps
    env.write32(caps_ptr + 0x34, 0x000000FFu);     // AlphaCmpCaps
    env.write32(caps_ptr + 0x3C, 0x000000FFu);     // TextureCaps
    env.write32(caps_ptr + 0x40, 0x07000700u);     // TextureFilterCaps
    env.write32(caps_ptr + 0x50, 4096);            // MaxTextureWidth
    env.write32(caps_ptr + 0x54, 4096);            // MaxTextureHeight
    env.write32(caps_ptr + 0x7C, 4);               // MaxTextureBlendStages
    env.write32(caps_ptr + 0x80, 4);               // MaxSimultaneousTextures
    env.write32(caps_ptr + 0x84, 8);               // MaxActiveLights
    env.write32(caps_ptr + 0x90, 4);               // MaxVertexBlendMatrices
    env.write32(caps_ptr + 0x9C, 0x00FFFFFFu);     // MaxPrimitiveCount
    env.write32(caps_ptr + 0xA0, 0x00FFFFFFu);     // MaxVertexIndex
    env.write32(caps_ptr + 0xAC, 0xFFFE0101u);     // VertexShaderVersion 1.1
    env.write32(caps_ptr + 0xB4, 0xFFFF0104u);     // PixelShaderVersion 1.4
}

void d3d8_get_device_caps(RecompEnv& env) {
    fill_d3d8_caps(env, arg_u32(env, 3), arg_u32(env, 2));
    ret_stdcall<4>(env, kD3dOk);
}

void d3d8_get_monitor(RecompEnv& env) { ret_stdcall<2>(env, 0x00010001u); }

void d3d8_create_device(RecompEnv& env) {
    const u32 pp_va = arg_u32(env, 5);
    const u32 out_va = arg_u32(env, 6);
    auto& ctx = d3d(env);
    if (pp_va) {
        const u32 w = env.read32(pp_va + 0);
        const u32 h = env.read32(pp_va + 4);
        if (w > 0 && h > 0) {
            ctx.width = w;
            ctx.height = h;
        }
    }
    if (ctx.device_va == 0) {
        ctx.device_va = env.com_alloc(8);
        env.write32(ctx.device_va, g_dev8_vtbl_va);
    }
    if (ctx.backbuf_va == 0) {
        ctx.backbuf_va = env.com_alloc(8);
        env.write32(ctx.backbuf_va, g_surf8_vtbl_va);
    }
    if (out_va) env.write32(out_va, ctx.device_va);
    std::printf("[D3D8Shim] Created IDirect3DDevice8 (%ux%u) -> guest VA 0x%08X\n",
                ctx.width, ctx.height, ctx.device_va);
    ret_stdcall<7>(env, kD3dOk);
}

// ── IDirect3DDevice8 methods ─────────────────────────────────────────────────
void dev8_get_avail_tex_mem(RecompEnv& env) { ret_stdcall<1>(env, 512u * 1024u * 1024u); }
void dev8_get_direct3d(RecompEnv& env) {
    const u32 out_va = arg_u32(env, 1);
    if (out_va) env.write32(out_va, d3d(env).d3d8_va);
    ret_stdcall<2>(env, kD3dOk);
}
void dev8_get_device_caps(RecompEnv& env) {
    fill_d3d8_caps(env, arg_u32(env, 1), 1);
    ret_stdcall<2>(env, kD3dOk);
}
void dev8_get_display_mode(RecompEnv& env) {
    const u32 mode_ptr = arg_u32(env, 1);
    if (mode_ptr) {
        env.write32(mode_ptr + 0,  d3d(env).width);
        env.write32(mode_ptr + 4,  d3d(env).height);
        env.write32(mode_ptr + 8,  60);
        env.write32(mode_ptr + 12, kD3dFmtX8R8G8B8);
    }
    ret_stdcall<2>(env, kD3dOk);
}
void dev8_get_backbuffer(RecompEnv& env) {
    const u32 out_va = arg_u32(env, 3);
    if (out_va) env.write32(out_va, d3d(env).backbuf_va);
    ret_stdcall<4>(env, kD3dOk);
}

void dev8_create_texture(RecompEnv& env) {
    const u32 w = arg_u32(env, 1);
    const u32 h = arg_u32(env, 2);
    const u32 levels = arg_u32(env, 3);
    const u32 fmt = arg_u32(env, 5);
    const u32 out_va = arg_u32(env, 7);
    if (w == 0 || h == 0 || w > 8192 || h > 8192) {
        std::fprintf(stderr, "[D3D8Shim] CreateTexture rejected invalid size %ux%u fmt=0x%X\n", w, h, fmt);
        ret_stdcall<8>(env, kD3dErrInvalidCall);
        return;
    }

    const u32 tex_va  = env.com_alloc(8);
    const u32 surf_va = env.com_alloc(8);
    env.write32(tex_va, g_tex8_vtbl_va);
    env.write32(surf_va, g_surf8_vtbl_va);

    D3D8TextureData td;
    td.width = w;
    td.height = h;
    td.levels = levels > 0 ? levels : 1;
    td.format = fmt;
    td.surface_va = surf_va;
    u32 pitch = 0, total = 0;
    bytes_per_pixel_or_block(fmt, w, h, pitch, total);
    td.lock_pitch = pitch;
    td.lock_buf_va = env.guest_alloc((std::max)(total, 64u));

    auto& ctx = d3d(env);
    ctx.textures[tex_va] = std::move(td);
    ctx.surface_to_texture[surf_va] = tex_va;
    if (out_va) env.write32(out_va, tex_va);
    ret_stdcall<8>(env, kD3dOk);
}

void dev8_create_vb(RecompEnv& env) {
    const u32 len = arg_u32(env, 1);
    const u32 fvf = arg_u32(env, 3);
    const u32 out_va = arg_u32(env, 5);

    const u32 vb_va = env.com_alloc(8);
    env.write32(vb_va, g_vb8_vtbl_va);

    D3D8BufferData buf;
    buf.length = len;
    buf.fvf = fvf;
    buf.guest_buf_va = env.guest_alloc((std::max)(len, 64u));
    d3d(env).vertex_buffers[vb_va] = std::move(buf);
    if (out_va) env.write32(out_va, vb_va);
    ret_stdcall<6>(env, kD3dOk);
}

void dev8_create_ib(RecompEnv& env) {
    const u32 len = arg_u32(env, 1);
    const u32 fmt = arg_u32(env, 3);
    const u32 out_va = arg_u32(env, 5);

    const u32 ib_va = env.com_alloc(8);
    env.write32(ib_va, g_ib8_vtbl_va);

    D3D8BufferData buf;
    buf.length = len;
    buf.format = fmt;
    buf.guest_buf_va = env.guest_alloc((std::max)(len, 64u));
    d3d(env).index_buffers[ib_va] = std::move(buf);
    if (out_va) env.write32(out_va, ib_va);
    ret_stdcall<6>(env, kD3dOk);
}

void dev8_clear(RecompEnv& env) {
    const u32 color = arg_u32(env, 4);
    const Color c{
        ((color >> 16) & 0xFF) / 255.0f,
        ((color >> 8)  & 0xFF) / 255.0f,
        (color         & 0xFF) / 255.0f,
        ((color >> 24) & 0xFF) / 255.0f
    };
    if (!d3d(env).frame_open) {
        if (auto* r = get_renderer(env)) {
            r->begin_frame(c);
        }
        d3d(env).frame_open = true;
    }
    ret_stdcall<7>(env, kD3dOk);
}

void dev8_begin_scene(RecompEnv& env) {
    ensure_frame_started(env);
    d3d(env).in_scene = true;
    ret_stdcall<1>(env, kD3dOk);
}

void dev8_end_scene(RecompEnv& env) {
    d3d(env).in_scene = false;
    ret_stdcall<1>(env, kD3dOk);
}

void dev8_present(RecompEnv& env) {
    auto& ctx = d3d(env);
    if (ctx.frame_open) {
        if (auto* r = get_renderer(env)) {
            r->end_frame();
        }
        ctx.frame_open = false;
    }
    ret_stdcall<5>(env, kD3dOk);
}

void dev8_set_transform(RecompEnv& env) {
    const u32 state = arg_u32(env, 1);
    const u32 mat_va = arg_u32(env, 2);
    if (mat_va) {
        Mat4 m{};
        for (int r = 0; r < 4; ++r)
            for (int c = 0; c < 4; ++c)
                m.m[r][c] = env.read_f32(mat_va + static_cast<u32>((r * 4 + c) * 4));
        auto& ctx = d3d(env);
        if (state == 256) ctx.world_mat = m;
        else if (state == 2) {
            ctx.view_mat = m;
            if (auto* ren = get_renderer(env)) ren->set_view_matrix(m);
        } else if (state == 3) {
            ctx.proj_mat = m;
            if (auto* ren = get_renderer(env)) ren->set_projection_matrix(m);
        }
    }
    ret_stdcall<3>(env, kD3dOk);
}

void dev8_set_render_state(RecompEnv& env) {
    const u32 st = arg_u32(env, 1);
    const u32 val = arg_u32(env, 2);
    if (st < 256) d3d(env).render_states[st] = val;
    ret_stdcall<3>(env, kD3dOk);
}

void dev8_set_texture(RecompEnv& env) {
    const u32 stage = arg_u32(env, 1);
    const u32 tex_va = arg_u32(env, 2);
    if (stage < 8) d3d(env).bound_tex_va[stage] = tex_va;
    ret_stdcall<3>(env, kD3dOk);
}

void dev8_set_vertex_shader(RecompEnv& env) {
    const u32 handle = arg_u32(env, 1);
    if (handle < 0x10000u) d3d(env).active_fvf = handle;
    ret_stdcall<2>(env, kD3dOk);
}

void dev8_set_stream_source(RecompEnv& env) {
    const u32 stream = arg_u32(env, 1);
    const u32 vb_va = arg_u32(env, 2);
    const u32 stride = arg_u32(env, 3);
    if (stream == 0) {
        d3d(env).stream0_vb_va = vb_va;
        d3d(env).stream0_stride = stride;
    }
    ret_stdcall<4>(env, kD3dOk);
}

void dev8_set_indices(RecompEnv& env) {
    d3d(env).active_ib_va = arg_u32(env, 1);
    d3d(env).active_ib_base = arg_u32(env, 2);
    ret_stdcall<3>(env, kD3dOk);
}

void submit_d3d8_vertices(
    RecompEnv& env,
    u32 prim_type,
    const u8* vdata,
    u32 vertex_count,
    u32 stride,
    const u16* indices16,
    u32 prim_count) {
    if (!vdata || stride < 12 || prim_count == 0) return;
    ensure_frame_started(env);
    auto* ren = get_renderer(env);
    if (!ren) return;

    auto& ctx = d3d(env);
    TextureHandle bound_tex{};
    if (ctx.bound_tex_va[0] != 0) {
        auto it = ctx.textures.find(ctx.bound_tex_va[0]);
        if (it != ctx.textures.end()) {
            if (it->second.dirty) upload_d3d8_texture(env, it->second);
            bound_tex = it->second.gpu_tex;
        }
    }

    const u32 fvf = ctx.active_fvf;
    const bool is_rhw = (fvf & kFvfXyzRhw) != 0;

    auto decode_vert = [&](u32 idx) -> Vertex {
        const u8* p = vdata + static_cast<size_t>(idx) * stride;
        Vertex v{};
        v.color = Color::white();
        size_t off = 0;
        if (is_rhw && off + 16 <= stride) {
            std::memcpy(&v.position.x, p + off, 4);
            std::memcpy(&v.position.y, p + off + 4, 4);
            std::memcpy(&v.position.z, p + off + 8, 4);
            off += 16;
        } else if ((fvf & kFvfXyz) && off + 12 <= stride) {
            std::memcpy(&v.position.x, p + off, 4);
            std::memcpy(&v.position.y, p + off + 4, 4);
            std::memcpy(&v.position.z, p + off + 8, 4);
            off += 12;
        }
        if ((fvf & kFvfNormal) && off + 12 <= stride) {
            std::memcpy(&v.normal.x, p + off, 4);
            std::memcpy(&v.normal.y, p + off + 4, 4);
            std::memcpy(&v.normal.z, p + off + 8, 4);
            off += 12;
        } else {
            v.normal = { 0.0f, 1.0f, 0.0f };
        }
        if ((fvf & kFvfDiffuse) && off + 4 <= stride) {
            v.color.b = p[off + 0] / 255.0f;
            v.color.g = p[off + 1] / 255.0f;
            v.color.r = p[off + 2] / 255.0f;
            v.color.a = p[off + 3] / 255.0f;
            off += 4;
        }
        if ((fvf & kFvfSpecular) && off + 4 <= stride) off += 4;
        if ((fvf & kFvfTexMask) >= 0x100u && off + 8 <= stride) {
            std::memcpy(&v.texcoord.x, p + off, 4);
            std::memcpy(&v.texcoord.y, p + off + 4, 4);
        }
        return v;
    };

    if (is_rhw && (prim_type == 4 || prim_type == 5 || prim_type == 6) && prim_count <= 2 && vertex_count <= 4) {
        // Common D3D8 2D fullscreen/sprite quad
        const Vertex v0 = decode_vert(indices16 ? indices16[0] : 0);
        const Vertex v1 = decode_vert(indices16 ? indices16[1] : 1);
        const Vertex v2 = decode_vert(indices16 ? indices16[2] : 2);
        const Vertex v3 = (vertex_count >= 4) ? decode_vert(indices16 ? indices16[3] : 3) : v2;
        const f32 x0 = (std::min)({v0.position.x, v1.position.x, v2.position.x, v3.position.x});
        const f32 x1 = (std::max)({v0.position.x, v1.position.x, v2.position.x, v3.position.x});
        const f32 y0 = (std::min)({v0.position.y, v1.position.y, v2.position.y, v3.position.y});
        const f32 y1 = (std::max)({v0.position.y, v1.position.y, v2.position.y, v3.position.y});
        const f32 u0 = (std::min)({v0.texcoord.x, v1.texcoord.x, v2.texcoord.x, v3.texcoord.x});
        const f32 u1 = (std::max)({v0.texcoord.x, v1.texcoord.x, v2.texcoord.x, v3.texcoord.x});
        const f32 tv0 = (std::min)({v0.texcoord.y, v1.texcoord.y, v2.texcoord.y, v3.texcoord.y});
        const f32 tv1 = (std::max)({v0.texcoord.y, v1.texcoord.y, v2.texcoord.y, v3.texcoord.y});
        u32 rw = 0, rh = 0;
        ren->get_resolution(rw, rh);
        const f32 sx = (ctx.width > 0 && rw > 0) ? (static_cast<f32>(rw) / ctx.width) : 1.0f;
        const f32 sy = (ctx.height > 0 && rh > 0) ? (static_cast<f32>(rh) / ctx.height) : 1.0f;
        const RectF dst_rect{ x0 * sx, y0 * sy, (x1 - x0) * sx, (y1 - y0) * sy };
        if (bound_tex.valid()) {
            Sprite sp{};
            sp.texture  = bound_tex;
            sp.src_rect = { u0, tv0, u1 - u0, tv1 - tv0 };
            sp.size     = { dst_rect.w, dst_rect.h };
            sp.origin   = { 0.0f, 0.0f };
            sp.tint     = v0.color;
            ren->draw_sprite(sp, { dst_rect.x, dst_rect.y });
        } else {
            ren->draw_rect(dst_rect, v0.color, true);
        }
        return;
    }

    if (is_rhw) return;

    MeshData md;
    md.vertices.reserve(vertex_count);
    for (u32 i = 0; i < vertex_count; ++i) {
        md.vertices.push_back(decode_vert(i));
    }

    auto emit_tri = [&](u32 a, u32 b, u32 c) {
        if (a < vertex_count && b < vertex_count && c < vertex_count) {
            md.indices.push_back(a);
            md.indices.push_back(b);
            md.indices.push_back(c);
        }
    };

    if (prim_type == 4) { // D3DPT_TRIANGLELIST
        for (u32 i = 0; i < prim_count; ++i) {
            const u32 i0 = indices16 ? indices16[i * 3 + 0] : (i * 3 + 0);
            const u32 i1 = indices16 ? indices16[i * 3 + 1] : (i * 3 + 1);
            const u32 i2 = indices16 ? indices16[i * 3 + 2] : (i * 3 + 2);
            emit_tri(i0, i1, i2);
        }
    } else if (prim_type == 5) { // D3DPT_TRIANGLESTRIP
        for (u32 i = 0; i < prim_count; ++i) {
            const u32 i0 = indices16 ? indices16[i + 0] : (i + 0);
            const u32 i1 = indices16 ? indices16[i + 1] : (i + 1);
            const u32 i2 = indices16 ? indices16[i + 2] : (i + 2);
            if ((i & 1) == 0) emit_tri(i0, i1, i2);
            else emit_tri(i0, i2, i1);
        }
    } else if (prim_type == 6) { // D3DPT_TRIANGLEFAN
        const u32 i0 = indices16 ? indices16[0] : 0;
        for (u32 i = 0; i < prim_count; ++i) {
            const u32 i1 = indices16 ? indices16[i + 1] : (i + 1);
            const u32 i2 = indices16 ? indices16[i + 2] : (i + 2);
            emit_tri(i0, i1, i2);
        }
    }

    if (!md.indices.empty()) {
        MeshHandle mh = ren->upload_mesh(md);
        if (mh.valid()) {
            ren->draw_mesh(mh, ctx.world_mat, bound_tex);
            ren->destroy_mesh(mh);
        }
    }
}

void dev8_draw_primitive(RecompEnv& env) {
    const u32 ptype = arg_u32(env, 1);
    const u32 start_v = arg_u32(env, 2);
    const u32 pcount = arg_u32(env, 3);
    auto& ctx = d3d(env);
    auto it = ctx.vertex_buffers.find(ctx.stream0_vb_va);
    if (it != ctx.vertex_buffers.end() && ctx.stream0_stride > 0) {
        const u32 total_v = it->second.length / ctx.stream0_stride;
        if (start_v < total_v) {
            const u8* vptr = env.ptr(it->second.guest_buf_va + start_v * ctx.stream0_stride);
            submit_d3d8_vertices(env, ptype, vptr, total_v - start_v, ctx.stream0_stride, nullptr, pcount);
        }
    }
    ret_stdcall<4>(env, kD3dOk);
}

void dev8_draw_indexed_primitive(RecompEnv& env) {
    const u32 ptype = arg_u32(env, 1);
    const u32 num_verts = arg_u32(env, 3);
    const u32 start_idx = arg_u32(env, 4);
    const u32 pcount = arg_u32(env, 5);
    auto& ctx = d3d(env);
    auto vit = ctx.vertex_buffers.find(ctx.stream0_vb_va);
    auto iit = ctx.index_buffers.find(ctx.active_ib_va);
    if (vit != ctx.vertex_buffers.end() && iit != ctx.index_buffers.end() && ctx.stream0_stride > 0) {
        const u8* vptr = env.ptr(vit->second.guest_buf_va + ctx.active_ib_base * ctx.stream0_stride);
        const u16* iptr = reinterpret_cast<const u16*>(env.ptr(iit->second.guest_buf_va + start_idx * 2));
        submit_d3d8_vertices(env, ptype, vptr, num_verts, ctx.stream0_stride, iptr, pcount);
    }
    ret_stdcall<6>(env, kD3dOk);
}

void dev8_draw_primitive_up(RecompEnv& env) {
    const u32 ptype = arg_u32(env, 1);
    const u32 pcount = arg_u32(env, 2);
    const u32 vptr_va = arg_u32(env, 3);
    const u32 stride = arg_u32(env, 4);
    const u32 vcount = (ptype == 4) ? pcount * 3 : (pcount + 2);
    submit_d3d8_vertices(env, ptype, env.ptr(vptr_va), vcount, stride, nullptr, pcount);
    ret_stdcall<5>(env, kD3dOk);
}

void dev8_draw_indexed_primitive_up(RecompEnv& env) {
    const u32 ptype = arg_u32(env, 1);
    const u32 num_verts = arg_u32(env, 3);
    const u32 pcount = arg_u32(env, 4);
    const u32 idx_va = arg_u32(env, 5);
    const u32 vtx_va = arg_u32(env, 7);
    const u32 stride = arg_u32(env, 8);
    submit_d3d8_vertices(env, ptype, env.ptr(vtx_va), num_verts, stride,
                         reinterpret_cast<const u16*>(env.ptr(idx_va)), pcount);
    ret_stdcall<9>(env, kD3dOk);
}

// ── Texture / Surface / VB / IB methods ──────────────────────────────────────
void tex8_get_surface_level(RecompEnv& env) {
    const u32 self = arg_u32(env, 0);
    const u32 out_va = arg_u32(env, 2);
    auto it = d3d(env).textures.find(self);
    if (it != d3d(env).textures.end() && out_va) {
        env.write32(out_va, it->second.surface_va);
        ret_stdcall<3>(env, kD3dOk);
        return;
    }
    ret_stdcall<3>(env, kD3dErrInvalidCall);
}

void tex8_lock_rect(RecompEnv& env) {
    const u32 self = arg_u32(env, 0);
    const u32 level = arg_u32(env, 1);
    const u32 locked_rect_va = arg_u32(env, 2);
    auto it = d3d(env).textures.find(self);
    if (it != d3d(env).textures.end() && level == 0 && locked_rect_va) {
        env.write32(locked_rect_va + 0, it->second.lock_pitch);
        env.write32(locked_rect_va + 4, it->second.lock_buf_va);
        it->second.dirty = true;
        ret_stdcall<5>(env, kD3dOk);
        return;
    }
    ret_stdcall<5>(env, kD3dOk);
}

void tex8_unlock_rect(RecompEnv& env) {
    const u32 self = arg_u32(env, 0);
    const u32 level = arg_u32(env, 1);
    auto it = d3d(env).textures.find(self);
    if (it != d3d(env).textures.end() && level == 0) {
        upload_d3d8_texture(env, it->second);
    }
    ret_stdcall<2>(env, kD3dOk);
}

void fill_surface_desc(RecompEnv& env, u32 desc_va, u32 fmt, u32 w, u32 h) {
    if (!desc_va || !env.ptr(desc_va)) return;
    u32 pitch = 0, total = 0;
    bytes_per_pixel_or_block(fmt, w, h, pitch, total);
    env.write32(desc_va + 0x00, fmt);
    env.write32(desc_va + 0x04, 1u); // D3DRTYPE_SURFACE
    env.write32(desc_va + 0x08, 0u); // Usage
    env.write32(desc_va + 0x0C, 0u); // D3DPOOL_DEFAULT
    env.write32(desc_va + 0x10, total);
    env.write32(desc_va + 0x14, 0u); // MultiSampleType
    env.write32(desc_va + 0x18, w);
    env.write32(desc_va + 0x1C, h);
}

void tex8_get_level_count(RecompEnv& env) {
    const u32 self = arg_u32(env, 0);
    auto it = d3d(env).textures.find(self);
    ret_stdcall<1>(env, (it != d3d(env).textures.end()) ? it->second.levels : 1u);
}

void tex8_get_level_desc(RecompEnv& env) {
    const u32 self = arg_u32(env, 0);
    const u32 level = arg_u32(env, 1);
    const u32 desc_va = arg_u32(env, 2);
    auto it = d3d(env).textures.find(self);
    if (it != d3d(env).textures.end()) {
        const u32 w = (std::max)(1u, it->second.width >> level);
        const u32 h = (std::max)(1u, it->second.height >> level);
        fill_surface_desc(env, desc_va, it->second.format, w, h);
        ret_stdcall<3>(env, kD3dOk);
        return;
    }
    ret_stdcall<3>(env, kD3dErrInvalidCall);
}

void surf8_get_desc(RecompEnv& env) {
    const u32 self = arg_u32(env, 0);
    const u32 desc_va = arg_u32(env, 1);
    auto& ctx = d3d(env);
    auto sit = ctx.surface_to_texture.find(self);
    if (sit != ctx.surface_to_texture.end()) {
        auto it = ctx.textures.find(sit->second);
        if (it != ctx.textures.end()) {
            fill_surface_desc(env, desc_va, it->second.format, it->second.width, it->second.height);
            ret_stdcall<2>(env, kD3dOk);
            return;
        }
    }
    fill_surface_desc(env, desc_va, kD3dFmtX8R8G8B8, ctx.width, ctx.height);
    ret_stdcall<2>(env, kD3dOk);
}

void surf8_lock_rect(RecompEnv& env) {
    const u32 self = arg_u32(env, 0);
    const u32 locked_rect_va = arg_u32(env, 1);
    auto& ctx = d3d(env);
    auto sit = ctx.surface_to_texture.find(self);
    if (sit != ctx.surface_to_texture.end() && locked_rect_va) {
        auto it = ctx.textures.find(sit->second);
        if (it != ctx.textures.end()) {
            env.write32(locked_rect_va + 0, it->second.lock_pitch);
            env.write32(locked_rect_va + 4, it->second.lock_buf_va);
            it->second.dirty = true;
            ret_stdcall<4>(env, kD3dOk);
            return;
        }
    }
    if (locked_rect_va) {
        static u32 s_bb_va = 0;
        static u32 s_bb_sz = 0;
        const u32 pitch = ctx.width * 4u;
        const u32 total = pitch * ctx.height;
        if (total > s_bb_sz) {
            s_bb_va = env.guest_alloc((std::max)(total, 64u));
            s_bb_sz = (std::max)(total, 64u);
        }
        env.write32(locked_rect_va + 0, pitch);
        env.write32(locked_rect_va + 4, s_bb_va);
    }
    ret_stdcall<4>(env, kD3dOk);
}

void vb8_get_desc(RecompEnv& env) {
    const u32 self = arg_u32(env, 0);
    const u32 desc_va = arg_u32(env, 1);
    auto it = d3d(env).vertex_buffers.find(self);
    if (it != d3d(env).vertex_buffers.end() && desc_va && env.ptr(desc_va)) {
        env.write32(desc_va + 0x00, 0u); // Format
        env.write32(desc_va + 0x04, 6u); // D3DRTYPE_VERTEXBUFFER
        env.write32(desc_va + 0x08, 0u); // Usage
        env.write32(desc_va + 0x0C, 0u); // Pool
        env.write32(desc_va + 0x10, it->second.length);
        env.write32(desc_va + 0x14, it->second.fvf);
    }
    ret_stdcall<2>(env, kD3dOk);
}

void ib8_get_desc(RecompEnv& env) {
    const u32 self = arg_u32(env, 0);
    const u32 desc_va = arg_u32(env, 1);
    auto it = d3d(env).index_buffers.find(self);
    if (it != d3d(env).index_buffers.end() && desc_va && env.ptr(desc_va)) {
        env.write32(desc_va + 0x00, it->second.format);
        env.write32(desc_va + 0x04, 7u); // D3DRTYPE_INDEXBUFFER
        env.write32(desc_va + 0x08, 0u); // Usage
        env.write32(desc_va + 0x0C, 0u); // Pool
        env.write32(desc_va + 0x10, it->second.length);
    }
    ret_stdcall<2>(env, kD3dOk);
}

void surf8_unlock_rect(RecompEnv& env) {
    const u32 self = arg_u32(env, 0);
    auto sit = d3d(env).surface_to_texture.find(self);
    if (sit != d3d(env).surface_to_texture.end()) {
        auto it = d3d(env).textures.find(sit->second);
        if (it != d3d(env).textures.end()) {
            upload_d3d8_texture(env, it->second);
        }
    }
    ret_stdcall<1>(env, kD3dOk);
}

void vb8_lock(RecompEnv& env) {
    const u32 self = arg_u32(env, 0);
    const u32 off  = arg_u32(env, 1);
    const u32 out_va = arg_u32(env, 3);
    auto it = d3d(env).vertex_buffers.find(self);
    if (it != d3d(env).vertex_buffers.end() && out_va) {
        env.write32(out_va, it->second.guest_buf_va + off);
    }
    ret_stdcall<5>(env, kD3dOk);
}

void ib8_lock(RecompEnv& env) {
    const u32 self = arg_u32(env, 0);
    const u32 off  = arg_u32(env, 1);
    const u32 out_va = arg_u32(env, 3);
    auto it = d3d(env).index_buffers.find(self);
    if (it != d3d(env).index_buffers.end() && out_va) {
        env.write32(out_va, it->second.guest_buf_va + off);
    }
    ret_stdcall<5>(env, kD3dOk);
}

u32 alloc_vtable(RecompEnv& env, const std::vector<std::pair<const char*, ThunkFn>>& slots) {
    const u32 va = env.com_alloc(static_cast<u32>(slots.size() * 4));
    for (u32 i = 0; i < slots.size(); ++i) {
        const u32 t = env.register_thunk(slots[i].first, slots[i].second);
        env.write32(va + i * 4, t);
    }
    return va;
}

} // namespace

void D3D8ShimContext::init_vtable_factories(RecompEnv& env) {
    if (g_d3d8_vtbl_va != 0) return;

    // IDirect3D8 (16 slots)
    g_d3d8_vtbl_va = alloc_vtable(env, {
        { "IDirect3D8::QueryInterface",            stub_com_qi },
        { "IDirect3D8::AddRef",                    stub_com_addref },
        { "IDirect3D8::Release",                   stub_com_release },
        { "IDirect3D8::RegisterSoftwareDevice",    stub_d3d_ok<2> },
        { "IDirect3D8::GetAdapterCount",           d3d8_get_adapter_count },
        { "IDirect3D8::GetAdapterIdentifier",      d3d8_get_adapter_id },
        { "IDirect3D8::GetAdapterModeCount",       d3d8_get_mode_count },
        { "IDirect3D8::EnumAdapterModes",          d3d8_enum_modes },
        { "IDirect3D8::GetAdapterDisplayMode",     d3d8_get_display_mode },
        { "IDirect3D8::CheckDeviceType",           stub_d3d_ok<6> },
        { "IDirect3D8::CheckDeviceFormat",         stub_d3d_ok<7> },
        { "IDirect3D8::CheckDeviceMultiSampleType",stub_d3d_ok<6> },
        { "IDirect3D8::CheckDepthStencilMatch",    stub_d3d_ok<6> },
        { "IDirect3D8::GetDeviceCaps",             d3d8_get_device_caps },
        { "IDirect3D8::GetAdapterMonitor",         d3d8_get_monitor },
        { "IDirect3D8::CreateDevice",              d3d8_create_device },
    });

    // IDirect3DTexture8 (18 slots)
    g_tex8_vtbl_va = alloc_vtable(env, {
        { "IDirect3DTexture8::QueryInterface",   stub_com_qi },
        { "IDirect3DTexture8::AddRef",           stub_com_addref },
        { "IDirect3DTexture8::Release",          stub_com_release },
        { "IDirect3DTexture8::GetDevice",        stub_d3d_ok<2> },
        { "IDirect3DTexture8::SetPrivateData",   stub_d3d_ok<5> },
        { "IDirect3DTexture8::GetPrivateData",   stub_d3d_ok<4> },
        { "IDirect3DTexture8::FreePrivateData",  stub_d3d_ok<2> },
        { "IDirect3DTexture8::SetPriority",      stub_d3d_ok<2> },
        { "IDirect3DTexture8::GetPriority",      stub_d3d_ok<1> },
        { "IDirect3DTexture8::PreLoad",          stub_d3d_ok<1> },
        { "IDirect3DTexture8::GetType",          stub_d3d_ok<1> },
        { "IDirect3DTexture8::SetLOD",           stub_d3d_ok<2> },
        { "IDirect3DTexture8::GetLOD",           stub_d3d_ok<1> },
        { "IDirect3DTexture8::GetLevelCount",    tex8_get_level_count },
        { "IDirect3DTexture8::GetLevelDesc",     tex8_get_level_desc },
        { "IDirect3DTexture8::GetSurfaceLevel",  tex8_get_surface_level },
        { "IDirect3DTexture8::LockRect",         tex8_lock_rect },
        { "IDirect3DTexture8::UnlockRect",       tex8_unlock_rect },
        { "IDirect3DTexture8::AddDirtyRect",     stub_d3d_ok<2> },
    });

    // IDirect3DSurface8 (11 slots)
    g_surf8_vtbl_va = alloc_vtable(env, {
        { "IDirect3DSurface8::QueryInterface",  stub_com_qi },
        { "IDirect3DSurface8::AddRef",          stub_com_addref },
        { "IDirect3DSurface8::Release",         stub_com_release },
        { "IDirect3DSurface8::GetDevice",       stub_d3d_ok<2> },
        { "IDirect3DSurface8::SetPrivateData",  stub_d3d_ok<5> },
        { "IDirect3DSurface8::GetPrivateData",  stub_d3d_ok<4> },
        { "IDirect3DSurface8::FreePrivateData", stub_d3d_ok<2> },
        { "IDirect3DSurface8::GetContainer",    stub_d3d_ok<3> },
        { "IDirect3DSurface8::GetDesc",         surf8_get_desc },
        { "IDirect3DSurface8::LockRect",        surf8_lock_rect },
        { "IDirect3DSurface8::UnlockRect",      surf8_unlock_rect },
    });

    // IDirect3DVertexBuffer8 (14 slots)
    g_vb8_vtbl_va = alloc_vtable(env, {
        { "IDirect3DVertexBuffer8::QueryInterface",  stub_com_qi },
        { "IDirect3DVertexBuffer8::AddRef",          stub_com_addref },
        { "IDirect3DVertexBuffer8::Release",         stub_com_release },
        { "IDirect3DVertexBuffer8::GetDevice",       stub_d3d_ok<2> },
        { "IDirect3DVertexBuffer8::SetPrivateData",  stub_d3d_ok<5> },
        { "IDirect3DVertexBuffer8::GetPrivateData",  stub_d3d_ok<4> },
        { "IDirect3DVertexBuffer8::FreePrivateData", stub_d3d_ok<2> },
        { "IDirect3DVertexBuffer8::SetPriority",     stub_d3d_ok<2> },
        { "IDirect3DVertexBuffer8::GetPriority",     stub_d3d_ok<1> },
        { "IDirect3DVertexBuffer8::PreLoad",         stub_d3d_ok<1> },
        { "IDirect3DVertexBuffer8::GetType",         stub_d3d_ok<1> },
        { "IDirect3DVertexBuffer8::Lock",            vb8_lock },
        { "IDirect3DVertexBuffer8::Unlock",          stub_d3d_ok<1> },
        { "IDirect3DVertexBuffer8::GetDesc",         vb8_get_desc },
    });

    // IDirect3DIndexBuffer8 (14 slots)
    g_ib8_vtbl_va = alloc_vtable(env, {
        { "IDirect3DIndexBuffer8::QueryInterface",  stub_com_qi },
        { "IDirect3DIndexBuffer8::AddRef",          stub_com_addref },
        { "IDirect3DIndexBuffer8::Release",         stub_com_release },
        { "IDirect3DIndexBuffer8::GetDevice",       stub_d3d_ok<2> },
        { "IDirect3DIndexBuffer8::SetPrivateData",  stub_d3d_ok<5> },
        { "IDirect3DIndexBuffer8::GetPrivateData",  stub_d3d_ok<4> },
        { "IDirect3DIndexBuffer8::FreePrivateData", stub_d3d_ok<2> },
        { "IDirect3DIndexBuffer8::SetPriority",     stub_d3d_ok<2> },
        { "IDirect3DIndexBuffer8::GetPriority",     stub_d3d_ok<1> },
        { "IDirect3DIndexBuffer8::PreLoad",         stub_d3d_ok<1> },
        { "IDirect3DIndexBuffer8::GetType",         stub_d3d_ok<1> },
        { "IDirect3DIndexBuffer8::Lock",            ib8_lock },
        { "IDirect3DIndexBuffer8::Unlock",          stub_d3d_ok<1> },
        { "IDirect3DIndexBuffer8::GetDesc",         ib8_get_desc },
    });

    // IDirect3DDevice8 (exact 98-slot D3D8 vtable layout)
    g_dev8_vtbl_va = alloc_vtable(env, {
        /* 0  */ { "IDirect3DDevice8::QueryInterface",                stub_com_qi },
        /* 1  */ { "IDirect3DDevice8::AddRef",                        stub_com_addref },
        /* 2  */ { "IDirect3DDevice8::Release",                       stub_com_release },
        /* 3  */ { "IDirect3DDevice8::TestCooperativeLevel",          stub_d3d_ok<1> },
        /* 4  */ { "IDirect3DDevice8::GetAvailableTextureMem",        dev8_get_avail_tex_mem },
        /* 5  */ { "IDirect3DDevice8::ResourceManagerDiscardBytes",   stub_d3d_ok<2> },
        /* 6  */ { "IDirect3DDevice8::GetDirect3D",                   dev8_get_direct3d },
        /* 7  */ { "IDirect3DDevice8::GetDeviceCaps",                 dev8_get_device_caps },
        /* 8  */ { "IDirect3DDevice8::GetDisplayMode",                dev8_get_display_mode },
        /* 9  */ { "IDirect3DDevice8::GetCreationParameters",         stub_d3d_ok<2> },
        /* 10 */ { "IDirect3DDevice8::SetCursorProperties",           stub_d3d_ok<4> },
        /* 11 */ { "IDirect3DDevice8::SetCursorPosition",             stub_d3d_ok<4> },
        /* 12 */ { "IDirect3DDevice8::ShowCursor",                    stub_d3d_ok<2> },
        /* 13 */ { "IDirect3DDevice8::CreateAdditionalSwapChain",     stub_d3d_ok<3> },
        /* 14 */ { "IDirect3DDevice8::Reset",                         stub_d3d_ok<2> },
        /* 15 */ { "IDirect3DDevice8::Present",                       dev8_present },
        /* 16 */ { "IDirect3DDevice8::GetBackBuffer",                 dev8_get_backbuffer },
        /* 17 */ { "IDirect3DDevice8::GetRasterStatus",               stub_d3d_ok<2> },
        /* 18 */ { "IDirect3DDevice8::SetGammaRamp",                  stub_d3d_ok<3> },
        /* 19 */ { "IDirect3DDevice8::GetGammaRamp",                  stub_d3d_ok<2> },
        /* 20 */ { "IDirect3DDevice8::CreateTexture",                 dev8_create_texture },
        /* 21 */ { "IDirect3DDevice8::CreateVolumeTexture",           stub_d3d_ok<9> },
        /* 22 */ { "IDirect3DDevice8::CreateCubeTexture",             stub_d3d_ok<7> },
        /* 23 */ { "IDirect3DDevice8::CreateVertexBuffer",            dev8_create_vb },
        /* 24 */ { "IDirect3DDevice8::CreateIndexBuffer",             dev8_create_ib },
        /* 25 */ { "IDirect3DDevice8::CreateRenderTarget",            stub_d3d_ok<7> },
        /* 26 */ { "IDirect3DDevice8::CreateDepthStencilSurface",     stub_d3d_ok<6> },
        /* 27 */ { "IDirect3DDevice8::CreateImageSurface",            stub_d3d_ok<5> },
        /* 28 */ { "IDirect3DDevice8::CopyRects",                     stub_d3d_ok<6> },
        /* 29 */ { "IDirect3DDevice8::UpdateTexture",                 stub_d3d_ok<3> },
        /* 30 */ { "IDirect3DDevice8::GetFrontBuffer",                stub_d3d_ok<2> },
        /* 31 */ { "IDirect3DDevice8::SetRenderTarget",               stub_d3d_ok<3> },
        /* 32 */ { "IDirect3DDevice8::GetRenderTarget",               stub_d3d_ok<2> },
        /* 33 */ { "IDirect3DDevice8::GetDepthStencilSurface",        stub_d3d_ok<2> },
        /* 34 */ { "IDirect3DDevice8::BeginScene",                    dev8_begin_scene },
        /* 35 */ { "IDirect3DDevice8::EndScene",                      dev8_end_scene },
        /* 36 */ { "IDirect3DDevice8::Clear",                         dev8_clear },
        /* 37 */ { "IDirect3DDevice8::SetTransform",                  dev8_set_transform },
        /* 38 */ { "IDirect3DDevice8::GetTransform",                  stub_d3d_ok<3> },
        /* 39 */ { "IDirect3DDevice8::MultiplyTransform",             stub_d3d_ok<3> },
        /* 40 */ { "IDirect3DDevice8::SetViewport",                   stub_d3d_ok<2> },
        /* 41 */ { "IDirect3DDevice8::GetViewport",                   stub_d3d_ok<2> },
        /* 42 */ { "IDirect3DDevice8::SetMaterial",                   stub_d3d_ok<2> },
        /* 43 */ { "IDirect3DDevice8::GetMaterial",                   stub_d3d_ok<2> },
        /* 44 */ { "IDirect3DDevice8::SetLight",                      stub_d3d_ok<3> },
        /* 45 */ { "IDirect3DDevice8::GetLight",                      stub_d3d_ok<3> },
        /* 46 */ { "IDirect3DDevice8::LightEnable",                   stub_d3d_ok<3> },
        /* 47 */ { "IDirect3DDevice8::GetLightEnable",                stub_d3d_ok<3> },
        /* 48 */ { "IDirect3DDevice8::SetClipPlane",                  stub_d3d_ok<3> },
        /* 49 */ { "IDirect3DDevice8::GetClipPlane",                  stub_d3d_ok<3> },
        /* 50 */ { "IDirect3DDevice8::SetRenderState",                dev8_set_render_state },
        /* 51 */ { "IDirect3DDevice8::GetRenderState",                stub_d3d_ok<3> },
        /* 52 */ { "IDirect3DDevice8::BeginStateBlock",               stub_d3d_ok<1> },
        /* 53 */ { "IDirect3DDevice8::EndStateBlock",                 stub_d3d_ok<2> },
        /* 54 */ { "IDirect3DDevice8::ApplyStateBlock",               stub_d3d_ok<2> },
        /* 55 */ { "IDirect3DDevice8::CaptureStateBlock",             stub_d3d_ok<2> },
        /* 56 */ { "IDirect3DDevice8::DeleteStateBlock",              stub_d3d_ok<2> },
        /* 57 */ { "IDirect3DDevice8::CreateStateBlock",              stub_d3d_ok<3> },
        /* 58 */ { "IDirect3DDevice8::SetClipStatus",                 stub_d3d_ok<2> },
        /* 59 */ { "IDirect3DDevice8::GetClipStatus",                 stub_d3d_ok<2> },
        /* 60 */ { "IDirect3DDevice8::GetTexture",                    stub_d3d_ok<3> },
        /* 61 */ { "IDirect3DDevice8::SetTexture",                    dev8_set_texture },
        /* 62 */ { "IDirect3DDevice8::GetTextureStageState",          stub_d3d_ok<4> },
        /* 63 */ { "IDirect3DDevice8::SetTextureStageState",          stub_d3d_ok<4> },
        /* 64 */ { "IDirect3DDevice8::ValidateDevice",                stub_d3d_ok<2> },
        /* 65 */ { "IDirect3DDevice8::GetInfo",                       stub_d3d_ok<4> },
        /* 66 */ { "IDirect3DDevice8::SetPaletteEntries",             stub_d3d_ok<3> },
        /* 67 */ { "IDirect3DDevice8::GetPaletteEntries",             stub_d3d_ok<3> },
        /* 68 */ { "IDirect3DDevice8::SetCurrentTexturePalette",      stub_d3d_ok<2> },
        /* 69 */ { "IDirect3DDevice8::GetCurrentTexturePalette",      stub_d3d_ok<2> },
        /* 70 */ { "IDirect3DDevice8::DrawPrimitive",                 dev8_draw_primitive },
        /* 71 */ { "IDirect3DDevice8::DrawIndexedPrimitive",          dev8_draw_indexed_primitive },
        /* 72 */ { "IDirect3DDevice8::DrawPrimitiveUP",               dev8_draw_primitive_up },
        /* 73 */ { "IDirect3DDevice8::DrawIndexedPrimitiveUP",        dev8_draw_indexed_primitive_up },
        /* 74 */ { "IDirect3DDevice8::ProcessVertices",               stub_d3d_ok<6> },
        /* 75 */ { "IDirect3DDevice8::CreateVertexShader",            stub_d3d_ok<5> },
        /* 76 */ { "IDirect3DDevice8::SetVertexShader",               dev8_set_vertex_shader },
        /* 77 */ { "IDirect3DDevice8::GetVertexShader",               stub_d3d_ok<2> },
        /* 78 */ { "IDirect3DDevice8::DeleteVertexShader",            stub_d3d_ok<2> },
        /* 79 */ { "IDirect3DDevice8::SetVertexShaderConstant",       stub_d3d_ok<4> },
        /* 80 */ { "IDirect3DDevice8::GetVertexShaderConstant",       stub_d3d_ok<4> },
        /* 81 */ { "IDirect3DDevice8::GetVertexShaderDeclaration",    stub_d3d_ok<4> },
        /* 82 */ { "IDirect3DDevice8::GetVertexShaderFunction",       stub_d3d_ok<4> },
        /* 83 */ { "IDirect3DDevice8::SetStreamSource",               dev8_set_stream_source },
        /* 84 */ { "IDirect3DDevice8::GetStreamSource",               stub_d3d_ok<4> },
        /* 85 */ { "IDirect3DDevice8::SetIndices",                    dev8_set_indices },
        /* 86 */ { "IDirect3DDevice8::GetIndices",                    stub_d3d_ok<3> },
        /* 87 */ { "IDirect3DDevice8::CreatePixelShader",             stub_d3d_ok<3> },
        /* 88 */ { "IDirect3DDevice8::SetPixelShader",                stub_d3d_ok<2> },
        /* 89 */ { "IDirect3DDevice8::GetPixelShader",                stub_d3d_ok<2> },
        /* 90 */ { "IDirect3DDevice8::DeletePixelShader",             stub_d3d_ok<2> },
        /* 91 */ { "IDirect3DDevice8::SetPixelShaderConstant",        stub_d3d_ok<4> },
        /* 92 */ { "IDirect3DDevice8::GetPixelShaderConstant",        stub_d3d_ok<4> },
        /* 93 */ { "IDirect3DDevice8::GetPixelShaderFunction",        stub_d3d_ok<4> },
        /* 94 */ { "IDirect3DDevice8::DrawRectPatch",                 stub_d3d_ok<4> },
        /* 95 */ { "IDirect3DDevice8::DrawTriPatch",                  stub_d3d_ok<4> },
        /* 96 */ { "IDirect3DDevice8::DeletePatch",                   stub_d3d_ok<2> },
    });
}

u32 D3D8ShimContext::create_d3d8(RecompEnv& env) {
    init_vtable_factories(env);
    if (d3d8_va == 0) {
        d3d8_va = env.com_alloc(8);
        env.write32(d3d8_va, g_d3d8_vtbl_va);
    }
    return d3d8_va;
}

void thunk_Direct3DCreate8(RecompEnv& env) {
    std::printf("[D3D8Shim] Direct3DCreate8(sdk=%u)\n", arg_u32(env, 0));
    const u32 obj = d3d(env).create_d3d8(env);
    ret_stdcall<1>(env, obj);
}

} // namespace hotd3::recomp
