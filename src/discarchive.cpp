#include "discarchive.h"
#include <windows.h>
#include <mirage/mirage.h>
#include <algorithm>
#include <array>
#include <cstring>
#include <filesystem>
#include <limits>
#include <mutex>
#include <set>
#include <stdexcept>

namespace axcdi {
MirageDisc* loadGdi(MirageContext* context, const std::wstring& path);
namespace {
struct Unref { void operator()(void* p) const { g_object_unref(p); } };
template<class T> using Object = std::unique_ptr<T, Unref>;
constexpr unsigned blockSize = 2048;
constexpr unsigned audioBlockSize = 2352;
constexpr unsigned waveHeaderSize = 44;

std::array<std::uint8_t, waveHeaderSize> waveHeader(std::uint32_t pcmSize) {
    std::array<std::uint8_t, waveHeaderSize> header{};
    std::memcpy(header.data(), "RIFF", 4);
    std::memcpy(header.data()+8, "WAVEfmt ", 8);
    std::memcpy(header.data()+36, "data", 4);
    const auto put = [&](unsigned offset, std::uint32_t value, unsigned bytes) {
        for (unsigned i = 0; i < bytes; ++i) header[offset+i] = std::uint8_t(value >> (8*i));
    };
    put(4, pcmSize+36, 4);
    put(16, 16, 4);
    put(20, 1, 2);
    put(22, 2, 2);
    put(24, 44100, 4);
    put(28, 176400, 4);
    put(32, 4, 2);
    put(34, 16, 2);
    put(40, pcmSize, 4);
    return header;
}

std::uint32_t le32(const guint8* p) {
    return p[0] | (std::uint32_t(p[1]) << 8) | (std::uint32_t(p[2]) << 16) |
           (std::uint32_t(p[3]) << 24);
}

std::uint64_t timestamp(const guint8* p) {
    SYSTEMTIME date{WORD(1900+p[0]), p[1], 0, p[2], p[3], p[4], p[5], 0};
    FILETIME ft{};
    const int offset = p[6] < 128 ? p[6] : int(p[6])-256;
    if (offset < -48 || offset > 52 || !SystemTimeToFileTime(&date, &ft)) return 0;
    ULARGE_INTEGER ticks{};
    ticks.LowPart = ft.dwLowDateTime;
    ticks.HighPart = ft.dwHighDateTime;
    auto seconds = std::int64_t(ticks.QuadPart / 10000000) - 11644473600LL - offset*900;
    return seconds > 0 ? std::uint64_t(seconds) : 0;
}

std::wstring nameOf(const guint8* p, unsigned length, bool joliet) {
    std::wstring name;
    if (joliet) {
        for (unsigned i = 0; i+1 < length; i += 2) name += wchar_t(p[i]*256+p[i+1]);
    } else {
        const auto* bytes = reinterpret_cast<const char*>(p);
        name.resize(MultiByteToWideChar(CP_ACP, 0, bytes, length, nullptr, 0));
        if (!name.empty()) MultiByteToWideChar(CP_ACP, 0, bytes, length, name.data(), name.size());
    }
    if (auto semi = name.rfind(L';'); semi != name.npos &&
        name.find_first_not_of(L"0123456789", semi+1) == name.npos) name.resize(semi);
    if (!name.empty() && name.back() == L'.') name.pop_back();
    if (name.empty() || name == L"." || name == L".." ||
        name.find_first_of(L"\\/:*?\"<>|") != name.npos || name.find(L'\0') != name.npos)
        return {};
    return name;
}
}

struct Archive::Impl {
    // Stream-cache weak callbacks need the context to outlive disc and tracks.
    Object<MirageContext> context;
    Object<MirageDisc> disc;
    struct Track {
        Object<MirageTrack> handle;
        int first, length;
        std::uint32_t base = 0;
        bool audio;
        int payload;
        std::wstring label;
        int lba;
    };
    std::vector<Track> tracks;
    std::vector<Entry> files;

    explicit Impl(const std::wstring& path) {
        static std::once_flag init;
        std::call_once(init, [] {
            if (!mirage_initialize(nullptr)) throw std::runtime_error("libmirage initialization failed");
        });
        const auto len = WideCharToMultiByte(CP_UTF8, WC_ERR_INVALID_CHARS, path.c_str(), -1, nullptr, 0, nullptr, nullptr);
        if (!len) throw std::runtime_error("Invalid image path");
        std::string utf8(len, '\0');
        WideCharToMultiByte(CP_UTF8, WC_ERR_INVALID_CHARS, path.c_str(), -1, utf8.data(), len, nullptr, nullptr);
        gchar* names[]{utf8.data(), nullptr};
        context.reset(MIRAGE_CONTEXT(g_object_new(MIRAGE_TYPE_CONTEXT, nullptr)));
        const bool gdi = _wcsicmp(std::filesystem::path(path).extension().c_str(), L".gdi") == 0;
        disc.reset(gdi ? loadGdi(context.get(), path) : mirage_context_load_image(context.get(), names, nullptr));
        if (!disc) throw std::runtime_error("Cannot open image with libmirage");
        for (int i = 0; i < mirage_disc_get_number_of_tracks(disc.get()); ++i) {
            Object<MirageTrack> track(mirage_disc_get_track_by_index(disc.get(), i, nullptr));
            if (!track) continue;
            const bool audio = mirage_track_get_sector_type(track.get()) == MIRAGE_SECTOR_AUDIO;
            const int first = mirage_track_get_track_start(track.get());
            const int length = mirage_track_layout_get_length(track.get()) -
                GPOINTER_TO_INT(g_object_get_data(G_OBJECT(track.get()), "axcdi-end-padding"));
            if (first < 0 || length <= first) continue;
            Object<MirageFragment> fragment(mirage_track_get_fragment_by_address(track.get(), first, nullptr));
            const int payload = fragment ? mirage_fragment_main_data_get_size(fragment.get()) : 0;
            const int number = mirage_track_layout_get_track_number(track.get());
            auto label = (number < 10 ? L"Track0" : L"Track") + std::to_wstring(number);
            const int lba = gdi ? GPOINTER_TO_INT(g_object_get_data(G_OBJECT(track.get()), "axcdi-gdi-lba")) :
                mirage_track_layout_get_start_sector(track.get()) + first;
            tracks.push_back({std::move(track), first, length-first, 0, audio, payload, std::move(label), lba});
        }
        const bool exposeTracks = tracks.size() > 1 || g_object_get_data(G_OBJECT(disc.get()), "axcdi-gdrom");
        for (int i = 0; i < int(tracks.size()); ++i) {
            const auto& track = tracks[i];
            if (!track.audio) scan(i, exposeTracks ? track.label+L"\\" : L"", gdi);
            if (!track.audio && !exposeTracks && !files.empty()) continue;
            if (track.payload <= 0 || track.payload > audioBlockSize) continue;
            const auto size = std::uint64_t(track.length) * track.payload;
            if (track.audio && (track.payload != audioBlockSize || size > UINT32_MAX-36)) continue;
            files.push_back({L"", track.label+(track.audio ? L".wav" : L".bin"),
                size+(track.audio ? waveHeaderSize : 0), 0, i, {}, track.audio, true});
        }
        if (files.empty()) throw std::runtime_error("No supported files or CD-DA tracks");
    }

    Object<MirageSector> frameAt(int index, std::uint32_t sector, bool includePregap = false) {
        const auto& origin = tracks.at(index);
        const auto relative = std::int64_t(sector) - origin.base;
        if (relative >= 0 && relative < origin.length)
            return Object<MirageSector>(mirage_track_get_sector(origin.handle.get(),
                origin.first + int(relative), FALSE, nullptr));
        const auto lba = origin.lba + relative;
        for (const auto& track : tracks) {
            const auto offset = lba - track.lba;
            if (offset >= (includePregap ? -track.first : 0) && offset < track.length)
                return Object<MirageSector>(mirage_track_get_sector(track.handle.get(),
                    track.first + int(offset), FALSE, nullptr));
        }
        throw std::runtime_error("Sector outside disc program area");
    }

    std::array<guint8, blockSize> block(int index, std::uint32_t sector) {
        auto frame = frameAt(index, sector);
        const guint8* data = nullptr;
        gint bytes = 0;
        if (!frame || !mirage_sector_get_data(frame.get(), &data, &bytes, nullptr) || bytes != blockSize)
            throw std::runtime_error("Cannot read ISO9660 sector");
        std::array<guint8, blockSize> result;
        std::memcpy(result.data(), data, blockSize);
        return result;
    }

    void directory(int index, std::uint32_t sector, std::uint32_t length,
                   const std::wstring& path, bool joliet, std::set<std::uint32_t>& active) {
        if (active.size() >= 64 || !active.insert(sector).second) return;
        Entry pending{};
        for (std::uint64_t offset = 0; offset < length; offset += blockSize) {
            const auto lba = sector + offset/blockSize;
            if (lba > UINT32_MAX) throw std::runtime_error("Invalid directory extent");
            const auto data = block(index, std::uint32_t(lba));
            const auto limit = std::min<std::uint64_t>(blockSize, length-offset);
            for (unsigned pos = 0; pos < limit && data[pos];) {
                const auto* record = data.data()+pos;
                const unsigned size = record[0];
                if (size < 34 || pos+size > limit || 33u+record[32] > size)
                    throw std::runtime_error("Invalid ISO9660 directory record");
                pos += size;
                if (record[32] == 1 && record[33] <= 1) continue;
                auto name = nameOf(record+33, record[32], joliet);
                if (name.empty()) continue;
                // ISO associated files (e.g. Macintosh resource forks) can
                // share an identifier with their corresponding data file.
                if (record[25] & 4) name += L".associated";
                const auto location = le32(record+2);
                const auto bytes = le32(record+10);
                if (record[25] & 2) {
                    if (!pending.extents.empty()) throw std::runtime_error("Interrupted ISO file extent");
                    directory(index, location, bytes, path+name+L"\\", joliet, active);
                    continue;
                }
                if (pending.extents.empty()) pending = {path, name, 0, timestamp(record+18), index, {}};
                if (pending.filename != name || record[26] || record[27])
                    throw std::runtime_error("Unsupported ISO file extent layout");
                const auto dataSector = std::uint64_t(location) + record[1];
                if (dataSector > UINT32_MAX) throw std::runtime_error("Invalid ISO file extent");
                const unsigned systemUse = 33u + record[32] + (record[32] % 2 == 0);
                const auto* xa = record + std::min(systemUse, size);
                const bool cdda = size >= systemUse+14 && xa[6] == 'X' && xa[7] == 'A' && (xa[4] & 0x40);
                pending.extents.push_back({std::uint32_t(dataSector), bytes, cdda});
                pending.size += bytes;
                if (!(record[25] & 128)) {
                    files.push_back(std::move(pending));
                    pending = {};
                }
            }
        }
        if (!pending.extents.empty()) throw std::runtime_error("Incomplete ISO file extent");
        active.erase(sector);
    }

    void scan(int index, const std::wstring& prefix, bool gdi) {
        auto& track = tracks[index];
        std::array<guint8, blockSize> volume{};
        bool joliet = false;
        try {
            for (unsigned n = 16; n < 64 && n < unsigned(track.length); ++n) {
                const auto desc = block(index, n);
                if (std::memcmp(desc.data()+1, "CD001", 5) || desc[0] == 255) break;
                if (desc[0] == 1 && !volume[0]) volume = desc;
                if (desc[0] == 2 && desc[88] == '%' && desc[89] == '/' &&
                    (desc[90] == '@' || desc[90] == 'C' || desc[90] == 'E')) {
                    volume = desc;
                    joliet = true;
                }
            }
        } catch (const std::runtime_error&) { return; }
        if (!volume[0] || volume[128] != 0 || volume[129] != 8) return;
        const auto root = le32(volume.data()+158);
        const auto length = le32(volume.data()+166);
        const int absolute = gdi ? GPOINTER_TO_INT(g_object_get_data(G_OBJECT(track.handle.get()), "axcdi-gdi-lba")) :
            mirage_track_layout_get_start_sector(track.handle.get()) + track.first;
        for (auto base : {std::uint32_t(std::max(absolute, 0)), std::uint32_t(0)}) {
            track.base = base;
            const auto previous = files.size();
            try {
                auto first = block(index, root);
                if (first[0] < 34 || first[32] != 1 || first[33] != 0 || le32(first.data()+2) != root) continue;
                std::set<std::uint32_t> active;
                directory(index, root, length, prefix, joliet, active);
                return;
            } catch (const std::runtime_error&) { files.resize(previous); }
        }
    }
};

Archive::Archive(const std::wstring& path) : impl_(std::make_unique<Impl>(path)) {}
Archive::~Archive() = default;
const std::vector<Entry>& Archive::entries() const { return impl_->files; }
bool Archive::extract(std::size_t index, Sink sink, void* context) {
    const auto& entry = impl_->files.at(index);
    if (entry.wholeTrack) {
        if (entry.audio) {
            const auto header = waveHeader(std::uint32_t(entry.size-waveHeaderSize));
            if (!sink(context, header.data(), header.size())) return false;
        }
        const auto& track = impl_->tracks.at(entry.track);
        std::array<guint8, audioBlockSize> buffer;
        Object<MirageFragment> fragment;
        for (int i = 0; i < track.length; ++i) {
            const int address = track.first+i;
            if (!fragment || address >= mirage_fragment_get_address(fragment.get()) + mirage_fragment_get_length(fragment.get()))
                fragment.reset(mirage_track_get_fragment_by_address(track.handle.get(), address, nullptr));
            if (!fragment || mirage_fragment_read_main_data_fast(fragment.get(),
                address-mirage_fragment_get_address(fragment.get()), buffer.data(), buffer.size(), nullptr) != track.payload)
                throw std::runtime_error("Cannot read track sector");
            if (!sink(context, buffer.data(), track.payload)) return false;
        }
        return true;
    }
    for (const auto& extent : entry.extents) {
        const unsigned sectorSize = extent.cdda ? audioBlockSize : blockSize;
        for (std::uint64_t offset = 0; offset < extent.size; offset += sectorSize) {
            const auto lba = extent.sector + offset/sectorSize;
            if (lba > UINT32_MAX) throw std::runtime_error("Invalid file extent");
            if (extent.cdda) {
                auto frame = impl_->frameAt(entry.track, std::uint32_t(lba), true);
                const guint8* pcm = nullptr;
                gint size = 0;
                if (!frame || mirage_sector_get_sector_type(frame.get()) != MIRAGE_SECTOR_AUDIO ||
                    !mirage_sector_get_data(frame.get(), &pcm, &size, nullptr) || size != audioBlockSize)
                    throw std::runtime_error("Cannot read XA CD-DA extent");
                if (!sink(context, pcm, std::min<std::uint64_t>(sectorSize, extent.size-offset))) return false;
                continue;
            }
            const auto data = impl_->block(entry.track, std::uint32_t(lba));
            if (!sink(context, data.data(), std::min<std::uint64_t>(blockSize, extent.size-offset))) return false;
        }
    }
    return true;
}
}
