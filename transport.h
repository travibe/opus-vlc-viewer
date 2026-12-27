#pragma once
#include <array>
#include <cmath>

// Original artwork in device-independent coordinates. No resource extraction,
// image files, VLC installation reads, or work on the video presentation path.
namespace transport {
constexpr COLORREF face=RGB(39,40,43), ink=RGB(231,233,235), edge=RGB(23,24,26);

inline void fill(HDC dc, RECT box, COLORREF color) {
    SetDCBrushColor(dc,color);
    FillRect(dc,&box,static_cast<HBRUSH>(GetStockObject(DC_BRUSH)));
}
inline COLORREF blend(COLORREF a,COLORREF b,int amount,int span) {
    auto mix=[=](int x,int y) { return x+(y-x)*amount/span; };
    return RGB(mix(GetRValue(a),GetRValue(b)),mix(GetGValue(a),GetGValue(b)),mix(GetBValue(a),GetBValue(b)));
}

inline void cone(HDC dc,RECT area,int size) {
    if (size<20) return;
    // Shaded, tapered body with curved reflective bands over a beveled foot.
    // A fixed-size source keeps allocation and drawing bounded on large monitors.
    static constexpr int n=256;
    static const auto pixels=[] {
        std::array<DWORD,n*n> data{};
        for (int y=0;y<n;++y) for (int x=0;x<n;++x) {
            double u=(x-127.5)/128., v=y/256.;
            double d=std::abs(u)/.92+std::abs(v-.804)/.157;
            double foot=std::abs(u)/.92+std::abs(v-.835)/.157;
            double shade=std::clamp(.62-.44*u,0.,1.);
            COLORREF color=0;
            if (foot<1 || (v>=.804 && v<=.835 && std::abs(u)<.92))
                color=blend(RGB(100,33,0),RGB(229,93,6),int(100*shade),100);
            if (d<1) color=blend(RGB(201,68,3),RGB(255,154,38),int(100*shade),100);
            if (d<1 && d>.975) color=RGB(255,158,58);
            auto ring=[&](double center,double radius) {
                return u*u/(radius*radius)+(v-center)*(v-center)/(.078*.078)<1;
            };
            if (ring(.794,.634)) color=RGB(147,51,4);
            double r=std::max(.085,.087+.675*(v-.055));
            double t=u/r;
            if ((v>=.055 && v<=.788 && std::abs(t)<=1) || ring(.776,.594)) {
                double level=v-.071*(1-t*t)*r/.594;
                double gloss=std::exp(-22*(t+.53)*(t+.53));
                double light=std::clamp(.71-.39*t-.3*t*t+.27*gloss,0.,1.);
                bool band=(level>.195 && level<.326) || (level>.462 && level<.602);
                color=band ? blend(RGB(147,151,159),RGB(255,255,255),int(100*light),100)
                           : blend(RGB(177,51,1),RGB(255,137,12),int(100*light),100);
                color=blend(color,RGB(255,239,194),int(34*gloss),100);
            }
            if (u*u/(.087*.087)+(v-.055)*(v-.055)/(.015*.015)<1)
                color=RGB(255,164,57);
            data[y*n+x]=RGB(GetBValue(color),GetGValue(color),GetRValue(color));
        }
        return data;
    }();
    BITMAPINFO info{};
    info.bmiHeader={sizeof(BITMAPINFOHEADER),n,-n,1,32,BI_RGB};
    int saved=SaveDC(dc);
    SetStretchBltMode(dc,HALFTONE);
    SetBrushOrgEx(dc,0,0,nullptr);
    StretchDIBits(dc,(area.right-size)/2,(area.bottom-size)/2,size,size,0,0,n,n,
                  pixels.data(),&info,DIB_RGB_COLORS,SRCCOPY);
    RestoreDC(dc,saved);
}

// The custom knob, pointer mapping and A-B marks use the same endpoints.
inline int seekRadius(int width,UINT dpi) { return std::min(width/2,MulDiv(6,dpi,96)); }
inline void slider(HDC dc,RECT r,int value,int center,bool volume,bool muted,bool enabled,UINT dpi,HFONT font) {
    const int w=r.right,h=r.bottom;
    if (w<2 || h<2) return;
    auto px=[dpi](int x) {return MulDiv(x,dpi,96);};
    int saved=SaveDC(dc);
    fill(dc,r,face);
    SelectObject(dc,GetStockObject(DC_PEN));
    SelectObject(dc,GetStockObject(DC_BRUSH));
    if (volume) {
        int bottom=h-std::max(1,(h-px(21))/2),top=h-bottom;
        int limit=MulDiv(value,w-1,100);
        for (int x=1;x<w-1;++x) {
            int y=bottom-3-MulDiv(x,bottom-top-3,w-1);
            COLORREF active=muted ? RGB(153,161,169) :
                x*3<w*2 ? blend(RGB(84,193,74),RGB(172,222,60),3*x,2*w)
                        : blend(RGB(172,222,60),RGB(255,150,27),3*x-2*w,w);
            fill(dc,{x,y,x+1,bottom},RGB(162,166,170));
            fill(dc,{x,y+1,x+1,bottom-1},x<=limit ? active : RGB(64,67,71));
        }
        wchar_t label[12]; swprintf_s(label,L"%d%%",value);
        SelectObject(dc,font);
        SetBkMode(dc,TRANSPARENT);
        SetTextColor(dc,ink);
        SIZE extent{}; GetTextExtentPoint32W(dc,label,lstrlenW(label),&extent);
        if (extent.cx<w) {
            RECT box{0,std::max(0,top-px(4)),extent.cx+px(3),bottom};
            DrawTextW(dc,label,-1,&box,DT_RIGHT|DT_SINGLELINE|DT_TOP|DT_NOPREFIX);
        }
    } else {
        int rad=seekRadius(w,dpi),mid=h/2,half=std::max(1,px(4));
        int x=std::clamp(center,rad,w-rad);
        SetDCPenColor(dc,edge); SetDCBrushColor(dc,RGB(77,80,85));
        RoundRect(dc,1,mid-half,w-1,mid+half,half,half);
        if (enabled) {
            SetDCBrushColor(dc,RGB(79,164,224));
            RoundRect(dc,1,mid-half,x+1,mid+half,half,half);
            SetDCPenColor(dc,RGB(50,61,73)); SetDCBrushColor(dc,RGB(239,243,246));
            Ellipse(dc,x-rad,mid-rad,x+rad,mid+rad);
        }
    }
    RestoreDC(dc,saved);
}
} // namespace transport
