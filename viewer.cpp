#include "shared.h"
#include "seek_clock.h"
#include "media_types.h"
#include "planning/report_preview.h"
#include "report_text.h"
#include <commdlg.h>
#include <shellapi.h>
#include <windowsx.h>
#include <commctrl.h>
#include <uxtheme.h>
#include <vssym32.h>
#include <objbase.h>
#include <shlwapi.h>
#include <strsafe.h>
#include <algorithm>
#include <new>
#include <memory>
#include <atomic>
#include <vector>
#include <string>
#include "viewer plugins.h"
#include "metadata.h"
#include "transport.h"

static HINSTANCE module;
static constexpr UINT_PTR ClickTimer = 3;
static const wchar_t fullscreenClass[] = L"OpusVlcFullscreen";
static constexpr int rates[] = {50,75,100,125,150,200};
static constexpr const wchar_t* rateLabels[] = {L"0.5\u00D7",L"0.75\u00D7",L"1\u00D7",L"1.25\u00D7",L"1.5\u00D7",L"2\u00D7"};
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
enum Renderer : DWORD { Standard, Automatic, Hardware };
static constexpr LPCWSTR rendererNames[]={L"Standard",L"Automatic",L"Hardware Accelerated"};
static Renderer rendererPreference(){
    return static_cast<Renderer>(preference(L"Renderer",Standard,Hardware));
}
static constexpr UINT rendererChanged=WM_APP+207;
static constexpr UINT finishHiddenConfig=WM_APP+208;
static constexpr wchar_t configLoop[] = L"OpusVlcViewer.ConfigLoop";
static constexpr int seekSteps[] = {1, 2, 5, 10, 15, 30, 60};
static int seekStep() {
    return seekSteps[preference(L"SeekStep", 2, _countof(seekSteps)-1)];
}
static constexpr wchar_t paneSettings[] = L"OpusVlcViewer.Settings";
static constexpr wchar_t settingsOwner[] = L"OpusVlcViewer.ConfigOwner";
struct SettingsLaunch { HWND source, focus, pane, existing; };

// QuickShow dismisses itself on top-level activation changes. Keep the two
// editors in its child tree and let Opus handle all genuine departures.
static constexpr int panelId=490;
static constexpr UINT editorKey=WM_APP+209;
static HWND panelDialog(HWND pane) {
    HWND view=GetDlgItem(pane,panelId);
    return view ? GetWindow(view,GW_CHILD) : nullptr;
}
static bool inlineEditor(HWND d) { return (GetWindowLongPtrW(d,GWL_STYLE)&WS_CHILD)!=0; }
static void closeEditor(HWND dialog) {
    HWND view=GetParent(dialog), pane=GetParent(view);
    HWND host=GetAncestor(pane,GA_ROOT);
    const bool active=GetActiveWindow()==host;
    DestroyWindow(view);
    // The frame survives an arrow-key switch. A focused plugin child can
    // disappear on that switch, leaving the next key without a target.
    if (active && GetActiveWindow()==host && IsWindowVisible(pane) && IsWindowEnabled(host))
        SetFocus(host);
}
static void positionEditor(HWND view,HWND dialog) {
    RECT area{},box{};
    GetWindowRect(view,&area);
    GetWindowRect(dialog,&box);
    const int w=area.right-area.left,h=area.bottom-area.top;
    const int dx=box.right-box.left,dy=box.bottom-box.top;
    const UINT dpi=GetDpiForWindow(view);
    const int sw=GetSystemMetricsForDpi(SM_CXVSCROLL,dpi),sh=GetSystemMetricsForDpi(SM_CYHSCROLL,dpi);
    const bool vert=dy>h || (dx>w && dy>h-sh);
    const bool horiz=dx>w-(vert?sw:0);
    auto axis=[&](int bar,int total,int visible) {
        SCROLLINFO info{sizeof(info),SIF_RANGE|SIF_PAGE,0,total-1,UINT(std::max(1,visible))};
        int pos=SetScrollInfo(view,bar,&info,TRUE);
        return std::max(0,(visible-total)/2)-pos;
    };
    int x=axis(SB_HORZ,dx,w-(vert?sw:0)),y=axis(SB_VERT,dy,h-(horiz?sh:0));
    SetWindowPos(dialog,HWND_TOP,x,y,0,0,SWP_NOSIZE|SWP_NOACTIVATE);
}
static LRESULT CALLBACK editorView(HWND view,UINT msg,WPARAM wp,LPARAM lp,UINT_PTR id,DWORD_PTR) {
    if (msg==WM_NCDESTROY) RemoveWindowSubclass(view,editorView,id);
    if (msg>=editorKey && msg<=editorKey+(WM_CHAR-WM_KEYDOWN)) {
        HWND d=GetWindow(view,GW_CHILD), target=GetFocus();
        if (!d || !target || (target!=d && !IsChild(d,target))) return 0;
        if (msg==editorKey && wp==VK_ESCAPE) {
            const int idTarget=GetDlgCtrlID(target);
            if (idTarget>=211 && idTarget<=216 && SendMessageW(target,CB_GETDROPPEDSTATE,0,0))
                SendMessageW(target,CB_SHOWDROPDOWN,FALSE,0);
            else SendMessageW(d,WM_COMMAND,IDCANCEL,0);
            return 0;
        }
        // TranslateMessage posts text separately. Let the focused control
        // receive those characters before the host can take them as shortcuts.
        if (msg==editorKey+(WM_CHAR-WM_KEYDOWN))
            return SendMessageW(target,WM_CHAR,wp,lp);
        MSG key{target,WM_KEYDOWN+(msg-editorKey),wp,lp};
        if (!IsDialogMessageW(d,&key)) {
            TranslateMessage(&key);
            DispatchMessageW(&key);
        }
        return 0;
    }
    if (msg==WM_VSCROLL || msg==WM_HSCROLL || msg==WM_MOUSEWHEEL) {
        int bar=msg==WM_HSCROLL ? SB_HORZ : SB_VERT;
        SCROLLINFO info{sizeof(info),SIF_ALL};
        GetScrollInfo(view,bar,&info);
        int line=MulDiv(24,GetDpiForWindow(view),96);
        if (msg==WM_MOUSEWHEEL) info.nPos-=MulDiv(GET_WHEEL_DELTA_WPARAM(wp),line*3,WHEEL_DELTA);
        else switch (LOWORD(wp)) {
            case SB_LINEUP: info.nPos-=line; break;
            case SB_LINEDOWN: info.nPos+=line; break;
            case SB_PAGEUP: info.nPos-=int(info.nPage); break;
            case SB_PAGEDOWN: info.nPos+=int(info.nPage); break;
            case SB_THUMBPOSITION: case SB_THUMBTRACK: info.nPos=info.nTrackPos; break;
            default: return 0;
        }
        info.fMask=SIF_POS;
        SetScrollInfo(view,bar,&info,TRUE);
        if (HWND d=GetWindow(view,GW_CHILD)) positionEditor(view,d);
        return 0;
    }
    return DefSubclassProc(view,msg,wp,lp);
}
static bool showEditor(HWND pane,LPCWSTR report=nullptr);

static BOOL routeSettings(HWND dialog, MSG* msg) {
    // Opus also passes messages for Preferences and other windows.
    return dialog && msg && msg->message>=WM_KEYFIRST && msg->message<=WM_KEYLAST &&
        GetPropW(dialog,settingsOwner) && IsWindowVisible(dialog) && IsWindowEnabled(dialog) &&
        (msg->hwnd==dialog || IsChild(dialog,msg->hwnd)) &&
        IsDialogMessageW(dialog,msg);
}
static INT_PTR CALLBACK settingsProc(HWND dialog, UINT msg, WPARAM wp, LPARAM lp) {
    static const wchar_t* checks[] = {L"Autoplay", L"AutoMute", L"CoverArt", L"DisplayAspect", L"QuickShow"};
    static const wchar_t* names[] = {L"Click", L"DoubleClick", L"MiddleClick", L"Wheel", L"SeekStep", L"Renderer"};
    static const DWORD defaults[] = {1, 0, 3, 1, 2, Standard};
    if (msg == WM_INITDIALOG) {
        const auto& launch=*reinterpret_cast<const SettingsLaunch*>(lp);
        SetWindowLongPtrW(dialog,DWLP_USER,reinterpret_cast<LONG_PTR>(launch.focus));
        if (!SetPropW(dialog,settingsOwner,launch.source) ||
            (launch.pane && !SetPropW(launch.pane,paneSettings,dialog))) {
            DestroyWindow(dialog);
            return FALSE;
        }
        for (int i = 0; i < int(std::size(checks)); ++i)
            CheckDlgButton(dialog,201+i,preference(checks[i],i == 0 || i == 4,1) ? BST_CHECKED : BST_UNCHECKED);
        for (int i = 0; i < 6; ++i) {
            HWND combo = GetDlgItem(dialog,211+i);
            auto add = [combo](LPCWSTR name) {
                SendMessageW(combo,CB_ADDSTRING,0,reinterpret_cast<LPARAM>(name));
            };
            if (i < 3) {
                for (auto choice : {L"None",L"Play / pause",L"Fullscreen",L"Mute / unmute",
                                    L"Seek backward",L"Seek forward",L"Stop",L"Replay"}) add(choice);
            } else if (i == 3) {
                for (auto choice : {L"None",L"Seek",L"Volume",L"Seek (reverse)"}) add(choice);
            } else if (i == 4) {
                for (int seconds : seekSteps) add(std::to_wstring(seconds).c_str());
            } else {
                for (auto label : rendererNames) add(label);
            }
            auto count = static_cast<DWORD>(SendMessageW(combo,CB_GETCOUNT,0,0));
            SendMessageW(combo,CB_SETCURSEL,preference(names[i],defaults[i],count-1),0);
        }
        return TRUE;
    }
    if (msg==WM_SHOWWINDOW && !wp && !lp) {
        // A host can hide a modeless Configure window before ending its own
        // Preferences session. Never leave it waiting on a hidden HWND.
        // Ignore owner minimization and the separate viewer-menu popup.
        auto source=static_cast<HWND>(GetPropW(dialog,settingsOwner));
        if (source && GetPropW(source,paneSettings)!=dialog)
            PostMessageW(dialog,finishHiddenConfig,0,0);
    }
    if (msg==finishHiddenConfig) {
        // Defer until ShowWindow returns. A synchronous re-show, or an
        // owner being minimized, must preserve the in-progress edit.
        if (GetPropW(dialog,settingsOwner) && !(GetWindowLongPtrW(dialog,GWL_STYLE)&WS_VISIBLE) &&
            !IsIconic(GetWindow(dialog,GW_OWNER))) DestroyWindow(dialog);
        return TRUE;
    }
    if (msg == WM_COMMAND && LOWORD(wp) == IDOK) {
        for (int i = 0; i < int(std::size(checks)); ++i)
            savePreference(checks[i],IsDlgButtonChecked(dialog,201+i) == BST_CHECKED);
        const Renderer previous=rendererPreference();
        for (int i = 0; i < 6; ++i) {
            LRESULT selected = SendDlgItemMessageW(dialog,211+i,CB_GETCURSEL,0,0);
            if (selected != CB_ERR) savePreference(names[i],static_cast<DWORD>(selected));
        }
        auto source=static_cast<HWND>(GetPropW(dialog,settingsOwner));
        if(previous!=rendererPreference() && source && GetPropW(source,paneSettings)==dialog)
            PostMessageW(source,rendererChanged,0,0);
    }
    if (msg == WM_CLOSE || (msg == WM_COMMAND && (LOWORD(wp)==IDOK || LOWORD(wp)==IDCANCEL))) {
        if (inlineEditor(dialog)) { closeEditor(dialog); return TRUE; }
        HWND owner=GetWindow(dialog,GW_OWNER);
        HWND focus=reinterpret_cast<HWND>(GetWindowLongPtrW(dialog,DWLP_USER));
        bool active=GetActiveWindow()==dialog;
        DestroyWindow(dialog);
        // Only restore focus when Windows returned to our owner and the host
        // didn't already choose another control. Never enable a host window.
        if (active && owner && GetActiveWindow()==owner && (!GetFocus() || GetFocus()==owner) &&
            IsChild(owner,focus) && IsWindowEnabled(owner) && IsWindowEnabled(focus) &&
            IsWindowVisible(focus)) SetFocus(focus);
        return TRUE;
    }
    if (msg==WM_NCDESTROY) {
        HWND source=static_cast<HWND>(RemovePropW(dialog,settingsOwner));
        if (source && GetPropW(source,paneSettings)==dialog) RemovePropW(source,paneSettings);
        // Only the DVP_Configure entry owns an Opus configuration loop.
        // Signal it after the last window message, never from a viewer popup.
        if (RemovePropW(dialog,configLoop)) PostQuitMessage(0);
    }
    return FALSE;
}

static HWND showSettings(HWND parent, HWND pane=nullptr) {
    // Windows assigns the popup to the top-level owner. A Preferences
    // page can be replaced while its modeless dialog is still alive.
    // Keep the viewer menu scoped to the individual pane.
    HWND owner=parent ? GetAncestor(parent,GA_ROOT) : nullptr;
    SettingsLaunch launch{pane ? pane : owner,GetFocus(),pane,nullptr};
    if (!launch.source) launch.source=GetDesktopWindow();
    // Search only on explicit Configure. No hooks, subclasses or properties on Opus.
    EnumThreadWindows(GetCurrentThreadId(),[](HWND w,LPARAM param)->BOOL {
        auto& s=*reinterpret_cast<SettingsLaunch*>(param);
        if (GetPropW(w,settingsOwner)!=s.source) return TRUE;
        s.existing=w;
        return FALSE;
    },reinterpret_cast<LPARAM>(&launch));
    if (launch.existing) {
        if (owner && IsChild(owner,launch.focus))
            SetWindowLongPtrW(launch.existing,DWLP_USER,reinterpret_cast<LONG_PTR>(launch.focus));
        if (IsIconic(launch.existing)) ShowWindow(launch.existing,SW_RESTORE);
        else if (!IsWindowVisible(launch.existing)) ShowWindow(launch.existing,SW_SHOW);
        SetActiveWindow(launch.existing);
        return launch.existing;
    }
    HWND dialog=CreateDialogParamW(module,MAKEINTRESOURCEW(101),parent,settingsProc,reinterpret_cast<LPARAM>(&launch));
    // Arm only after successful creation through the Preferences entry.
    if (dialog && !pane && !SetPropW(dialog,configLoop,dialog)) {
        DestroyWindow(dialog);
        return nullptr;
    }
    return dialog;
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

enum { DiagnosticsId=170, StepId, SettingsId, EndTimeId, SegmentId, GpuId, AudioId=200, SubtitleId=AudioId+TrackLimit };

static void reportPrompt(HWND dlg,int action) {
    const bool save=action==303;
    SetWindowLongPtrW(dlg,DWLP_USER,action);
    for (int id : {302,303,304,305,310,IDCANCEL}) ShowWindow(GetDlgItem(dlg,id),action ? SW_HIDE : SW_SHOWNA);
    for (int id : {306,308,309}) ShowWindow(GetDlgItem(dlg,id),action ? SW_SHOWNA : SW_HIDE);
    ShowWindow(GetDlgItem(dlg,307),save ? SW_SHOWNA : SW_HIDE);
    SendDlgItemMessageW(dlg,301,EM_SETREADONLY,action!=0,0);
    SetDlgItemTextW(dlg,306,save ?
        L"Enter a full local path for a new .txt file. Existing files are kept. The saved report can persist." :
        L"Open github.com/travibe/opus-vlc-viewer/issues/new? No text is sent. Posted issues are public and linked to your account. Leaving QuickShow can discard this draft.");
    SetDlgItemTextW(dlg,308,save ? L"Save new file" : L"Open browser");
    SetFocus(GetDlgItem(dlg,!action ? 301 : save ? 307 : 309));
}
static void saveReport(HWND dlg,LPCWSTR name) {
    wchar_t text[report_text::limit+1];
    int n=GetDlgItemTextW(dlg,301,text,_countof(text));
    SetDlgItemTextW(dlg,305,report_text::saveNew(name,text,n) ?
        L"Saved as UTF-8 text. Discard leaves your saved file in place." :
        L"Save failed. Choose a new .txt name in a writable folder. Existing files are kept.");
}
static void openIssue(HWND dlg) {
    if (reinterpret_cast<INT_PTR>(ShellExecuteW(dlg,L"open",L"https://github.com/travibe/opus-vlc-viewer/issues/new",
            nullptr,nullptr,SW_SHOWNORMAL))<=32 && IsWindow(dlg))
        SetDlgItemTextW(dlg,305,L"Browser unavailable. You can copy or save your report instead.");
}
static INT_PTR CALLBACK reportProc(HWND dlg,UINT msg,WPARAM wp,LPARAM lp) {
    if (msg==WM_INITDIALOG) {
        SendDlgItemMessageW(dlg,301,EM_SETLIMITTEXT,report_text::limit,0);
        SetDlgItemTextW(dlg,301,reinterpret_cast<LPCWSTR>(lp));
        SendDlgItemMessageW(dlg,301,EM_SETSEL,0,0);
        if (inlineEditor(dlg)) {
            SendDlgItemMessageW(dlg,307,EM_SETLIMITTEXT,MAX_PATH-1,0);
            return FALSE;
        }
        SetFocus(GetDlgItem(dlg,301));
        return FALSE;
    }
    if (msg==WM_COMMAND && LOWORD(wp)==301 && HIWORD(wp)==EN_CHANGE) {
        bool enabled=GetWindowTextLengthW(GetDlgItem(dlg,301))>0;
        EnableWindow(GetDlgItem(dlg,302),enabled);
        EnableWindow(GetDlgItem(dlg,303),enabled);
        SetDlgItemTextW(dlg,305,L"");
        return TRUE;
    }
    if (msg==WM_COMMAND && LOWORD(wp)==302) {
        SendDlgItemMessageW(dlg,301,EM_SETSEL,0,-1);
        SendDlgItemMessageW(dlg,301,WM_COPY,0,0);
        SetFocus(GetDlgItem(dlg,301));
        SetDlgItemTextW(dlg,305,L"Check the clipboard before pasting. Clipboard history or sync may retain copies.");
        return TRUE;
    }
    if (msg==WM_COMMAND && inlineEditor(dlg)) {
        const int action=int(GetWindowLongPtrW(dlg,DWLP_USER)), id=LOWORD(wp);
        if (id==303 || id==304) { reportPrompt(dlg,id); return TRUE; }
        if (action && (id==309 || id==IDCANCEL || id==IDOK)) { reportPrompt(dlg,0); return TRUE; }
        if (action && id==308 && HIWORD(wp)==BN_CLICKED) {
            if (action==303) {
                wchar_t name[MAX_PATH]{};
                int n=GetDlgItemTextW(dlg,307,name,MAX_PATH);
                if (n<8 || !iswalpha(name[0]) || name[1]!=L':' || name[2]!=L'\\' ||
                    _wcsicmp(name+n-4,L".txt") || PathGetDriveNumberW(name)<0) {
                    SetDlgItemTextW(dlg,306,L"Enter a full drive path ending in .txt, such as C:\\Reports\\viewer.txt.");
                    return TRUE;
                }
                reportPrompt(dlg,0);
                saveReport(dlg,name);
            } else if (action==304) {
                reportPrompt(dlg,0);
                openIssue(dlg);
            }
            return TRUE;
        }
    }
    if (msg==WM_COMMAND && LOWORD(wp)==303) {
        wchar_t name[MAX_PATH]=L"VLC-viewer-report.txt";
        OPENFILENAMEW ofn{};
        ofn.lStructSize=sizeof(ofn);
        ofn.hwndOwner=dlg;
        ofn.lpstrFile=name;
        ofn.nMaxFile=_countof(name);
        ofn.lpstrFilter=L"Text files (*.txt)\0*.txt\0";
        ofn.lpstrDefExt=L"txt";
        ofn.lpstrTitle=L"Save a new report file";
        ofn.Flags=OFN_EXPLORER|OFN_PATHMUSTEXIST|OFN_NOCHANGEDIR|OFN_DONTADDTORECENT|OFN_NOTESTFILECREATE;
        if (GetSaveFileNameW(&ofn)) saveReport(dlg,name);
        else if (CommDlgExtendedError()) SetDlgItemTextW(dlg,305,L"Could not open Save. You can still copy the report.");
        return TRUE;
    }
    if (msg==WM_COMMAND && LOWORD(wp)==304) {
        // Only open a fixed URL. Never put user text or session data in a link.
        if (MessageBoxW(dlg,L"Open github.com/travibe/opus-vlc-viewer/issues/new in your browser?\n\n"
            L"GitHub will receive a page visit. No report text will be sent. Paste only the details you want to make public. "
            L"Posted issues are public and linked to your account.",L"Open a public GitHub issue?",MB_YESNO|MB_DEFBUTTON2|MB_ICONINFORMATION)==IDYES)
            openIssue(dlg);
        return TRUE;
    }
    if (msg==WM_CLOSE || (msg==WM_COMMAND && (LOWORD(wp)==IDOK || LOWORD(wp)==IDCANCEL))) {
        if (inlineEditor(dlg)) closeEditor(dlg);
        else EndDialog(dlg,0);
        return TRUE;
    }
    return FALSE;
}

static bool showEditor(HWND pane,LPCWSTR report) {
    if (panelDialog(pane)) return true;
    RECT rc{};
    GetClientRect(pane,&rc);
    HWND view=CreateWindowExW(0,L"STATIC",nullptr,WS_CHILD|WS_CLIPCHILDREN|WS_CLIPSIBLINGS|SS_NOTIFY,
        0,0,rc.right,rc.bottom,pane,reinterpret_cast<HMENU>(INT_PTR(panelId)),module,nullptr);
    if (!view) return false;
    if (!SetWindowSubclass(view,editorView,1,0)) { DestroyWindow(view); return false; }
    SettingsLaunch launch{pane,GetFocus(),pane,nullptr};
    HWND d=CreateDialogParamW(module,MAKEINTRESOURCEW(report?104:103),view,report ? reportProc : settingsProc,
        report ? reinterpret_cast<LPARAM>(report) : reinterpret_cast<LPARAM>(&launch));
    if (!d || !IsWindow(d)) { DestroyWindow(view); return false; }
    positionEditor(view,d);
    ShowWindow(d,SW_SHOWNA);
    SetWindowPos(view,HWND_TOP,0,0,0,0,SWP_NOSIZE|SWP_NOMOVE|SWP_NOACTIVATE|SWP_SHOWWINDOW);
    SetFocus(GetDlgItem(d,report?301:201));
    return true;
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

#include "compose.h"
#include "renderer_health.h"
static long long tickUS(){
    LARGE_INTEGER freq{},now{};QueryPerformanceFrequency(&freq);QueryPerformanceCounter(&now);
    return static_cast<long long>(now.QuadPart*(1e6/freq.QuadPart));
}
// QuickShow can show the previous window rectangle before VLC has decoded
// anything. Race a small local header read against startup, never wait for it.
static constexpr UINT initialSizeReady=WM_APP+212;
static volatile LONG headerBusy;
struct OpeningSize {
    std::wstring path;
    HWND host{};
    ULONGLONG requested=GetTickCount64();
    std::atomic<HWND> target{};
    HANDLE cancel=CreateEventW(nullptr,TRUE,FALSE,nullptr);
    volatile LONG result{};
    ~OpeningSize(){ if(cancel) CloseHandle(cancel); }
    static void CALLBACK run(PTP_CALLBACK_INSTANCE instance,void* arg) noexcept {
        FreeLibraryWhenCallbackReturns(instance,module);
        std::unique_ptr<std::shared_ptr<OpeningSize>> owner(static_cast<std::shared_ptr<OpeningSize>*>(arg));
        auto& request=**owner;
        try {
            LONG hint=previewHeaderSize(module,request.path.c_str(),request.cancel);
            if (hint && WaitForSingleObject(request.cancel,0)==WAIT_TIMEOUT) {
                InterlockedExchange(&request.result,hint);
                // No pointer crosses the queue. Only the current load can supply a size.
                if (auto w=request.target.load()) PostMessageW(w,initialSizeReady,0,0);
            }
        } catch (...) {} // The regular VLC size notification is still available.
        InterlockedExchange(&headerBusy,0);
    }
    static std::shared_ptr<OpeningSize> start(HWND host,const wchar_t* path) noexcept {
        if (InterlockedCompareExchange(&headerBusy,1,0)) return {};
        try {
            auto request=std::make_shared<OpeningSize>();
            request->path=path;
            request->host=host;
            auto arg=std::make_unique<std::shared_ptr<OpeningSize>>(request);
            HMODULE pin{};
            if (request->cancel && GetModuleHandleExW(GET_MODULE_HANDLE_EX_FLAG_FROM_ADDRESS,
                    reinterpret_cast<LPCWSTR>(module),&pin)) {
                auto raw=arg.release();
                if (TrySubmitThreadpoolCallback(run,raw,nullptr)) return request;
                delete raw;
                FreeLibrary(pin);
            }
        } catch (...) {}
        InterlockedExchange(&headerBusy,0);
        return {};
    }
};

// Opus identifies a file before it creates the child controls. Use that
// time for the header read. A single slot is enough: a miss falls back to
// normal loading. Never retain a frame or a pointer to a Pane in the worker.
static std::shared_ptr<OpeningSize> pendingOpen;
static bool quickFrame(HWND host) {
    return host && !GetMenu(host) &&
           !FindWindowExW(host,nullptr,L"dopus.viewpicshortcut",nullptr) &&
           !FindWindowExW(host,nullptr,STATUSCLASSNAMEW,nullptr) &&
           !FindWindowExW(host,nullptr,L"dopus.button.display",nullptr);
}
static bool isViewerFrame(HWND host) {
    wchar_t name[48]{};
    return GetClassNameW(host,name,_countof(name)) && !lstrcmpiW(name,L"dopus.viewpicframe");
}
static bool offerViewer(HWND host,const wchar_t* path,int type) {
    // Declining LOAD after Opus picked us shows an error over the next viewer.
    // Only opt out for a QuickShow frame. File information is handled separately.
    if (!host || !isViewerFrame(host) || !quickFrame(host)) return true;
    if (!preference(L"QuickShow",1,1)) return false;
    if (type==DVPMajorType_Movie && !IsWindowVisible(host) &&
        GetWindowThreadProcessId(host,nullptr)==GetCurrentThreadId())
        std::atomic_store(&pendingOpen,OpeningSize::start(host,path));
    return true;
}

struct Pane {
    long long stopStart{},jobUs{},waitUs{},surfaceUs{},ackUs{},fallback{};
    ComposedPreview preview;
    Renderer mode=Standard;
    bool retryCpu=false;
    LONG resume=-1;
    RendererHealth health;
    bool gpuEligible() const {
        if(path.size()<4 || path[1]!=L':' || path[2]!=L'\\')return false;
        auto ext=PathFindExtensionW(path.c_str());
        if(mode==Automatic) {
            if(GetSystemMetrics(SM_REMOTESESSION))return false;
            for(auto candidate : {L".mp4",L".mkv",L".mov",L".webm"})
                if(!_wcsicmp(ext,candidate))return true;
            return false;
        }
        for(auto candidate : {L".mp4",L".mkv",L".avi",L".wmv",L".mpg",L".mpeg",L".mov",L".webm"})
            if(!_wcsicmp(ext,candidate))return true;
        return false;
    }
    HANDLE releaseRequest{},released{};
    static HANDLE eventFor(const std::wstring& name){
        HANDLE h=CreateEventW(nullptr,TRUE,FALSE,name.c_str());
        if(h&&GetLastError()==ERROR_ALREADY_EXISTS){CloseHandle(h);return nullptr;}
        return h;
    }
    HWND wnd{}, surface{}, previous{}, play{}, stopButton{}, nextFile{}, repeatButton{}, mute{}, seek{}, volume{}, status{}, tips{};
    LONG markA=-1,markB=-1;
    HWND ab{}, endTime{}, speed{}, fullButton{}, fullscreen{};
    int ratePercent = 100;
    bool remaining = preference(L"RemainingTime",1,1) != 0;
    bool hoverActive{};
    POINT lastHover{};
    TOOLINFOW hoverTool{sizeof(TOOLINFOW)};
    wchar_t hoverText[40]{};
    HFONT icons{}, labels{};
    UINT toolbarDpi{};
    bool highContrast{};
    bool standalone{}, keysRequested{};
    inline static thread_local HHOOK messageFilter{};
    inline static thread_local Pane* activeViews{};
    Pane* nextView{};
    bool listening{};
    static bool playbackKey(WPARAM key) { return key=='M' || key=='E' || key=='F'; }
    static bool modified() {
        return ((GetKeyState(VK_CONTROL)|GetKeyState(VK_MENU)|GetKeyState(VK_SHIFT)|
                 GetKeyState(VK_LWIN)|GetKeyState(VK_RWIN)) & 0x8000)!=0;
    }
    // QuickShow consumes keys before dispatch. Give an open editor its own
    // input first. Never register global hotkeys or retain input.
    static LRESULT CALLBACK translatePlayback(int code,WPARAM removed,LPARAM data) {
        if (code==HC_ACTION && removed==PM_REMOVE && data) {
            auto& m=*reinterpret_cast<MSG*>(data);
            if (m.message>=WM_KEYDOWN && m.message<=WM_CHAR && m.hwnd && m.hwnd==GetFocus()) {
                for (auto p=activeViews;p;p=p->nextView) {
                    const HWND host=GetAncestor(p->wnd,GA_ROOT);
                    if (host!=GetActiveWindow() || p->path.empty() || !IsWindowVisible(p->wnd) ||
                        !IsWindowEnabled(p->wnd) || !IsWindowEnabled(host) ||
                        (m.hwnd!=host && m.hwnd!=p->wnd && !IsChild(p->wnd,m.hwnd))) continue;
                    if (HWND d=panelDialog(p->wnd)) {
                        if (m.hwnd==d || IsChild(d,m.hwnd)) {
                            m.hwnd=GetParent(d);
                            m.message=editorKey+(m.message-WM_KEYDOWN);
                        }
                        break;
                    }
                    if (m.message!=WM_KEYDOWN || !playbackKey(m.wParam) || modified()) break;
                    // Dispatch normally, outside this callback. No nested viewer or dialog loop.
                    const UINT command=m.wParam=='M' ? MuteId : m.wParam=='E' ? StepId : FullscreenId;
                    m.hwnd=p->wnd;
                    m.message=(m.lParam & (1LL<<30)) ? WM_NULL : WM_COMMAND;
                    m.wParam=command;
                    m.lParam=0;
                    break;
                }
            }
        }
        return CallNextHookEx(nullptr,code,removed,data);
    }
    void detachKeys() {
        if (!listening) return;
        auto link=&activeViews;
        while (*link && *link!=this) link=&(*link)->nextView;
        if (*link) *link=nextView;
        nextView=nullptr;
        listening=false;
        if (!activeViews && messageFilter) {
            UnhookWindowsHookEx(messageFilter);
            messageFilter=nullptr;
        }
    }
    LONG reportedSize{};
    bool confirmedSize{};
    std::shared_ptr<OpeningSize> openingSize;
    void cancelOpeningSize() {
        if (openingSize) SetEvent(openingSize->cancel);
        openingSize.reset();
    }
    bool standaloneVideo() const {
        return standalone && !path.empty() && mediaKind(path.c_str())==MediaKind::Video;
    }
    bool quickShowHost() const {
        if (!standalone || fullscreen) return false;
        HWND host=GetAncestor(wnd,GA_ROOT);
        // Opus uses the same frame and SDK flags for both viewers. Its regular
        // viewer creates a shortcut bar and status bar even without a native menu.
        return host==GetParent(wnd) && quickFrame(host);
    }
    void clearEditor() {
        if (standalone) if (HWND view=GetDlgItem(wnd,panelId)) DestroyWindow(view);
    }
    HWND expandableHost() const {
        if (!standalone) return nullptr;
        HWND host=GetAncestor(wnd,GA_ROOT);
        if (!host || host!=GetParent(wnd) || GetMenu(host) ||
            !(GetWindowLongPtrW(host,GWL_STYLE)&WS_MAXIMIZEBOX)) return nullptr;
        return host;
    }
    static constexpr LONG initialPicture=MAKELONG(640,360);
    SIZE pictureSize(bool includeControls) const {
        // Opus may ask during LOAD, before the asynchronous player has opened the track.
        // Give it a bounded initial size. Never resize or reposition its window ourselves.
        const LONG sizeNow=reportedSize ? reportedSize : openingSize ? readValue(openingSize->result) : 0;
        const LONG packed=sizeNow ? sizeNow : initialPicture;
        SIZE size{LOWORD(packed),HIWORD(packed)};
        if (includeControls) {
            const int dpi=GetDpiForWindow(wnd);
            const auto px=[dpi](int n){return MulDiv(n,dpi,96);};
            const int rows=size.cx-2*std::min<LONG>(size.cx/16,px(5))<px(320) ? 2 : 1;
            size.cy+=px(23)+rows*px(34)+px(5);
        }
        return size;
    }
    void reportVideoSize(bool early=false, bool firstShow=false) {
        if (!standalone || fullscreen || confirmedSize || !standaloneVideo()) return;
        LONG packed=early ? (openingSize ? readValue(openingSize->result) : 0)
                          : (session ? readValue(session->displaySize) : 0);
        if (!LOWORD(packed) || !HIWORD(packed)) {
            // A size query alone leaves the previous window rectangle in place.
            // Let Opus apply its QuickShow limit before showing the frame, even
            // if the worker is busy or skipped. Keep the pending hint alive.
            if (!firstShow || reportedSize || !isViewerFrame(GetParent(wnd))) return;
            packed=initialPicture;
        } else {
            confirmedSize=!early;
            cancelOpeningSize();
        }
        if (reportedSize==packed) return;
        reportedSize=packed;
        DVPNMSIZECHANGE note{};
        note.hdr={wnd,static_cast<UINT_PTR>(GetDlgCtrlID(wnd)),DVPN_SIZECHANGE};
        note.szSize=pictureSize(true);
        SendMessageW(GetParent(wnd),WM_NOTIFY,note.hdr.idFrom,reinterpret_cast<LPARAM>(&note));
    }
    ULONGLONG lastSelection{};
    static constexpr DWORD capabilities = VPCAPABILITY_WANTMOUSEWHEEL | VPCAPABILITY_HASACCELERATORS |
        static_cast<DWORD>(VPCAPABILITY_FULLSCREENPREVIEW) | VPCAPABILITY_HASDIALOGS;
    void requestStandaloneKeys() {
        if (!standalone) return;
        if (!listening && GetWindowThreadProcessId(wnd,nullptr)==GetCurrentThreadId()) {
            if (!messageFilter)
                messageFilter=SetWindowsHookExW(WH_GETMESSAGE,translatePlayback,nullptr,GetCurrentThreadId());
            if (messageFilter) {
                nextView=activeViews;
                activeViews=this;
                listening=true;
            }
        }
        if (keysRequested) return;
        keysRequested = true;
        DVPNMCAPABILITIES2 note{};
        note.hdr = {wnd,static_cast<UINT_PTR>(GetDlgCtrlID(wnd)),DVPN_CAPABILITIES2};
        note.dwCapabilities = capabilities;
        note.dwCapabilities2 = VPCAPABILITY2_WANTKEYS;
        SendMessageW(GetParent(wnd),WM_NOTIFY,note.hdr.idFrom,reinterpret_cast<LPARAM>(&note));
    }
    bool showClock{};
    wchar_t tipText[64]{};
    ~Pane() { if (icons) DeleteObject(icons); if (labels) DeleteObject(labels); }
    HANDLE job{}, process{}, mapping{};
    ULONGLONG openingSince{}, terminalSince{};
    HANDLE pictureMapping{};
    PreviewFrames* pictures{};
    Session* session{};
    std::wstring path;
    bool dragging{}, registered{}, surfaceClick{};
    POINT clickOrigin{};
    unsigned pointerSeeks{}, seekPresses{}, volumePresses{}, volumeReleases{};
    bool startPaused{};
    bool stopped{};
    RepeatMode repeat = RepeatOff;
    bool showFilename{};
    int wheelRemainder{};
    LONG volumeLevel = preference(L"Volume",65,100), muted = preference(L"Mute",0,1);
    LPCWSTR failure{};
    bool retryAvailable{};
    void report() {
        // Only fixed labels, known extensions and numbers. Never include a path,
        // title, stream name, registry content or raw error text.
        wchar_t host[64]=L"unknown", details[800]{}, result[1200]{};
        hostVersion(host);
        const auto ext=report_preview::formatName(PathFindExtensionW(path.c_str()));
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
                L"Bar presses %u   |   Volume presses %u   |   Volume releases %u\r\n"
                L"Frames shown %ld   |   Lost %ld   |   Audio buffers %ld\r\n",
                vlc,readValue(session->seekable) ? L"yes" : L"no",readValue(session->appliedRate),
                readValue(session->duration),readValue(session->seconds),readValue(session->rawSeconds),
                pointerSeeks,readValue(session->seekCount),target,seekPresses,volumePresses,volumeReleases,
                readValue(session->frames),readValue(session->lostFrames),
                readValue(session->audioBuffers));
        }
        swprintf_s(result,L"VLC Media Viewer 1.0.2 Dev 3 x64   |   Host %s\r\n"
            L"Format %.10s   |   %s   |   %s\r\nRenderer preference: %s\r\n%sWheel step %d s   |   Metadata read-only",host,ext.c_str(),state,
            preview.source ? (session && readValue(session->directInput) ? L"GPU / stream" : L"GPU / path") :
            pictures ? (retryCpu ? L"Standard retry" : L"Standard") : L"Idle",rendererNames[mode],details,seekStep());
        if (quickShowHost()) {
            if (!showEditor(wnd,result)) MessageBeep(MB_ICONERROR);
        } else DialogBoxParamW(module,MAKEINTRESOURCEW(102),fullscreen ? fullscreen : wnd,reportProc,reinterpret_cast<LPARAM>(result));
    }
    bool expanded() const {
        if (fullscreen) return true;
        HWND host=expandableHost();
        return host && IsZoomed(host);
    }
    DWORD doubleClickAction() const {
        // An unassigned double-click is also a way out of an enlarged view.
        // Leave explicit mouse bindings and ordinary single-click timing alone.
        const DWORD action=preference(L"DoubleClick",0,7);
        return !action && expanded() ? 2 : action;
    }
    void mouseAction(DWORD action) {
        // A stopped or failed player has no session, but must still let us exit.
        // Use the same host-aware route as the toolbar and F key.
        if (action==2) { SendMessageW(wnd,WM_COMMAND,FullscreenId,0); return; }
        if (!session) return;
        switch (action) {
        case 1: SendMessageW(wnd,WM_COMMAND,PlayId,0); break;
        case 3: SendMessageW(wnd,WM_COMMAND,MuteId,0); break;
        case 4: case 5:
            if (readValue(session->seekable))
                InterlockedExchangeAdd(&session->wheelSeconds,action == 4 ? -seekStep() : seekStep());
            break;
        case 6: SendMessageW(wnd,WM_COMMAND,StopId,0); break;
        case 7: SendMessageW(wnd,WM_COMMAND,RestartId,0); break;
        }
    }
    bool volumeDragging{};
    LONG volumeOrigin{};
    void updateVolume(LONG value,bool commit) {
        value=std::clamp(value,0L,100L);
        if (volumeLevel!=value) {
            volumeLevel=value;
            // The custom triangle and percentage extend beyond the native
            // thumb. Queue one full paint, including when the level drops.
            SendMessageW(volume,TBM_SETPOS,FALSE,value);
            InvalidateRect(volume,nullptr,FALSE);
            if (session) setValue(session->volume,value);
        }
        if (commit) savePreference(L"Volume",value);
    }
    void cancelVolume() {
        if (!volumeDragging) return;
        volumeDragging=false;
        updateVolume(volumeOrigin,false);
        if (GetCapture()==volume) ReleaseCapture();
    }
    void wheel(WPARAM wp, LPARAM lp) {
        RECT bounds{};
        POINT point{GET_X_LPARAM(lp), GET_Y_LPARAM(lp)};
        GetWindowRect(surface,&bounds);
        RECT timeline{};
        GetWindowRect(seek,&timeline);
        if ((!PtInRect(&bounds,point) && !PtInRect(&timeline,point)) ||
            !session || dragging || volumeDragging || hostHasMouseCapture()) return;
        if (readValue(session->state) != Playing && readValue(session->state) != Paused) return;
        wheelRemainder += GET_WHEEL_DELTA_WPARAM(wp);
        const int steps = wheelRemainder / WHEEL_DELTA;
        wheelRemainder %= WHEEL_DELTA;
        if (!steps) return;
        DWORD action = preference(L"Wheel",1,3);
        if (action == 2) {
            updateVolume(volumeLevel+5*steps,true);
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
        stopStart=tickUS();
        ackUs=0; fallback=0;
        bool acknowledged=false;
        if(process&&session&&readValue(session->directInput)&&releaseRequest&&released&&SetEvent(releaseRequest)){
            // Cap the handshake even when the helper is blocked by slow storage.
            // Only a confirmed close can bypass the existing deletion wait.
            HANDLE pending[]={released,process};
            const DWORD signalResult=WaitForMultipleObjects(2,pending,FALSE,waitForFile?8:2);
            acknowledged=signalResult==WAIT_OBJECT_0;
            if(!acknowledged)fallback=1;
            ackUs=tickUS()-stopStart;
        }
        if(releaseRequest){CloseHandle(releaseRequest);releaseRequest=nullptr;}
        if(released){CloseHandle(released);released=nullptr;}
        if (job) { CloseHandle(job); job = nullptr; }
        jobUs=tickUS()-stopStart-ackUs;
        if (process) {
            if (waitForFile && !acknowledged) WaitForSingleObject(process, 1000);
            CloseHandle(process); process = nullptr;
        }
        waitUs=tickUS()-stopStart-jobUs-ackUs;
        openingSince = terminalSince = 0;
    }
    void stop(bool waitForFile = false) {
        cancelOpeningSize();
        showSegment(false);
        retryAvailable=false;
        failure=nullptr;
        cancelSeek();
        cancelVolume();
        pointerSeeks = seekPresses = volumePresses = volumeReleases = 0;
        KillTimer(wnd, StartTimer);
        KillTimer(wnd, RefreshTimer);
        KillTimer(wnd, ClickTimer);
        closeHelper(waitForFile);
        preview.close();
        surfaceUs=tickUS()-stopStart-jobUs-waitUs-ackUs;
        if (session) { UnmapViewOfFile(session); session = nullptr; }
        if (mapping) { CloseHandle(mapping); mapping = nullptr; }
        if (pictures) { UnmapViewOfFile(pictures); pictures = nullptr; }
        if (pictureMapping) { CloseHandle(pictureMapping); pictureMapping = nullptr; }
        if (surface) InvalidateRect(surface,nullptr,TRUE);
        if (registered) registerLock(L"");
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
        // Match the viewer thread, including isolated SDK test desktops.
        wchar_t desktop[256]{};
        DWORD needed{};
        STARTUPINFOW si{sizeof(si)};
        if(GetUserObjectInformationW(GetThreadDesktop(GetCurrentThreadId()),UOI_NAME,desktop,
                                     sizeof(desktop),&needed)) si.lpDesktop=desktop;
        session->abStart=session->abEnd=-1;
        session->lastSeekSeconds = session->rawSeconds = -1;
        const bool attempt=mode!=Standard && !retryCpu && gpuEligible();
        if(attempt && preview.open(surface)){
            session->autoMode=mode==Automatic;
            session->surface=reinterpret_cast<UINT64>(preview.source);
            releaseRequest=eventFor(name+L"-release");
            released=eventFor(name+L"-released");
        } else {
            if(attempt) retryCpu=true;
            preview.close();
            session->surface=reinterpret_cast<UINT64>(surface);
            pictureMapping=CreateFileMappingW(INVALID_HANDLE_VALUE,nullptr,PAGE_READWRITE,0,
                                              sizeof(PreviewFrames),(name+L"-frames").c_str());
            if(!pictureMapping || GetLastError()==ERROR_ALREADY_EXISTS)return false;
            pictures=static_cast<PreviewFrames*>(MapViewOfFile(pictureMapping,FILE_MAP_ALL_ACCESS,0,0,sizeof(PreviewFrames)));
            if(!pictures)return false;
        }
        session->volume = volumeLevel; session->mute = muted; session->seekTo = -1;
        session->pause = startPaused;
        session->primeStill=startPaused && resume>=0;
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
        std::wstring cmd = L"\"" + exe + L"\" \"" + name +
            (standaloneVideo() ? L"\" standalone-v1" : L"\" unified-rc6");
        if (preference(L"CoverArt",0,1) && mediaKind(path.c_str()) == MediaKind::Audio) cmd += L" cover";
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
        HWND c = CreateWindowExW(0, type, label, WS_CHILD | WS_VISIBLE | (standalone ? WS_CLIPSIBLINGS : 0) | style, 0,0,1,1,wnd,
                                 reinterpret_cast<HMENU>(static_cast<INT_PTR>(id)), module, nullptr);
        SendMessageW(c, WM_SETFONT, reinterpret_cast<WPARAM>(GetStockObject(DEFAULT_GUI_FONT)), FALSE);
        return c;
    }
    void paintFrame(HDC dc) {
        RECT bounds{}; GetClientRect(surface,&bounds);
        if (!pictures || retryAvailable) {
            FillRect(dc,&bounds,static_cast<HBRUSH>(GetStockObject(BLACK_BRUSH)));
            if (!highContrast && (stopped || retryAvailable || path.empty())) {
                int size=std::min<int>(MulDiv(128,toolbarDpi,96),std::min(bounds.right,bounds.bottom)*3/4);
                transport::cone(dc,bounds,size);
            }
            return;
        }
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
        if (msg==WM_SIZE) pane->preview.resize();
        if (msg==WM_TIMER && wp==ComposedPreview::timer) {pane->preview.settle();return 0;}
        if (msg==WM_APP+185) return pane->session?readValue(pane->session->audioBuffers):-1;
        if (msg==WM_APP+186) return pane->session?readValue(pane->session->subtitles.count):-1;
        if (msg==WM_APP+187) return pane->session?readValue(pane->session->directInput):-1;
        if (msg==WM_APP+188) return pane->pictures?readValue(pane->pictures->latest):-1;
        if (msg==WM_APP+189) return pane->session?readValue(pane->session->state):-1;
        if (msg==WM_APP+190) return pane->session?readValue(pane->session->subtitles.active):-1;
        if (msg==WM_APP+177) return pane->session?readValue(pane->session->rawSeconds):-1;
        if (msg==WM_APP+178) return pane->session?readValue(pane->session->displayAspect):-1;
        if (msg==WM_APP+180) return pane->jobUs;
        if (msg==WM_APP+181) return pane->waitUs;
        if (msg==WM_APP+182) return pane->surfaceUs;
        if (msg==WM_APP+183) return pane->ackUs;
        if (msg==WM_APP+184) return pane->fallback;
        if (msg==WM_APP+171) return pane->preview.edits;
        if (msg==WM_APP+172) return pane->preview.resizes;
        if (msg==WM_APP+173) return pane->preview.result;
        if (msg==WM_APP+174) return pane->session ? readValue(pane->session->frames) : -1;
        if (msg==WM_APP+175) return pane->session ? readValue(pane->session->lostFrames) : -1;
        if (msg==WM_APP+176) return pane->process ? GetProcessId(pane->process) : 0;
        if (msg == WM_NCDESTROY) RemoveWindowSubclass(w,surfaceProc,id);
        if (msg == WM_ERASEBKGND) return TRUE;
        if (msg == WM_PRINTCLIENT) { pane->paintFrame(reinterpret_cast<HDC>(wp)); return 0; }
        if (msg == WM_PAINT) {
            PAINTSTRUCT ps{};
            HDC dc=BeginPaint(w,&ps); pane->paintFrame(dc); EndPaint(w,&ps);
            return 0;
        }
        return DefSubclassProc(w,msg,wp,lp);
    }
    void setSeekPosition(LONG position) {
        if (position == SendMessageW(seek,TBM_GETPOS,0,0)) return;
        // TRUE refreshes the native thumb geometry before custom draw. With
        // FALSE the thumb can lag one seek behind TBM_GETPOS in Opus. Also
        // invalidate the full track so the fill between thumb positions repaints.
        SendMessageW(seek,TBM_SETPOS,TRUE,position);
        InvalidateRect(seek,nullptr,FALSE);
    }
    LONG seekFraction(LONG x) const {
        LONG left, right;
        if (highContrast) {
            // Windows draws the native thumb in high contrast.
            RECT thumb{}, channel{};
            SendMessageW(seek,TBM_GETTHUMBRECT,0,reinterpret_cast<LPARAM>(&thumb));
            SendMessageW(seek,TBM_GETCHANNELRECT,0,reinterpret_cast<LPARAM>(&channel));
            const LONG width = thumb.right-thumb.left;
            left = channel.left+width/2;
            right = channel.right-(width+1)/2;
        } else {
            RECT rect{};
            GetClientRect(seek,&rect);
            left = transport::seekRadius(rect.right,toolbarDpi);
            right = rect.right-left;
        }
        return right > left ? MulDiv(std::clamp(x,left,right)-left,1000,right-left) : 0;
    }
    void endSeekDrag() {
        // ReleaseCapture synchronously sends WM_CAPTURECHANGED. Mark the drag
        // finished first so a committed seek is never mistaken for a cancellation.
        dragging = false;
        if (seek && GetCapture() == seek) ReleaseCapture();
    }
    void cancelSeek() {
        hideHover();
        if (!dragging) return;
        endSeekDrag();
        if (session) {
            // A preceding click may still be waiting for the helper's next poll.
            const LONG pending = readValue(session->seekTo);
            setSeekPosition(pending >= 0 ? pending : readValue(session->position));
        }
    }
    void queueSeek(LONG position) {
        resume=-1;
        setValue(session->wheelSeconds,0);
        setValue(session->seekTo,position);
    }
    static LRESULT CALLBACK tipProc(HWND w,UINT msg,WPARAM wp,LPARAM lp,UINT_PTR id,DWORD_PTR ref) {
        // The tracked timestamp must never be a mouse target, even if Windows
        // moves it over the slider at a monitor edge or after a DPI change.
        auto* p=reinterpret_cast<Pane*>(ref);
        // These tips contain no links. Stay transparent through the native
        // fade-out as well, after hoverActive has already been cleared.
        if (msg==WM_NCHITTEST) return HTTRANSPARENT;
        if (msg==WM_WINDOWPOSCHANGING && p->hoverActive) {
            auto* pos=reinterpret_cast<WINDOWPOS*>(lp);
            if (!(pos->flags&SWP_NOMOVE)) {
                // The themed height is only reliable once Windows has laid
                // out the tip. Position it before it is painted.
                RECT old{};
                if (pos->flags&SWP_NOSIZE) GetWindowRect(w,&old);
                int height=(pos->flags&SWP_NOSIZE) ? old.bottom-old.top : pos->cy;
                int gap=MulDiv(4,GetDpiForWindow(p->seek),96);
                pos->y=p->lastHover.y-height-gap;
                MONITORINFO monitor{sizeof(monitor)};
                if (GetMonitorInfoW(MonitorFromPoint(p->lastHover,MONITOR_DEFAULTTONEAREST),&monitor)
                    && pos->y<monitor.rcMonitor.top) {
                    RECT bar{};
                    GetClientRect(p->seek,&bar);
                    pos->y=p->lastHover.y+bar.bottom+gap;
                }
            }
        }
        if (msg==WM_NCDESTROY) RemoveWindowSubclass(w,tipProc,id);
        return DefSubclassProc(w,msg,wp,lp);
    }
    void hideHover() {
        if (hoverActive) SendMessageW(tips,TTM_TRACKACTIVATE,FALSE,reinterpret_cast<LPARAM>(&hoverTool));
        hoverActive = false;
    }
    void hoverAt(POINT point, LONG position) {
        const HWND capture = GetCapture();
        if (!tips || !session || !IsWindowEnabled(seek) || (capture && !(dragging && capture == seek))) {
            hideHover(); return;
        }
        // The loop controls already receive VLC's unrounded duration in ms.
        std::int64_t length = readValue(session->abLength);
        if (length <= 0) length = 1000LL * readValue(session->duration);
        if (length <= 0) { hideHover(); return; }
        const LONG seconds = LONG(seekTargetMs(length, position) / 1000);
        wchar_t label[40];
        if (seconds >= 3600) swprintf_s(label,L"%ld:%02ld:%02ld",seconds/3600,seconds/60%60,seconds%60);
        else swprintf_s(label,L"%ld:%02ld",seconds/60,seconds%60);
        if (dragging) {
            RECT client{};
            GetClientRect(seek,&client);
            point.x = std::clamp<LONG>(point.x,0,std::max<LONG>(0,client.right-1));
        }
        point.y=0;
        if (!ClientToScreen(seek,&point)) { hideHover(); return; }
        const bool changed=wcscmp(label,hoverText)!=0;
        if (hoverActive && !changed && lastHover.x==point.x && lastHover.y==point.y) return;
        lastHover=point;
        if (changed) {
            StringCchCopyW(hoverText,_countof(hoverText),label);
            SendMessageW(tips,TTM_UPDATETIPTEXTW,0,reinterpret_cast<LPARAM>(&hoverTool));
        }
        SendMessageW(tips,TTM_TRACKPOSITION,0,MAKELPARAM(point.x,point.y));
        if (!hoverActive) {
            TRACKMOUSEEVENT leave{sizeof(leave),TME_LEAVE,seek,0};
            if (!TrackMouseEvent(&leave)) return;
            hoverActive = true;
            SendMessageW(tips,TTM_TRACKACTIVATE,TRUE,reinterpret_cast<LPARAM>(&hoverTool));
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
    bool shortcut(UINT msg,WPARAM key,LPARAM flags,HWND forwardedTo=nullptr) {
        if (msg != WM_KEYDOWN && msg != WM_KEYUP) return false;
        if (standalone && panelDialog(wnd)) return false;
        HWND focus = GetFocus();
        if (!focus) return false;
        if (dragging && focus == seek && key == VK_ESCAPE && msg == WM_KEYDOWN) {
            cancelSeek();
            return true;
        }
        if (focus != wnd && !IsChild(wnd,focus) &&
            (!fullscreen || (focus != fullscreen && !IsChild(fullscreen,focus)))) {
            // QuickShow can keep focus on its host. Accept only explicitly forwarded
            // playback keys there. Space, Escape and navigation belong to Opus.
            if (!standalone || fullscreen || path.empty() || forwardedTo != focus ||
                (focus != GetParent(wnd) && focus != GetAncestor(wnd,GA_ROOT)) ||
                !playbackKey(key)) return false;
        }
        // Keep menu keys scoped to the focused viewer. No hooks on the Lister.
        if (key==VK_APPS || (key==VK_F10 && (GetKeyState(VK_SHIFT)&0x8000))) {
            HWND target=(focus==repeatButton || focus==speed || focus==play) ? focus : surface;
            if (msg==WM_KEYDOWN && !(flags & (1LL<<30)))
                PostMessageW(wnd,WM_CONTEXTMENU,reinterpret_cast<WPARAM>(target),-1);
            return true;
        }
        if (modified()) return false;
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
        if (msg==WM_RBUTTONDOWN && (w==p->surface || w==p->play || w==p->repeatButton || w==p->speed))
            SetFocus(w);
        if (w == p->surface) {
            POINT point{GET_X_LPARAM(lp),GET_Y_LPARAM(lp)};
            if (msg == WM_MBUTTONUP) {
                p->mouseAction(preference(L"MiddleClick",3,7));
                return 0;
            }
            if (msg == WM_LBUTTONDBLCLK) {
                if (const DWORD action=p->doubleClickAction()) {
                    KillTimer(p->wnd,ClickTimer);
                    p->mouseAction(action);
                    return 0;
                }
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
                    if (p->doubleClickAction()) SetTimer(p->wnd,ClickTimer,GetDoubleClickTime(),nullptr);
                    else p->mouseAction(preference(L"Click",1,7));
                }
                return 0;
            }
        }
        if (w==p->seek || w==p->volume) {
            if (msg==WM_LBUTTONDOWN || msg==WM_LBUTTONDBLCLK) {
                if (w==p->seek) ++p->seekPresses;
                else ++p->volumePresses;
            } else if (w==p->volume && msg==WM_LBUTTONUP) ++p->volumeReleases;
            // Accept the activating left click on our controls. Do not take
            // over an existing file selection drag or a disabled window.
            if (msg==WM_MOUSEACTIVATE && LOWORD(lp)==HTCLIENT && HIWORD(lp)==WM_LBUTTONDOWN &&
                IsWindowEnabled(w) && !GetCapture() && !p->hostHasMouseCapture()) return MA_ACTIVATE;
        }
        if (w==p->volume && (!p->highContrast || p->volumeDragging)) {
            // The visible triangle spans the entire client area. Native
            // trackbar page stepping and thumb insets don't match it.
            bool down=msg==WM_LBUTTONDOWN || msg==WM_LBUTTONDBLCLK;
            if (down) {
                if (!IsWindowEnabled(w) || GetCapture() || p->hostHasMouseCapture()) return 0;
                SetFocus(w);
                if (GetCapture()) return 0;
                SetCapture(w);
                if (GetCapture()!=w) return 0;
                p->volumeOrigin=p->volumeLevel;
                p->volumeDragging=true;
            }
            if (msg==WM_CANCELMODE || msg==WM_CAPTURECHANGED || (msg==WM_ENABLE && !wp) ||
                (msg==WM_SHOWWINDOW && !wp)) p->cancelVolume();
            if (p->volumeDragging && (down || msg==WM_MOUSEMOVE || msg==WM_LBUTTONUP)) {
                if (GetCapture()!=w) { p->cancelVolume(); return 0; }
                RECT r{};
                GetClientRect(w,&r);
                if (r.right<2) { p->cancelVolume(); return 0; }
                const LONG x=std::clamp<LONG>(GET_X_LPARAM(lp),0,r.right-1);
                const bool up=msg==WM_LBUTTONUP;
                p->updateVolume(MulDiv(x,100,r.right-1),up);
                if (up) {
                    p->volumeDragging=false;
                    if (GetCapture()==w) ReleaseCapture();
                }
                return 0;
            }
        }
        if (w == p->seek) {
            if (msg == WM_MOUSEWHEEL) return SendMessageW(GetParent(w),msg,wp,lp);
            // The pointer owns the preview until a valid release. One gesture
            // requests at most one decode, regardless of how many moves arrive.
            const bool down = msg == WM_LBUTTONDOWN || msg == WM_LBUTTONDBLCLK;
            if (down) {
                if (!p->session || !IsWindowEnabled(w) || GetCapture() || p->hostHasMouseCapture()) return 0;
                SetFocus(w);
                if (GetCapture()) return 0;
                SetCapture(w);
                if (GetCapture() != w) return 0;
                p->dragging = true;
            }
            if (msg == WM_CANCELMODE || msg == WM_KILLFOCUS ||
                (msg == WM_CAPTURECHANGED && p->dragging) ||
                ((msg == WM_ENABLE || msg == WM_SHOWWINDOW) && !wp)) {
                p->cancelSeek();
            }
            if (p->dragging && (down || msg == WM_MOUSEMOVE || msg == WM_LBUTTONUP)) {
                // A menu or another window may have taken the button-up. Do
                // not seek to the unrelated location of the next mouse move.
                if (!p->session || GetCapture() != w || !IsWindowEnabled(w) ||
                    (msg == WM_MOUSEMOVE && !(wp & MK_LBUTTON))) {
                    p->cancelSeek();
                    return 0;
                }
                POINT point{GET_X_LPARAM(lp),GET_Y_LPARAM(lp)};
                const LONG position = p->seekFraction(point.x);
                p->setSeekPosition(position);
                if (msg == WM_LBUTTONUP) {
                    ++p->pointerSeeks;
                    p->queueSeek(position);
                    p->endSeekDrag();
                    // A leave notification may have been consumed during capture.
                    RECT client{};
                    GetClientRect(w,&client);
                    TRACKMOUSEEVENT leave{sizeof(leave),TME_LEAVE,w,0};
                    if (!PtInRect(&client,point) || !TrackMouseEvent(&leave)) {
                        p->hideHover();
                        return 0;
                    }
                }
                p->hoverAt(point,position);
                return 0;
            }
            if (msg == WM_MOUSEMOVE) {
                if (wp & MK_LBUTTON) p->hideHover();
                else p->hoverAt({GET_X_LPARAM(lp),GET_Y_LPARAM(lp)},p->seekFraction(GET_X_LPARAM(lp)));
            }
            if ((msg == WM_MOUSELEAVE || msg == WM_WINDOWPOSCHANGED) && !p->dragging)
                p->hideHover();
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
            case WM_ERASEBKGND: if (!p->highContrast) return p->background(w,reinterpret_cast<HDC>(wp)); break;
            case WM_CLOSE: p->leaveFullscreen(true); return 0;
            case WM_SIZE: case WM_DPICHANGED: p->layout(); return 0;
            case WM_MOUSEWHEEL: p->wheel(wp,lp); return 0;
            case WM_KEYDOWN: case WM_KEYUP: if (p->shortcut(msg,wp,lp)) return 0; break;
            case WM_CTLCOLORSTATIC: case WM_COMMAND: case WM_NOTIFY: case WM_HSCROLL: case WM_DRAWITEM: case WM_CONTEXTMENU:
                return SendMessageW(p->wnd,msg,wp,lp);
            }
        }
        return DefWindowProcW(w,msg,wp,lp);
    }
    // Keep the Opus-owned plugin window in place. Move only its controls, including
    // the existing video surface, so VLC keeps the same decoder, clock and file.
    bool moveControls(HWND parent) {
        for (HWND child : {surface,seek,previous,play,stopButton,nextFile,repeatButton,ab,mute,volume,status,endTime,speed,fullButton}) {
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
        fullscreen = CreateWindowExW(0,fullscreenClass,L"VLC Media Viewer \u2013 Fullscreen",WS_POPUP | WS_CLIPCHILDREN,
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
        ab = control(L"BUTTON", L"A-B: set start", BS_OWNERDRAW | WS_TABSTOP, SegmentId);
        EnableWindow(ab,FALSE);
        mute = control(L"BUTTON", muted ? L"Unmute" : L"Mute", BS_OWNERDRAW | WS_TABSTOP, MuteId);
        speed = control(L"BUTTON", L"1\u00D7", BS_OWNERDRAW | WS_TABSTOP, SpeedId);
        fullButton = control(L"BUTTON", L"Fullscreen", BS_OWNERDRAW | WS_TABSTOP, FullscreenId);
        seek = control(TRACKBAR_CLASSW, L"Seek", TBS_NOTICKS | WS_TABSTOP, SeekId);
        volume = control(TRACKBAR_CLASSW, L"Volume", TBS_NOTICKS | WS_TABSTOP, VolumeId);
        status = control(L"STATIC", L"", SS_NOTIFY | SS_CENTER | SS_CENTERIMAGE | SS_ENDELLIPSIS | SS_NOPREFIX, StatusId);
        endTime = control(L"STATIC", L"", SS_NOTIFY | SS_CENTER | SS_CENTERIMAGE | SS_NOPREFIX, EndTimeId);
        tips = CreateWindowExW(WS_EX_TOPMOST, TOOLTIPS_CLASSW, nullptr, WS_POPUP | TTS_ALWAYSTIP | TTS_NOPREFIX | TTS_NOFADE | TTS_NOANIMATE,
                               0,0,0,0,wnd,nullptr,module,nullptr);
        for (HWND button : {previous, play, stopButton, nextFile, repeatButton, ab, mute, speed, fullButton, status, endTime}) {
            TOOLINFOW tool{sizeof(tool)};
            tool.uFlags = TTF_IDISHWND | TTF_SUBCLASS;
            tool.hwnd = wnd;
            tool.uId = reinterpret_cast<UINT_PTR>(button);
            tool.lpszText = LPSTR_TEXTCALLBACKW;
            SendMessageW(tips, TTM_ADDTOOLW, 0, reinterpret_cast<LPARAM>(&tool));
        }
        if (tips && !SetWindowSubclass(tips,tipProc,3,reinterpret_cast<DWORD_PTR>(this))) {
            DestroyWindow(tips);
            tips=nullptr;
        }
        hoverTool.hwnd = wnd;
        hoverTool.uId = SeekId;
        hoverTool.uFlags = TTF_TRACK | TTF_ABSOLUTE;
        hoverTool.lpszText = hoverText;
        SendMessageW(tips,TTM_ADDTOOLW,0,reinterpret_cast<LPARAM>(&hoverTool));
        for (HWND child : {surface,seek,previous,play,stopButton,nextFile,repeatButton,ab,mute,volume,status,endTime,speed,fullButton}) {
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
    void showSegment(bool available) {
        if (!ab) return;
        if (!!IsWindowEnabled(ab)!=available) EnableWindow(ab,available);
        LONG a=available ? readValue(session->abStart) : -1;
        LONG b=available ? readValue(session->abEnd) : -1;
        if (a==markA && b==markB) return;
        markA=a; markB=b;
        caption(ab,b>=0 ? L"A-B: looping, click to clear" :
                   a>=0 ? L"A set: click for B, right-click to clear" : L"A-B: set start");
        InvalidateRect(ab,nullptr,FALSE);
        InvalidateRect(seek,nullptr,FALSE);
    }
    void drawButton(const DRAWITEMSTRUCT& item) {
        wchar_t label[64]{};
        GetWindowTextW(item.hwndItem, label, _countof(label));
        const wchar_t* glyph = L"\uE72C";  // Replay
        if (item.hwndItem == repeatButton) glyph = repeat == RepeatOne ? L"\uE8ED" : L"\uE8EE";
        const bool exitView=item.hwndItem==fullButton && expanded();
        if (item.hwndItem==fullButton) glyph=exitView ? L"\uE73F" : L"\uE740";
        if (item.hwndItem == previous) glyph = L"\uE892";
        if (item.hwndItem == stopButton) glyph = L"\uE71A";
        if (item.hwndItem == nextFile) glyph = L"\uE893";
        if (item.hwndItem == play) glyph = !wcscmp(label,L"Pause") ? L"\uE769" :
                                           !wcscmp(label,L"Play") ? L"\uE768" : glyph;
        if (item.hwndItem == mute) glyph = !wcscmp(label,L"Unmute") ? L"\uE74F" : L"\uE767";
        const bool disabled = (item.itemState & ODS_DISABLED) != 0;
        const bool pressed = (item.itemState & ODS_SELECTED) != 0;
        RECT box = item.rcItem;
        const bool highlighted = exitView || (item.hwndItem == repeatButton && repeat != RepeatOff) ||
                                 (item.hwndItem==ab && markA>=0);
        const bool flat = item.hwndItem==mute || item.hwndItem==speed;
        HDC dc=item.hDC;
        int saved=SaveDC(dc);
        if (highContrast) {
            DrawFrameControl(dc,&box,DFC_BUTTON,DFCS_BUTTONPUSH | (pressed ? DFCS_PUSHED : 0));
            if (highlighted) {
                RECT fill=box; InflateRect(&fill,-2,-2);
                FillRect(dc,&fill,GetSysColorBrush(COLOR_HIGHLIGHT));
            }
            SetTextColor(dc,GetSysColor(disabled ? COLOR_GRAYTEXT : highlighted ? COLOR_HIGHLIGHTTEXT : COLOR_BTNTEXT));
        } else {
            using namespace transport;
            fill(dc,box,face);
            if (!flat || pressed) {
                SelectObject(dc,GetStockObject(DC_PEN));
                SelectObject(dc,GetStockObject(DC_BRUSH));
                SetDCPenColor(dc,highlighted ? RGB(98,177,236) : edge);
                SetDCBrushColor(dc,highlighted ? RGB(35,104,154) : pressed ? edge : RGB(62,65,70));
                RoundRect(dc,0,0,box.right,box.bottom,6,6);
                if (!pressed && !highlighted) fill(dc,{3,1,box.right-3,2},RGB(89,91,96));
            }
            SetTextColor(dc,disabled ? RGB(123,126,131) : ink);
        }
        SetBkMode(dc,TRANSPARENT);
        if (item.hwndItem==ab) wcscpy_s(label,markB>=0 ? L"A\u2194B" : markA>=0 ? L"A\u2026" : L"A-B");
        bool textButton=item.hwndItem==ab || item.hwndItem==speed || (item.hwndItem==play && !wcscmp(label,L"Retry"));
        SelectObject(dc,textButton ? labels : icons);
        if (pressed) OffsetRect(&box,1,1);
        // Keep the icon alone in narrow panes. A wide button names the action.
        if (item.hwndItem==fullButton && box.right>=MulDiv(100,toolbarDpi,96)) {
            RECT symbol=box;
            symbol.right=symbol.left+MulDiv(27,toolbarDpi,96);
            DrawTextW(dc,glyph,-1,&symbol,DT_SINGLELINE|DT_CENTER|DT_VCENTER|DT_NOPREFIX);
            SelectObject(dc,labels);
            RECT text=box;
            text.left=symbol.right;
            DrawTextW(dc,label,-1,&text,DT_SINGLELINE|DT_LEFT|DT_VCENTER|DT_NOPREFIX);
        } else if (!highContrast && (item.hwndItem==previous || item.hwndItem==nextFile ||
            item.hwndItem==stopButton || (item.hwndItem==play && (!wcscmp(label,L"Play") || !wcscmp(label,L"Pause"))))) {
            // Filled transport marks and double triangles with end stops.
            int x=(box.left+box.right)/2, y=(box.top+box.bottom)/2;
            int r=std::max(1,std::min<int>(box.right,box.bottom)/4);
            COLORREF color=GetTextColor(dc);
            SelectObject(dc,GetStockObject(NULL_PEN));
            SelectObject(dc,GetStockObject(DC_BRUSH)); SetDCBrushColor(dc,color);
            auto triangle=[&](int a,int b) {
                POINT pts[]={{a,y-r},{b,y},{a,y+r}};
                Polygon(dc,pts,3);
            };
            if (item.hwndItem==stopButton) transport::fill(dc,{x-r,y-r,x+r,y+r},color);
            else if (item.hwndItem==play) {
                if (!wcscmp(label,L"Play")) triangle(x-r*2/3,x+r);
                else for (int dx : {-r*2/3,r/5}) transport::fill(dc,{x+dx,y-r,x+dx+r/2,y+r},color);
            } else {
                int dir=item.hwndItem==previous ? -1 : 1;
                triangle(x-dir*r,x); triangle(x,x+dir*r);
                int end=x+dir*(r+1);
                transport::fill(dc,{end-1,y-r,end+1,y+r},color);
            }
        } else DrawTextW(dc,textButton ? label : glyph,-1,&box,DT_SINGLELINE|DT_CENTER|DT_VCENTER|DT_NOPREFIX);
        if ((item.itemState & ODS_FOCUS) && !(item.itemState & ODS_NOFOCUSRECT)) {
            InflateRect(&box,-3,-3);
            DrawFocusRect(item.hDC,&box);
        }
        RestoreDC(item.hDC,saved);
    }
    LRESULT background(HWND parent,HDC dc) {
        RECT box{}; GetClientRect(parent,&box);
        transport::fill(dc,box,transport::face);
        return TRUE;
    }
    LRESULT drawSlider(const NMCUSTOMDRAW& draw) {
        if (highContrast || draw.dwDrawStage!=CDDS_PREPAINT) return CDRF_DODEFAULT;
        HWND bar=draw.hdr.hwndFrom;
        RECT bounds{}; GetClientRect(bar,&bounds);
        int pos=static_cast<int>(SendMessageW(bar,TBM_GETPOS,0,0));
        const int radius = transport::seekRadius(bounds.right,toolbarDpi);
        const int span = bounds.right-2*radius;
        const int center = radius+MulDiv(pos,span,1000);
        transport::slider(draw.hdc,bounds,pos,center,bar==volume,muted!=0,IsWindowEnabled(bar)!=FALSE,toolbarDpi,labels);
        if (bar==seek && markA>=0 && session) {
            LONG length=readValue(session->abLength);
            if (length>0 && span>0) for (LONG mark : {markA,markB}) if (mark>=0 && mark<=length) {
                int x=radius+MulDiv(mark,span,length);
                transport::fill(draw.hdc,{x-1,3,x+2,bounds.bottom-3},RGB(255,152,41));
            }
        }
        if (GetFocus()==bar && !(SendMessageW(bar,WM_QUERYUISTATE,0,0)&UISF_HIDEFOCUS))
            DrawFocusRect(draw.hdc,&bounds);
        return CDRF_SKIPDEFAULT;
    }
    void layout() {
        if (!fullButton || !status) return;
        if (standalone) if (HWND d=panelDialog(wnd)) {
            RECT bounds{};
            GetClientRect(wnd,&bounds);
            HWND view=GetParent(d);
            SetWindowPos(view,HWND_TOP,0,0,bounds.right,bounds.bottom,SWP_NOACTIVATE);
            positionEditor(view,d);
        }
        if (HWND host=expandableHost()) caption(fullButton,IsZoomed(host) ? L"Restore" : L"Maximize");
        HWND parent = fullscreen ? fullscreen : wnd;
        RECT r{}; GetClientRect(parent,&r);
        int w = r.right, h = r.bottom;
        UINT dpi = GetDpiForWindow(fullscreen ? fullscreen : wnd);
        auto scale = [dpi](int pixels) { return MulDiv(pixels,dpi,96); };
        if (!icons || toolbarDpi != dpi) {
            HFONT next = CreateFontW(-scale(17),0,0,0,FW_NORMAL,FALSE,FALSE,FALSE,DEFAULT_CHARSET,
                                     OUT_DEFAULT_PRECIS,CLIP_DEFAULT_PRECIS,CLEARTYPE_QUALITY,
                                     DEFAULT_PITCH,L"Segoe MDL2 Assets");
            HFONT text=CreateFontW(-scale(12),0,0,0,FW_NORMAL,FALSE,FALSE,FALSE,DEFAULT_CHARSET,
                                    OUT_DEFAULT_PRECIS,CLIP_DEFAULT_PRECIS,CLEARTYPE_QUALITY,DEFAULT_PITCH,L"Segoe UI");
            if (text) {
                for (HWND c : {status,endTime,speed}) SendMessageW(c,WM_SETFONT,reinterpret_cast<WPARAM>(text),TRUE);
                if (labels) DeleteObject(labels);
                labels=text;
            }
            if (next) { if (icons) DeleteObject(icons); icons=next; toolbarDpi=dpi; }
        }
        const int pad=std::min(w/16,scale(5)), inner=w-2*pad;
        const bool stack=inner<scale(320);
        const int rows=stack ? 2 : 1, line=std::min(h/3,scale(23));
        const int row=std::min(std::max(0,h-line-pad)/rows,scale(34));
        const int y=std::max(0,h-rows*row-line-pad), buttons=y+line;
        const int gap=std::min(inner/36,scale(6));
        const int rate=std::min(inner/4,scale(42));
        const int btn=std::min(scale(28),stack ? (inner-4*gap)/7 : (inner-4*gap-rate-scale(62))/8);
        const int big=btn+gap, side=std::min(row,btn), offset=(row-side)/2;
        const int group=pad+big+2*gap, extras=group+3*btn+gap;
        const int extraLabel=inner>=scale(500) ? scale(100) : 0;
        const int vol=std::min(scale(88),stack ? inner-rate-btn : w-pad-(extras+extraLabel+4*btn+rate));
        const int rightRow=stack ? buttons+row : buttons;
        const int clock=showClock ? std::min(inner/3,scale(showFilename ? 150 : 58)) : inner;
        const int tail=showClock ? std::min(inner/3,scale(60)) : 0;
        struct Placement { HWND child; int x, y, width, height; };
        const Placement controls[] = {
            {surface,0,0,w,y},
            {status,pad,y,clock,line},
            {seek,pad+clock,y,inner-clock-tail,line},
            {endTime,w-pad-tail,y,tail,line},
            {play,pad,buttons,big,row},
            {previous,group,buttons+offset,btn,side},
            {stopButton,group+btn,buttons+offset,btn,side},
            {nextFile,group+2*btn,buttons+offset,btn,side},
            {fullButton,extras,buttons+offset,btn+extraLabel,side},
            {repeatButton,extras+extraLabel+btn,buttons+offset,btn,side},
            {ab,extras+extraLabel+2*btn,buttons+offset,btn,side},
            {speed,stack ? pad : extras+extraLabel+3*btn,rightRow,rate,row},
            {mute,w-pad-vol-btn,rightRow,btn,row},
            {volume,w-pad-vol,rightRow,vol,row}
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
        if (!visible && showClock) caption(endTime,L"");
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
        if (!replayFile) clearEditor();
        stop();
        path.swap(next);
        reportedSize=0;
        confirmedSize=false;
        if (!lastSelection && standaloneVideo() && quickShowHost() && !IsWindowVisible(GetParent(wnd))) {
            auto host=GetParent(wnd);
            auto ready=std::atomic_exchange(&pendingOpen,std::shared_ptr<OpeningSize>{});
            if (ready && ready->host==host && ready->path==path && GetTickCount64()-ready->requested<500)
                openingSize=std::move(ready);
            else
                openingSize=OpeningSize::start(host,path.c_str());
            if (openingSize) openingSize->target.store(wnd);
        }
        retryCpu=false;
        health={}; resume=-1;
        mode=rendererPreference();
        stopped = false;
        failure = nullptr;
        showFilename = folderPlayback;
        EnableWindow(stopButton,TRUE);
        startPaused = !replayFile && !preference(L"Autoplay",1,1);
        volumeLevel = preference(L"Volume",65,100);
        muted = preference(L"AutoMute",0,1) || preference(L"Mute",0,1);
        SendMessageW(volume,TBM_SETPOS,TRUE,volumeLevel);
        caption(mute,muted ? L"Unmute" : L"Mute");
        setSeekPosition(0);
        caption(status,L"Opening...");
        caption(play,L"Pause");
        clockLayout(false);
        EnableWindow(seek,FALSE);
        EnableWindow(play,FALSE);

        registerLock(path.c_str());
        // A single QuickShow request should start on the next tick. During
        // key repeat, give the next selection time to cancel an unseen file.
        UINT delay = 100;
        if (standalone) {
            const ULONGLONG now = GetTickCount64();
            delay = lastSelection && now-lastSelection < 100 ? 60 : 15;
            lastSelection = now;
        }
        SetTimer(wnd, StartTimer, delay, nullptr);
    }
    void restartRenderer(bool standardRetry) {
        const bool paused=readValue(session->pause)!=0;
        const LONG position=readValue(session->seekable) ? readValue(session->position) : -1;
        load(path.c_str(),true,showFilename);
        startPaused=paused;
        retryCpu=standardRetry;
        resume=position>0 && position<1000 ? position : 0;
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
                if (GetExitCodeProcess(process,&exitCode)) {
                    if (exitCode==2 || exitCode==3)
                        failure=L"Install the viewer DLL and helper EXE from the same package";
                    else if(exitCode!=0 && preview.source && !retryCpu) {
                        restartRenderer(true);
                        return;
                    } else if (exitCode!=0) {
                        // Only the current, still-active helper can reach this branch.
                        // Keep the last counters available until the next selection.
                        retryAvailable=true;
                        preview.close();
                        failure=L"Player exited unexpectedly. Retry?";
                        InvalidateRect(surface,nullptr,FALSE);
                    }
                }
                state = MediaError;
                setValue(session->state,state);
            }
        }
        if (!exited && (state==Playing || state==Paused))
            preview.aspect(readValue(session->displayAspect));
        // Only one automatic retry per selection. Preserve the pause choice
        // and never recursively retry an unsupported or damaged file.
        if(preview.source && !retryCpu && !retryAvailable) {
            const bool noOutput=state==Playing && health.missing(nowTick,
                readValue(session->displayAspect),readValue(session->frames),
                readValue(session->rawSeconds),readValue(session->seekTo)>=0);
            if(state!=Playing)health={};
            if(FAILED(preview.result) || !IsWindow(preview.source) || readValue(session->needStandard) || noOutput ||
               (state==MediaError && !failure && !readValue(session->frames)) ||
               (state==Opening && openingSince && nowTick-openingSince>=8000)) {
                restartRenderer(true);
                return;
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
        EnableWindow(play,live || state == Finished || retryAvailable);

        bool canSeek=live && readValue(session->seekable);
        if(resume>=0 && canSeek) {
            if(resume>0 && !dragging && readValue(session->seekTo)<0)queueSeek(resume);
            resume=-1;
        }
        EnableWindow(seek,canSeek);
        showSegment(canSeek && readValue(session->abLength)>0);
        caption(play,retryAvailable ? L"Retry" : state == Finished ? L"Replay" : state == Paused ? L"Play" : L"Pause");
        // The helper clears seekTo only after publishing the new position.
        if (!dragging && GetCapture() != seek && (!live || readValue(session->seekTo) < 0)) {
            setSeekPosition(readValue(session->position));
        }
        if (live) {
            wchar_t buf[80];
            LONG now = readValue(session->seconds), duration = readValue(session->duration);
            auto format=[](wchar_t (&out)[80],LONG seconds,bool negative) {
                LPCWSTR sign=negative ? L"-" : L"";
                if (seconds>=3600) swprintf_s(out,L"%s%ld:%02ld:%02ld",sign,seconds/3600,seconds/60%60,seconds%60);
                else swprintf_s(out,L"%s%02ld:%02ld",sign,seconds/60,seconds%60);
            };
            if (duration>0) format(buf,remaining ? std::max(0L,duration-now) : duration,remaining);
            else wcscpy_s(buf,L"--:--");
            caption(endTime,buf);
            format(buf,std::max(0L,now),false);
            int actual = readValue(session->ratePercent);
            if (actual != ratePercent) showRate(actual);
            if (showFilename) {
                StringCchCatW(buf,_countof(buf),L"   ");
                StringCchCatW(buf,_countof(buf),PathFindFileNameW(path.c_str()));
            }
            caption(status,buf);
        } else if (state == Finished) caption(status,L"Finished");
        else if (state == MediaError) caption(status,failure ? failure : L"VLC could not play this file");
        else if (state == RuntimeError) caption(status,L"VLC unavailable. Install or repair 64-bit VLC 3.x.");
        if (state >= Finished) {
            // Keep the final frame for Replay, but release Opus's file registration
            // once the decoder exits. Bound cleanup if VLC gets stuck in shutdown.
            if (!terminalSince) terminalSince = nowTick;
            if (!exited && nowTick-terminalSince < 2000) return;
            KillTimer(wnd,RefreshTimer);
            closeHelper();
            if (registered) registerLock(L"");
        }
        // The host may synchronously resize or close the pane during WM_NOTIFY.
        if (state==Playing || state==Paused) reportVideoSize();
    }
};

static LRESULT CALLBACK procedure(HWND w, UINT msg, WPARAM wp, LPARAM lp) {
    auto p = reinterpret_cast<Pane*>(GetWindowLongPtrW(w,GWLP_USERDATA));
    if (msg == WM_NCCREATE) {
        p = new(std::nothrow) Pane;
        if (!p) return FALSE;
        p->wnd = w;
        const auto create = reinterpret_cast<const CREATESTRUCTW*>(lp);
        const auto flags = static_cast<DWORD>(reinterpret_cast<ULONG_PTR>(create->lpCreateParams));
        p->standalone = !(flags & (DVPCVF_Preview | DVPCVF_PlayDialog));
        SetWindowLongPtrW(w,GWLP_USERDATA,reinterpret_cast<LONG_PTR>(p));
    }
    if (!p) return DefWindowProcW(w,msg,wp,lp);
    switch (msg) {
    case WM_CREATE: return p->init() ? 0 : -1;
    case initialSizeReady: p->reportVideoSize(true); return 0;
    case DVPLUGINMSG_GETCAPABILITIES:
        // Opus needs this at creation to route keys to modeless viewer popups.
        return Pane::capabilities;
    case DVPLUGINMSG_KEYMSG:
    case DVPLUGINMSG_TRANSLATEACCEL: {
        const auto key = reinterpret_cast<const MSG*>(lp);
        return key && p->shortcut(key->message,key->wParam,key->lParam,key->hwnd);
    }
    case WM_KEYDOWN: case WM_KEYUP: if (p->shortcut(msg,wp,lp)) return 0; break;
    case DVPLUGINMSG_FULLSCREENFROMPREVIEW: return p->toggleFullscreen();
    case DVPLUGINMSG_MOUSEWHEEL:
        if (p->standalone) if (HWND d=panelDialog(w))
            return SendMessageW(GetParent(d),WM_MOUSEWHEEL,wp,lp);
        p->wheel(wp,lp); return 0;
    case WM_MOUSEWHEEL: return SendMessageW(GetParent(w),msg,wp,lp);
    case WM_CONTEXTMENU:
        if (p->standalone && panelDialog(w)) return 0;
        if (reinterpret_cast<HWND>(wp)==p->ab) {
            if (p->session) setValue(p->session->abCommand,2);
            return 0;
        }
        if (reinterpret_cast<HWND>(wp) == p->speed) { p->speedMenu(); return 0; }
        if (reinterpret_cast<HWND>(wp) == p->play || reinterpret_cast<HWND>(wp) == p->repeatButton || reinterpret_cast<HWND>(wp) == p->surface || reinterpret_cast<HWND>(wp) == w) {
            POINT at{GET_X_LPARAM(lp), GET_Y_LPARAM(lp)};
            if (at.x == -1 && at.y == -1) {
                RECT bounds{}; GetWindowRect(reinterpret_cast<HWND>(wp),&bounds);
                at = {(bounds.left+bounds.right)/2,(bounds.top+bounds.bottom)/2};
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
                    if(mediaKind(p->path.c_str())==MediaKind::Video) {
                        if(HMENU choices=CreatePopupMenu()){
                            for(UINT i=0;i<std::size(rendererNames);++i)
                                AppendMenuW(choices,MF_STRING,GpuId+i,rendererNames[i]);
                            CheckMenuRadioItem(choices,GpuId,GpuId+Hardware,GpuId+rendererPreference(),MF_BYCOMMAND);
                            if(!AppendMenuW(menu,MF_POPUP,reinterpret_cast<UINT_PTR>(choices),L"Video renderer (saved)"))
                                DestroyMenu(choices);
                        }
                    }
                    AppendMenuW(menu,MF_STRING,SettingsId,L"Viewer &settings...");
                    AppendMenuW(menu,MF_STRING,DiagnosticsId,L"&Report a problem / playback diagnostics...");
                }
                HWND owner=p->fullscreen ? p->fullscreen : w;
                HWND target=reinterpret_cast<HWND>(wp);
                if (IsChild(owner,target) && IsWindowEnabled(target)) SetFocus(target);
                else SetFocus(p->surface);
                UINT choice=TrackPopupMenuEx(menu,TPM_RETURNCMD | TPM_RIGHTBUTTON,at.x,at.y,owner,nullptr);
                DestroyMenu(menu);
                if (choice) SendMessageW(w,WM_COMMAND,choice,0);
            }
            return 0;
        }
        break;
    case WM_ERASEBKGND: if (!p->highContrast) return p->background(w,reinterpret_cast<HDC>(wp)); break;
    case WM_CTLCOLORSTATIC:
        if (!p->highContrast && (reinterpret_cast<HWND>(lp)==p->status || reinterpret_cast<HWND>(lp)==p->endTime)) {
            HDC dc=reinterpret_cast<HDC>(wp);
            SetTextColor(dc,transport::ink);
            SetBkColor(dc,transport::face);
            SetDCBrushColor(dc,transport::face);
            return reinterpret_cast<LRESULT>(GetStockObject(DC_BRUSH));
        }
        break;
    case WM_SETTINGCHANGE:
        p->updateContrast();
        RedrawWindow(p->fullscreen ? p->fullscreen : w,nullptr,nullptr,RDW_ERASE | RDW_INVALIDATE | RDW_ALLCHILDREN);
        break;
    case WM_SIZE: case WM_DPICHANGED_AFTERPARENT: case DVPLUGINMSG_RESIZE: p->layout(); return 0;
    case WM_DRAWITEM:
        if (wp == SegmentId || wp == SpeedId || wp == PreviousId || wp == PlayId || wp == StopId || wp == NextId || wp == RepeatId || wp == MuteId || wp == FullscreenId) {
            p->drawButton(*reinterpret_cast<DRAWITEMSTRUCT*>(lp)); return TRUE;
        }
        break;
    case WM_NOTIFY: {
        auto note = reinterpret_cast<NMHDR*>(lp);
        if (note && note->hwndFrom == p->tips && note->code == TTN_GETDISPINFOW) {
            GetWindowTextW(reinterpret_cast<HWND>(note->idFrom),p->tipText,_countof(p->tipText));
            HWND tool = reinterpret_cast<HWND>(note->idFrom);
            if (tool == p->speed) StringCchCopyW(p->tipText,_countof(p->tipText),p->ratePercent == 100 ?
                L"Choose playback speed" : L"Click for 1\u00D7; right-click for other speeds");
            if ((tool==p->status || tool==p->endTime) && p->showClock && !p->stopped)
                StringCchCopyW(p->tipText,_countof(p->tipText),L"Switch right clock between remaining and total time");
            if (tool==p->status && p->retryAvailable)
                StringCchCopyW(p->tipText,_countof(p->tipText),L"Click Retry or right-click the picture to report a problem");
            if (tool == p->play)
                StringCchCatW(p->tipText,_countof(p->tipText),L" (right-click for options)");
            reinterpret_cast<NMTTDISPINFOW*>(lp)->lpszText = p->tipText;
            return 0;
        }
        if (note && note->code == NM_CUSTOMDRAW && (note->hwndFrom == p->seek || note->hwndFrom == p->volume))
            return p->drawSlider(*reinterpret_cast<NMCUSTOMDRAW*>(lp));
        break;
    }
    case DVPLUGINMSG_LOADW: {
        if (!lp || mediaType(reinterpret_cast<LPCWSTR>(lp)) < 0) return FALSE;
        if (p->quickShowHost() && !preference(L"QuickShow",1,1)) {
            // Decline before opening media. Metadata handling is independent.
            if (!p->path.empty()) SendMessageW(w,DVPLUGINMSG_CLEAR,0,0);
            return FALSE;
        }
        const bool firstShow=p->standalone && !p->lastSelection && p->quickShowHost() &&
                             !IsWindowVisible(GetParent(w));
        p->load(reinterpret_cast<LPCWSTR>(lp));
        p->requestStandaloneKeys();
        // If identification got there first, notify while the frame is still
        // hidden. Never wait on I/O or the decoder in the host thread.
        if (firstShow) p->reportVideoSize(true,true);
        return TRUE;
    }
    case DVPLUGINMSG_GETPICSIZE:
    case DVPLUGINMSG_GETORIGINALPICSIZE:
    case DVPLUGINMSG_GETEFFECTIVEPICSIZE:
        if (!lp || !p->standaloneVideo()) return FALSE;
        *reinterpret_cast<LPSIZE>(lp)=p->pictureSize(msg==DVPLUGINMSG_GETPICSIZE);
        if (wp) *reinterpret_cast<int*>(wp)=0;
        return TRUE;
    case DVPLUGINMSG_GETIMAGEINFOW:
        if (lp && !p->path.empty()) {
            auto info = reinterpret_cast<LPVIEWERPLUGINFILEINFOW>(lp);
            if (p->standaloneVideo() && info->cbSize>=VIEWERPLUGINFILEINFOW_V1_SIZE)
                info->szImageSize=p->pictureSize(false);
            info->dwFlags = DVPFIF_CanReturnViewer | DVPFIF_CanReturnFileInfo;
            info->wMajorType = static_cast<WORD>(mediaType(p->path.c_str())); return TRUE;
        }
        return FALSE;
    case DVPLUGINMSG_CLEAR: case DVPLUGINMSG_CLEARFORDELETE:
        p->clearEditor();
        p->detachKeys();
        p->leaveFullscreen(false);
        p->stop(msg == DVPLUGINMSG_CLEARFORDELETE); p->path.clear();
        p->stopped = false; EnableWindow(p->stopButton,FALSE);
        p->clockLayout(false);
        caption(p->status,L""); EnableWindow(p->play,FALSE); EnableWindow(p->seek,FALSE); return TRUE;
    case DVPLUGINMSG_ISDLGMESSAGE: {
        auto key=reinterpret_cast<MSG*>(lp);
        if (routeSettings(static_cast<HWND>(GetPropW(w,paneSettings)),key)) return TRUE;
        return p->standalone && key && Pane::playbackKey(key->wParam) && key->hwnd==GetFocus() &&
               p->shortcut(key->message,key->wParam,key->lParam,key->hwnd);
    }
    case DVPLUGINMSG_PREVENTAUTOSIZE:
        // Let Opus apply its own QuickShow and standalone sizing preferences.
        return !p->standalone;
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
    case rendererChanged:
        if(p->session && !p->stopped && mediaKind(p->path.c_str())==MediaKind::Video &&
           (p->mode!=rendererPreference() || p->retryCpu))p->restartRenderer(false);
        return 0;
    case WM_COMMAND:
        if (LOWORD(wp) >= FirstRateId && LOWORD(wp) < FirstRateId+std::size(rates)) {
            p->changeRate(rates[LOWORD(wp)-FirstRateId]); return 0;
        }
        if (LOWORD(wp)==SettingsId) {
            if (p->quickShowHost()) {
                if (!showEditor(w)) MessageBeep(MB_ICONERROR);
            } else if (!showSettings(p->fullscreen ? p->fullscreen : GetAncestor(w,GA_ROOT),w)) MessageBeep(MB_ICONERROR);
            return 0;
        }
        if (LOWORD(wp)>=GpuId && LOWORD(wp)<=GpuId+Hardware) {
            savePreference(L"Renderer",LOWORD(wp)-GpuId);
            SendMessageW(w,rendererChanged,0,0);
            return 0;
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
        if (LOWORD(wp)==SegmentId && HIWORD(wp)==BN_CLICKED) {
            if (p->session && IsWindowEnabled(p->ab)) setValue(p->session->abCommand,1);
            return 0;
        }
        if (LOWORD(wp) == SpeedId && HIWORD(wp) == BN_CLICKED) {
            if (p->ratePercent == 100) p->speedMenu(); else p->changeRate(100);
            return 0;
        }
        if (LOWORD(wp) == FullscreenId) {
            KillTimer(w,ClickTimer);
            if (p->fullscreen || !p->standalone) return p->toggleFullscreen();
            // A new top-level popup takes focus and causes QuickShow to dismiss itself.
            // Menu-less standalone viewers can ignore the toolbar request. Use their
            // own maximize/restore command so Windows preserves placement and focus.
            if (HWND host=p->expandableHost())
                return PostMessageW(host,WM_SYSCOMMAND,IsZoomed(host) ? SC_RESTORE : SC_MAXIMIZE,0);
            NMHDR note{w,DVIEWERACTION_FULLSCREEN,DVPN_BUTTONACTION};
            SendMessageW(GetParent(w),WM_NOTIFY,note.idFrom,reinterpret_cast<LPARAM>(&note));
            return TRUE;
        }
        if ((LOWORD(wp)==StatusId || LOWORD(wp)==EndTimeId) && HIWORD(wp)==STN_CLICKED && p->showClock && !p->stopped) {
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
            p->setSeekPosition(0);
            p->clockLayout(true);
            caption(p->status,L"Stopped");
            caption(p->endTime,L"--:--");
            caption(p->play,L"Play");
            EnableWindow(p->play,TRUE);
            EnableWindow(p->stopButton,FALSE);
            EnableWindow(p->seek,FALSE);

        } else if (HIWORD(wp) == BN_CLICKED && LOWORD(wp) == PlayId && (p->stopped || p->retryAvailable)) {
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
            InvalidateRect(p->volume,nullptr,FALSE);
            savePreference(L"Mute",mute);
            if (p->session) setValue(p->session->mute,mute);
            caption(p->mute,mute ? L"Unmute" : L"Mute");
        }
        return 0;
    case WM_HSCROLL: {
        HWND slider = reinterpret_cast<HWND>(lp);
        LONG pos = static_cast<LONG>(SendMessageW(slider,TBM_GETPOS,0,0));
        if (slider == p->volume) {
            if (!p->volumeDragging) p->updateVolume(pos,LOWORD(wp)!=TB_THUMBTRACK);
        } else if (slider == p->seek && p->session) {
            // Keep native keyboard and accessibility notifications. ENDTRACK
            // repeats the previous position, and pointer input is handled above.
            if (!p->dragging && LOWORD(wp) != TB_THUMBTRACK && LOWORD(wp) != TB_ENDTRACK) {
                InvalidateRect(slider,nullptr,FALSE);
                p->queueSeek(pos);
            }
        }
        return 0;
    }
    case WM_DESTROY:
        p->detachKeys();
        p->clearEditor();
        if (HWND dialog=static_cast<HWND>(RemovePropW(w,paneSettings))) DestroyWindow(dialog);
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
    info->dwVersionHigh = MAKELONG(0,1); info->dwVersionLow = MAKELONG(3,2);
    info->uiMajorFileType = DVPMajorType_Movie;
    info->idPlugin = {0x609146a1,0xbcbd,0x4aca,{0x81,0x39,0xce,0xac,0xef,0x14,0xaf,0x08}};
    StringCchCopyW(info->lpszName,info->cchNameMax,L"VLC Media Viewer");
    StringCchCopyW(info->lpszDescription,info->cchDescriptionMax,L"VLC Media Viewer 1.0.2 Dev 3 with optional GPU rendering");
    std::wstring extensions = std::wstring(videoExts) + L";" + audioExts;
    StringCchCopyW(info->lpszHandleExts,info->cchHandleExtsMax,extensions.c_str());
    return TRUE;
}
EXPORT BOOL DVP_IdentifyFileW(HWND owner, LPWSTR path, LPVIEWERPLUGINFILEINFOW info, HANDLE abort) {
    int type = mediaType(path);
    if (!info || type < 0 || (info->dwFlags & DVPFIF_Thumbnail) ||
        (abort && WaitForSingleObject(abort,0) == WAIT_OBJECT_0)) return FALSE;
    if (!(info->dwFlags & DVPFIF_WantFileInfo) && !offerViewer(owner,path,type)) return FALSE;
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
    return showSettings(parent);
}
EXPORT BOOL DVP_ConfigureIsDialogMessageW(HWND dialog, LPMSG msg) {
    return routeSettings(dialog,msg);
}
EXPORT HWND DVP_CreateViewer(HWND parent, LPRECT r, DWORD flags) {
    if (!parent || !r) return nullptr;
    WNDCLASSW wc{}; wc.hInstance = module; wc.lpfnWndProc = procedure;
    wc.lpszClassName = windowClass; wc.hCursor = LoadCursorW(nullptr,IDC_ARROW);
    wc.hbrBackground = GetSysColorBrush(COLOR_BTNFACE);
    if (!RegisterClassW(&wc) && GetLastError() != ERROR_CLASS_ALREADY_EXISTS) return nullptr;
    wc.lpszClassName = fullscreenClass; wc.lpfnWndProc = Pane::fullProc;
    if (!RegisterClassW(&wc) && GetLastError() != ERROR_CLASS_ALREADY_EXISTS) return nullptr;
    return CreateWindowExW(0,windowClass,L"VLC Media Viewer",WS_CHILD|WS_VISIBLE|WS_CLIPCHILDREN|WS_CLIPSIBLINGS,
                           r->left,r->top,r->right-r->left,r->bottom-r->top,parent,nullptr,module,reinterpret_cast<LPVOID>(static_cast<ULONG_PTR>(flags)));
}
EXPORT void DVP_Uninit() {
    std::atomic_store(&pendingOpen,std::shared_ptr<OpeningSize>{});
    releaseMetadata();
    UnregisterClassW(fullscreenClass,module);
    UnregisterClassW(windowClass,module);
}

