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
#include <string>
#include "viewer plugins.h"

static HINSTANCE module;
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
enum { StartTimer = 1, RefreshTimer, PlayId = 101, MuteId, SeekId, VolumeId, StatusId, RepeatId, PreviousId, NextId, AutoplayId, StopId, RestartId };

static int mediaType(const wchar_t* path) {
    const auto kind = mediaKind(path);
    return kind == MediaKind::Video ? DVPMajorType_Movie : kind == MediaKind::Audio ? DVPMajorType_Sound : -1;
}
static void caption(HWND w, const wchar_t* text) {
    wchar_t old[160]{};
    GetWindowTextW(w, old, _countof(old));
    if (wcscmp(old, text)) { SetWindowTextW(w, text); InvalidateRect(w,nullptr,FALSE); }
}

static LRESULT CALLBACK seekBarProcedure(HWND bar, UINT msg, WPARAM wp, LPARAM lp,
                                         UINT_PTR subclassId, DWORD_PTR) {
    if (msg == WM_NCDESTROY) RemoveWindowSubclass(bar, seekBarProcedure, subclassId);
    if (msg == WM_MOUSEWHEEL) return SendMessageW(GetParent(bar),msg,wp,lp);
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
    HWND wnd{}, surface{}, previous{}, play{}, stopButton{}, nextFile{}, repeatButton{}, mute{}, seek{}, volume{}, status{}, tips{};
    HFONT icons{};
    UINT toolbarDpi{};
    bool highContrast{};
    bool showClock{};
    wchar_t tipText[64]{};
    ~Pane() { if (icons) DeleteObject(icons); }
    HANDLE job{}, process{}, mapping{};
    HANDLE pictureMapping{};
    PreviewFrames* pictures{};
    Session* session{};
    std::wstring path;
    bool dragging{}, registered{};
    bool startPaused{};
    bool stopped{};
    RepeatMode repeat = RepeatOff;
    bool showFilename{};
    int wheelRemainder{};
    LONG volumeLevel = preference(L"Volume",65,100), muted = preference(L"Mute",0,1);
    void wheel(WPARAM wp, LPARAM lp) {
        RECT bounds{};
        POINT point{GET_X_LPARAM(lp), GET_Y_LPARAM(lp)};
        GetWindowRect(surface,&bounds);
        RECT timeline{};
        GetWindowRect(seek,&timeline);
        if ((!PtInRect(&bounds,point) && !PtInRect(&timeline,point)) ||
            !session || !readValue(session->seekable) || dragging || hostHasMouseCapture()) return;
        if (readValue(session->state) != Playing && readValue(session->state) != Paused) return;
        wheelRemainder += GET_WHEEL_DELTA_WPARAM(wp);
        const int steps = wheelRemainder / WHEEL_DELTA;
        wheelRemainder %= WHEEL_DELTA;
        if (steps) InterlockedExchangeAdd(&session->wheelSeconds, 5 * steps);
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
        if (pictures) { UnmapViewOfFile(pictures); pictures = nullptr; }
        if (pictureMapping) { CloseHandle(pictureMapping); pictureMapping = nullptr; }
        if (surface) InvalidateRect(surface,nullptr,TRUE);
        if (registered) registerLock(L"");
        dragging = false;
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
        if (mediaType(path.c_str()) == DVPMajorType_Movie) {
            pictureMapping = CreateFileMappingW(INVALID_HANDLE_VALUE,nullptr,PAGE_READWRITE,0,sizeof(PreviewFrames),(name+L"-frames").c_str());
            if (!pictureMapping || GetLastError() == ERROR_ALREADY_EXISTS) return false;
            pictures = static_cast<PreviewFrames*>(MapViewOfFile(pictureMapping,FILE_MAP_ALL_ACCESS,0,0,sizeof(PreviewFrames)));
            if (!pictures) return false;
        }
        session->surface = reinterpret_cast<UINT64>(surface);
        session->volume = volumeLevel; session->mute = muted; session->seekTo = -1;
        session->pause = startPaused;
        session->repeatMode = repeat;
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
    bool init() {
        INITCOMMONCONTROLSEX cc{sizeof(cc), ICC_BAR_CLASSES};
        InitCommonControlsEx(&cc);
        updateContrast();
        surface = control(L"STATIC", L"", SS_BLACKRECT | WS_CLIPCHILDREN, 0);
        previous = control(L"BUTTON", L"Previous file", BS_OWNERDRAW | WS_TABSTOP, PreviousId);
        play = control(L"BUTTON", L"Play", BS_OWNERDRAW | WS_TABSTOP, PlayId);
        stopButton = control(L"BUTTON", L"Stop", BS_OWNERDRAW | WS_TABSTOP, StopId);
        nextFile = control(L"BUTTON", L"Next file", BS_OWNERDRAW | WS_TABSTOP, NextId);
        repeatButton = control(L"BUTTON", L"Repeat off", BS_OWNERDRAW | WS_TABSTOP, RepeatId);
        mute = control(L"BUTTON", muted ? L"Unmute" : L"Mute", BS_OWNERDRAW | WS_TABSTOP, MuteId);
        seek = control(TRACKBAR_CLASSW, L"Seek", TBS_NOTICKS, SeekId);
        volume = control(TRACKBAR_CLASSW, L"Volume", TBS_NOTICKS, VolumeId);
        status = control(L"STATIC", L"", SS_CENTERIMAGE | SS_ENDELLIPSIS | SS_NOPREFIX, StatusId);
        tips = CreateWindowExW(WS_EX_TOPMOST, TOOLTIPS_CLASSW, nullptr, WS_POPUP | TTS_ALWAYSTIP | TTS_NOPREFIX,
                               0,0,0,0,wnd,nullptr,module,nullptr);
        for (HWND button : {previous, play, stopButton, nextFile, repeatButton, mute}) {
            TOOLINFOW tool{sizeof(tool)};
            tool.uFlags = TTF_IDISHWND | TTF_SUBCLASS;
            tool.hwnd = wnd;
            tool.uId = reinterpret_cast<UINT_PTR>(button);
            tool.lpszText = LPSTR_TEXTCALLBACKW;
            SendMessageW(tips, TTM_ADDTOOLW, 0, reinterpret_cast<LPARAM>(&tool));
        }
        EnableWindow(play,FALSE);
        EnableWindow(stopButton,FALSE);

        SendMessageW(seek, TBM_SETRANGE, FALSE, MAKELPARAM(0,1000));
        SendMessageW(volume, TBM_SETRANGE, FALSE, MAKELPARAM(0,100));
        SendMessageW(volume, TBM_SETPOS, TRUE, volumeLevel);
        return surface && previous && play && stopButton && nextFile && repeatButton && mute && seek && volume && status &&
               SetWindowSubclass(seek, seekBarProcedure, 1, 0) &&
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
        RECT r{}; GetClientRect(wnd,&r);
        int w = r.right, h = r.bottom;
        UINT dpi = GetDpiForWindow(wnd);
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
        const int button = std::min((inner-2*pad)/7,scale(32));
        const int vol = std::min(inner-6*button-2*pad,scale(92));
        const int clock = showClock ? std::min(inner/2,scale(showFilename ? 240 : 100)) : inner;
        MoveWindow(surface,0,0,w,y,TRUE);
        MoveWindow(status,pad,y,clock,row,TRUE);
        MoveWindow(seek,pad+clock,y,std::max(0,inner-clock),row,TRUE);
        MoveWindow(previous,pad,y+row,button,row,TRUE);
        MoveWindow(play,pad+button,y+row,button,row,TRUE);
        MoveWindow(stopButton,pad+2*button,y+row,button,row,TRUE);
        MoveWindow(nextFile,pad+3*button,y+row,button,row,TRUE);
        MoveWindow(repeatButton,2*pad+4*button,y+row,button,row,TRUE);
        MoveWindow(mute,w-pad-button-vol,y+row,button,row,TRUE);
        MoveWindow(volume,w-pad-vol,y+row,vol,row,TRUE);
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
        showFilename = folderPlayback;
        EnableWindow(stopButton,TRUE);
        startPaused = !replayFile && !preference(L"Autoplay",1,1);
        volumeLevel = preference(L"Volume",65,100);
        muted = preference(L"Mute",0,1);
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
        if (!session || hostHasMouseCapture()) return;
        LONG state = readValue(session->state);
        if (state <= Paused && WaitForSingleObject(process,0) == WAIT_OBJECT_0) {
            state = readValue(session->state);
            if (state <= Paused) { state = MediaError; setValue(session->state,state); }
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
        LONG position = readValue(session->position);
        if (!dragging && GetCapture() != seek && position != SendMessageW(seek,TBM_GETPOS,0,0))
            SendMessageW(seek,TBM_SETPOS,TRUE,position);
        if (live) {
            wchar_t buf[80];
            LONG now = readValue(session->seconds), duration = readValue(session->duration);
            swprintf_s(buf,L"%ld:%02ld / %ld:%02ld",now/60,now%60,duration/60,duration%60);
            if (showFilename) {
                StringCchCatW(buf,_countof(buf),L"   ");
                StringCchCatW(buf,_countof(buf),PathFindFileNameW(path.c_str()));
            }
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
    case DVPLUGINMSG_GETCAPABILITIES: return VPCAPABILITY_WANTMOUSEWHEEL;
    case DVPLUGINMSG_MOUSEWHEEL: p->wheel(wp,lp); return 0;
    case WM_MOUSEWHEEL: return SendMessageW(GetParent(w),msg,wp,lp);
    case WM_CONTEXTMENU:
        if (reinterpret_cast<HWND>(wp) == p->play || reinterpret_cast<HWND>(wp) == p->repeatButton) {
            POINT at{GET_X_LPARAM(lp), GET_Y_LPARAM(lp)};
            if (at.x == -1 && at.y == -1) {
                RECT bounds{}; GetWindowRect(reinterpret_cast<HWND>(wp),&bounds);
                at = {bounds.left,bounds.bottom};
            }
            HMENU menu = CreatePopupMenu();
            if (menu) {
                if (reinterpret_cast<HWND>(wp) == p->repeatButton)
                    AppendMenuW(menu,MF_STRING | (p->session ? MF_ENABLED : MF_GRAYED),RestartId,L"Replay from start");
                else AppendMenuW(menu,MF_STRING | (preference(L"Autoplay",1,1) ? MF_CHECKED : MF_UNCHECKED),
                            AutoplayId,L"Autoplay newly selected files");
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
        if (wp == PreviousId || wp == PlayId || wp == StopId || wp == NextId || wp == RepeatId || wp == MuteId) {
            p->drawButton(*reinterpret_cast<DRAWITEMSTRUCT*>(lp)); return TRUE;
        }
        break;
    case WM_NOTIFY: {
        auto note = reinterpret_cast<NMHDR*>(lp);
        if (note && note->hwndFrom == p->tips && note->code == TTN_GETDISPINFOW) {
            GetWindowTextW(reinterpret_cast<HWND>(note->idFrom),p->tipText,_countof(p->tipText));
            if (reinterpret_cast<HWND>(note->idFrom) == p->play)
                StringCchCatW(p->tipText,_countof(p->tipText),L" (right-click for autoplay)");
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
            info->dwFlags = DVPFIF_CanReturnViewer;
            info->wMajorType = static_cast<WORD>(mediaType(p->path.c_str())); return TRUE;
        }
        return FALSE;
    case DVPLUGINMSG_CLEAR: case DVPLUGINMSG_CLEARFORDELETE:
        p->stop(msg == DVPLUGINMSG_CLEARFORDELETE); p->path.clear();
        p->stopped = false; EnableWindow(p->stopButton,FALSE);
        p->clockLayout(false);
        caption(p->status,L""); EnableWindow(p->play,FALSE); EnableWindow(p->seek,FALSE); return TRUE;
    case DVPLUGINMSG_PREVENTAUTOSIZE: return TRUE;
    case WM_TIMER:
        if (wp == StartTimer) {
            if (p->stopped || p->path.empty() || p->hostHasMouseCapture()) return 0;
            KillTimer(w,StartTimer);
            if (!p->start()) { p->stop(); EnableWindow(p->stopButton,FALSE); caption(p->status,L"Could not start VLC helper"); }
        } else if (wp == RefreshTimer) p->refresh();
        return 0;
    case WM_COMMAND:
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
            p->dragging = LOWORD(wp) == TB_THUMBTRACK;
            if (!p->dragging) {
                setValue(p->session->wheelSeconds,0);
                setValue(p->session->seekTo,pos);
            }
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
    info->dwVersionHigh = MAKELONG(1,0); info->dwVersionLow = 5;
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

