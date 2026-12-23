#pragma once
// Offline design prototype only. No hooks, session access, disk, clipboard or network.
#include "../media_types.h"
#include <cstdint>
#include <string_view>

namespace report_preview {
enum class Event { SeekMiss, UnexpectedExit, PlaybackProblem };
enum class Action { Unknown, Open, Seek, Play, Pause };
enum class End { Normal, Stop, NewSelection, Delete, Close, Timeout, MediaError, Unexpected };
struct Version { std::uint16_t major, minor, patch, revision; };
struct Snapshot {
    Event event = Event::PlaybackProblem;
    Action action = Action::Unknown;
    Version viewer{}, host{}, vlc{};
    int duration = -1, display = -1, target = -1, actual = -1;
    int releases = -1, requests = -1;
};

// The host must observe the exit of the current helper. A timeout or a
// deliberate job close alone is insufficient evidence of a crash.
inline bool offer(bool sameSession, bool observedExit, End reason) noexcept {
    return sameSession && observedExit && reason == End::Unexpected;
}
inline std::wstring formatName(std::wstring_view extension) {
    // Return only strings drawn from the compiled list. Never copy the input.
    if (extension.size() < 2 || extension.size() > 10 || extension[0] != L'.') return L"unknown";
    for (auto list : {videoExts,audioExts}) {
        std::wstring_view rest(list);
        while (!rest.empty()) {
            auto n=rest.find(L';');
            auto token=rest.substr(0,n);
            if (token.size()==extension.size() &&
                CompareStringOrdinal(extension.data(),int(extension.size()),token.data(),int(token.size()),TRUE)==CSTR_EQUAL)
                return std::wstring(token);
            if(n==std::wstring_view::npos) break;
            rest.remove_prefix(n+1);
        }
    }
    return L"unknown";
}
inline std::wstring version(Version v) {
    if (!v.major && !v.minor && !v.patch && !v.revision) return L"unknown";
    return std::to_wstring(v.major)+L"."+std::to_wstring(v.minor)+L"."+
           std::to_wstring(v.patch)+L"."+std::to_wstring(v.revision);
}
inline std::wstring render(const Snapshot& s, std::wstring_view extension) {
    std::wstring out=L"VLC Media Viewer\r\nProblem: ";
    switch(s.event) {
        case Event::SeekMiss: out+=L"Seek missed"; break;
        case Event::UnexpectedExit: out+=L"Playback helper exited unexpectedly"; break;
        default: out+=L"Playback problem";
    }
    out+=L"\r\nViewer: "+version(s.viewer)+L"\r\nOpus: "+version(s.host)+L"\r\nVLC: "+version(s.vlc);
    out+=L"\r\nFormat: "+formatName(extension)+L"\r\nLast action: ";
    switch(s.action) {
        case Action::Open: out+=L"Open"; break;
        case Action::Seek: out+=L"Seek"; break;
        case Action::Pause: out+=L"Pause"; break;
        case Action::Play: out+=L"Play"; break;
        default: out+=L"unknown";
    }
    auto field=[&](const wchar_t* label,int value) {
        if(value>=0) { out+=L"\r\n"; out+=label; out+=std::to_wstring(value); }
    };
    field(L"Duration (s): ",s.duration);
    field(L"Displayed (s): ",s.display);
    field(L"Last target (s): ",s.target);
    field(L"VLC clock (s): ",s.actual);
    field(L"Bar releases: ",s.releases);
    field(L"Seek requests: ",s.requests);
    return out;
}
}
