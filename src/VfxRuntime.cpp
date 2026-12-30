#include "VfxRuntime.hpp"

#include "BuildInfo.hpp"

#include <windows.h>
#include <bcrypt.h>
#include <winhttp.h>
#include <zlib.h>

#include <algorithm>
#include <array>
#include <chrono>
#include <climits>
#include <cwchar>
#include <system_error>
#include <thread>
#include <utility>

#pragma comment(lib, "bcrypt")

namespace quaddeck::vfxruntime {

namespace {

// How often a file is asked for again without another byte of it arriving.
constexpr int kFruitlessAttempts = 4;
constexpr auto kRetryPause = std::chrono::milliseconds(1000);
// Left free on the disk beside the files themselves.
constexpr std::uint64_t kSpareBytes = 64ull * 1024 * 1024;

struct InternetHandle {
    HINTERNET value{};
    explicit InternetHandle(HINTERNET handle) : value(handle) {}
    ~InternetHandle() { if (value) WinHttpCloseHandle(value); }
    InternetHandle(const InternetHandle&) = delete;
    InternetHandle& operator=(const InternetHandle&) = delete;
};

class Sha256 {
public:
    Sha256() {
        if (!BCRYPT_SUCCESS(BCryptOpenAlgorithmProvider(&algorithm_, BCRYPT_SHA256_ALGORITHM, nullptr, 0)) ||
            !BCRYPT_SUCCESS(BCryptCreateHash(algorithm_, &hash_, nullptr, 0, nullptr, 0, 0))) good_ = false;
    }
    ~Sha256() {
        if (hash_) BCryptDestroyHash(hash_);
        if (algorithm_) BCryptCloseAlgorithmProvider(algorithm_, 0);
    }
    Sha256(const Sha256&) = delete;
    Sha256& operator=(const Sha256&) = delete;

    void add(const unsigned char* data, std::size_t size) {
        good_ = good_ && BCRYPT_SUCCESS(BCryptHashData(hash_, const_cast<PUCHAR>(data), static_cast<ULONG>(size), 0));
    }
    // Empty, and so no file's, when Windows could not hash.
    std::string finish() {
        std::array<unsigned char, 32> digest{};
        if (!good_ || !BCRYPT_SUCCESS(BCryptFinishHash(hash_, digest.data(), static_cast<ULONG>(digest.size()), 0)))
            return {};
        constexpr char digits[] = "0123456789abcdef";
        std::string text;
        for (const auto byte : digest) {
            text.push_back(digits[byte >> 4]);
            text.push_back(digits[byte & 0x0f]);
        }
        return text;
    }

private:
    BCRYPT_ALG_HANDLE algorithm_{};
    BCRYPT_HASH_HANDLE hash_{};
    bool good_{true};
};

// A file being written under its temporary name, removed again unless keep()
// gave it its own.
class PartFile {
public:
    explicit PartFile(const std::filesystem::path& target) : target_(target), part_(target) {
        part_ += L".part";
        handle_ = CreateFileW(part_.c_str(), GENERIC_WRITE, 0, nullptr, CREATE_ALWAYS, FILE_ATTRIBUTE_NORMAL, nullptr);
    }
    ~PartFile() {
        if (handle_ == INVALID_HANDLE_VALUE) return;
        CloseHandle(handle_);
        DeleteFileW(part_.c_str());
    }
    PartFile(const PartFile&) = delete;
    PartFile& operator=(const PartFile&) = delete;

    bool open() const { return handle_ != INVALID_HANDLE_VALUE; }
    bool write(const unsigned char* data, std::size_t size) {
        DWORD written = 0;
        return WriteFile(handle_, data, static_cast<DWORD>(size), &written, nullptr) && written == size;
    }
    bool keep() {
        const bool flushed = FlushFileBuffers(handle_) != 0;
        const DWORD flushError = GetLastError();
        CloseHandle(std::exchange(handle_, INVALID_HANDLE_VALUE));
        if (flushed && MoveFileExW(part_.c_str(), target_.c_str(), MOVEFILE_REPLACE_EXISTING)) return true;
        const DWORD error = flushed ? GetLastError() : flushError;
        DeleteFileW(part_.c_str());
        SetLastError(error);
        return false;
    }

private:
    std::filesystem::path target_, part_;
    HANDLE handle_{INVALID_HANDLE_VALUE};
};

class Inflater {
public:
    Inflater() { good_ = inflateInit2(&stream_, -MAX_WBITS) == Z_OK; }
    ~Inflater() { inflateEnd(&stream_); }
    Inflater(const Inflater&) = delete;
    Inflater& operator=(const Inflater&) = delete;

    bool ended() const { return ended_; }

    // Hands what `data` unpacks to on to `take`, which says false to stop.
    // False when it stopped, or when the bytes are no deflate stream.
    template<class Take>
    bool add(unsigned char* data, std::size_t size, Take take) {
        stream_.next_in = data;
        stream_.avail_in = static_cast<uInt>(size);
        while (good_ && !ended_ && (stream_.avail_in > 0 || stream_.avail_out == 0)) {
            stream_.next_out = output_.data();
            stream_.avail_out = static_cast<uInt>(output_.size());
            const int status = inflate(&stream_, Z_NO_FLUSH);
            ended_ = status == Z_STREAM_END;
            // Z_BUF_ERROR only says there was nothing left to do.
            good_ = ended_ || status == Z_OK || status == Z_BUF_ERROR;
            const std::size_t made = output_.size() - stream_.avail_out;
            if (good_ && made > 0 && !take(output_.data(), made)) return false;
            if (status == Z_BUF_ERROR) break;
        }
        return good_ && stream_.avail_in == 0;
    }

private:
    z_stream stream_{};
    std::vector<unsigned char> output_ = std::vector<unsigned char>(1u << 18);
    bool good_{};
    bool ended_{};
};

std::string narrow(const std::wstring& text) {
    // The names here are this file's own, all ASCII.
    std::string result;
    for (const wchar_t c : text) result.push_back(static_cast<char>(c));
    return result;
}

std::string windowsError(DWORD error) { return "Windows error " + std::to_string(error); }

bool sameFile(const std::filesystem::path& path, const File& file) {
    std::error_code ignored;
    if (std::filesystem::file_size(path, ignored) != file.size || ignored) return false;
    const HANDLE handle = CreateFileW(path.c_str(), GENERIC_READ, FILE_SHARE_READ, nullptr, OPEN_EXISTING,
                                      FILE_FLAG_SEQUENTIAL_SCAN, nullptr);
    if (handle == INVALID_HANDLE_VALUE) return false;
    Sha256 hash;
    std::vector<unsigned char> buffer(1u << 20);
    DWORD read = 0;
    bool whole = false;
    while (ReadFile(handle, buffer.data(), static_cast<DWORD>(buffer.size()), &read, nullptr)) {
        if (read == 0) {
            whole = true;
            break;
        }
        hash.add(buffer.data(), read);
    }
    CloseHandle(handle);
    return whole && hash.finish() == file.sha256;
}

void pause(const Progress& progress) {
    const auto until = std::chrono::steady_clock::now() + kRetryPause;
    while (!progress.cancel && std::chrono::steady_clock::now() < until) {
        std::this_thread::sleep_for(std::chrono::milliseconds(20));
    }
}

class Download {
public:
    Download(HINTERNET connection, std::wstring path, bool secure, Progress& progress)
        : connection_(connection), path_(std::move(path)), secure_(secure), progress_(progress) {}

    Result fetch(const File& file, const std::filesystem::path& target) {
        const std::string name = narrow(file.name);
        PartFile part(target);
        if (!part.open()) return {Failure::Disk, name + ": " + windowsError(GetLastError())};
        Inflater inflater;
        Sha256 hash;
        std::uint64_t received = 0, unpacked = 0;
        Result broken;      // what the last attempt ended with
        int fruitless = 0;
        while (received < file.packed) {
            if (progress_.cancel) return {Failure::Cancelled, name};
            if (fruitless == kFruitlessAttempts) return broken;
            if (fruitless > 0) pause(progress_);
            const std::uint64_t before = received;
            Result writing;
            // A connection that broke off goes on from the byte it reached:
            // the inflater still holds everything before it.
            broken = range(file.offset + received, file.packed - received,
                           [&](unsigned char* data, std::size_t size) {
                received += size;
                progress_.done += size;
                const bool taken = inflater.add(data, size, [&](const unsigned char* made, std::size_t length) {
                    unpacked += length;
                    // More than the file can be: not it, and not to fill the disk with.
                    if (unpacked > file.size) return false;
                    hash.add(made, length);
                    if (part.write(made, length)) return true;
                    const DWORD error = GetLastError();
                    writing = {error == ERROR_DISK_FULL || error == ERROR_HANDLE_DISK_FULL ? Failure::NoSpace
                                                                                          : Failure::Disk,
                               windowsError(error)};
                    return false;
                });
                if (!taken && writing.failure == Failure::None)
                    writing = {Failure::Damaged, "the package's bytes do not unpack"};
                return taken;
            });
            if (writing.failure != Failure::None) return {writing.failure, name + ": " + writing.detail};
            if (progress_.cancel) return {Failure::Cancelled, name};
            broken.detail = name + ": " + broken.detail;
            if (broken.failure == Failure::Server) return broken;
            fruitless = received > before ? 1 : fruitless + 1;
        }
        if (!inflater.ended() || unpacked != file.size || hash.finish() != file.sha256)
            return {Failure::Damaged, name + ": not the file NVIDIA published"};
        if (!part.keep()) return {Failure::Disk, name + ": " + windowsError(GetLastError())};
        return {};
    }

private:
    // Asks for `size` bytes of the package from `offset` and hands them to
    // `take` as they arrive, never more. Failure::Network is worth another
    // attempt; None when `take` stopped it or all of them came.
    template<class Take>
    Result range(std::uint64_t offset, std::uint64_t size, Take take) {
        const auto network = [](const char* step) {
            return Result{Failure::Network, std::string(step) + ", " + windowsError(GetLastError())};
        };
        InternetHandle request(WinHttpOpenRequest(connection_, L"GET", path_.c_str(), nullptr, WINHTTP_NO_REFERER,
                                                  WINHTTP_DEFAULT_ACCEPT_TYPES, secure_ ? WINHTTP_FLAG_SECURE : 0));
        if (!request.value) return network("opening the request");
        const std::wstring header = L"Range: bytes=" + std::to_wstring(offset) + L"-" +
                                    std::to_wstring(offset + size - 1) + L"\r\n";
        if (!WinHttpSendRequest(request.value, header.c_str(), static_cast<DWORD>(header.size()),
                                WINHTTP_NO_REQUEST_DATA, 0, 0, 0)) return network("connecting");
        if (!WinHttpReceiveResponse(request.value, nullptr)) return network("waiting for the answer");
        DWORD status = 0, length = sizeof(status);
        if (!WinHttpQueryHeaders(request.value, WINHTTP_QUERY_STATUS_CODE | WINHTTP_QUERY_FLAG_NUMBER,
                                 WINHTTP_HEADER_NAME_BY_INDEX, &status, &length, WINHTTP_NO_HEADER_INDEX))
            return network("reading the answer");
        // 200 is the whole package from its start: not what was asked for.
        if (status != HTTP_STATUS_PARTIAL_CONTENT) {
            const bool passing = status == 429 || status >= 500;
            return {passing ? Failure::Network : Failure::Server, "HTTP " + std::to_string(status)};
        }
        while (size > 0) {
            if (progress_.cancel) return {};
            DWORD read = 0;
            if (!WinHttpReadData(request.value, buffer_.data(),
                                 static_cast<DWORD>(std::min<std::uint64_t>(size, buffer_.size())), &read))
                return network("receiving");
            if (read == 0) return {Failure::Network, "the connection ended early"};
            size -= read;
            if (!take(buffer_.data(), static_cast<std::size_t>(read))) return {};
        }
        return {};
    }

    HINTERNET connection_;
    std::wstring path_;
    bool secure_;
    Progress& progress_;
    std::vector<unsigned char> buffer_ = std::vector<unsigned char>(1u << 17);
};

}  // namespace

const Package& nvidiaPackage() {
    static const Package package{
        L"https://pypi.nvidia.com/nvidia-vfx/nvidia_vfx-0.2.1.0-cp312-abi3-win_amd64.whl",
        {
            {L"libs\\cudart64_12.dll", 88177, 182129, 584304,
             "3e9946360ba7b0e7bd730d77e4ca95a5977124a9ddc7cbdf1c57b66a871e91ce"},
            {L"libs\\NVCVImage.dll", 197938289, 466628, 3118192,
             "b3ec1993e8393970ed19f7e34a9851560dea46659376ee9296a57a7e820337d8"},
            {L"libs\\nvngx_truehdr.dll", 198404975, 2046834, 3760752,
             "a7991d800d579adf1d89311f65a508f42c7dc6a5f4a20b43d543f86dc84933e9"},
            {L"libs\\nvngx_vsr.dll", 200451863, 48925670, 59122288,
             "882a373e6f655f7e4dbcfd38773cf6e1c0f78345ed5bf87e9fd641c8d99433ab"},
            {L"libs\\nvngxruntime.dll", 249377590, 44170, 83568,
             "9afea42596924cf2a50b30d186e88441299e977b8a8d4929453bd3bdcdd92119"},
            {L"libs\\nvVFXTrueHDR.dll", 249421817, 22673, 42608,
             "445715331ee483e0f79b9dc839d0499bad5eafa4e3bcaa61a01110859ceef384"},
            {L"libs\\nvVFXVideoFrameGeneration.dll", 249444560, 186232500, 208202352,
             "1101955d455314ee7ed268d65c7351d40277b7232afde28518d2d91c256a3a56"},
            {L"libs\\nvVFXVideoSuperRes.dll", 435677123, 22541, 42096,
             "9c9ff3f7811d74921d31b78654f5cd285ce4aa9bcb41c8fa23fb7fed446f12f1"},
            {L"libs\\NVVideoEffects.dll", 435699723, 52546, 105072,
             "c0c6df9719de374df252fa43532f08c7e0d5e29bee30672ee552de0566c1331f"},
            // NVIDIA's terms go wherever its files do.
            {L"licenses\\NVIDIA-Open-Model-License-Agreements-24-10-2025.pdf", 435756989, 74925, 79005,
             "4d2fb590aa9b30c47f2058bff17291df7fa2aa0c1bd775a20703da9bb267cfab"},
            {L"licenses\\NVIDIA-Software-License-Agreement-2025.05.05.pdf", 435832040, 179413, 186823,
             "887d7381eed7cd2e6d9fbfa9c9bbda4e32df20bf506cff79dc5c8dae20ccc531"},
            {L"licenses\\product-specific-terms-for-nvidia-ai-products-2025.05.05.pdf", 436011591, 64041, 66627,
             "5c755ab1145deb6ce422c2d376f4c3adb55da9f6f2492f35e6d4759e7e3e5499"},
            {L"licenses\\ThirdPartyLicenses_VFX_SDK.txt", 436075740, 521802, 1383377,
             "207b323c79c8d73a1570378597b77dd6ce15d05d0391d9c4d1aef628490bbe70"},
            {L"licenses\\THIRD_PARTY.md", 436597634, 4697, 13449,
             "079c2cec811e34bbe321cd66578c7f1092c68550a5d0bfc5edd96f02e8fe68b8"},
        }};
    return package;
}

std::uint64_t packedSize(const Package& package) {
    std::uint64_t total = 0;
    for (const auto& file : package.files) total += file.packed;
    return total;
}

std::uint64_t unpackedSize(const Package& package) {
    std::uint64_t total = 0;
    for (const auto& file : package.files) total += file.size;
    return total;
}

bool installed(const std::filesystem::path& folder, const Package& package) {
    return !folder.empty() && !package.files.empty() &&
        std::all_of(package.files.begin(), package.files.end(), [&](const File& file) {
            std::error_code error;
            const auto size = std::filesystem::file_size(folder / file.name, error);
            return !error && size == file.size;
        });
}

bool hasLibraries(const std::filesystem::path& folder, const Package& package) {
    return !folder.empty() && !package.files.empty() &&
        std::all_of(package.files.begin(), package.files.end(), [&](const File& file) {
            std::error_code error;
            return !file.name.starts_with(L"libs\\") || std::filesystem::is_regular_file(folder / file.name, error);
        });
}

std::filesystem::path besideExecutable() {
    std::wstring path(32768, L'\0');
    const DWORD length = GetModuleFileNameW(nullptr, path.data(), static_cast<DWORD>(path.size()));
    if (length == 0 || length >= path.size()) return {};
    path.resize(length);
    return std::filesystem::path(path).parent_path() / L"nvvfx";
}

Result install(const Package& package, const std::filesystem::path& folder, Progress& progress) {
    progress.done = 0;
    std::vector<const File*> missing;
    std::uint64_t needed = kSpareBytes;
    for (const auto& file : package.files) {
        if (progress.cancel) return {Failure::Cancelled, {}};
        const auto target = folder / file.name;
        std::error_code error;
        std::filesystem::create_directories(target.parent_path(), error);
        if (error) return {Failure::Disk, "creating the folder: " + windowsError(static_cast<DWORD>(error.value()))};
        if (sameFile(target, file)) {
            progress.done += file.packed;
        } else {
            missing.push_back(&file);
            needed += file.size;
        }
    }
    if (missing.empty()) return {};
    std::error_code error;
    const auto space = std::filesystem::space(folder, error);
    if (!error && space.available < needed)
        return {Failure::NoSpace, std::to_string(space.available) + " bytes free, " + std::to_string(needed) + " needed"};

    URL_COMPONENTS parts{sizeof(parts)};
    wchar_t host[256]{}, path[1024]{};
    parts.lpszHostName = host;
    parts.dwHostNameLength = static_cast<DWORD>(std::size(host));
    parts.lpszUrlPath = path;
    parts.dwUrlPathLength = static_cast<DWORD>(std::size(path));
    if (!WinHttpCrackUrl(package.url.c_str(), static_cast<DWORD>(package.url.size()), 0, &parts))
        return {Failure::Server, "the package's address: " + windowsError(GetLastError())};
    // Unlike Emby's requests, this goes to the internet, so by the
    // proxy Windows is set to. No header says more than QuadDeck's version.
    InternetHandle session(WinHttpOpen(buildUserAgentWide().c_str(), WINHTTP_ACCESS_TYPE_AUTOMATIC_PROXY,
                                       WINHTTP_NO_PROXY_NAME, WINHTTP_NO_PROXY_BYPASS, 0));
    if (!session.value) return {Failure::Network, "opening WinHTTP, " + windowsError(GetLastError())};
    WinHttpSetTimeouts(session.value, 10000, 10000, 15000, 15000);
    InternetHandle connection(WinHttpConnect(session.value, host, parts.nPort, 0));
    if (!connection.value) return {Failure::Network, "connecting, " + windowsError(GetLastError())};

    Download download(connection.value, path, parts.nScheme == INTERNET_SCHEME_HTTPS, progress);
    for (const auto* file : missing) {
        auto result = download.fetch(*file, folder / file->name);
        if (result.failure != Failure::None) return result;
    }
    return {};
}

}  // namespace quaddeck::vfxruntime
