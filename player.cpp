#include "shared.h"
#include <shlobj.h>
#include <shellapi.h>
#include <string>
#include <algorithm>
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
    X(audio_set_volume) X(audio_set_mute) X(video_set_mouse_input) X(video_set_key_input)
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

static void play(Session& s) {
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
    if (player) {
        vlc.fn_media_player_set_hwnd(player, reinterpret_cast<HWND>(s.surface));
        vlc.fn_video_set_mouse_input(player, 0);
        vlc.fn_video_set_key_input(player, 0);
        int volume = -1, mute = -1, pause = 0;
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
    LocalFree(args);
    if (!mapping) return 2;
    auto s = static_cast<Session*>(MapViewOfFile(mapping, FILE_MAP_ALL_ACCESS, 0, 0, sizeof(Session)));
    if (!s) { CloseHandle(mapping); return 3; }
    play(*s);
    UnmapViewOfFile(s);
    CloseHandle(mapping);
    return 0;
}

