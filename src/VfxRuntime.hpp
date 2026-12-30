#pragma once

// NVIDIA's own files for frame generation and AI denoise (NvidiaVfx,
// VfxCuda). QuadDeck ships none of them: F5 > Picture downloads them from
// NVIDIA's package index into the user's folder, beside settings.qconfig, so
// a new QuadDeck in another folder finds them again.
//
// They are inside one package, a zip of 416 MiB of which these are half.
// The index answers a request for a range of it, and a published package
// never changes, so where each file's compressed bytes lie in it is written
// down here and only those are asked for. Each file's hash is NVIDIA's, from
// the package's own list: nothing else is ever put in place.

#include <atomic>
#include <cstdint>
#include <filesystem>
#include <string>
#include <vector>

namespace quaddeck::vfxruntime {

struct File {
    // Under the folder of the runtime: libs\ or licenses\.
    std::wstring name;
    // Its raw deflate stream in the package, and what it unpacks to.
    std::uint64_t offset{};
    std::uint64_t packed{};
    std::uint64_t size{};
    std::string sha256;
};

struct Package {
    std::wstring url;
    std::vector<File> files;
};

// The version this QuadDeck was tried with. A newer one is another address,
// other places and other hashes: change them together.
const Package& nvidiaPackage();

std::uint64_t packedSize(const Package& package);
std::uint64_t unpackedSize(const Package& package);

// Every file of the package is there at its size: what a finished download
// left, of this version.
bool installed(const std::filesystem::path& folder, const Package& package);
// The libraries are all there, of whatever version: a folder somebody filled
// by hand, as the 2.0.0 README says to.
bool hasLibraries(const std::filesystem::path& folder, const Package& package);

// nvvfx beside QuadDeck.exe; empty when Windows does not say where that is.
std::filesystem::path besideExecutable();

// Shared by the thread that downloads and the window thread.
struct Progress {
    // Of packedSize: what has arrived, or was there already.
    std::atomic<std::uint64_t> done{};
    std::atomic<bool> cancel{};
};

enum class Failure {
    None,
    Cancelled,
    NoSpace,    // the disk has less room than the files take
    Disk,       // a file could not be written or put in place
    Network,    // no connection, or it kept breaking off
    Server,     // an answer, but not the bytes asked for
    Damaged,    // the bytes were not the file they should be
};

struct Result {
    Failure failure{Failure::None};
    // For the log: which file, and what Windows or the server said.
    std::string detail;
};

// Downloads what `folder` does not have yet, on the calling thread. A file
// is written under another name and takes its own only once its size and hash
// are right, so a run cut short leaves whole files, which the next one does
// not ask for again.
Result install(const Package& package, const std::filesystem::path& folder, Progress& progress);

}  // namespace quaddeck::vfxruntime
