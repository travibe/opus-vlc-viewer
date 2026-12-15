#include "shared.h"
#include "media_types.h"
#include <windowsx.h>
#include <commctrl.h>
#include <uxtheme.h>
#include <vssym32.h>
#include <objbase.h>
#include <shlwapi.h>
#include <strsafe.h>
#include <algorithm>
#include <new>
#include <vector>
#include <string>
#include "viewer plugins.h"
#include "metadata.h"

static HINSTANCE module;
static constexpr UINT_PTR ClickTimer = 3;
static const wchar_t fullscreenClass[] = L"OpusVlcFullscreen";
static constexpr int rates[] = {50,75,100,125,150,200};
static constexpr const wchar_t* rateLabels[] = {L"0.5×",L"0.75×",L"1×",L"1.25×",L"1.5×",L"2×"};
static const wchar_t windowClass[] = L"OpusVlcViewer01";
static constexpr wchar_t settingsKey[] = L"Software\\OpusVlcViewer";
static DWORD preference(const wchar_t* name, DWORD fallback, DWORD maximum) {
    DWORD value{}, size = sizeof(value);
    if (RegGetValueW(HKEY_CURRENT_USER, settingsKey, name, RRF_RT_REG_DWORD, nullptr, &value, &size)
        != ERROR_SUCCESS || value > maximum) return fallback;
    return value;
}
static void savePreference(const wchar_t* name, DWORD value) {
    RegSetKeyValueW(HKEY_CURRENT_USER, settingsKey, name, REG_DWORD, &value, sizeof(value));
}
static constexpr int seekSteps[] = {1, 2, 5, 10, 15, 30, 60};
static int seekStep() {
    return seekSteps[preference(L"SeekStep", 2, _countof(seekSteps)-1)];
}
static INT_PTR CALLBACK settingsProc(HWND dialog, UINT msg, WPARAM wp, LPARAM) {
    static const wchar_t* checks[] = {L"Autoplay", L"AutoMute", L"CoverArt", L"DisplayAspect"};
    static const wchar_t* names[] = {L"Click", L"DoubleClick", L"MiddleClick", L"Wheel", L"SeekStep"};
    static const DWORD defaults[] = {1, 0, 3, 1, 2};
    if (msg == WM_INITDIALOG) {
        for (int i = 0; i < 4; ++i)
            CheckDlgButton(dialog,201+i,preference(checks[i],i == 0,1) ? BST_CHECKED : BST_UNCHECKED);
        for (int i = 0; i < 5; ++i) {
            HWND combo = GetDlgItem(dialog,211+i);
            auto add = [combo](LPCWSTR name) {
                SendMessageW(combo,CB_ADDSTRING,0,reinterpret_cast<LPARAM>(name));
            };
            if (i < 3) {
                for (auto choice : {L"None",L"Play / pause",L"Fullscreen",L"Mute / unmute",
                                    L"Seek backward",L"Seek forward",L"Stop",L"Replay"}) add(choice);
            } else if (i == 3) {
                for (auto choice : {L"None",L"Seek",L"Volume",L"Seek (reverse)"}) add(choice);
            } else {
                for (int seconds : seekSteps) add(std::to_wstring(seconds).c_str());
            }
            auto count = static_cast<DWORD>(SendMessageW(combo,CB_GETCOUNT,0,0));
            SendMessageW(combo,CB_SETCURSEL,preference(names[i],defaults[i],count-1),0);
        }
        return TRUE;
    }
    if (msg == WM_COMMAND && LOWORD(wp) == IDOK) {
        for (int i = 0; i < 4; ++i)
            savePreference(checks[i],IsDlgButtonChecked(dialog,201+i) == BST_CHECKED);
        for (int i = 0; i < 5; ++i) {
            LRESULT selected = SendDlgItemMessageW(dialog,211+i,CB_GETCURSEL,0,0);
            if (selected != CB_ERR) savePreference(names[i],static_cast<DWORD>(selected));
        }
        DestroyWindow(dialog);
        return TRUE;
    }
    if (msg == WM_CLOSE || (msg == WM_COMMAND && LOWORD(wp) == IDCANCEL)) {
        DestroyWindow(dialog);
        return TRUE;
    }
    return FALSE;
}
enum { StartTimer = 1, RefreshTimer, PlayId = 101, MuteId, SeekId, VolumeId, StatusId, RepeatId, PreviousId, NextId, AutoplayId, StopId, RestartId, SpeedId, FullscreenId, FirstRateId };

static int mediaType(const wchar_t* path) {
    const auto kind = mediaKind(path);
    return kind == MediaKind::Video ? DVPMajorType_Movie : kind == MediaKind::Audio ? DVPMajorType_Sound : -1;
}
static void caption(HWND w, const wchar_t* text) {
    wchar_t old[160]{};
    GetWindowTextW(w, old, _countof(old));
    if (wcscmp(old, text)) { SetWindowTextW(w, text); InvalidateRect(w,nullptr,FALSE); }
}

static LONG seekFraction(HWND bar,LONG x) {
    RECT thumb{}, channel{};
    SendMessageW(bar,TBM_GETTHUMBRECT,0,reinterpret_cast<LPARAM>(&thumb));
    SendMessageW(bar,TBM_GETCHANNELRECT,0,reinterpret_cast<LPARAM>(&channel));
    const LONG width = thumb.right-thumb.left;
    const LONG left = channel.left+width/2, right = channel.right-(width+1)/2;
    return right > left ? MulDiv(std::clamp(x,left,right)-left,1000,right-left) : 0;
}

enum { DiagnosticsId=170, StepId, AudioId=200, SubtitleId=AudioId+TrackLimit };

static INT_PTR CALLBACK reportProc(HWND dlg,UINT msg,WPARAM wp,LPARAM lp) {
    if (msg==WM_INITDIALOG) {
        SetDlgItemTextW(dlg,301,reinterpret_cast<LPCWSTR>(lp));
        return TRUE;
    }
    if (msg==WM_COMMAND && LOWORD(wp)==302) {
        SendDlgItemMessageW(dlg,301,EM_SETSEL,0,-1);
        SendDlgItemMessageW(dlg,301,WM_COPY,0,0);
        SetFocus(GetDlgItem(dlg,301));
        return TRUE;
    }
    if (msg==WM_CLOSE || (msg==WM_COMMAND && (LOWORD(wp)==IDOK || LOWORD(wp)==IDCANCEL))) {
        EndDialog(dlg,0);
        return TRUE;
    }
    return FALSE;
}

static void hostVersion(wchar_t (&out)[64]) {
    wchar_t path[MAX_PATH]{};
    DWORD len=GetModuleFileNameW(nullptr,path,_countof(path));
    if (!len || len>=_countof(path)) return;
    DWORD bytes=GetFileVersionInfoSizeW(path,nullptr);
    if (!bytes || bytes>1024*1024) return;
    std::vector<BYTE> info(bytes);
    VS_FIXEDFILEINFO* v{}; UINT n{};
    if (GetFileVersionInfoW(path,0,bytes,info.data()) &&
        VerQueryValueW(info.data(),L"\\",reinterpret_cast<void**>(&v),&n) && n>=sizeof(*v))
        swprintf_s(out,L"%u.%u.%u.%u",HIWORD(v->dwFileVersionMS),LOWORD(v->dwFileVersionMS),
                   HIWORD(v->dwFileVersionLS),LOWORD(v->dwFileVersionLS));
}

static void trackMenu(HMENU parent,TrackList& tracks,bool subtitles) {
    LONG n=std::clamp(readValue(tracks.count),0L,LONG(TrackLimit));
    if (n<=(subtitles ? 1 : 0)) return;
    HMENU items=CreatePopupMenu();
    if (!items) return;
    const LONG active=readValue(tracks.active);
    for (LONG i=0;i<n;++i) {
        wchar_t label[40]{};
        if (subtitles && !i) wcscpy_s(label,L"Off");
        else swprintf_s(label,L"Track %ld",subtitles ? i : i+1);
        AppendMenuW(items,MF_STRING | (active==readValue(tracks.ids[i]) ? MF_CHECKED : 0),
                    (subtitles ? SubtitleId : AudioId)+i,label);
    }
    if (!AppendMenuW(parent,MF_POPUP,reinterpret_cast<UINT_PTR>(items),subtitles ? L"Subtitles" : L"Audio track"))
        DestroyMenu(items);
}

struct Pane {
    HWND wnd{}, surface{}, previous{}, play{}, stopButton{}, nextFile{}, repeatButton{}, mute{}, seek{}, volume{}, status{}, tips{};
    HWND speed{}, fullButton{}, fullscreen{};
    int ratePercent = 100;
    bool remaining = preference(L"RemainingTime",0,1) != 0;
    bool hoverActive{};
    TOOLINFOW hoverTool{sizeof(TOOLINFOW)};
    wchar_t hoverText[40]{};
    HFONT icons{};
    UINT toolbarDpi{};
    bool highContrast{};
    bool showClock{};
    wchar_t tipText[64]{};
    ~Pane() { if (icons) DeleteObject(icons); }
    HANDLE job{}, process{}, mapping{};
    ULONGLONG openingSince{}, terminalSince{};
    HANDLE pictureMapping{};
    PreviewFrames* pictures{};
    Session* session{};
    std::wstring path;
    bool dragging{}, registered{}, surfaceClick{};
    POINT clickOrigin{};
    unsigned pointerSeeks{};
    bool startPaused{};
    bool stopped{};
    RepeatMode repeat = RepeatOff;
    bool showFilename{};
    int wheelRemainder{};
    LONG volumeLevel = preference(L"Volume",65,100), muted = preference(L"Mute",0,1);
    LPCWSTR failure{};
    void report() {
        // Only fixed labels, known extensions and numbers. Never include a path,
        // title, stream name, registry content or raw error text.
        wchar_t host[64]=L"unknown", details[800]{}, result[1200]{};
        hostVersion(host);
        LPCWSTR ext=mediaKind(path.c_str())==MediaKind::Unknown ? L"unknown" : PathFindExtensionW(path.c_str());
        LPCWSTR state=failure ? failure : stopped ? L"Stopped" : L"Opening";
        if (session) {
            static LPCWSTR const names[]={L"Opening",L"Playing",L"Paused",L"Finished",L"Playback error",L"VLC unavailable"};
            const LONG code=readValue(session->state);
            if (!failure && code>=0 && code<LONG(std::size(names))) state=names[code];
            LONG v=readValue(session->vlcVersion);
            wchar_t vlc[64]=L"unavailable", target[40]=L"none";
            if (v>0) swprintf_s(vlc,L"%ld.%ld.%ld",v/1000000,v/1000%1000,v%1000);
            LONG requested=readValue(session->lastSeekSeconds);
            if (requested>=0) swprintf_s(target,L"%ld s",requested);
            swprintf_s(details,L"VLC %s   |   Seekable %s   |   Speed %ld%%\r\n"
                L"Duration %ld s   |   Display %ld s   |   VLC clock %ld s\r\n"
                L"Bar releases %u   |   Seek requests %ld   |   Last target %s\r\n"
                L"Frames shown %ld   |   Lost %ld   |   Audio buffers %ld\r\n",
                vlc,readValue(session->seekable) ? L"yes" : L"no",readValue(session->appliedRate),
                readValue(session->duration),readValue(session->seconds),readValue(session->rawSeconds),
                pointerSeeks,readValue(session->seekCount),target,readValue(session->frames),readValue(session->lostFrames),
                readValue(session->audioBuffers));
        }
        swprintf_s(result,L"VLC Media Viewer 1.0 RC5 x64   |   Host %s\r\n"
            L"Format %.10s   |   %s\r\n%sWheel step %d s   |   Metadata read-only",host,ext,state,details,seekStep());
        DialogBoxParamW(module,MAKEINTRESOURCEW(102),fullscreen ? fullscreen : wnd,reportProc,reinterpret_cast<LPARAM>(result));
    }
    void mouseAction(DWORD action) {
        if (!session) return;
        switch (action) {
        case 1: SendMessageW(wnd,WM_COMMAND,PlayId,0); break;
        case 2: toggleFullscreen(); break;
        case 3: SendMessageW(wnd,WM_COMMAND,MuteId,0); break;
        case 4: case 5:
            if (readValue(session->seekable))
                InterlockedExchangeAdd(&session->wheelSeconds,action == 4 ? -seekStep() : seekStep());
            break;
        case 6: SendMessageW(wnd,WM_COMMAND,StopId,0); break;
        case 7: SendMessageW(wnd,WM_COMMAND,RestartId,0); break;
        }
    }
    void wheel(WPARAM wp, LPARAM lp) {
        RECT bounds{};
        POINT point{GET_X_LPARAM(lp), GET_Y_LPARAM(lp)};
        GetWindowRect(surface,&bounds);
        RECT timeline{};
        GetWindowRect(seek,&timeline);
        if ((!PtInRect(&bounds,point) && !PtInRect(&timeline,point)) ||
            !session || dragging || hostHasMouseCapture()) return;
        if (readValue(session->state) != Playing && readValue(session->state) != Paused) return;
        wheelRemainder += GET_WHEEL_DELTA_WPARAM(wp);
        const int steps = wheelRemainder / WHEEL_DELTA;
        wheelRemainder %= WHEEL_DELTA;
        if (!steps) return;
        DWORD action = preference(L"Wheel",1,3);
        if (action == 2) {
            volumeLevel = std::clamp(volumeLevel + 5 * steps, 0L, 100L);
            SendMessageW(volume,TBM_SETPOS,TRUE,volumeLevel);
            setValue(session->volume,volumeLevel);
            savePreference(L"Volume",volumeLevel);
        } else if (action && readValue(session->seekable)) {
            InterlockedExchangeAdd(&session->wheelSeconds, seekStep() * (action == 3 ? -steps : steps));
        }
    }
    void registerLock(const wchar_t* file) {
        DVPNMREGISTERFORCLOSE note{};
        note.hdr = {wnd, static_cast<UINT_PTR>(GetDlgCtrlID(wnd)), DVPN_REGISTERFORCLOSE};
        note.cbSize = sizeof(note);
        note.hwndPlugin = wnd;
        note.szPath = file;
        registered = *file != 0;
        SendMessageW(GetParent(wnd), WM_NOTIFY, note.hdr.idFrom, reinterpret_cast<LPARAM>(&note));
    }
    void closeHelper(bool waitForFile = false) {
        // Closing the job also cancels a hung codec without calling VLC on the UI thread.
        if (job) { CloseHandle(job); job = nullptr; }
        if (process) {
            if (waitForFile) WaitForSingleObject(process, 1000);
            CloseHandle(process); process = nullptr;
        }
        openingSince = terminalSince = 0;
    }
    void stop(bool waitForFile = false) {
        hideHover();
        cancelSeek();
        pointerSeeks = 0;
        KillTimer(wnd, StartTimer);
        KillTimer(wnd, RefreshTimer);
        KillTimer(wnd, ClickTimer);
        closeHelper(waitForFile);
        if (session) { UnmapViewOfFile(session); session = nullptr; }
        if (mapping) { CloseHandle(mapping); mapping = nullptr; }
        if (pictures) { UnmapViewOfFile(pictures); pictures = nullptr; }
        if (pictureMapping) { CloseHandle(pictureMapping); pictureMapping = nullptr; }
        if (surface) InvalidateRect(surface,nullptr,TRUE);
        if (registered) registerLock(L"");
        dragging = false;
        surfaceClick = false;
        wheelRemainder = 0;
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
        pictureMapping = CreateFileMappingW(INVALID_HANDLE_VALUE,nullptr,PAGE_READWRITE,0,sizeof(PreviewFrames),(name+L"-frames").c_str());
        if (!pictureMapping || GetLastError() == ERROR_ALREADY_EXISTS) return false;
        pictures = static_cast<PreviewFrames*>(MapViewOfFile(pictureMapping,FILE_MAP_ALL_ACCESS,0,0,sizeof(PreviewFrames)));
        if (!pictures) return false;
        session->lastSeekSeconds = session->rawSeconds = -1;
        session->surface = reinterpret_cast<UINT64>(surface);
        session->volume = volumeLevel; session->mute = muted; session->seekTo = -1;
        session->pause = startPaused;
        session->repeatMode = repeat;
        session->ratePercent = ratePercent;
        job = CreateJobObjectW(nullptr, nullptr);
        JOBOBJECT_EXTENDED_LIMIT_INFORMATION limits{};
        limits.BasicLimitInformation.LimitFlags = JOB_OBJECT_LIMIT_KILL_ON_JOB_CLOSE;
        if (!job || !SetInformationJobObject(job, JobObjectExtendedLimitInformation, &limits, sizeof(limits))) return false;
        DWORD len = GetModuleFileNameW(module, self, _countof(self));
        if (!len || len >= _countof(self)) return false;
        std::wstring exe(self, len);
        exe.resize(exe.find_last_of(L'\\') + 1);
        exe += L"OpusVlcPlayer.exe";
        std::wstring cmd = L"\"" + exe + L"\" \"" + name + L"\" viewer-v4";
        if (preference(L"CoverArt",0,1) && mediaKind(path.c_str()) == MediaKind::Audio) cmd += L" cover";
        STARTUPINFOW si{sizeof(si)};
        PROCESS_INFORMATION pi{};
        if (!CreateProcessW(exe.c_str(), cmd.data(), nullptr, nullptr, FALSE,
                            CREATE_SUSPENDED | CREATE_NO_WINDOW, nullptr, nullptr, &si, &pi)) return false;
        process = pi.hProcess;
        bool ok = AssignProcessToJobObject(job, process) && ResumeThread(pi.hThread) != DWORD(-1);
        if (!ok) TerminateProcess(process, 1);
        CloseHandle(pi.hThread);
        openingSince = GetTickCount64();
        return ok && SetTimer(wnd, RefreshTimer, 125, nullptr);
    }
    HWND control(const wchar_t* type, const wchar_t* label, DWORD style, int id) {
        HWND c = CreateWindowExW(0, type, label, WS_CHILD | WS_VISIBLE | style, 0,0,1,1,wnd,
                                 reinterpret_cast<HMENU>(static_cast<INT_PTR>(id)), module, nullptr);
        SendMessageW(c, WM_SETFONT, reinterpret_cast<WPARAM>(GetStockObject(DEFAULT_GUI_FONT)), FALSE);
        return c;
    }
    void paintFrame(HDC dc) {
        RECT bounds{}; GetClientRect(surface,&bounds);
        const LONG index = readValue(pictures->latest);
        const LONG aspect=readValue(pictures->displayAspectMillionths);
        if (index < 1 || index > 3 || !aspect) { FillRect(dc,&bounds,static_cast<HBRUSH>(GetStockObject(BLACK_BRUSH))); return; }
        auto& frame = pictures->slots[index-1];
        if (InterlockedCompareExchange(&frame.busy,1,0) != 0) return;
        const unsigned w=frame.width,h=frame.height,pitch=frame.pitch;
        if (w && w<=PreviewWidth && h && h<=PreviewHeight && pitch >= w*4 && pitch <= PreviewWidth*4) {
            const double ratio=aspect > 0 ? aspect/1000000.0 : double(w)/h;
            const int width=static_cast<int>(std::min<double>(bounds.right,bounds.bottom*ratio)+.5);
            const int height=static_cast<int>(std::min<double>(bounds.bottom,bounds.right/ratio)+.5);
            const int left=(bounds.right-width)/2, top=(bounds.bottom-height)/2;
            BITMAPINFO info{};
            info.bmiHeader = {sizeof(BITMAPINFOHEADER),static_cast<LONG>(pitch/4),-static_cast<LONG>(h),1,32,BI_RGB};
            int saved=SaveDC(dc);
            SetStretchBltMode(dc,COLORONCOLOR);
            StretchDIBits(dc,left,top,width,height,0,0,w,h,frame.pixels,&info,DIB_RGB_COLORS,SRCCOPY);
            GdiFlush(); // Finish reading the mapped pixels before the helper can reuse them.
            ExcludeClipRect(dc,left,top,left+width,top+height);
            FillRect(dc,&bounds,static_cast<HBRUSH>(GetStockObject(BLACK_BRUSH)));
            RestoreDC(dc,saved);
        }
        setValue(frame.busy,0);
    }
    static LRESULT CALLBACK surfaceProc(HWND w,UINT msg,WPARAM wp,LPARAM lp,UINT_PTR id,DWORD_PTR data) {
        auto pane=reinterpret_cast<Pane*>(data);
        if (msg == WM_NCDESTROY) RemoveWindowSubclass(w,surfaceProc,id);
        if (pane->pictures) {
            if (msg == WM_ERASEBKGND) return TRUE;
            if (msg == WM_PRINTCLIENT) { pane->paintFrame(reinterpret_cast<HDC>(wp)); return 0; }
            if (msg == WM_PAINT) {
                PAINTSTRUCT ps{};
                HDC dc=BeginPaint(w,&ps); pane->paintFrame(dc); EndPaint(w,&ps);
                return 0;
            }
        }
        return DefSubclassProc(w,msg,wp,lp);
    }
    void cancelSeek() {
        dragging = false;
        if (seek && GetCapture() == seek) ReleaseCapture();
    }
    void queueSeek(LONG position) {
        setValue(session->wheelSeconds,0);
        setValue(session->seekTo,position);
    }
    void hideHover() {
        if (hoverActive) SendMessageW(tips,TTM_TRACKACTIVATE,FALSE,reinterpret_cast<LPARAM>(&hoverTool));
        hoverActive = false;
    }
    void hoverAt(POINT point) {
        if (!session || !IsWindowEnabled(seek) || GetCapture() || readValue(session->duration) <= 0) {
            hideHover(); return;
        }
        LONG seconds = MulDiv(seekFraction(seek,point.x),readValue(session->duration),1000);
        wchar_t label[40];
        swprintf_s(label,L"%ld:%02ld",seconds/60,seconds%60);
        if (wcscmp(label,hoverText)) {
            StringCchCopyW(hoverText,_countof(hoverText),label);
            SendMessageW(tips,TTM_UPDATETIPTEXTW,0,reinterpret_cast<LPARAM>(&hoverTool));
        }
        ClientToScreen(seek,&point);
        SendMessageW(tips,TTM_TRACKPOSITION,0,MAKELPARAM(point.x,point.y-28));
        if (!hoverActive) {
            TRACKMOUSEEVENT leave{sizeof(leave),TME_LEAVE,seek,0};
            TrackMouseEvent(&leave);
            SendMessageW(tips,TTM_TRACKACTIVATE,TRUE,reinterpret_cast<LPARAM>(&hoverTool));
            hoverActive = true;
        }
    }
    void showRate(int value) {
        ratePercent = value;
        for (size_t i=0;i<std::size(rates);++i)
            if (rates[i] == value) { caption(speed,rateLabels[i]); return; }
        wchar_t buf[24]; swprintf_s(buf,L"%d%%",value); caption(speed,buf);
    }
    void changeRate(int value) {
        showRate(value);
        if (session) setValue(session->ratePercent,value);
    }
    void speedMenu() {
        HMENU menu = CreatePopupMenu();
        if (!menu) return;
        for (UINT i=0;i<std::size(rates);++i)
            AppendMenuW(menu,MF_STRING | (rates[i] == ratePercent ? MF_CHECKED : 0),FirstRateId+i,rateLabels[i]);
        RECT box{}; GetWindowRect(speed,&box);
        UINT choice = TrackPopupMenu(menu,TPM_RETURNCMD | TPM_RIGHTBUTTON | TPM_BOTTOMALIGN,
                                     box.left,box.top,0,fullscreen ? fullscreen : wnd,nullptr);
        DestroyMenu(menu);
        if (choice) SendMessageW(wnd,WM_COMMAND,choice,0);
    }
    bool shortcut(UINT msg,WPARAM key,LPARAM flags) {
        if (msg != WM_KEYDOWN && msg != WM_KEYUP) return false;
        HWND focus = GetFocus();
        if (!focus || (focus != wnd && !IsChild(wnd,focus) &&
            (!fullscreen || (focus != fullscreen && !IsChild(fullscreen,focus))))) return false;
        if ((GetKeyState(VK_CONTROL)|GetKeyState(VK_MENU)|GetKeyState(VK_SHIFT)|GetKeyState(VK_LWIN)|GetKeyState(VK_RWIN)) & 0x8000) return false;
        int action;
        switch (key) {
        case VK_SPACE:
            // Let the focused button handle its native press and release.
            if (focus != wnd && focus != surface && focus != fullscreen) return false;
            action = PlayId; break;
        case 'E': action = StepId; break;
        case 'M': action = MuteId; break;
        case 'F': action = FullscreenId; break;
        case VK_ESCAPE: if (!fullscreen) return false; action = FullscreenId; break;
        case VK_LEFT: case VK_RIGHT:
            if (focus == seek || focus == volume) return false;
            if (msg == WM_KEYDOWN && session && readValue(session->seekable) &&
                (readValue(session->state) == Playing || readValue(session->state) == Paused))
                InterlockedExchangeAdd(&session->wheelSeconds,key == VK_LEFT ? -5 : 5);
            return true;
        default: return false;
        }
        if (msg == WM_KEYDOWN && !(flags & (1LL<<30)) && (action != PlayId || IsWindowEnabled(play)))
            SendMessageW(wnd,WM_COMMAND,action,0);
        return true;
    }
    static LRESULT CALLBACK inputProc(HWND w,UINT msg,WPARAM wp,LPARAM lp,UINT_PTR id,DWORD_PTR data) {
        auto p = reinterpret_cast<Pane*>(data);
        if ((msg == WM_KEYDOWN || msg == WM_KEYUP) && p->shortcut(msg,wp,lp)) return 0;
        if (w == p->surface) {
            POINT point{GET_X_LPARAM(lp),GET_Y_LPARAM(lp)};
            if (msg == WM_MBUTTONUP) {
                p->mouseAction(preference(L"MiddleClick",3,7));
                return 0;
            }
            if (msg == WM_LBUTTONDBLCLK && preference(L"DoubleClick",0,7)) {
                KillTimer(p->wnd,ClickTimer);
                p->mouseAction(preference(L"DoubleClick",0,7));
                return 0;
            }
            if (msg == WM_LBUTTONDOWN || msg == WM_LBUTTONDBLCLK) {
                SetFocus(w);
                p->surfaceClick = true;
                p->clickOrigin = point;
                SetCapture(w);
                return 0;
            }
            if ((msg == WM_MOUSEMOVE || msg == WM_LBUTTONUP) && p->surfaceClick &&
                (abs(point.x-p->clickOrigin.x) >= GetSystemMetrics(SM_CXDRAG) ||
                 abs(point.y-p->clickOrigin.y) >= GetSystemMetrics(SM_CYDRAG))) p->surfaceClick = false;
            if (msg == WM_CAPTURECHANGED || msg == WM_CANCELMODE) p->surfaceClick = false;
            if (msg == WM_LBUTTONUP && GetCapture() == w) {
                RECT bounds{};
                GetClientRect(w,&bounds);
                const bool toggle = p->surfaceClick && PtInRect(&bounds,point) && p->session &&
                    (readValue(p->session->state) == Playing || readValue(p->session->state) == Paused);
                ReleaseCapture();
                if (toggle) {
                    if (preference(L"DoubleClick",0,7)) SetTimer(p->wnd,ClickTimer,GetDoubleClickTime(),nullptr);
                    else p->mouseAction(preference(L"Click",1,7));
                }
                return 0;
            }
        }
        if (w == p->seek) {
            if (msg == WM_MOUSEWHEEL) return SendMessageW(GetParent(w),msg,wp,lp);
            // The native thumb keeps the grab offset and can ignore clicks inside
            // its bounds. Use the hover time at the actual release point instead.
            if (msg == WM_LBUTTONDOWN || msg == WM_LBUTTONDBLCLK) {
                p->hideHover();
                if (!p->session || !IsWindowEnabled(w)) return 0;
                SetFocus(w);
                SetCapture(w);
                p->dragging = GetCapture() == w;
                if (p->dragging) SendMessageW(w,TBM_SETPOS,TRUE,seekFraction(w,GET_X_LPARAM(lp)));
                return 0;
            }
            if (msg == WM_CAPTURECHANGED) p->dragging = false;
            if (msg == WM_CANCELMODE || (msg == WM_ENABLE && !wp) || (msg == WM_SHOWWINDOW && !wp))
                p->cancelSeek();
            if (p->dragging && (msg == WM_MOUSEMOVE || msg == WM_LBUTTONUP)) {
                const LONG position = seekFraction(w,GET_X_LPARAM(lp));
                SendMessageW(w,TBM_SETPOS,TRUE,position);
                if (msg == WM_LBUTTONUP) {
                    if (p->session && GetCapture() == w && IsWindowEnabled(w)) {
                        ++p->pointerSeeks;
                        p->queueSeek(position);
                    }
                    p->cancelSeek();
                }
                return 0;
            }
            if (msg == WM_MOUSEMOVE) p->hoverAt({GET_X_LPARAM(lp),GET_Y_LPARAM(lp)});
            if (msg == WM_MOUSELEAVE || msg == WM_SHOWWINDOW) p->hideHover();
        }
        if (msg == WM_NCDESTROY) RemoveWindowSubclass(w,inputProc,id);
        return DefSubclassProc(w,msg,wp,lp);
    }
    static LRESULT CALLBACK fullProc(HWND w,UINT msg,WPARAM wp,LPARAM lp) {
        if (msg == WM_NCCREATE) SetWindowLongPtrW(w,GWLP_USERDATA,
            reinterpret_cast<LONG_PTR>(reinterpret_cast<CREATESTRUCTW*>(lp)->lpCreateParams));
        auto p = reinterpret_cast<Pane*>(GetWindowLongPtrW(w,GWLP_USERDATA));
        if (p && w == p->fullscreen) {
            switch (msg) {
            case WM_CLOSE: p->leaveFullscreen(true); return 0;
            case WM_SIZE: case WM_DPICHANGED: p->layout(); return 0;
            case WM_MOUSEWHEEL: p->wheel(wp,lp); return 0;
            case WM_KEYDOWN: case WM_KEYUP: if (p->shortcut(msg,wp,lp)) return 0; break;
            case WM_COMMAND: case WM_NOTIFY: case WM_HSCROLL: case WM_DRAWITEM: case WM_CONTEXTMENU:
                return SendMessageW(p->wnd,msg,wp,lp);
            }
        }
        return DefWindowProcW(w,msg,wp,lp);
    }
    // Keep the Opus-owned plugin window in place. Move only its controls, including
    // the existing video surface, so VLC keeps the same decoder, clock and file.
    bool moveControls(HWND parent) {
        for (HWND child : {surface,seek,previous,play,stopButton,nextFile,repeatButton,mute,volume,status,speed,fullButton}) {
            if (GetParent(child) != parent && !SetParent(child,parent)) return false;
        }
        return true;
    }
    void leaveFullscreen(bool focusPane) {
        HWND old = fullscreen;
        if (!old) return;
        hideHover();
        fullscreen = nullptr;
        moveControls(wnd);
        DestroyWindow(old);
        caption(fullButton,L"Fullscreen");
        layout();
        if (focusPane) SetFocus(surface);
    }
    bool toggleFullscreen() {
        if (fullscreen) { leaveFullscreen(true); return true; }
        MONITORINFO monitor{sizeof(monitor)};
        if (!GetMonitorInfoW(MonitorFromWindow(wnd,MONITOR_DEFAULTTONEAREST),&monitor)) return false;
        RECT r = monitor.rcMonitor;
        hideHover();
        fullscreen = CreateWindowExW(0,fullscreenClass,L"VLC Media Viewer – Fullscreen",WS_POPUP | WS_CLIPCHILDREN,
            r.left,r.top,r.right-r.left,r.bottom-r.top,GetAncestor(wnd,GA_ROOT),nullptr,module,this);
        if (!fullscreen) return false;
        if (!moveControls(fullscreen)) { leaveFullscreen(false); return false; }
        caption(fullButton,L"Exit fullscreen");
        layout();
        ShowWindow(fullscreen,SW_SHOW);
        SetFocus(surface);
        return true;
    }
    bool init() {
        INITCOMMONCONTROLSEX cc{sizeof(cc), ICC_BAR_CLASSES};
        InitCommonControlsEx(&cc);
        updateContrast();
        surface = control(L"STATIC", L"", SS_BLACKRECT | SS_NOTIFY | WS_CLIPCHILDREN, 0);
        previous = control(L"BUTTON", L"Previous file", BS_OWNERDRAW | WS_TABSTOP, PreviousId);
        play = control(L"BUTTON", L"Play", BS_OWNERDRAW | WS_TABSTOP, PlayId);
        stopButton = control(L"BUTTON", L"Stop", BS_OWNERDRAW | WS_TABSTOP, StopId);
        nextFile = control(L"BUTTON", L"Next file", BS_OWNERDRAW | WS_TABSTOP, NextId);
        repeatButton = control(L"BUTTON", L"Repeat off", BS_OWNERDRAW | WS_TABSTOP, RepeatId);
        mute = control(L"BUTTON", muted ? L"Unmute" : L"Mute", BS_OWNERDRAW | WS_TABSTOP, MuteId);
        speed = control(L"BUTTON", L"1×", BS_PUSHBUTTON | WS_TABSTOP, SpeedId);
        fullButton = control(L"BUTTON", L"Fullscreen", BS_OWNERDRAW | WS_TABSTOP, FullscreenId);
        seek = control(TRACKBAR_CLASSW, L"Seek", TBS_NOTICKS | WS_TABSTOP, SeekId);
        volume = control(TRACKBAR_CLASSW, L"Volume", TBS_NOTICKS | WS_TABSTOP, VolumeId);
        status = control(L"STATIC", L"", SS_NOTIFY | SS_CENTERIMAGE | SS_ENDELLIPSIS | SS_NOPREFIX, StatusId);
        tips = CreateWindowExW(WS_EX_TOPMOST, TOOLTIPS_CLASSW, nullptr, WS_POPUP | TTS_ALWAYSTIP | TTS_NOPREFIX,
                               0,0,0,0,wnd,nullptr,module,nullptr);
        for (HWND button : {previous, play, stopButton, nextFile, repeatButton, mute, speed, fullButton, status}) {
            TOOLINFOW tool{sizeof(tool)};
            tool.uFlags = TTF_IDISHWND | TTF_SUBCLASS;
            tool.hwnd = wnd;
            tool.uId = reinterpret_cast<UINT_PTR>(button);
            tool.lpszText = LPSTR_TEXTCALLBACKW;
            SendMessageW(tips, TTM_ADDTOOLW, 0, reinterpret_cast<LPARAM>(&tool));
        }
        hoverTool.hwnd = wnd;
        hoverTool.uId = SeekId;
        hoverTool.uFlags = TTF_TRACK | TTF_ABSOLUTE;
        hoverTool.lpszText = hoverText;
        SendMessageW(tips,TTM_ADDTOOLW,0,reinterpret_cast<LPARAM>(&hoverTool));
        for (HWND child : {surface,seek,previous,play,stopButton,nextFile,repeatButton,mute,volume,status,speed,fullButton}) {
            if (!child || !SetWindowSubclass(child,inputProc,2,reinterpret_cast<DWORD_PTR>(this))) return false;
        }
        EnableWindow(play,FALSE);
        EnableWindow(stopButton,FALSE);

        SendMessageW(seek, TBM_SETRANGE, FALSE, MAKELPARAM(0,1000));
        SendMessageW(volume, TBM_SETRANGE, FALSE, MAKELPARAM(0,100));
        SendMessageW(volume, TBM_SETPOS, TRUE, volumeLevel);
        return surface && previous && play && stopButton && nextFile && repeatButton && mute && seek && volume && status &&
               SetWindowSubclass(surface,surfaceProc,1,reinterpret_cast<DWORD_PTR>(this));
    }
    void updateContrast() {
        HIGHCONTRASTW settings{sizeof(settings)};
        highContrast = SystemParametersInfoW(SPI_GETHIGHCONTRAST,sizeof(settings),&settings,0) &&
                       (settings.dwFlags & HCF_HIGHCONTRASTON);
    }
    void drawButton(const DRAWITEMSTRUCT& item) {
        wchar_t label[64]{};
        GetWindowTextW(item.hwndItem, label, _countof(label));
        const wchar_t* glyph = L"\uE72C";  // Replay
        if (item.hwndItem == repeatButton) glyph = repeat == RepeatOne ? L"\uE8ED" : L"\uE8EE";
        if (item.hwndItem == fullButton) glyph = fullscreen ? L"\uE73F" : L"\uE740";
        if (item.hwndItem == previous) glyph = L"\uE892";
        if (item.hwndItem == stopButton) glyph = L"\uE71A";
        if (item.hwndItem == nextFile) glyph = L"\uE893";
        if (item.hwndItem == play) glyph = !wcscmp(label,L"Pause") ? L"\uE769" :
                                           !wcscmp(label,L"Play") ? L"\uE768" : glyph;
        if (item.hwndItem == mute) glyph = !wcscmp(label,L"Unmute") ? L"\uE74F" : L"\uE767";
        const bool disabled = (item.itemState & ODS_DISABLED) != 0;
        const bool pressed = (item.itemState & ODS_SELECTED) != 0;
        RECT box = item.rcItem;
        HTHEME theme = OpenThemeData(item.hwndItem, L"Button");
        if (theme) {
            DrawThemeParentBackground(item.hwndItem, item.hDC, &box);
            DrawThemeBackground(theme, item.hDC, BP_PUSHBUTTON,
                                disabled ? PBS_DISABLED : pressed ? PBS_PRESSED : PBS_NORMAL, &box, nullptr);
            CloseThemeData(theme);
        } else {
            DrawFrameControl(item.hDC,&box,DFC_BUTTON,DFCS_BUTTONPUSH | (pressed ? DFCS_PUSHED : 0));
        }
        const bool highlighted = item.hwndItem == repeatButton && repeat != RepeatOff;
        if (highlighted) {
            RECT fill = box;
            InflateRect(&fill,-2,-2);
            FillRect(item.hDC,&fill,GetSysColorBrush(COLOR_HIGHLIGHT));
        }
        int saved = SaveDC(item.hDC);
        SelectObject(item.hDC,icons);
        SetBkMode(item.hDC,TRANSPARENT);
        SetTextColor(item.hDC,GetSysColor(disabled ? COLOR_GRAYTEXT : highlighted ? COLOR_HIGHLIGHTTEXT : COLOR_BTNTEXT));
        if (pressed) OffsetRect(&box,1,1);
        DrawTextW(item.hDC,glyph,-1,&box,DT_SINGLELINE | DT_CENTER | DT_VCENTER | DT_NOPREFIX);
        if ((item.itemState & ODS_FOCUS) && !(item.itemState & ODS_NOFOCUSRECT)) {
            InflateRect(&box,-3,-3);
            DrawFocusRect(item.hDC,&box);
        }
        RestoreDC(item.hDC,saved);
    }
    LRESULT drawSlider(const NMCUSTOMDRAW& draw) {
        if (highContrast) return CDRF_DODEFAULT;
        if (draw.dwDrawStage == CDDS_PREPAINT) return CDRF_NOTIFYITEMDRAW;
        if (draw.dwDrawStage != CDDS_ITEMPREPAINT || draw.dwItemSpec != TBCD_CHANNEL) return CDRF_DODEFAULT;
        HWND bar = draw.hdr.hwndFrom;
        RECT thumb{}, bounds{};
        SendMessageW(bar,TBM_GETTHUMBRECT,0,reinterpret_cast<LPARAM>(&thumb));
        GetClientRect(bar,&bounds);
        const int center = (thumb.top+thumb.bottom)/2;
        const int height = std::max(2,MulDiv(bar == volume ? 10 : 4,toolbarDpi,96));
        const int x = draw.rc.left, end = draw.rc.right;
        if (end <= x || IsRectEmpty(&bounds)) return CDRF_DODEFAULT;
        const int top = center-height/2, bottom = top+height;
        // Draw the same shape twice, clipping the second fill at the native thumb.
        POINT shape[] = {{x,bar == volume ? bottom-2 : top},{end,top},{end,bottom},{x,bottom}};
        int saved = SaveDC(draw.hdc);
        SelectObject(draw.hdc,GetStockObject(NULL_PEN));
        SelectObject(draw.hdc,GetStockObject(DC_BRUSH));
        SetDCBrushColor(draw.hdc,GetSysColor(COLOR_3DSHADOW));
        Polygon(draw.hdc,shape,_countof(shape));
        if (IsWindowEnabled(bar)) {
            IntersectClipRect(draw.hdc,x,top,(thumb.left+thumb.right)/2,bottom);
            SetDCBrushColor(draw.hdc,bar == volume ? RGB(83,150,58) : RGB(213,106,22));
            Polygon(draw.hdc,shape,_countof(shape));
        }
        RestoreDC(draw.hdc,saved);
        return CDRF_SKIPDEFAULT;
    }
    void layout() {
        if (!fullButton || !status) return;
        HWND parent = fullscreen ? fullscreen : wnd;
        RECT r{}; GetClientRect(parent,&r);
        int w = r.right, h = r.bottom;
        UINT dpi = GetDpiForWindow(fullscreen ? fullscreen : wnd);
        auto scale = [dpi](int pixels) { return MulDiv(pixels,dpi,96); };
        if (!icons || toolbarDpi != dpi) {
            HFONT next = CreateFontW(-scale(17),0,0,0,FW_NORMAL,FALSE,FALSE,FALSE,DEFAULT_CHARSET,
                                     OUT_DEFAULT_PRECIS,CLIP_DEFAULT_PRECIS,CLEARTYPE_QUALITY,
                                     DEFAULT_PITCH,L"Segoe MDL2 Assets");
            if (next) { if (icons) DeleteObject(icons); icons = next; toolbarDpi = dpi; }
        }
        const int pad = std::min(w/16,scale(4));
        const int inner = w-2*pad;
        const int row = std::min(h/2,scale(28));
        const int y = std::max(0,h-2*row-pad);
        const int button = std::min((inner-2*pad)/8,scale(32));
        const int vol = std::min(inner-7*button-2*pad,scale(92));
        const int rateWidth = std::min(inner/4,scale(54));
        const int clock = showClock ? std::min((inner-rateWidth)/2,scale(showFilename ? 240 : 108)) : inner-rateWidth;
        struct Placement { HWND child; int x, y, width, height; };
        const Placement controls[] = {
            {speed,w-pad-rateWidth,y,rateWidth,row},
            {surface,0,0,w,y},
            {status,pad,y,clock,row},
            {seek,pad+clock,y,std::max(0,inner-clock-rateWidth),row},
            {previous,pad,y+row,button,row},
            {play,pad+button,y+row,button,row},
            {stopButton,pad+2*button,y+row,button,row},
            {nextFile,pad+3*button,y+row,button,row},
            {repeatButton,2*pad+4*button,y+row,button,row},
            {fullButton,2*pad+5*button,y+row,button,row},
            {mute,w-pad-button-vol,y+row,button,row},
            {volume,w-pad-vol,y+row,vol,row}
        };
        // During splitter drags, avoid forcing a synchronous repaint per control.
        HDWP batch = BeginDeferWindowPos(_countof(controls));
        for (const auto& c : controls) {
            if (!batch) break;
            RECT old{};
            GetWindowRect(c.child,&old);
            MapWindowPoints(nullptr,parent,reinterpret_cast<POINT*>(&old),2);
            if (old.left == c.x && old.top == c.y && old.right == c.x+c.width && old.bottom == c.y+c.height)
                continue;
            UINT flags = SWP_NOACTIVATE | SWP_NOZORDER;
            if (c.child == surface) flags |= SWP_NOCOPYBITS; // Rescale even a paused frame.
            batch = DeferWindowPos(batch,c.child,nullptr,c.x,c.y,c.width,c.height,flags);
        }
        if (!batch || !EndDeferWindowPos(batch)) {
            for (const auto& c : controls) MoveWindow(c.child,c.x,c.y,c.width,c.height,TRUE);
        }
    }
    void clockLayout(bool visible) {
        if (showClock != visible) { showClock = visible; layout(); }
    }
    bool hostHasMouseCapture() const {
        // The file display may run on a different GUI thread from the plugin.
        HWND root = GetAncestor(wnd,GA_ROOT);
        GUITHREADINFO info{sizeof(info)};
        if (!GetGUIThreadInfo(GetWindowThreadProcessId(root,nullptr),&info)) return false;
        HWND capture = info.hwndCapture;
        return capture && capture != wnd && !IsChild(wnd,capture) && GetAncestor(capture,GA_ROOT) == root;
    }
    void load(const wchar_t* file, bool replayFile = false, bool folderPlayback = false) {
        std::wstring next(file);
        stop();
        path.swap(next);
        stopped = false;
        failure = nullptr;
        showFilename = folderPlayback;
        EnableWindow(stopButton,TRUE);
        startPaused = !replayFile && !preference(L"Autoplay",1,1);
        volumeLevel = preference(L"Volume",65,100);
        muted = preference(L"AutoMute",0,1) || preference(L"Mute",0,1);
        SendMessageW(volume,TBM_SETPOS,TRUE,volumeLevel);
        caption(mute,muted ? L"Unmute" : L"Mute");
        SendMessageW(seek, TBM_SETPOS, TRUE, 0);
        caption(status,L"Opening...");
        caption(play,L"Pause");
        clockLayout(false);
        EnableWindow(seek,FALSE);
        EnableWindow(play,FALSE);

        registerLock(path.c_str());
        SetTimer(wnd, StartTimer, 100, nullptr);
    }
    void refresh() {
        if (!session || !process || hostHasMouseCapture()) return;
        const ULONGLONG nowTick = GetTickCount64();
        LONG state = readValue(session->state);
        const bool exited = WaitForSingleObject(process,0) == WAIT_OBJECT_0;
        if (state <= Paused && exited) {
            state = readValue(session->state);
            if (state <= Paused) {
                DWORD exitCode{};
                if (GetExitCodeProcess(process,&exitCode) && (exitCode==2 || exitCode==3))
                    failure=L"Check that the viewer DLL and helper EXE are both RC5";
                state = MediaError;
                setValue(session->state,state);
            }
        }
        if (state != Opening) openingSince = 0;
        else if (!openingSince) openingSince = nowTick; // A later ASX entry is opening.
        else if (nowTick - openingSince >= 20000) {
            stop();
            clockLayout(false);
            EnableWindow(seek,FALSE);
            EnableWindow(play,FALSE);
            EnableWindow(stopButton,FALSE);
            failure=L"Opening timed out after 20 s";
            caption(status,L"VLC timed out opening this file");
            return;
        }
        if (state == Finished && (repeat == RepeatOne || (repeat == RepeatFolder && session->nextPath[0]))) {
            if (repeat == RepeatOne) load(path.c_str(),true,showFilename);
            else load(session->nextPath,true,true);
            return;
        }
        bool live = state == Playing || state == Paused;
        EnableWindow(stopButton,live || state == Opening);
        clockLayout(live);
        EnableWindow(play,live || state == Finished);

        EnableWindow(seek,live && readValue(session->seekable));
        caption(play,state == Finished ? L"Replay" : state == Paused ? L"Play" : L"Pause");
        // The helper clears seekTo only after publishing the new position.
        if (!dragging && GetCapture() != seek && (!live || readValue(session->seekTo) < 0)) {
            LONG position = readValue(session->position);
            if (position != SendMessageW(seek,TBM_GETPOS,0,0))
                SendMessageW(seek,TBM_SETPOS,TRUE,position);
        }
        if (live) {
            wchar_t buf[80];
            LONG now = readValue(session->seconds), duration = readValue(session->duration);
            if (remaining) now = std::max(0L,duration-now);
            swprintf_s(buf,L"%s%ld:%02ld / %ld:%02ld",remaining ? L"-" : L"",now/60,now%60,duration/60,duration%60);
            int actual = readValue(session->ratePercent);
            if (actual != ratePercent) showRate(actual);
            if (showFilename) {
                StringCchCatW(buf,_countof(buf),L"   ");
                StringCchCatW(buf,_countof(buf),PathFindFileNameW(path.c_str()));
            }
            caption(status,buf);
        } else if (state == Finished) caption(status,L"Finished");
        else if (state == MediaError) caption(status,failure ? failure : L"VLC could not play this file");
        else if (state == RuntimeError) caption(status,L"64-bit VLC 3.x required");
        if (state >= Finished) {
            // Keep the final frame for Replay, but release Opus's file registration
            // once the decoder exits. Bound cleanup if VLC gets stuck in shutdown.
            if (!terminalSince) terminalSince = nowTick;
            if (!exited && nowTick-terminalSince < 2000) return;
            KillTimer(wnd,RefreshTimer);
            closeHelper();
            if (registered) registerLock(L"");
        }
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
    case DVPLUGINMSG_GETCAPABILITIES:
        return VPCAPABILITY_WANTMOUSEWHEEL | VPCAPABILITY_HASACCELERATORS | VPCAPABILITY_FULLSCREENPREVIEW;
    case DVPLUGINMSG_TRANSLATEACCEL: {
        const auto key = reinterpret_cast<const MSG*>(lp);
        return key && p->shortcut(key->message,key->wParam,key->lParam);
    }
    case WM_KEYDOWN: case WM_KEYUP: if (p->shortcut(msg,wp,lp)) return 0; break;
    case DVPLUGINMSG_FULLSCREENFROMPREVIEW: return p->toggleFullscreen();
    case DVPLUGINMSG_MOUSEWHEEL: p->wheel(wp,lp); return 0;
    case WM_MOUSEWHEEL: return SendMessageW(GetParent(w),msg,wp,lp);
    case WM_CONTEXTMENU:
        if (reinterpret_cast<HWND>(wp) == p->speed) { p->speedMenu(); return 0; }
        if (reinterpret_cast<HWND>(wp) == p->play || reinterpret_cast<HWND>(wp) == p->repeatButton || reinterpret_cast<HWND>(wp) == p->surface || reinterpret_cast<HWND>(wp) == w) {
            POINT at{GET_X_LPARAM(lp), GET_Y_LPARAM(lp)};
            if (at.x == -1 && at.y == -1) {
                RECT bounds{}; GetWindowRect(reinterpret_cast<HWND>(wp),&bounds);
                at = {bounds.left,bounds.bottom};
            }
            HMENU menu = CreatePopupMenu();
            if (menu) {
                if (reinterpret_cast<HWND>(wp) == p->repeatButton)
                    AppendMenuW(menu,MF_STRING | (p->session ? MF_ENABLED : MF_GRAYED),RestartId,L"Replay from start");
                else {
                    AppendMenuW(menu,MF_STRING | (preference(L"Autoplay",1,1) ? MF_CHECKED : MF_UNCHECKED),
                                AutoplayId,L"Autoplay newly selected files");
                    if (p->session) {
                        trackMenu(menu,p->session->audioTracks,false);
                        trackMenu(menu,p->session->subtitles,true);
                        if (mediaKind(p->path.c_str())==MediaKind::Video)
                            AppendMenuW(menu,MF_STRING,StepId,L"Next frame\tE");
                    }
                    AppendMenuW(menu,MF_SEPARATOR,0,nullptr);
                    AppendMenuW(menu,MF_STRING,DiagnosticsId,L"Playback diagnostics...");
                }
                UINT choice = TrackPopupMenu(menu,TPM_RETURNCMD | TPM_RIGHTBUTTON,at.x,at.y,0,w,nullptr);
                DestroyMenu(menu);
                if (choice) SendMessageW(w,WM_COMMAND,choice,0);
            }
            return 0;
        }
        break;
    case WM_SETTINGCHANGE:
        p->updateContrast();
        RedrawWindow(w,nullptr,nullptr,RDW_INVALIDATE | RDW_ALLCHILDREN);
        break;
    case WM_SIZE: case WM_DPICHANGED_AFTERPARENT: case DVPLUGINMSG_RESIZE: p->layout(); return 0;
    case WM_DRAWITEM:
        if (wp == PreviousId || wp == PlayId || wp == StopId || wp == NextId || wp == RepeatId || wp == MuteId || wp == FullscreenId) {
            p->drawButton(*reinterpret_cast<DRAWITEMSTRUCT*>(lp)); return TRUE;
        }
        break;
    case WM_NOTIFY: {
        auto note = reinterpret_cast<NMHDR*>(lp);
        if (note && note->hwndFrom == p->tips && note->code == TTN_GETDISPINFOW) {
            GetWindowTextW(reinterpret_cast<HWND>(note->idFrom),p->tipText,_countof(p->tipText));
            HWND tool = reinterpret_cast<HWND>(note->idFrom);
            if (tool == p->speed) StringCchCopyW(p->tipText,_countof(p->tipText),p->ratePercent == 100 ?
                L"Choose playback speed" : L"Click for 1×; right-click for other speeds");
            if (tool == p->status) StringCchCopyW(p->tipText,_countof(p->tipText),L"Switch elapsed / remaining time");
            if (tool == p->play)
                StringCchCatW(p->tipText,_countof(p->tipText),L" (right-click for options)");
            reinterpret_cast<NMTTDISPINFOW*>(lp)->lpszText = p->tipText;
            return 0;
        }
        if (note && note->code == NM_CUSTOMDRAW && (note->hwndFrom == p->seek || note->hwndFrom == p->volume))
            return p->drawSlider(*reinterpret_cast<NMCUSTOMDRAW*>(lp));
        break;
    }
    case DVPLUGINMSG_LOADW:
        if (!lp || mediaType(reinterpret_cast<LPCWSTR>(lp)) < 0) return FALSE;
        p->load(reinterpret_cast<LPCWSTR>(lp)); return TRUE;
    case DVPLUGINMSG_GETIMAGEINFOW:
        if (lp && !p->path.empty()) {
            auto info = reinterpret_cast<LPVIEWERPLUGINFILEINFOW>(lp);
            info->dwFlags = DVPFIF_CanReturnViewer | DVPFIF_CanReturnFileInfo;
            info->wMajorType = static_cast<WORD>(mediaType(p->path.c_str())); return TRUE;
        }
        return FALSE;
    case DVPLUGINMSG_CLEAR: case DVPLUGINMSG_CLEARFORDELETE:
        p->leaveFullscreen(false);
        p->stop(msg == DVPLUGINMSG_CLEARFORDELETE); p->path.clear();
        p->stopped = false; EnableWindow(p->stopButton,FALSE);
        p->clockLayout(false);
        caption(p->status,L""); EnableWindow(p->play,FALSE); EnableWindow(p->seek,FALSE); return TRUE;
    case DVPLUGINMSG_PREVENTAUTOSIZE: return TRUE;
    case WM_TIMER:
        if (wp == ClickTimer) {
            KillTimer(w,ClickTimer);
            p->mouseAction(preference(L"Click",1,7));
            return 0;
        }
        if (wp == StartTimer) {
            if (p->stopped || p->path.empty() || p->hostHasMouseCapture()) return 0;
            KillTimer(w,StartTimer);
            if (!p->start()) { p->stop(); p->failure=L"Helper start failed"; EnableWindow(p->stopButton,FALSE); caption(p->status,L"Check OpusVlcPlayer.exe installation"); }
        } else if (wp == RefreshTimer) p->refresh();
        return 0;
    case WM_COMMAND:
        if (LOWORD(wp) >= FirstRateId && LOWORD(wp) < FirstRateId+std::size(rates)) {
            p->changeRate(rates[LOWORD(wp)-FirstRateId]); return 0;
        }
        if (LOWORD(wp)==DiagnosticsId) {
            try { p->report(); } catch (...) { MessageBeep(MB_ICONERROR); }
            return 0;
        }
        if (p->session && LOWORD(wp)>=AudioId && LOWORD(wp)<SubtitleId+TrackLimit) {
            const bool sub=LOWORD(wp)>=SubtitleId;
            auto& list=sub ? p->session->subtitles : p->session->audioTracks;
            setValue(list.request,LOWORD(wp)-(sub ? SubtitleId : AudioId)+1);
            return 0;
        }
        if (LOWORD(wp)==StepId) {
            if (p->session && mediaKind(p->path.c_str())==MediaKind::Video &&
                (readValue(p->session->state)==Paused || readValue(p->session->state)==Playing)) {
                setValue(p->session->pause,1);
                setValue(p->session->step,1);
            }
            return 0;
        }
        if (LOWORD(wp) == SpeedId && HIWORD(wp) == BN_CLICKED) {
            if (p->ratePercent == 100) p->speedMenu(); else p->changeRate(100);
            return 0;
        }
        if (LOWORD(wp) == FullscreenId) return p->toggleFullscreen();
        if (LOWORD(wp) == StatusId && HIWORD(wp) == STN_CLICKED && p->showClock) {
            p->remaining = !p->remaining; savePreference(L"RemainingTime",p->remaining); p->refresh(); return 0;
        }
        if (LOWORD(wp) == AutoplayId) {
            savePreference(L"Autoplay",!preference(L"Autoplay",1,1));
            return 0;
        }
        if (HIWORD(wp) == BN_CLICKED && (LOWORD(wp) == PreviousId || LOWORD(wp) == NextId)) {
            UINT_PTR action = LOWORD(wp) == PreviousId ? DVIEWERACTION_PREV : DVIEWERACTION_NEXT;
            NMHDR note{w,action,DVPN_BUTTONACTION};
            // Opus owns the file order and may destroy this pane during navigation.
            SendMessageW(GetParent(w),WM_NOTIFY,action,reinterpret_cast<LPARAM>(&note));
            return 0;
        }
        if (HIWORD(wp) == BN_CLICKED && LOWORD(wp) == StopId && !p->path.empty()) {
            p->stop();
            p->stopped = true;
            SendMessageW(p->seek,TBM_SETPOS,TRUE,0);
            p->clockLayout(true);
            caption(p->status,L"Stopped");
            caption(p->play,L"Play");
            EnableWindow(p->play,TRUE);
            EnableWindow(p->stopButton,FALSE);
            EnableWindow(p->seek,FALSE);

        } else if (HIWORD(wp) == BN_CLICKED && LOWORD(wp) == PlayId && p->stopped) {
            p->load(p->path.c_str(),true,p->showFilename);
        } else if (HIWORD(wp) == BN_CLICKED && LOWORD(wp) == PlayId && p->session) {
            if (readValue(p->session->state) == Finished) p->load(p->path.c_str(),true,p->showFilename);
            else setValue(p->session->pause, !readValue(p->session->pause));
        } else if (HIWORD(wp) == BN_CLICKED && LOWORD(wp) == RepeatId) {
            p->repeat = p->repeat == RepeatOff ? RepeatFolder : p->repeat == RepeatFolder ? RepeatOne : RepeatOff;
            if (p->session) setValue(p->session->repeatMode,p->repeat);
            caption(p->repeatButton,p->repeat == RepeatFolder ? L"Repeat folder" :
                                    p->repeat == RepeatOne ? L"Repeat one" : L"Repeat off");
        } else if (LOWORD(wp) == RestartId && p->session) {
            if (readValue(p->session->state) == Finished) p->load(p->path.c_str(),true,p->showFilename);
            else if (readValue(p->session->seekable)) {
                setValue(p->session->wheelSeconds,0);
                setValue(p->session->seekTo,0);
                setValue(p->session->pause,0);
            }
        } else if (HIWORD(wp) == BN_CLICKED && LOWORD(wp) == MuteId) {
            LONG mute = !p->muted;
            p->muted = mute;
            savePreference(L"Mute",mute);
            if (p->session) setValue(p->session->mute,mute);
            caption(p->mute,mute ? L"Unmute" : L"Mute");
        }
        return 0;
    case WM_HSCROLL: {
        HWND slider = reinterpret_cast<HWND>(lp);
        LONG pos = static_cast<LONG>(SendMessageW(slider,TBM_GETPOS,0,0));
        if (slider == p->volume) {
            p->volumeLevel = pos;
            if (LOWORD(wp) != TB_THUMBTRACK) savePreference(L"Volume",pos);
            if (p->session) setValue(p->session->volume,pos);
        } else if (slider == p->seek && p->session) {
            // Keep native keyboard and accessibility notifications. ENDTRACK
            // repeats the previous position, and pointer input is handled above.
            if (!p->dragging && LOWORD(wp) != TB_THUMBTRACK && LOWORD(wp) != TB_ENDTRACK)
                p->queueSeek(pos);
        }
        return 0;
    }
    case WM_DESTROY:
        p->leaveFullscreen(false);
        p->stop();
        // A popup tooltip can be owned by the Lister and outlive this child pane.
        if (p->tips) { DestroyWindow(p->tips); p->tips = nullptr; }
        return 0;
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
    info->dwFlags = DVPFIF_ExtensionsOnly | DVPFIF_NoThumbnails | DVPFIF_NoProperties |
                    DVPFIF_CanConfigure | DVPFIF_ProvideFileInfo;
    info->dwVersionHigh = MAKELONG(0,1); info->dwVersionLow = 4;
    info->uiMajorFileType = DVPMajorType_Movie;
    info->idPlugin = {0x609146a1,0xbcbd,0x4aca,{0x81,0x39,0xce,0xac,0xef,0x14,0xaf,0x08}};
    StringCchCopyW(info->lpszName,info->cchNameMax,L"VLC Media Viewer");
    StringCchCopyW(info->lpszDescription,info->cchDescriptionMax,L"Local VLC playback and media file information");
    std::wstring extensions = std::wstring(videoExts) + L";" + audioExts;
    StringCchCopyW(info->lpszHandleExts,info->cchHandleExtsMax,extensions.c_str());
    return TRUE;
}
EXPORT BOOL DVP_IdentifyFileW(HWND, LPWSTR path, LPVIEWERPLUGINFILEINFOW info, HANDLE abort) {
    int type = mediaType(path);
    if (!info || type < 0 || (info->dwFlags & DVPFIF_Thumbnail) ||
        (abort && WaitForSingleObject(abort,0) == WAIT_OBJECT_0)) return FALSE;
    info->dwFlags = DVPFIF_CanReturnViewer | DVPFIF_CanReturnFileInfo;
    info->wMajorType = static_cast<WORD>(type);
    return TRUE;
}
EXPORT BOOL DVP_GetFileInfoFileW(HWND, LPWSTR path, LPVIEWERPLUGINFILEINFOW, LPDVPFILEINFOHEADER header, HANDLE abort) {
    try {
        return header && mediaType(path) == static_cast<int>(header->uiMajorType) &&
               readMetadata(module, path, header, abort);
    } catch (...) {
        return FALSE;
    }
}
EXPORT HWND DVP_Configure(HWND parent, HWND, DWORD) {
    return CreateDialogW(module,MAKEINTRESOURCEW(101),parent,settingsProc);
}
EXPORT HWND DVP_CreateViewer(HWND parent, LPRECT r, DWORD) {
    if (!parent || !r) return nullptr;
    WNDCLASSW wc{}; wc.hInstance = module; wc.lpfnWndProc = procedure;
    wc.lpszClassName = windowClass; wc.hCursor = LoadCursorW(nullptr,IDC_ARROW);
    wc.hbrBackground = GetSysColorBrush(COLOR_BTNFACE);
    if (!RegisterClassW(&wc) && GetLastError() != ERROR_CLASS_ALREADY_EXISTS) return nullptr;
    wc.lpszClassName = fullscreenClass; wc.lpfnWndProc = Pane::fullProc;
    if (!RegisterClassW(&wc) && GetLastError() != ERROR_CLASS_ALREADY_EXISTS) return nullptr;
    return CreateWindowExW(0,windowClass,L"VLC Media Viewer",WS_CHILD|WS_VISIBLE|WS_CLIPCHILDREN|WS_CLIPSIBLINGS,
                           r->left,r->top,r->right-r->left,r->bottom-r->top,parent,nullptr,module,nullptr);
}
EXPORT void DVP_Uninit() {
    releaseMetadata();
    UnregisterClassW(fullscreenClass,module);
    UnregisterClassW(windowClass,module);
}

