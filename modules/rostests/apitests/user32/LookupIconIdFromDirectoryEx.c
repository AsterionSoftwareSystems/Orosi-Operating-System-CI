
#include "precomp.h"

#include <ndk/umtypes.h>

#pragma pack(push, 2)
typedef struct
{
    WORD idReserved, idType, idCount;
    struct
    {
        BYTE bWidth, bHeight, bColorCount, bReserved;
        WORD wPlanes, wBitCount;
        DWORD dwBytesInRes;
        WORD nID;
    } idEntries[4];
} SYNTH_ICONDIR;
#pragma pack(pop)

START_TEST(LookupIconIdFromDirectoryEx)
{
    HRSRC hResource;
    HGLOBAL hMem;
    HMODULE hMod;
    int wResId;
    DEVMODEW dm;
    DWORD dwOrigBpp;
    UINT i;
    BYTE* lpResource;

    /* This tests assumes that default icon size is 32x32 */

    struct
    {
        DWORD bpp;
        int wResId;
        int cxDesired;
        int cyDesired;
        UINT flags;
    }
    TestData[] =
    {
        {8,  1,  0,  0,  0},
        {8,  1,  48, 48, 0},
        {8,  2,  32, 32, 0},
        {8,  3,  24, 24, 0},
        {8,  4,  16, 16, 0},
        {8,  1,  0,  0,  LR_MONOCHROME},
        {8,  1,  48, 48, LR_MONOCHROME},
        {8,  2,  32, 32, LR_MONOCHROME},
        {8,  3,  24, 24, LR_MONOCHROME},
        {8,  4,  16, 16, LR_MONOCHROME},
        {8,  2,  0,  0,  LR_DEFAULTSIZE},
        {8,  1,  48, 48, LR_DEFAULTSIZE},
        /* Non exact sizes */
        {8,  1,  41, 41, 0},
        {8,  1,  40, 40, 0},
        /* Non square sizes */
        {8,  1,  16, 48, 0},
        {8,  1,  48, 16, 0},
        {16, 5,  0,  0,  0},
        {16, 5,  48, 48, 0},
        {16, 6,  32, 32, 0},
        {16, 7,  24, 24, 0},
        {16, 1,  0,  0,  LR_MONOCHROME},
        {16, 1,  48, 48, LR_MONOCHROME},
        {16, 2,  32, 32, LR_MONOCHROME},
        {16, 3,  24, 24, LR_MONOCHROME},
        {16, 4,  16, 16, LR_MONOCHROME},
        {16, 6,  0,  0,  LR_DEFAULTSIZE},
        {16, 5,  48, 48, LR_DEFAULTSIZE},
        {24, 5,  0,  0,  0},
        {24, 5,  48, 48, 0},
        {24, 6,  32, 32, 0},
        {24, 7,  24, 24, 0},
        {24, 8,  16, 16, 0},
        {16, 8,  16, 16, 0},
        {24, 1,  0,  0,  LR_MONOCHROME},
        {24, 1,  48, 48, LR_MONOCHROME},
        {24, 2,  32, 32, LR_MONOCHROME},
        {24, 3,  24, 24, LR_MONOCHROME},
        {24, 4,  16, 16, LR_MONOCHROME},
        {24, 6,  0,  0,  LR_DEFAULTSIZE},
        {24, 5,  48, 48, LR_DEFAULTSIZE},
        {32, 9,  0,  0,  0},
        {32, 9,  48, 48, 0},
        {32, 10, 32, 32, 0},
        {32, 11, 24, 24, 0},
        {32, 12, 16, 16, 0},
        {32, 1,  0,  0,  LR_MONOCHROME},
        {32, 1,  48, 48, LR_MONOCHROME},
        {32, 2,  32, 32, LR_MONOCHROME},
        {32, 3,  24, 24, LR_MONOCHROME},
        {32, 4,  16, 16, LR_MONOCHROME},
        {32, 10, 0,  0,  LR_DEFAULTSIZE},
        {32, 9,  48, 48, LR_DEFAULTSIZE},
    };

    hMod = GetModuleHandle(NULL);
    ok(hMod != NULL, "\n");
    /* Find our cursor directory resource */
    hResource = FindResourceA(hMod,
                            MAKEINTRESOURCE(IDI_TEST),
                            RT_GROUP_ICON);
    ok(hResource != NULL, "\n");

    hMem = LoadResource(hMod, hResource);
    ok(hMem != NULL, "\n");

    lpResource = LockResource(hMem);
    ok(lpResource != NULL, "\n");

    dm.dmSize = sizeof(dm);
    dm.dmDriverExtra = 0;

    ok(EnumDisplaySettingsW(NULL, ENUM_CURRENT_SETTINGS, &dm), "\n");

    dwOrigBpp = dm.dmBitsPerPel;

    for (i = 0; i < sizeof(TestData)/sizeof(TestData[0]); i++)
    {
        dm.dmBitsPerPel = TestData[i].bpp;
        if (ChangeDisplaySettingsExW(NULL, &dm, NULL, 0, NULL) != DISP_CHANGE_SUCCESSFUL)
        {
            skip("Unable to change bpp to %lu.\n", dm.dmBitsPerPel);
            continue;
        }
        wResId = LookupIconIdFromDirectoryEx(lpResource, TRUE, TestData[i].cxDesired, TestData[i].cyDesired, TestData[i].flags);
        ok(wResId == TestData[i].wResId, "Got %d, expected %d for %dx%dx%lu, flags %x.\n",
            wResId,
            TestData[i].wResId,
            TestData[i].cxDesired,
            TestData[i].cyDesired,
            TestData[i].bpp,
            TestData[i].flags);
    }

    /* Restore */
    dm.dmBitsPerPel = dwOrigBpp;
    ok(ChangeDisplaySettingsExW(NULL, &dm, NULL, 0, NULL) == DISP_CHANGE_SUCCESSFUL, "\n");

    FreeResource(hMem);

    /* Synthetic directories: what Windows 11 26100 returns on a 32 bpp display.
     * Size decides first (plain distance, a bigger image is not preferred), the
     * colour depth only breaks ties, and an equal-depth tie goes to the bigger
     * image. Entries are listed as width@bpp; ids are 100 + the entry index. */
    if (dwOrigBpp == 32)
    {
        typedef struct { int w, bpp; } SYNTH_ENTRY;
        static const SYNTH_ENTRY eA[] = {{48,4},{48,8},{32,32},{16,32}};
        static const SYNTH_ENTRY eB[] = {{48,8},{32,32}};
        static const SYNTH_ENTRY eC[] = {{48,32},{32,32},{16,32}};
        static const SYNTH_ENTRY eD[] = {{256,32},{48,32},{32,32},{16,32}};
        static const SYNTH_ENTRY eE[] = {{48,8},{32,8},{16,8}};
        static const SYNTH_ENTRY eF[] = {{32,32},{16,32}};
        static const SYNTH_ENTRY eG[] = {{64,32},{32,32}};
        static const SYNTH_ENTRY eH[] = {{16,32},{48,32}};
        static const SYNTH_ENTRY eI[] = {{24,32},{48,32}};
        static const SYNTH_ENTRY eJ[] = {{48,4},{48,8},{48,32},{32,32}};
        static const SYNTH_ENTRY eK[] = {{48,24},{32,32}};
        static const SYNTH_ENTRY eL[] = {{32,32},{32,8},{16,32}};
        static const SYNTH_ENTRY eM[] = {{40,32},{48,32},{32,32}};
        static const SYNTH_ENTRY eN[] = {{20,32},{16,32}};
        static const SYNTH_ENTRY eO[] = {{48,8},{32,32},{16,32}};
        static const SYNTH_ENTRY eP[] = {{48,8},{32,8},{16,32}};
        static const SYNTH_ENTRY eQ[] = {{32,4},{16,32}};
        static const struct
        {
            const SYNTH_ENTRY *e;
            int n;
            int want;
            int expected;   /* entry index */
        } Synth[] =
        {
            { eA, 4, 40, 2 }, { eA, 4, 20, 3 },
            { eB, 2, 40, 1 }, { eB, 2, 46, 0 }, { eB, 2, 34, 1 }, { eB, 2, 48, 0 },
            { eC, 3, 40, 0 }, { eC, 3, 36, 1 }, { eC, 3, 44, 0 },
            { eD, 4, 60, 1 }, { eD, 4, 40, 1 },
            { eE, 3, 40, 0 },
            { eF, 2, 40, 0 }, { eF, 2, 20, 1 },
            { eG, 2, 40, 1 }, { eG, 2, 48, 0 },
            { eH, 2, 32, 1 },
            { eI, 2, 32, 0 },
            { eJ, 4, 40, 2 },
            { eK, 2, 40, 1 },
            { eL, 3, 24, 0 },
            { eM, 3, 44, 1 },
            { eN, 2, 18, 0 },
            { eO, 3, 128, 0 },
            { eP, 3, 40, 0 },
            { eQ, 2, 32, 0 }, { eQ, 2, 24, 1 },
        };
        SYNTH_ICONDIR dir;
        UINT j;

        for (i = 0; i < ARRAYSIZE(Synth); i++)
        {
            ZeroMemory(&dir, sizeof(dir));
            dir.idType = 1;
            dir.idCount = Synth[i].n;
            for (j = 0; j < (UINT)Synth[i].n; j++)
            {
                dir.idEntries[j].bWidth = Synth[i].e[j].w == 256 ? 0 : Synth[i].e[j].w;
                dir.idEntries[j].bHeight = dir.idEntries[j].bWidth;
                dir.idEntries[j].bColorCount = Synth[i].e[j].bpp < 8 ? (1 << Synth[i].e[j].bpp) : 0;
                dir.idEntries[j].wPlanes = 1;
                dir.idEntries[j].wBitCount = Synth[i].e[j].bpp;
                dir.idEntries[j].dwBytesInRes = 40 + Synth[i].e[j].w * Synth[i].e[j].w * Synth[i].e[j].bpp / 8;
                dir.idEntries[j].nID = 100 + j;
            }
            wResId = LookupIconIdFromDirectoryEx((PBYTE)&dir, TRUE, Synth[i].want, Synth[i].want, 0);
            ok(wResId == 100 + Synth[i].expected, "Synth %u (want %d): got %d, expected %dpx@%dbpp\n",
               i, Synth[i].want, wResId, Synth[i].e[Synth[i].expected].w, Synth[i].e[Synth[i].expected].bpp);
        }
    }
    else
    {
        skip("Synthetic directory rows need a 32 bpp display (have %lu).\n", dwOrigBpp);
    }

    /* Test invalid directory */
    StartSeh()
        SetLastError(0xdeadbeef);
        wResId = LookupIconIdFromDirectoryEx((PBYTE)(LONG_PTR)0xdeadbeef, TRUE, 0, 0, LR_DEFAULTSIZE);
        ok_eq_int(wResId, 0);
        ok_eq_ulong(GetLastError(), 0xdeadbeef);
    EndSeh(STATUS_SUCCESS);
}
