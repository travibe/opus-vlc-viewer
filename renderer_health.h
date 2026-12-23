#pragma once
// Do not read pixels or guess from image brightness. A dark opening shot,
// audio-only file, paused player or slow seek must not cause a renderer loop.
struct RendererHealth {
    ULONGLONG since{};
    LONG firstSecond=-1;
    bool missing(ULONGLONG now,LONG aspect,LONG frames,LONG seconds,bool seeking) {
        if(aspect<=0 || frames>0 || seconds<0 || seeking || seconds<firstSecond) {
            since=0; firstSecond=-1;
            return false;
        }
        if(!since){since=now; firstSecond=seconds;}
        return now-since>=2500 && seconds-firstSecond>=2;
    }
};
