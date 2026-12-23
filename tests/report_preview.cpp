#include "../planning/report_preview.h"
#include <cassert>
#include <cstdio>
#ifdef NDEBUG
#error Enable assertions for this test
#endif
int main() {
    using namespace report_preview;
    for(auto end:{End::Normal,End::Stop,End::NewSelection,End::Delete,End::Close,End::Timeout,End::MediaError})
        assert(!offer(true,true,end));
    assert(!offer(false,true,End::Unexpected));
    assert(!offer(true,false,End::Unexpected));
    assert(offer(true,true,End::Unexpected));
    Snapshot s{Event::SeekMiss,Action::Seek,{1,0,0,5},{13,25,8,0},{3,0,24,0},120,20,90,20,2,1};
    auto safe=render(s,L".Mp4");
    assert(safe==L"VLC Media Viewer\r\nProblem: Seek missed\r\nViewer: 1.0.0.5\r\nOpus: 13.25.8.0\r\nVLC: 3.0.24.0"
                 L"\r\nFormat: .mp4\r\nLast action: Seek\r\nDuration (s): 120\r\nDisplayed (s): 20"
                 L"\r\nLast target (s): 90\r\nVLC clock (s): 20\r\nBar releases: 2\r\nSeek requests: 1");
    for(auto input:{L"",L"folder\\personal.mp4",L".mp4\r\nx",L".wmv;foo",L"file@host",L"mp4",L".other",L".mkv?x",L".mp4 "})
        assert(render(s,input)==render(s,L""));
    assert(formatName(std::wstring_view(L".mp4\0x",6))==L"unknown");
    assert(formatName(std::wstring(100000,L'x'))==L"unknown");
    for(auto list:{videoExts,audioExts}) {
        std::wstring_view rest(list);
        while(!rest.empty()) {
            auto n=rest.find(L';');
            assert(formatName(rest.substr(0,n))==rest.substr(0,n));
            if (n==std::wstring_view::npos) break;
            rest.remove_prefix(n+1);
        }
    }
    Snapshot empty{};
    assert(render(empty,L"").find(L"target")==std::wstring::npos);
    puts("Preview and exit policy passed. Generated example follows.");
    for(wchar_t c:safe) if(c!=L'\r') putchar(static_cast<int>(c));
    puts("");
}
