#pragma once

#include "VfxCuda.hpp"

#include <d3dcompiler.h>

namespace quaddeck {

// CUDA cannot register the packed 10-bit DXGI texture directly. A uint per
// pixel in a structured buffer preserves all four channels across the bridge.
class VfxPacking {
public:
    bool dispatch(ID3D11DeviceContext* context, bool unpack, ID3D11ShaderResourceView* input,
                  ID3D11UnorderedAccessView* output, UINT width, UINT height) {
        Microsoft::WRL::ComPtr<ID3D11Device> device;
        context->GetDevice(&device);
        if (device.Get() != device_.Get()) {
            pack_.Reset();
            unpack_.Reset();
            device_ = device;
        }
        auto& shader = unpack ? unpack_ : pack_;
        if (!shader && !compile(unpack, shader)) return false;
        context->CSSetShader(shader.Get(), nullptr, 0);
        context->CSSetShaderResources(0, 1, &input);
        context->CSSetUnorderedAccessViews(0, 1, &output, nullptr);
        context->Dispatch((width + 15) / 16, (height + 15) / 16, 1);
        ID3D11UnorderedAccessView* noTarget{};
        ID3D11ShaderResourceView* noSource{};
        context->CSSetUnorderedAccessViews(0, 1, &noTarget, nullptr);
        context->CSSetShaderResources(0, 1, &noSource);
        context->CSSetShader(nullptr, nullptr, 0);
        return true;
    }

private:
    Microsoft::WRL::ComPtr<ID3D11Device> device_;
    Microsoft::WRL::ComPtr<ID3D11ComputeShader> pack_, unpack_;

    bool compile(bool unpack, Microsoft::WRL::ComPtr<ID3D11ComputeShader>& shader) {
        static constexpr char source[] = R"(
#if UNPACK
StructuredBuffer<uint> pixels : register(t0);
RWTexture2D<unorm float4> picture : register(u0);
#else
Texture2D<float4> picture : register(t0);
RWStructuredBuffer<uint> pixels : register(u0);
#endif

[numthreads(16, 16, 1)]
void main(uint3 pos : SV_DispatchThreadID) {
    uint w, h;
    picture.GetDimensions(w, h);
    if (pos.x >= w || pos.y >= h) return;
    uint index = pos.y * w + pos.x;
    const float4 levels = float4(1023, 1023, 1023, 3);
#if UNPACK
    uint p = pixels[index];
    picture[pos.xy] = float4(p & 1023, (p >> 10) & 1023, (p >> 20) & 1023, p >> 30) / levels;
#else
    uint4 p = (uint4)round(picture.Load(int3(pos.xy, 0)) * levels);
    pixels[index] = p.r | (p.g << 10) | (p.b << 20) | (p.a << 30);
#endif
}
)";
        const D3D_SHADER_MACRO macros[] = {{"UNPACK", unpack ? "1" : "0"}, {nullptr, nullptr}};
        Microsoft::WRL::ComPtr<ID3DBlob> code;
        return SUCCEEDED(D3DCompile(source, sizeof(source) - 1, "VfxPacking", macros, nullptr, "main", "cs_5_0",
                                    D3DCOMPILE_ENABLE_STRICTNESS, 0, &code, nullptr)) &&
               SUCCEEDED(device_->CreateComputeShader(code->GetBufferPointer(), code->GetBufferSize(), nullptr, &shader));
    }
};

// One side of a worker queue. capture/present belong to the immediate
// context's thread. read/write belong to the CUDA thread while it owns the slot.
class VfxSurface {
public:
    bool create(ID3D11Device* device, int width, int height, DXGI_FORMAT format, bool output) {
        *this = {};
        if (!device || width <= 0 || height <= 0 ||
            width > D3D11_REQ_TEXTURE2D_U_OR_V_DIMENSION || height > D3D11_REQ_TEXTURE2D_U_OR_V_DIMENSION) return false;
        const auto w = static_cast<UINT>(width);
        const auto h = static_cast<UINT>(height);
        const bool rgb10 = format == DXGI_FORMAT_R10G10B10A2_UNORM;
        format_ = format;
        if (!rgb10 || output) {
            D3D11_TEXTURE2D_DESC d{};
            d.Width = w;
            d.Height = h;
            d.MipLevels = d.ArraySize = d.SampleDesc.Count = 1;
            d.Format = format;
            d.Usage = D3D11_USAGE_DEFAULT;
            if (output) d.BindFlags = D3D11_BIND_SHADER_RESOURCE;
            if (rgb10) d.BindFlags |= D3D11_BIND_UNORDERED_ACCESS;
            if (FAILED(device->CreateTexture2D(&d, nullptr, &texture_))) return false;
            if (output && FAILED(device->CreateShaderResourceView(texture_.Get(), nullptr, &view_))) return false;
            if (rgb10 && FAILED(device->CreateUnorderedAccessView(texture_.Get(), nullptr, &target_))) return false;
        }
        if (rgb10) {
            D3D11_BUFFER_DESC d{};
            d.ByteWidth = w * h * 4;
            d.Usage = D3D11_USAGE_DEFAULT;
            d.BindFlags = output ? D3D11_BIND_SHADER_RESOURCE : D3D11_BIND_UNORDERED_ACCESS;
            d.MiscFlags = D3D11_RESOURCE_MISC_BUFFER_STRUCTURED;
            d.StructureByteStride = 4;
            if (FAILED(device->CreateBuffer(&d, nullptr, &packed_))) return false;
            if (output) {
                if (FAILED(device->CreateShaderResourceView(packed_.Get(), nullptr, &source_))) return false;
            } else if (FAILED(device->CreateUnorderedAccessView(packed_.Get(), nullptr, &target_))) return false;
        }
        device_ = device;
        width_ = w;
        height_ = h;
        return true;
    }

    bool capture(ID3D11DeviceContext* context, ID3D11Texture2D* original, ID3D11ShaderResourceView* view,
                 VfxPacking& packing) {
        if (view_ || !original || !sameDevice(context) || !sameDevice(original)) return false;
        D3D11_TEXTURE2D_DESC d{};
        original->GetDesc(&d);
        if (d.Width != width_ || d.Height != height_ || d.MipLevels != 1 || d.ArraySize != 1 ||
            d.SampleDesc.Count != 1) return false;
        if (!packed_) {
            if (d.Format != format_) return false;
            context->CopyResource(texture_.Get(), original);
            return true;
        }
        if (d.Format != DXGI_FORMAT_R10G10B10A2_UNORM || !view) return false;
        Microsoft::WRL::ComPtr<ID3D11Resource> resource;
        view->GetResource(&resource);
        return resource.Get() == original && packing.dispatch(context, false, view, target_.Get(), width_, height_);
    }

    bool read(VfxCuda& cuda, void* gpu) {
        if (!device_ || view_) return false;
        return packed_ ? cuda.read(packed_.Get(), gpu) : cuda.read(texture_.Get(), gpu);
    }

    bool write(VfxCuda& cuda, void* gpu) {
        if (!device_ || !view_) return false;
        if (!packed_) return cuda.write(gpu, texture_.Get());
        needsUnpack_ = cuda.write(gpu, packed_.Get());
        return needsUnpack_;
    }

    ID3D11ShaderResourceView* present(ID3D11DeviceContext* context, VfxPacking& packing) {
        if (!view_ || !sameDevice(context)) return nullptr;
        if (needsUnpack_) {
            if (!packing.dispatch(context, true, source_.Get(), target_.Get(), width_, height_)) return nullptr;
            needsUnpack_ = false;
        }
        return view_.Get();
    }

private:
    bool sameDevice(ID3D11DeviceChild* child) const {
        if (!child || !device_) return false;
        Microsoft::WRL::ComPtr<ID3D11Device> owner;
        child->GetDevice(&owner);
        return owner.Get() == device_.Get();
    }

    Microsoft::WRL::ComPtr<ID3D11Device> device_;
    Microsoft::WRL::ComPtr<ID3D11Texture2D> texture_;
    Microsoft::WRL::ComPtr<ID3D11Buffer> packed_;
    Microsoft::WRL::ComPtr<ID3D11ShaderResourceView> view_, source_;
    Microsoft::WRL::ComPtr<ID3D11UnorderedAccessView> target_;
    UINT width_{}, height_{};
    DXGI_FORMAT format_{DXGI_FORMAT_UNKNOWN};
    bool needsUnpack_{};
};

} // namespace quaddeck
