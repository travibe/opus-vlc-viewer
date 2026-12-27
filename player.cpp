#include "shared.h"
#include "media_types.h"
#include <strsafe.h>
#include <cstddef>
#include "seek_clock.h"
#include <shlobj.h>
#include <shellapi.h>
#include <string>
#include <algorithm>
#include <memory>
#include <wrl/client.h>
#include <xmllite.h>
#include <vector>
#include <vlc/libvlc.h>
#include <vlc/libvlc_media.h>
#include <vlc/libvlc_renderer_discoverer.h>
#include <vlc/libvlc_media_player.h>

// Only the helper looks up VLC. Never search PATH, a media folder or HKCU.
static bool installedVlc3(const std::wstring& dir) {
    // Reject relative paths, network/device names and plugin search lists.
    if (dir.size()<4 || dir.size()+16>=MAX_PATH ||
        !((dir[0]>=L'A' && dir[0]<=L'Z') || (dir[0]>=L'a' && dir[0]<=L'z')) ||
        dir[1]!=L':' || dir[2]!=L'\\' || dir.find_first_of(L":;/\"",2)!=std::wstring::npos)
        return false;
    if (GetDriveTypeW(dir.substr(0,3).c_str())!=DRIVE_FIXED) return false;
    for (size_t i=3; i<dir.size();) {
        auto end=dir.find(L'\\',i);
        auto part=dir.substr(i,end-i);
        if (part.empty() || part.back()==L'.' || part.back()==L' ') return false;
        DWORD attr=GetFileAttributesW(dir.substr(0,end).c_str());
        if (attr==INVALID_FILE_ATTRIBUTES || (attr&FILE_ATTRIBUTE_REPARSE_POINT)) return false;
        if (end==std::wstring::npos) break;
        i=end+1;
    }
    for (auto file : {L"\\vlc.exe",L"\\libvlc.dll",L"\\libvlccore.dll",L"\\plugins"}) {
        DWORD attr=GetFileAttributesW((dir+file).c_str());
        if (attr==INVALID_FILE_ATTRIBUTES || (attr&FILE_ATTRIBUTE_REPARSE_POINT) ||
            bool(attr&FILE_ATTRIBUTE_DIRECTORY)!=(wcscmp(file,L"\\plugins")==0)) return false;
    }
    DWORD type{};
    if (!GetBinaryTypeW((dir+L"\\vlc.exe").c_str(),&type) || type!=SCS_64BIT_BINARY) return false;
    auto path=dir+L"\\libvlc.dll";
    DWORD bytes=GetFileVersionInfoSizeW(path.c_str(),nullptr);
    if (!bytes || bytes>1024*1024) return false;
    std::vector<BYTE> data(bytes);
    VS_FIXEDFILEINFO* v{}; UINT len{};
    return GetFileVersionInfoW(path.c_str(),0,bytes,data.data()) &&
        VerQueryValueW(data.data(),L"\\",reinterpret_cast<void**>(&v),&len) &&
        len>=sizeof(*v) && HIWORD(v->dwFileVersionMS)==3;
}

static std::wstring registeredPath(HKEY machine,LPCWSTR key,LPCWSTR value) {
    wchar_t path[MAX_PATH]{};
    DWORD size=sizeof(path);
    if (RegGetValueW(machine,key,value,
            RRF_RT_REG_SZ | RRF_SUBKEY_WOW6464KEY,nullptr,path,&size)==ERROR_SUCCESS &&
        size==(wcslen(path)+1)*sizeof(wchar_t)) return path;
    return {};
}
static std::wstring vlcDirectory(HKEY machine,const std::wstring& standard) {
    // Use machine installer records only. Never parse a command line or a PATH list.
    static constexpr struct { LPCWSTR key, value; bool executable; } records[] = {
        {L"SOFTWARE\\VideoLAN\\VLC",L"InstallDir",false},
        {L"SOFTWARE\\Microsoft\\Windows\\CurrentVersion\\App Paths\\vlc.exe",nullptr,true},
        {L"SOFTWARE\\Microsoft\\Windows\\CurrentVersion\\Uninstall\\VLC media player",L"InstallLocation",false}
    };
    for (auto& record:records) {
        auto dir=registeredPath(machine,record.key,record.value);
        if (dir.empty()) continue;
        if (record.executable) {
            if (dir.size()>1 && dir.front()==L'"' && dir.back()==L'"') dir=dir.substr(1,dir.size()-2);
            constexpr wchar_t suffix[]=L"\\vlc.exe";
            constexpr size_t n=_countof(suffix)-1;
            if (dir.size()<=n || _wcsicmp(dir.c_str()+dir.size()-n,suffix)) continue;
            dir.resize(dir.size()-n);
        }
        if (!dir.empty() && dir.back()==L'\\') dir.pop_back();
        // Keep the normal install on the original fast path.
        if (!_wcsicmp(dir.c_str(),standard.c_str())) {
            if (GetFileAttributesW((standard+L"\\libvlc.dll").c_str())!=INVALID_FILE_ATTRIBUTES) return standard;
            continue; // A stale record must not hide a later valid installation.
        }
        if (installedVlc3(dir)) return dir;
    }
    return standard;
}

// Resolve only from the chosen 64-bit VLC directory, in this process alone.
#define VLC_FUNCTIONS(X) \
    X(new) X(release) X(get_version) X(media_new_callbacks) X(media_new_path) X(media_add_option) X(media_release) X(media_get_stats) \
    X(media_player_new_from_media) X(media_player_release) X(media_player_set_hwnd) \
    X(media_player_set_rate) X(media_player_get_rate) X(media_player_play) X(media_player_stop) X(media_player_get_state) \
    X(media_player_set_pause) X(media_player_get_time) X(media_player_set_time) X(media_player_get_length) \
    X(media_player_get_position) X(media_player_set_position) X(media_player_is_seekable) \
    X(audio_set_volume) X(audio_set_mute) X(video_set_mouse_input) X(video_set_key_input) \
    X(video_set_callbacks) X(video_set_format_callbacks) X(video_get_track) \
    X(audio_get_track_description) X(audio_get_track) X(audio_set_track) \
    X(video_get_spu_description) X(video_get_spu) X(video_set_spu) \
    X(track_description_list_release) X(media_player_next_frame) \
    X(media_tracks_get) X(media_tracks_release)
struct Vlc {
#define FIELD(name) decltype(&libvlc_##name) fn_##name{};
    VLC_FUNCTIONS(FIELD)
#undef FIELD
    bool load() {
        wchar_t programFiles[MAX_PATH]{};
        std::wstring standard;
        if (SUCCEEDED(SHGetFolderPathW(nullptr, CSIDL_PROGRAM_FILES, nullptr, SHGFP_TYPE_CURRENT, programFiles)))
            standard = std::wstring(programFiles) + L"\\VideoLAN\\VLC";
        return loadFrom(vlcDirectory(HKEY_LOCAL_MACHINE,standard));
    }
    bool loadFrom(const std::wstring& dir) {
        if (dir.empty()) return false;
        if (!SetDefaultDllDirectories(LOAD_LIBRARY_SEARCH_SYSTEM32 | LOAD_LIBRARY_SEARCH_USER_DIRS) ||
            !AddDllDirectory(dir.c_str())) return false;
        if (!SetEnvironmentVariableW(L"VLC_PLUGIN_PATH", (dir + L"\\plugins").c_str())) return false;
        HMODULE lib = LoadLibraryExW((dir + L"\\libvlc.dll").c_str(), nullptr,
                                     LOAD_LIBRARY_SEARCH_DLL_LOAD_DIR | LOAD_LIBRARY_SEARCH_SYSTEM32);
        if (!lib) return false;
#define RESOLVE(name) fn_##name = reinterpret_cast<decltype(fn_##name)>(GetProcAddress(lib, "libvlc_" #name)); if (!fn_##name) return false;
        VLC_FUNCTIONS(RESOLVE)
#undef RESOLVE
        return strncmp(fn_get_version(), "3.", 2) == 0;
    }
};

struct VideoTarget { HWND surface; PreviewFrames* frames; };

static LONG trackDisplayAspect(Vlc& vlc, libvlc_media_t* media, libvlc_media_player_t* player,
                               volatile LONG* displaySize) {
    const int selected=vlc.fn_video_get_track(player);
    libvlc_media_track_t** tracks=nullptr;
    const unsigned count=vlc.fn_media_tracks_get(media,&tracks);
    const libvlc_video_track_t* video=nullptr;
    for (unsigned i=0;i<count;++i) {
        auto track=tracks[i];
        if (track->i_type != libvlc_track_video || !track->video) continue;
        if (track->i_id == selected) { video=track->video; break; }
        if (selected < 0) {
            if (video) { video=nullptr; break; }
            video=track->video;
        }
    }
    LONG result=-1;
    if (video && video->i_width && video->i_height) {
        double width=video->i_width, height=video->i_height;
        if (video->i_sar_num && video->i_sar_den) width *= double(video->i_sar_num)/video->i_sar_den;
        // VLC rotates callback pictures before delivery; track dimensions are unrotated.
        if (video->i_orientation >= libvlc_video_orient_left_top) std::swap(width,height);
        const double ratio=width/height;
        if (displaySize && width>=1 && width<=32767 && height>=1 && height<=32767)
            setValue(*displaySize,MAKELONG(WORD(width+.5),WORD(height+.5)));
        if (ratio >= .000001 && ratio <= 2147.0) result=static_cast<LONG>(ratio*1000000+.5);
    }
    if (tracks) vlc.fn_media_tracks_release(tracks,count);
    return result;
}
struct FrameFormat {
    VideoTarget target;
    unsigned width, height, pitch;
    BYTE* discard;
    PreviewFrame* held;
};
static unsigned setupFrames(void** opaque, char* chroma, unsigned* width, unsigned* height,
                            unsigned* pitches, unsigned* lines) {
    auto target = static_cast<VideoTarget*>(*opaque);
    if (!*width || !*height) return 0;
    RECT box{};
    GetClientRect(target->surface,&box);
    const unsigned maxW = box.right > 0 ? std::min<unsigned>(box.right,PreviewWidth) : PreviewWidth;
    const unsigned maxH = box.bottom > 0 ? std::min<unsigned>(box.bottom,PreviewHeight) : PreviewHeight;
    double scale = std::min({1.0,double(maxW)/ *width,double(maxH)/ *height});
    *width = std::max(1u,static_cast<unsigned>(*width * scale + .5));
    *height = std::max(1u,static_cast<unsigned>(*height * scale + .5));
    pitches[0] = (*width * 4 + 31) & ~31u;
    lines[0] = (*height + 31) & ~31u;
    std::unique_ptr<FrameFormat> f(new(std::nothrow) FrameFormat{*target,*width,*height,pitches[0],nullptr,nullptr});
    if (!f) return 0;
    f->discard = static_cast<BYTE*>(_aligned_malloc(pitches[0]*lines[0],32));
    if (!f->discard) return 0;
    memcpy(chroma,"RV32",4);
    *opaque = f.release();
    return 1;
}
static void cleanupFrames(void* opaque) {
    auto f = static_cast<FrameFormat*>(opaque);
    if (f->held) setValue(f->held->busy,0);
    _aligned_free(f->discard);
    delete f;
}
static void* lockFrame(void* opaque,void** planes) {
    auto f = static_cast<FrameFormat*>(opaque);
    auto frames = f->target.frames;
    // VLC may discard a prepared picture during a flush instead of displaying it.
    if (f->held) { setValue(f->held->busy,0); f->held=nullptr; }
    LONG latest = readValue(frames->latest);
    for (int i=0;i<3;++i) {
        auto& slot = frames->slots[i];
        if (i+1 == latest || InterlockedCompareExchange(&slot.busy,1,0) != 0) continue;
        slot.width=f->width; slot.height=f->height; slot.pitch=f->pitch;
        planes[0]=slot.pixels;
        f->held=&slot;
        return &slot;
    }
    // Never wait on the file manager. A newer picture will follow.
    planes[0]=f->discard;
    return nullptr;
}
static void displayFrame(void* opaque,void* picture) {
    if (!picture) return;
    auto f = static_cast<FrameFormat*>(opaque);
    auto slot = static_cast<PreviewFrame*>(picture);
    auto frames = f->target.frames;
    setValue(frames->latest,static_cast<LONG>(slot-frames->slots)+1);
    setValue(slot->busy,0);
    f->held=nullptr;
    InvalidateRect(f->target.surface,nullptr,FALSE);
}
// Enumerate on the helper side so a slow folder cannot stall the Opus file list.
static void nextFolderFile(Session& s) {
    const wchar_t* name = PathFindFileNameW(s.path);
    const std::wstring folder(s.path, static_cast<size_t>(name - s.path));
    if (folder.empty()) return;
    WIN32_FIND_DATAW entry{};
    HANDLE scan = FindFirstFileW((folder + L"*").c_str(),&entry);
    if (scan == INVALID_HANDLE_VALUE) return;
    std::wstring first, next;
    do {
        if ((entry.dwFileAttributes & (FILE_ATTRIBUTE_DIRECTORY | FILE_ATTRIBUTE_HIDDEN | FILE_ATTRIBUTE_SYSTEM)) ||
            mediaKind(entry.cFileName) == MediaKind::Unknown) continue;
        const wchar_t* candidate = entry.cFileName;
        if (first.empty() || _wcsicmp(candidate,first.c_str()) < 0) first = candidate;
        if (_wcsicmp(candidate,name) > 0 && (next.empty() || _wcsicmp(candidate,next.c_str()) < 0))
            next = candidate;
    } while (FindNextFileW(scan,&entry));
    const bool complete = GetLastError() == ERROR_NO_MORE_FILES;
    FindClose(scan);
    if (complete && !first.empty())
        StringCchCopyW(s.nextPath,_countof(s.nextPath),(folder + (next.empty() ? first : next)).c_str());
}
// Ask Windows for artwork in the disposable helper, never on the Opus UI thread.
static bool showCover(Session& s, PreviewFrames& frames, LPCWSTR file) {
    using Microsoft::WRL::ComPtr;
    ComPtr<IShellItemImageFactory> factory;
    if (FAILED(SHCreateItemFromParsingName(file,nullptr,IID_PPV_ARGS(&factory)))) return false;
    HBITMAP bitmap{};
    if (FAILED(factory->GetImage({PreviewHeight,PreviewHeight},SIIGBF_THUMBNAILONLY,&bitmap)) || !bitmap)
        return false;
    BITMAP image{};
    bool ok = false;
    if (GetObjectW(bitmap,sizeof(image),&image) && image.bmWidth > 0 && image.bmHeight > 0 &&
        image.bmWidth <= LONG(PreviewWidth) && image.bmHeight <= LONG(PreviewHeight)) {
        auto& slot = frames.slots[0];
        BITMAPINFO info{};
        info.bmiHeader.biSize = sizeof(BITMAPINFOHEADER);
        info.bmiHeader.biWidth = image.bmWidth;
        info.bmiHeader.biHeight = -image.bmHeight;
        info.bmiHeader.biPlanes = 1;
        info.bmiHeader.biBitCount = 32;
        HDC dc = CreateCompatibleDC(nullptr);
        if (dc && GetDIBits(dc,bitmap,0,image.bmHeight,slot.pixels,&info,DIB_RGB_COLORS) == image.bmHeight) {
            slot.width = image.bmWidth;
            slot.height = image.bmHeight;
            slot.pitch = 4 * slot.width;
            setValue(frames.displayAspectMillionths,-1);
            setValue(frames.latest,1);
            InvalidateRect(reinterpret_cast<HWND>(s.surface),nullptr,FALSE);
            ok = true;
        }
        if (dc) DeleteDC(dc);
    }
    DeleteObject(bitmap);
    return ok;
}
// Check each relative component before following it. Checking only the final
// file's attributes misses junctions in intermediate folders.
static bool playlistChild(const std::wstring& dir, const std::wstring& relative) {
    if (relative.empty() || relative.front() == L'\\' || relative.find(L':') != std::wstring::npos)
        return false;
    size_t start = 0;
    for (;;) {
        const size_t end = relative.find(L'\\',start);
        const auto part = relative.substr(start,end-start);
        if (part.empty()) return false;
        if (part != L".") {
            // Win32 may strip trailing spaces and periods during normalization.
            if (part.back() == L'.' || part.back() == L' ') return false;
            const DWORD attrs = GetFileAttributesW((dir + relative.substr(0,end)).c_str());
            if (attrs == INVALID_FILE_ATTRIBUTES ||
                (attrs & (FILE_ATTRIBUTE_OFFLINE | FILE_ATTRIBUTE_REPARSE_POINT))) return false;
            if (end == std::wstring::npos) return !(attrs & FILE_ATTRIBUTE_DIRECTORY);
            if (!(attrs & FILE_ATTRIBUTE_DIRECTORY)) return false;
        }
        if (end == std::wstring::npos) return false;
        start = end + 1;
    }
}

// ASX is a playlist. Accept local media references and ignore URLs, nested lists
// and embedded player commands. Resolving entries stays in the disposable helper.
static std::vector<std::wstring> localEntries(LPCWSTR path) {
    using Microsoft::WRL::ComPtr;
    if (_wcsicmp(PathFindExtensionW(path),L".asx")) return {path};
    ComPtr<IStream> input;
    if (FAILED(SHCreateStreamOnFileEx(path,STGM_READ | STGM_SHARE_DENY_NONE,0,FALSE,nullptr,&input))) return {};
    STATSTG stat{};
    if (FAILED(input->Stat(&stat,STATFLAG_NONAME)) || stat.cbSize.QuadPart > 1024 * 1024) return {};
    ComPtr<IXmlReader> reader;
    if (FAILED(CreateXmlReader(IID_PPV_ARGS(&reader),nullptr)) ||
        FAILED(reader->SetProperty(XmlReaderProperty_DtdProcessing,DtdProcessing_Prohibit)) ||
        FAILED(reader->SetInput(input.Get()))) return {};
    const std::wstring dir(path,PathFindFileNameW(path)-path);
    std::vector<std::wstring> items;
    XmlNodeType type{};
    bool rootSeen = false;
    UINT entryDepth = 0;
    HRESULT result;
    while ((result = reader->Read(&type)) == S_OK) {
        UINT depth{};
        if (FAILED(reader->GetDepth(&depth))) return {};
        if (type == XmlNodeType_EndElement && depth == entryDepth) entryDepth = 0;
        if (type != XmlNodeType_Element) continue;
        LPCWSTR name{};
        if (FAILED(reader->GetLocalName(&name,nullptr))) return {};
        if (!depth) {
            if (rootSeen || _wcsicmp(name,L"asx")) return {};
            rootSeen = true;
            continue;
        }
        if (!_wcsicmp(name,L"entry") && !reader->IsEmptyElement()) entryDepth = depth;
        if (!entryDepth || depth != entryDepth+1 || _wcsicmp(name,L"ref") || items.size() >= 1024) continue;
        while (reader->MoveToNextAttribute() == S_OK) {
            LPCWSTR key{}, href{};
            if (FAILED(reader->GetLocalName(&key,nullptr)) || _wcsicmp(key,L"href") ||
                FAILED(reader->GetValue(&href,nullptr)) || !*href) continue;
            std::wstring file(href);
            std::replace(file.begin(),file.end(),L'/',L'\\');
            if (mediaKind(file.c_str()) == MediaKind::Unknown ||
                !_wcsicmp(PathFindExtensionW(file.c_str()),L".asx")) continue;
            if (!playlistChild(dir,file)) continue;
            items.push_back(dir + file);
            entryDepth = 0;
            break;
        }
        reader->MoveToElement();
    }
    // Never play a valid-looking prefix of a truncated playlist.
    if (result != S_FALSE || !rootSeen) return {};
    return items;
}

// Publish numeric choices only. Do not expose names from arbitrary media tags.
static void updateTracks(Vlc& vlc, libvlc_media_player_t* player, TrackList& list,
                         bool subtitles, bool refresh) {
    const LONG slot = InterlockedExchange(&list.request,0) - 1;
    if (slot >= 0 && slot < readValue(list.count) && slot < TrackLimit) {
        const int id = readValue(list.ids[slot]);
        if (subtitles) vlc.fn_video_set_spu(player,id);
        else vlc.fn_audio_set_track(player,id);
    }
    if (!refresh && slot < 0) return;
    if (refresh) {
        auto head = subtitles ? vlc.fn_video_get_spu_description(player) : vlc.fn_audio_get_track_description(player);
        LONG n = 0;
        if (subtitles) setValue(list.ids[n++],-1);
        for (auto t=head; t && n<TrackLimit; t=t->p_next)
            if (t->i_id >= 0) setValue(list.ids[n++],t->i_id);
        if (head) vlc.fn_track_description_list_release(head);
        setValue(list.count,n);
    }
    setValue(list.active, subtitles ? vlc.fn_video_get_spu(player) : vlc.fn_audio_get_track(player));
}

#include "preview_input.h"
// Callback inputs lack the original filename for VLC subtitle discovery.
// Probe only same-stem siblings in the helper and defer to VLC on uncertainty.
static bool needsPath(LPCWSTR file) {
    const auto ext=PathFindExtensionW(file);
    std::wstring pattern(file,static_cast<size_t>(ext-file));
    pattern+=L".*";
    WIN32_FIND_DATAW data{};
    HANDLE search=FindFirstFileExW(pattern.c_str(),FindExInfoBasic,&data,FindExSearchNameMatch,nullptr,0);
    if(search==INVALID_HANDLE_VALUE)return true;
    unsigned count=0;
    bool keep=true;
    do {
        auto suffix=PathFindExtensionW(data.cFileName);
        if(++count>32 || (*suffix && !wcschr(suffix,L';') &&
            StrStrIW(L";.srt;.ass;.ssa;.vtt;.idx;.sub;.smi;.sami;.sbv;.ttml;.sup;.usf;.txt;.mpl;.aqt;.jss;.rt;.psb;.utf;.utf8;.utf-8;.scc;",
                      (std::wstring(L";")+suffix+L";").c_str())))break;
        if(!FindNextFileW(search,&data)){keep=GetLastError()!=ERROR_NO_MORE_FILES;break;}
    }while(true);
    FindClose(search);
    return keep;
}
static void play(HANDLE request,HANDLE released,Vlc& vlc,Session& s,PreviewFrames* frames,bool supportsRepeat,bool supportsRate,bool preferCover,
                 LPCWSTR file,bool hasNext,bool extended,bool segment,volatile LONG* displaySize) {
    if (extended) {
        for (auto list : {&s.audioTracks,&s.subtitles}) {
            setValue(list->count,0);
            setValue(list->request,0);
        }
        setValue(s.lastSeekSeconds,-1);
        setValue(s.rawSeconds,-1);
        setValue(s.seekCount,0);
        setValue(s.step,0);
        unsigned major{},minor{},patch{};
        if (sscanf_s(vlc.fn_get_version(),"%u.%u.%u",&major,&minor,&patch) == 3)
            setValue(s.vlcVersion,LONG(major*1000000+minor*1000+patch));
    }
    const bool audio = frames && mediaKind(file) == MediaKind::Audio;
    const bool cover = audio && preferCover && showCover(s,*frames,file);
    const bool spectrum = audio && !cover;
    const char* options[] = {"--ignore-config", "--no-video-title-show", "--no-osd", "--no-interact",
                             "--no-metadata-network-access", "--avcodec-hw=none", "--audio-visual=visual"};
    const char* nativeOptions[] = {"--ignore-config","--no-video-title-show","--no-osd","--no-interact",
                                   "--no-metadata-network-access","--avcodec-hw=d3d11va","--vout=direct3d11"};
    auto instance = frames ? vlc.fn_new(static_cast<int>(std::size(options)) - (spectrum ? 0 : 1),options)
                           : vlc.fn_new(static_cast<int>(std::size(nativeOptions)),nativeOptions);
    if (!instance) { setValue(s.state, RuntimeError); return; }
    int bytes = WideCharToMultiByte(CP_UTF8, WC_ERR_INVALID_CHARS, file, -1, nullptr, 0, nullptr, nullptr);
    std::string path(bytes, '\0');
    if (bytes) WideCharToMultiByte(CP_UTF8, WC_ERR_INVALID_CHARS, file, -1, path.data(), bytes, nullptr, nullptr);
    PreviewInput input(file);
    wchar_t drive[]={file[0],L':',L'\\',0};
    // Keep drive detection and decoder checks off Opus's UI thread.
    const bool fixed=extended && !frames && file[0] && file[1]==L':' && GetDriveTypeW(drive)==DRIVE_FIXED;
    if(extended && !frames && readValue(s.autoMode) && !fixed){
        setValue(s.needStandard,1);
        setValue(s.state,MediaError);
        vlc.fn_release(instance);
        return;
    }
    const bool direct=extended && request && released && !hasNext && !wcscmp(file,s.path)
        && fixed && !needsPath(file);
    if(extended)setValue(s.directInput,direct);
    auto media = direct ?
        vlc.fn_media_new_callbacks(instance,PreviewInput::open,PreviewInput::read,
                                   PreviewInput::seek,PreviewInput::close,&input)
        : (bytes ? vlc.fn_media_new_path(instance, path.c_str()) : nullptr);
    // VLC 3 treats callback inputs as slow to seek. Its MP4 demuxer may
    // preload many seconds before updating the clock. Use VLC's avformat
    // demuxer for these containers, retaining VLC's video decoder/output.
    const auto ext=PathFindExtensionW(file);
    if(media && direct && (!_wcsicmp(ext,L".mp4")||!_wcsicmp(ext,L".mov")||!_wcsicmp(ext,L".avi")))
        vlc.fn_media_add_option(media,":demux=avformat");
    if (media && cover) vlc.fn_media_add_option(media,":no-video");
    // Starting a video with :start-paused can leave VLC 3 without a first
    // frame, even after a successful seek. Prime video silently in the helper.
    bool prime=extended && !audio && readValue(s.primeStill) && readValue(s.pause);
    if (media && !prime && readValue(s.pause)) vlc.fn_media_add_option(media,":start-paused");
    auto player = media ? vlc.fn_media_player_new_from_media(media) : nullptr;
    VideoTarget target{reinterpret_cast<HWND>(s.surface),frames};
    if (player) {
        if (spectrum) setValue(frames->displayAspectMillionths,-1);
        if (frames) {
            vlc.fn_video_set_callbacks(player,lockFrame,nullptr,displayFrame,&target);
            vlc.fn_video_set_format_callbacks(player,setupFrames,cleanupFrames);
        } else vlc.fn_media_player_set_hwnd(player,target.surface);
        vlc.fn_video_set_mouse_input(player, 0);
        vlc.fn_video_set_key_input(player, 0);
        int volume = -1, mute = -1, pause = 0, appliedRate = 100;
        ULONGLONG nextAspectCheck=0, nextTrackCheck=0;
        SeekClock timeline;
        LONG a=-1,b=-1;
        // Apply the saved levels before the first audio samples arrive.
        vlc.fn_audio_set_volume(player, prime ? 0 : readValue(s.volume));
        vlc.fn_audio_set_mute(player, prime ? 1 : readValue(s.mute));
        bool played = false;
        ULONGLONG primeStart=0;
        bool checkDecoder=extended && !frames && readValue(s.autoMode);
        auto updateStats = [&] {
            libvlc_media_stats_t stats{};
            if (vlc.fn_media_get_stats(media, &stats)) {
                // Module presence indicates VLC loaded the D3D11VA backend.
                // It does not measure GPU utilization. Check once per open.
                if(checkDecoder && stats.i_displayed_pictures>=3) {
                    checkDecoder=false;
                    if(!GetModuleHandleW(L"libd3d11va_plugin.dll")) setValue(s.needStandard,1);
                }
                setValue(s.frames, stats.i_displayed_pictures);
                setValue(s.lostFrames, stats.i_lost_pictures);
                setValue(s.audioBuffers, stats.i_played_abuffers);
                // Very short audio can finish before a device buffer is reported.
                played = played || stats.i_decoded_audio > 0 || stats.i_played_abuffers > 0 ||
                         (!audio && stats.i_displayed_pictures > 0);
            }
        };
        if (vlc.fn_media_player_play(player) == 0) {
            for (;;) {
                const auto state = vlc.fn_media_player_get_state(player);
                if (state == libvlc_Error || state == libvlc_Ended || state == libvlc_Stopped) {
                    // VLC can report Ended for an empty payload with a valid duration.
                    // A single real picture may arrive between polls. Cover art doesn't count.
                    updateStats();
                    // Very short audio can reach Ended before LibVLC publishes
                    // its decoder counters. Only recheck this ambiguous case,
                    // in the disposable helper, never on the Opus UI thread.
                    if (audio && state==libvlc_Ended && !played) {
                        for (int i=0;i<10 && !played;++i) {
                            Sleep(15);
                            updateStats();
                        }
                    }
                    const bool picture = !audio && frames && readValue(frames->latest);
                    const bool completed = state == libvlc_Ended && (played || picture);
                    if (hasNext) setValue(s.state,Opening);
                    else {
                        if (completed && supportsRepeat && readValue(s.repeatMode) == RepeatFolder) nextFolderFile(s);
                        setValue(s.state, completed ? Finished : MediaError);
                    }
                    break;
                }
                if (state == libvlc_Playing || state == libvlc_Paused) {
                    if ((frames || extended) && !audio && GetTickCount64() >= nextAspectCheck) {
                        LONG aspect=trackDisplayAspect(vlc,media,player,displaySize);
                        if (extended && aspect>0) setValue(s.displayAspect,aspect);
                        if (frames && readValue(frames->displayAspectMillionths) != aspect) {
                            setValue(frames->displayAspectMillionths,aspect);
                            InvalidateRect(target.surface,nullptr,FALSE);
                        }
                        // Check outside the render callbacks, including when late metadata arrives.
                        nextAspectCheck=GetTickCount64()+(aspect > 0 ? 2000 : 250);
                    }
                    const bool wantsPause=readValue(s.pause)!=0;
                    if(prime && (!wantsPause || state==libvlc_Paused))prime=false;
                    if(prime && !primeStart)primeStart=GetTickCount64();
                    const int nextVolume = prime ? 0 : readValue(s.volume);
                    const int nextMute = prime ? 1 : readValue(s.mute);
                    if (nextVolume != volume && vlc.fn_audio_set_volume(player, nextVolume) == 0) volume = nextVolume;
                    if (nextMute != mute) { vlc.fn_audio_set_mute(player, nextMute); mute = nextMute; }
                    if (supportsRate) {
                        LONG requested = readValue(s.ratePercent);
                        if (requested != appliedRate) {
                            if (vlc.fn_media_player_set_rate(player,requested / 100.f) == 0)
                                appliedRate = static_cast<int>(vlc.fn_media_player_get_rate(player)*100.f + .5f);
                            // Preserve a later click if it arrived while VLC was applying this one.
                            InterlockedCompareExchange(&s.ratePercent,appliedRate,requested);
                        }
                        setValue(s.appliedRate,appliedRate);
                    }
                    const bool ready=!prime || (frames ? readValue(frames->latest)>0 : readValue(s.frames)>0) ||
                                     GetTickCount64()-primeStart>=500;
                    const int nextPause = wantsPause && ready;
                    if (pause != nextPause) {
                        vlc.fn_media_player_set_pause(player, nextPause);
                        if (!nextPause) timeline.resume();
                        pause = nextPause;
                    }
                    if (extended) {
                        const bool refresh = GetTickCount64() >= nextTrackCheck;
                        if (refresh) nextTrackCheck=GetTickCount64()+1500;
                        updateTracks(vlc,player,s.audioTracks,false,refresh);
                        if (!audio) updateTracks(vlc,player,s.subtitles,true,refresh);
                        if (!nextPause || audio) setValue(s.step,0);
                        else if (state == libvlc_Paused && InterlockedExchange(&s.step,0))
                            vlc.fn_media_player_next_frame(player);
                    }
                    const LONG requestedSeek = readValue(s.seekTo);
                    LONG seek = requestedSeek;
                    LONG seconds = InterlockedExchange(&s.wheelSeconds,0);
                    const auto length = vlc.fn_media_player_get_length(player);
                    const auto now = GetTickCount64();
                    const auto raw = vlc.fn_media_player_get_time(player);
                    if (extended) setValue(s.rawSeconds, raw<0 ? -1 : LONG(raw/1000));
                    auto shown = timeline.sample(raw, now, appliedRate);
                    if (seek >= 0) {
                        seek = std::clamp(seek, 0L, 1000L);
                        if (length > 0) {
                            // Use the same absolute clock as wheel seeking.
                            shown = seekTargetMs(length, seek);
                            vlc.fn_media_player_set_time(player,shown);
                            timeline.request(shown,now);
                        } else vlc.fn_media_player_set_position(player, seek / 1000.f);
                    }
                    if (seconds && length > 0 && vlc.fn_media_player_is_seekable(player)) {
                        shown = std::clamp<libvlc_time_t>(shown + seconds * 1000LL, 0, length - 1);
                        vlc.fn_media_player_set_time(player,shown);
                        timeline.request(shown,now);
                    }
                    if (extended && (seek >= 0 || seconds)) {
                        setValue(s.lastSeekSeconds,length > 0 ? LONG(shown/1000) : -1);
                        InterlockedIncrement(&s.seekCount);
                    }
                    // Loop in the helper on the existing clock. Do not count
                    // automatic returns to A as user-initiated seeks.
                    if (segment) {
                        LONG duration=length>0 && length<=LONG_MAX ? LONG(length) : 0;
                        if (readValue(s.abLength)!=duration) setValue(s.abLength,duration);
                        LONG command=InterlockedExchange(&s.abCommand,0);
                        if (command || (a>=0 && (!duration || b>duration))) {
                            if (!duration || command!=1 || b>=0) a=b=-1;
                            else if (shown>=0 && shown<duration) {
                                // Clicking B too early moves A instead of spinning.
                                if (a<0 || shown-a<250) a=LONG(shown);
                                else b=LONG(shown);
                            }
                            setValue(s.abStart,a);
                            setValue(s.abEnd,b);
                        }
                        if (b>=0 && !nextPause && state==libvlc_Playing && (shown>=b || (shown>=0 && shown<a))) {
                            shown=a;
                            vlc.fn_media_player_set_time(player,shown);
                            timeline.request(shown,now);
                            InterlockedIncrement(&s.abWraps);
                        }
                    }
                    const LONG position = length > 0 && shown >= 0
                        ? seekBarPosition(length,shown)
                        : static_cast<LONG>(1000 * vlc.fn_media_player_get_position(player));
                    setValue(s.position,position);
                    setValue(s.seconds,static_cast<LONG>(std::max<libvlc_time_t>(shown,0) / 1000));
                    setValue(s.duration,static_cast<LONG>(length / 1000));
                    setValue(s.seekable, vlc.fn_media_player_is_seekable(player));
                    // Acknowledge only the target we handled. A more recent
                    // click can arrive while set_time is running.
                    if (requestedSeek >= 0) InterlockedCompareExchange(&s.seekTo,-1,requestedSeek);
                    updateStats();
                    setValue(s.state, state == libvlc_Paused ? Paused : Playing);
                }
                if(!direct) Sleep(50);
                else if(WaitForSingleObject(request,50)==WAIT_OBJECT_0) {
                    if(input.retire())SetEvent(released);
                    break;
                }
            }
        } else setValue(s.state, MediaError);
        vlc.fn_media_player_stop(player);
        vlc.fn_media_player_release(player);
    } else setValue(s.state, MediaError);
    if (media) vlc.fn_media_release(media);
    vlc.fn_release(instance);
}

int WINAPI wWinMain(HINSTANCE,HINSTANCE,PWSTR,int) {
    int argc{};
    auto args = CommandLineToArgvW(GetCommandLineW(), &argc);
    const bool preferCover = argc == 4 && !wcscmp(args[3],L"cover");
    const bool sizing = (argc==3 || preferCover) && !wcscmp(args[2],L"standalone-v1");
    const bool segment = sizing || ((argc==3 || preferCover) && !wcscmp(args[2],L"unified-rc6"));
    const bool extended = segment;
    const bool supportsRate = extended || ((argc == 3 || preferCover) && !wcscmp(args[2],L"rate-v1"));
    HANDLE mapping = (argc == 2 || supportsRate) ? OpenFileMappingW(FILE_MAP_WRITE | FILE_MAP_READ, FALSE, args[1]) : nullptr;
    std::wstring frameName = mapping ? std::wstring(args[1])+L"-frames" : L"";
    HANDLE request=mapping?OpenEventW(SYNCHRONIZE,FALSE,(std::wstring(args[1])+L"-release").c_str()):nullptr;
    HANDLE released=request?OpenEventW(EVENT_MODIFY_STATE,FALSE,(std::wstring(args[1])+L"-released").c_str()):nullptr;
    LocalFree(args);
    if (!mapping) return 2;
    auto s = static_cast<Session*>(MapViewOfFile(mapping, FILE_MAP_ALL_ACCESS, 0, 0, sizing ? sizeof(Session) :
        segment ? offsetof(Session,displaySize) : supportsRate ? offsetof(Session,vlcVersion) : offsetof(Session,ratePercent)));
    const bool supportsRepeat = s != nullptr;
    // Opus may keep the previous plugin DLL loaded until its open preview is closed.
    if (!s && !supportsRate) s = static_cast<Session*>(MapViewOfFile(mapping,FILE_MAP_ALL_ACCESS,0,0,offsetof(Session,repeatMode)));
    if (!s) { CloseHandle(mapping); return 3; }
    HANDLE fm = OpenFileMappingW(FILE_MAP_WRITE | FILE_MAP_READ,FALSE,frameName.c_str());
    auto frames = fm ? static_cast<PreviewFrames*>(MapViewOfFile(fm,FILE_MAP_ALL_ACCESS,0,0,sizeof(PreviewFrames))) : nullptr;
    HRESULT com = CoInitializeEx(nullptr,COINIT_APARTMENTTHREADED);
    auto entries = localEntries(s->path);
    Vlc vlc;
    if (entries.empty()) setValue(s->state,MediaError);
    else if (!vlc.load()) setValue(s->state,RuntimeError);
    else for (size_t i=0; i<entries.size(); ++i) {
        if (i) {
            if (readValue(s->state) != Opening) break;
            if (frames) {
                setValue(frames->latest,0);
                setValue(frames->displayAspectMillionths,0);
            }
            setValue(s->frames,0);
            setValue(s->audioBuffers,0);
            setValue(s->seekable,0);
        }
        play(request,released,vlc,*s,frames,supportsRepeat,supportsRate,preferCover && SUCCEEDED(com),entries[i].c_str(),
             i+1<entries.size(),extended,segment && entries.size()==1,sizing ? &s->displaySize : nullptr);
    }
    if(request)CloseHandle(request);
    if(released)CloseHandle(released);
    if (SUCCEEDED(com)) CoUninitialize();
    if (frames) UnmapViewOfFile(frames);
    if (fm) CloseHandle(fm);
    UnmapViewOfFile(s);
    CloseHandle(mapping);
    return 0;
}

