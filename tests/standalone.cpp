// Exercise the real viewer and helper in a standalone SDK host, never the live Lister.
// Pass the DLL and a silent MP4 with a red center and a silent MKV with a blue center.
#define wmain performanceEntry
#include "performance.cpp"
#undef wmain

static int sizeChanges;
static SIZE lastSize;
static LRESULT CALLBACK testHost(HWND w,UINT msg,WPARAM wp,LPARAM lp) {
    if (msg==WM_NOTIFY && lp && reinterpret_cast<NMHDR*>(lp)->code==DVPN_SIZECHANGE) {
        ++sizeChanges;
        lastSize=reinterpret_cast<DVPNMSIZECHANGE*>(lp)->szSize;
        return 0;
    }
    return DefWindowProcW(w,msg,wp,lp);
}

int wmain(int argc,wchar_t** argv) {
    try {
        const bool burstOnly=argc==6 && !wcscmp(argv[5],L"--burst");
        require(argc==5 || burstOnly,"usage: standalone.exe viewer.dll red.mp4 blue.mkv 0|2");
        const bool gpu = !wcscmp(argv[4],L"2");
        require(gpu || !wcscmp(argv[4],L"0"),"invalid renderer");
        // DWM composition can fail on a private desktop. Use an invisible,
        // non-activating host on the current desktop for both modes.
        require(SUCCEEDED(CoInitialize(nullptr)),"COM");
        Preferences prefs;
        Job job;
        HKEY settings{};
        require(!RegCreateKeyExW(HKEY_CURRENT_USER,L"Software\\OpusVlcViewer",0,nullptr,REG_OPTION_VOLATILE,
            KEY_ALL_ACCESS,nullptr,&settings,nullptr),"isolated settings");
        DWORD mode=gpu ? 2 : 0;
        require(!RegSetValueExW(settings,L"Renderer",0,REG_DWORD,reinterpret_cast<BYTE*>(&mode),sizeof mode),"renderer");
        RegCloseKey(settings);
        HMODULE lib=LoadLibraryW(fs::absolute(argv[1]).c_str());
        require(lib,"DLL");
        auto create=reinterpret_cast<PFNDVPCREATEVIEWER>(GetProcAddress(lib,"DVP_CreateViewer"));
        auto done=reinterpret_cast<PFNDVPUNINIT>(GetProcAddress(lib,"DVP_Uninit"));
        require(create && done,"exports");
        std::wstring path=fs::absolute(argv[2]).wstring();
        std::wstring next=fs::absolute(argv[3]).wstring();
        Canvas canvas;
        WNDCLASSW wc{};
        wc.lpszClassName=L"OpusVlcSizeHost";
        wc.lpfnWndProc=testHost;
        wc.hInstance=GetModuleHandleW(nullptr);
        require(RegisterClassW(&wc)!=0,"size host class");
        puts("run,dismiss,create_load_ms,first_frame_ms,controls_ms,switch_call_ms,switch_frame_ms,switch_controls_ms,close_ms,exclusive_ms,helpers");
        for(int i=0;!burstOnly && i<18;++i) {
            const int dismiss=i<10 ? 0 : (i%2 ? 45 : 5);
            const auto before=job.stats().TotalProcesses;
            sizeChanges=0;
            HWND host=CreateWindowExW(WS_EX_NOACTIVATE,wc.lpszClassName,L"Standalone",WS_POPUP,0,0,680,400,nullptr,nullptr,wc.hInstance,nullptr);
            require(host,"host");
            RECT bounds{0,0,680,400};
            double t=ms();
            HWND pane=create(host,&bounds,0);
            require(pane && SendMessageW(pane,DVPLUGINMSG_LOADW,0,reinterpret_cast<LPARAM>(path.data())),"open");
            double opened=ms()-t, marker=-1, controls=-1;
            HWND surface=GetDlgItem(pane,0), bar=GetDlgItem(pane,103);
            require(surface && bar,"controls");
            auto waitForPlayback = [&](double at,bool blue,double& frame,double& ready) {
                do {
                    pump(1);
                    if (ready<0 && IsWindowEnabled(bar)) ready=ms()-at;
                    if (frame<0) {
                        if (gpu) {
                            // GPU is a displayed-frame counter, not a screen capture.
                            if (SendMessageW(surface,WM_APP+174,0,0)>0) frame=ms()-at;
                        } else {
                            const bool red=canvas.draw(surface,true);
                            RECT r{}; GetClientRect(surface,&r);
                            const auto c=GetPixel(canvas.dc,r.right/2,r.bottom/2);
                            if (blue ? GetBValue(c)>150 && GetRValue(c)<80 && GetGValue(c)<80 : red)
                                frame=ms()-at;
                        }
                    }
                    if(ready>=0 && frame>=0) break;
                } while(ms()-at<5000);
                require(ready>=0 && frame>=0,"start timeout");
                SIZE picture{};
                require(sizeChanges==(blue?2:1) && lastSize.cx>0 && lastSize.cy>0,"one size update per selection");
                require(SendMessageW(pane,DVPLUGINMSG_GETEFFECTIVEPICSIZE,0,reinterpret_cast<LPARAM>(&picture)) &&
                        picture.cx==lastSize.cx && picture.cy<lastSize.cy,"effective size excludes toolbar");
                if (!i) fprintf(stderr,"video %ld x %ld, client %ld x %ld\n",picture.cx,picture.cy,lastSize.cx,lastSize.cy);
                if (gpu && SendMessageW(surface,WM_APP+188,0,0)!=-1) {
                    fprintf(stderr,"DComp=%08lx buffer=%ld frames=%ld helper count=%lu elapsed=%.2f\n",
                        DWORD(SendMessageW(surface,WM_APP+173,0,0)), LONG(SendMessageW(surface,WM_APP+188,0,0)),
                        LONG(SendMessageW(surface,WM_APP+174,0,0)),job.stats().TotalProcesses-before,ms()-at);
                    throw std::runtime_error("unexpected software fallback");
                }
            };
            double switching=-1, second=-1, secondReady=-1;
            if(dismiss) pump(dismiss);
            else {
                waitForPlayback(t,false,marker,controls);
                const double change=ms();
                require(SendMessageW(pane,DVPLUGINMSG_LOADW,0,reinterpret_cast<LPARAM>(next.data())),"switch");
                switching=ms()-change;
                waitForPlayback(change,true,second,secondReady);
            }
            double start=ms();
            SendMessageW(pane,DVPLUGINMSG_CLEAR,0,0);
            DestroyWindow(host);
            const double closed=ms()-start;
            HANDLE file=INVALID_HANDLE_VALUE;
            do {
                file=CreateFileW((dismiss ? path : next).c_str(),GENERIC_READ,0,nullptr,OPEN_EXISTING,0,nullptr);
                if(file!=INVALID_HANDLE_VALUE) break;
                pump(1);
            } while(ms()-start<1500);
            require(file!=INVALID_HANDLE_VALUE,"file still held");
            const double exclusive=ms()-start;
            CloseHandle(file);
            job.drained();
            printf("%d,%d,%.3f,%.3f,%.3f,%.3f,%.3f,%.3f,%.3f,%.3f,%lu\n",i,dismiss,opened,marker,controls,switching,second,secondReady,closed,exclusive,job.stats().TotalProcesses-before);
            fflush(stdout);
        }
        // Hold an arrow key equivalent: repeated file loads before playback.
        HWND host=CreateWindowExW(WS_EX_NOACTIVATE,L"STATIC",L"Burst",WS_POPUP,0,0,680,400,nullptr,nullptr,nullptr,nullptr);
        RECT bounds{0,0,680,400};
        HWND pane=create(host,&bounds,0);
        require(host && pane,"burst viewer");
        const auto before=job.stats().TotalProcesses;
        double slowest=0, last=0;
        for(int i=0;i<21;++i) {
            last=ms();
            require(SendMessageW(pane,DVPLUGINMSG_LOADW,0,reinterpret_cast<LPARAM>((i%2?next:path).data())),"burst load");
            slowest=std::max(slowest,ms()-last);
            if(i<20) pump(30);
        }
        const HWND surface=GetDlgItem(pane,0);
        const auto ready=[&] {
            return gpu ? SendMessageW(surface,WM_APP+174,0,0)>0 : canvas.draw(surface,true);
        };
        while(!ready() && ms()-last<5000) pump(2);
        require(ready() && (!gpu || SendMessageW(surface,WM_APP+188,0,0)==-1),"final frame");
        fprintf(stderr,"21-file burst: %lu helpers, max load %.2f ms, final frame %.2f ms\n",
                job.stats().TotalProcesses-before,slowest,ms()-last);
        DestroyWindow(host);
        job.drained();
        done(); FreeLibrary(lib); CoUninitialize();
        return 0;
    } catch(const std::exception& e) { fprintf(stderr,"FAIL %s (%lu)\n",e.what(),GetLastError());return 1; }
}
