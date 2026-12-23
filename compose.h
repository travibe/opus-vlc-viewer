#pragma once
#include <dcomp.h>
#include <dwmapi.h>
#include <wrl/client.h>
#pragma comment(lib,"dcomp.lib")
#pragma comment(lib,"dwmapi.lib")
// Keep the same VLC output HWND while resizing the visual.
// Fit the source to the picture after VLC reports the display aspect. In a
// narrow pane, centering portrait video inside a wide child can put the whole
// picture outside its parent before DirectComposition sees the pixels.
struct ComposedPreview {
    static constexpr UINT_PTR timer=91;
    HWND input{},source{};
    Microsoft::WRL::ComPtr<IDCompositionDesktopDevice> device;
    Microsoft::WRL::ComPtr<IDCompositionTarget> target;
    Microsoft::WRL::ComPtr<IDCompositionVisual2> visual;
    Microsoft::WRL::ComPtr<IUnknown> pixels;
    SIZE buffer{};
    LONG ratio=0;
    unsigned edits{},resizes{};
    HRESULT result=S_OK;
    ULONGLONG due{};
    void close(){
        if(input) KillTimer(input,timer);
        // Keep the device for this pane only. Each new item gets its own
        // input window and visual so a late frame cannot reach its successor.
        visual.Reset(); target.Reset(); pixels.Reset();
        if(FAILED(result))device.Reset();
        if(source) DestroyWindow(source);
        source=input=nullptr; buffer={}; due=0; ratio=0;
    }
    ~ComposedPreview(){close();}
    float displayRatio() const {return ratio>0 ? ratio/1000000.f : 16.f/9;}
    SIZE fit(RECT rc) const {
        const float dar=displayRatio();
        if(ratio<=0 || ratio==1777778) { // Rounded 16:9 in millionths.
            const int units=std::clamp(std::min(rc.right/16,rc.bottom/9),12L,120L);
            return {16*units,9*units};
        }
        const float height=std::min(float(std::min(rc.bottom,1080L)),std::min(rc.right,1920L)/dar);
        auto even=[](float n){return std::max(2L,static_cast<LONG>(n)&~1L);};
        return {even(height*dar),even(height)};
    }
    void aspect(LONG value){
        if(!input || value<=0 || value==ratio)return;
        ratio=value;
        resize();
    }
    void scale(RECT rc){
        if(!visual || !rc.right || !rc.bottom) return;
        // During a drag VLC still letterboxes into the previous buffer.
        const float dar=displayRatio();
        const float factor=std::min(rc.right/dar,float(rc.bottom)) /
                           std::min(buffer.cx/dar,float(buffer.cy));
        D2D_MATRIX_3X2_F m{};
        m._11=m._22=factor;
        m._31=(rc.right-buffer.cx*factor)/2;
        m._32=(rc.bottom-buffer.cy*factor)/2;
        result=visual->SetTransform(m);
        if(SUCCEEDED(result)) result=device->Commit();
        if(SUCCEEDED(result)) ++edits;
    }
    bool open(HWND surface){
        input=surface; RECT rc{}; GetClientRect(input,&rc);
        buffer=fit(rc); edits=resizes=0;
        source=CreateWindowExW(WS_EX_LAYERED|WS_EX_NOACTIVATE,L"STATIC",nullptr,
           WS_CHILD|WS_DISABLED|WS_CLIPCHILDREN|SS_BLACKRECT,0,0,buffer.cx,buffer.cy,input,nullptr,module,nullptr);
        if(!source||!SetLayeredWindowAttributes(source,0,255,LWA_ALPHA)){ result=HRESULT_FROM_WIN32(GetLastError());if(!result)result=E_FAIL;return false;}
        BOOL cloak=TRUE;
        result=DwmSetWindowAttribute(source,DWMWA_CLOAK,&cloak,sizeof(cloak));
        if(FAILED(result))return false;
        ShowWindow(source,SW_SHOWNOACTIVATE);
        if((!device && FAILED(result=DCompositionCreateDevice2(nullptr,IID_PPV_ARGS(&device))))||
           FAILED(result=device->CreateTargetForHwnd(input,TRUE,&target))||
           FAILED(result=device->CreateVisual(&visual))||
           FAILED(result=device->CreateSurfaceFromHwnd(source,&pixels))||
           FAILED(result=visual->SetContent(pixels.Get()))||
           FAILED(result=target->SetRoot(visual.Get()))) return false;
        scale(rc);return SUCCEEDED(result);
    }
    void resize(){
        if(!input||!visual)return;
        RECT rc{};GetClientRect(input,&rc);
        scale(rc);
        due=GetTickCount64()+150;
        if(!SetTimer(input,timer,150,nullptr)) result=E_FAIL;
    }
    void settle(){
        if(!input||!visual)return;
        ULONGLONG now=GetTickCount64();
        if(now<due){SetTimer(input,timer,UINT(due-now),nullptr);return;}
        KillTimer(input,timer);
        RECT rc{};GetClientRect(input,&rc);
        if(!rc.right||!rc.bottom)return;
        const SIZE next=fit(rc);
        if(buffer.cx==next.cx&&buffer.cy==next.cy)return;
        if(!SetWindowPos(source,nullptr,0,0,next.cx,next.cy,SWP_NOZORDER|SWP_NOACTIVATE|SWP_NOMOVE)){
            result=E_FAIL;return;
        }
        // A successful present may be fully clipped by the parent. Check
        // the real settled child, never sample or retain the user's pixels.
        RECT actual{};
        const float dar=displayRatio();
        if(!GetClientRect(source,&actual) || !actual.right || !actual.bottom ||
           (actual.right-actual.bottom*dar)/2>=rc.right ||
           (actual.bottom-actual.right/dar)/2>=rc.bottom) {
            result=E_FAIL; return;
        }
        buffer=next;++resizes;
        scale(rc);
    }
};
