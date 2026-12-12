#include "metadata.h"
#include <shobjidl.h>
#include <propkey.h>
#include <propvarutil.h>
#include <wrl/client.h>
#include <vector>

namespace {
using Microsoft::WRL::ComPtr;
struct Attribute {
    LPCWSTR name;
    const PROPERTYKEY& key;
};
const Attribute attributes[] = {
    {L"Title", PKEY_Title}, {L"Author", PKEY_Author}, {L"Description", PKEY_Comment},
    {L"Copyright", PKEY_Copyright}, {L"WM/Genre", PKEY_Music_Genre},
    {L"WM/Year", PKEY_Media_Year}, {L"WM/Director", PKEY_Video_Director},
    {L"WM/Producer", PKEY_Media_Producer}, {L"WM/Writer", PKEY_Media_Writer},
    {L"WM/Publisher", PKEY_Media_Publisher}, {L"WM/Composer", PKEY_Music_Composer},
    {L"WM/Conductor", PKEY_Music_Conductor}, {L"WM/Mood", PKEY_Music_Mood},
    {L"WM/PartOfSet", PKEY_Music_PartOfSet}, {L"WM/InitialKey", PKEY_Music_InitialKey},
    {L"WM/SubTitle", PKEY_Media_SubTitle}, {L"WM/AuthorURL", PKEY_Media_AuthorUrl},
    {L"WM/EncodedBy", PKEY_Media_EncodedBy}, {L"WM/EncodingTime", PKEY_Media_DateEncoded},
    {L"WM/AlbumTitle", PKEY_Music_AlbumTitle}, {L"WM/AlbumArtist", PKEY_Music_AlbumArtist},
    {L"WM/TrackNumber", PKEY_Music_TrackNumber}, {L"WM/BeatsPerMinute", PKEY_Music_BeatsPerMinute},
    {L"WM/ContentGroupDescription", PKEY_Music_ContentGroupDescription},
    {DVMETA_TAGS, PKEY_Keywords}, {DVMETA_COMMENT, PKEY_Comment}, {DVMETA_RATING, PKEY_Rating}
};

const PROPERTYKEY* property(LPCWSTR name) {
    if (name) for (const auto& entry : attributes)
        if (!_wcsicmp(entry.name, name)) return &entry.key;
    return nullptr;
}

HRESULT convert(const DVPSETMETADATA& item, const PROPERTYKEY& key, PROPVARIANT& value) {
    // VT_EMPTY clears the property. Never treat a malformed value as a removal.
    if (item.osm_type == MetaType_Remove) return S_OK;
    HRESULT hr = E_INVALIDARG;
    if (item.osm_type == MetaType_DWORD) {
        DWORD n = static_cast<DWORD>(item.osm_pData);
        if (IsEqualPropertyKey(key, PKEY_Rating)) {
            constexpr DWORD stars[] = {0, 1, 25, 50, 75, 99};
            if (n >= _countof(stars)) return E_INVALIDARG;
            n = stars[n];
        }
        hr = InitPropVariantFromUInt32(n, &value);
    } else if (item.osm_type == MetaType_FILETIME && item.osm_pData && item.osm_cbSize == sizeof(FILETIME)) {
        FILETIME utc{};
        if (LocalFileTimeToFileTime(reinterpret_cast<const FILETIME*>(item.osm_pData), &utc))
            hr = InitPropVariantFromFileTime(&utc, &value);
    } else if ((item.osm_type == MetaType_String || item.osm_type == MetaType_StringMultiple) &&
               item.osm_pData && item.osm_cbSize && item.osm_cbSize % sizeof(wchar_t) == 0) {
        auto text = reinterpret_cast<LPCWSTR>(item.osm_pData);
        const size_t chars = item.osm_cbSize / sizeof(wchar_t);
        if (text[chars - 1] != 0) return E_INVALIDARG;
        if (item.osm_type == MetaType_String) hr = InitPropVariantFromString(text, &value);
        else {
            std::vector<LPCWSTR> parts;
            for (size_t pos = 0; pos < chars && text[pos]; pos += wcslen(text + pos) + 1)
                parts.push_back(text + pos);
            if (!parts.empty())
                hr = InitPropVariantFromStringVector(parts.data(), static_cast<ULONG>(parts.size()), &value);
        }
    }
    if (FAILED(hr)) return hr;
    return PSCoerceToCanonicalValue(key, &value);
}
} // namespace

LONG writeMetadata(LPCWSTR path, LPDVPSETMETADATA data) {
    // Opus calls this export only for an explicit edit. Leave unknown fields for other handlers.
    bool supported = false;
    for (auto item = data; item; item = item->osm_pNext) {
        item->osm_status = MetaStatus_NotSupported;
        if (property(item->osm_pszAttr)) supported = true;
    }
    if (!supported) return S_FALSE;
    ComPtr<IPropertyStore> store;
    HRESULT hr = SHGetPropertyStoreFromParsingName(path, nullptr, GPS_READWRITE, IID_PPV_ARGS(&store));
    if (FAILED(hr)) return S_FALSE;
    ComPtr<IPropertyStoreCapabilities> caps;
    store.As(&caps);
    bool changed = false;
    for (auto item = data; item; item = item->osm_pNext) {
        const auto key = property(item->osm_pszAttr);
        if (!key || (caps && caps->IsPropertyWritable(*key) == S_FALSE)) continue;
        PROPVARIANT value{};
        hr = convert(*item, *key, value);
        if (FAILED(hr)) item->osm_status = MetaStatus_BadType;
        else {
            hr = store->SetValue(*key, value);
            item->osm_status = SUCCEEDED(hr) ? MetaStatus_Ok : MetaStatus_Failed;
            if (SUCCEEDED(hr)) changed = true;
        }
        PropVariantClear(&value);
    }
    if (!changed) return S_FALSE;
    hr = store->Commit();
    if (FAILED(hr)) {
        for (auto item = data; item; item = item->osm_pNext)
            if (item->osm_status == MetaStatus_Ok) item->osm_status = MetaStatus_Failed;
    }
    return hr;
}
