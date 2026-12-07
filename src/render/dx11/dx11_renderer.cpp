// hotd3-re — The House of the Dead III: Reverse Engineered
// SPDX-License-Identifier: GPL-3.0-or-later

#ifdef HOTD3_HAS_DX11

#include "render/dx11/dx11_renderer.h"
#include "formats/dds_loader.h"
#include "render/common/shader_defs.h"

#include <SDL.h>
#include <SDL_syswm.h>
#include <cstdio>
#include <cstring>
#include <fstream>
#include <vector>
#include <algorithm>

namespace hotd3 {

namespace {

struct alignas(16) ObjectConstantData {
    Mat4  mvp;
    Color tint;
};
static_assert(sizeof(ObjectConstantData) == 80, "ObjectConstantData must be 80 bytes (16-byte aligned)");

Mat4 mul_mat4(const Mat4& a, const Mat4& b) {
    Mat4 out{};
    for (int r = 0; r < 4; ++r) {
        for (int c = 0; c < 4; ++c) {
            out.m[r][c] = a.m[r][0] * b.m[0][c]
                        + a.m[r][1] * b.m[1][c]
                        + a.m[r][2] * b.m[2][c]
                        + a.m[r][3] * b.m[3][c];
        }
    }
    return out;
}

Mat4 ortho_2d(f32 width, f32 height) {
    Mat4 m = Mat4::identity();
    if (width > 0.0f && height > 0.0f) {
        m.m[0][0] =  2.0f / width;
        m.m[1][1] = -2.0f / height;
        m.m[3][0] = -1.0f;
        m.m[3][1] =  1.0f;
    }
    return m;
}

} // namespace

DX11Renderer::DX11Renderer() = default;

DX11Renderer::~DX11Renderer() {
    shutdown();
}

bool DX11Renderer::init(SDL_Window* window, const RenderSettings& settings) {
    settings_ = settings;
    width_    = settings.width;
    height_   = settings.height;
    vsync_    = settings.vsync;

    if (!create_device_and_swap_chain(window)) return false;
    if (!create_render_target()) return false;
    if (!create_depth_buffer()) return false;
    if (!create_pipeline_state()) return false;
    if (!compile_basic_shaders()) return false;
    if (!create_default_resources()) return false;

    // Set viewport
    D3D11_VIEWPORT vp{};
    vp.TopLeftX = 0;
    vp.TopLeftY = 0;
    vp.Width    = static_cast<float>(width_);
    vp.Height   = static_cast<float>(height_);
    vp.MinDepth = 0.0f;
    vp.MaxDepth = 1.0f;
    context_->RSSetViewports(1, &vp);

    std::printf("[DX11] Initialized (%ux%u)\n", width_, height_);
    return true;
}

void DX11Renderer::shutdown() {
    if (context_) {
        context_->ClearState();
        context_->Flush();
    }

    if (unit_quad_mesh_.valid()) {
        destroy_mesh(unit_quad_mesh_);
        unit_quad_mesh_ = {};
    }
    if (default_white_tex_.valid()) {
        destroy_texture(default_white_tex_);
        default_white_tex_ = {};
    }
    meshes_.clear();
    textures_.clear();

    cb_per_frame_.Reset();
    cb_per_object_.Reset();
    basic_layout_.Reset();
    basic_vs_.Reset();
    basic_ps_.Reset();
    sampler_linear_.Reset();
    sampler_clamp_.Reset();
    blend_state_.Reset();
    depth_state_2d_.Reset();
    depth_state_.Reset();
    rasterizer_state_2d_.Reset();
    rasterizer_state_.Reset();

    // Release all COM objects (ComPtr handles this automatically)
    rtv_.Reset();
    dsv_.Reset();
    depth_buffer_.Reset();
    swap_chain_.Reset();
    context_.Reset();
    device_.Reset();

    std::printf("[DX11] Shut down\n");
}

bool DX11Renderer::create_device_and_swap_chain(SDL_Window* window) {
    // Get HWND from SDL window
    SDL_SysWMinfo wminfo{};
    SDL_VERSION(&wminfo.version);
    if (!SDL_GetWindowWMInfo(window, &wminfo)) {
        std::fprintf(stderr, "[DX11] Failed to get window info: %s\n", SDL_GetError());
        return false;
    }
    HWND hwnd = wminfo.info.win.window;

    // Create DXGI factory
    ComPtr<IDXGIFactory2> factory;
    HRESULT hr = CreateDXGIFactory1(IID_PPV_ARGS(&factory));
    if (FAILED(hr)) {
        std::fprintf(stderr, "[DX11] CreateDXGIFactory1 failed: 0x%08X\n", hr);
        return false;
    }

    // Feature levels to try
    D3D_FEATURE_LEVEL feature_levels[] = {
        D3D_FEATURE_LEVEL_11_1,
        D3D_FEATURE_LEVEL_11_0,
    };

    UINT flags = 0;
#ifdef _DEBUG
    flags |= D3D11_CREATE_DEVICE_DEBUG;
#endif

    D3D_FEATURE_LEVEL achieved_level;
    hr = D3D11CreateDevice(
        nullptr,                    // Default adapter
        D3D_DRIVER_TYPE_HARDWARE,
        nullptr,                    // No software rasterizer
        flags,
        feature_levels,
        _countof(feature_levels),
        D3D11_SDK_VERSION,
        &device_,
        &achieved_level,
        &context_
    );

    if (FAILED(hr)) {
        std::fprintf(stderr, "[DX11] D3D11CreateDevice failed: 0x%08X\n", hr);
        return false;
    }

    std::printf("[DX11] Feature level: %s\n",
                achieved_level == D3D_FEATURE_LEVEL_11_1 ? "11.1" : "11.0");

    // Create swap chain
    DXGI_SWAP_CHAIN_DESC1 scd{};
    scd.Width       = width_;
    scd.Height      = height_;
    scd.Format      = DXGI_FORMAT_R8G8B8A8_UNORM;
    scd.SampleDesc  = {1, 0};
    scd.BufferUsage = DXGI_USAGE_RENDER_TARGET_OUTPUT;
    scd.BufferCount = 2;
    scd.SwapEffect  = DXGI_SWAP_EFFECT_FLIP_DISCARD;
    scd.Flags       = DXGI_SWAP_CHAIN_FLAG_ALLOW_MODE_SWITCH;

    hr = factory->CreateSwapChainForHwnd(device_.Get(), hwnd, &scd,
                                         nullptr, nullptr, &swap_chain_);
    if (FAILED(hr)) {
        std::fprintf(stderr, "[DX11] CreateSwapChain failed: 0x%08X\n", hr);
        return false;
    }

    // Disable Alt+Enter fullscreen toggle (we handle it ourselves)
    factory->MakeWindowAssociation(hwnd, DXGI_MWA_NO_ALT_ENTER);

    return true;
}

bool DX11Renderer::create_render_target() {
    ComPtr<ID3D11Texture2D> back_buffer;
    HRESULT hr = swap_chain_->GetBuffer(0, IID_PPV_ARGS(&back_buffer));
    if (FAILED(hr)) return false;

    hr = device_->CreateRenderTargetView(back_buffer.Get(), nullptr, &rtv_);
    return SUCCEEDED(hr);
}

bool DX11Renderer::create_depth_buffer() {
    D3D11_TEXTURE2D_DESC desc{};
    desc.Width      = width_;
    desc.Height     = height_;
    desc.MipLevels  = 1;
    desc.ArraySize  = 1;
    desc.Format     = DXGI_FORMAT_D24_UNORM_S8_UINT;
    desc.SampleDesc = {1, 0};
    desc.Usage      = D3D11_USAGE_DEFAULT;
    desc.BindFlags  = D3D11_BIND_DEPTH_STENCIL;

    HRESULT hr = device_->CreateTexture2D(&desc, nullptr, &depth_buffer_);
    if (FAILED(hr)) return false;

    hr = device_->CreateDepthStencilView(depth_buffer_.Get(), nullptr, &dsv_);
    return SUCCEEDED(hr);
}

bool DX11Renderer::create_pipeline_state() {
    // Rasterizer state
    D3D11_RASTERIZER_DESC rast_desc{};
    rast_desc.FillMode = D3D11_FILL_SOLID;
    rast_desc.CullMode = D3D11_CULL_BACK;
    rast_desc.FrontCounterClockwise = FALSE;
    rast_desc.DepthClipEnable = TRUE;
    device_->CreateRasterizerState(&rast_desc, &rasterizer_state_);

    D3D11_RASTERIZER_DESC rast_2d_desc = rast_desc;
    rast_2d_desc.CullMode = D3D11_CULL_NONE;
    device_->CreateRasterizerState(&rast_2d_desc, &rasterizer_state_2d_);

    // Depth stencil state
    D3D11_DEPTH_STENCIL_DESC ds_desc{};
    ds_desc.DepthEnable    = TRUE;
    ds_desc.DepthWriteMask = D3D11_DEPTH_WRITE_MASK_ALL;
    ds_desc.DepthFunc      = D3D11_COMPARISON_LESS;
    device_->CreateDepthStencilState(&ds_desc, &depth_state_);

    D3D11_DEPTH_STENCIL_DESC ds_2d_desc{};
    ds_2d_desc.DepthEnable    = FALSE;
    ds_2d_desc.DepthWriteMask = D3D11_DEPTH_WRITE_MASK_ZERO;
    ds_2d_desc.DepthFunc      = D3D11_COMPARISON_ALWAYS;
    device_->CreateDepthStencilState(&ds_2d_desc, &depth_state_2d_);

    // Blend state (alpha blending for sprites/HUD)
    D3D11_BLEND_DESC blend_desc{};
    blend_desc.RenderTarget[0].BlendEnable    = TRUE;
    blend_desc.RenderTarget[0].SrcBlend       = D3D11_BLEND_SRC_ALPHA;
    blend_desc.RenderTarget[0].DestBlend      = D3D11_BLEND_INV_SRC_ALPHA;
    blend_desc.RenderTarget[0].BlendOp        = D3D11_BLEND_OP_ADD;
    blend_desc.RenderTarget[0].SrcBlendAlpha  = D3D11_BLEND_ONE;
    blend_desc.RenderTarget[0].DestBlendAlpha = D3D11_BLEND_ZERO;
    blend_desc.RenderTarget[0].BlendOpAlpha   = D3D11_BLEND_OP_ADD;
    blend_desc.RenderTarget[0].RenderTargetWriteMask = D3D11_COLOR_WRITE_ENABLE_ALL;
    device_->CreateBlendState(&blend_desc, &blend_state_);

    // Samplers (linear/anisotropic: WRAP for 3D geometry, CLAMP for 2D tile sprites)
    D3D11_SAMPLER_DESC samp_desc{};
    samp_desc.Filter         = D3D11_FILTER_ANISOTROPIC;
    samp_desc.MaxAnisotropy  = 16;
    samp_desc.AddressU       = D3D11_TEXTURE_ADDRESS_WRAP;
    samp_desc.AddressV       = D3D11_TEXTURE_ADDRESS_WRAP;
    samp_desc.AddressW       = D3D11_TEXTURE_ADDRESS_WRAP;
    samp_desc.ComparisonFunc = D3D11_COMPARISON_NEVER;
    samp_desc.MinLOD         = 0;
    samp_desc.MaxLOD         = D3D11_FLOAT32_MAX;
    device_->CreateSamplerState(&samp_desc, &sampler_linear_);

    D3D11_SAMPLER_DESC clamp_desc = samp_desc;
    clamp_desc.AddressU = D3D11_TEXTURE_ADDRESS_CLAMP;
    clamp_desc.AddressV = D3D11_TEXTURE_ADDRESS_CLAMP;
    clamp_desc.AddressW = D3D11_TEXTURE_ADDRESS_CLAMP;
    device_->CreateSamplerState(&clamp_desc, &sampler_clamp_);

    return true;
}

bool DX11Renderer::compile_basic_shaders() {
    // Basic vertex shader (passthrough with WVP transform)
    const char* vs_source = R"(
        cbuffer cbPerObject : register(b0) {
            row_major float4x4 WorldViewProj;
            float4             Tint;
        };

        struct VS_INPUT {
            float3 position : POSITION;
            float3 normal   : NORMAL;
            float2 texcoord : TEXCOORD0;
            float4 color    : COLOR0;
        };

        struct VS_OUTPUT {
            float4 position : SV_POSITION;
            float3 normal   : NORMAL;
            float2 texcoord : TEXCOORD0;
            float4 color    : COLOR0;
        };

        VS_OUTPUT main(VS_INPUT input) {
            VS_OUTPUT output;
            output.position = mul(float4(input.position, 1.0), WorldViewProj);
            output.normal   = input.normal;
            output.texcoord = input.texcoord;
            output.color    = input.color;
            return output;
        }
    )";

    // Basic pixel shader
    const char* ps_source = R"(
        cbuffer cbPerObject : register(b0) {
            row_major float4x4 WorldViewProj;
            float4             Tint;
        };

        Texture2D    tex0     : register(t0);
        SamplerState sampler0 : register(s0);

        struct PS_INPUT {
            float4 position : SV_POSITION;
            float3 normal   : NORMAL;
            float2 texcoord : TEXCOORD0;
            float4 color    : COLOR0;
        };

        float4 main(PS_INPUT input) : SV_TARGET {
            float4 tex_color = tex0.Sample(sampler0, input.texcoord);
            return tex_color * input.color * Tint;
        }
    )";

    ComPtr<ID3DBlob> vs_blob, ps_blob, errors;

    // Compile vertex shader
    HRESULT hr = D3DCompile(vs_source, strlen(vs_source), "basic_vs",
                            nullptr, nullptr, "main", "vs_5_0", 0, 0,
                            &vs_blob, &errors);
    if (FAILED(hr)) {
        if (errors) {
            std::fprintf(stderr, "[DX11] VS compile error: %s\n",
                        (char*)errors->GetBufferPointer());
        }
        return false;
    }

    hr = device_->CreateVertexShader(vs_blob->GetBufferPointer(),
                                     vs_blob->GetBufferSize(),
                                     nullptr, &basic_vs_);
    if (FAILED(hr)) return false;

    // Compile pixel shader
    hr = D3DCompile(ps_source, strlen(ps_source), "basic_ps",
                    nullptr, nullptr, "main", "ps_5_0", 0, 0,
                    &ps_blob, &errors);
    if (FAILED(hr)) {
        if (errors) {
            std::fprintf(stderr, "[DX11] PS compile error: %s\n",
                        (char*)errors->GetBufferPointer());
        }
        return false;
    }

    hr = device_->CreatePixelShader(ps_blob->GetBufferPointer(),
                                    ps_blob->GetBufferSize(),
                                    nullptr, &basic_ps_);
    if (FAILED(hr)) return false;

    // Input layout matching our Vertex struct
    D3D11_INPUT_ELEMENT_DESC layout[] = {
        {"POSITION", 0, DXGI_FORMAT_R32G32B32_FLOAT,    0,  0, D3D11_INPUT_PER_VERTEX_DATA, 0},
        {"NORMAL",   0, DXGI_FORMAT_R32G32B32_FLOAT,    0, 12, D3D11_INPUT_PER_VERTEX_DATA, 0},
        {"TEXCOORD", 0, DXGI_FORMAT_R32G32_FLOAT,       0, 24, D3D11_INPUT_PER_VERTEX_DATA, 0},
        {"COLOR",    0, DXGI_FORMAT_R32G32B32A32_FLOAT,  0, 32, D3D11_INPUT_PER_VERTEX_DATA, 0},
    };

    hr = device_->CreateInputLayout(layout, _countof(layout),
                                    vs_blob->GetBufferPointer(),
                                    vs_blob->GetBufferSize(),
                                    &basic_layout_);
    if (FAILED(hr)) return false;

    D3D11_BUFFER_DESC cb_desc{};
    cb_desc.ByteWidth      = sizeof(ObjectConstantData);
    cb_desc.Usage          = D3D11_USAGE_DYNAMIC;
    cb_desc.BindFlags      = D3D11_BIND_CONSTANT_BUFFER;
    cb_desc.CPUAccessFlags = D3D11_CPU_ACCESS_WRITE;
    hr = device_->CreateBuffer(&cb_desc, nullptr, &cb_per_object_);
    if (FAILED(hr)) {
        std::fprintf(stderr, "[DX11] Failed to create cb_per_object_ (hr=0x%08X)\n",
                     static_cast<unsigned int>(hr));
        return false;
    }

    std::printf("[DX11] Basic shaders compiled successfully\n");
    return true;
}

bool DX11Renderer::create_default_resources() {
    const u8 white_pixel[4] = {255, 255, 255, 255};
    default_white_tex_ = load_texture(white_pixel, 1, 1, TextureFormat::RGBA8);
    if (!default_white_tex_.valid()) {
        return false;
    }

    MeshData quad{};
    quad.vertices = {
        {{0.0f, 0.0f, 0.0f}, {0.0f, 0.0f, -1.0f}, {0.0f, 1.0f}, Color::white()},
        {{1.0f, 0.0f, 0.0f}, {0.0f, 0.0f, -1.0f}, {1.0f, 1.0f}, Color::white()},
        {{1.0f, 1.0f, 0.0f}, {0.0f, 0.0f, -1.0f}, {1.0f, 0.0f}, Color::white()},
        {{0.0f, 1.0f, 0.0f}, {0.0f, 0.0f, -1.0f}, {0.0f, 0.0f}, Color::white()},
    };
    quad.indices = {0, 1, 2, 0, 2, 3};
    unit_quad_mesh_ = upload_mesh(quad);
    return unit_quad_mesh_.valid();
}

void DX11Renderer::update_object_constants(const Mat4& mvp, const Color& tint) {
    if (!context_ || !cb_per_object_) return;

    D3D11_MAPPED_SUBRESOURCE mapped{};
    if (SUCCEEDED(context_->Map(cb_per_object_.Get(), 0, D3D11_MAP_WRITE_DISCARD, 0, &mapped))) {
        auto* data = static_cast<ObjectConstantData*>(mapped.pData);
        data->mvp  = mvp;
        data->tint = tint;
        context_->Unmap(cb_per_object_.Get(), 0);
    }
}

// ── Frame ────────────────────────────────────────────────────────────────────

void DX11Renderer::begin_frame(const Color& clear_color) {
    float cc[4] = {clear_color.r, clear_color.g, clear_color.b, clear_color.a};
    context_->ClearRenderTargetView(rtv_.Get(), cc);
    context_->ClearDepthStencilView(dsv_.Get(), D3D11_CLEAR_DEPTH | D3D11_CLEAR_STENCIL, 1.0f, 0);

    context_->OMSetRenderTargets(1, rtv_.GetAddressOf(), dsv_.Get());
    context_->RSSetState(rasterizer_state_.Get());
    context_->OMSetDepthStencilState(depth_state_.Get(), 0);
    context_->PSSetSamplers(0, 1, sampler_linear_.GetAddressOf());

    float blend_factor[4] = {0, 0, 0, 0};
    context_->OMSetBlendState(blend_state_.Get(), blend_factor, 0xFFFFFFFF);

    context_->PSSetSamplers(0, 1, sampler_linear_.GetAddressOf());

    context_->IASetInputLayout(basic_layout_.Get());
    context_->VSSetShader(basic_vs_.Get(), nullptr, 0);
    context_->PSSetShader(basic_ps_.Get(), nullptr, 0);
    context_->VSSetConstantBuffers(0, 1, cb_per_object_.GetAddressOf());
    context_->PSSetConstantBuffers(0, 1, cb_per_object_.GetAddressOf());
    context_->IASetPrimitiveTopology(D3D11_PRIMITIVE_TOPOLOGY_TRIANGLELIST);
}

void DX11Renderer::end_frame() {
    swap_chain_->Present(vsync_ ? 1 : 0, 0);
}

// ── Resource management ──────────────────────────────────────────────────────

static DXGI_FORMAT get_dxgi_format(TextureFormat format) {
    switch (format) {
        case TextureFormat::RGBA8:   return DXGI_FORMAT_R8G8B8A8_UNORM;
        case TextureFormat::BGRA8:   return DXGI_FORMAT_B8G8R8A8_UNORM;
        case TextureFormat::DXT1:    return DXGI_FORMAT_BC1_UNORM;
        case TextureFormat::DXT3:    return DXGI_FORMAT_BC2_UNORM;
        case TextureFormat::DXT5:    return DXGI_FORMAT_BC3_UNORM;
        case TextureFormat::R8:      return DXGI_FORMAT_R8_UNORM;
        default:                     return DXGI_FORMAT_UNKNOWN;
    }
}

static u32 calculate_pitch(TextureFormat format, u32 width) {
    switch (format) {
        case TextureFormat::DXT1:
            return std::max(1u, (width + 3) / 4) * 8;
        case TextureFormat::DXT3:
        case TextureFormat::DXT5:
            return std::max(1u, (width + 3) / 4) * 16;
        case TextureFormat::RGBA8:
        case TextureFormat::BGRA8:
            return width * 4;
        case TextureFormat::R8:
            return width;
        default:
            return width * 4;
    }
}

MeshHandle DX11Renderer::upload_mesh(const MeshData& data) {
    if (!device_ || data.vertices.empty()) return {};

    DX11Mesh mesh{};

    // Vertex Buffer
    D3D11_BUFFER_DESC vbd{};
    vbd.ByteWidth = static_cast<UINT>(data.vertices.size() * sizeof(Vertex));
    vbd.Usage = D3D11_USAGE_IMMUTABLE;
    vbd.BindFlags = D3D11_BIND_VERTEX_BUFFER;

    D3D11_SUBRESOURCE_DATA vd{};
    vd.pSysMem = data.vertices.data();

    HRESULT hr = device_->CreateBuffer(&vbd, &vd, &mesh.vb);
    if (FAILED(hr)) return {};

    // Index Buffer
    if (!data.indices.empty()) {
        D3D11_BUFFER_DESC ibd{};
        ibd.ByteWidth = static_cast<UINT>(data.indices.size() * sizeof(u32));
        ibd.Usage = D3D11_USAGE_IMMUTABLE;
        ibd.BindFlags = D3D11_BIND_INDEX_BUFFER;

        D3D11_SUBRESOURCE_DATA id{};
        id.pSysMem = data.indices.data();

        hr = device_->CreateBuffer(&ibd, &id, &mesh.ib);
        if (FAILED(hr)) return {};

        mesh.index_count = static_cast<u32>(data.indices.size());
    }

    MeshHandle h;
    h.id = next_mesh_id_++;
    meshes_[h.id] = std::move(mesh);
    return h;
}

void DX11Renderer::destroy_mesh(MeshHandle handle) {
    if (!handle.valid()) return;
    meshes_.erase(handle.id);
}

void DX11Renderer::draw_mesh(MeshHandle mesh, const Mat4& transform,
                              TextureHandle texture) {
    if (!context_ || !mesh.valid()) return;

    auto it = meshes_.find(mesh.id);
    if (it == meshes_.end()) return;

    const auto& dx_mesh = it->second;

    context_->RSSetState(rasterizer_state_.Get());
    context_->OMSetDepthStencilState(depth_state_.Get(), 0);
    context_->PSSetSamplers(0, 1, sampler_linear_.GetAddressOf());

    Mat4 mvp = mul_mat4(mul_mat4(transform, view_matrix_), proj_matrix_);
    update_object_constants(mvp, Color::white());

    UINT stride = sizeof(Vertex);
    UINT offset = 0;
    ID3D11Buffer* vb = dx_mesh.vb.Get();
    context_->IASetVertexBuffers(0, 1, &vb, &stride, &offset);

    if (dx_mesh.ib) {
        context_->IASetIndexBuffer(dx_mesh.ib.Get(), DXGI_FORMAT_R32_UINT, 0);
    }

    TextureHandle tex_to_bind = texture.valid() ? texture : default_white_tex_;
    auto tit = textures_.find(tex_to_bind.id);
    if (tit != textures_.end()) {
        ID3D11ShaderResourceView* srv = tit->second.Get();
        context_->PSSetShaderResources(0, 1, &srv);
    }

    if (dx_mesh.ib && dx_mesh.index_count > 0) {
        context_->DrawIndexed(dx_mesh.index_count, 0, 0);
    }
}

void DX11Renderer::draw_quad_2d(const RectF& rect, const Color& color, TextureHandle texture) {
    if (!context_ || !unit_quad_mesh_.valid() || width_ == 0 || height_ == 0) return;

    auto it = meshes_.find(unit_quad_mesh_.id);
    if (it == meshes_.end()) return;
    const auto& quad = it->second;

    context_->RSSetState(rasterizer_state_2d_.Get());
    context_->OMSetDepthStencilState(depth_state_2d_.Get(), 0);
    context_->PSSetSamplers(0, 1, sampler_clamp_.GetAddressOf());

    Mat4 model = Mat4::identity();
    model.m[0][0] = rect.w;
    model.m[1][1] = rect.h;
    model.m[3][0] = rect.x;
    model.m[3][1] = rect.y;

    Mat4 mvp = mul_mat4(model, ortho_2d(static_cast<f32>(width_), static_cast<f32>(height_)));
    update_object_constants(mvp, color);

    UINT stride = sizeof(Vertex);
    UINT offset = 0;
    ID3D11Buffer* vb = quad.vb.Get();
    context_->IASetVertexBuffers(0, 1, &vb, &stride, &offset);
    context_->IASetIndexBuffer(quad.ib.Get(), DXGI_FORMAT_R32_UINT, 0);

    TextureHandle tex_to_bind = texture.valid() ? texture : default_white_tex_;
    auto tit = textures_.find(tex_to_bind.id);
    if (tit != textures_.end()) {
        ID3D11ShaderResourceView* srv = tit->second.Get();
        context_->PSSetShaderResources(0, 1, &srv);
    }

    context_->DrawIndexed(quad.index_count, 0, 0);
}

void DX11Renderer::draw_sprite(const Sprite& sprite, const Vec2& position,
                                f32 /*rotation*/, f32 scale) {
    RectF rect{};
    rect.x = position.x - sprite.origin.x * scale;
    rect.y = position.y - sprite.origin.y * scale;
    rect.w = sprite.size.x * scale;
    rect.h = sprite.size.y * scale;
    draw_quad_2d(rect, sprite.tint, sprite.texture);
}

void DX11Renderer::draw_rect(const RectF& rect, const Color& color, bool filled) {
    if (filled) {
        draw_quad_2d(rect, color, default_white_tex_);
        return;
    }
    const f32 t = 2.0f;
    draw_quad_2d({rect.x, rect.y, rect.w, t}, color, default_white_tex_);
    draw_quad_2d({rect.x, rect.y + rect.h - t, rect.w, t}, color, default_white_tex_);
    draw_quad_2d({rect.x, rect.y, t, rect.h}, color, default_white_tex_);
    draw_quad_2d({rect.x + rect.w - t, rect.y, t, rect.h}, color, default_white_tex_);
}

TextureHandle DX11Renderer::load_texture(const void* data, u32 width, u32 height,
                                          TextureFormat format) {
    if (!device_ || !data || width == 0 || height == 0) return {};

    DXGI_FORMAT dxgi_fmt = get_dxgi_format(format);
    if (dxgi_fmt == DXGI_FORMAT_UNKNOWN) return {};

    D3D11_TEXTURE2D_DESC desc{};
    desc.Width = width;
    desc.Height = height;
    desc.MipLevels = 1;
    desc.ArraySize = 1;
    desc.Format = dxgi_fmt;
    desc.SampleDesc.Count = 1;
    desc.Usage = D3D11_USAGE_IMMUTABLE;
    desc.BindFlags = D3D11_BIND_SHADER_RESOURCE;

    D3D11_SUBRESOURCE_DATA sub{};
    sub.pSysMem = data;
    sub.SysMemPitch = calculate_pitch(format, width);

    ComPtr<ID3D11Texture2D> tex;
    HRESULT hr = device_->CreateTexture2D(&desc, &sub, &tex);
    if (FAILED(hr)) {
        std::fprintf(stderr, "[DX11] Failed to create Texture2D (hr=0x%08X)\n", static_cast<unsigned int>(hr));
        return {};
    }

    ComPtr<ID3D11ShaderResourceView> srv;
    hr = device_->CreateShaderResourceView(tex.Get(), nullptr, &srv);
    if (FAILED(hr)) {
        std::fprintf(stderr, "[DX11] Failed to create SRV (hr=0x%08X)\n", static_cast<unsigned int>(hr));
        return {};
    }

    TextureHandle h;
    h.id = next_texture_id_++;
    textures_[h.id] = srv;
    return h;
}

TextureHandle DX11Renderer::load_texture_from_file(const std::string& path) {
    auto parsed = formats::DdsLoader::load_from_file(path);
    if (!parsed.is_valid || parsed.pixel_data.empty()) {
        return {};
    }
    return load_texture(parsed.pixel_data.data(), parsed.width, parsed.height, parsed.format);
}

TextureHandle DX11Renderer::create_dynamic_texture(u32 width, u32 height, TextureFormat format) {
    if (!device_ || width == 0 || height == 0) return {};
    DXGI_FORMAT dxgi_fmt = get_dxgi_format(format);
    if (dxgi_fmt == DXGI_FORMAT_UNKNOWN) return {};

    D3D11_TEXTURE2D_DESC desc{};
    desc.Width = width;
    desc.Height = height;
    desc.MipLevels = 1;
    desc.ArraySize = 1;
    desc.Format = dxgi_fmt;
    desc.SampleDesc.Count = 1;
    desc.Usage = D3D11_USAGE_DEFAULT;
    desc.BindFlags = D3D11_BIND_SHADER_RESOURCE;

    ComPtr<ID3D11Texture2D> tex;
    HRESULT hr = device_->CreateTexture2D(&desc, nullptr, &tex);
    if (FAILED(hr)) {
        std::fprintf(stderr, "[DX11] Failed to create dynamic Texture2D (hr=0x%08X)\n", static_cast<unsigned int>(hr));
        return {};
    }

    ComPtr<ID3D11ShaderResourceView> srv;
    hr = device_->CreateShaderResourceView(tex.Get(), nullptr, &srv);
    if (FAILED(hr)) {
        return {};
    }

    TextureHandle h;
    h.id = next_texture_id_++;
    textures_[h.id] = srv;
    return h;
}

bool DX11Renderer::update_texture(TextureHandle handle, const void* data, u32 width, u32 height) {
    if (!context_ || !handle.valid() || !data || width == 0 || height == 0) return false;
    auto it = textures_.find(handle.id);
    if (it == textures_.end() || !it->second) return false;

    ComPtr<ID3D11Resource> res;
    it->second->GetResource(&res);
    if (!res) return false;

    context_->UpdateSubresource(res.Get(), 0, nullptr, data, width * 4, 0);
    return true;
}

void DX11Renderer::destroy_texture(TextureHandle handle) {
    if (!handle.valid()) return;
    textures_.erase(handle.id);
}

void DX11Renderer::set_view_matrix(const Mat4& view) {
    view_matrix_ = view;
}

void DX11Renderer::set_projection_matrix(const Mat4& proj) {
    proj_matrix_ = proj;
}

void DX11Renderer::get_resolution(u32& w, u32& h) const {
    w = width_;
    h = height_;
}

void DX11Renderer::resize(u32 width, u32 height) {
    if (width == 0 || height == 0) return;

    width_ = width;
    height_ = height;

    // Release old targets
    release_render_target();

    // Resize swap chain
    swap_chain_->ResizeBuffers(0, width, height, DXGI_FORMAT_UNKNOWN, 0);

    // Recreate targets
    create_render_target();
    create_depth_buffer();

    // Update viewport
    D3D11_VIEWPORT vp{};
    vp.Width  = static_cast<float>(width);
    vp.Height = static_cast<float>(height);
    vp.MaxDepth = 1.0f;
    context_->RSSetViewports(1, &vp);

    std::printf("[DX11] Resized to %ux%u\n", width, height);
}

void DX11Renderer::set_vsync(bool enabled) {
    vsync_ = enabled;
}

bool DX11Renderer::save_screenshot(const std::string& path) {
    if (!device_ || !context_ || !swap_chain_) return false;

    ComPtr<ID3D11Texture2D> back_buffer;
    if (FAILED(swap_chain_->GetBuffer(0, IID_PPV_ARGS(&back_buffer))) || !back_buffer) {
        return false;
    }

    D3D11_TEXTURE2D_DESC desc{};
    back_buffer->GetDesc(&desc);
    desc.Usage = D3D11_USAGE_STAGING;
    desc.BindFlags = 0;
    desc.CPUAccessFlags = D3D11_CPU_ACCESS_READ;
    desc.MiscFlags = 0;

    ComPtr<ID3D11Texture2D> staging;
    if (FAILED(device_->CreateTexture2D(&desc, nullptr, &staging)) || !staging) {
        return false;
    }

    context_->CopyResource(staging.Get(), back_buffer.Get());

    D3D11_MAPPED_SUBRESOURCE mapped{};
    if (FAILED(context_->Map(staging.Get(), 0, D3D11_MAP_READ, 0, &mapped))) {
        return false;
    }

    const u32 w = desc.Width;
    const u32 h = desc.Height;
    const u8* src = static_cast<const u8*>(mapped.pData);

    // Build uncompressed PNG scanlines (filter byte 0 + RGBA per row)
    std::vector<u8> raw;
    raw.reserve(static_cast<size_t>(h) * (1 + static_cast<size_t>(w) * 4));
    for (u32 y = 0; y < h; ++y) {
        raw.push_back(0);
        const u8* row = src + static_cast<size_t>(y) * mapped.RowPitch;
        if (desc.Format == DXGI_FORMAT_B8G8R8A8_UNORM) {
            for (u32 x = 0; x < w; ++x) {
                raw.push_back(row[x * 4 + 2]);
                raw.push_back(row[x * 4 + 1]);
                raw.push_back(row[x * 4 + 0]);
                raw.push_back(255);
            }
        } else {
            for (u32 x = 0; x < w; ++x) {
                raw.push_back(row[x * 4 + 0]);
                raw.push_back(row[x * 4 + 1]);
                raw.push_back(row[x * 4 + 2]);
                raw.push_back(255);
            }
        }
    }
    context_->Unmap(staging.Get(), 0);

    auto push_be32 = [](std::vector<u8>& out, u32 v) {
        out.push_back(static_cast<u8>((v >> 24) & 0xFF));
        out.push_back(static_cast<u8>((v >> 16) & 0xFF));
        out.push_back(static_cast<u8>((v >> 8) & 0xFF));
        out.push_back(static_cast<u8>(v & 0xFF));
    };
    auto append_chunk = [&](std::vector<u8>& out, const char* tag, const std::vector<u8>& payload) {
        push_be32(out, static_cast<u32>(payload.size()));
        const size_t crc_start = out.size();
        out.insert(out.end(), tag, tag + 4);
        out.insert(out.end(), payload.begin(), payload.end());
        u32 crc = 0xFFFFFFFFu;
        for (size_t i = crc_start; i < out.size(); ++i) {
            crc ^= out[i];
            for (int bit = 0; bit < 8; ++bit) {
                crc = (crc >> 1) ^ (0xEDB88320u & (0u - (crc & 1u)));
            }
        }
        push_be32(out, ~crc);
    };

    std::vector<u8> png{137, 80, 78, 71, 13, 10, 26, 10};
    std::vector<u8> ihdr;
    push_be32(ihdr, w);
    push_be32(ihdr, h);
    ihdr.insert(ihdr.end(), {8, 6, 0, 0, 0});
    append_chunk(png, "IHDR", ihdr);

    // Stored DEFLATE stream (zlib header + uncompressed 65535-byte blocks + Adler-32)
    std::vector<u8> zlib{0x78, 0x01};
    for (size_t at = 0; at < raw.size();) {
        const size_t n = (std::min)(static_cast<size_t>(65535), raw.size() - at);
        const bool last = (at + n == raw.size());
        const u16 len = static_cast<u16>(n);
        const u16 nlen = static_cast<u16>(~len);
        zlib.push_back(last ? 1 : 0);
        zlib.push_back(static_cast<u8>(len & 0xFF));
        zlib.push_back(static_cast<u8>((len >> 8) & 0xFF));
        zlib.push_back(static_cast<u8>(nlen & 0xFF));
        zlib.push_back(static_cast<u8>((nlen >> 8) & 0xFF));
        zlib.insert(zlib.end(), raw.begin() + static_cast<ptrdiff_t>(at),
                    raw.begin() + static_cast<ptrdiff_t>(at + n));
        at += n;
    }
    u32 a = 1, b = 0;
    for (u8 c : raw) {
        a = (a + c) % 65521u;
        b = (b + a) % 65521u;
    }
    push_be32(zlib, (b << 16) | a);
    append_chunk(png, "IDAT", zlib);
    append_chunk(png, "IEND", {});

    std::ofstream ofs(path, std::ios::binary);
    if (!ofs.is_open()) return false;
    ofs.write(reinterpret_cast<const char*>(png.data()), static_cast<std::streamsize>(png.size()));
    return ofs.good();
}

void DX11Renderer::release_render_target() {
    context_->OMSetRenderTargets(0, nullptr, nullptr);
    rtv_.Reset();
    dsv_.Reset();
    depth_buffer_.Reset();
}

} // namespace hotd3

#endif // HOTD3_HAS_DX11
