/*
 * PROJECT:     LiberNT API tests
 * LICENSE:     GPL-3.0-or-later (https://spdx.org/licenses/GPL-3.0-or-later)
 * PURPOSE:     A hand-made .evtx file with hostile records, for reader robustness rows
 * COPYRIGHT:   Copyright 2026 LeewayOpenSoftware
 *
 * One chunk: valid record 1, a name offset that wraps a 32-bit sum, a template offset
 * that wraps, a template that instantiates itself twice (fan-out), valid record 5.
 * A reader must return records 1 and 5 and nothing else, and must not crash.
 */

#define CRAFT_CHUNK 0x10000

static DWORD craft_crc(DWORD state, const BYTE *p, SIZE_T n)
{
    static DWORD table[256];
    DWORD i, j, c;

    if (!table[1])
        for (i = 0; i < 256; i++)
        {
            for (c = i, j = 0; j < 8; j++)
                c = (c & 1) ? 0xEDB88320 ^ (c >> 1) : c >> 1;
            table[i] = c;
        }
    while (n--)
        state = table[(state ^ *p++) & 0xFF] ^ (state >> 8);
    return state;
}

struct craft
{
    BYTE *c;
    DWORD pos;
};

static void c8(struct craft *b, BYTE v) { if (b->pos < CRAFT_CHUNK) b->c[b->pos++] = v; }
static void c16(struct craft *b, WORD v) { c8(b, (BYTE)v); c8(b, (BYTE)(v >> 8)); }
static void c32(struct craft *b, DWORD v) { c16(b, (WORD)v); c16(b, (WORD)(v >> 16)); }
static void c64(struct craft *b, ULONGLONG v) { c32(b, (DWORD)v); c32(b, (DWORD)(v >> 32)); }

static void cname(struct craft *b, const WCHAR *name)
{
    DWORD i, len = lstrlenW(name);
    c32(b, b->pos + 4);          /* defined right here */
    c32(b, 0);
    c16(b, 0);
    c16(b, (WORD)len);
    for (i = 0; i < len; i++) c16(b, name[i]);
    c16(b, 0);
}

static void copen(struct craft *b, const WCHAR *name)
{
    c8(b, 0x01); c16(b, 0xFFFF); c32(b, 0);
    cname(b, name);
    c8(b, 0x02);
}

static void ctext(struct craft *b, const WCHAR *name, const WCHAR *text)
{
    DWORD i, len = lstrlenW(text);
    copen(b, name);
    c8(b, 0x05); c8(b, 0x01); c16(b, (WORD)len);
    for (i = 0; i < len; i++) c16(b, text[i]);
    c8(b, 0x04);
}

static DWORD cstart(struct craft *b, ULONGLONG id)
{
    DWORD start = b->pos;
    c32(b, 0x00002a2a); c32(b, 0); c64(b, id); c64(b, 0x01DB000000000000ULL);
    c8(b, 0x0F); c8(b, 1); c8(b, 1); c8(b, 0);
    return start;
}

static void cend(struct craft *b, DWORD start)
{
    DWORD size = b->pos + 4 - start;
    c32(b, size);
    memcpy(b->c + start + 4, &size, 4);
}

static void cvalid(struct craft *b, ULONGLONG id, const WCHAR *idtext)
{
    DWORD r = cstart(b, id);
    copen(b, L"Event");
    copen(b, L"System");
    ctext(b, L"EventID", L"7");
    ctext(b, L"EventRecordID", idtext);
    ctext(b, L"Channel", L"Malformed");
    c8(b, 0x04); c8(b, 0x04); c8(b, 0x00);
    c32(b, 0);
    cend(b, r);
}

static BOOL craft_malformed_evtx(const WCHAR *path)
{
    BYTE *f = HeapAlloc(GetProcessHeap(), HEAP_ZERO_MEMORY, 4096 + CRAFT_CHUNK);
    struct craft b;
    DWORD r, def, state, last, done;
    HANDLE file;
    BOOL ret;

    if (!f) return FALSE;
    b.c = f + 4096;
    b.pos = 512;
    last = b.pos; cvalid(&b, 1, L"1");
    last = b.pos; r = cstart(&b, 2);
    c8(&b, 0x01); c16(&b, 0xFFFF); c32(&b, 0); c32(&b, 0xFFFFFFFA); c8(&b, 0x03); c8(&b, 0x00); c32(&b, 0);
    cend(&b, r);
    last = b.pos; r = cstart(&b, 3);
    c8(&b, 0x0C); c8(&b, 0x01); c32(&b, 0); c32(&b, 0xFFFFFFF0); c32(&b, 0);
    cend(&b, r);
    last = b.pos; r = cstart(&b, 4);
    c8(&b, 0x0C); c8(&b, 0x01); c32(&b, 0x11111111);
    def = b.pos + 4;
    c32(&b, def); c32(&b, 0);
    c32(&b, 0x11111111); c32(&b, 0); c32(&b, 0); c32(&b, 0);
    c32(&b, 4 + 10 + 10 + 1);
    c8(&b, 0x0F); c8(&b, 1); c8(&b, 1); c8(&b, 0);
    c8(&b, 0x0C); c8(&b, 0x01); c32(&b, 0x11111111); c32(&b, def);
    c8(&b, 0x0C); c8(&b, 0x01); c32(&b, 0x11111111); c32(&b, def);
    c8(&b, 0x00); c32(&b, 0);
    cend(&b, r);
    last = b.pos; cvalid(&b, 5, L"5");

    memcpy(b.c, "ElfChnk", 8);
    *(ULONGLONG *)(b.c + 8) = 1; *(ULONGLONG *)(b.c + 16) = 5;
    *(ULONGLONG *)(b.c + 24) = 1; *(ULONGLONG *)(b.c + 32) = 5;
    *(DWORD *)(b.c + 40) = 128; *(DWORD *)(b.c + 44) = last; *(DWORD *)(b.c + 48) = b.pos;
    *(DWORD *)(b.c + 52) = ~craft_crc(0xFFFFFFFF, b.c + 512, b.pos - 512);
    state = craft_crc(0xFFFFFFFF, b.c, 120);
    state = craft_crc(state, b.c + 128, 384);
    *(DWORD *)(b.c + 124) = ~state;
    memcpy(f, "ElfFile", 8);
    *(ULONGLONG *)(f + 24) = 6; *(DWORD *)(f + 32) = 128; *(WORD *)(f + 36) = 1; *(WORD *)(f + 38) = 3;
    *(WORD *)(f + 40) = 4096; *(WORD *)(f + 42) = 1;
    *(DWORD *)(f + 124) = ~craft_crc(0xFFFFFFFF, f, 120);

    file = CreateFileW(path, GENERIC_WRITE, 0, NULL, CREATE_ALWAYS, 0, NULL);
    ret = file != INVALID_HANDLE_VALUE && WriteFile(file, f, 4096 + CRAFT_CHUNK, &done, NULL) && done == 4096 + CRAFT_CHUNK;
    if (file != INVALID_HANDLE_VALUE) CloseHandle(file);
    HeapFree(GetProcessHeap(), 0, f);
    return ret;
}
