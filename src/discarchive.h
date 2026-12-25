#pragma once
#include <cstdint>
#include <memory>
#include <string>
#include <vector>

namespace axcdi {
/** An ISO9660 file and the extents containing its data. */
struct Entry {
    struct Extent { std::uint32_t sector, size; bool cdda; };
    std::wstring path, filename;
    std::uint64_t size, timestamp;
    int track;
    std::vector<Extent> extents;
    bool audio = false;
    bool wholeTrack = false;
};

class Archive {
public:
    explicit Archive(const std::wstring& path);
    ~Archive();
    const std::vector<Entry>& entries() const;
    // The sink returns false to stop extraction.
    using Sink = bool (*)(void*, const std::uint8_t*, std::size_t);
    bool extract(std::size_t index, Sink sink, void* context);
private:
    struct Impl;
    std::unique_ptr<Impl> impl_;
};
}
