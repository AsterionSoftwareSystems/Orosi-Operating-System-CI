/*
 * PROJECT:     LiberNT Applications
 * LICENSE:     GPL-2.0-or-later (https://spdx.org/licenses/GPL-2.0-or-later)
 * PURPOSE:     Search for strings in files
 * COPYRIGHT:   Copyright 2026 Ahmed ARIF <arif.ing@outlook.com>
 */

#include <assert.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <ctype.h>
#include <io.h>
#include <fcntl.h>

#include <windef.h>
#include <winbase.h>
#include <wincon.h>
#include <winuser.h>

#include "resource.h"

typedef enum _SEARCH_TOKEN_TYPE
{
    TokenChar,
    TokenAny,
    TokenClass,
    TokenWordStart,
    TokenWordEnd
} SEARCH_TOKEN_TYPE;

typedef struct _SEARCH_TOKEN
{
    SEARCH_TOKEN_TYPE Type;
    BOOL Repeat;
    UCHAR Char;
    UCHAR Class[32];
} SEARCH_TOKEN, *PSEARCH_TOKEN;

typedef struct _SEARCH_PATTERN
{
    PSTR Text;
    SIZE_T Length;
    BOOL LiteralByDefault;
    BOOL Regex;
    BOOL AnchorStart;
    BOOL AnchorEnd;
    PSEARCH_TOKEN Tokens;
    SIZE_T TokenCount;
    SIZE_T RepeatCount;
} SEARCH_PATTERN, *PSEARCH_PATTERN;

typedef struct _LINE_BUFFER
{
    PSTR Data;
    SIZE_T Size;
} LINE_BUFFER, *PLINE_BUFFER;

static BOOL MatchBegin, MatchEnd, ForceLiteral, ForceRegex, Recurse, IgnoreCase;
static BOOL ExactLine, Invert, PrintNumbers, NamesOnly, PrintOffsets, SkipBinary, IncludeOffline;
static BOOL UseNameColor, ShowNames, Found;
static WORD NameColor;
static PSEARCH_PATTERN Patterns;
static SIZE_T PatternCount, PatternCapacity;
static PSTR *Specs;
static SIZE_T SpecCount, SpecCapacity;
static LINE_BUFFER LineBuffer, FoldedBuffer;
static PUCHAR MemoBits;
static SIZE_T MemoBytes;
static BOOL ErrorOccurred;
static BOOL PatternTooLong;

/* A pattern with more starred tokens than this is refused; it bounds recursion depth. */
#define MAX_REPEAT_TOKENS 2048
#define MAX_SEARCH_STRING 511
/* Failure memo larger than this many bits is skipped (the match still runs, unmemoized). */
#define MAX_MEMO_BITS ((SIZE_T)1 << 28)

typedef struct _MATCH_CONTEXT
{
    const SEARCH_PATTERN *Pattern;
    PCSTR Line;
    SIZE_T Length;
    BOOL AnchorEnd;
    PUCHAR Failed;
} MATCH_CONTEXT;

typedef enum _READ_STATUS
{
    ReadOk,
    ReadEof,
    ReadError,
    ReadIoError
} READ_STATUS;

static_assert(sizeof(((SEARCH_TOKEN *)0)->Class) * 8 == 256, "class bitmap covers every UCHAR");

/* Report a system error once, in the console code page, and make the exit code 2. */
static VOID
ReportSystemError(
    _In_ DWORD Code)
{
    CHAR Text[256];

    if (ErrorOccurred)
        return;
    ErrorOccurred = TRUE;
    if (FormatMessageA(FORMAT_MESSAGE_FROM_SYSTEM | FORMAT_MESSAGE_IGNORE_INSERTS, NULL,
                       Code, 0, Text, ARRAYSIZE(Text), NULL))
    {
        CharToOemA(Text, Text);
        fflush(stdout);
        fputs(Text, stderr);
    }
}

static VOID
ReportNoMemory(VOID)
{
    ReportSystemError(ERROR_NOT_ENOUGH_MEMORY);
}

static VOID
PrintResource(
    _In_ UINT Id,
    _In_ PCSTR Argument)
{
    CHAR Format[512];

    if (!LoadStringA(GetModuleHandleA(NULL), Id, Format, ARRAYSIZE(Format)))
        return;
    CharToOemA(Format, Format);
    fflush(stdout);
    fprintf(stderr, Format, Argument);
}

static VOID
Usage(VOID)
{
    CHAR Text[4096];

    if (!LoadStringA(GetModuleHandleA(NULL), IDS_USAGE, Text, ARRAYSIZE(Text)))
        return;
    CharToOemA(Text, Text);
    printf("%s\n", Text);
}

static BOOL
GrowBuffer(
    _Inout_ PLINE_BUFFER Buffer,
    _In_ SIZE_T Needed)
{
    SIZE_T Size = Buffer->Size ? Buffer->Size : 256;
    PSTR Data;

    while (Size < Needed)
    {
        if (Size > SIZE_MAX / 2)
        {
            ReportNoMemory();
            return FALSE;
        }
        Size *= 2;
    }
    if (Size == Buffer->Size)
        return TRUE;

    Data = realloc(Buffer->Data, Size);
    if (!Data)
    {
        ReportNoMemory();
        return FALSE;
    }
    Buffer->Data = Data;
    Buffer->Size = Size;
    return TRUE;
}

static READ_STATUS
ReadLine(
    _In_ FILE *File,
    _Inout_ PLINE_BUFFER Buffer,
    _Out_ PSIZE_T Length,
    _Out_ PSIZE_T Consumed)
{
    SIZE_T Used = 0;
    int c;

    while ((c = getc(File)) != EOF)
    {
        if (Used + 1 >= Buffer->Size && !GrowBuffer(Buffer, Used + 2))
            return ReadError;
        Buffer->Data[Used++] = (CHAR)c;
        if (c == '\n')
            break;
    }
    if (c == EOF && ferror(File))
        return ReadIoError;
    if (Used == 0)
        return ReadEof;

    *Consumed = Used;
    if (Buffer->Data[Used - 1] == '\n')
        Used--;
    if (Used && Buffer->Data[Used - 1] == '\r')
        Used--;
    *Length = Used;
    return ReadOk;
}

static UCHAR
FoldChar(
    _In_ UCHAR Char)
{
    return IgnoreCase ? (UCHAR)tolower(Char) : Char;
}

static BOOL
AddPattern(
    _In_reads_(Length) PCSTR Text,
    _In_ SIZE_T Length,
    _In_ BOOL LiteralByDefault)
{
    PSEARCH_PATTERN Pattern;

    if (Length == 0)
        return TRUE;

    if (PatternCount == PatternCapacity)
    {
        SIZE_T Capacity = PatternCapacity ? PatternCapacity * 2 : 8;
        PSEARCH_PATTERN NewPatterns = realloc(Patterns, Capacity * sizeof(SEARCH_PATTERN));

        if (!NewPatterns)
        {
            ReportNoMemory();
            return FALSE;
        }
        Patterns = NewPatterns;
        PatternCapacity = Capacity;
    }

    Pattern = &Patterns[PatternCount];
    ZeroMemory(Pattern, sizeof(*Pattern));
    Pattern->Text = malloc(Length + 1);
    if (!Pattern->Text)
    {
        ReportNoMemory();
        return FALSE;
    }
    memcpy(Pattern->Text, Text, Length);
    Pattern->Text[Length] = '\0';
    Pattern->Length = Length;
    Pattern->LiteralByDefault = LiteralByDefault;
    PatternCount++;
    return TRUE;
}

static BOOL
AddSpaceSeparatedPatterns(
    _In_ PCSTR Text)
{
    PCSTR Start;

    while (*Text)
    {
        while (*Text == ' ')
            Text++;
        Start = Text;
        while (*Text && *Text != ' ')
            Text++;
        if (!AddPattern(Start, (SIZE_T)(Text - Start), FALSE))
            return FALSE;
    }
    return TRUE;
}

static BOOL
AddSpec(
    _In_ PCSTR Spec)
{
    if (SpecCount == SpecCapacity)
    {
        SIZE_T Capacity = SpecCapacity ? SpecCapacity * 2 : 16;
        PSTR *NewSpecs = realloc(Specs, Capacity * sizeof(PSTR));

        if (!NewSpecs)
        {
            ReportNoMemory();
            return FALSE;
        }
        Specs = NewSpecs;
        SpecCapacity = Capacity;
    }

    Specs[SpecCount] = _strdup(Spec);
    if (!Specs[SpecCount])
    {
        ReportNoMemory();
        return FALSE;
    }
    SpecCount++;
    return TRUE;
}

static FILE *
OpenListFile(
    _In_ PCSTR Name)
{
    if (strcmp(Name, "/") == 0)
        return stdin;
    return fopen(Name, "rb");
}

static BOOL
ReadStringFile(
    _In_ PCSTR Name)
{
    LINE_BUFFER Buffer = { NULL, 0 };
    SIZE_T Length, Consumed;
    FILE *File;
    READ_STATUS Status = ReadEof;
    BOOL Result = TRUE;

    File = OpenListFile(Name);
    if (!File)
    {
        PrintResource(IDS_CANNOT_READ_STRINGS, Name);
        return FALSE;
    }

    while (Result && (Status = ReadLine(File, &Buffer, &Length, &Consumed)) == ReadOk)
        Result = AddPattern(Buffer.Data, Length, FALSE);
    if (Result && Status == ReadIoError)
        ReportSystemError(ERROR_READ_FAULT);
    if (Result && (Status == ReadError || Status == ReadIoError))
        Result = FALSE;

    if (File != stdin)
        fclose(File);
    free(Buffer.Data);
    return Result;
}

static BOOL
ReadFileList(
    _In_ PCSTR Name)
{
    LINE_BUFFER Buffer = { NULL, 0 };
    SIZE_T Length, Consumed;
    FILE *File;
    READ_STATUS Status = ReadEof;
    BOOL Result = TRUE;

    File = OpenListFile(Name);
    if (!File)
    {
        PrintResource(IDS_CANNOT_READ_LIST, Name);
        return FALSE;
    }

    while (Result && (Status = ReadLine(File, &Buffer, &Length, &Consumed)) == ReadOk)
    {
        PSTR Start = Buffer.Data;
        PSTR End = Buffer.Data + Length;

        while (Start < End && (*Start == ' ' || *Start == '\t' || *Start == '"'))
            Start++;
        while (End > Start && (End[-1] == ' ' || End[-1] == '\t' || End[-1] == '"'))
            End--;
        if (End == Start)
            continue;
        *End = '\0';
        Result = AddSpec(Start);
    }
    if (Result && Status == ReadIoError)
        ReportSystemError(ERROR_READ_FAULT);
    if (Result && (Status == ReadError || Status == ReadIoError))
        Result = FALSE;

    if (File != stdin)
        fclose(File);
    free(Buffer.Data);
    return Result;
}

static VOID
SetClassBit(
    _Inout_ PSEARCH_TOKEN Token,
    _In_ UINT Char)
{
    Token->Class[Char >> 3] |= (UCHAR)(1 << (Char & 7));
}

static BOOL
TestClassBit(
    _In_ const SEARCH_TOKEN *Token,
    _In_ UINT Char)
{
    return (Token->Class[Char >> 3] & (1 << (Char & 7))) != 0;
}

static PCSTR
ParseClass(
    _In_ PCSTR Text,
    _In_ PCSTR End,
    _Inout_ PSEARCH_TOKEN Token)
{
    BOOL Negate = FALSE;
    BOOL First = TRUE;
    UINT Char;

    Token->Type = TokenClass;
    if (Text < End && *Text == '^')
    {
        Negate = TRUE;
        Text++;
    }

    while (Text < End && (*Text != ']' || First))
    {
        UINT Low, High;

        First = FALSE;
        if (*Text == '\\' && Text + 1 < End)
            Text++;
        Low = (UCHAR)*Text++;
        High = Low;
        if (Text + 1 < End && *Text == '-' && Text[1] != ']')
        {
            Text++;
            if (*Text == '\\' && Text + 1 < End)
                Text++;
            High = (UCHAR)*Text++;
        }
        if (High < Low)
            return NULL;
        for (Char = Low; Char <= High; Char++)
            SetClassBit(Token, Char);
    }
    if (Text >= End)
        return NULL;

    if (IgnoreCase)
    {
        for (Char = 0; Char < 256; Char++)
        {
            if (TestClassBit(Token, Char))
            {
                SetClassBit(Token, (UCHAR)tolower(Char));
                SetClassBit(Token, (UCHAR)toupper(Char));
            }
        }
    }

    if (Negate)
    {
        for (Char = 0; Char < ARRAYSIZE(Token->Class); Char++)
            Token->Class[Char] = (UCHAR)~Token->Class[Char];
    }

    return Text + 1;
}

static BOOL
CompilePattern(
    _Inout_ PSEARCH_PATTERN Pattern)
{
    PCSTR Text = Pattern->Text;
    PCSTR End = Pattern->Text + Pattern->Length;
    SIZE_T Count = 0;
    PSEARCH_TOKEN Token;

    if (!Pattern->Regex)
    {
        SIZE_T Index;

        for (Index = 0; Index < Pattern->Length; Index++)
            Pattern->Text[Index] = (CHAR)FoldChar((UCHAR)Pattern->Text[Index]);
        return TRUE;
    }

    Pattern->Tokens = calloc(Pattern->Length + 1, sizeof(SEARCH_TOKEN));
    if (!Pattern->Tokens)
    {
        ReportNoMemory();
        return FALSE;
    }

    if (*Text == '^')
    {
        Pattern->AnchorStart = TRUE;
        Text++;
    }

    while (Text < End)
    {
        UCHAR Char = (UCHAR)*Text;

        if (Char == '$' && Text + 1 == End)
        {
            Pattern->AnchorEnd = TRUE;
            Text++;
            continue;
        }

        if (Char == '*' && Count > 0 &&
            !Pattern->Tokens[Count - 1].Repeat &&
            Pattern->Tokens[Count - 1].Type != TokenWordStart &&
            Pattern->Tokens[Count - 1].Type != TokenWordEnd)
        {
            Pattern->Tokens[Count - 1].Repeat = TRUE;
            if (++Pattern->RepeatCount > MAX_REPEAT_TOKENS)
            {
                PatternTooLong = TRUE;
                return FALSE;
            }
            Text++;
            continue;
        }

        Token = &Pattern->Tokens[Count++];
        if (Char == '.')
        {
            Token->Type = TokenAny;
            Text++;
        }
        else if (Char == '[')
        {
            Text = ParseClass(Text + 1, End, Token);
            if (!Text)
                return FALSE;
        }
        else if (Char == '\\' && Text + 1 < End)
        {
            if (Text[1] == '<')
            {
                Token->Type = TokenWordStart;
            }
            else if (Text[1] == '>')
            {
                Token->Type = TokenWordEnd;
            }
            else
            {
                Token->Type = TokenChar;
                Token->Char = FoldChar((UCHAR)Text[1]);
            }
            Text += 2;
        }
        else
        {
            Token->Type = TokenChar;
            Token->Char = FoldChar(Char);
            Text++;
        }
    }

    Pattern->TokenCount = Count;
    return TRUE;
}

static BOOL
IsWordChar(
    _In_ UCHAR Char)
{
    return isalnum(Char) || Char == '_';
}

static BOOL
TokenMatchesChar(
    _In_ const SEARCH_TOKEN *Token,
    _In_ UCHAR Char)
{
    switch (Token->Type)
    {
        case TokenChar:
            return Char == Token->Char;
        case TokenAny:
            return TRUE;
        case TokenClass:
            return TestClassBit(Token, Char);
        default:
            return FALSE;
    }
}

static BOOL
MatchTokens(
    _In_ const MATCH_CONTEXT *Context,
    _In_ SIZE_T Index,
    _In_ SIZE_T Position)
{
    const SEARCH_PATTERN *Pattern = Context->Pattern;
    PCSTR Line = Context->Line;
    SIZE_T Length = Context->Length;
    const SEARCH_TOKEN *Token;
    SIZE_T Last, RunEnd, Bit;

    for (;;)
    {
        if (Index == Pattern->TokenCount)
            return !Context->AnchorEnd || Position == Length;

        Token = &Pattern->Tokens[Index];
        if (Token->Type == TokenWordStart)
        {
            if (Position < Length && IsWordChar((UCHAR)Line[Position]) &&
                (Position == 0 || !IsWordChar((UCHAR)Line[Position - 1])))
            {
                Index++;
                continue;
            }
            return FALSE;
        }
        if (Token->Type == TokenWordEnd)
        {
            if (Position > 0 && IsWordChar((UCHAR)Line[Position - 1]) &&
                (Position == Length || !IsWordChar((UCHAR)Line[Position])))
            {
                Index++;
                continue;
            }
            return FALSE;
        }
        if (!Token->Repeat)
        {
            if (Position < Length && TokenMatchesChar(Token, (UCHAR)Line[Position]))
            {
                Index++;
                Position++;
                continue;
            }
            return FALSE;
        }
        break;
    }

    Bit = Index * (Length + 1) + Position;
    if (Context->Failed && (Context->Failed[Bit / 8] & (1u << (Bit % 8))))
        return FALSE;

    if (Context->Failed && Position < Length && TokenMatchesChar(Token, (UCHAR)Line[Position]))
    {
        /* The next position already failed every longer split, so only the empty one remains. */
        SIZE_T Next = Index * (Length + 1) + Position + 1;

        if (Context->Failed[Next / 8] & (1u << (Next % 8)))
        {
            if (MatchTokens(Context, Index + 1, Position))
                return TRUE;
            Context->Failed[Bit / 8] |= (UCHAR)(1u << (Bit % 8));
            return FALSE;
        }
    }

    Last = Position;
    while (Last < Length && TokenMatchesChar(Token, (UCHAR)Line[Last]))
        Last++;
    RunEnd = Last;
    for (;;)
    {
        if (MatchTokens(Context, Index + 1, Last))
            return TRUE;
        if (Last == Position)
            break;
        Last--;
    }

    if (Context->Failed)
    {
        /* Starting later in the same run tries a subset of these splits, so it fails too. */
        for (Last = Position; Last <= RunEnd; Last++)
        {
            Bit = Index * (Length + 1) + Last;
            Context->Failed[Bit / 8] |= (UCHAR)(1u << (Bit % 8));
        }
    }
    return FALSE;
}

/* Returns a zeroed failure bitmap for this line and pattern, or NULL to match without memo. */
static PUCHAR
PrepareMemo(
    _In_ const SEARCH_PATTERN *Pattern,
    _In_ SIZE_T Length)
{
    SIZE_T Bits, Bytes;
    PUCHAR Data;

    if (Pattern->RepeatCount == 0 || Length >= MAX_MEMO_BITS / Pattern->TokenCount)
        return NULL;
    Bits = Pattern->TokenCount * (Length + 1);
    if (Bits > MAX_MEMO_BITS)
        return NULL;
    Bytes = (Bits + 7) / 8;
    if (Bytes > MemoBytes)
    {
        Data = realloc(MemoBits, Bytes);
        if (!Data)
            return NULL;
        MemoBits = Data;
        MemoBytes = Bytes;
    }
    memset(MemoBits, 0, Bytes);
    return MemoBits;
}

static BOOL
PatternMatches(
    _In_ const SEARCH_PATTERN *Pattern,
    _In_reads_(Length) PCSTR Line,
    _In_ SIZE_T Length)
{
    BOOL AnchorStart = MatchBegin || ExactLine;
    BOOL AnchorEnd = MatchEnd || ExactLine;
    MATCH_CONTEXT Context;
    SIZE_T Position;

    if (!Pattern->Regex)
    {
        if (Pattern->Length > Length)
            return FALSE;
        if (AnchorStart && AnchorEnd)
            return Pattern->Length == Length && memcmp(Line, Pattern->Text, Length) == 0;
        if (AnchorStart)
            return memcmp(Line, Pattern->Text, Pattern->Length) == 0;
        if (AnchorEnd)
            return memcmp(Line + Length - Pattern->Length, Pattern->Text, Pattern->Length) == 0;
        for (Position = 0; Position + Pattern->Length <= Length; Position++)
        {
            if (memcmp(Line + Position, Pattern->Text, Pattern->Length) == 0)
                return TRUE;
        }
        return FALSE;
    }

    AnchorStart = AnchorStart || Pattern->AnchorStart;
    AnchorEnd = AnchorEnd || Pattern->AnchorEnd;
    Context.Pattern = Pattern;
    Context.Line = Line;
    Context.Length = Length;
    Context.AnchorEnd = AnchorEnd;
    Context.Failed = PrepareMemo(Pattern, Length);
    for (Position = 0; Position <= Length; Position++)
    {
        if (MatchTokens(&Context, 0, Position))
            return TRUE;
        if (AnchorStart)
            break;
    }
    return FALSE;
}

static BOOL
LineMatches(
    _In_reads_(Length) PCSTR Line,
    _In_ SIZE_T Length,
    _Out_ PBOOL Matched)
{
    SIZE_T Index;

    *Matched = FALSE;
    if (IgnoreCase)
    {
        if (Length + 1 > FoldedBuffer.Size && !GrowBuffer(&FoldedBuffer, Length + 1))
            return FALSE;
        for (Index = 0; Index < Length; Index++)
            FoldedBuffer.Data[Index] = (CHAR)tolower((UCHAR)Line[Index]);
        Line = FoldedBuffer.Data;
    }

    for (Index = 0; Index < PatternCount; Index++)
    {
        if (PatternMatches(&Patterns[Index], Line, Length))
        {
            *Matched = TRUE;
            break;
        }
    }
    return TRUE;
}

static PCSTR DirectoryBase;
static BOOL DirectoryHeaderPending;

static VOID
PrintName(
    _In_ PCSTR Name)
{
    HANDLE Output = GetStdHandle(STD_OUTPUT_HANDLE);
    CONSOLE_SCREEN_BUFFER_INFO Info;
    WORD Attributes = 0;
    BOOL Colored = FALSE;

    if (DirectoryBase)
    {
        SIZE_T BaseLength = strlen(DirectoryBase);

        if (DirectoryHeaderPending)
        {
            SIZE_T Trim = BaseLength;

            if (Trim > 1 && (DirectoryBase[Trim - 1] == '\\' || DirectoryBase[Trim - 1] == '/'))
                Trim--;
            fprintf(stdout, "  %.*s:\n", (int)Trim, DirectoryBase);
            DirectoryHeaderPending = FALSE;
        }
        if (_strnicmp(Name, DirectoryBase, BaseLength) == 0)
            Name += BaseLength;
    }

    if (UseNameColor && GetConsoleScreenBufferInfo(Output, &Info))
    {
        Attributes = Info.wAttributes;
        fflush(stdout);
        SetConsoleTextAttribute(Output, NameColor);
        Colored = TRUE;
    }

    fputs(Name, stdout);

    if (Colored)
    {
        fflush(stdout);
        SetConsoleTextAttribute(Output, Attributes);
    }
}

static VOID
PrintNumber(
    _In_ ULONGLONG Number)
{
    CHAR Text[32];

    _ui64toa(Number, Text, 10);
    fputs(Text, stdout);
    fputc(':', stdout);
}

static VOID
SearchStream(
    _In_ FILE *File,
    _In_opt_ PCSTR Name)
{
    SIZE_T Length, Consumed;
    ULONGLONG Offset = 0;
    ULONGLONG Number = 0;
    READ_STATUS Status = ReadEof;
    BOOL Matched;

    while ((Status = ReadLine(File, &LineBuffer, &Length, &Consumed)) == ReadOk)
    {
        Number++;
        if (!LineMatches(LineBuffer.Data, Length, &Matched))
            return;
        if (Matched != Invert)
        {
            Found = TRUE;
            if (NamesOnly)
            {
                if (Name)
                {
                    PrintName(Name);
                    fputs("\r\n", stdout);
                }
                return;
            }
            if (ShowNames && Name)
            {
                PrintName(Name);
                fputc(':', stdout);
            }
            if (PrintNumbers)
                PrintNumber(Number);
            if (PrintOffsets)
                PrintNumber(Offset);
            fwrite(LineBuffer.Data, 1, Length, stdout);
            /* Win11 does not terminate a final line that has no line break */
            if (Consumed > Length)
                fputs("\r\n", stdout);
        }
        Offset += Consumed;
    }
    if (Status == ReadError)
        ReportNoMemory();
    else if (Status == ReadIoError)
        ReportSystemError(ERROR_READ_FAULT);
}

static BOOL
HasNonPrintable(
    _In_ FILE *File)
{
    BOOL Result = FALSE;
    int c;

    while ((c = getc(File)) != EOF)
    {
        if (c < 0x20 && c != '\t' && c != '\n' && c != '\v' && c != '\f' && c != '\r' && c != 0x1A)
        {
            Result = TRUE;
            break;
        }
    }
    rewind(File);
    return Result;
}

static VOID
SearchFile(
    _In_ PCSTR Path)
{
    DWORD Attributes = GetFileAttributesA(Path);
    FILE *File;

    if (Attributes != INVALID_FILE_ATTRIBUTES &&
        (Attributes & FILE_ATTRIBUTE_OFFLINE) && !IncludeOffline)
    {
        return;
    }

    /* Win11 skips a directory named as a file without a message */
    if (Attributes != INVALID_FILE_ATTRIBUTES && (Attributes & FILE_ATTRIBUTE_DIRECTORY))
        return;

    File = fopen(Path, "rb");
    if (!File)
    {
        PrintResource(IDS_CANNOT_OPEN, Path);
        return;
    }

    if (!SkipBinary || !HasNonPrintable(File))
        SearchStream(File, Path);
    fclose(File);
}

static PSTR
JoinPath(
    _In_ PCSTR First,
    _In_ PCSTR Second,
    _In_ PCSTR Third)
{
    SIZE_T Length1 = strlen(First), Length2 = strlen(Second), Length3 = strlen(Third);
    PSTR Path;

    if (Length1 > SIZE_MAX - 1 || Length2 > SIZE_MAX - 1 - Length1 ||
        Length3 > SIZE_MAX - 1 - Length1 - Length2)
    {
        ReportNoMemory();
        return NULL;
    }

    Path = malloc(Length1 + Length2 + Length3 + 1);
    if (!Path)
    {
        ReportNoMemory();
        return NULL;
    }
    memcpy(Path, First, Length1);
    memcpy(Path + Length1, Second, Length2);
    memcpy(Path + Length1 + Length2, Third, Length3 + 1);
    return Path;
}

static BOOL
SearchDirectory(
    _In_ PCSTR Directory,
    _In_ PCSTR Mask)
{
    WIN32_FIND_DATAA Data;
    HANDLE Find;
    PSTR Path;
    BOOL Any = FALSE;

    Path = JoinPath(Directory, Mask, "");
    if (!Path)
        return FALSE;
    Find = FindFirstFileA(Path, &Data);
    free(Path);
    if (Find != INVALID_HANDLE_VALUE)
    {
        do
        {
            if (Data.dwFileAttributes & FILE_ATTRIBUTE_DIRECTORY)
                continue;
            Path = JoinPath(Directory, Data.cFileName, "");
            if (Path)
            {
                SearchFile(Path);
                free(Path);
            }
            Any = TRUE;
        } while (FindNextFileA(Find, &Data));
        FindClose(Find);
    }

    if (!Recurse)
        return Any;

    Path = JoinPath(Directory, "*", "");
    if (!Path)
        return Any;
    Find = FindFirstFileA(Path, &Data);
    free(Path);
    if (Find == INVALID_HANDLE_VALUE)
        return Any;

    do
    {
        if (!(Data.dwFileAttributes & FILE_ATTRIBUTE_DIRECTORY) ||
            (Data.dwFileAttributes & FILE_ATTRIBUTE_REPARSE_POINT) ||
            strcmp(Data.cFileName, ".") == 0 || strcmp(Data.cFileName, "..") == 0)
        {
            continue;
        }
        Path = JoinPath(Directory, Data.cFileName, "\\");
        if (Path)
        {
            if (SearchDirectory(Path, Mask))
                Any = TRUE;
            free(Path);
        }
    } while (FindNextFileA(Find, &Data));
    FindClose(Find);
    return Any;
}

static VOID
SearchSpec(
    _In_ PCSTR Base,
    _In_ PCSTR Spec)
{
    PCSTR Name = Spec;
    PCSTR Char;
    PSTR Directory;
    SIZE_T BaseLength = strlen(Base);

    for (Char = Spec; *Char; Char++)
    {
        if (*Char == '\\' || *Char == '/' || *Char == ':')
            Name = Char + 1;
    }

    Directory = malloc(BaseLength + (SIZE_T)(Name - Spec) + 1);
    if (!Directory)
    {
        ReportNoMemory();
        return;
    }
    memcpy(Directory, Base, BaseLength);
    memcpy(Directory + BaseLength, Spec, (SIZE_T)(Name - Spec));
    Directory[BaseLength + (Name - Spec)] = '\0';

    if (*Name && !strpbrk(Name, "*?"))
    {
        /* Win11 skips a directory named as a file without a message */
        PSTR Path = malloc(strlen(Directory) + strlen(Name) + 1);

        if (Path)
        {
            DWORD Attributes;

            strcpy(Path, Directory);
            strcat(Path, Name);
            Attributes = GetFileAttributesA(Path);
            free(Path);
            if (Attributes != INVALID_FILE_ATTRIBUTES && (Attributes & FILE_ATTRIBUTE_DIRECTORY))
            {
                free(Directory);
                return;
            }
        }
    }

    if (!SearchDirectory(Directory, *Name ? Name : "*"))
        PrintResource(IDS_CANNOT_OPEN, Spec);
    free(Directory);
}

static VOID
SearchSpecInDirectories(
    _In_ PCSTR Directories,
    _In_ PCSTR Spec)
{
    PCSTR Start = Directories;

    while (*Start)
    {
        PCSTR End = strchr(Start, ';');
        SIZE_T Length = End ? (SIZE_T)(End - Start) : strlen(Start);

        if (Length)
        {
            PSTR Base = malloc(Length + 2);

            if (Base)
            {
                memcpy(Base, Start, Length);
                Base[Length] = '\0';
                if (Base[Length - 1] != '\\' && Base[Length - 1] != '/' && Base[Length - 1] != ':')
                {
                    Base[Length] = '\\';
                    Base[Length + 1] = '\0';
                }
                DirectoryBase = Base;
                DirectoryHeaderPending = TRUE;
                SearchSpec(Base, Spec);
                DirectoryBase = NULL;
                free(Base);
            }
            else
            {
                ReportNoMemory();
            }
        }
        if (!End)
            break;
        Start = End + 1;
    }
}

static BOOL
ParseColor(
    _In_ PCSTR Text)
{
    char *End;
    unsigned long Value = strtoul(Text, &End, 16);

    if (End == Text || *End || Value > 0xFF)
        return FALSE;
    NameColor = (WORD)Value;
    UseNameColor = TRUE;
    return TRUE;
}

static CHAR Ignored[16];
static SIZE_T IgnoredCount;

static BOOL
ParseOption(
    _In_ PCSTR Option,
    _Inout_ PCSTR *StringFile,
    _Inout_ PCSTR *ListFile,
    _Inout_ PCSTR *Directories,
    _Inout_ PBOOL HaveStrings)
{
    if (Option[0] && Option[1] == ':')
    {
        switch (toupper((UCHAR)Option[0]))
        {
            case 'C':
                *HaveStrings = TRUE;
                return AddPattern(Option + 2, strlen(Option + 2), TRUE);
            case 'G':
                *HaveStrings = TRUE;
                *StringFile = Option + 2;
                return TRUE;
            case 'F':
                *ListFile = Option + 2;
                return TRUE;
            case 'D':
                *Directories = Option + 2;
                return TRUE;
            case 'A':
                return ParseColor(Option + 2);
            default:
                return FALSE;
        }
    }

    if (_stricmp(Option, "OFF") == 0 || _stricmp(Option, "OFFLINE") == 0)
    {
        IncludeOffline = TRUE;
        return TRUE;
    }

    if (*Option == '\0')
        return FALSE;

    for (; *Option; Option++)
    {
        switch (toupper((UCHAR)*Option))
        {
            case 'B': MatchBegin = TRUE; break;
            case 'E': MatchEnd = TRUE; break;
            case 'L': ForceLiteral = TRUE; break;
            case 'R': ForceRegex = TRUE; break;
            case 'S': Recurse = TRUE; break;
            case 'I': IgnoreCase = TRUE; break;
            case 'X': ExactLine = TRUE; break;
            case 'V': Invert = TRUE; break;
            case 'N': PrintNumbers = TRUE; break;
            case 'M': NamesOnly = TRUE; break;
            case 'O': PrintOffsets = TRUE; break;
            case 'P': SkipBinary = TRUE; break;
            default:
                /* Win11 warns about an unknown switch and carries on */
                if (IgnoredCount < ARRAYSIZE(Ignored) - 1)
                    Ignored[IgnoredCount++] = (CHAR)*Option;
                break;
        }
    }
    return TRUE;
}

int
main(
    int argc,
    char **argv)
{
    PCSTR StringFile = NULL, ListFile = NULL, Directories = NULL;
    BOOL HaveStrings = FALSE, OptionsDone = FALSE, DefaultRegex = FALSE;
    SIZE_T Index;
    int Argument;

    for (Argument = 1; Argument < argc; Argument++)
    {
        PCSTR Text = argv[Argument];

        if (!OptionsDone && (Text[0] == '/' || Text[0] == '-') && Text[1])
        {
            if (strcmp(Text + 1, "?") == 0)
            {
                Usage();
                return 0;
            }
            if ((Text[1] == 'c' || Text[1] == 'C') && Text[2] == ':' && !Text[3])
            {
                CHAR Letter[2] = { Text[1], '\0' };

                PrintResource(IDS_ARG_MISSING, Letter);
                return 2;
            }
            if (!ParseOption(Text + 1, &StringFile, &ListFile, &Directories, &HaveStrings))
            {
                Usage();
                return 2;
            }
            continue;
        }

        OptionsDone = TRUE;
        if (!HaveStrings)
        {
            if (!AddSpaceSeparatedPatterns(Text))
                return 2;
            HaveStrings = TRUE;
        }
        else if (!AddSpec(Text))
        {
            return 2;
        }
    }

    if (StringFile && !ReadStringFile(StringFile))
        return 2;
    if (ListFile && !ReadFileList(ListFile))
        return 2;

    if (PatternCount == 0)
    {
        PrintResource(IDS_BAD_COMMAND_LINE, "");
        return 2;
    }

    for (Index = 0; Index < PatternCount; Index++)
    {
        if (!Patterns[Index].LiteralByDefault)
        {
            DefaultRegex = strpbrk(Patterns[Index].Text, ".*^$[\\") != NULL;
            break;
        }
    }

    for (Index = 0; Index < PatternCount; Index++)
    {
        PSEARCH_PATTERN Pattern = &Patterns[Index];

        if (ForceRegex)
            Pattern->Regex = TRUE;
        else if (ForceLiteral || Pattern->LiteralByDefault)
            Pattern->Regex = FALSE;
        else
            Pattern->Regex = DefaultRegex;

        if (Pattern->Length > MAX_SEARCH_STRING)
        {
            PrintResource(IDS_TOO_LONG, "");
            return 2;
        }
        if (!CompilePattern(Pattern))
        {
            if (!ErrorOccurred)
                PrintResource(PatternTooLong ? IDS_TOO_LONG : IDS_NO_STRINGS, "");
            return 2;
        }
    }

    ShowNames = SpecCount > 1 || ListFile || Directories || Recurse;
    for (Index = 0; Index < SpecCount && !ShowNames; Index++)
        ShowNames = strpbrk(Specs[Index], "*?") != NULL;

    _setmode(_fileno(stdout), _O_BINARY);

    if (SpecCount == 0)
    {
        _setmode(_fileno(stdin), _O_BINARY);
        SearchStream(stdin, NULL);
    }
    else
    {
        for (Index = 0; Index < SpecCount; Index++)
        {
            if (Directories)
                SearchSpecInDirectories(Directories, Specs[Index]);
            else
                SearchSpec("", Specs[Index]);
        }
    }

    fflush(stdout);
    for (Index = 0; Index < IgnoredCount; Index++)
    {
        CHAR Letter[2] = { Ignored[Index], '\0' };

        PrintResource(IDS_SWITCH_IGNORED, Letter);
    }
    if (ErrorOccurred)
        return 2;
    return Found ? 0 : 1;
}
