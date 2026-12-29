// Exercise the real viewer and helper in a standalone SDK host, never the live Lister.
// Pass the DLL and a silent MP4 with a red center and a silent MKV with a blue center.
#define wmain performanceEntry
#include "performance.cpp"
#undef wmain

static int sizeChanges;
static SIZE lastSize;
static double firstSizeAt;
static LRESULT CALLBACK testHost(HWND w,UINT msg,WPARAM wp,LPARAM lp) {
    if (msg==WM_NOTIFY && lp && reinterpret_cast<NMHDR*>(lp)->code==DVPN_SIZECHANGE) {
        if (!sizeChanges) firstSizeAt=ms();
        ++sizeChanges;
        lastSize=reinterpret_cast<DVPNMSIZECHANGE*>(lp)->szSize;
        return 0;
    }
    return DefWindowProcW(w,msg,wp,lp);
}

int wmain(int argc,wchar_t** argv) {
    try {
        const bool burstOnly=argc==6 && !wcscmp(argv[5],L"--burst");
        const bool opening=argc==6 && !wcscmp(argv[5],L"--opening");
        const bool quick=argc==6 && !wcscmp(argv[5],L"--quickshow");
        const bool inspect=argc==6 && !wcscmp(argv[5],L"--sizes");
        require(argc==5 || burstOnly || opening || quick || inspect,"usage: standalone.exe viewer.dll red.mp4 blue.mkv 0|2 [--burst|--opening|--quickshow|--sizes]");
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
        wc.lpszClassName=(quick || inspect) ? L"dopus.viewpicframe" : L"OpusVlcSizeHost";
        wc.lpfnWndProc=testHost;
        wc.hInstance=GetModuleHandleW(nullptr);
        require(RegisterClassW(&wc)!=0,"size host class");
        if (inspect) {
            // Both arguments are silent local videos. Simulate Opus asking for
            // dimensions during creation, then sample VLC's confirmed result.
            auto identify=reinterpret_cast<PFNDVPIDENTIFYFILEW>(GetProcAddress(lib,"DVP_IdentifyFileW"));
            require(identify,"identify");
            puts("run,load_ms,early_width,early_height,final_width,final_height,changes,frame_ms,release_ms");
            for (int i=0;i<6;++i) {
                HWND host=CreateWindowExW(WS_EX_NOACTIVATE,wc.lpszClassName,L"Video sizing",WS_POPUP,
                    0,0,1048,648,nullptr,nullptr,wc.hInstance,nullptr);
                require(host,"host");
                auto& file=i%2 ? next : path;
                RECT bounds{0,0,1048,648};
                VIEWERPLUGINFILEINFOW info{};
                info.cbSize=sizeof(info);
                info.dwFlags=DVPFIF_EnableHexIdent;
                sizeChanges=0;
                const double start=ms();
                require(identify(host,file.data(),&info,nullptr),"identify");
                HWND pane=create(host,&bounds,0);
                require(pane && SendMessageW(pane,DVPLUGINMSG_LOADW,0,reinterpret_cast<LPARAM>(file.data())),"load");
                const double opened=ms()-start;
                SIZE first=sizeChanges ? lastSize : SIZE{};
                HWND surface=GetDlgItem(pane,0);
                double frame=-1;
                while(ms()-start<2200) {
                    pump(2);
                    if (frame<0 && SendMessageW(surface,WM_APP+(gpu?174:188),0,0)>0) frame=ms()-start;
                    if (frame>=0 && ms()-start>frame+190) break;
                }
                SIZE actual{};
                require(SendMessageW(pane,DVPLUGINMSG_GETEFFECTIVEPICSIZE,0,reinterpret_cast<LPARAM>(&actual)),"size");
                const double close=ms();
                DestroyWindow(host);
                job.drained();
                HANDLE h=INVALID_HANDLE_VALUE;
                do {
                    h=CreateFileW(file.c_str(),GENERIC_READ,0,nullptr,OPEN_EXISTING,0,nullptr);
                    if (h!=INVALID_HANDLE_VALUE || GetLastError()!=ERROR_SHARING_VIOLATION) break;
                    pump(1);
                } while(ms()-close<1500);
                require(h!=INVALID_HANDLE_VALUE,"exclusive reopen");
                CloseHandle(h);
                printf("%d,%.2f,%ld,%ld,%ld,%ld,%d,%.2f,%.2f\n",i,opened,first.cx,first.cy,actual.cx,actual.cy,sizeChanges,frame,ms()-close);
                fflush(stdout);
            }
            done(); FreeLibrary(lib); CoUninitialize();
            return 0;
        }
        if (quick) {
            // Reproduce Opus's order: IdentifyFile, CreateViewer, Load, GetImageInfo.
            // The supplied fixtures must be a 360x640 portrait and a 640x360 landscape.
            auto identify=reinterpret_cast<PFNDVPIDENTIFYFILEW>(GetProcAddress(lib,"DVP_IdentifyFileW"));
            require(identify,"identify export");
            RECT bounds{0,0,1048,648};
            int early=0;
            for (int i=0;i<14;++i) {
                HWND host=CreateWindowExW(WS_EX_NOACTIVATE,wc.lpszClassName,L"QuickShow",WS_POPUP,
                    0,0,1048,648,nullptr,nullptr,wc.hInstance,nullptr);
                require(host,"quick host");
                auto& file=i%2 ? next : path;
                VIEWERPLUGINFILEINFOW info{};
                info.cbSize=sizeof(info);
                info.dwFlags=i==12 ? DVPFIF_WantFileInfo : DVPFIF_EnableHexIdent;
                sizeChanges=0;
                double start=ms();
                // For the final run deliberately identify the wrong file on the same host.
                require(identify(host,(i==13 ? path : file).data(),&info,nullptr),"identify");
                HWND pane=create(host,&bounds,0);
                require(pane && SendMessageW(pane,DVPLUGINMSG_LOADW,0,reinterpret_cast<LPARAM>(file.data())),"load");
                const bool beforeShow=sizeChanges!=0;
                require(beforeShow,"no initial QuickShow size");
                require(SendMessageW(pane,DVPLUGINMSG_GETIMAGEINFOW,0,reinterpret_cast<LPARAM>(&info)),"image info");
                const SIZE expected=i%2 ? SIZE{640,360} : SIZE{360,640};
                const bool correct=info.szImageSize.cx==expected.cx && info.szImageSize.cy==expected.cy;
                if (correct && i<12) ++early;
                require(correct || (info.szImageSize.cx==640 && info.szImageSize.cy==360),"unexpected fallback");
                const double opened=ms()-start;
                pump(500);
                require(sizeChanges==(correct ? 1 : 2) && lastSize.cx==expected.cx && lastSize.cy>expected.cy,"late or stale resize");
                printf("run=%d load=%.2f size=%.2f early=%d\n",i,opened,firstSizeAt-start,correct);
                DestroyWindow(host);
                job.drained();
            }
            // A slow drive can miss the entire budget. Do not set a per-run deadline.
            printf("Before show: %d/12\n",early);
            require(early>0,"no early notifications on local test media");
            done(); FreeLibrary(lib); CoUninitialize();
            return 0;
        }
        if (opening) {
            puts("run,create_load_ms,first_size_ms,width,height,notifications,release_ms,sharing_retries");
            RECT bounds{0,0,1048,648};
            for (int i=0;i<12;++i) {
                HWND host=CreateWindowExW(WS_EX_NOACTIVATE,wc.lpszClassName,L"Initial size",WS_POPUP,
                    0,0,1048,648,nullptr,nullptr,wc.hInstance,nullptr);
                require(host,"startup host");
                auto& file=i%2 ? next : path;
                sizeChanges=0;
                double start=ms();
                HWND pane=create(host,&bounds,0);
                require(pane && SendMessageW(pane,DVPLUGINMSG_LOADW,0,reinterpret_cast<LPARAM>(file.data())),"load");
                double returned=ms();
                while(!sizeChanges && ms()-start<2500) pump(1);
                require(sizeChanges>0,"no sizing notification");
                const SIZE first=lastSize;
                while(ms()-start<550) pump(1);
                require(sizeChanges==1 && first.cx==lastSize.cx && first.cy==lastSize.cy,"second resize");
                auto close=ms();
                DestroyWindow(host);
                job.drained();
                HANDLE exclusive=INVALID_HANDLE_VALUE;
                unsigned retries=0;
                do {
                    exclusive=CreateFileW(file.c_str(),GENERIC_READ,0,nullptr,OPEN_EXISTING,0,nullptr);
                    if (exclusive!=INVALID_HANDLE_VALUE || GetLastError()!=ERROR_SHARING_VIOLATION) break;
                    ++retries;
                    pump(1);
                } while (ms()-close<1500);
                require(exclusive!=INVALID_HANDLE_VALUE,"exclusive open failed after close");
                CloseHandle(exclusive);
                printf("%d,%.2f,%.2f,%ld,%ld,%d,%.2f,%u\n",i,returned-start,firstSizeAt-start,first.cx,first.cy,sizeChanges,ms()-close,retries);
                fflush(stdout);
            }
            // Replace a request before pumping messages. A late header must
            // never resize the new selection or fire after the pane clears.
            HWND host=CreateWindowExW(WS_EX_NOACTIVATE,wc.lpszClassName,L"Cancel startup",WS_POPUP,
                0,0,1048,648,nullptr,nullptr,wc.hInstance,nullptr);
            HWND pane=create(host,&bounds,0);
            require(host && pane,"cancel host");
            const SIZE expected=lastSize; // Run 11 displayed the second file.
            sizeChanges=0;
            auto load=[&](std::wstring& file){
                require(SendMessageW(pane,DVPLUGINMSG_LOADW,0,reinterpret_cast<LPARAM>(file.data())),"cancel load");
            };
            load(path);
            load(next);
            pump(600);
            require(sizeChanges==1 && lastSize.cx==expected.cx && lastSize.cy==expected.cy,
                    "stale notification on replacement");
            SendMessageW(pane,DVPLUGINMSG_CLEAR,0,0);
            DestroyWindow(pane);
            pane=create(host,&bounds,0);
            require(pane,"reopen for cancellation");
            sizeChanges=0;
            load(path);
            SendMessageW(pane,DVPLUGINMSG_CLEAR,0,0);
            pump(100);
            require(!sizeChanges,"size notification after clear");
            DestroyWindow(host);
            job.drained();
            done(); FreeLibrary(lib); CoUninitialize();
            return 0;
        }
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
