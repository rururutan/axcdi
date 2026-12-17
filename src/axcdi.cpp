/** @file axcdi.cpp
 *  @brief Susie x64 archive interface for optical disc images.
 */
#include "discarchive.h"
#include <windows.h>
#include <algorithm>
#include <cstring>
#include <filesystem>
#include <memory>
#include <new>
#include <string>
#include <type_traits>
#include <utility>

#define AX_EXPORT extern "C" __declspec(dllexport)
using Progress = int (__stdcall *)(int, int, LONG_PTR);
constexpr int OK=0, CANCEL=1, UNKNOWN=2, BROKEN=3, NO_MEMORY=4, MEMORY=5, READ_ERROR=6, WRITE_ERROR=9;
constexpr std::size_t PATH_MAXIMUM=200;

#pragma pack(push,1)
struct FileInfoA { unsigned char method[8]; ULONG_PTR position,compsize,filesize,timestamp; char path[PATH_MAXIMUM],filename[PATH_MAXIMUM]; unsigned long crc; char dummy[4]; };
struct FileInfoW { unsigned char method[8]; ULONG_PTR position,compsize,filesize,timestamp; wchar_t path[PATH_MAXIMUM],filename[PATH_MAXIMUM]; unsigned long crc; char dummy[4]; };
#pragma pack(pop)


namespace {
std::wstring wide(const char* s) { if(!s)return{};int n=MultiByteToWideChar(CP_ACP,0,s,-1,nullptr,0);std::wstring r(n?std::size_t(n):0,L'\0');if(n)MultiByteToWideChar(CP_ACP,0,s,-1,r.data(),n);if(!r.empty())r.pop_back();return r; }
std::string ansi(const std::wstring& s) { int n=WideCharToMultiByte(CP_ACP,0,s.data(),int(s.size()),nullptr,0,nullptr,nullptr);std::string r(n,'\0');if(n)WideCharToMultiByte(CP_ACP,0,s.data(),int(s.size()),r.data(),n,nullptr,nullptr);return r; }
template<class C> void copyText(C* out,std::size_t cap,const std::basic_string<C>& s){if(!cap)return;auto n=std::min(cap-1,s.size());std::copy_n(s.data(),n,out);out[n]=0;}


template<class Info>
void fillInfo(Info& info, const axcdi::Entry& entry, std::size_t index) {
    std::memset(&info, 0, sizeof(info));
    std::memcpy(info.method, "ISO", 4);
    info.position = index + 1;
    info.compsize = entry.size;
    info.filesize = ULONG_PTR(entry.size);
    info.timestamp = ULONG_PTR(entry.timestamp);
    if constexpr (std::is_same_v<Info, FileInfoW>) {
        copyText(info.path, PATH_MAXIMUM, entry.path);
        copyText(info.filename, PATH_MAXIMUM, entry.filename);
    } else {
        copyText(info.path, PATH_MAXIMUM, ansi(entry.path));
        copyText(info.filename, PATH_MAXIMUM, ansi(entry.filename));
    }
}

template<class Info>
HLOCAL makeInfo(const std::vector<axcdi::Entry>& entries) {
    auto handle = LocalAlloc(LMEM_MOVEABLE | LMEM_ZEROINIT, (entries.size()+1)*sizeof(Info));
    if (!handle) return nullptr;
    auto* info = static_cast<Info*>(LocalLock(handle));
    if (!info) {
        LocalFree(handle);
        return nullptr;
    }
    try {
        for (std::size_t i = 0; i < entries.size(); ++i) fillInfo(info[i], entries[i], i);
    } catch (...) {
        LocalUnlock(handle);
        LocalFree(handle);
        throw;
    }
    LocalUnlock(handle);
    return handle;
}

std::wstring normalizeArchivePath(std::wstring path) {
    std::replace(path.begin(), path.end(), L'/', L'\\');
    while (!path.empty() && path.front() == L'\\') path.erase(path.begin());
    return path;
}

bool pathEquals(const std::wstring& left, const std::wstring& right, bool ignoreCase) {
    if (!ignoreCase) return left == right;
    return CompareStringOrdinal(left.c_str(), int(left.size()), right.c_str(), int(right.size()), TRUE) == CSTR_EQUAL;
}


template<class Char> std::wstring asWide(const Char* text) {
    if constexpr (std::is_same_v<Char, wchar_t>) return text;
    else return wide(text);
}

bool valid(const void* p) { return reinterpret_cast<ULONG_PTR>(p) > UINT16_MAX && p != INVALID_HANDLE_VALUE; }

template<class Char> int pluginInfo(int n, Char* output, int size) {
    static const wchar_t* descriptions[] = {L"00AM", L"Optical disc archive plug-in 0.1",
        L"*.ccd;*.cdi;*.chd;*.cue;*.gdi;*.mds;*.mdf;*.nrg;*.iso", L"Optical disc images"};
    if (n < 0 || n >= 4) return 0;
    const std::wstring value = descriptions[n];
    if (output && size > 0) {
        if constexpr (std::is_same_v<Char, wchar_t>) copyText(output, size, value);
        else copyText(output, size, ansi(value));
    }
    return int(value.size());
}

std::wstring descriptor(std::wstring path) {
    std::filesystem::path file(path);
    if (_wcsicmp(file.extension().c_str(), L".mdf") == 0) {
        auto mds = file;
        mds.replace_extension(L".mds");
        if (std::filesystem::exists(mds)) return mds.wstring();
    }
    return path;
}

template<class Char> int supported(const Char* filename, const void* data) {
    if (!valid(filename) || (data && reinterpret_cast<ULONG_PTR>(data) <= UINT16_MAX)) return 0;
    try {
        axcdi::Archive archive(descriptor(asWide(filename)));
        return 1;
    } catch (...) { return 0; }
}

template<class Info, class Char>
int archiveInfo(const Char* source, LONG_PTR len, unsigned flags, HLOCAL* output) {
    if (!output) return MEMORY;
    *output = nullptr;
    if ((flags & 7) || len || !valid(source)) return UNKNOWN;
    try {
        axcdi::Archive archive(descriptor(asWide(source)));
        *output = makeInfo<Info>(archive.entries());
        return *output ? OK : NO_MEMORY;
    } catch (const std::bad_alloc&) { return NO_MEMORY; }
      catch (...) { return BROKEN; }
}

template<class Info, class Char>
int fileInfo(const Char* source, LONG_PTR len, const Char* name, unsigned flags, Info* output) {
    if ((flags & 7) || len || !valid(source) || !valid(name) || !output) return UNKNOWN;
    try {
        axcdi::Archive archive(descriptor(asWide(source)));
        const auto requested = normalizeArchivePath(asWide(name));
        const auto& entries = archive.entries();
        for (std::size_t i = 0; i < entries.size(); ++i) {
            if (pathEquals(entries[i].path + entries[i].filename, requested, (flags & 0x80) != 0)) {
                fillInfo(*output, entries[i], i);
                return OK;
            }
        }
        return UNKNOWN;
    } catch (const std::bad_alloc&) { return NO_MEMORY; }
      catch (...) { return BROKEN; }
}

struct Output {
    HANDLE file = INVALID_HANDLE_VALUE;
    HLOCAL memory = nullptr;
    std::uint8_t* cursor = nullptr;
    Progress callback;
    LONG_PTR callbackData;
    std::uint64_t size, written = 0;
    int status = OK;
    ~Output() {
        if (file != INVALID_HANDLE_VALUE) CloseHandle(file);
        if (memory) LocalFree(memory);
    }
    static bool write(void* context, const std::uint8_t* data, std::size_t count) {
        auto& out = *static_cast<Output*>(context);
        if (out.cursor) std::memcpy(out.cursor + out.written, data, count);
        else {
            DWORD written = 0;
            if (!WriteFile(out.file, data, DWORD(count), &written, nullptr) || written != count) {
                out.status = WRITE_ERROR;
                return false;
            }
        }
        const auto previous = out.written;
        out.written += count;
        if (out.callback && out.written < out.size &&
            (previous*100/out.size != out.written*100/out.size) &&
            out.callback(int(out.written*100/out.size), 100, out.callbackData)) {
            out.status = CANCEL;
            return false;
        }
        return true;
    }
};

template<class Char>
int extract(const Char* source, LONG_PTR position, Char* destination, unsigned flags, Progress cb, LONG_PTR data) {
    const unsigned mode = flags & 0x700;
    if ((flags & 7) || (mode && mode != 0x100) || !valid(source) || !valid(destination) || position <= 0)
        return UNKNOWN;
    if (mode) *reinterpret_cast<HLOCAL*>(destination) = nullptr;
    try {
        axcdi::Archive archive(descriptor(asWide(source)));
        const auto index = std::size_t(position-1);
        if (index >= archive.entries().size()) return UNKNOWN;
        const auto& entry = archive.entries()[index];
        if (cb && cb(0, 100, data)) return CANCEL;
        Output out{INVALID_HANDLE_VALUE, nullptr, nullptr, cb, data, entry.size};
        std::filesystem::path path;
        if (mode) {
            out.memory = LocalAlloc(LMEM_FIXED, std::max<std::uint64_t>(entry.size, 1));
            if (!out.memory) return NO_MEMORY;
            out.cursor = static_cast<std::uint8_t*>(out.memory);
        } else {
            path = asWide(destination);
            if (!path.empty()) std::filesystem::create_directories(path);
            path /= entry.filename;
            out.file = CreateFileW(path.c_str(), GENERIC_WRITE, 0, nullptr, CREATE_NEW, FILE_ATTRIBUTE_NORMAL, nullptr);
            if (out.file == INVALID_HANDLE_VALUE) return WRITE_ERROR;
        }
        try {
            archive.extract(index, Output::write, &out);
            if (out.status == OK && cb && cb(100, 100, data)) out.status = CANCEL;
        } catch (...) { out.status = READ_ERROR; }
        if (out.status != OK && out.file != INVALID_HANDLE_VALUE) {
            CloseHandle(out.file);
            out.file = INVALID_HANDLE_VALUE;
            DeleteFileW(path.c_str());
        }
        if (out.status == OK && mode) *reinterpret_cast<HLOCAL*>(destination) = std::exchange(out.memory, nullptr);
        return out.status;
    } catch (const std::bad_alloc&) { return NO_MEMORY; }
      catch (...) { return READ_ERROR; }
}
}

AX_EXPORT int __stdcall GetPluginInfo(int n, char* b, int c) { return pluginInfo(n,b,c); }
AX_EXPORT int __stdcall GetPluginInfoW(int n, wchar_t* b, int c) { return pluginInfo(n,b,c); }
AX_EXPORT int __stdcall IsSupported(const char* p, const void* data) { return supported(p,data); }
AX_EXPORT int __stdcall IsSupportedW(const wchar_t* p, const void* data) { return supported(p,data); }
AX_EXPORT int __stdcall GetArchiveInfo(const char* p, LONG_PTR n, unsigned f, HLOCAL* h) { return archiveInfo<FileInfoA>(p,n,f,h); }
AX_EXPORT int __stdcall GetArchiveInfoW(const wchar_t* p, LONG_PTR n, unsigned f, HLOCAL* h) { return archiveInfo<FileInfoW>(p,n,f,h); }
AX_EXPORT int __stdcall GetFileInfo(const char* p, LONG_PTR n, const char* name, unsigned f, FileInfoA* h) { return fileInfo(p,n,name,f,h); }
AX_EXPORT int __stdcall GetFileInfoW(const wchar_t* p, LONG_PTR n, const wchar_t* name, unsigned f, FileInfoW* h) { return fileInfo(p,n,name,f,h); }
AX_EXPORT int __stdcall GetFile(const char* p, LONG_PTR n, char* dest, unsigned f, Progress cb, LONG_PTR d) { return extract(p,n,dest,f,cb,d); }
AX_EXPORT int __stdcall GetFileW(const wchar_t* p, LONG_PTR n, wchar_t* dest, unsigned f, Progress cb, LONG_PTR d) { return extract(p,n,dest,f,cb,d); }
