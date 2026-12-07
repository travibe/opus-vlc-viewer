#pragma once
#include <windows.h>
#include <shlwapi.h>
#include <cwchar>
#include <string>

static const wchar_t videoExts[] = L".mp4;.mkv;.avi;.mov;.webm;.m4v;.mpg;.mpeg;.ts;.m2ts;.wmv;.flv;.ogv;.vob;.3gp";
static const wchar_t audioExts[] = L".mp3;.flac;.wav;.m4a;.aac;.ogg;.opus;.wma;.aiff";
enum class MediaKind { Unknown, Video, Audio };
inline MediaKind mediaKind(const wchar_t* path) {
    if (!path || !*path) return MediaKind::Unknown;
    const wchar_t* ext = PathFindExtensionW(path);
    if (!*ext || wcschr(ext, L';')) return MediaKind::Unknown;
    std::wstring key = L";" + std::wstring(ext) + L";";
    if (StrStrIW((L";" + std::wstring(videoExts) + L";").c_str(), key.c_str())) return MediaKind::Video;
    if (StrStrIW((L";" + std::wstring(audioExts) + L";").c_str(), key.c_str())) return MediaKind::Audio;
    return MediaKind::Unknown;
}
