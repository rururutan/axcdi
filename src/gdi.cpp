/** @file gdi.cpp
 *  @brief Translate a Dreamcast GDI descriptor into libmirage tracks.
 */
#include <mirage/mirage.h>
#include <filesystem>
#include <fstream>
#include <iomanip>
#include <memory>
#include <sstream>
#include <stdexcept>

namespace axcdi {
namespace {
struct Unref { void operator()(void* p) const { g_object_unref(p); } };
template<class T> using Object = std::unique_ptr<T, Unref>;
}

MirageDisc* loadGdi(MirageContext* context, const std::wstring& path) {
    std::ifstream input{std::filesystem::path(path)};
    int count = 0;
    if (!(input >> count) || count < 1 || count > 99)
        throw std::runtime_error("Invalid GDI track count");
    Object<MirageDisc> disc(MIRAGE_DISC(g_object_new(MIRAGE_TYPE_DISC, nullptr)));
    mirage_disc_set_medium_type(disc.get(), MIRAGE_MEDIUM_CD);
    g_object_set_data(G_OBJECT(disc.get()), "axcdi-gdrom", GINT_TO_POINTER(1));
    Object<MirageSession> session(MIRAGE_SESSION(g_object_new(MIRAGE_TYPE_SESSION, nullptr)));
    mirage_disc_add_session_by_index(disc.get(), -1, session.get());
    std::string line;
    std::getline(input, line);
    int previousEnd = 0;
    for (int i = 1; i <= count; ++i) {
        if (!std::getline(input, line)) throw std::runtime_error("Missing GDI track");
        std::istringstream row(line);
        int number, lba, type, sectorSize;
        std::int64_t offset;
        std::string name;
        if (!(row >> number >> lba >> type >> sectorSize >> std::quoted(name) >> offset) ||
            number != i || lba < previousEnd || offset < 0 || name.empty() ||
            !((type == 0 && sectorSize == 2352) ||
              (type == 4 && (sectorSize == 2048 || sectorSize == 2352))))
            throw std::runtime_error("Invalid GDI track");
        const auto relative = std::filesystem::u8path(name);
        if (relative.has_root_path()) throw std::runtime_error("Expected a relative GDI track path");
        for (const auto& component : relative)
            if (component == L"..") throw std::runtime_error("Invalid GDI track path");
        const auto file = std::filesystem::path(path).parent_path() / relative;
        const auto size = std::filesystem::file_size(file);
        if (std::uint64_t(offset) >= size || (size-offset) % sectorSize ||
            (size-offset) / sectorSize > std::uint64_t(G_MAXINT-lba))
            throw std::runtime_error("Invalid GDI track extent");
        const int frames = int((size-offset) / sectorSize);
        Object<MirageStream> stream(mirage_context_create_input_stream(context, file.u8string().c_str(), nullptr));
        if (!stream) throw std::runtime_error("Cannot open GDI track file");
        Object<MirageTrack> track(MIRAGE_TRACK(g_object_new(MIRAGE_TYPE_TRACK, nullptr)));
        mirage_track_set_sector_type(track.get(), type == 0 ? MIRAGE_SECTOR_AUDIO : MIRAGE_SECTOR_MODE1);
        Object<MirageFragment> fragment(MIRAGE_FRAGMENT(g_object_new(MIRAGE_TYPE_FRAGMENT, nullptr)));
        mirage_fragment_main_data_set_stream(fragment.get(), stream.get());
        mirage_fragment_main_data_set_offset(fragment.get(), offset);
        mirage_fragment_main_data_set_size(fragment.get(), sectorSize);
        mirage_fragment_main_data_set_format(fragment.get(),
            type == 0 ? MIRAGE_MAIN_DATA_FORMAT_AUDIO : MIRAGE_MAIN_DATA_FORMAT_DATA);
        mirage_fragment_set_length(fragment.get(), frames);
        mirage_track_add_fragment(track.get(), -1, fragment.get());
        mirage_session_add_track_by_index(session.get(), -1, track.get());
        // libmirage computes a contiguous layout. GDI records absolute disc LBAs.
        g_object_set_data(G_OBJECT(track.get()), "axcdi-gdi-lba", GINT_TO_POINTER(lba));
        previousEnd = lba + frames;
    }
    return disc.release();
}
}
