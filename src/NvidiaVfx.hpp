#pragma once

#include <windows.h>
#include <dxgiformat.h>

#include <array>
#include <bit>
#include <climits>
#include <filesystem>
#include <string>
#include <utility>

namespace quaddeck {

// Optional NVIDIA Video Effects 1.3 C API. The worker owns the current CUDA
// device and the packed buffers. All inference finishes on the calling thread.
class NvidiaVfx {
public:
    NvidiaVfx() = default;
    ~NvidiaVfx() { close(); }
    NvidiaVfx(const NvidiaVfx&) = delete;
    NvidiaVfx& operator=(const NvidiaVfx&) = delete;

    bool open(const std::filesystem::path& dllDir, int cudaDevice, int width, int height,
              bool rgb10, bool wantVfg, bool wantDenoise) {
        close();
        error_.clear();
        if (!wantVfg && !wantDenoise) return false;
        if (!dllDir.is_absolute() || width <= 0 || width > INT_MAX / 4 || height <= 0 || cudaDevice < 0) {
            error_ = "Invalid VFX configuration";
            return false;
        }
        width_ = static_cast<unsigned>(width);
        height_ = static_cast<unsigned>(height);
        if (!load(images_, dllDir, "NVCVImage.dll") ||
            !load(core_, dllDir, "NVVideoEffects.dll") || !bindApi()) return false;
        const auto format = rgb10 ? DXGI_FORMAT_R10G10B10A2_UNORM : DXGI_FORMAT_B8G8R8A8_UNORM;
        if (!check(fromDxgi_(format, &format_, &type_, &layout_), "Pixel format") ||
            !check(setS32_(nullptr, "GPU", cudaDevice), "GPU")) return false;
        for (auto& image : descriptors_) {
            // Have NvCV allocate its own opaque descriptor. Drop its initial
            // 1-pixel CPU buffer before wrapping a borrowed CUDA pointer.
            if (!check(createImage_(1, 1, format_, type_, layout_, 0, 1, &image), "Image descriptor"))
                return false;
            deallocImage_(image);
        }
        if (wantVfg && load(vfgModule_, dllDir, "nvVFXVideoFrameGeneration.dll")) {
            if (!create(vfg_, "VideoFrameGeneration") ||
                !check(setU32_(vfg_, "InputWidth", width_), "VFG width") ||
                !check(setU32_(vfg_, "InputHeight", height_), "VFG height") ||
                !check(setU32_(vfg_, "Mode", 1), "VFG Medium") ||
                !check(setU32_(vfg_, "AutomaticShotChangeDetectionEnabled", 1), "VFG shot detection") ||
                !check(loadEffect_(vfg_), "VFG load") ||
                !check(setU32_(vfg_, "FrameMultiplier", 0), "VFG timestep mode")) disable(vfg_);
        }
        if (wantDenoise && load(ngxModule_, dllDir, "nvngx_vsr.dll") &&
            load(vsrModule_, dllDir, "nvVFXVideoSuperRes.dll")) {
            if (!create(vsr_, "VideoSuperRes") ||
                !check(setU32_(vsr_, "ImageEncodingMode", rgb10 ? 1u : 0u), "VSR encoding") ||
                !check(setU32_(vsr_, "QualityLevel", 9), "VSR Denoise Medium") ||
                !check(loadEffect_(vsr_), "VSR load")) disable(vsr_);
        }
        return hasVfg() || hasDenoise();
    }

    bool denoise(void* input, void* output) {
        if (!vsr_ || !input || !output || input == output) return false;
        if (bindImage(vsr_, "SrcImage0", descriptors_[3], input) &&
            bindImage(vsr_, "DstImage0", descriptors_[4], output) &&
            check(run_(vsr_, 0), "VSR denoise")) return true;
        disable(vsr_);
        return false;
    }

    bool generate(void* a, void* b, float t, void* output) {
        if (!vfg_ || !a || !b || !output || a == output || b == output || !(t > 0 && t < 1)) return false;
        // VFG must see both inputs re-registered even when a reused buffer
        // happens to be at the same address as a previous pair.
        if (bindImage(vfg_, "SrcImage0", descriptors_[0], a) &&
            bindImage(vfg_, "SrcImage1", descriptors_[1], b) &&
            bindImage(vfg_, "DstImage0", descriptors_[2], output) &&
            check(setF32_(vfg_, "Timestep", t), "VFG timestep") &&
            check(run_(vfg_, 0), "VFG interpolate")) return true;
        disable(vfg_);
        return false;
    }

    std::string error() const { return error_; }
    bool hasVfg() const { return vfg_ != nullptr; }
    bool hasDenoise() const { return vsr_ != nullptr; }

private:
    struct Image;
    struct Effect;

    bool load(HMODULE& module, const std::filesystem::path& dir, const char* name) {
        module = LoadLibraryExW((dir / name).c_str(), nullptr,
                                LOAD_LIBRARY_SEARCH_DLL_LOAD_DIR | LOAD_LIBRARY_SEARCH_SYSTEM32);
        if (module) return true;
        const DWORD code = GetLastError();
        error_ = std::string(name) + " load failed (" + std::to_string(code) + ")";
        return false;
    }

    template<class Function>
    bool bind(HMODULE module, const char* name, Function& function) {
        function = std::bit_cast<Function>(GetProcAddress(module, name));
        if (function) return true;
        error_ = std::string("Missing VFX entry point ") + name;
        return false;
    }

    bool bindApi() {
        return bind(images_, "NvCVImage_FromD3DFormat", fromDxgi_) &&
               bind(images_, "NvCVImage_Create", createImage_) &&
               bind(images_, "NvCVImage_Dealloc", deallocImage_) &&
               bind(images_, "NvCVImage_Destroy", destroyImage_) &&
               bind(images_, "NvCVImage_Init", initImage_) &&
               bind(images_, "NvCV_GetErrorStringFromCode", errorText_) &&
               bind(core_, "NvVFX_CreateEffect", createEffect_) &&
               bind(core_, "NvVFX_DestroyEffect", destroyEffect_) &&
               bind(core_, "NvVFX_SetCudaStream", setStream_) &&
               bind(core_, "NvVFX_SetS32", setS32_) &&
               bind(core_, "NvVFX_SetU32", setU32_) &&
               bind(core_, "NvVFX_SetF32", setF32_) &&
               bind(core_, "NvVFX_SetImage", setImage_) &&
               bind(core_, "NvVFX_Load", loadEffect_) &&
               bind(core_, "NvVFX_Run", run_);
    }

    bool check(int status, const char* operation) {
        if (status == 0) return true;
        const auto* detail = errorText_(status);
        error_ = std::string(operation) + " (" + std::to_string(status) + ") " + (detail ? detail : "");
        return false;
    }

    bool create(Effect*& effect, const char* name) {
        return check(createEffect_(name, &effect), name) &&
               check(setStream_(effect, "CudaStream", nullptr), "CUDA stream");
    }

    bool bindImage(Effect* effect, const char* name, Image* image, void* buffer) {
        constexpr unsigned cudaMemory = 1;
        return check(initImage_(image, width_, height_, static_cast<int>(width_) * 4, buffer,
                                format_, type_, layout_, cudaMemory), "VFX CUDA image") &&
               check(setImage_(effect, name, image), name);
    }

    void disable(Effect*& effect) noexcept {
        if (effect) destroyEffect_(std::exchange(effect, nullptr));
    }

    void close() noexcept {
        disable(vsr_);
        disable(vfg_);
        for (auto& image : descriptors_) {
            if (image) destroyImage_(std::exchange(image, nullptr));
        }
        for (auto* module : {&vsrModule_, &ngxModule_, &vfgModule_, &core_, &images_}) {
            if (*module) FreeLibrary(std::exchange(*module, nullptr));
        }
    }

    HMODULE images_{}, core_{}, vfgModule_{}, ngxModule_{}, vsrModule_{};
    Effect* vfg_{};
    Effect* vsr_{};
    std::array<Image*, 5> descriptors_{};
    std::string error_;
    unsigned width_{}, height_{};
    int format_{}, type_{};
    unsigned char layout_{};

    int (*fromDxgi_)(DXGI_FORMAT, int*, int*, unsigned char*){};
    int (*createImage_)(unsigned, unsigned, int, int, unsigned, unsigned, unsigned, Image**){};
    void (*deallocImage_)(Image*){};
    void (*destroyImage_)(Image*){};
    int (*initImage_)(Image*, unsigned, unsigned, int, void*, int, int, unsigned, unsigned){};
    const char* (*errorText_)(int){};
    int (*createEffect_)(const char*, Effect**){};
    void (*destroyEffect_)(Effect*){};
    int (*setStream_)(Effect*, const char*, void*){};
    int (*setS32_)(Effect*, const char*, int){};
    int (*setU32_)(Effect*, const char*, unsigned){};
    int (*setF32_)(Effect*, const char*, float){};
    int (*setImage_)(Effect*, const char*, Image*){};
    int (*loadEffect_)(Effect*){};
    int (*run_)(Effect*, int){};
};

} // namespace quaddeck
