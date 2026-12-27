#pragma once
#include <windows.h>
#include <objbase.h>
#include "viewer plugins.h"

bool readMetadata(HMODULE module, LPCWSTR path, LPDVPFILEINFOHEADER header, HANDLE abort);
void releaseMetadata();
// Worker only. A best-effort size hint for the first QuickShow window.
LONG previewHeaderSize(HMODULE module, LPCWSTR path, HANDLE abort);

