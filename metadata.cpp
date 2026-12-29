#include "metadata.h"
#include <shobjidl.h>
#include <propkey.h>
#include <propvarutil.h>
#include <strsafe.h>
#include <wrl/client.h>
#include <algorithm>
#include <cmath>
#include <memory>
#include <map>
#include <tuple>
#include <type_traits>
#include <deque>
#include <mutex>
#include <shared_mutex>
#include <string>
#include <vector>

namespace {
using std::wstring;
using Microsoft::WRL::ComPtr;
enum Stream { General, Video, Audio, Subtitle };

// Use the Unicode C ABI. Load only our private copy, never a DLL from the media folder.
struct MediaApi {
    HMODULE library{};
    void* (WINAPI *create)(){};
    void (WINAPI *destroy)(void*){};
    size_t (WINAPI *init)(void*, UINT64, UINT64){};
    size_t (WINAPI *feed)(void*, BYTE*, size_t){};
    UINT64 (WINAPI *seek)(void*){};
    size_t (WINAPI *finish)(void*){};
    LPCWSTR (WINAPI *get)(void*, int, size_t, LPCWSTR, int, int){};
    size_t (WINAPI *count)(void*, int, size_t){};
    LPCWSTR (WINAPI *option)(void*, LPCWSTR, LPCWSTR){};

    bool load(HMODULE plugin) {
        if (library) return true;
        wchar_t path[32768]{};
        DWORD length = GetModuleFileNameW(plugin, path, _countof(path));
        if (!length || length >= _countof(path)) return false;
        wstring dir(path, length);
        dir.resize(dir.find_last_of(L'\\') + 1);
        library = LoadLibraryExW((dir + L"OpusVlc\\MediaInfo.dll").c_str(), nullptr,
                                 LOAD_LIBRARY_SEARCH_DLL_LOAD_DIR | LOAD_LIBRARY_SEARCH_SYSTEM32);
        if (!library) return false;
        #define BIND(field, name) field = reinterpret_cast<decltype(field)>(GetProcAddress(library, "MediaInfo_" #name))
        #pragma warning(push)
        #pragma warning(disable:4191)
        BIND(create, New);
        BIND(destroy, Delete);
        BIND(init, Open_Buffer_Init);
        BIND(feed, Open_Buffer_Continue);
        BIND(seek, Open_Buffer_Continue_GoTo_Get);
        BIND(finish, Open_Buffer_Finalize);
        BIND(get, Get);
        BIND(count, Count_Get);
        BIND(option, Option);
        #pragma warning(pop)
        #undef BIND
        if (create && destroy && init && feed && seek && finish && get && count && option) return true;
        FreeLibrary(library);
        library = nullptr;
        return false;
    }
};
MediaApi api;
std::shared_mutex libraryLock;

bool cancelled(HANDLE abort) {
    return abort && WaitForSingleObject(abort, 0) == WAIT_OBJECT_0;
}

// Cache only the values read, never caller buffers, decoder objects or open files.
// Short-lived results serve consecutive column and tooltip queries. Reopen first
// to enforce access checks and distinguish edits, replacement and cancellation.
struct Facts {
    DWORD counts[4]{};
    std::map<std::tuple<Stream,size_t,wstring>,wstring> fields;
    size_t chars{};
    bool cacheable = true;
};
struct Recent {
    wstring path;
    BY_HANDLE_FILE_INFORMATION stamp;
    DWORD headerSize;
    ULONGLONG tick;
    std::shared_ptr<const Facts> facts;

    bool matches(LPCWSTR file, const BY_HANDLE_FILE_INFORMATION& s, DWORD size) const {
        return size == headerSize && stamp.dwVolumeSerialNumber == s.dwVolumeSerialNumber &&
            stamp.nFileIndexHigh == s.nFileIndexHigh && stamp.nFileIndexLow == s.nFileIndexLow &&
            stamp.nFileSizeLow == s.nFileSizeLow && stamp.nFileSizeHigh == s.nFileSizeHigh &&
            !CompareFileTime(&stamp.ftLastWriteTime,&s.ftLastWriteTime) && path == file;
    }
};
std::mutex recentLock;
std::deque<Recent> recent;

struct Probe {
    MediaApi& api;
    explicit Probe(MediaApi& source) : api(source) {}
    std::unique_ptr<void, decltype(api.destroy)> handle{nullptr, api.destroy};
    std::shared_ptr<Facts> fresh;
    std::shared_ptr<const Facts> facts;
    BY_HANDLE_FILE_INFORMATION stamp{};
    bool reusable{};

    void remember(LPCWSTR path, DWORD size) const {
        if (!fresh || !reusable || !fresh->cacheable) return;
        std::lock_guard lock(recentLock);
        if (recent.size() >= 32) recent.pop_front();
        recent.push_back({path,stamp,size,GetTickCount64(),facts});
    }

    // Feed only this file. No playlist references, companion files or network lookups.
    // Bound the scan and check for Opus cancelling between each pair of reads.
    bool scan(LPCWSTR path, HANDLE abort, DWORD headerSize) {
        if (cancelled(abort)) return false;
        HANDLE raw = CreateFileW(path, GENERIC_READ, FILE_SHARE_READ | FILE_SHARE_WRITE | FILE_SHARE_DELETE,
                                 nullptr, OPEN_EXISTING, FILE_ATTRIBUTE_NORMAL, nullptr);
        if (raw == INVALID_HANDLE_VALUE) return false;
        std::unique_ptr<void, decltype(&CloseHandle)> file(raw, CloseHandle);
        LARGE_INTEGER size{};
        if (GetFileType(raw) != FILE_TYPE_DISK || cancelled(abort)) return false;
        if (GetFileInformationByHandle(raw,&stamp)) {
            size.LowPart = stamp.nFileSizeLow;
            size.HighPart = stamp.nFileSizeHigh;
            reusable = (stamp.nFileIndexLow || stamp.nFileIndexHigh) &&
                       (stamp.ftLastWriteTime.dwLowDateTime || stamp.ftLastWriteTime.dwHighDateTime);
        } else if (!GetFileSizeEx(raw,&size)) return false;
        if (size.QuadPart <= 0 || cancelled(abort)) return false;
        if (headerSize && reusable) {
            std::lock_guard lock(recentLock);
            const auto now = GetTickCount64();
            while (!recent.empty() && now-recent.front().tick > 5000) recent.pop_front();
            for (auto it=recent.rbegin(); it!=recent.rend(); ++it) {
                if (!it->matches(path,stamp,headerSize)) continue;
                facts = it->facts;
                return true;
            }
        }
        handle.reset(api.create());
        if (!handle) return false;
        void* h = handle.get();
        api.option(h, L"Internet", L"No");
        // MP4 carries sample tables. Avoid scanning extra payload for common
        // column requests. Keep the deeper probe for transport streams and MKV.
        auto ext = wcsrchr(path,L'.');
        api.option(h, L"ParseSpeed", ext && !_wcsicmp(ext,L".mp4") ? L"0.1" : L"0.3");
        api.init(h, size.QuadPart, 0);
        std::vector<BYTE> buffer(64 * 1024);
        // A zero header size is a private startup hint, never a metadata request.
        const unsigned blocks = headerSize ? 128 : 4;
        for (unsigned i = 0; i < blocks; ++i) {
            if (cancelled(abort)) return false;
            DWORD n{};
            if (!ReadFile(raw, buffer.data(), static_cast<DWORD>(buffer.size()), &n, nullptr)) return false;
            if (!n || (api.feed(h, buffer.data(), n) & 8)) break;
            UINT64 pos = api.seek(h);
            if (pos == UINT64_MAX) continue;
            if (pos >= static_cast<UINT64>(size.QuadPart)) break;
            LARGE_INTEGER offset{};
            offset.QuadPart = pos;
            if (!SetFilePointerEx(raw, offset, nullptr, FILE_BEGIN)) return false;
            api.init(h, size.QuadPart, pos);
        }
        if (cancelled(abort)) return false;
        api.finish(h);
        fresh = std::make_shared<Facts>();
        facts = fresh;
        for (int i=0; i<4; ++i) fresh->counts[i] = static_cast<DWORD>(api.count(h,i,SIZE_MAX));
        return !cancelled(abort) && (streams(Video) || streams(Audio));
    }
    DWORD streams(Stream kind) const {
        return facts->counts[kind];
    }
    wstring get(Stream kind, LPCWSTR key, size_t index = 0) const {
        auto field = std::make_tuple(kind,index,wstring(key));
        const auto it = facts->fields.find(field);
        if (it != facts->fields.end()) return it->second;
        if (!fresh) return {};
        LPCWSTR s = api.get(handle.get(), kind, index, key, 1, 0);
        wstring value = s ? s : L"";
        fresh->chars += value.size();
        if (fresh->chars > 16384 || fresh->fields.size() >= 160) fresh->cacheable = false;
        if (fresh->cacheable && !value.empty()) fresh->fields.emplace(std::move(field),value);
        return value;
    }
    wstring tag(LPCWSTR name, LPCWSTR fallback = nullptr) const {
        auto value = get(General, name);
        return value.empty() && fallback ? get(General, fallback) : value;
    }
    DWORD number(Stream kind, LPCWSTR key, size_t index = 0) const {
        auto value = get(kind, key, index);
        return value.empty() || value.front() == L'-' ? 0 : wcstoul(value.c_str(), nullptr, 10);
    }
    DWORD total(LPCWSTR key, LPCWSTR position) const {
        DWORD n = number(General,key);
        if (n) return n;
        // Vorbis comments and ASF may store "number/total" in one field.
        const auto value = get(General,position);
        wchar_t* end{};
        wcstoul(value.c_str(), &end, 10);
        if (end == value.c_str() || *end != L'/') return 0;
        const wchar_t* digits = end+1;
        n = wcstoul(digits, &end, 10);
        return end != digits && !*end && n <= INT_MAX ? n : 0;
    }
    double decimal(Stream kind, LPCWSTR key, size_t index = 0) const {
        auto value = get(kind, key, index);
        double result{};
        double scale = 1;
        for (wchar_t c : value) {
            if (c == L'.' && scale == 1) { scale = 0.1; continue; }
            if (c < L'0' || c > L'9') break;
            if (scale == 1) result = result * 10 + (c - L'0');
            else { result += (c - L'0') * scale; scale *= 0.1; }
        }
        return std::isfinite(result) ? result : 0;
    }
    DWORD duration() const {
        double ms = decimal(General, L"Duration");
        if (!ms) ms = std::max(decimal(Video, L"Duration"), decimal(Audio, L"Duration"));
        return static_cast<DWORD>(std::min(ms / 1000 + 0.5, double(MAXDWORD)));
    }
    DWORD bitrate(Stream kind) const {
        DWORD rate = number(kind, L"BitRate");
        return rate ? rate : number(kind, L"BitRate_Nominal");
    }
};

void put(LPWSTR output, UINT capacity, const wstring& value) {
    if (output && capacity && !value.empty()) StringCchCopyW(output, capacity, value.c_str());
}
#define FIELD(obj, name, value) put(obj.lpsz##name, obj.cch##name##Max, value)

void addUnique(wstring& list, const wstring& item) {
    if (item.empty() || item == L"und" || item == L"Undefined") return;
    if ((L"; " + list + L"; ").find(L"; " + item + L"; ") != wstring::npos) return;
    if (!list.empty()) list += L"; ";
    list += item;
}

wstring languages(const Probe& p, Stream kind, wstring& all) {
    wstring list;
    const DWORD count = std::min(p.streams(kind), 256UL);
    for (DWORD i = 0; i < count; ++i) {
        auto language = p.get(kind, L"Language/String", i);
        if (language.empty()) language = p.get(kind, L"Language", i);
        addUnique(list, language);
        addUnique(all, language);
    }
    return list;
}

DWORD fourcc(const wstring& code) {
    if (code.size() != 4) return 0;
    DWORD result{};
    for (unsigned i = 0; i < 4; ++i) {
        if (code[i] < 32 || code[i] > 126) return 0;
        result |= DWORD(code[i]) << (i * 8);
    }
    return result;
}

void music(const Probe& p, DVPFILEINFOMUSICW& m) {
    m.dwDuration = p.duration();
    m.dwBitRate = p.bitrate(Audio);
    if (!m.dwBitRate) m.dwBitRate = p.number(General, L"OverallBitRate");
    m.dwSampleRate = p.number(Audio, L"SamplingRate");
    m.iNumChannels = p.number(Audio, L"Channel(s)");
    m.iTrackNum = p.number(General, L"Track/Position");
    m.iYear = p.number(General, L"Recorded_Date");
    if (!m.iYear) m.iYear = p.number(General, L"Released_Date");
    if (!m.iYear) m.iYear = p.number(General, L"date");
    if (p.get(Audio, L"BitRate_Mode") == L"VBR") m.dwMusicFlags |= DVPMusicFlag_VBR;
    if (p.get(Audio, L"Format_Settings_Mode") == L"Joint stereo") m.dwMusicFlags |= DVPMusicFlag_JointStereo;
    if (!p.get(Audio, L"Encryption").empty()) m.dwMusicFlags |= DVPMusicFlag_Protected;
    auto compilation = p.tag(L"Compilation");
    if (compilation == L"Yes" || compilation == L"1") m.dwMusicFlags |= DVPMusicFlag_Compilation;
    FIELD(m, Album, p.tag(L"Album"));
    FIELD(m, Artist, p.tag(L"Performer", L"Album/Performer"));
    FIELD(m, Title, p.tag(L"Title", L"Track"));
    FIELD(m, Genre, p.tag(L"Genre"));
    FIELD(m, Comment, p.tag(L"Comment", L"Description"));
    FIELD(m, Format, p.tag(L"Format"));
    FIELD(m, Codec, p.get(Audio, L"Format"));
    FIELD(m, Encoder, p.tag(L"Encoded_Application", L"Encoded_Library"));
    if (m.hdr.cbSize >= DVPFILEINFOMUSICW_V4_SIZE) m.dwBPM = p.number(General, L"BPM");
    if (m.hdr.cbSize >= DVPFILEINFOMUSICW_V5_SIZE) {
        m.iTrackTotal = p.total(L"Track/Position_Total", L"Track/Position");
        m.iDiscNum = p.number(General, L"Part/Position");
        m.iDiscTotal = p.total(L"Part/Position_Total", L"Part/Position");
        m.dwFOURCC = fourcc(p.get(Audio, L"CodecID"));
        FIELD(m, AlbumArtist, p.tag(L"Album/Performer"));
        FIELD(m, Copyright, p.tag(L"Copyright"));
        FIELD(m, InitialKey, p.tag(L"InitialKey"));
    }
    if (m.hdr.cbSize >= DVPFILEINFOMUSICW_V6_SIZE) {
        m.iSampleSize = p.number(Audio, L"BitDepth");
        FIELD(m, Composers, p.tag(L"Composer"));
        FIELD(m, Conductor, p.tag(L"Conductor"));
        FIELD(m, Publisher, p.tag(L"Publisher", L"Label"));
    }
    if (m.hdr.cbSize >= sizeof(m)) FIELD(m, LongDesc, p.tag(L"LongDescription", L"Description"));
}

void movie(const Probe& p, DVPFILEINFOMOVIEW& m) {
    m.szVideoSize = {LONG(p.number(Video, L"Width")), LONG(p.number(Video, L"Height"))};
    m.ptAspectRatio = {m.szVideoSize.cx, m.szVideoSize.cy};
    const double pixel = p.decimal(Video, L"PixelAspectRatio");
    const double ratio = p.decimal(Video, L"DisplayAspectRatio");
    if (ratio > 0 && ratio < 100 && m.szVideoSize.cy > 0 && m.szVideoSize.cy < 100000) {
        // Display shape is independent of the option to report adjusted dimensions.
        if (pixel > 0 && pixel != 1.0) {
            const auto shape = p.get(Video,L"DisplayAspectRatio/String");
            LONG x{}, y{};
            if (swscanf_s(shape.c_str(),L"%ld:%ld",&x,&y) == 2 && x > 0 && y > 0 &&
                std::abs(double(x)/y - ratio) < 0.001)
                m.ptAspectRatio = {x,y};
            else m.ptAspectRatio = {LONG(std::round(ratio * 10000)),10000};
        }
        DWORD adjust{}, bytes = sizeof(adjust);
        if (RegGetValueW(HKEY_CURRENT_USER, L"Software\\OpusVlcViewer", L"DisplayAspect",
                         RRF_RT_REG_DWORD, nullptr, &adjust, &bytes) == ERROR_SUCCESS && adjust)
            m.szVideoSize.cx = LONG(std::round(ratio * m.szVideoSize.cy));
    }
    m.iNumBits = p.number(Video, L"BitDepth");
    m.dwDuration = p.duration();
    m.dwFrames = p.number(Video, L"FrameCount");
    m.flFrameRate = p.decimal(Video, L"FrameRate");
    m.dwDataRate = p.bitrate(Video);
    // The stock Opus 13 plugin supplies both rates in bits/sec, including movie audio.
    m.dwAudioBitRate = p.bitrate(Audio);
    m.dwAudioSampleRate = p.number(Audio, L"SamplingRate");
    m.iNumChannels = p.number(Audio, L"Channel(s)");
    auto codec = p.get(Video, L"Format");
    if (codec == L"MPEG Video") {
        auto version = p.get(Video, L"Format_Version");
        if (version == L"Version 1") codec = L"MPEG-1 Video";
        if (version == L"Version 2") codec = L"MPEG-2 Video";
    }
    FIELD(m, VideoCodec, codec);
    FIELD(m, AudioCodec, p.get(Audio, L"Format"));
    if (m.hdr.cbSize >= DVPFILEINFOMOVIEW_V5_SIZE) {
        FIELD(m, Title, p.tag(L"Title", L"Movie"));
        FIELD(m, Subtitle, p.tag(L"Subtitle"));
        FIELD(m, Artist, p.tag(L"Performer", L"Actor"));
        auto year = p.tag(L"Recorded_Date", L"Released_Date");
        if (year.empty()) year = p.tag(L"date");
        FIELD(m, Year, year.substr(0,4));
        FIELD(m, Genre, p.tag(L"Genre"));
        FIELD(m, Director, p.tag(L"Director"));
        FIELD(m, Producer, p.tag(L"Producer"));
        FIELD(m, Writer, p.tag(L"WrittenBy", L"ScreenplayBy"));
        FIELD(m, Publisher, p.tag(L"Publisher", L"Label"));
        FIELD(m, ContentGroup, p.tag(L"Grouping"));
        FIELD(m, EncodedBy, p.tag(L"EncodedBy", L"Encoded_Application"));
        FIELD(m, AuthorURL, p.tag(L"Performer/Url"));
        FIELD(m, Copyright, p.tag(L"Copyright"));
        FIELD(m, Composers, p.tag(L"Composer"));
        FIELD(m, Conductor, p.tag(L"Conductor"));
        FIELD(m, Mood, p.tag(L"Mood"));
        FIELD(m, PartOfSet, p.tag(L"Part/Position"));
        FIELD(m, BPM, p.tag(L"BPM"));
        FIELD(m, Keywords, p.tag(L"Keywords", L"WM/Category"));
        FIELD(m, Comment, p.tag(L"Comment", L"Description"));
        m.dwFOURCCVideo = fourcc(p.get(Video, L"CodecID"));
        m.dwFOURCCAudio = fourcc(p.get(Audio, L"CodecID"));
    }
    if (m.hdr.cbSize >= DVPFILEINFOMOVIEW_V6_SIZE) {
        FIELD(m, InitialKey, p.tag(L"InitialKey"));
        auto date = p.tag(L"Released_Date", L"Recorded_Date");
        SYSTEMTIME time{};
        if (swscanf_s(date.c_str(), L"%4hu-%2hu-%2hu", &time.wYear, &time.wMonth, &time.wDay) == 3)
            SystemTimeToFileTime(&time, &m.ftReleaseDate);
    }
    if (m.hdr.cbSize >= sizeof(m)) {
        m.dwVideoStreamCount = p.streams(Video);
        m.dwAudioStreamCount = p.streams(Audio);
        m.dwSubtitleStreamCount = p.streams(Subtitle);
        wstring all, hdr;
        FIELD(m, VideoLanguages, languages(p, Video, all));
        FIELD(m, AudioLanguages, languages(p, Audio, all));
        FIELD(m, SubtitleLanguages, languages(p, Subtitle, all));
        FIELD(m, AllLanguages, all);
        for (DWORD i = 0; i < std::min(m.dwVideoStreamCount, 256UL); ++i) {
            auto type = p.get(Video, L"HDR_Format_Commercial", i);
            if (type.empty()) type = p.get(Video, L"HDR_Format", i);
            if (type.empty() && p.get(Video, L"transfer_characteristics", i) == L"HLG") type = L"HLG";
            addUnique(hdr, type);
        }
        FIELD(m, HDRTypes, hdr);
    }
}
// Some recorded TV containers only expose properties through a Windows handler.
// Restrict fallback to the file handler and avoid invoking it for ordinary bad files.
bool recordedTv(LPCWSTR path, DVPFILEINFOMOVIEW& m, HANDLE abort) {
    auto ext = wcsrchr(path, L'.');
    if (!ext || (_wcsicmp(ext, L".wtv") && _wcsicmp(ext, L".dvr-ms"))) return false;
    ComPtr<IPropertyStore> store;
    if (FAILED(SHGetPropertyStoreFromParsingName(path, nullptr, GPS_HANDLERPROPERTIESONLY,
                                               IID_PPV_ARGS(&store)))) return false;
    auto number = [&](const PROPERTYKEY& key) {
        PROPVARIANT v{};
        UINT64 result{};
        if (!cancelled(abort) && SUCCEEDED(store->GetValue(key, &v)))
            result = PropVariantToUInt64WithDefault(v, 0);
        PropVariantClear(&v);
        return result;
    };
    auto text = [&](const PROPERTYKEY& key) {
        PROPVARIANT v{};
        wchar_t value[1024]{};
        if (!cancelled(abort) && SUCCEEDED(store->GetValue(key, &v)))
            PropVariantToString(v, value, _countof(value));
        PropVariantClear(&v);
        return wstring(value);
    };
    m.dwDuration = DWORD(number(PKEY_Media_Duration) / 10000000);
    m.szVideoSize = {LONG(number(PKEY_Video_FrameWidth)), LONG(number(PKEY_Video_FrameHeight))};
    m.ptAspectRatio = {m.szVideoSize.cx, m.szVideoSize.cy};
    m.flFrameRate = double(number(PKEY_Video_FrameRate)) / 1000;
    m.dwDataRate = DWORD(number(PKEY_Video_EncodingBitrate));
    m.dwAudioBitRate = DWORD(number(PKEY_Audio_EncodingBitrate));
    m.dwAudioSampleRate = DWORD(number(PKEY_Audio_SampleRate));
    m.iNumChannels = int(number(PKEY_Audio_ChannelCount));
    FIELD(m, VideoCodec, text(PKEY_Video_Compression));
    FIELD(m, AudioCodec, text(PKEY_Audio_Compression));
    auto title = text(PKEY_Title);
    if (m.hdr.cbSize >= DVPFILEINFOMOVIEW_V5_SIZE) {
        FIELD(m, Title, title);
        FIELD(m, Subtitle, text(PKEY_Media_SubTitle));
        FIELD(m, Genre, text(PKEY_Music_Genre));
        FIELD(m, Comment, text(PKEY_Comment));
        FIELD(m, Publisher, text(PKEY_Media_Publisher));
        FIELD(m, Director, text(PKEY_Video_Director));
    }
    return !cancelled(abort) && (m.dwDuration || m.szVideoSize.cx || !title.empty());
}
#undef FIELD
} // namespace

bool readMetadata(HMODULE module, LPCWSTR path, LPDVPFILEINFOHEADER header, HANDLE abort) {
    if (cancelled(abort)) return false;
    const bool sound = header->uiMajorType == DVPMajorType_Sound;
    if (!sound && header->uiMajorType != DVPMajorType_Movie) return false;
    if (header->cbSize < (sound ? DVPFILEINFOMUSICW_V1_SIZE : DVPFILEINFOMOVIEW_V1_SIZE)) return false;
    // Reject unavailable files before initializing MediaInfo. A failed probe must
    // not start another attributes request after Opus has cancelled a selection.
    const DWORD attrs = GetFileAttributesW(path);
    if (cancelled(abort) || attrs == INVALID_FILE_ATTRIBUTES ||
        (attrs & (FILE_ATTRIBUTE_DIRECTORY | FILE_ATTRIBUTE_OFFLINE |
                  FILE_ATTRIBUTE_RECALL_ON_DATA_ACCESS | FILE_ATTRIBUTE_RECALL_ON_OPEN))) return false;
    std::shared_lock lock(libraryLock);
    if (!api.library) {
        lock.unlock();
        {
            std::unique_lock init(libraryLock);
            if (!api.load(module)) return false;
        }
        lock.lock();
        if (!api.library) return false;
    }
    Probe probe(api);
    if (!probe.scan(path, abort, header->cbSize)) {
        if (sound || cancelled(abort)) return false;
        return recordedTv(path, *reinterpret_cast<DVPFILEINFOMOVIEW*>(header), abort);
    }
    if (sound) music(probe, *reinterpret_cast<DVPFILEINFOMUSICW*>(header));
    else movie(probe, *reinterpret_cast<DVPFILEINFOMOVIEW*>(header));
    if (cancelled(abort)) return false;
    probe.remember(path,header->cbSize);
    return true;
}

LONG previewHeaderSize(HMODULE module, LPCWSTR path, HANDLE abort) {
    if (cancelled(abort) || !path || !path[0] || path[1]!=L':' || path[2]!=L'\\') return 0;
    wchar_t drive[]{path[0],L':',L'\\',0};
    if (GetDriveTypeW(drive)!=DRIVE_FIXED) return 0;
    const DWORD attrs=GetFileAttributesW(path);
    if (cancelled(abort) || attrs==INVALID_FILE_ATTRIBUTES ||
        (attrs & (FILE_ATTRIBUTE_DIRECTORY | FILE_ATTRIBUTE_REPARSE_POINT | FILE_ATTRIBUTE_OFFLINE |
                  FILE_ATTRIBUTE_RECALL_ON_DATA_ACCESS | FILE_ATTRIBUTE_RECALL_ON_OPEN))) return 0;
    // Own a separate library reference. Opus can unload the metadata provider
    // while this request drains, without waiting for disk I/O or a parser lock.
    MediaApi local;
    if (!local.load(module)) return 0;
    std::unique_ptr<std::remove_pointer_t<HMODULE>,decltype(&FreeLibrary)> library(local.library,FreeLibrary);
    Probe probe(local);
    if (!probe.scan(path,abort,0) || !probe.streams(Video)) return 0;
    // This is only a prediction. VLC confirms the selected track during playback.
    // Keep the metadata work bounded even if a file reports many tracks.
    DWORD index=0;
    const DWORD count=std::min<DWORD>(probe.streams(Video),16);
    if (count>1) for (DWORD i=0; i<count; ++i) {
        if (cancelled(abort)) return 0;
        if (probe.get(Video,L"Default",i)==L"Yes") { index=i; break; }
    }
    double w=probe.number(Video,L"Width",index), h=probe.number(Video,L"Height",index);
    const double pixel=probe.decimal(Video,L"PixelAspectRatio",index);
    if (pixel>0) w*=pixel;
    const auto rotation=probe.get(Video,L"Rotation",index);
    const auto angle=wcstol(rotation.c_str(),nullptr,10)%180;
    if (angle==90 || angle==-90) std::swap(w,h);
    else if (angle) return 0;
    return w>=1 && h>=1 && w<=32767 && h<=32767 ? MAKELONG(WORD(w+.5),WORD(h+.5)) : 0;
}

void releaseMetadata() {
    std::unique_lock lock(libraryLock);
    recent.clear();
    if (api.library) FreeLibrary(api.library);
    api = {};
}
