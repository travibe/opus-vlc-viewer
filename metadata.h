#pragma once
#include <windows.h>
#include <objbase.h>
#include "viewer plugins.h"

bool readMetadata(HMODULE module, LPCWSTR path, LPDVPFILEINFOHEADER header, HANDLE abort);
void releaseMetadata();
LONG writeMetadata(LPCWSTR path, LPDVPSETMETADATA data);
