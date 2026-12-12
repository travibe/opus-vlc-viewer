#include <windows.h>
#include <objbase.h>
#include <cassert>
#include <chrono>
#include <cstdio>
#include <filesystem>
#include <string>
#include "viewer plugins.h"
#ifdef NDEBUG
#error Build the SDK tests with assertions enabled
#endif

// Pass the DLL, a 640x360 25fps English/Spanish MP4 and a tagged MP3.
// Metadata reads belong to the viewer. Opus handles all edits.
int wmain(int argc, wchar_t** argv) {
    assert(argc == 4 || argc == 8);
    namespace fs = std::filesystem;
    assert(SUCCEEDED(CoInitialize(nullptr)));
    HMODULE dll = LoadLibraryW(fs::absolute(argv[1]).c_str());
    assert(dll);
    auto plugin = reinterpret_cast<PFNDVPIDENTIFYW>(GetProcAddress(dll,"DVP_IdentifyW"));
    auto identify = reinterpret_cast<PFNDVPIDENTIFYFILEW>(GetProcAddress(dll,"DVP_IdentifyFileW"));
    auto read = reinterpret_cast<PFNDVPGETFILEINFOFILEW>(GetProcAddress(dll,"DVP_GetFileInfoFileW"));
    assert(plugin && identify && read);
    if (GetProcAddress(dll, "DVP_SetMetaData")) {
        fputs("Unexpected DVP_SetMetaData export in read-only viewer\n", stderr);
        FreeLibrary(dll);
        CoUninitialize();
        return 1;
    }
    HANDLE abort = CreateEventW(nullptr,TRUE,FALSE,nullptr);
    VIEWERPLUGINFILEINFOW file{};
    file.cbSize = sizeof(file);
    // Keep the expected registration independent of the production extension list.
    std::wstring extensions =
        L".mp4;.mkv;.avi;.mov;.webm;.m4v;.mpg;.mpeg;.ts;.m2ts;.wmv;.flv;.ogv;.vob;.3gp;"
        L".asf;.asx;.div;.divx;.dvr-ms;.m1v;.m2v;.mlv;.mp2v;.mpe;.mpv2;.wm;.wtv;"
        L".mp3;.flac;.wav;.m4a;.aac;.ogg;.opus;.wma;.aiff;.mpa";
    wchar_t registered[1024]{}, name[128]{}, description[256]{};
    VIEWERPLUGININFOW info{};
    info.cbSize = sizeof(info);
    info.lpszHandleExts = registered;
    info.cchHandleExtsMax = _countof(registered);
    info.lpszName = name;
    info.cchNameMax = _countof(name);
    info.lpszDescription = description;
    info.cchDescriptionMax = _countof(description);
    assert(plugin(&info) && (info.dwFlags & DVPFIF_ProvideFileInfo));
    assert(extensions == registered);
    extensions += L";";
    unsigned count = 0;
    for (size_t pos = 0; pos < extensions.size();) {
        auto end = extensions.find(L';',pos);
        auto path = L"example" + extensions.substr(pos,end-pos);
        file.dwFlags = DVPFIF_WantFileInfo;
        assert(identify(nullptr,path.data(),&file,abort));
        assert((file.dwFlags & DVPFIF_CanReturnFileInfo) && (file.dwFlags & DVPFIF_CanReturnViewer));
        file.dwFlags = DVPFIF_Thumbnail;
        assert(!identify(nullptr,path.data(),&file,abort));
        ++count;
        pos = end+1;
    }
    wchar_t title[80]{}, languages[128]{}, codec[40]{};
    DVPFILEINFOMOVIEW movie{};
    movie.hdr = {sizeof(movie),DVPMajorType_Movie,0};
    movie.lpszTitle = title;
    movie.cchTitleMax = _countof(title);
    movie.lpszAudioLanguages = languages;
    movie.cchAudioLanguagesMax = _countof(languages);
    movie.lpszVideoCodec = codec;
    movie.cchVideoCodecMax = _countof(codec);
    file.dwFlags = DVPFIF_WantFileInfo;
    assert(identify(nullptr,argv[2],&file,abort));
    SetEvent(abort);
    assert(!read(nullptr,argv[2],&file,&movie.hdr,abort));
    ResetEvent(abort);
    assert(read(nullptr,argv[2],&file,&movie.hdr,abort));
    assert(movie.szVideoSize.cx == 640 && movie.szVideoSize.cy == 360);
    assert(movie.flFrameRate == 25 && movie.dwAudioSampleRate == 48000 && movie.dwAudioStreamCount == 2);
    assert(movie.dwVideoStreamCount == 1 && movie.dwDuration == 12 && movie.dwFrames == 300);
    assert(wcsstr(languages,L"English") && wcsstr(languages,L"Spanish"));
    assert(*codec && movie.dwDataRate && movie.dwAudioBitRate);
    // A cache hit must fill a fresh set of host buffers and honor cancellation.
    DVPFILEINFOMOVIEW again{};
    again.hdr = movie.hdr;
    wchar_t secondCodec[40]{};
    again.lpszVideoCodec = secondCodec;
    again.cchVideoCodecMax = _countof(secondCodec);
    SetEvent(abort);
    assert(!read(nullptr,argv[2],&file,&again.hdr,abort));
    ResetEvent(abort);
    assert(read(nullptr,argv[2],&file,&again.hdr,abort));
    assert(!wcscmp(secondCodec,codec) && again.dwFrames==movie.dwFrames);
    auto start = std::chrono::steady_clock::now();
    for (int i=0; i<100; ++i) assert(read(nullptr,argv[2],&file,&movie.hdr,abort));
    auto elapsed = std::chrono::duration<double,std::milli>(std::chrono::steady_clock::now()-start);
    printf("%u extensions; 100 repeated local MP4 requests %.1f ms\n",count,elapsed.count());
    DVPFILEINFOMUSICW music{};
    music.hdr = {sizeof(music),DVPMajorType_Sound,0};
    music.lpszTitle = title;
    music.cchTitleMax = _countof(title);
    file.dwFlags = DVPFIF_WantFileInfo;
    assert(identify(nullptr,argv[3],&file,abort));
    assert(read(nullptr,argv[3],&file,&music.hdr,abort));
    assert(*title && music.iYear == 2024 && music.iTrackNum == 3 && music.iTrackTotal == 12);
    assert(music.iDiscNum == 2 && music.iDiscTotal == 3 && music.dwSampleRate == 44100);
    assert(music.dwBitRate == 192000 && music.iNumChannels == 2);
    // Optional fixtures cover slash-separated totals, ASF dates and non-square pixels.
    if (argc == 8) {
        for (int i : {4,5}) {
            DVPFILEINFOMUSICW track{};
            track.hdr = {sizeof(track),DVPMajorType_Sound,0};
            assert(identify(nullptr,argv[i],&file,abort));
            assert(read(nullptr,argv[i],&file,&track.hdr,abort));
            assert(track.iYear == 2025 && track.iTrackNum == 1 && track.iTrackTotal == 15);
            assert(track.iDiscNum == 2 && track.iDiscTotal == 4);
        }
        DVPFILEINFOMOVIEW wide{};
        wide.hdr = {sizeof(wide),DVPMajorType_Movie,0};
        assert(identify(nullptr,argv[6],&file,abort));
        assert(read(nullptr,argv[6],&file,&wide.hdr,abort));
        assert(wide.szVideoSize.cy == 240 && (wide.szVideoSize.cx == 352 || wide.szVideoSize.cx == 427));
        assert(wide.ptAspectRatio.x == 16 && wide.ptAspectRatio.y == 9);
        wchar_t keywords[128]{};
        DVPFILEINFOMOVIEW tagged{};
        tagged.hdr = {sizeof(tagged),DVPMajorType_Movie,0};
        tagged.lpszKeywords = keywords;
        tagged.cchKeywordsMax = _countof(keywords);
        assert(identify(nullptr,argv[7],&file,abort));
        assert(read(nullptr,argv[7],&file,&tagged.hdr,abort));
        assert(!wcscmp(keywords,L"TestKeyword"));
        puts("FLAC and WMA numbering, dates, display aspect and WMV keywords passed");
    }
    // Replace a scratch file at the same path during the cache window.
    auto temp = fs::temp_directory_path() / (L"OpusVlcMetadata-" + std::to_wstring(GetCurrentProcessId()));
    assert(fs::create_directory(temp));
    auto scratch = (temp / L"video.mp4").wstring();
    assert(fs::copy_file(argv[2],scratch));
    assert(identify(nullptr,scratch.data(),&file,abort));
    assert(read(nullptr,scratch.data(),&file,&again.hdr,abort));
    assert(fs::remove(scratch));
    HANDLE empty = CreateFileW(scratch.c_str(),GENERIC_WRITE,0,nullptr,CREATE_NEW,FILE_ATTRIBUTE_NORMAL,nullptr);
    assert(empty != INVALID_HANDLE_VALUE);
    CloseHandle(empty);
    assert(!read(nullptr,scratch.data(),&file,&again.hdr,abort));
    assert(fs::remove(scratch) && fs::remove(temp));
    puts("Cache replay, cancellation and file replacement passed");
    CloseHandle(abort);
    reinterpret_cast<PFNDVPUNINIT>(GetProcAddress(dll,"DVP_Uninit"))();
    FreeLibrary(dll);
    CoUninitialize();
    puts("Audio and video metadata, cancellation, streams and absence of the writer export passed");
}
