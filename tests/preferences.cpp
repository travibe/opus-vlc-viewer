// Exercises real plugin dialogs on a separate, never activated Windows desktop.
#define wmain performanceEntry
#include "performance.cpp"
#undef wmain
#include "../renderer_health.h"
#include <thread>

static int failures;
static void check(bool ok, const char* what) {
    printf("%s %s\n", ok ? "PASS" : "FAIL", what);
    failures += !ok;
}
int wmain(int argc,wchar_t** argv) {
    try {
        require(argc==2,"pass DLL");
        RendererHealth health{};
        check(!health.missing(1,0,0,0,false) && !health.missing(4000,0,0,4,false),"audio-only bypass");
        check(!health.missing(5000,1000000,0,1,false) &&
              !health.missing(7000,1000000,0,3,false) &&
               health.missing(7600,1000000,0,3,false),"moving clock without pictures");
        check(!health.missing(8000,1000000,1,4,false) &&
              !health.missing(11000,1000000,4,7,false),"dark but decoded frames stay on GPU");
        check(!health.missing(12000,1000000,0,8,false) &&
              !health.missing(15000,1000000,0,15,true) &&
              !health.missing(18000,1000000,0,16,false) &&
              !health.missing(21000,1000000,0,16,false),"seek and stationary clock reset guard");
        auto name=L"OpusPrefsLab"+std::to_wstring(GetCurrentProcessId());
        HDESK desk=CreateDesktopW(name.c_str(),nullptr,nullptr,0,GENERIC_ALL,nullptr);
        require(desk && SetThreadDesktop(desk),"private desktop");
        Preferences prefs;
        for(auto path:{L"Software",L"Software\\OpusVlcViewer"}) {
            HKEY k{};
            require(!RegCreateKeyExW(HKEY_CURRENT_USER,path,0,nullptr,REG_OPTION_VOLATILE,
                KEY_ALL_ACCESS,nullptr,&k,nullptr),"private registry");
            RegCloseKey(k);
        }
        auto lib=LoadLibraryW(fs::absolute(argv[1]).c_str());
        require(lib!=nullptr,"load viewer");
        auto configure=reinterpret_cast<PFNDVPCONFIGURE>(GetProcAddress(lib,"DVP_Configure"));
        auto route=reinterpret_cast<PFNDVPCONFIGUREISDIALOGMESSAGEW>(GetProcAddress(lib,"DVP_ConfigureIsDialogMessageW"));
        auto create=reinterpret_cast<PFNDVPCREATEVIEWER>(GetProcAddress(lib,"DVP_CreateViewer"));
        auto done=reinterpret_cast<PFNDVPUNINIT>(GetProcAddress(lib,"DVP_Uninit"));
        require(configure&&route&&create&&done,"exports");
        auto identify=reinterpret_cast<PFNDVPIDENTIFYW>(GetProcAddress(lib,"DVP_IdentifyW"));
        require(identify!=nullptr,"identify");
        // Exercise bounded buffers on both sides of the documented 13.25
        // increase. These capacities are test values, not a host fingerprint.
        std::wstring firstList;
        for (UINT n : {256u,4096u}) {
            VIEWERPLUGININFOW info{};
            info.cbSize=n==256 ? VIEWERPLUGININFOW_V1_SIZE : sizeof(info);
            wchar_t label[64]{}, description[128]{};
            std::vector<wchar_t> list(n+1,L'!');
            info.lpszHandleExts=list.data(); info.cchHandleExtsMax=n;
            info.lpszName=label; info.cchNameMax=64;
            info.lpszDescription=description; info.cchDescriptionMax=128;
            require(identify(&info) && list[n]==L'!' && wcsnlen(list.data(),n)<n,"bounded identification");
            std::wstring exts=list.data();
            check((firstList.empty() || exts==firstList) && exts.find(L";.flac;.wav;")!=std::wstring::npos &&
                exts.find(L";.mpa")!=std::wstring::npos,"format list survives host capacity change");
            firstList=exts;
            check(wcsstr(description,L"1.0.2 Dev 3")!=nullptr,"host lists the release version correctly");
        }
        WNDCLASSW test{};
        test.lpszClassName=L"TestPrefsActivation";
        test.hInstance=GetModuleHandleW(nullptr);
        test.lpfnWndProc=[](HWND h,UINT msg,WPARAM wp,LPARAM lp)->LRESULT {
            if (msg==WM_MOUSEACTIVATE) return MA_ACTIVATEANDEAT;
            return DefWindowProcW(h,msg,wp,lp);
        };
        require(RegisterClassW(&test)!=0,"test class");
        HWND host=CreateWindowW(test.lpszClassName,L"Mock Preferences",WS_OVERLAPPEDWINDOW|WS_VISIBLE,0,0,650,450,nullptr,nullptr,nullptr,nullptr);
        HWND page=CreateWindowW(L"STATIC",L"Plugins",WS_CHILD|WS_VISIBLE,0,0,600,420,host,nullptr,nullptr,nullptr);
        HWND opener=CreateWindowW(L"BUTTON",L"Configure",WS_CHILD|WS_VISIBLE|WS_TABSTOP,8,8,90,22,page,nullptr,nullptr,nullptr);
        require(opener!=nullptr,"host");
        // Model Opus running Configure on a separate dialog thread. The
        // normal host pump discards WM_QUIT, so check it explicitly here.
        for(int action : {IDCANCEL,IDOK,0}) {
            bool quit=false, closed=false;
            std::thread worker([&] {
                if(!SetThreadDesktop(desk)) return;
                HWND w=configure(page,host,123);
                if(!w) return;
                PostMessageW(w,action ? WM_COMMAND : WM_CLOSE,action,0);
                const auto end=GetTickCount64()+1000;
                MSG msg{};
                while (GetTickCount64()<end) {
                    if (!PeekMessageW(&msg,nullptr,0,0,PM_REMOVE)) {
                        MsgWaitForMultipleObjectsEx(0,nullptr,10,QS_ALLINPUT,MWMO_INPUTAVAILABLE);
                        continue;
                    }
                    if (msg.message==WM_QUIT) { quit=msg.wParam==0; break; }
                    TranslateMessage(&msg);
                    DispatchMessageW(&msg);
                }
                closed=!IsWindow(w);
                if (!closed) DestroyWindow(w);
            });
            while(WaitForSingleObject(worker.native_handle(),0)==WAIT_TIMEOUT) pump(1);
            worker.join();
            check(quit && closed && IsWindowEnabled(host),"dedicated Configure loop exits and host remains usable");
        }
        auto open=[&]() {
            SetActiveWindow(host); SetFocus(opener);
            HWND w=configure(page,host,123); pump(2);
            require(w && IsWindowVisible(w) && GetDlgItem(w,215),"modeless window");
            return w;
        };
        HWND first=open();
        check(SendDlgItemMessageW(first,216,CB_GETCOUNT,0,0)==3 &&
              SendDlgItemMessageW(first,216,CB_GETCURSEL,0,0)==0,"three renderers, Standard by default");
        SendDlgItemMessageW(first,216,CB_SETCURSEL,2,0);
        check(GetWindow(first,GW_OWNER)==host && IsWindowEnabled(host),"modeless owner remains enabled");
        CheckDlgButton(first,201,BST_UNCHECKED);
        HWND second=configure(page,host,123);
        check(first==second && IsDlgButtonChecked(second,201)==BST_UNCHECKED,"second Configure reuses unsaved dialog");
        if(second!=first) DestroyWindow(second);
        SetActiveWindow(first); SetFocus(GetDlgItem(first,201));
        SendMessageW(first,WM_COMMAND,IDCANCEL,0);
        MSG unexpected{};
        check(PeekMessageW(&unexpected,nullptr,WM_QUIT,WM_QUIT,PM_REMOVE),"nested Configure loop exits even after owner re-enabled");
        pump(2);
        check(!IsWindow(first)&&IsWindowEnabled(host),"Cancel closes");
        check(GetActiveWindow()==host && GetFocus()==opener,"focus returned to Configure");
        HWND d=open();
        check(IsDlgButtonChecked(d,201)==BST_CHECKED,"Cancel discarded change");
        check(SendDlgItemMessageW(d,216,CB_GETCURSEL,0,0)==0,"Cancel preserves Standard");
        for(int mode : {1,2,0}){
            SendDlgItemMessageW(d,216,CB_SETCURSEL,mode,0);
            SendMessageW(d,WM_COMMAND,IDOK,0);
            d=open();
            check(SendDlgItemMessageW(d,216,CB_GETCURSEL,0,0)==mode,"renderer saved on OK");
        }
        CheckDlgButton(d,201,BST_UNCHECKED);
        SendDlgItemMessageW(d,215,CB_SETCURSEL,4,0);
        SendMessageW(d,WM_COMMAND,IDOK,0);
        d=open();
        check(IsDlgButtonChecked(d,201)==BST_UNCHECKED&&SendDlgItemMessageW(d,215,CB_GETCURSEL,0,0)==4,"OK saved both types of control");
        bool scoped=false,tab=false,escape=false;
        if(route) {
            MSG m{opener,WM_KEYDOWN,VK_RETURN,1};
            scoped=!route(d,&m)&&IsWindow(d);
            SetFocus(GetDlgItem(d,201));
            m={GetFocus(),WM_KEYDOWN,VK_TAB,1};
            tab=route(d,&m)&&GetFocus()==GetDlgItem(d,202);
            m={GetFocus(),WM_KEYDOWN,VK_ESCAPE,1};
            escape=route(d,&m)&&!IsWindow(d);
        }
        check(scoped&&tab&&escape,"SDK keyboard routing ignores host, handles Tab and Escape");
        if(IsWindow(d)) DestroyWindow(d);
        const DWORD before=GetGuiResources(GetCurrentProcess(),GR_USEROBJECTS);
        int lost=0;
        for(int i=0;i<60;++i) {
            HWND w=open();
            if(i%3==0) SendMessageW(w,WM_CLOSE,0,0);
            else SendMessageW(w,WM_COMMAND,i%3==1?IDCANCEL:IDOK,0);
            pump(1);
            require(!IsWindow(w)&&IsWindowEnabled(host),"close cycle");
            lost+=GetFocus()!=opener;
        }
        printf("Lost focus on %d of 60 closes\n",lost);
        check(!lost,"focus after X, Cancel and OK");
        check(GetGuiResources(GetCurrentProcess(),GR_USEROBJECTS)<=before+1,"no recurring USER object leak");
        d=open();
        SetActiveWindow(host); SetFocus(opener);
        SendMessageW(d,WM_CLOSE,0,0);
        check(GetFocus()==opener,"background close does not steal focus");
        d=open();
        EnableWindow(host,FALSE);
        SendMessageW(d,WM_CLOSE,0,0);
        check(PeekMessageW(&unexpected,nullptr,WM_QUIT,WM_QUIT,PM_REMOVE) && !unexpected.wParam,
              "nested Configure loop exits on same-thread close");
        check(!IsWindowEnabled(host),"host-owned disabled state preserved");
        EnableWindow(host,TRUE);
        // Windows owns a popup through the top-level window even when the
        // SDK passes a nested page. A repeated Configure must remain usable.
        d=open();
        SetActiveWindow(host);
        ShowWindow(d,SW_HIDE);
        auto restored=configure(page,host,123);
        pump(5);
        check(restored==d && IsWindowVisible(restored) && GetActiveWindow()==restored,
              "Configure restores a hidden settings dialog");
        SendMessageW(restored,WM_CLOSE,0,0);
        d=open();
        CheckDlgButton(d,201,BST_CHECKED);
        HWND oldPage=page;
        DestroyWindow(oldPage);
        page=CreateWindowW(L"STATIC",L"Plugins",WS_CHILD|WS_VISIBLE,0,0,600,420,host,nullptr,nullptr,nullptr);
        opener=CreateWindowW(L"BUTTON",L"Configure",WS_CHILD|WS_VISIBLE|WS_TABSTOP,8,8,90,22,page,nullptr,nullptr,nullptr);
        require(opener && page!=oldPage,"replacement page");
        auto current=open();
        check(current==d && IsDlgButtonChecked(current,201)==BST_CHECKED,
              "rebuilt page reconnects to one dialog with unsaved choices");
        SetActiveWindow(current);
        SetFocus(GetDlgItem(current,201));
        SendDlgItemMessageW(current,IDOK,BM_CLICK,0,0);
        pump(5);
        check(!IsWindow(d) && GetFocus()==opener && IsWindowEnabled(host),
              "OK leaves no orphan and returns to the current Configure button");
        if(IsWindow(d)) DestroyWindow(d);
        d=open();
        check(IsDlgButtonChecked(d,201)==BST_CHECKED,"reopen after OK retains edited choice");
        CheckDlgButton(d,201,BST_UNCHECKED);
        SendDlgItemMessageW(d,IDOK,BM_CLICK,0,0);
        // Exercise the nested control while it owns mouse capture.
        d=open();
        SendDlgItemMessageW(d,216,CB_SHOWDROPDOWN,TRUE,0);
        SendMessageW(d,WM_CLOSE,0,0);
        check(!IsWindow(d) && !GetCapture() && IsWindowEnabled(host),
              "closing with renderer list open releases capture");
        d=open();
        SendMessageW(d,WM_COMMAND,IDCANCEL,0);
        check(!IsWindow(d) && IsWindowEnabled(host),"reopen after dropdown close");
        // Simulate a Preferences host hiding the modeless plugin window
        // during Apply/Cancel. The host waits for the returned HWND to die.
        // Only the host owns the Lister's checkmark and X.
        HWND lister=CreateWindowW(L"STATIC",L"Test Lister",WS_OVERLAPPEDWINDOW|WS_VISIBLE,
            0,0,400,200,nullptr,nullptr,nullptr,nullptr);
        require(lister!=nullptr,"lister");
        for (int action : {IDOK,IDCANCEL}) {
            HWND command=CreateWindowW(L"BUTTON",L"Host action",WS_CHILD|WS_VISIBLE,0,0,60,20,
                lister,reinterpret_cast<HMENU>(static_cast<INT_PTR>(action)),nullptr,nullptr);
            require(command!=nullptr,"host button");
            d=open();
            CheckDlgButton(d,201,BST_CHECKED);
            SetActiveWindow(lister);
            SetFocus(command);
            MSG hostKey{command,WM_KEYDOWN,VK_RETURN,1};
            check(!route(d,&hostKey) && IsWindow(d),"title bar input belongs to host");
            ShowWindow(d,SW_HIDE);
            MSG stale{GetDlgItem(d,201),WM_KEYDOWN,VK_TAB,1};
            check(!route(d,&stale),"hidden popup ignores queued dialog keys");
            pump(12);
            check(!IsWindow(d),"explicitly dismissed popup releases configuration handle");
            check(IsWindowEnabled(host) && IsWindowEnabled(lister) && GetFocus()==command,
                  "host action retains focus and enabled state");
            if(IsWindow(d)) DestroyWindow(d);
            DestroyWindow(command);
            d=open();
            check(IsDlgButtonChecked(d,201)==BST_UNCHECKED,"reopen after host action preserves last saved value");
            SendMessageW(d,WM_CLOSE,0,0);
        }
        DestroyWindow(lister);
        d=open();
        ShowWindow(host,SW_MINIMIZE);
        pump(10);
        ShowWindow(host,SW_RESTORE);
        check(IsWindow(d) && IsWindowVisible(d),"owner minimization is not dismissal");
        SendMessageW(d,WM_CLOSE,0,0);
        pump(2);
        RECT rect{0,0,600,400};
        // Standalone host model. No real file is opened before the delayed start timer.
        HWND standaloneView=create(host,&rect,0);
        require(standaloneView!=nullptr,"standalone viewer");
        check(!SendMessageW(standaloneView,DVPLUGINMSG_PREVENTAUTOSIZE,0,0),"standalone allows Opus autosize");
        auto forward=[](HWND view,HWND target,WPARAM key,UINT route=DVPLUGINMSG_KEYMSG) {
            MSG m{target,WM_KEYDOWN,key,1};
            return SendMessageW(view,route,0,reinterpret_cast<LPARAM>(&m));
        };
        SetFocus(host);
        check(!forward(standaloneView,host,'M'),"inactive viewer ignores host playback keys");
        SIZE picture{};
        check(!SendMessageW(standaloneView,DVPLUGINMSG_GETPICSIZE,0,reinterpret_cast<LPARAM>(&picture)),
              "no standalone size before LOAD");
        wchar_t sample[]=L"standalone-test.mp4";
        require(SendMessageW(standaloneView,DVPLUGINMSG_LOADW,0,reinterpret_cast<LPARAM>(sample))!=0,"queue standalone file");
        SetFocus(host);
        check(forward(standaloneView,host,'M') && forward(standaloneView,host,'M',DVPLUGINMSG_TRANSLATEACCEL),
              "standalone host can route playback keys without focus stealing");
        check(SendMessageW(standaloneView,DVPLUGINMSG_GETPICSIZE,0,reinterpret_cast<LPARAM>(&picture)) &&
              picture.cx==640 && picture.cy>360,"pending size includes controls");
        check(SendMessageW(standaloneView,DVPLUGINMSG_GETORIGINALPICSIZE,0,reinterpret_cast<LPARAM>(&picture)) &&
              picture.cx==640 && picture.cy==360,"pending raw size excludes controls");
        auto muteText=[&]() {
            wchar_t label[32]{};
            GetWindowTextW(GetDlgItem(standaloneView,102),label,32);
            return std::wstring(label);
        };
        const auto originalMute=muteText();
        auto queued=[](HWND target,WPARAM key,LPARAM flags=1) {
            MSG msg{};
            require(PostMessageW(target,WM_KEYDOWN,key,flags) &&
                    PeekMessageW(&msg,target,WM_KEYDOWN,WM_KEYDOWN,PM_REMOVE),"queue shortcut");
            if (msg.message==WM_COMMAND && key=='M') DispatchMessageW(&msg);
            return msg;
        };
        SetActiveWindow(host);
        SetFocus(host);
        check(queued(host,'M').message==WM_COMMAND && muteText()!=originalMute && GetFocus()==host,
              "queued host M toggles once");
        queued(host,'M',1LL<<30);
        check(muteText()!=originalMute,"held M ignores auto-repeat");
        check(forward(standaloneView,host,'M',DVPLUGINMSG_ISDLGMESSAGE) && muteText()==originalMute,
              "standalone dialog-message path restores mute");
        const auto step=queued(host,'E'),full=queued(host,'F');
        check(step.hwnd==standaloneView && step.message==WM_COMMAND && step.wParam==171 &&
              full.hwnd==standaloneView && full.message==WM_COMMAND && full.wParam==113,
              "step and fullscreen target only this viewer");
        auto expand=[&](UINT requested){
            DispatchMessageW(&full);
            MSG command{};
            return PeekMessageW(&command,host,WM_SYSCOMMAND,WM_SYSCOMMAND,PM_REMOVE) &&
                   command.wParam==requested && command.hwnd==host;
        };
        check(expand(SC_MAXIMIZE),"windowed standalone asks its own host to maximize");
        ShowWindow(host,SW_MAXIMIZE);
        check(expand(SC_RESTORE),"maximized standalone asks its own host to restore");
        ShowWindow(host,SW_RESTORE);
        SetFocus(host);
        check(queued(host,VK_SPACE).message==WM_KEYDOWN && queued(host,VK_ESCAPE).message==WM_KEYDOWN &&
              queued(host,VK_LEFT).message==WM_KEYDOWN && queued(host,VK_RIGHT).message==WM_KEYDOWN &&
              queued(host,'X').message==WM_KEYDOWN,"unrelated messages are unchanged");
        for (int key : {VK_SPACE,VK_ESCAPE,VK_LEFT,VK_RIGHT,VK_TAB})
            check(!forward(standaloneView,host,key),"host keeps trigger, dismissal and navigation");
        SetFocus(opener);
        check(!forward(standaloneView,opener,'F') && !forward(standaloneView,host,'M'),"host controls keep keyboard input");
        check(queued(opener,'M').message==WM_KEYDOWN,"unrelated control keeps M");
        auto panel=[&](){
            HWND view=GetDlgItem(standaloneView,490);
            return view ? GetWindow(view,GW_CHILD) : nullptr;
        };
        auto panelKey=[&](WPARAM key){
            MSG message=queued(GetFocus(),key);
            if (message.message==WM_COMMAND || message.message==WM_KEYDOWN) return false;
            DispatchMessageW(&message);
            return true;
        };
        SetFocus(host);
        SendMessageW(standaloneView,WM_COMMAND,172,0);
        HWND inside=panel();
        require(inside && GetDlgItem(inside,201),"standalone settings");
        check(IsDlgButtonChecked(inside,205)==BST_CHECKED,"QuickShow enabled by default");
        CheckDlgButton(inside,205,BST_UNCHECKED);
        check(IsChild(standaloneView,inside) && GetActiveWindow()==host &&
              GetFocus()==GetDlgItem(inside,201),"settings stays inside active preview");
        SendMessageW(standaloneView,WM_COMMAND,172,0);
        check(panel()==inside,"repeated open uses one panel");
        check(panelKey(VK_TAB) && GetFocus()==GetDlgItem(inside,202),"inline settings Tab");
        HWND drop=GetDlgItem(inside,215);
        SetFocus(drop);
        SendMessageW(drop,CB_SHOWDROPDOWN,TRUE,0);
        check(panelKey(VK_ESCAPE) && panel()==inside && !SendMessageW(drop,CB_GETDROPPEDSTATE,0,0),
              "Escape closes dropdown before panel");
        check(panelKey(VK_ESCAPE) && !panel() && GetActiveWindow()==host && GetFocus()==host &&
              !GetPropW(standaloneView,L"OpusVlcViewer.Settings"),"inline Escape returns to host");
        SendMessageW(standaloneView,WM_COMMAND,172,0);
        require(panel()!=nullptr,"reopen settings");
        check(IsDlgButtonChecked(panel(),205)==BST_CHECKED,"Escape preserves QuickShow setting");
        SendMessageW(panel(),WM_COMMAND,IDOK,0);
        check(!panel() && IsWindow(standaloneView) && GetFocus()==host,"inline settings OK restores host focus");
        MoveWindow(standaloneView,0,0,260,190,TRUE);
        SendMessageW(standaloneView,WM_COMMAND,170,0);
        inside=panel();
        require(inside && GetDlgItem(inside,301),"inline report");
        HWND viewport=GetParent(inside);
        check(GetActiveWindow()==host && GetFocus()==GetDlgItem(inside,301),"report editor focused inside host");
        check((GetWindowLongPtrW(viewport,GWL_STYLE)&(WS_HSCROLL|WS_VSCROLL))==(WS_HSCROLL|WS_VSCROLL),
              "both scrollbars available on tiny host");
        SendMessageW(viewport,WM_VSCROLL,SB_PAGEDOWN,0);
        check(GetScrollPos(viewport,SB_VERT)>0,"small panel scrolls");
        SetDlgItemTextW(inside,301,L"abc");
        SendDlgItemMessageW(inside,301,EM_SETSEL,2,2);
        check(panelKey(VK_LEFT) && LOWORD(SendDlgItemMessageW(inside,301,EM_GETSEL,0,0))==1,
              "left arrow edits report instead of switching");
        check(panelKey('M') && panelKey('E') && panelKey('F') && panelKey(VK_SPACE) &&
              muteText()==originalMute && panel()==inside,"typed shortcuts stay in report");
        MSG character{};
        HWND edit=GetDlgItem(inside,301);
        while (PeekMessageW(&character,edit,WM_CHAR,WM_CHAR,PM_REMOVE)) {
            if (character.message!=WM_CHAR) DispatchMessageW(&character);
        }
        check(GetWindowTextLengthW(edit)==7,"report receives all four translated characters when host consumes WM_CHAR");
        SendMessageW(inside,WM_COMMAND,303,0);
        check(IsWindowVisible(GetDlgItem(inside,307)) && panelKey(VK_ESCAPE) &&
              !IsWindowVisible(GetDlgItem(inside,307)) && panel()==inside,"cancel save without dropping report");
        SendMessageW(inside,WM_COMMAND,304,0);
        check(IsWindowVisible(GetDlgItem(inside,309)) && panelKey(VK_ESCAPE) &&
              !IsWindowVisible(GetDlgItem(inside,309)) && panel()==inside,"cancel browser prompt without leaving viewer");
        check(panelKey(VK_ESCAPE) && !panel() && GetFocus()==host,"dismiss report and restore host focus");
        SendMessageW(standaloneView,WM_COMMAND,172,0);
        CheckDlgButton(panel(),205,BST_UNCHECKED);
        SendMessageW(panel(),WM_COMMAND,IDOK,0);
        auto loadSample=[&](HWND w){return SendMessageW(w,DVPLUGINMSG_LOADW,0,reinterpret_cast<LPARAM>(sample));};
        auto identifyFile=reinterpret_cast<PFNDVPIDENTIFYFILEW>(GetProcAddress(lib,"DVP_IdentifyFileW"));
        WNDCLASSW frame{};
        frame.lpszClassName=L"dopus.viewpicframe";
        frame.hInstance=GetModuleHandleW(nullptr);
        frame.lpfnWndProc=DefWindowProcW;
        require(identifyFile && RegisterClassW(&frame),"test viewer class");
        HWND quickHost=CreateWindowW(frame.lpszClassName,L"",WS_POPUP,0,0,600,400,
                                    nullptr,nullptr,frame.hInstance,nullptr);
        require(quickHost!=nullptr,"test QuickShow host");
        auto offers=[&](HWND owner,DWORD flags,LPWSTR file,DWORD want){
            VIEWERPLUGINFILEINFOW info{};info.cbSize=sizeof(info);info.dwFlags=flags;
            return identifyFile(owner,file,&info,nullptr) && (info.dwFlags & want);
        };
        wchar_t audio[]=L"opt-out.flac";
        check(!offers(quickHost,0,sample,DVPFIF_CanReturnViewer) &&
              !offers(quickHost,0,audio,DVPFIF_CanReturnViewer),"opt-out before viewer selection");
        check(offers(quickHost,DVPFIF_WantFileInfo,sample,DVPFIF_CanReturnFileInfo) &&
              offers(quickHost,DVPFIF_WantFileInfo,audio,DVPFIF_CanReturnFileInfo),"QuickShow opt-out preserves metadata");
        check(offers(host,0,sample,DVPFIF_CanReturnViewer),"ordinary window still offered viewer");
        HWND strip=CreateWindowW(L"msctls_statusbar32",nullptr,WS_CHILD,0,0,0,0,quickHost,nullptr,frame.hInstance,nullptr);
        check(strip && offers(quickHost,0,sample,DVPFIF_CanReturnViewer),"Opus standalone still offered viewer");
        DestroyWindow(quickHost);
        UnregisterClassW(frame.lpszClassName,frame.hInstance);
        check(!loadSample(standaloneView),"opted out QuickShow declines media");
        HWND previewTest=create(host,&rect,DVPCVF_Preview);
        check(previewTest && loadSample(previewTest),"embedded viewer unaffected by QuickShow opt-out");
        DestroyWindow(previewTest);
        HMENU menu=CreateMenu();
        SetMenu(host,menu);
        check(loadSample(standaloneView)!=0,"regular viewer with menu unaffected by opt-out");
        SetMenu(host,nullptr);
        DestroyMenu(menu);
        HWND status=CreateWindowW(L"msctls_statusbar32",nullptr,WS_CHILD,0,0,0,0,host,nullptr,nullptr,nullptr);
        check(status && loadSample(standaloneView),"regular viewer with status bar unaffected by opt-out");
        DestroyWindow(status);
        SendMessageW(standaloneView,WM_COMMAND,172,0);
        check(IsDlgButtonChecked(panel(),205)==BST_UNCHECKED,"opt-out persisted");
        CheckDlgButton(panel(),205,BST_CHECKED);
        SendMessageW(panel(),WM_COMMAND,IDOK,0);
        check(loadSample(standaloneView)!=0,"QuickShow can be re-enabled");
        SendMessageW(standaloneView,WM_COMMAND,172,0);
        HWND stale=panel();
        SendMessageW(standaloneView,DVPLUGINMSG_CLEAR,0,0);
        check(stale && !IsWindow(stale) && !panel(),"clear also closes inline editor");
        SetFocus(host);
        check(queued(host,'M').message==WM_KEYDOWN,"standalone filter removed on clear");
        check(muteText()==originalMute && !SendMessageW(standaloneView,DVPLUGINMSG_GETPICSIZE,0,reinterpret_cast<LPARAM>(&picture)),
              "clear removes host input and sizing");
        DestroyWindow(standaloneView);
        HWND pane=create(host,&rect,DVPCVF_Preview);
        require(pane!=nullptr,"pane");
        HWND screenButton=GetDlgItem(pane,113);
        HWND video=GetDlgItem(pane,0);
        require(video && screenButton,"fullscreen controls");
        check((GetClassLongPtrW(video,GCL_STYLE)&CS_DBLCLKS)!=0,"video surface receives double clicks");
        auto dbl=[&](){
            SendMessageW(video,WM_LBUTTONDBLCLK,MK_LBUTTON,MAKELPARAM(10,10));
            SendMessageW(video,WM_LBUTTONUP,0,MAKELPARAM(10,10));
        };
        dbl();
        check(GetParent(video)==pane,"ordinary unassigned double click stays in pane");
        SendMessageW(screenButton,BM_CLICK,0,0);
        check(GetParent(video)!=pane && GetParent(video)==GetParent(screenButton),"fullscreen button moves with video");
        dbl();
        check(GetParent(video)==pane && GetParent(screenButton)==pane,"double click exits after stop");
        auto bindDouble=[](DWORD action){
            require(RegSetKeyValueW(HKEY_CURRENT_USER,L"Software\\OpusVlcViewer",L"DoubleClick",
                    REG_DWORD,&action,sizeof(action))==ERROR_SUCCESS,"set test double click");
        };
        bindDouble(2);
        dbl();
        check(GetParent(video)!=pane,"configured double click enters fullscreen");
        dbl();
        check(GetParent(video)==pane,"configured double click restores pane");
        bindDouble(0);
        check(SendMessageW(pane,DVPLUGINMSG_PREVENTAUTOSIZE,0,0)!=0,"embedded sizing unchanged");
        SetFocus(host);
        check(!forward(pane,host,'M'),"embedded viewer leaves Lister shortcuts alone");
        for (int id : {103,104}) {
            HWND bar=GetDlgItem(pane,id);
            require(bar!=nullptr,"bar");
            EnableWindow(bar,TRUE);
            const auto click=MAKELPARAM(HTCLIENT,WM_LBUTTONDOWN);
            check(SendMessageW(bar,WM_MOUSEACTIVATE,reinterpret_cast<WPARAM>(host),click)==MA_ACTIVATE,
                  "first left click reaches inactive slider");
            SetCapture(opener);
            SendMessageW(bar,WM_LBUTTONDOWN,MK_LBUTTON,MAKELPARAM(15,10));
            check(GetCapture()==opener,"host drag keeps capture");
            ReleaseCapture();
            check(SendMessageW(bar,WM_MOUSEACTIVATE,reinterpret_cast<WPARAM>(host),
                  MAKELPARAM(HTCLIENT,WM_RBUTTONDOWN))==MA_ACTIVATEANDEAT,"leave other activation to host");
        }
        // Opus queries capabilities before the user opens any settings popup.
        const auto caps=SendMessageW(pane,DVPLUGINMSG_GETCAPABILITIES,0,0);
        const bool dialogs=(caps & VPCAPABILITY_HASDIALOGS)!=0;
        check(dialogs,"viewer requests dialog keyboard messages at creation");
        auto dialogKey=[&](HWND target,WPARAM key) {
            MSG m{target,WM_KEYDOWN,key,1};
            return dialogs && SendMessageW(pane,DVPLUGINMSG_ISDLGMESSAGE,0,reinterpret_cast<LPARAM>(&m));
        };
        check(!dialogKey(opener,VK_ESCAPE),"no popup leaves host keys alone");
        auto popup=[&](){
            SendMessageW(pane,WM_COMMAND,172,0);
            return static_cast<HWND>(GetPropW(pane,L"OpusVlcViewer.Settings"));
        };
        d=popup();
        check(d&&IsWindow(d)&&popup()==d&&IsDlgButtonChecked(d,201)==BST_UNCHECKED,"pane settings shares preferences and reuses dialog");
        if(d) {
            check(!dialogKey(opener,VK_ESCAPE)&&IsWindow(d),"popup ignores host Escape");
            SetActiveWindow(d);
            SetFocus(GetDlgItem(d,201));
            check(dialogKey(GetFocus(),VK_TAB)&&GetFocus()==GetDlgItem(d,202),"pane Tab advances focus");
            CheckDlgButton(d,201,BST_CHECKED);
            check(dialogKey(GetFocus(),VK_ESCAPE)&&!IsWindow(d)&&!GetPropW(pane,L"OpusVlcViewer.Settings"),
                "pane Escape and cleanup");
            check(!PeekMessageW(&unexpected,nullptr,WM_QUIT,WM_QUIT,PM_REMOVE),"pane dismissal never quits host loop");
            if(IsWindow(d)) DestroyWindow(d);
            require(SendMessageW(pane,WM_COMMAND,113,0)!=0,"enter fullscreen");
            d=popup();
            check(d && GetWindow(d,GW_OWNER)!=host,"fullscreen owner");
            check(IsDlgButtonChecked(d,201)==BST_UNCHECKED,"pane Escape discarded changes");
            HWND fullscreen=GetWindow(d,GW_OWNER);
            SetActiveWindow(d);
            SetFocus(GetDlgItem(d,215));
            SendDlgItemMessageW(d,215,CB_SHOWDROPDOWN,TRUE,0);
            require(SendDlgItemMessageW(d,215,CB_GETDROPPEDSTATE,0,0)!=0,"dropdown opened");
            if (!dialogKey(GetFocus(),VK_ESCAPE)) SendMessageW(GetFocus(),WM_KEYDOWN,VK_ESCAPE,1);
            check(IsWindow(d)&&!SendDlgItemMessageW(d,215,CB_GETDROPPEDSTATE,0,0),
                "first Escape dismisses only the open dropdown");
            check(dialogKey(GetFocus(),VK_ESCAPE)&&!IsWindow(d)&&IsWindow(fullscreen)&&
                !GetPropW(pane,L"OpusVlcViewer.Settings"),"next Escape closes settings and preserves fullscreen");
            if(IsWindow(d)) DestroyWindow(d);
            d=popup();
            require(d&&IsWindow(d),"reopen in fullscreen");
            require(SendMessageW(pane,WM_COMMAND,113,0)!=0,"exit fullscreen");
            check(!IsWindow(d) && !GetPropW(pane,L"OpusVlcViewer.Settings"),"fullscreen close cleans up settings");
            d=popup();
            check(d && IsWindow(d),"reopen after fullscreen");
        }
        DestroyWindow(pane);
        check(!IsWindow(d),"closing pane cleans up popup");
        d=open();
        DestroyWindow(host);
        check(!IsWindow(d),"destroying host cleans up dialog");
        done(); FreeLibrary(lib);
        return failures ? 1 : 0;
    } catch (const std::exception& e) {fprintf(stderr,"%s %lu\n",e.what(),GetLastError());return 2;}
}
