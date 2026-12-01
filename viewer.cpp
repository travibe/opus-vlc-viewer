#include "shared.h"
#include <windowsx.h>
#include <commctrl.h>
#include <objbase.h>
#include <shlwapi.h>
#include <strsafe.h>
#include <algorithm>
#include <new>
#include <string>
#include "viewer plugins.h"

static HINSTANCE module;
static const wchar_t windowClass[] = L"OpusVlcViewer01";
static const wchar_t videoExts[] = L".mp4;.mkv;.avi;.mov;.webm;.m4v;.mpg;.mpeg;.ts;.m2ts;.wmv;.flv;.ogv;.vob;.3gp";
static const wchar_t audioExts[] = L".mp3;.flac;.wav;.m4a;.aac;.ogg;.opus;.wma;.aiff";
static volatile LONG savedVolume = 65, savedMute = 0;
enum { StartTimer = 1, RefreshTimer, PlayId = 101, MuteId, SeekId, VolumeId, StatusId };

static int mediaType(const wchar_t* path) {
    if (!path || !*path) return -1;
    const wchar_t* ext = PathFindExtensionW(path);
    if (!*ext || wcschr(ext, L';')) return -1;
    std::wstring key = L";" + std::wstring(ext) + L";";
    if (StrStrIW((L";" + std::wstring(videoExts) + L";").c_str(), key.c_str())) return DVPMajorType_Movie;
    if (StrStrIW((L";" + std::wstring(audioExts) + L";").c_str(), key.c_str())) return DVPMajorType_Sound;
    return -1;
}
static void caption(HWND w, const wchar_t* text) {
    wchar_t old[160]{};
    GetWindowTextW(w, old, _countof(old));
    if (wcscmp(old, text)) SetWindowTextW(w, text);
}

static LRESULT CALLBACK seekBarProcedure(HWND bar, UINT msg, WPARAM wp, LPARAM lp,
                                         UINT_PTR subclassId, DWORD_PTR) {
    if (msg == WM_NCDESTROY) RemoveWindowSubclass(bar, seekBarProcedure, subclassId);
    if (msg == WM_LBUTTONDOWN) {
        RECT thumb{};
        SendMessageW(bar, TBM_GETTHUMBRECT, 0, reinterpret_cast<LPARAM>(&thumb));
        const POINT point{GET_X_LPARAM(lp), GET_Y_LPARAM(lp)};
        if (!PtInRect(&thumb, point)) {
            // The thumb's center stops half a thumb short of each channel edge.
            RECT channel{};
            SendMessageW(bar, TBM_GETCHANNELRECT, 0, reinterpret_cast<LPARAM>(&channel));
            const LONG width = thumb.right - thumb.left;
            const LONG minimum = static_cast<LONG>(SendMessageW(bar, TBM_GETRANGEMIN, 0, 0));
            const LONG maximum = static_cast<LONG>(SendMessageW(bar, TBM_GETRANGEMAX, 0, 0));
            const LONG left = channel.left + width / 2;
            const LONG right = channel.right - (width + 1) / 2;
            if (right <= left) return 0;
            const LONG x = std::clamp(point.x, left, right);
            const LONG position = minimum + MulDiv(x - left, maximum - minimum, right - left);
            SendMessageW(bar, TBM_SETPOS, TRUE, position);
            SendMessageW(GetParent(bar), WM_HSCROLL, TB_THUMBPOSITION, reinterpret_cast<LPARAM>(bar));
            // Start a native thumb drag here so click-and-drag works in one gesture.
            lp = MAKELPARAM(x, (thumb.top + thumb.bottom) / 2);
        }
    }
    return DefSubclassProc(bar, msg, wp, lp);
}

struct Pane {
    HWND wnd{}, surface{}, play{}, mute{}, seek{}, volume{}, status{};
    HANDLE job{}, process{}, mapping{};
    Session* session{};
    std::wstring path;
    bool dragging{}, registered{};
    void registerLock(const wchar_t* file) {
        DVPNMREGISTERFORCLOSE note{};
        note.hdr = {wnd, static_cast<UINT_PTR>(GetDlgCtrlID(wnd)), DVPN_REGISTERFORCLOSE};
        note.cbSize = sizeof(note);
        note.hwndPlugin = wnd;
        note.szPath = file;
        registered = *file != 0;
        SendMessageW(GetParent(wnd), WM_NOTIFY, note.hdr.idFrom, reinterpret_cast<LPARAM>(&note));
    }
    void stop(bool waitForFile = false) {
        KillTimer(wnd, StartTimer);
        KillTimer(wnd, RefreshTimer);
        // Each selection owns a job. Closing it cancels even a hung codec without
        // calling libvlc_stop on the file manager's UI thread.
        if (job) { CloseHandle(job); job = nullptr; }
        if (process) {
            if (waitForFile) WaitForSingleObject(process, 1000);
            CloseHandle(process); process = nullptr;
        }
        if (session) { UnmapViewOfFile(session); session = nullptr; }
        if (mapping) { CloseHandle(mapping); mapping = nullptr; }
        if (registered) registerLock(L"");
        dragging = false;
    }
    bool start() {
        GUID id{};
        wchar_t guid[40]{}, self[32768]{};
        if (FAILED(CoCreateGuid(&id)) || !StringFromGUID2(id, guid, _countof(guid))) return false;
        std::wstring name = L"Local\\OpusVlcViewer-" + std::wstring(guid);
        mapping = CreateFileMappingW(INVALID_HANDLE_VALUE, nullptr, PAGE_READWRITE, 0, sizeof(Session), name.c_str());
        if (!mapping || GetLastError() == ERROR_ALREADY_EXISTS) return false;
        session = static_cast<Session*>(MapViewOfFile(mapping, FILE_MAP_ALL_ACCESS, 0, 0, sizeof(Session)));
        if (!session || FAILED(StringCchCopyW(session->path, _countof(session->path), path.c_str()))) return false;
        session->surface = reinterpret_cast<UINT64>(surface);
        session->volume = readValue(savedVolume); session->mute = readValue(savedMute); session->seekTo = -1;
        job = CreateJobObjectW(nullptr, nullptr);
        JOBOBJECT_EXTENDED_LIMIT_INFORMATION limits{};
        limits.BasicLimitInformation.LimitFlags = JOB_OBJECT_LIMIT_KILL_ON_JOB_CLOSE;
        if (!job || !SetInformationJobObject(job, JobObjectExtendedLimitInformation, &limits, sizeof(limits))) return false;
        DWORD len = GetModuleFileNameW(module, self, _countof(self));
        if (!len || len >= _countof(self)) return false;
        std::wstring exe(self, len);
        exe.resize(exe.find_last_of(L'\\') + 1);
        exe += L"OpusVlcPlayer.exe";
        std::wstring cmd = L"\"" + exe + L"\" \"" + name + L"\"";
        STARTUPINFOW si{sizeof(si)};
        PROCESS_INFORMATION pi{};
        if (!CreateProcessW(exe.c_str(), cmd.data(), nullptr, nullptr, FALSE,
                            CREATE_SUSPENDED | CREATE_NO_WINDOW, nullptr, nullptr, &si, &pi)) return false;
        process = pi.hProcess;
        bool ok = AssignProcessToJobObject(job, process) && ResumeThread(pi.hThread) != DWORD(-1);
        if (!ok) TerminateProcess(process, 1);
        CloseHandle(pi.hThread);
        if (ok) SetTimer(wnd, RefreshTimer, 125, nullptr);
        return ok;
    }
    HWND control(const wchar_t* type, const wchar_t* label, DWORD style, int id) {
        HWND c = CreateWindowExW(0, type, label, WS_CHILD | WS_VISIBLE | style, 0,0,1,1,wnd,
                                 reinterpret_cast<HMENU>(static_cast<INT_PTR>(id)), module, nullptr);
        SendMessageW(c, WM_SETFONT, reinterpret_cast<WPARAM>(GetStockObject(DEFAULT_GUI_FONT)), FALSE);
        return c;
    }
    bool init() {
        INITCOMMONCONTROLSEX cc{sizeof(cc), ICC_BAR_CLASSES};
        InitCommonControlsEx(&cc);
        surface = control(L"STATIC", L"", SS_BLACKRECT | WS_CLIPCHILDREN, 0);
        play = control(L"BUTTON", L"Play", BS_PUSHBUTTON, PlayId);
        mute = control(L"BUTTON", readValue(savedMute) ? L"Unmute" : L"Mute", BS_PUSHBUTTON, MuteId);
        seek = control(TRACKBAR_CLASSW, L"Seek", TBS_NOTICKS, SeekId);
        volume = control(TRACKBAR_CLASSW, L"Volume", TBS_NOTICKS, VolumeId);
        status = control(L"STATIC", L"", SS_CENTERIMAGE | SS_ENDELLIPSIS | SS_NOPREFIX, StatusId);
        SendMessageW(seek, TBM_SETRANGE, FALSE, MAKELPARAM(0,1000));
        SendMessageW(volume, TBM_SETRANGE, FALSE, MAKELPARAM(0,100));
        SendMessageW(volume, TBM_SETPOS, TRUE, readValue(savedVolume));
        return surface && play && mute && seek && volume && status &&
               SetWindowSubclass(seek, seekBarProcedure, 1, 0);
    }
    void layout() {
        RECT r{}; GetClientRect(wnd,&r);
        int w = r.right, h = r.bottom;
        const int row = MulDiv(26, GetDpiForWindow(wnd), 96);
        const int y = std::max(0,h - 2*row);
        const int button = std::min(w/4, (row*5)/2);
        const int vol = std::min(w/3, row*4);
        MoveWindow(surface,0,0,w,y,TRUE);
        MoveWindow(seek,0,y,w,row,TRUE);
        MoveWindow(play,0,y+row,button,row,TRUE);
        MoveWindow(status,button+2,y+row,std::max(0,w-2*button-vol-2),row,TRUE);
        MoveWindow(mute,w-button-vol,y+row,button,row,TRUE);
        MoveWindow(volume,w-vol,y+row,vol,row,TRUE);
    }
    void load(const wchar_t* file) {
        std::wstring next(file);
        stop();
        path.swap(next);
        SendMessageW(seek, TBM_SETPOS, TRUE, 0);
        caption(status,L"Opening...");
        caption(play,L"Pause");
        EnableWindow(seek,FALSE);
        EnableWindow(play,FALSE);
        registerLock(path.c_str());
        SetTimer(wnd, StartTimer, 100, nullptr);
    }
    void refresh() {
        if (!session) return;
        LONG state = readValue(session->state);
        if (state <= Paused && WaitForSingleObject(process,0) == WAIT_OBJECT_0) {
            state = MediaError; setValue(session->state, state);
        }
        bool live = state == Playing || state == Paused;
        EnableWindow(play,live || state == Finished);
        EnableWindow(seek,live && readValue(session->seekable));
        caption(play,state == Finished ? L"Replay" : state == Paused ? L"Play" : L"Pause");
        if (!dragging && GetCapture() != seek) SendMessageW(seek,TBM_SETPOS,TRUE,readValue(session->position));
        if (live) {
            wchar_t buf[80];
            LONG now = readValue(session->seconds), duration = readValue(session->duration);
            swprintf_s(buf,L"%ld:%02ld / %ld:%02ld",now/60,now%60,duration/60,duration%60);
            caption(status,buf);
        } else if (state == Finished) caption(status,L"Finished");
        else if (state == MediaError) caption(status,L"VLC could not play this file");
        else if (state == RuntimeError) caption(status,L"64-bit VLC 3.x required");
        if (state >= Finished) KillTimer(wnd,RefreshTimer);
    }
};

static LRESULT CALLBACK procedure(HWND w, UINT msg, WPARAM wp, LPARAM lp) {
    auto p = reinterpret_cast<Pane*>(GetWindowLongPtrW(w,GWLP_USERDATA));
    if (msg == WM_NCCREATE) {
        p = new(std::nothrow) Pane;
        if (!p) return FALSE;
        p->wnd = w;
        SetWindowLongPtrW(w,GWLP_USERDATA,reinterpret_cast<LONG_PTR>(p));
    }
    if (!p) return DefWindowProcW(w,msg,wp,lp);
    switch (msg) {
    case WM_CREATE: return p->init() ? 0 : -1;
    case WM_SIZE: case DVPLUGINMSG_RESIZE: p->layout(); return 0;
    case DVPLUGINMSG_LOADW:
        if (!lp || mediaType(reinterpret_cast<LPCWSTR>(lp)) < 0) return FALSE;
        p->load(reinterpret_cast<LPCWSTR>(lp)); return TRUE;
    case DVPLUGINMSG_GETIMAGEINFOW:
        if (lp && !p->path.empty()) {
            auto info = reinterpret_cast<LPVIEWERPLUGINFILEINFOW>(lp);
            info->dwFlags = DVPFIF_CanReturnViewer;
            info->wMajorType = static_cast<WORD>(mediaType(p->path.c_str())); return TRUE;
        }
        return FALSE;
    case DVPLUGINMSG_CLEAR: case DVPLUGINMSG_CLEARFORDELETE:
        p->stop(msg == DVPLUGINMSG_CLEARFORDELETE); p->path.clear();
        caption(p->status,L""); EnableWindow(p->play,FALSE); EnableWindow(p->seek,FALSE); return TRUE;
    case DVPLUGINMSG_PREVENTAUTOSIZE: return TRUE;
    case WM_TIMER:
        if (wp == StartTimer) {
            KillTimer(w,StartTimer);
            if (!p->start()) { p->stop(); caption(p->status,L"Could not start VLC helper"); }
        } else if (wp == RefreshTimer) p->refresh();
        return 0;
    case WM_COMMAND:
        if (HIWORD(wp) == BN_CLICKED && LOWORD(wp) == PlayId && p->session) {
            if (readValue(p->session->state) == Finished) p->load(p->path.c_str());
            else setValue(p->session->pause, !readValue(p->session->pause));
        } else if (HIWORD(wp) == BN_CLICKED && LOWORD(wp) == MuteId) {
            LONG mute = !readValue(savedMute);
            setValue(savedMute,mute);
            if (p->session) setValue(p->session->mute,mute);
            caption(p->mute,mute ? L"Unmute" : L"Mute");
        }
        return 0;
    case WM_HSCROLL: {
        HWND slider = reinterpret_cast<HWND>(lp);
        LONG pos = static_cast<LONG>(SendMessageW(slider,TBM_GETPOS,0,0));
        if (slider == p->volume) {
            setValue(savedVolume,pos);
            if (p->session) setValue(p->session->volume,pos);
        } else if (slider == p->seek && p->session) {
            p->dragging = LOWORD(wp) == TB_THUMBTRACK;
            if (!p->dragging) setValue(p->session->seekTo,pos);
        }
        return 0;
    }
    case WM_DESTROY: p->stop(); return 0;
    case WM_NCDESTROY:
        SetWindowLongPtrW(w,GWLP_USERDATA,0); delete p; break;
    }
    return DefWindowProcW(w,msg,wp,lp);
}
#define EXPORT extern "C" __declspec(dllexport)
BOOL WINAPI DllMain(HINSTANCE handle, DWORD reason, LPVOID) {
    if (reason == DLL_PROCESS_ATTACH) module = handle;
    return TRUE;
}
EXPORT BOOL DVP_IdentifyW(LPVIEWERPLUGININFOW info) {
    if (!info || info->cbSize < VIEWERPLUGININFOW_V1_SIZE) return FALSE;
    info->dwFlags = DVPFIF_ExtensionsOnly | DVPFIF_NoThumbnails | DVPFIF_NoFileInformation | DVPFIF_NoProperties;
    info->dwVersionHigh = MAKELONG(1,0); info->dwVersionLow = 2;
    info->uiMajorFileType = DVPMajorType_Movie;
    info->idPlugin = {0x609146a1,0xbcbd,0x4aca,{0x81,0x39,0xce,0xac,0xef,0x14,0xaf,0x08}};
    StringCchCopyW(info->lpszName,info->cchNameMax,L"VLC Media Viewer");
    StringCchCopyW(info->lpszDescription,info->cchDescriptionMax,L"Local media preview using VLC 3.x");
    std::wstring extensions = std::wstring(videoExts) + L";" + audioExts;
    StringCchCopyW(info->lpszHandleExts,info->cchHandleExtsMax,extensions.c_str());
    return TRUE;
}
EXPORT BOOL DVP_IdentifyFileW(HWND, LPWSTR path, LPVIEWERPLUGINFILEINFOW info, HANDLE abort) {
    int type = mediaType(path);
    if (!info || type < 0 || (info->dwFlags & (DVPFIF_Thumbnail|DVPFIF_WantFileInfo)) ||
        (abort && WaitForSingleObject(abort,0) == WAIT_OBJECT_0)) return FALSE;
    info->dwFlags = DVPFIF_CanReturnViewer; info->wMajorType = static_cast<WORD>(type);
    return TRUE;
}
EXPORT HWND DVP_CreateViewer(HWND parent, LPRECT r, DWORD) {
    if (!parent || !r) return nullptr;
    WNDCLASSW wc{}; wc.hInstance = module; wc.lpfnWndProc = procedure;
    wc.lpszClassName = windowClass; wc.hCursor = LoadCursorW(nullptr,IDC_ARROW);
    wc.hbrBackground = GetSysColorBrush(COLOR_BTNFACE);
    if (!RegisterClassW(&wc) && GetLastError() != ERROR_CLASS_ALREADY_EXISTS) return nullptr;
    return CreateWindowExW(0,windowClass,L"VLC Media Viewer",WS_CHILD|WS_VISIBLE|WS_CLIPCHILDREN|WS_CLIPSIBLINGS,
                           r->left,r->top,r->right-r->left,r->bottom-r->top,parent,nullptr,module,nullptr);
}
EXPORT void DVP_Uninit() { UnregisterClassW(windowClass,module); }

