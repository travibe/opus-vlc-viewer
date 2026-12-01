#include "shared.h"
#include <shlobj.h>
#include <shellapi.h>
#include <string>
#include <algorithm>
#include <memory>
#include <vlc/libvlc.h>
#include <vlc/libvlc_media.h>
#include <vlc/libvlc_renderer_discoverer.h>
#include <vlc/libvlc_media_player.h>

// Resolve only from the installed 64-bit VLC directory, in this process alone.
#define VLC_FUNCTIONS(X) \
    X(new) X(release) X(get_version) X(media_new_path) X(media_release) X(media_get_stats) \
    X(media_player_new_from_media) X(media_player_release) X(media_player_set_hwnd) \
    X(media_player_play) X(media_player_stop) X(media_player_get_state) \
    X(media_player_set_pause) X(media_player_get_time) X(media_player_get_length) \
    X(media_player_get_position) X(media_player_set_position) X(media_player_is_seekable) \
    X(audio_set_volume) X(audio_set_mute) X(video_set_mouse_input) X(video_set_key_input) \
    X(video_set_callbacks) X(video_set_format_callbacks) X(video_get_track) \
    X(media_tracks_get) X(media_tracks_release)
struct Vlc {
#define FIELD(name) decltype(&libvlc_##name) fn_##name{};
    VLC_FUNCTIONS(FIELD)
#undef FIELD
    bool load() {
        wchar_t programFiles[MAX_PATH]{};
        if (FAILED(SHGetFolderPathW(nullptr, CSIDL_PROGRAM_FILES, nullptr, SHGFP_TYPE_CURRENT, programFiles))) return false;
        std::wstring dir = std::wstring(programFiles) + L"\\VideoLAN\\VLC";
        if (!SetDefaultDllDirectories(LOAD_LIBRARY_SEARCH_SYSTEM32 | LOAD_LIBRARY_SEARCH_USER_DIRS) ||
            !AddDllDirectory(dir.c_str())) return false;
        SetEnvironmentVariableW(L"VLC_PLUGIN_PATH", (dir + L"\\plugins").c_str());
        HMODULE lib = LoadLibraryExW((dir + L"\\libvlc.dll").c_str(), nullptr,
                                     LOAD_LIBRARY_SEARCH_DLL_LOAD_DIR | LOAD_LIBRARY_SEARCH_DEFAULT_DIRS);
        if (!lib) return false;
#define RESOLVE(name) fn_##name = reinterpret_cast<decltype(fn_##name)>(GetProcAddress(lib, "libvlc_" #name)); if (!fn_##name) return false;
        VLC_FUNCTIONS(RESOLVE)
#undef RESOLVE
        return strncmp(fn_get_version(), "3.", 2) == 0;
    }
};

struct VideoTarget { HWND surface; PreviewFrames* frames; };

static LONG trackDisplayAspect(Vlc& vlc, libvlc_media_t* media, libvlc_media_player_t* player) {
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
        double ratio=double(video->i_width)/video->i_height;
        if (video->i_sar_num && video->i_sar_den) ratio *= double(video->i_sar_num)/video->i_sar_den;
        // VLC rotates callback pictures before delivery; track dimensions are unrotated.
        if (video->i_orientation >= libvlc_video_orient_left_top) ratio=1.0/ratio;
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
static void play(Session& s,PreviewFrames* frames) {
    Vlc vlc;
    if (!vlc.load()) { setValue(s.state, RuntimeError); return; }
    const char* options[] = {"--ignore-config", "--no-video-title-show", "--no-osd", "--no-interact", "--no-metadata-network-access"};
    auto instance = vlc.fn_new(static_cast<int>(std::size(options)), options);
    if (!instance) { setValue(s.state, RuntimeError); return; }
    int bytes = WideCharToMultiByte(CP_UTF8, WC_ERR_INVALID_CHARS, s.path, -1, nullptr, 0, nullptr, nullptr);
    std::string path(bytes, '\0');
    if (bytes) WideCharToMultiByte(CP_UTF8, WC_ERR_INVALID_CHARS, s.path, -1, path.data(), bytes, nullptr, nullptr);
    auto media = bytes ? vlc.fn_media_new_path(instance, path.c_str()) : nullptr;
    auto player = media ? vlc.fn_media_player_new_from_media(media) : nullptr;
    VideoTarget target{reinterpret_cast<HWND>(s.surface),frames};
    if (player) {
        if (frames) {
            vlc.fn_video_set_callbacks(player,lockFrame,nullptr,displayFrame,&target);
            vlc.fn_video_set_format_callbacks(player,setupFrames,cleanupFrames);
        } else vlc.fn_media_player_set_hwnd(player,target.surface);
        vlc.fn_video_set_mouse_input(player, 0);
        vlc.fn_video_set_key_input(player, 0);
        int volume = -1, mute = -1, pause = 0;
        ULONGLONG nextAspectCheck=0;
        // Apply the saved levels before the first audio samples arrive.
        vlc.fn_audio_set_volume(player, readValue(s.volume));
        vlc.fn_audio_set_mute(player, readValue(s.mute));
        if (vlc.fn_media_player_play(player) == 0) {
            for (;;) {
                const auto state = vlc.fn_media_player_get_state(player);
                if (state == libvlc_Error || state == libvlc_Ended || state == libvlc_Stopped) {
                    setValue(s.state, state == libvlc_Ended ? Finished : MediaError);
                    break;
                }
                if (state == libvlc_Playing || state == libvlc_Paused) {
                    if (frames && GetTickCount64() >= nextAspectCheck) {
                        LONG aspect=trackDisplayAspect(vlc,media,player);
                        if (readValue(frames->displayAspectMillionths) != aspect) {
                            setValue(frames->displayAspectMillionths,aspect);
                            InvalidateRect(target.surface,nullptr,FALSE);
                        }
                        // Check outside the render callbacks, including when late metadata arrives.
                        nextAspectCheck=GetTickCount64()+(aspect > 0 ? 2000 : 250);
                    }
                    const int nextVolume = readValue(s.volume), nextMute = readValue(s.mute);
                    if (nextVolume != volume && vlc.fn_audio_set_volume(player, nextVolume) == 0) volume = nextVolume;
                    if (nextMute != mute) { vlc.fn_audio_set_mute(player, nextMute); mute = nextMute; }
                    const int nextPause = readValue(s.pause);
                    if (pause != nextPause) { vlc.fn_media_player_set_pause(player, nextPause); pause = nextPause; }
                    LONG seek = InterlockedExchange(&s.seekTo, -1);
                    if (seek >= 0) vlc.fn_media_player_set_position(player, std::clamp(seek, 0L, 1000L) / 1000.f);
                    setValue(s.position, static_cast<LONG>(1000 * vlc.fn_media_player_get_position(player)));
                    setValue(s.seconds, static_cast<LONG>(vlc.fn_media_player_get_time(player) / 1000));
                    setValue(s.duration, static_cast<LONG>(vlc.fn_media_player_get_length(player) / 1000));
                    setValue(s.seekable, vlc.fn_media_player_is_seekable(player));
                    libvlc_media_stats_t stats{};
                    if (vlc.fn_media_get_stats(media, &stats)) {
                        setValue(s.frames, stats.i_displayed_pictures);
                        setValue(s.lostFrames, stats.i_lost_pictures);
                        setValue(s.audioBuffers, stats.i_played_abuffers);
                    }
                    setValue(s.state, state == libvlc_Paused ? Paused : Playing);
                }
                Sleep(50);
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
    HANDLE mapping = argc == 2 ? OpenFileMappingW(FILE_MAP_WRITE | FILE_MAP_READ, FALSE, args[1]) : nullptr;
    std::wstring frameName = argc == 2 ? std::wstring(args[1])+L"-frames" : L"";
    LocalFree(args);
    if (!mapping) return 2;
    auto s = static_cast<Session*>(MapViewOfFile(mapping, FILE_MAP_ALL_ACCESS, 0, 0, sizeof(Session)));
    if (!s) { CloseHandle(mapping); return 3; }
    HANDLE fm = OpenFileMappingW(FILE_MAP_WRITE | FILE_MAP_READ,FALSE,frameName.c_str());
    auto frames = fm ? static_cast<PreviewFrames*>(MapViewOfFile(fm,FILE_MAP_ALL_ACCESS,0,0,sizeof(PreviewFrames))) : nullptr;
    play(*s,frames);
    if (frames) UnmapViewOfFile(frames);
    if (fm) CloseHandle(fm);
    UnmapViewOfFile(s);
    CloseHandle(mapping);
    return 0;
}

