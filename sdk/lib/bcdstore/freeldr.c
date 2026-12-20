/*
 * PROJECT:     Orosi
 * LICENSE:     MIT (https://spdx.org/licenses/MIT)
 * PURPOSE:     Boot configuration store: FreeLoader (freeldr.ini) provider
 * COPYRIGHT:   Copyright 2026 Leeway Open Software
 *
 * Presents freeldr.ini as a synthetic BCD store. Only this file knows ini
 * syntax. It is a line editor: lines it does not change are written back
 * byte for byte (comments, unknown keys and sections, order, line endings),
 * so a no-op write produces an identical file.
 *
 *   {bootmgr}  timeout <-> [FREELOADER] TimeOut, default <-> DefaultOS,
 *              displayorder <-> order of the [Operating Systems] lines.
 *   OS loader  one per [Operating Systems] line; description = its quoted
 *              text; boolean/integer elements = switches in Options=.
 */

#include "bcdp.h"
#include <stdlib.h>

/* Name-based object ids: UUID v5 over this namespace and the section name */
static const GUID FreeLoaderNamespace =
    { 0x6f3a1c9e, 0x2b7d, 0x4d5a, { 0x9e, 0x61, 0x0c, 0x84, 0xb1, 0xf2, 0xa7, 0xd3 } };

#define INI_LINE_MAX 1024
#define OS_SECTION   "Operating Systems"
#define FL_SECTION   "FREELOADER"
#define ID_KEY       "BcdObjectId"

/* ---- line storage ---- */

static PSTR
DupA(PCSTR Text, SIZE_T Length)
{
    PSTR Copy = BcdpAlloc(Length + 1);
    if (Copy)
        CopyMemory(Copy, Text, Length);
    return Copy;
}

static BOOL
IniInsertLine(PBCD_STORE Store, ULONG Index, PCSTR Text)
{
    PSTR Copy;
    PCSTR Eol;

    if (Store->LineCount == Store->LineCapacity)
    {
        ULONG Capacity = Store->LineCapacity ? Store->LineCapacity * 2 : 64;
        PINI_LINE Grown = BcdpReAlloc(Store->Lines, Capacity * sizeof(INI_LINE));
        if (!Grown)
            return FALSE;
        Store->Lines = Grown;
        Store->LineCapacity = Capacity;
    }
    Copy = DupA(Text, strlen(Text));
    if (!Copy)
        return FALSE;

    /* New lines use the file's line ending (that of the first line) */
    Eol = Store->LineCount ? Store->Lines[0].Eol : "\r\n";
    if (!*Eol)
        Eol = "\r\n";
    /* Inserting after an unterminated last line: terminate it */
    if (Index == Store->LineCount && Index > 0 && !*Store->Lines[Index - 1].Eol)
    {
        Store->Lines[Index - 1].Eol = Eol;
        Eol = "";
    }
    MoveMemory(&Store->Lines[Index + 1], &Store->Lines[Index], (Store->LineCount - Index) * sizeof(INI_LINE));
    Store->Lines[Index].Text = Copy;
    Store->Lines[Index].Eol = Eol;
    Store->LineCount++;
    Store->Dirty = TRUE;
    return TRUE;
}

static VOID
IniDeleteLine(PBCD_STORE Store, ULONG Index)
{
    PCSTR Eol = Store->Lines[Index].Eol;

    BcdFree(Store->Lines[Index].Text);
    MoveMemory(&Store->Lines[Index], &Store->Lines[Index + 1], (Store->LineCount - Index - 1) * sizeof(INI_LINE));
    Store->LineCount--;
    /* Keep "no newline at end of file" on the new last line */
    if (Index == Store->LineCount && Index > 0 && !*Eol)
        Store->Lines[Index - 1].Eol = "";
    Store->Dirty = TRUE;
}

static BOOL
IniReplaceLine(PBCD_STORE Store, ULONG Index, PCSTR Text)
{
    PSTR Copy;

    if (strcmp(Store->Lines[Index].Text, Text) == 0)
        return TRUE;
    Copy = DupA(Text, strlen(Text));
    if (!Copy)
        return FALSE;
    BcdFree(Store->Lines[Index].Text);
    Store->Lines[Index].Text = Copy;
    Store->Dirty = TRUE;
    return TRUE;
}

/* ---- ini syntax ---- */

static PCSTR
SkipSpaces(PCSTR p)
{
    while (*p == ' ' || *p == '\t')
        p++;
    return p;
}

static SIZE_T
TrimmedLength(PCSTR p, SIZE_T Length)
{
    while (Length && (p[Length - 1] == ' ' || p[Length - 1] == '\t'))
        Length--;
    return Length;
}

/* Text of the line with a UTF-8 BOM on the first line skipped */
static PCSTR
LineText(PBCD_STORE Store, ULONG Index)
{
    PCSTR Text = Store->Lines[Index].Text;
    if (Index == 0 && (UCHAR)Text[0] == 0xEF && (UCHAR)Text[1] == 0xBB && (UCHAR)Text[2] == 0xBF)
        Text += 3;
    return Text;
}

/* "[Name]" -> Name (pointer and length) */
static BOOL
IsSectionHeader(PBCD_STORE Store, ULONG Index, PCSTR *Name, SIZE_T *Length)
{
    PCSTR p = SkipSpaces(LineText(Store, Index)), End;

    if (*p != '[')
        return FALSE;
    End = strchr(p, ']');
    if (!End)
        return FALSE;
    *Name = SkipSpaces(p + 1);
    *Length = TrimmedLength(*Name, End - *Name);
    return TRUE;
}

static BOOL
NameEquals(PCSTR Name, SIZE_T Length, PCSTR Wanted, SIZE_T WantedLength)
{
    return Length == WantedLength && _strnicmp(Name, Wanted, Length) == 0;
}

static LONG
FindSection(PBCD_STORE Store, PCSTR Wanted, SIZE_T WantedLength)
{
    PCSTR Name;
    SIZE_T Length;
    ULONG i;

    for (i = 0; i < Store->LineCount; i++)
        if (IsSectionHeader(Store, i, &Name, &Length) && NameEquals(Name, Length, Wanted, WantedLength))
            return (LONG)i;
    return -1;
}

static ULONG
SectionEnd(PBCD_STORE Store, LONG Header)
{
    PCSTR Name;
    SIZE_T Length;
    ULONG i;

    for (i = (ULONG)Header + 1; i < Store->LineCount; i++)
        if (IsSectionHeader(Store, i, &Name, &Length))
            break;
    return i;
}

static BOOL
IsComment(PCSTR p)
{
    p = SkipSpaces(p);
    return *p == ';' || *p == '#' || *p == '\0';
}

/* Splits "Key=Value": key (trimmed) and value (leading spaces skipped) */
static BOOL
SplitKey(PCSTR Text, PCSTR *Key, SIZE_T *KeyLength, PCSTR *Value)
{
    PCSTR p = SkipSpaces(Text), Eq;

    if (IsComment(p) || *p == '[')
        return FALSE;
    Eq = strchr(p, '=');
    if (!Eq)
        return FALSE;
    *Key = p;
    *KeyLength = TrimmedLength(p, Eq - p);
    *Value = SkipSpaces(Eq + 1);
    return TRUE;
}

static LONG
FindKey(PBCD_STORE Store, LONG Header, PCSTR Wanted)
{
    ULONG i, End;
    PCSTR Key, Value;
    SIZE_T Length;

    if (Header < 0)
        return -1;
    End = SectionEnd(Store, Header);
    for (i = (ULONG)Header + 1; i < End; i++)
        if (SplitKey(Store->Lines[i].Text, &Key, &Length, &Value) && NameEquals(Key, Length, Wanted, strlen(Wanted)))
            return (LONG)i;
    return -1;
}

/* Value of Key in Section, trimmed, copied to Buffer */
static BOOL
GetKey(PBCD_STORE Store, LONG Header, PCSTR Wanted, PSTR Buffer, SIZE_T Size)
{
    LONG Line = FindKey(Store, Header, Wanted);
    PCSTR Key, Value;
    SIZE_T Length;

    if (Line < 0 || !SplitKey(Store->Lines[Line].Text, &Key, &Length, &Value))
        return FALSE;
    StringCbCopyNA(Buffer, Size, Value, TrimmedLength(Value, strlen(Value)));
    return TRUE;
}

/* Sets Key=Value in Section, keeping the original key spelling; inserts after
 * the last non-blank line of the section when absent */
static BOOL
SetKey(PBCD_STORE Store, LONG Header, PCSTR Wanted, PCSTR NewValue)
{
    CHAR Line[INI_LINE_MAX];
    LONG Index = FindKey(Store, Header, Wanted);
    PCSTR Key, Value;
    SIZE_T Length;
    ULONG Insert;

    if (Index >= 0)
    {
        PCSTR Text = Store->Lines[Index].Text;
        SplitKey(Text, &Key, &Length, &Value);
        /* keep everything up to and including '=' and the following spaces */
        StringCbCopyNA(Line, sizeof(Line), Text, Value - Text);
        StringCbCatA(Line, sizeof(Line), NewValue);
        return IniReplaceLine(Store, Index, Line);
    }

    Insert = SectionEnd(Store, Header);
    while (Insert > (ULONG)Header + 1 && IsComment(Store->Lines[Insert - 1].Text))
        Insert--;
    StringCbPrintfA(Line, sizeof(Line), "%s=%s", Wanted, NewValue);
    return IniInsertLine(Store, Insert, Line);
}

static BOOL
DeleteKey(PBCD_STORE Store, LONG Header, PCSTR Wanted)
{
    LONG Index = FindKey(Store, Header, Wanted);
    if (Index < 0)
        return FALSE;
    IniDeleteLine(Store, (ULONG)Index);
    return TRUE;
}

/* ---- OS entries ---- */

typedef struct _FL_ENTRY
{
    ULONG Line;                 /* line in [Operating Systems] */
    CHAR Name[128];             /* key: section name (or legacy path) */
    CHAR Description[256];      /* quoted text */
    LONG Section;               /* header line of [Name], -1 for legacy entries */
    GUID Id;
} FL_ENTRY, *PFL_ENTRY;

static VOID
EntryId(PBCD_STORE Store, PFL_ENTRY Entry)
{
    CHAR Lower[128], Buffer[64];
    WCHAR Wide[64];
    SIZE_T i, Length;

    if (Entry->Section >= 0 && GetKey(Store, Entry->Section, ID_KEY, Buffer, sizeof(Buffer)))
    {
        MultiByteToWideChar(CP_ACP, 0, Buffer, -1, Wide, RTL_NUMBER_OF(Wide));
        if (BcdStringToGuid(Wide, &Entry->Id))
            return;
    }
    /* N2: trimmed, lower-cased name */
    Length = strlen(Entry->Name);
    for (i = 0; i < Length && i < sizeof(Lower) - 1; i++)
        Lower[i] = (CHAR)((Entry->Name[i] >= 'A' && Entry->Name[i] <= 'Z') ? Entry->Name[i] + 32 : Entry->Name[i]);
    BcdpUuidV5(&FreeLoaderNamespace, Lower, i, &Entry->Id);
}

static BOOL
ParseEntry(PBCD_STORE Store, ULONG Line, PFL_ENTRY Entry)
{
    PCSTR Key, Value, Close;
    SIZE_T Length;

    if (!SplitKey(Store->Lines[Line].Text, &Key, &Length, &Value) || Length == 0)
        return FALSE;
    ZeroMemory(Entry, sizeof(*Entry));
    Entry->Line = Line;
    StringCbCopyNA(Entry->Name, sizeof(Entry->Name), Key, Length);
    if (*Value == '"' && (Close = strchr(Value + 1, '"')) != NULL)
        StringCbCopyNA(Entry->Description, sizeof(Entry->Description), Value + 1, Close - Value - 1);
    else
        StringCbCopyNA(Entry->Description, sizeof(Entry->Description), Value, TrimmedLength(Value, strlen(Value)));
    Entry->Section = FindSection(Store, Entry->Name, strlen(Entry->Name));
    EntryId(Store, Entry);
    return TRUE;
}

/* All entries in display order. Caller frees. */
static ULONG
GetEntries(PBCD_STORE Store, PFL_ENTRY *Entries)
{
    LONG Header = FindSection(Store, OS_SECTION, sizeof(OS_SECTION) - 1);
    PFL_ENTRY List;
    ULONG Count = 0, i, End;

    *Entries = NULL;
    if (Header < 0)
        return 0;
    End = SectionEnd(Store, Header);
    List = BcdpAlloc((End - Header) * sizeof(FL_ENTRY));
    if (!List)
        return 0;
    for (i = (ULONG)Header + 1; i < End; i++)
        if (ParseEntry(Store, i, &List[Count]))
            Count++;
    *Entries = List;
    return Count;
}

static BOOL
FindEntry(PBCD_STORE Store, const GUID *Id, PFL_ENTRY Out)
{
    PFL_ENTRY Entries;
    ULONG Count = GetEntries(Store, &Entries), i;
    BOOL Found = FALSE;

    for (i = 0; i < Count && !Found; i++)
    {
        if (IsEqualGUID(&Entries[i].Id, Id))
        {
            *Out = Entries[i];
            Found = TRUE;
        }
    }
    BcdFree(Entries);
    return Found;
}

/* ---- Options= switches ---- */

#define MAX_TOKENS 64

typedef struct _FL_OPTIONS
{
    CHAR Buffer[INI_LINE_MAX];
    PSTR Tokens[MAX_TOKENS];
    ULONG Count;
} FL_OPTIONS;

/* FALSE when the text does not fit the buffer or has more than MAX_TOKENS switches */
static BOOL
SplitOptions(PCSTR Text, FL_OPTIONS *Options)
{
    PSTR p;
    BOOL Fits = SUCCEEDED(StringCbCopyA(Options->Buffer, sizeof(Options->Buffer), Text));

    Options->Count = 0;
    for (p = Options->Buffer; *p;)
    {
        while (*p == ' ' || *p == '\t')
            *p++ = '\0';
        if (!*p)
            break;
        if (Options->Count == MAX_TOKENS)
            return FALSE;
        Options->Tokens[Options->Count++] = p;
        while (*p && *p != ' ' && *p != '\t')
            p++;
    }
    return Fits;
}

static BOOL
JoinOptions(FL_OPTIONS *Options, PSTR Out, SIZE_T Size)
{
    ULONG i;

    Out[0] = '\0';
    for (i = 0; i < Options->Count; i++)
    {
        if (!Options->Tokens[i])
            continue;
        if ((Out[0] && FAILED(StringCbCatA(Out, Size, " "))) ||
            FAILED(StringCbCatA(Out, Size, Options->Tokens[i])))
            return FALSE;
    }
    return TRUE;
}

/* Switch name without '/', compared case-insensitively; Prefix matches "NAME=" / "NAME:" forms */
static BOOL
TokenIs(PCSTR Token, PCSTR Name, BOOL Prefix)
{
    SIZE_T Length = strlen(Name);

    if (*Token == '/')
        Token++;
    if (_strnicmp(Token, Name, Length) != 0)
        return FALSE;
    return Prefix ? TRUE : Token[Length] == '\0';
}

/* The switch an element maps to, for presence-style booleans */
static PCSTR
BooleanSwitch(ULONG Element)
{
    switch (Element)
    {
        case BCDE_OSLOADER_DEBUG:     return "DEBUG";
        case BCDE_OSLOADER_ONECPU:    return "ONECPU";
        case BCDE_OSLOADER_BOOTLOG:   return "BOOTLOG";
        case BCDE_OSLOADER_SOS:       return "SOS";
        case BCDE_OSLOADER_BASEVIDEO: return "BASEVIDEO";
        case BCDE_OSLOADER_QUIETBOOT: return "NOGUIBOOT";
        case BCDE_OSLOADER_PCILOCK:   return "PCILOCK";
        default:                      return NULL;
    }
}

static BOOL
IsKnownToken(PCSTR Token)
{
    static const ULONG Booleans[] = { BCDE_OSLOADER_DEBUG, BCDE_OSLOADER_ONECPU, BCDE_OSLOADER_BOOTLOG,
                                      BCDE_OSLOADER_SOS, BCDE_OSLOADER_BASEVIDEO, BCDE_OSLOADER_QUIETBOOT,
                                      BCDE_OSLOADER_PCILOCK };
    ULONG i;

    for (i = 0; i < RTL_NUMBER_OF(Booleans); i++)
        if (TokenIs(Token, BooleanSwitch(Booleans[i]), FALSE))
            return TRUE;
    return TokenIs(Token, "SAFEBOOT:", TRUE) || TokenIs(Token, "NUMPROC=", TRUE) || TokenIs(Token, "MAXMEM=", TRUE) ||
           TokenIs(Token, "DEBUGPORT=", TRUE) || TokenIs(Token, "BAUDRATE=", TRUE) || TokenIs(Token, "CHANNEL=", TRUE) ||
           TokenIs(Token, "USBTARGET=", TRUE);
}

/* Reads the entry's options text: Options= of its section, or the text after
 * the description on a legacy [Operating Systems] line */
static BOOL
GetEntryOptions(PBCD_STORE Store, PFL_ENTRY Entry, PSTR Buffer, SIZE_T Size)
{
    PCSTR Key, Value, Close;
    SIZE_T Length;

    LONG Line;

    Buffer[0] = '\0';
    if (Entry->Section >= 0)
    {
        Line = FindKey(Store, Entry->Section, "Options");
        if (Line < 0 || !SplitKey(Store->Lines[Line].Text, &Key, &Length, &Value))
            return TRUE;
        return SUCCEEDED(StringCbCopyNA(Buffer, Size, Value, TrimmedLength(Value, strlen(Value))));
    }
    SplitKey(Store->Lines[Entry->Line].Text, &Key, &Length, &Value);
    if (*Value == '"' && (Close = strchr(Value + 1, '"')) != NULL)
        return SUCCEEDED(StringCbCopyA(Buffer, Size, SkipSpaces(Close + 1)));
    return TRUE;
}

static BOOL
SetEntryOptions(PBCD_STORE Store, PFL_ENTRY Entry, PCSTR Options)
{
    CHAR Line[INI_LINE_MAX];
    PCSTR Text, Key, Value, Close;
    SIZE_T Length;

    if (Entry->Section >= 0)
    {
        if (!*Options && FindKey(Store, Entry->Section, "Options") < 0)
            return TRUE;
        return SetKey(Store, Entry->Section, "Options", Options);
    }
    Text = Store->Lines[Entry->Line].Text;
    SplitKey(Text, &Key, &Length, &Value);
    if (*Value != '"' || (Close = strchr(Value + 1, '"')) == NULL)
        return FALSE;
    StringCbCopyNA(Line, sizeof(Line), Text, Close + 1 - Text);
    if (*Options)
    {
        StringCbCatA(Line, sizeof(Line), " ");
        StringCbCatA(Line, sizeof(Line), Options);
    }
    return IniReplaceLine(Store, Entry->Line, Line);
}

static LONG
FindToken(FL_OPTIONS *Options, PCSTR Name, BOOL Prefix)
{
    ULONG i;
    for (i = 0; i < Options->Count; i++)
        if (Options->Tokens[i] && TokenIs(Options->Tokens[i], Name, Prefix))
            return (LONG)i;
    return -1;
}

/* ---- element access for OS entries ---- */

static DWORD
EntryGet(PBCD_STORE Store, PFL_ENTRY Entry, ULONG Element, PBCD_VALUE Value)
{
    CHAR Text[INI_LINE_MAX], Path[MAX_PATH];
    WCHAR Wide[INI_LINE_MAX];
    FL_OPTIONS Options;
    PCSTR Name, Slash;
    LONG Token;
    ULONG i;

    /* reads tolerate an over-long Options line: what fits is reported */
    GetEntryOptions(Store, Entry, Text, sizeof(Text));
    SplitOptions(Text, &Options);

    switch (Element)
    {
        case BCDE_LIBRARY_DESCRIPTION:
            MultiByteToWideChar(CP_ACP, 0, Entry->Description, -1, Wide, RTL_NUMBER_OF(Wide));
            Value->String = BcdpDupString(Wide);
            break;

        case BCDE_OSLOADER_SYSTEMROOT:
            if (Entry->Section >= 0)
            {
                if (!GetKey(Store, Entry->Section, "SystemPath", Path, sizeof(Path)))
                    return ERROR_NOT_FOUND;
            }
            else
            {
                StringCbCopyA(Path, sizeof(Path), Entry->Name);
            }
            /* strip quotes and the ARC device: "multi(0)...\ReactOS" -> \ReactOS */
            Name = Path[0] == '"' ? Path + 1 : Path;
            if (Path[0] == '"' && strlen(Path) > 1 && Path[strlen(Path) - 1] == '"')
                Path[strlen(Path) - 1] = '\0';
            Slash = strchr(Name, '\\');
            MultiByteToWideChar(CP_ACP, 0, Slash ? Slash : Name, -1, Wide, RTL_NUMBER_OF(Wide));
            Value->String = BcdpDupString(Wide);
            break;

        case BCDE_LIBRARY_LOADOPTIONS:
            for (i = 0; i < Options.Count; i++)
                if (IsKnownToken(Options.Tokens[i]))
                    Options.Tokens[i] = NULL;
            JoinOptions(&Options, Text, sizeof(Text));
            if (!Text[0])
                return ERROR_NOT_FOUND;
            MultiByteToWideChar(CP_ACP, 0, Text, -1, Wide, RTL_NUMBER_OF(Wide));
            Value->String = BcdpDupString(Wide);
            break;

        case BCDE_OSLOADER_SAFEBOOT:
            Token = FindToken(&Options, "SAFEBOOT:", TRUE);
            if (Token < 0)
                return ERROR_NOT_FOUND;
            Name = Options.Tokens[Token] + (Options.Tokens[Token][0] == '/') + 9;
            if (_strnicmp(Name, "MINIMAL", 7) == 0)
                Value->Integer = BCD_SAFEBOOT_MINIMAL;
            else if (_strnicmp(Name, "NETWORK", 7) == 0)
                Value->Integer = BCD_SAFEBOOT_NETWORK;
            else if (_strnicmp(Name, "DSREPAIR", 8) == 0)
                Value->Integer = BCD_SAFEBOOT_DSREPAIR;
            else
                return ERROR_INVALID_DATA;
            break;

        case BCDE_OSLOADER_SAFEBOOTALTSHELL:
            Token = FindToken(&Options, "SAFEBOOT:", TRUE);
            if (Token < 0 || !strstr(_strupr(Options.Tokens[Token]), "(ALTERNATESHELL)"))
                return ERROR_NOT_FOUND;
            Value->Boolean = TRUE;
            break;

        case BCDE_OSLOADER_NUMPROC:
            Token = FindToken(&Options, "NUMPROC=", TRUE);
            if (Token < 0)
                return ERROR_NOT_FOUND;
            Value->Integer = strtoul(Options.Tokens[Token] + (Options.Tokens[Token][0] == '/') + 8, NULL, 10);
            break;

        case BCDE_OSLOADER_MAXMEM:
        case BCDE_LIBRARY_DEBUGGER_BAUDRATE:
        case BCDE_LIBRARY_DEBUGGER_CHANNEL:
            Name = Element == BCDE_OSLOADER_MAXMEM ? "MAXMEM=" : Element == BCDE_LIBRARY_DEBUGGER_BAUDRATE ? "BAUDRATE=" : "CHANNEL=";
            Token = FindToken(&Options, Name, TRUE);
            if (Token < 0)
                return ERROR_NOT_FOUND;
            Value->Integer = strtoul(Options.Tokens[Token] + (Options.Tokens[Token][0] == '/') + strlen(Name), NULL, 10);
            break;

        case BCDE_LIBRARY_DEBUGGER_PORT:
        case BCDE_LIBRARY_DEBUGGER_TYPE:
            Token = FindToken(&Options, "DEBUGPORT=", TRUE);
            if (Token < 0)
                return ERROR_NOT_FOUND;
            Name = Options.Tokens[Token] + (Options.Tokens[Token][0] == '/') + 10;
            if (Element == BCDE_LIBRARY_DEBUGGER_PORT)
            {
                if (_strnicmp(Name, "COM", 3) != 0)
                    return ERROR_NOT_FOUND;
                Value->Integer = strtoul(Name + 3, NULL, 10);
            }
            else
            {
                Value->Integer = _strnicmp(Name, "COM", 3) == 0 ? 0 : _strnicmp(Name, "1394", 4) == 0 ? 1 :
                                 _strnicmp(Name, "USB", 3) == 0 ? 2 : _strnicmp(Name, "NET", 3) == 0 ? 3 : 4;
            }
            break;

        case BCDE_LIBRARY_DEBUGGER_USBTARGET:
            Token = FindToken(&Options, "USBTARGET=", TRUE);
            if (Token < 0)
                return ERROR_NOT_FOUND;
            MultiByteToWideChar(CP_ACP, 0, Options.Tokens[Token] + (Options.Tokens[Token][0] == '/') + 10, -1, Wide, RTL_NUMBER_OF(Wide));
            Value->String = BcdpDupString(Wide);
            break;

        default:
            if (!BooleanSwitch(Element))
                return ERROR_NOT_FOUND;
            if (FindToken(&Options, BooleanSwitch(Element), FALSE) < 0)
                return ERROR_NOT_FOUND;
            Value->Boolean = TRUE;
            break;
    }

    Value->Format = BCD_FORMAT(Element);
    if ((Value->Format == BCD_FORMAT_STRING) && !Value->String)
        return ERROR_NOT_ENOUGH_MEMORY;
    if (Value->String)
        Value->Length = (ULONG)wcslen(Value->String) + 1;
    return ERROR_SUCCESS;
}

/* Value == NULL deletes the element */
static DWORD
EntrySet(PBCD_STORE Store, PFL_ENTRY Entry, ULONG Element, const BCD_VALUE *Value)
{
    CHAR Text[INI_LINE_MAX], New[INI_LINE_MAX], Token[64], Narrow[INI_LINE_MAX];
    FL_OPTIONS Options, Extra;
    LONG Index;
    ULONG i;
    PCSTR Mode;
    BOOL AltShell;

    if (Element == BCDE_LIBRARY_DESCRIPTION)
    {
        PCSTR Key, Rest, Close;
        SIZE_T Length;
        PCSTR Line = Store->Lines[Entry->Line].Text;

        if (!Value)
            return ERROR_NOT_SUPPORTED;     /* an entry always has a display name */
        if (!WideCharToMultiByte(CP_ACP, 0, Value->String, -1, Narrow, sizeof(Narrow), NULL, NULL) ||
            strchr(Narrow, '"'))
            return ERROR_INVALID_PARAMETER;
        SplitKey(Line, &Key, &Length, &Rest);
        /* keep "Key=" as written, replace the quoted text, keep trailing legacy switches */
        StringCbCopyNA(New, sizeof(New), Line, Rest - Line);
        StringCbCatA(New, sizeof(New), "\"");
        StringCbCatA(New, sizeof(New), Narrow);
        StringCbCatA(New, sizeof(New), "\"");
        if (*Rest == '"' && (Close = strchr(Rest + 1, '"')) != NULL)
            StringCbCatA(New, sizeof(New), Close + 1);
        return IniReplaceLine(Store, Entry->Line, New) ? ERROR_SUCCESS : ERROR_NOT_ENOUGH_MEMORY;
    }

    /* an edit must never drop switches it cannot hold: refuse instead of truncating */
    if (!GetEntryOptions(Store, Entry, Text, sizeof(Text)) || !SplitOptions(Text, &Options))
        return ERROR_BUFFER_OVERFLOW;

    switch (Element)
    {
        case BCDE_OSLOADER_SAFEBOOT:
        case BCDE_OSLOADER_SAFEBOOTALTSHELL:
            Index = FindToken(&Options, "SAFEBOOT:", TRUE);
            if (Element == BCDE_OSLOADER_SAFEBOOT)
            {
                if (!Value)
                {
                    /* freeldr cannot hold the alternate shell without safeboot */
                    if (Index >= 0)
                        Options.Tokens[Index] = NULL;
                    break;
                }
                AltShell = Index >= 0 && strstr(_strupr(Options.Tokens[Index]), "(ALTERNATESHELL)") != NULL;
                switch (Value->Integer)
                {
                    case BCD_SAFEBOOT_MINIMAL:  Mode = "MINIMAL"; break;
                    case BCD_SAFEBOOT_NETWORK:  Mode = "NETWORK"; break;
                    case BCD_SAFEBOOT_DSREPAIR: Mode = "DSREPAIR"; break;
                    default: return ERROR_INVALID_PARAMETER;
                }
            }
            else
            {
                /* the alternate shell is a suffix of the safeboot switch */
                if (Index < 0)
                    return (Value && Value->Boolean) ? ERROR_NOT_SUPPORTED : ERROR_SUCCESS;
                AltShell = Value && Value->Boolean;
                Mode = Options.Tokens[Index] + (Options.Tokens[Index][0] == '/') + 9;
                StringCbCopyA(Token, sizeof(Token), Mode);
                if (strchr(Token, '('))
                    *strchr(Token, '(') = '\0';
                Mode = Token;
            }
            StringCbPrintfA(New, sizeof(New), "/SAFEBOOT:%s%s", Mode, AltShell ? "(ALTERNATESHELL)" : "");
            StringCbCopyA(Token, sizeof(Token), New);
            if (Index >= 0)
                Options.Tokens[Index] = Token;
            else if (Options.Count < MAX_TOKENS)
                Options.Tokens[Options.Count++] = Token;
            else
                return ERROR_BUFFER_OVERFLOW;
            break;

        case BCDE_OSLOADER_NUMPROC:
            Index = FindToken(&Options, "NUMPROC=", TRUE);
            if (!Value)
            {
                if (Index >= 0)
                    Options.Tokens[Index] = NULL;
                break;
            }
            StringCbPrintfA(Token, sizeof(Token), "/NUMPROC=%I64u", Value->Integer);
            if (Index >= 0)
                Options.Tokens[Index] = Token;
            else if (Options.Count < MAX_TOKENS)
                Options.Tokens[Options.Count++] = Token;
            else
                return ERROR_BUFFER_OVERFLOW;
            break;

        case BCDE_OSLOADER_MAXMEM:
        case BCDE_LIBRARY_DEBUGGER_BAUDRATE:
        case BCDE_LIBRARY_DEBUGGER_CHANNEL:
        case BCDE_LIBRARY_DEBUGGER_PORT:
        case BCDE_LIBRARY_DEBUGGER_TYPE:
        case BCDE_LIBRARY_DEBUGGER_USBTARGET:
        {
            PCSTR Switch = Element == BCDE_OSLOADER_MAXMEM ? "MAXMEM=" : Element == BCDE_LIBRARY_DEBUGGER_BAUDRATE ? "BAUDRATE=" :
                           Element == BCDE_LIBRARY_DEBUGGER_CHANNEL ? "CHANNEL=" : Element == BCDE_LIBRARY_DEBUGGER_USBTARGET ? "USBTARGET=" : "DEBUGPORT=";
            Index = FindToken(&Options, Switch, TRUE);
            if (!Value)
            {
                if (Index >= 0)
                    Options.Tokens[Index] = NULL;
                break;
            }
            if (Element == BCDE_LIBRARY_DEBUGGER_USBTARGET)
            {
                if (!WideCharToMultiByte(CP_ACP, 0, Value->String, -1, Narrow, sizeof(Narrow), NULL, NULL) || strpbrk(Narrow, " /\""))
                    return ERROR_INVALID_PARAMETER;
                StringCbPrintfA(Token, sizeof(Token), "/USBTARGET=%s", Narrow);
            }
            else if (Element == BCDE_LIBRARY_DEBUGGER_TYPE)
            {
                /* the port type lives in the DEBUGPORT switch: a COM port keeps its number */
                PCSTR Kind = Value->Integer == 1 ? "1394" : Value->Integer == 2 ? "USB" : Value->Integer == 3 ? "NET" : NULL;
                if (!Kind)
                {
                    if (Index >= 0 && _strnicmp(Options.Tokens[Index] + (Options.Tokens[Index][0] == '/') + 10, "COM", 3) == 0)
                        break;
                    Kind = "COM1";
                }
                StringCbPrintfA(Token, sizeof(Token), "/DEBUGPORT=%s", Kind);
            }
            else if (Element == BCDE_LIBRARY_DEBUGGER_PORT)
                StringCbPrintfA(Token, sizeof(Token), "/DEBUGPORT=COM%I64u", Value->Integer);
            else
                StringCbPrintfA(Token, sizeof(Token), "/%s%I64u", Switch, Value->Integer);
            if (Index >= 0)
                Options.Tokens[Index] = Token;
            else if (Options.Count < MAX_TOKENS)
                Options.Tokens[Options.Count++] = Token;
            else
                return ERROR_BUFFER_OVERFLOW;
            break;
        }

        case BCDE_LIBRARY_LOADOPTIONS:
            /* replace the switches the contract does not model, keep the modelled ones */
            for (i = 0; i < Options.Count; i++)
                if (!IsKnownToken(Options.Tokens[i]))
                    Options.Tokens[i] = NULL;
            if (Value)
            {
                if (!WideCharToMultiByte(CP_ACP, 0, Value->String, -1, Narrow, sizeof(Narrow), NULL, NULL))
                    return ERROR_INVALID_PARAMETER;
                if (!SplitOptions(Narrow, &Extra))
                    return ERROR_BUFFER_OVERFLOW;
                for (i = 0; i < Extra.Count; i++)
                {
                    if (IsKnownToken(Extra.Tokens[i]))
                        return ERROR_INVALID_PARAMETER;  /* set that element instead */
                    if (Options.Count == MAX_TOKENS)
                        return ERROR_BUFFER_OVERFLOW;
                    Options.Tokens[Options.Count++] = Extra.Tokens[i];
                }
            }
            break;

        default:
            if (!BooleanSwitch(Element))
                return ERROR_NOT_SUPPORTED;
            Index = FindToken(&Options, BooleanSwitch(Element), FALSE);
            if (Value && Value->Boolean)
            {
                if (Index < 0)
                {
                    if (Options.Count == MAX_TOKENS)
                        return ERROR_BUFFER_OVERFLOW;
                    StringCbPrintfA(Token, sizeof(Token), "/%s", BooleanSwitch(Element));
                    Options.Tokens[Options.Count++] = Token;
                }
            }
            else if (Index >= 0)
            {
                /* "off" is the absence of the switch */
                Options.Tokens[Index] = NULL;
            }
            break;
    }

    if (!JoinOptions(&Options, New, sizeof(New)))
        return ERROR_BUFFER_OVERFLOW;
    /* no textual change -> no write (keeps a no-op byte-identical) */
    SplitOptions(Text, &Extra);
    JoinOptions(&Extra, Text, sizeof(Text));
    if (strcmp(New, Text) == 0)
        return ERROR_SUCCESS;
    return SetEntryOptions(Store, Entry, New) ? ERROR_SUCCESS : ERROR_NOT_ENOUGH_MEMORY;
}

/* ---- provider ---- */

static DWORD
FlEnumerateObjects(PBCD_STORE Store, ULONG Type, GUID **Ids, ULONG *Count)
{
    PFL_ENTRY Entries;
    ULONG Total = GetEntries(Store, &Entries), Used = 0, i;
    GUID *List = BcdpAlloc((Total + 1) * sizeof(GUID));

    if (!List)
    {
        BcdFree(Entries);
        return ERROR_NOT_ENOUGH_MEMORY;
    }
    if (!Type || Type == BCD_TYPE_BOOTMGR)
        List[Used++] = BcdpBootmgrGuid;
    if (!Type || Type == BCD_TYPE_OSLOADER)
        for (i = 0; i < Total; i++)
            List[Used++] = Entries[i].Id;
    BcdFree(Entries);
    *Ids = List;
    *Count = Used;
    return ERROR_SUCCESS;
}

static DWORD
FlGetObjectType(PBCD_STORE Store, const GUID *Id, ULONG *Type)
{
    FL_ENTRY Entry;

    if (BcdpGuidIsBootmgr(Id))
    {
        *Type = BCD_TYPE_BOOTMGR;
        return ERROR_SUCCESS;
    }
    if (!FindEntry(Store, Id, &Entry))
        return ERROR_NOT_FOUND;
    *Type = BCD_TYPE_OSLOADER;
    return ERROR_SUCCESS;
}

static DWORD
FlGetBootmgr(PBCD_STORE Store, ULONG Element, PBCD_VALUE Value)
{
    LONG Header = FindSection(Store, FL_SECTION, sizeof(FL_SECTION) - 1);
    CHAR Buffer[128];
    WCHAR Text[40];
    PFL_ENTRY Entries;
    ULONG Count, i;
    PWSTR List;

    Value->Format = BCD_FORMAT(Element);
    switch (Element)
    {
        case BCDE_LIBRARY_DESCRIPTION:
            Value->String = BcdpDupString(L"Orosi Boot Manager");
            Value->Length = (ULONG)wcslen(Value->String) + 1;
            return ERROR_SUCCESS;

        case BCDE_BOOTMGR_TIMEOUT:
            if (!GetKey(Store, Header, "TimeOut", Buffer, sizeof(Buffer)))
                return ERROR_NOT_FOUND;
            Value->Integer = strtoul(Buffer, NULL, 10);
            return ERROR_SUCCESS;

        case BCDE_BOOTMGR_DEFAULT:
            if (!GetKey(Store, Header, "DefaultOS", Buffer, sizeof(Buffer)))
                return ERROR_NOT_FOUND;
            Count = GetEntries(Store, &Entries);
            for (i = 0; i < Count; i++)
            {
                if (_stricmp(Entries[i].Name, Buffer) == 0)
                {
                    BcdGuidToString(&Entries[i].Id, Text, RTL_NUMBER_OF(Text));
                    Value->String = BcdpDupString(Text);
                    Value->Length = (ULONG)wcslen(Text) + 1;
                    break;
                }
            }
            BcdFree(Entries);
            /* DefaultOS naming a missing section: no default */
            return Value->String ? ERROR_SUCCESS : ERROR_NOT_FOUND;

        case BCDE_BOOTMGR_DISPLAYORDER:
            Count = GetEntries(Store, &Entries);
            List = BcdpAlloc((Count * 39 + 2) * sizeof(WCHAR));
            if (!List)
            {
                BcdFree(Entries);
                return ERROR_NOT_ENOUGH_MEMORY;
            }
            Value->String = List;
            for (i = 0; i < Count; i++)
            {
                BcdGuidToString(&Entries[i].Id, List, 39);
                List += 39;
            }
            *List++ = UNICODE_NULL;
            Value->Length = (ULONG)(List - Value->String);
            BcdFree(Entries);
            return ERROR_SUCCESS;

        default:
            return ERROR_NOT_FOUND;
    }
}

static DWORD
FlSetBootmgr(PBCD_STORE Store, ULONG Element, const BCD_VALUE *Value)
{
    LONG Header = FindSection(Store, FL_SECTION, sizeof(FL_SECTION) - 1);
    LONG OsHeader;
    CHAR Buffer[64];
    PFL_ENTRY Entries;
    ULONG Count, i, j, Insert;
    PINI_LINE Saved;
    PCWSTR Item;
    GUID Id;
    BOOL Found;

    if (Header < 0)
    {
        /* freeldr.ini without [FREELOADER]: add it at the top */
        if (!Value)
            return ERROR_SUCCESS;
        if (!IniInsertLine(Store, 0, "[" FL_SECTION "]"))
            return ERROR_NOT_ENOUGH_MEMORY;
        Header = 0;
    }

    switch (Element)
    {
        case BCDE_BOOTMGR_TIMEOUT:
            if (!Value)
                return DeleteKey(Store, Header, "TimeOut") ? ERROR_SUCCESS : ERROR_NOT_FOUND;
            StringCbPrintfA(Buffer, sizeof(Buffer), "%I64u", Value->Integer);
            return SetKey(Store, Header, "TimeOut", Buffer) ? ERROR_SUCCESS : ERROR_NOT_ENOUGH_MEMORY;

        case BCDE_BOOTMGR_DEFAULT:
            if (!Value)
                return DeleteKey(Store, Header, "DefaultOS") ? ERROR_SUCCESS : ERROR_NOT_FOUND;
            if (!BcdStringToGuid(Value->String, &Id))
                return ERROR_INVALID_PARAMETER;
            Count = GetEntries(Store, &Entries);
            for (i = 0; i < Count && !IsEqualGUID(&Entries[i].Id, &Id); i++)
                ;
            if (i == Count || Entries[i].Section < 0)
            {
                /* freeldr's DefaultOS names a section */
                BcdFree(Entries);
                return i == Count ? ERROR_NOT_FOUND : ERROR_NOT_SUPPORTED;
            }
            Found = SetKey(Store, Header, "DefaultOS", Entries[i].Name);
            BcdFree(Entries);
            return Found ? ERROR_SUCCESS : ERROR_NOT_ENOUGH_MEMORY;

        case BCDE_BOOTMGR_DISPLAYORDER:
            if (!Value)
                return ERROR_NOT_SUPPORTED;     /* freeldr always shows its entries */
            OsHeader = FindSection(Store, OS_SECTION, sizeof(OS_SECTION) - 1);
            Count = GetEntries(Store, &Entries);
            if (OsHeader < 0 || Count == 0)
            {
                BcdFree(Entries);
                return ERROR_NOT_FOUND;
            }
            /* every listed id must be an entry */
            for (Item = Value->String; *Item; Item += wcslen(Item) + 1)
            {
                if (!BcdStringToGuid(Item, &Id))
                {
                    BcdFree(Entries);
                    return ERROR_INVALID_PARAMETER;
                }
                for (j = 0; j < Count && !IsEqualGUID(&Entries[j].Id, &Id); j++)
                    ;
                if (j == Count)
                {
                    BcdFree(Entries);
                    return ERROR_NOT_FOUND;
                }
            }
            /* Rewrite the entry lines in the new order: listed entries first,
             * then the unlisted ones in their old order (freeldr cannot hide an
             * entry). Other lines in the section keep their positions. */
            Saved = BcdpAlloc(Count * sizeof(INI_LINE));
            if (!Saved)
            {
                BcdFree(Entries);
                return ERROR_NOT_ENOUGH_MEMORY;
            }
            Insert = 0;
            for (Item = Value->String; *Item; Item += wcslen(Item) + 1)
            {
                BcdStringToGuid(Item, &Id);
                for (j = 0; j < Count; j++)
                    if (IsEqualGUID(&Entries[j].Id, &Id) && !(Entries[j].Line & 0x80000000))
                    {
                        Saved[Insert++] = Store->Lines[Entries[j].Line];
                        Entries[j].Line |= 0x80000000;
                        break;
                    }
            }
            for (j = 0; j < Count; j++)
                if (!(Entries[j].Line & 0x80000000))
                    Saved[Insert++] = Store->Lines[Entries[j].Line];
            for (j = 0; j < Count; j++)
                Entries[j].Line &= ~0x80000000;
            /* entry lines are ascending in Entries; refill them in order,
             * keeping each slot's own line ending */
            for (j = 0; j < Count; j++)
            {
                PCSTR Eol = Store->Lines[Entries[j].Line].Eol;
                if (Store->Lines[Entries[j].Line].Text != Saved[j].Text)
                    Store->Dirty = TRUE;
                Store->Lines[Entries[j].Line].Text = Saved[j].Text;
                Store->Lines[Entries[j].Line].Eol = Eol;
            }
            BcdFree(Saved);
            BcdFree(Entries);
            return ERROR_SUCCESS;

        default:
            return ERROR_NOT_SUPPORTED;
    }
}

static DWORD
FlEnumerateElements(PBCD_STORE Store, const GUID *Id, ULONG **Elements, ULONG *Count)
{
    static const ULONG Bootmgr[] = { BCDE_LIBRARY_DESCRIPTION, BCDE_BOOTMGR_DEFAULT, BCDE_BOOTMGR_DISPLAYORDER,
                                     BCDE_BOOTMGR_TIMEOUT };
    static const ULONG OsLoader[] = { BCDE_LIBRARY_DESCRIPTION, BCDE_LIBRARY_LOADOPTIONS, BCDE_OSLOADER_SYSTEMROOT,
                                      BCDE_OSLOADER_BASEVIDEO, BCDE_OSLOADER_QUIETBOOT, BCDE_OSLOADER_ONECPU,
                                      BCDE_OSLOADER_NUMPROC, BCDE_OSLOADER_SAFEBOOT, BCDE_OSLOADER_SAFEBOOTALTSHELL,
                                      BCDE_OSLOADER_BOOTLOG, BCDE_OSLOADER_SOS, BCDE_OSLOADER_DEBUG };
    const ULONG *Candidates;
    ULONG Total, Used = 0, i, *List;
    BCD_VALUE Value;

    if (BcdpGuidIsBootmgr(Id))
    {
        Candidates = Bootmgr;
        Total = RTL_NUMBER_OF(Bootmgr);
    }
    else
    {
        FL_ENTRY Entry;
        if (!FindEntry(Store, Id, &Entry))
            return ERROR_NOT_FOUND;
        Candidates = OsLoader;
        Total = RTL_NUMBER_OF(OsLoader);
    }
    List = BcdpAlloc(Total * sizeof(ULONG));
    if (!List)
        return ERROR_NOT_ENOUGH_MEMORY;
    for (i = 0; i < Total; i++)
    {
        if (Store->Provider->GetElement(Store, Id, Candidates[i], &Value) == ERROR_SUCCESS)
        {
            List[Used++] = Candidates[i];
            BcdFreeValue(&Value);
        }
        ZeroMemory(&Value, sizeof(Value));
    }
    *Elements = List;
    *Count = Used;
    return ERROR_SUCCESS;
}

static DWORD
FlGetElement(PBCD_STORE Store, const GUID *Id, ULONG Element, PBCD_VALUE Value)
{
    FL_ENTRY Entry;
    DWORD Error;

    /* callers inside the provider pass their own BCD_VALUE: never free what it held before */
    ZeroMemory(Value, sizeof(*Value));
    if (BcdpGuidIsBootmgr(Id))
        Error = FlGetBootmgr(Store, Element, Value);
    else if (!FindEntry(Store, Id, &Entry))
        return ERROR_NOT_FOUND;
    else
        Error = EntryGet(Store, &Entry, Element, Value);
    if (Error)
        BcdFreeValue(Value);
    return Error;
}

static BOOL
IsWritableOsElement(ULONG Element)
{
    switch (Element)
    {
        case BCDE_LIBRARY_DESCRIPTION:
        case BCDE_LIBRARY_LOADOPTIONS:
        case BCDE_OSLOADER_SAFEBOOT:
        case BCDE_OSLOADER_SAFEBOOTALTSHELL:
        case BCDE_OSLOADER_NUMPROC:
            return TRUE;
        default:
            return BooleanSwitch(Element) != NULL;
    }
}

static DWORD
FlSetOrDelete(PBCD_STORE Store, const GUID *Id, ULONG Element, const BCD_VALUE *Value)
{
    FL_ENTRY Entry;

    if (BcdpGuidIsBootmgr(Id))
        return FlSetBootmgr(Store, Element, Value);
    if (!FindEntry(Store, Id, &Entry))
        return ERROR_NOT_FOUND;
    /* device/path/systemroot writes, integer lists, anything unmodelled: refused */
    if (!IsWritableOsElement(Element))
        return ERROR_NOT_SUPPORTED;
    if (!Value)
    {
        BCD_VALUE Old = { 0 };
        DWORD Error = EntryGet(Store, &Entry, Element, &Old);
        BcdFreeValue(&Old);
        if (Error)
            return Error;
    }
    return EntrySet(Store, &Entry, Element, Value);
}

static DWORD
FlSetElement(PBCD_STORE Store, const GUID *Id, ULONG Element, const BCD_VALUE *Value)
{
    return FlSetOrDelete(Store, Id, Element, Value);
}

static DWORD
FlDeleteElement(PBCD_STORE Store, const GUID *Id, ULONG Element)
{
    return FlSetOrDelete(Store, Id, Element, NULL);
}

/* New section named after the id; returns its name */
static DWORD
FlAddEntry(PBCD_STORE Store, const GUID *Id, PCSTR Description, LONG CopyFrom)
{
    CHAR Name[64], Line[INI_LINE_MAX], IdText[40];
    WCHAR WideId[40];
    LONG OsHeader = FindSection(Store, OS_SECTION, sizeof(OS_SECTION) - 1);
    ULONG Insert, i, End, Last;
    FL_ENTRY Existing;

    if (FindEntry(Store, Id, &Existing))
        return ERROR_ALREADY_EXISTS;
    BcdGuidToString(Id, WideId, RTL_NUMBER_OF(WideId));
    WideCharToMultiByte(CP_ACP, 0, WideId, -1, IdText, sizeof(IdText), NULL, NULL);
    StringCbPrintfA(Name, sizeof(Name), "Orosi_%.8s", IdText + 1);
    if (FindSection(Store, Name, strlen(Name)) >= 0)
        return ERROR_ALREADY_EXISTS;

    if (OsHeader < 0)
    {
        if (!IniInsertLine(Store, Store->LineCount, "[" OS_SECTION "]"))
            return ERROR_NOT_ENOUGH_MEMORY;
        OsHeader = (LONG)Store->LineCount - 1;
    }
    /* entry line after the last entry */
    Insert = SectionEnd(Store, OsHeader);
    while (Insert > (ULONG)OsHeader + 1 && IsComment(Store->Lines[Insert - 1].Text))
        Insert--;
    StringCbPrintfA(Line, sizeof(Line), "%s=\"%s\"", Name, Description);
    if (!IniInsertLine(Store, Insert, Line))
        return ERROR_NOT_ENOUGH_MEMORY;

    /* the section at the end of the file */
    if (Store->LineCount && Store->Lines[Store->LineCount - 1].Text[0])
        IniInsertLine(Store, Store->LineCount, "");
    StringCbPrintfA(Line, sizeof(Line), "[%s]", Name);
    if (!IniInsertLine(Store, Store->LineCount, Line))
        return ERROR_NOT_ENOUGH_MEMORY;
    Last = Store->LineCount;
    if (CopyFrom >= 0)
    {
        /* CopyFrom may have moved by one if it was after the inserted entry line */
        if ((ULONG)CopyFrom >= Insert)
            CopyFrom++;
        End = SectionEnd(Store, CopyFrom);
        for (i = (ULONG)CopyFrom + 1; i < End && i < Last; i++)
        {
            PCSTR Key, Value;
            SIZE_T Length;
            if (SplitKey(Store->Lines[i].Text, &Key, &Length, &Value) && NameEquals(Key, Length, ID_KEY, sizeof(ID_KEY) - 1))
                continue;
            if (IsComment(Store->Lines[i].Text) && !*SkipSpaces(Store->Lines[i].Text))
                continue;
            if (!IniInsertLine(Store, Store->LineCount, Store->Lines[i].Text))
                return ERROR_NOT_ENOUGH_MEMORY;
        }
    }
    else
    {
        IniInsertLine(Store, Store->LineCount, "BootType=Windows2003");
    }
    StringCbPrintfA(Line, sizeof(Line), ID_KEY "=%s", IdText);
    return IniInsertLine(Store, Store->LineCount, Line) ? ERROR_SUCCESS : ERROR_NOT_ENOUGH_MEMORY;
}

static DWORD
FlCreateObject(PBCD_STORE Store, const GUID *Id, ULONG Type)
{
    if (Type != BCD_TYPE_OSLOADER || BcdpGuidIsBootmgr(Id))
        return ERROR_NOT_SUPPORTED;
    return FlAddEntry(Store, Id, "New boot entry", -1);
}

static DWORD
FlCopyObject(PBCD_STORE Store, const GUID *Source, const GUID *NewId)
{
    FL_ENTRY Entry;

    if (BcdpGuidIsBootmgr(Source))
        return ERROR_NOT_SUPPORTED;
    if (!FindEntry(Store, Source, &Entry))
        return ERROR_NOT_FOUND;
    if (Entry.Section < 0)
        return ERROR_NOT_SUPPORTED;     /* legacy one-line entries have no section to copy */
    return FlAddEntry(Store, NewId, Entry.Description, Entry.Section);
}

static DWORD
FlDeleteObject(PBCD_STORE Store, const GUID *Id)
{
    LONG Header = FindSection(Store, FL_SECTION, sizeof(FL_SECTION) - 1);
    CHAR Default[128];
    PFL_ENTRY Entries;
    FL_ENTRY Entry;
    ULONG Count, i, End, Users = 0;

    if (BcdpGuidIsBootmgr(Id))
        return ERROR_NOT_SUPPORTED;
    if (!FindEntry(Store, Id, &Entry))
        return ERROR_NOT_FOUND;

    Count = GetEntries(Store, &Entries);
    for (i = 0; i < Count; i++)
        if (_stricmp(Entries[i].Name, Entry.Name) == 0)
            Users++;
    BcdFree(Entries);

    /* section first (it is after the entry line only sometimes) */
    if (Entry.Section >= 0 && Users == 1)
    {
        BOOL AtEnd;

        End = SectionEnd(Store, Entry.Section);
        AtEnd = End == Store->LineCount;
        for (i = End; i > (ULONG)Entry.Section; i--)
            IniDeleteLine(Store, i - 1);
        /* a section that ended the file takes its blank separator with it */
        if (AtEnd && Store->LineCount > 1 && (ULONG)Entry.Section == Store->LineCount &&
            !*SkipSpaces(Store->Lines[Store->LineCount - 1].Text))
        {
            IniDeleteLine(Store, Store->LineCount - 1);
            End++;
        }
        if ((ULONG)Entry.Section < Entry.Line)
            Entry.Line -= End - Entry.Section;
    }
    IniDeleteLine(Store, Entry.Line);

    /* DefaultOS naming the deleted entry: fall back to the first entry */
    if (GetKey(Store, Header, "DefaultOS", Default, sizeof(Default)) && _stricmp(Default, Entry.Name) == 0)
    {
        Count = GetEntries(Store, &Entries);
        if (Count)
            SetKey(Store, FindSection(Store, FL_SECTION, sizeof(FL_SECTION) - 1), "DefaultOS", Entries[0].Name);
        else
            DeleteKey(Store, FindSection(Store, FL_SECTION, sizeof(FL_SECTION) - 1), "DefaultOS");
        BcdFree(Entries);
    }
    return ERROR_SUCCESS;
}

static DWORD
FlWriteFile(PBCD_STORE Store)
{
    WCHAR Temp[MAX_PATH + 8], Backup[MAX_PATH + 8];
    HANDLE File;
    DWORD Written, Error = ERROR_SUCCESS;
    ULONG i;
    BOOL Ok = TRUE;
    DWORD Attributes = GetFileAttributesW(Store->Path);

    StringCchPrintfW(Temp, RTL_NUMBER_OF(Temp), L"%s.tmp", Store->Path);
    StringCchPrintfW(Backup, RTL_NUMBER_OF(Backup), L"%s.bak", Store->Path);

    File = CreateFileW(Temp, GENERIC_WRITE, 0, NULL, CREATE_ALWAYS, FILE_ATTRIBUTE_NORMAL, NULL);
    if (File == INVALID_HANDLE_VALUE)
        return GetLastError();
    for (i = 0; i < Store->LineCount && Ok; i++)
    {
        Ok = WriteFile(File, Store->Lines[i].Text, (DWORD)strlen(Store->Lines[i].Text), &Written, NULL) &&
             WriteFile(File, Store->Lines[i].Eol, (DWORD)strlen(Store->Lines[i].Eol), &Written, NULL);
    }
    if (Ok)
        Ok = FlushFileBuffers(File);
    if (!Ok)
        Error = GetLastError();
    CloseHandle(File);
    if (Error)
    {
        DeleteFileW(Temp);
        return Error;
    }

    /* The replacement keeps the original's hidden/system/archive bits; a read-only
     * original is not overridden, so the replace below fails with access denied. */
    if (Attributes != INVALID_FILE_ATTRIBUTES)
    {
        Attributes &= FILE_ATTRIBUTE_HIDDEN | FILE_ATTRIBUTE_SYSTEM | FILE_ATTRIBUTE_ARCHIVE;
        SetFileAttributesW(Temp, Attributes ? Attributes : FILE_ATTRIBUTE_NORMAL);
    }

    /* N1: the backup is created if absent, so the pre-contract file is kept */
    CopyFileW(Store->Path, Backup, TRUE);
    if (!MoveFileExW(Temp, Store->Path, MOVEFILE_REPLACE_EXISTING | MOVEFILE_WRITE_THROUGH))
    {
        Error = GetLastError();
        DeleteFileW(Temp);
        return Error;
    }
    Store->Dirty = FALSE;
    return ERROR_SUCCESS;
}

static DWORD
FlFlush(PBCD_STORE Store)
{
    return Store->Dirty ? FlWriteFile(Store) : ERROR_SUCCESS;
}

/* Upper-cased, '/'-stripped, sorted switch set, for {current} matching (N3) */
static VOID
NormaliseOptions(PCSTR Text, PSTR Out, SIZE_T Size)
{
    FL_OPTIONS Options;
    ULONG i, j;
    PSTR Swap;

    SplitOptions(Text, &Options);
    for (i = 0; i < Options.Count; i++)
    {
        if (Options.Tokens[i][0] == '/')
            Options.Tokens[i]++;
        _strupr(Options.Tokens[i]);
    }
    for (i = 1; i < Options.Count; i++)
        for (j = i; j > 0 && strcmp(Options.Tokens[j - 1], Options.Tokens[j]) > 0; j--)
        {
            Swap = Options.Tokens[j];
            Options.Tokens[j] = Options.Tokens[j - 1];
            Options.Tokens[j - 1] = Swap;
        }
    JoinOptions(&Options, Out, Size);
}

static DWORD
FlCurrent(PBCD_STORE Store, GUID *Id)
{
    CHAR Running[INI_LINE_MAX], Mine[INI_LINE_MAX], Text[INI_LINE_MAX];
    WCHAR Wide[INI_LINE_MAX];
    DWORD Type, Size = sizeof(Wide);
    PFL_ENTRY Entries;
    ULONG Count, i;
    BCD_VALUE Value;
    HKEY Key;
    DWORD Error = ERROR_NOT_FOUND;

    Running[0] = '\0';
    if (!RegOpenKeyExW(HKEY_LOCAL_MACHINE, L"SYSTEM\\CurrentControlSet\\Control", 0, KEY_QUERY_VALUE, &Key))
    {
        if (!RegQueryValueExW(Key, L"SystemStartOptions", NULL, &Type, (PBYTE)Wide, &Size) && Type == REG_SZ)
        {
            Wide[min(Size / sizeof(WCHAR), RTL_NUMBER_OF(Wide) - 1)] = UNICODE_NULL;
            WideCharToMultiByte(CP_ACP, 0, Wide, -1, Text, sizeof(Text), NULL, NULL);
            NormaliseOptions(Text, Running, sizeof(Running));
        }
        RegCloseKey(Key);
    }

    Count = GetEntries(Store, &Entries);
    for (i = 0; i < Count; i++)
    {
        GetEntryOptions(Store, &Entries[i], Text, sizeof(Text));
        NormaliseOptions(Text, Mine, sizeof(Mine));
        if (strcmp(Mine, Running) == 0)
        {
            *Id = Entries[i].Id;
            Error = ERROR_SUCCESS;
            break;
        }
    }
    BcdFree(Entries);
    if (Error == ERROR_SUCCESS)
        return Error;

    /* fallback: DefaultOS */
    ZeroMemory(&Value, sizeof(Value));
    if (FlGetBootmgr(Store, BCDE_BOOTMGR_DEFAULT, &Value) == ERROR_SUCCESS)
    {
        Error = BcdStringToGuid(Value.String, Id) ? ERROR_SUCCESS : ERROR_NOT_FOUND;
        BcdFreeValue(&Value);
    }
    return Error;
}

/* Changes reach the file only through BcdFlushStore, which reports errors; closing
 * discards anything not flushed (e.g. after a failed multi-step edit). */
static VOID
FlClose(PBCD_STORE Store)
{
    ULONG i;

    for (i = 0; i < Store->LineCount; i++)
        BcdFree(Store->Lines[i].Text);
    BcdFree(Store->Lines);
    Store->Lines = NULL;
    Store->LineCount = Store->LineCapacity = 0;
}

const BCD_PROVIDER BcdFreeLoaderProvider =
{
    FlEnumerateObjects, FlGetObjectType, FlCreateObject, FlCopyObject, FlDeleteObject,
    FlEnumerateElements, FlGetElement, FlSetElement, FlDeleteElement,
    FlFlush, FlCurrent, FlClose
};

DWORD
BcdpFreeLoaderOpen(PBCD_STORE Store, PCWSTR Path)
{
    HANDLE File;
    DWORD Size, Read;
    PSTR Data, p, End, LineEnd;
    PINI_LINE Line;
    DWORD Error = ERROR_SUCCESS;

    Store->Provider = &BcdFreeLoaderProvider;
    Store->Kind = BcdProviderFreeLoader;
    StringCchCopyW(Store->Path, RTL_NUMBER_OF(Store->Path), Path);

    File = CreateFileW(Path, GENERIC_READ, FILE_SHARE_READ, NULL, OPEN_EXISTING, 0, NULL);
    if (File == INVALID_HANDLE_VALUE)
        return GetLastError();
    Size = GetFileSize(File, NULL);
    if (Size == INVALID_FILE_SIZE || Size > 1024 * 1024)
    {
        CloseHandle(File);
        return ERROR_FILE_TOO_LARGE;
    }
    Data = BcdpAlloc(Size + 1);
    if (!Data)
    {
        CloseHandle(File);
        return ERROR_NOT_ENOUGH_MEMORY;
    }
    if (!ReadFile(File, Data, Size, &Read, NULL) || Read != Size)
        Error = GetLastError() ? GetLastError() : ERROR_READ_FAULT;
    CloseHandle(File);
    if (Error)
    {
        BcdFree(Data);
        return Error;
    }

    for (p = Data, End = Data + Size; p < End;)
    {
        for (LineEnd = p; LineEnd < End && *LineEnd != '\n'; LineEnd++)
            ;
        if (!IniInsertLine(Store, Store->LineCount, ""))
        {
            Error = ERROR_NOT_ENOUGH_MEMORY;
            break;
        }
        Line = &Store->Lines[Store->LineCount - 1];
        BcdFree(Line->Text);
        if (LineEnd < End)
        {
            BOOL Cr = LineEnd > p && LineEnd[-1] == '\r';
            Line->Text = DupA(p, (LineEnd - p) - (Cr ? 1 : 0));
            Line->Eol = Cr ? "\r\n" : "\n";
            p = LineEnd + 1;
        }
        else
        {
            Line->Text = DupA(p, LineEnd - p);
            Line->Eol = "";
            p = LineEnd;
        }
        if (!Line->Text)
        {
            Line->Text = DupA("", 0);
            Error = ERROR_NOT_ENOUGH_MEMORY;
            break;
        }
    }
    BcdFree(Data);
    Store->Dirty = FALSE;
    if (Error)
        FlClose(Store);
    return Error;
}
