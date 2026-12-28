#pragma once

#include <bit>
#include <cstddef>
#include <filesystem>
#include <mutex>
#include <string>
#include <type_traits>
#include <utility>
#include <vector>

#include <d3d11.h>
#include <wrl/client.h>

namespace quaddeck {

// Owned by the effects thread, together with a fixed set of D3D scratch
// resources. Registrations keep the resources alive. Mapped addresses, unlike
// registrations, are only valid for the duration of a single transfer.
class VfxCuda {
public:
    explicit VfxCuda(std::recursive_mutex& mutex) : deviceMutex_(mutex) {}
    ~VfxCuda() { close(); }
    VfxCuda(const VfxCuda&) = delete;
    VfxCuda& operator=(const VfxCuda&) = delete;

    bool open(const std::filesystem::path& dllDir, ID3D11Device* device, int width, int height) {
        close();
        error_.clear();
        if (!device || width <= 0 || height <= 0 ||
            width > D3D11_REQ_TEXTURE2D_U_OR_V_DIMENSION || height > D3D11_REQ_TEXTURE2D_U_OR_V_DIMENSION)
            return fail("Invalid CUDA frame dimensions or device");
        if (!dllDir.is_absolute() || dllDir.native().find(L'\0') != std::wstring::npos)
            return fail("Invalid CUDA runtime directory");
        const auto path = dllDir / L"cudart64_12.dll";
        module_ = LoadLibraryExW(path.c_str(), nullptr, LOAD_LIBRARY_SEARCH_DLL_LOAD_DIR | LOAD_LIBRARY_SEARCH_SYSTEM32);
        if (!module_) return fail("Cannot load CUDA runtime (Windows error " + std::to_string(GetLastError()) + ")");
        if (!bind(getDevice_, "cudaD3D11GetDevice") || !bind(setDevice_, "cudaSetDevice") ||
            !bind(errorText_, "cudaGetErrorString") || !bind(malloc_, "cudaMalloc") || !bind(free_, "cudaFree") ||
            !bind(register_, "cudaGraphicsD3D11RegisterResource") || !bind(unregister_, "cudaGraphicsUnregisterResource") ||
            !bind(map_, "cudaGraphicsMapResources") || !bind(unmap_, "cudaGraphicsUnmapResources") ||
            !bind(getArray_, "cudaGraphicsSubResourceGetMappedArray") ||
            !bind(getPointer_, "cudaGraphicsResourceGetMappedPointer") ||
            !bind(fromArray_, "cudaMemcpy2DFromArray") || !bind(toArray_, "cudaMemcpy2DToArray") ||
            !bind(copy_, "cudaMemcpy") || !bind(sync_, "cudaStreamSynchronize")) return false;

        Microsoft::WRL::ComPtr<IDXGIDevice> dxgi;
        Microsoft::WRL::ComPtr<IDXGIAdapter> adapter;
        int index = -1;
        {
            std::scoped_lock lock(deviceMutex_);
            if (FAILED(device->QueryInterface(IID_PPV_ARGS(&dxgi))) || FAILED(dxgi->GetAdapter(&adapter)))
                return fail("Cannot identify D3D11 adapter");
            if (!check(getDevice_(&index, adapter.Get()), "cudaD3D11GetDevice")) return false;
        }
        if (!check(setDevice_(index), "cudaSetDevice")) return false;
        ordinal_ = index;
        device_ = device;
        width_ = static_cast<UINT>(width);
        height_ = static_cast<UINT>(height);
        return true;
    }

    int ordinal() const { return ordinal_; }
    std::string error() const { return error_; }

    void* allocate() {
        error_.clear();
        if (!device_) {
            fail("CUDA is not initialized");
            return nullptr;
        }
        allocations_.push_back(nullptr);
        const int status = malloc_(&allocations_.back(), bytes());
        if (status) {
            allocations_.pop_back();
            check(status, "cudaMalloc");
            return nullptr;
        }
        return allocations_.back();
    }

    bool read(ID3D11Texture2D* staging, void* gpu) { return transfer(staging, gpu, false); }
    bool write(void* gpu, ID3D11Texture2D* staging) { return transfer(staging, gpu, true); }
    bool read(ID3D11Buffer* staging, void* gpu) { return transfer(staging, gpu, false); }
    bool write(void* gpu, ID3D11Buffer* staging) { return transfer(staging, gpu, true); }

private:
    std::recursive_mutex& deviceMutex_;
    struct Resource;
    struct Array;
    struct Stream;
    static constexpr int deviceToDevice = 3;
    static constexpr UINT sharedFlags = D3D11_RESOURCE_MISC_SHARED | D3D11_RESOURCE_MISC_SHARED_KEYEDMUTEX |
                                        D3D11_RESOURCE_MISC_SHARED_NTHANDLE;
    struct Registration {
        ID3D11Resource* d3d{};
        Resource* cuda{};
        bool mapped{};
    };

    HMODULE module_{};
    int ordinal_{-1};
    Microsoft::WRL::ComPtr<ID3D11Device> device_;
    UINT width_{}, height_{};
    std::string error_;
    std::vector<Registration> registrations_;
    std::vector<void*> allocations_;

    int (WINAPI *getDevice_)(int*, IDXGIAdapter*){};
    int (WINAPI *setDevice_)(int){};
    const char* (WINAPI *errorText_)(int){};
    int (WINAPI *malloc_)(void**, size_t){};
    int (WINAPI *free_)(void*){};
    int (WINAPI *register_)(Resource**, ID3D11Resource*, unsigned){};
    int (WINAPI *unregister_)(Resource*){};
    int (WINAPI *map_)(int, Resource**, Stream*){};
    int (WINAPI *unmap_)(int, Resource**, Stream*){};
    int (WINAPI *getArray_)(Array**, Resource*, unsigned, unsigned){};
    int (WINAPI *getPointer_)(void**, size_t*, Resource*){};
    int (WINAPI *fromArray_)(void*, size_t, const Array*, size_t, size_t, size_t, size_t, int){};
    int (WINAPI *toArray_)(Array*, size_t, size_t, const void*, size_t, size_t, size_t, int){};
    int (WINAPI *copy_)(void*, const void*, size_t, int){};
    int (WINAPI *sync_)(Stream*){};

    size_t bytes() const { return size_t{width_} * height_ * 4; }

    bool fail(std::string message) {
        error_ = std::move(message);
        return false;
    }

    template<class F>
    bool bind(F& fn, const char* name) {
        fn = std::bit_cast<F>(GetProcAddress(module_, name));
        return fn || fail(std::string("Missing CUDA function ") + name);
    }

    bool check(int status, const char* operation) {
        if (!status) return true;
        const char* reason = errorText_(status);
        return fail(std::string(operation) + " failed (" + std::to_string(status) + ") " + (reason ? reason : ""));
    }

    void close() {
        if (!registrations_.empty()) {
            std::scoped_lock lock(deviceMutex_);
            for (auto& r : registrations_) {
                if (r.mapped) unmap_(1, &r.cuda, nullptr);
                unregister_(r.cuda);
            }
            registrations_.clear();
        }
        for (auto ptr : allocations_) free_(ptr);
        allocations_.clear();
        device_.Reset();
        ordinal_ = -1;
        if (module_) FreeLibrary(module_);
        module_ = nullptr;
    }

    bool compatible(ID3D11Texture2D* texture) const {
        D3D11_TEXTURE2D_DESC d{};
        texture->GetDesc(&d);
        return d.Width == width_ && d.Height == height_ && d.MipLevels == 1 && d.ArraySize == 1 &&
               d.SampleDesc.Count == 1 && d.Usage == D3D11_USAGE_DEFAULT && !(d.MiscFlags & sharedFlags) &&
               (d.Format == DXGI_FORMAT_B8G8R8A8_UNORM || d.Format == DXGI_FORMAT_R8G8B8A8_UNORM);
    }

    bool compatible(ID3D11Buffer* buffer) const {
        D3D11_BUFFER_DESC d{};
        buffer->GetDesc(&d);
        return d.ByteWidth >= bytes() && d.Usage == D3D11_USAGE_DEFAULT && !(d.MiscFlags & sharedFlags);
    }

    template<class T>
    Registration* registration(T* resource) {
        for (auto& r : registrations_) if (r.d3d == resource) return &r;
        Microsoft::WRL::ComPtr<ID3D11Device> owner;
        resource->GetDevice(&owner);
        if (owner.Get() != device_.Get() || !compatible(resource)) {
            fail("Incompatible CUDA staging resource");
            return nullptr;
        }
        auto& r = registrations_.emplace_back();
        r.d3d = resource;
        const int status = register_(&r.cuda, resource, 0);
        if (status) {
            registrations_.pop_back();
            check(status, "cudaGraphicsD3D11RegisterResource");
            return nullptr;
        }
        return &r;
    }

    template<class T>
    bool transfer(T* resource, void* gpu, bool writing) {
        error_.clear();
        if (!device_ || !resource || !gpu) return fail("Invalid CUDA transfer");
        // CUDA interop can submit work through the same immediate context as
        // D3D11VA and Present. Inference and stream waits stay outside this lock.
        // NvVFX_Run queues work on the default stream. A synchronous copy
        // inside the mutex must not make rendering wait for that work too.
        if (!check(sync_(nullptr), "CUDA inference")) return false;
        std::unique_lock lock(deviceMutex_);
        auto* r = registration(resource);
        if (!r) return false;
        if (r->mapped) return fail("CUDA resource is still mapped");
        if (!check(map_(1, &r->cuda, nullptr), "cudaGraphicsMapResources")) return false;
        r->mapped = true;
        int status{};
        if constexpr (std::is_same_v<T, ID3D11Texture2D>) {
            Array* array{};
            status = getArray_(&array, r->cuda, 0, 0);
            const size_t pitch = size_t{width_} * 4;
            if (!status) status = writing
                ? toArray_(array, 0, 0, gpu, pitch, pitch, height_, deviceToDevice)
                : fromArray_(gpu, pitch, array, 0, 0, pitch, height_, deviceToDevice);
        } else {
            void* buffer{};
            size_t size{};
            status = getPointer_(&buffer, &size, r->cuda);
            if (!status && size < bytes()) status = 1;
            if (!status) status = writing ? copy_(buffer, gpu, bytes(), deviceToDevice)
                                          : copy_(gpu, buffer, bytes(), deviceToDevice);
        }
        const int unmapStatus = unmap_(1, &r->cuda, nullptr);
        r->mapped = unmapStatus != 0;
        lock.unlock();
        const int syncStatus = sync_(nullptr);
        return check(unmapStatus, "cudaGraphicsUnmapResources") &&
               check(status, writing ? "CUDA write" : "CUDA read") &&
               check(syncStatus, "cudaStreamSynchronize");
    }
};

} // namespace quaddeck
