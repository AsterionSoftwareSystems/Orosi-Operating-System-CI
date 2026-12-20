/*
 * PROJECT:     LiberNT API Tests
 * LICENSE:     GPL-3.0-or-later (https://spdx.org/licenses/GPL-3.0-or-later)
 * PURPOSE:     Tests the execution level that inbox programs request in their manifest
 * COPYRIGHT:   Copyright 2026 Leeway Open Software
 */

#include "precomp.h"

#include <winuser.h>
#include <string.h>

static BOOL
GetManifestLevel(PCWSTR Name, PSTR Level, SIZE_T LevelChars)
{
    WCHAR Path[MAX_PATH];
    HMODULE Module;
    HRSRC Resource;
    HGLOBAL Data;
    PCSTR Text, Start, End;
    DWORD Size;
    CHAR Copy[4096];
    BOOL Found = FALSE;

    if (!GetSystemDirectoryW(Path, _countof(Path)) ||
        FAILED(StringCchCatW(Path, _countof(Path), L"\\")) ||
        FAILED(StringCchCatW(Path, _countof(Path), Name)))
    {
        return FALSE;
    }
    Module = LoadLibraryExW(Path, NULL, LOAD_LIBRARY_AS_DATAFILE | LOAD_LIBRARY_AS_IMAGE_RESOURCE);
    if (Module == NULL)
        return FALSE;
    Resource = FindResourceW(Module, MAKEINTRESOURCEW(CREATEPROCESS_MANIFEST_RESOURCE_ID), (PCWSTR)RT_MANIFEST);
    Data = Resource ? LoadResource(Module, Resource) : NULL;
    Text = Data ? LockResource(Data) : NULL;
    Size = Resource ? SizeofResource(Module, Resource) : 0;
    if (Text != NULL && Size != 0)
    {
        Size = min(Size, sizeof(Copy) - 1);
        CopyMemory(Copy, Text, Size);
        Copy[Size] = ANSI_NULL;
        Start = strstr(Copy, "requestedExecutionLevel");
        Start = Start ? strstr(Start, "level=") : NULL;
        if (Start != NULL && (Start[6] == '"' || Start[6] == '\''))
        {
            Start += 7;
            End = strpbrk(Start, "\"'");
            if (End != NULL && (SIZE_T)(End - Start) < LevelChars)
            {
                CopyMemory(Level, Start, End - Start);
                Level[End - Start] = ANSI_NULL;
                Found = TRUE;
            }
        }
    }
    FreeLibrary(Module);
    return Found;
}

START_TEST(ManifestLevel)
{
    CHAR Level[32] = "";

    /* Explorer's Install verb on an .inf runs it: setup needs an administrator, so it asks */
    ok(GetManifestLevel(L"InfDefaultInstall.exe", Level, _countof(Level)), "InfDefaultInstall.exe has no execution level\n");
    ok(!strcmp(Level, "requireAdministrator"), "InfDefaultInstall.exe level '%s'\n", Level);
}
