/*
 * PROJECT:     LiberNT Consent UI
 * LICENSE:     GPL-3.0-or-later (https://spdx.org/licenses/GPL-3.0-or-later)
 * PURPOSE:     Asks the user whether an administrative program may run
 * COPYRIGHT:   Copyright 2026 Leeway Open Software
 *
 * Started by the elevation broker as SYSTEM in the user's session, on the user's
 * desktop. Command lines:
 *   consent.exe <caller hwnd in hex> "<final path>" <command line>
 *       the consent prompt (Yes / No); the exit code is IDYES or IDNO
 *   both forms can start with /f <held subject handle> [/v <proof pipe>]: the signature is checked
 *       through the held handle, and what is shown as verified is reported on the proof pipe
 *   consent.exe /c "<account or empty>" <record pipe in hex> <verdict pipe in hex> <caller hwnd> "<final path>" <command line>
 *       the credential prompt: an administrator's name and password, typed here and sent to the
 *       broker over the inherited record pipe; the broker alone runs the logon and answers on the
 *       verdict pipe, as many times as it allows. IDYES only after the broker's "ok".
 *
 * The prompt names the program, its publisher (the signer of an Authenticode signature
 * the system trusts, else Unknown with a warning band), where the file came from, and on
 * request its location, the full command line and the signer's certificate.
 */

#include <windef.h>
#include <winbase.h>
#include <wingdi.h>
#include <winuser.h>
#include <winnls.h>
#include <wincrypt.h>
#include <wintrust.h>
#include <softpub.h>
#include <mssip.h>
#include <prsht.h>
#include <cryptuiapi.h>
#include <lm.h>
#include <msi.h>
#include <msiquery.h>
#include <wchar.h>
#include <stdlib.h>
#include <strsafe.h>
#include "resource.h"

/* Longer command lines are cut for display; the length is shown so a cut is visible */
#define CONSENT_MAX_COMMAND 160

#ifndef OIC_SHIELD
#define OIC_SHIELD 32518
#endif

/* Window heights in dialog units, details hidden and shown */
#define CONSENT_HEIGHT_PLAIN       120
#define CONSENT_HEIGHT_DETAILS     214
#define CREDENTIAL_HEIGHT_PLAIN    172
#define CREDENTIAL_HEIGHT_DETAILS  266

/* The record consent writes and the verdicts the broker answers; both sides keep these */
#define CONSENT_RECORD_VERSION 1
typedef struct _CONSENT_CREDENTIAL_RECORD
{
    DWORD Size;
    DWORD Version;
    WCHAR User[256];
    WCHAR Domain[256];
    WCHAR Password[256];
} CONSENT_CREDENTIAL_RECORD, *PCONSENT_CREDENTIAL_RECORD;

#define CONSENT_VERDICT_OK          0
#define CONSENT_VERDICT_WRONG       1
#define CONSENT_VERDICT_NOT_ADMIN   2
#define CONSENT_VERDICT_REFUSED     3
#define CONSENT_VERDICT_RESTRICTED  4
#define CONSENT_VERDICT_LOCKED      5

typedef struct _CONSENT_ARGS
{
    HWND hwndCaller;
    PCWSTR ImagePath;
    PCWSTR CommandLine;
    PCWSTR DisplayName;             /* a COM class's LocalizedString (/n), or NULL */
    PCWSTR IconReference;           /* a COM class's registered icon (/i), or NULL */
    BOOL Credentials;               /* the credential prompt */
    PCWSTR Account;                 /* the account the broker fixed, or empty */
    HANDLE RecordPipe;              /* consent writes */
    HANDLE VerdictPipe;             /* consent reads */
    HANDLE SubjectFile;             /* the subject as the broker holds it (/f), or NULL */
    HANDLE ProofPipe;               /* consent writes what it verified on the subject (/v), or NULL */
} CONSENT_ARGS, *PCONSENT_ARGS;

typedef struct _CONSENT_STATE
{
    PCONSENT_ARGS Args;
    BOOL Verified;                  /* a signature the system trusts */
    WCHAR Publisher[256];           /* the signer's name when Verified */
    PCCERT_CONTEXT SignerCert;      /* for the certificate dialog, when Verified */
    BYTE Digest[64];                /* the signed digest of the subject, when Verified */
    DWORD DigestSize;
    WCHAR Origin[300];
    BOOL DetailsShown;
    HBRUSH BannerBrush;
    COLORREF BannerText;
    HICON OwnedIcon;                /* a class icon we loaded and must free */
    BOOL Package;                   /* the subject is an installer package (see IsPackageRequest) */
    WCHAR ProductName[256];         /* the package's ProductName, when it has one */
    WCHAR PackageText[1024];        /* operation, version, manufacturer, language and path */
} CONSENT_STATE, *PCONSENT_STATE;

/* One line, single blanks, no control characters, cut with its length when long */
static
void
FormatCommandLine(PCWSTR CommandLine, PWSTR Display, size_t DisplayChars)
{
    size_t Length = 0, Total = wcslen(CommandLine), Pos;
    BOOL Blank = TRUE;

    for (Pos = 0; Pos < Total && Length + 1 < DisplayChars; Pos++)
    {
        WCHAR c = CommandLine[Pos];
        if (c <= L' ' || c == 0x7F)
        {
            if (!Blank)
                Display[Length++] = L' ';
            Blank = TRUE;
            continue;
        }
        Display[Length++] = c;
        Blank = FALSE;
        if (Length >= CONSENT_MAX_COMMAND)
            break;
    }
    while (Length > 0 && Display[Length - 1] == L' ')
        Length--;
    Display[Length] = UNICODE_NULL;
    if (Pos < Total)
    {
        StringCchCatW(Display, DisplayChars, L"\x2026");
        StringCchPrintfW(Display + wcslen(Display), DisplayChars - wcslen(Display),
                         L" (%Iu characters)", Total);
    }
}

/* The caller's window only says where the prompt goes; it never owns the prompt */
static
void
PlaceNearCaller(HWND hwnd, HWND hwndCaller)
{
    RECT Caller, Self, Work;
    int x, y;

    if (hwndCaller == NULL || !IsWindow(hwndCaller) || !GetWindowRect(hwndCaller, &Caller) ||
        !GetWindowRect(hwnd, &Self) || !SystemParametersInfoW(SPI_GETWORKAREA, 0, &Work, 0))
    {
        return;
    }
    x = (Caller.left + Caller.right - (Self.right - Self.left)) / 2;
    y = (Caller.top + Caller.bottom - (Self.bottom - Self.top)) / 2;
    x = max(Work.left, min(x, Work.right - (Self.right - Self.left)));
    y = max(Work.top, min(y, Work.bottom - (Self.bottom - Self.top)));
    SetWindowPos(hwnd, NULL, x, y, 0, 0, SWP_NOSIZE | SWP_NOZORDER | SWP_NOACTIVATE);
}

/* The path still names the file behind the handle (same volume, same file index) */
static
BOOL
IsSameFile(PCWSTR Path, HANDLE File)
{
    BY_HANDLE_FILE_INFORMATION Named, Held;
    HANDLE hNamed;
    BOOL Same;

    hNamed = CreateFileW(Path, FILE_READ_ATTRIBUTES, FILE_SHARE_READ | FILE_SHARE_WRITE | FILE_SHARE_DELETE,
                         NULL, OPEN_EXISTING, 0, NULL);
    if (hNamed == INVALID_HANDLE_VALUE)
        return FALSE;
    Same = GetFileInformationByHandle(hNamed, &Named) && GetFileInformationByHandle(File, &Held) &&
           Named.dwVolumeSerialNumber == Held.dwVolumeSerialNumber &&
           Named.nFileIndexHigh == Held.nFileIndexHigh && Named.nFileIndexLow == Held.nFileIndexLow;
    CloseHandle(hNamed);
    return Same;
}

/* The signer of an Authenticode signature the system trusts; FALSE for no signature, an
   untrusted chain or any failure, which the prompt all shows as Unknown. The file is the
   final path the broker opened without write sharing, so it cannot change under the check. */
static
BOOL
GetTrustedPublisher(PCWSTR Path, HANDLE File, PWSTR Name, size_t NameChars, PCCERT_CONTEXT *SignerCert,
                    BYTE *Digest, DWORD *DigestSize)
{
    GUID Action = WINTRUST_ACTION_GENERIC_VERIFY_V2;
    WINTRUST_FILE_INFO FileInfo;
    WINTRUST_DATA Data;
    CRYPT_PROVIDER_DATA *ProviderData;
    CRYPT_PROVIDER_SGNR *Signer;
    CRYPT_PROVIDER_CERT *Cert;
    BOOL Result = FALSE;

    *SignerCert = NULL;
    *DigestSize = 0;
    Name[0] = UNICODE_NULL;

    ZeroMemory(&FileInfo, sizeof(FileInfo));
    FileInfo.cbStruct = sizeof(FileInfo);
    FileInfo.pcwszFilePath = Path;
    /* the trust provider reads through the held handle when the broker passed one */
    FileInfo.hFile = File;

    ZeroMemory(&Data, sizeof(Data));
    Data.cbStruct = sizeof(Data);
    Data.dwUIChoice = WTD_UI_NONE;
    Data.fdwRevocationChecks = WTD_REVOKE_NONE;
    Data.dwUnionChoice = WTD_CHOICE_FILE;
    Data.pFile = &FileInfo;
    Data.dwStateAction = WTD_STATEACTION_VERIFY;
    Data.dwProvFlags = WTD_SAFER_FLAG;

    if (WinVerifyTrust(INVALID_HANDLE_VALUE, &Action, &Data) == ERROR_SUCCESS)
    {
        ProviderData = WTHelperProvDataFromStateData(Data.hWVTStateData);
        Signer = ProviderData ? WTHelperGetProvSignerFromChain(ProviderData, 0, FALSE, 0) : NULL;
        Cert = Signer ? WTHelperGetProvCertFromChain(Signer, 0) : NULL;
        /* The digest the signature covers, for the broker: it checks the copy it launches
         * against it (see WriteProof) */
        if (Cert && Cert->pCert && ProviderData->pPDSip && ProviderData->pPDSip->psIndirectData &&
            ProviderData->pPDSip->psIndirectData->Digest.cbData != 0 &&
            ProviderData->pPDSip->psIndirectData->Digest.cbData <= 64 &&
            CertGetNameStringW(Cert->pCert, CERT_NAME_SIMPLE_DISPLAY_TYPE, 0, NULL, Name, (DWORD)NameChars) > 1)
        {
            *DigestSize = ProviderData->pPDSip->psIndirectData->Digest.cbData;
            CopyMemory(Digest, ProviderData->pPDSip->psIndirectData->Digest.pbData, *DigestSize);
            *SignerCert = CertDuplicateCertificateContext(Cert->pCert);
            Result = TRUE;
        }
    }
    Data.dwStateAction = WTD_STATEACTION_CLOSE;
    WinVerifyTrust(INVALID_HANDLE_VALUE, &Action, &Data);
    return Result;
}

/* Where the file came from, by the zone the downloader recorded in the Zone.Identifier stream.
   Only the zone category is shown: the stream is written by whoever made the file, so its
   other fields (the host, the referrer) are that party's text and have no place in the prompt. */
static
void
GetFileOrigin(PCWSTR Path, PWSTR Origin, size_t OriginChars)
{
    WCHAR StreamPath[MAX_PATH + 32];
    HANDLE File;
    CHAR Buffer[1024];
    DWORD Read = 0;
    PCSTR Line, Zone = NULL, Next;
    int ZoneId = -1;

    StringCchCopyW(Origin, OriginChars, L"Hard drive on this computer");
    if (Path[0] == L'\\' && Path[1] == L'\\')
        StringCchCopyW(Origin, OriginChars, L"Network location");
    else if (Path[0] != UNICODE_NULL && Path[1] == L':' && Path[2] == L'\\')
    {
        WCHAR Root[4] = { Path[0], L':', L'\\', UNICODE_NULL };

        switch (GetDriveTypeW(Root))
        {
            case DRIVE_REMOVABLE:
                StringCchCopyW(Origin, OriginChars, L"Removable media on this computer");
                break;
            case DRIVE_CDROM:
                StringCchCopyW(Origin, OriginChars, L"CD/DVD drive");
                break;
            default:
                break;
        }
    }

    if (FAILED(StringCchPrintfW(StreamPath, _countof(StreamPath), L"%s:Zone.Identifier", Path)))
        return;
    File = CreateFileW(StreamPath, GENERIC_READ, FILE_SHARE_READ | FILE_SHARE_WRITE, NULL, OPEN_EXISTING, 0, NULL);
    if (File == INVALID_HANDLE_VALUE)
        return;
    if (!ReadFile(File, Buffer, sizeof(Buffer) - 1, &Read, NULL))
        Read = 0;
    CloseHandle(File);
    Buffer[Read] = '\0';

    for (Line = Buffer; *Line; Line = Next)
    {
        Next = strchr(Line, '\n');
        Next = Next ? Next + 1 : Line + strlen(Line);
        if (_strnicmp(Line, "ZoneId=", 7) == 0)
            Zone = Line + 7;
    }
    if (Zone)
        ZoneId = atoi(Zone);
    switch (ZoneId)
    {
        case 1:
            StringCchCopyW(Origin, OriginChars, L"Local network");
            break;
        case 2:
            StringCchCopyW(Origin, OriginChars, L"Trusted site");
            break;
        case 3:
        case 4:
            StringCchCopyW(Origin, OriginChars, L"Downloaded from the Internet");
            break;
        default:
            break;
    }
}

/* The window grows or shrinks to the given height in dialog units; the frame stays */
static
void
SetDialogHeight(HWND hwnd, int DialogUnits)
{
    RECT Units = { 0, 0, 0, DialogUnits }, Window, Client;
    int Frame;

    MapDialogRect(hwnd, &Units);
    if (!GetWindowRect(hwnd, &Window) || !GetClientRect(hwnd, &Client))
        return;
    Frame = (Window.bottom - Window.top) - (Client.bottom - Client.top);
    SetWindowPos(hwnd, NULL, 0, 0, Window.right - Window.left, Units.bottom + Frame,
                 SWP_NOMOVE | SWP_NOZORDER | SWP_NOACTIVATE);
}

static
void
ShowDetails(HWND hwnd, PCONSENT_STATE State, BOOL Show)
{
    static const int Controls[] = { IDC_LOCATION_LABEL, IDC_LOCATION, IDC_COMMAND_LABEL, IDC_COMMAND };
    size_t i;
    size_t First = State->Package ? 2 : 0;
    int Plain = State->Args->Credentials ? CREDENTIAL_HEIGHT_PLAIN : CONSENT_HEIGHT_PLAIN;
    int Details = State->Args->Credentials ? CREDENTIAL_HEIGHT_DETAILS : CONSENT_HEIGHT_DETAILS;

    State->DetailsShown = Show;
    SetDialogHeight(hwnd, Show ? Details : Plain);
    for (i = First; i < _countof(Controls); i++)
        ShowWindow(GetDlgItem(hwnd, Controls[i]), Show ? SW_SHOW : SW_HIDE);
    ShowWindow(GetDlgItem(hwnd, IDC_CERT), (Show && State->Verified) ? SW_SHOW : SW_HIDE);
    SetDlgItemTextW(hwnd, IDC_DETAILS, Show ? L"Hide &details" : L"Show more &details");
}

static
void
ShowCertificate(HWND hwnd, PCONSENT_STATE State)
{
    CRYPTUI_VIEWCERTIFICATE_STRUCTW View;

    if (State->SignerCert == NULL)
        return;
    ZeroMemory(&View, sizeof(View));
    View.dwSize = sizeof(View);
    View.hwndParent = hwnd;
    View.dwFlags = CRYPTUI_DISABLE_EDITPROPERTIES | CRYPTUI_DISABLE_ADDTOSTORE;
    View.pCertContext = State->SignerCert;
    CryptUIDlgViewCertificateW(&View, NULL);
}

/* The enabled user accounts of the local Administrators group, by SID (level 2), as the
   choices of the credential prompt; the broker still decides whom it accepts */
static
void
FillAdministrators(HWND Combo)
{
    PLOCALGROUP_MEMBERS_INFO_2 Members = NULL;
    DWORD Read = 0, Total = 0, i;

    if (NetLocalGroupGetMembers(NULL, L"Administrators", 2, (LPBYTE *)&Members, MAX_PREFERRED_LENGTH,
                                &Read, &Total, NULL) != NERR_Success || Members == NULL)
    {
        return;
    }
    for (i = 0; i < Read; i++)
    {
        PCWSTR Name;
        PUSER_INFO_1 User = NULL;
        BOOL Enabled = TRUE;

        if (Members[i].lgrmi2_sidusage != SidTypeUser || Members[i].lgrmi2_domainandname == NULL)
            continue;
        Name = wcschr(Members[i].lgrmi2_domainandname, L'\\');
        Name = Name ? Name + 1 : Members[i].lgrmi2_domainandname;
        if (NetUserGetInfo(NULL, Name, 1, (LPBYTE *)&User) == NERR_Success && User != NULL)
        {
            Enabled = !(User->usri1_flags & UF_ACCOUNTDISABLE);
            NetApiBufferFree(User);
        }
        if (Enabled && SendMessageW(Combo, CB_FINDSTRINGEXACT, (WPARAM)-1, (LPARAM)Name) == CB_ERR)
            SendMessageW(Combo, CB_ADDSTRING, 0, (LPARAM)Name);
    }
    NetApiBufferFree(Members);
}

/* Writes the typed credentials to the broker and reads its verdict; the record and the typed
   password leave memory before this returns, whatever the verdict */
static
DWORD
SendCredentials(HWND hwnd, PCONSENT_ARGS Args)
{
    CONSENT_CREDENTIAL_RECORD Record;
    WCHAR Account[512];
    PCWSTR Separator;
    DWORD Written = 0, Read = 0, Verdict = CONSENT_VERDICT_REFUSED;

    ZeroMemory(&Record, sizeof(Record));
    Record.Size = sizeof(Record);
    Record.Version = CONSENT_RECORD_VERSION;

    GetDlgItemTextW(hwnd, IDC_USER, Account, _countof(Account));
    Separator = wcschr(Account, L'\\');
    if (Separator)
    {
        StringCchCopyNW(Record.Domain, _countof(Record.Domain), Account, Separator - Account);
        StringCchCopyW(Record.User, _countof(Record.User), Separator + 1);
    }
    else if ((Separator = wcschr(Account, L'@')) != NULL)
    {
        StringCchCopyW(Record.User, _countof(Record.User), Account);
    }
    else
    {
        StringCchCopyW(Record.Domain, _countof(Record.Domain), L".");
        StringCchCopyW(Record.User, _countof(Record.User), Account);
    }
    GetDlgItemTextW(hwnd, IDC_PASSWORD, Record.Password, _countof(Record.Password));
    SetDlgItemTextW(hwnd, IDC_PASSWORD, L"");

    if (WriteFile(Args->RecordPipe, &Record, sizeof(Record), &Written, NULL) && Written == sizeof(Record))
    {
        if (!ReadFile(Args->VerdictPipe, &Verdict, sizeof(Verdict), &Read, NULL) || Read != sizeof(Verdict))
            Verdict = CONSENT_VERDICT_REFUSED;
    }
    SecureZeroMemory(&Record, sizeof(Record));
    SecureZeroMemory(Account, sizeof(Account));
    return Verdict;
}

/* AppInfo names a package as the subject only for msiexec /LuaExecute (msi elevate.c) */
static
BOOL
IsPackageRequest(PCWSTR ImagePath, PCWSTR CommandLine)
{
    static const WCHAR Marker[] = L"/LuaExecute";
    size_t Length = wcslen(ImagePath);
    PCWSTR p = CommandLine;

    if (Length >= 12 && _wcsicmp(ImagePath + Length - 12, L"\\msiexec.exe") == 0)
        return FALSE;
    while (*p == L' ' || *p == L'\t')
        p++;
    if (*p == L'"')
    {
        p = wcschr(p + 1, L'"');
        if (p == NULL)
            return FALSE;
        p++;
    }
    else
    {
        while (*p != UNICODE_NULL && *p != L' ' && *p != L'\t')
            p++;
    }
    while (*p == L' ' || *p == L'\t')
        p++;
    return _wcsnicmp(p, Marker, _countof(Marker) - 1) == 0 &&
           (p[_countof(Marker) - 1] == L' ' || p[_countof(Marker) - 1] == L'\t');
}

static
void
GetPackageProperty(MSIHANDLE Database, PCWSTR Name, PWSTR Value, DWORD ValueChars)
{
    MSIHANDLE View = 0, Record = 0, Query = 0;
    DWORD Chars = ValueChars;

    Value[0] = UNICODE_NULL;
    if (MsiDatabaseOpenViewW(Database, L"SELECT `Value` FROM `Property` WHERE `Property` = ?", &View) != ERROR_SUCCESS)
        return;
    Query = MsiCreateRecord(1);
    if (Query != 0 && MsiRecordSetStringW(Query, 1, Name) == ERROR_SUCCESS &&
        MsiViewExecute(View, Query) == ERROR_SUCCESS && MsiViewFetch(View, &Record) == ERROR_SUCCESS)
    {
        if (MsiRecordGetStringW(Record, 1, Value, &Chars) != ERROR_SUCCESS)
            Value[0] = UNICODE_NULL;
        MsiCloseHandle(Record);
    }
    if (Query != 0)
        MsiCloseHandle(Query);
    MsiViewClose(View);
    MsiCloseHandle(View);
}

static
void
DescribePackage(PCONSENT_STATE State)
{
    WCHAR Version[64], Manufacturer[256], Language[32], LanguageName[128] = L"";
    MSIHANDLE Database = 0;
    LCID Lcid;

    Version[0] = Manufacturer[0] = Language[0] = UNICODE_NULL;
    if (MsiOpenDatabaseW(State->Args->ImagePath, MSIDBOPEN_READONLY, &Database) == ERROR_SUCCESS)
    {
        GetPackageProperty(Database, L"ProductName", State->ProductName, _countof(State->ProductName));
        GetPackageProperty(Database, L"ProductVersion", Version, _countof(Version));
        GetPackageProperty(Database, L"Manufacturer", Manufacturer, _countof(Manufacturer));
        GetPackageProperty(Database, L"ProductLanguage", Language, _countof(Language));
        MsiCloseHandle(Database);
    }
    Lcid = (LCID)wcstoul(Language, NULL, 10);
    if (Lcid != 0)
        GetLocaleInfoW(Lcid, LOCALE_SLOCALIZEDDISPLAYNAME, LanguageName, _countof(LanguageName));

    StringCchCopyW(State->PackageText, _countof(State->PackageText), L"Install");
    if (Version[0])
        StringCchPrintfW(State->PackageText + wcslen(State->PackageText),
                         _countof(State->PackageText) - wcslen(State->PackageText), L"\r\n%ls", Version);
    if (Manufacturer[0])
        StringCchPrintfW(State->PackageText + wcslen(State->PackageText),
                         _countof(State->PackageText) - wcslen(State->PackageText), L"\r\n%ls", Manufacturer);
    if (LanguageName[0])
        StringCchPrintfW(State->PackageText + wcslen(State->PackageText),
                         _countof(State->PackageText) - wcslen(State->PackageText), L"\r\n%ls", LanguageName);
    StringCchPrintfW(State->PackageText + wcslen(State->PackageText),
                     _countof(State->PackageText) - wcslen(State->PackageText), L"\r\n%ls",
                     State->Args->ImagePath);
}

static
void
PlacePackageDetails(HWND hwnd)
{
    RECT Label = { 10, 128, 72, 136 }, Box = { 76, 128, 310, 186 };

    MapDialogRect(hwnd, &Label);
    MapDialogRect(hwnd, &Box);
    SetWindowPos(GetDlgItem(hwnd, IDC_COMMAND_LABEL), NULL, Label.left, Label.top,
                 Label.right - Label.left, Label.bottom - Label.top, SWP_NOZORDER | SWP_NOACTIVATE);
    SetWindowPos(GetDlgItem(hwnd, IDC_COMMAND), NULL, Box.left, Box.top,
                 Box.right - Box.left, Box.bottom - Box.top, SWP_NOZORDER | SWP_NOACTIVATE);
    SetDlgItemTextW(hwnd, IDC_COMMAND_LABEL, L"Program location:");
}

/* Load the elevated class's own icon from its registered reference, as data only
 * (no code from the referenced module runs); the shield is the fallback. */
static
HICON
LoadClassIcon(PCWSTR Reference)
{
    WCHAR Path[MAX_PATH];
    HICON hIcon = NULL;
    PWSTR Comma;
    int Index = 0;

    if (FAILED(StringCchCopyW(Path, _countof(Path), Reference)))
        return NULL;
    Comma = wcsrchr(Path, L',');
    if (Comma != NULL)
    {
        Index = _wtoi(Comma + 1);
        *Comma = UNICODE_NULL;
    }
    if (Path[0] == UNICODE_NULL)
        return NULL;
    if (PrivateExtractIconsW(Path, Index, 32, 32, &hIcon, NULL, 1, LR_DEFAULTCOLOR) == 0)
        return NULL;
    return hIcon;
}

static
INT_PTR
CALLBACK
ConsentDlgProc(HWND hwnd, UINT uMsg, WPARAM wParam, LPARAM lParam)
{
    PCONSENT_STATE State = (PCONSENT_STATE)GetWindowLongPtrW(hwnd, DWLP_USER);

    switch (uMsg)
    {
        case WM_INITDIALOG:
        {
            HICON hIcon = LoadImageW(NULL, MAKEINTRESOURCEW(OIC_SHIELD), IMAGE_ICON, 32, 32, LR_SHARED);
            WCHAR Display[CONSENT_MAX_COMMAND + 48], Line[300];
            PCWSTR FileName;

            State = (PCONSENT_STATE)lParam;
            SetWindowLongPtrW(hwnd, DWLP_USER, (LONG_PTR)State);

            /* a verified publisher gets the plain band, an unknown one the warning band */
            State->BannerBrush = CreateSolidBrush(State->Verified ? RGB(31, 78, 159) : RGB(244, 196, 48));
            State->BannerText = State->Verified ? RGB(255, 255, 255) : RGB(0, 0, 0);

            if (State->Args->IconReference && State->Args->IconReference[0])
                State->OwnedIcon = LoadClassIcon(State->Args->IconReference);
            if (State->OwnedIcon)
                SendDlgItemMessageW(hwnd, IDC_SHIELD, STM_SETICON, (WPARAM)State->OwnedIcon, 0);
            else if (hIcon)
                SendDlgItemMessageW(hwnd, IDC_SHIELD, STM_SETICON, (WPARAM)hIcon, 0);
            FileName = wcsrchr(State->Args->ImagePath, L'\\');
            FileName = FileName ? FileName + 1 : State->Args->ImagePath;
            /* the program row names the class for a COM elevation; the location row shows its server */
            if (State->Package)
                SetDlgItemTextW(hwnd, IDC_IMAGE, (State->Verified && State->ProductName[0]) ? State->ProductName
                                                                                          : State->Args->ImagePath);
            else
                SetDlgItemTextW(hwnd, IDC_IMAGE, State->Args->DisplayName ? State->Args->DisplayName : FileName);
            if (!State->Verified)
                SetDlgItemTextW(hwnd, IDC_HEADER,
                                L"Do you want to allow this app from an unknown publisher to make changes to your device?");
            if (State->Verified)
            {
                StringCchPrintfW(Line, _countof(Line), L"Verified publisher: %s", State->Publisher);
                SetDlgItemTextW(hwnd, IDC_HEADER_SUB, Line);
                SetDlgItemTextW(hwnd, IDC_PUBLISHER, State->Publisher);
            }
            else
            {
                SetDlgItemTextW(hwnd, IDC_HEADER_SUB, L"Publisher: Unknown");
                SetDlgItemTextW(hwnd, IDC_PUBLISHER, L"Unknown");
            }
            SetDlgItemTextW(hwnd, IDC_ORIGIN, State->Origin);
            SetDlgItemTextW(hwnd, IDC_LOCATION, State->Args->ImagePath);
            FormatCommandLine(State->Args->CommandLine, Display, _countof(Display));
            SetDlgItemTextW(hwnd, IDC_COMMAND, State->Args->CommandLine[0] ? State->Args->CommandLine : Display);
            if (State->Package)
            {
                PlacePackageDetails(hwnd);
                SetDlgItemTextW(hwnd, IDC_COMMAND, State->PackageText);
            }

            if (State->Args->Credentials)
            {
                HWND Combo = GetDlgItem(hwnd, IDC_USER);
                SendDlgItemMessageW(hwnd, IDC_PASSWORD, EM_LIMITTEXT, 255, 0);
                SendMessageW(Combo, CB_LIMITTEXT, 511, 0);
                if (State->Args->Account[0])
                {
                    /* the broker fixed the account: only the password is asked */
                    SendMessageW(Combo, CB_ADDSTRING, 0, (LPARAM)State->Args->Account);
                    SendMessageW(Combo, CB_SETCURSEL, 0, 0);
                    EnableWindow(Combo, FALSE);
                }
                else
                {
                    FillAdministrators(Combo);
                    if (SendMessageW(Combo, CB_GETCOUNT, 0, 0) > 0)
                        SendMessageW(Combo, CB_SETCURSEL, 0, 0);
                }
            }

            ShowDetails(hwnd, State, FALSE);
            PlaceNearCaller(hwnd, State->Args->hwndCaller);
            SetWindowPos(hwnd, HWND_TOPMOST, 0, 0, 0, 0, SWP_NOMOVE | SWP_NOSIZE | SWP_SHOWWINDOW);
            SetForegroundWindow(hwnd);
            if (State->Args->Credentials)
            {
                SetFocus(GetDlgItem(hwnd, State->Args->Account[0] ? IDC_PASSWORD : IDC_USER));
                return FALSE;
            }
            return TRUE;
        }

        case WM_CTLCOLORSTATIC:
        {
            int Id = GetDlgCtrlID((HWND)lParam);
            if (State && (Id == IDC_BANNER || Id == IDC_HEADER || Id == IDC_HEADER_SUB || Id == IDC_SHIELD))
            {
                SetBkMode((HDC)wParam, TRANSPARENT);
                SetTextColor((HDC)wParam, State->BannerText);
                return (INT_PTR)State->BannerBrush;
            }
            break;
        }

        case WM_COMMAND:
            switch (LOWORD(wParam))
            {
                case IDYES:
                    if (State->Args->Credentials)
                    {
                        DWORD Verdict = SendCredentials(hwnd, State->Args);
                        switch (Verdict)
                        {
                            case CONSENT_VERDICT_OK:
                                EndDialog(hwnd, IDYES);
                                break;
                            case CONSENT_VERDICT_WRONG:
                                SetDlgItemTextW(hwnd, IDC_STATUS, L"The user name or password is incorrect. Try again.");
                                SetFocus(GetDlgItem(hwnd, IDC_PASSWORD));
                                break;
                            case CONSENT_VERDICT_NOT_ADMIN:
                                SetDlgItemTextW(hwnd, IDC_STATUS, L"This account cannot approve the request. Use an administrator account.");
                                SetFocus(GetDlgItem(hwnd, IsWindowEnabled(GetDlgItem(hwnd, IDC_USER)) ? IDC_USER : IDC_PASSWORD));
                                break;
                            case CONSENT_VERDICT_RESTRICTED:
                                SetDlgItemTextW(hwnd, IDC_STATUS, L"Account restrictions are preventing this user from signing in.");
                                SetFocus(GetDlgItem(hwnd, IDC_PASSWORD));
                                break;
                            case CONSENT_VERDICT_LOCKED:
                                SetDlgItemTextW(hwnd, IDC_STATUS, L"The referenced account is currently locked out and may not be logged on to.");
                                SetFocus(GetDlgItem(hwnd, IDC_PASSWORD));
                                break;
                            default:
                                EndDialog(hwnd, IDNO);
                                break;
                        }
                        return TRUE;
                    }
                    EndDialog(hwnd, IDYES);
                    return TRUE;
                case IDNO:
                case IDCANCEL:
                    EndDialog(hwnd, IDNO);
                    return TRUE;
                case IDC_DETAILS:
                    ShowDetails(hwnd, State, !State->DetailsShown);
                    return TRUE;
                case IDC_CERT:
                    ShowCertificate(hwnd, State);
                    return TRUE;
            }
            break;

        case WM_CLOSE:
            EndDialog(hwnd, IDNO);
            return TRUE;

        case WM_DESTROY:
            if (State && State->BannerBrush)
            {
                DeleteObject(State->BannerBrush);
                State->BannerBrush = NULL;
            }
            if (State && State->OwnedIcon)
            {
                DestroyIcon(State->OwnedIcon);
                State->OwnedIcon = NULL;
            }
            if (State && State->Args->Credentials)
                SetDlgItemTextW(hwnd, IDC_PASSWORD, L"");
            break;
    }
    return FALSE;
}

/* Skips one argument (quoted or bare) and the blanks after it */
static
PWSTR
SkipArgument(PWSTR p)
{
    if (*p == L'"')
    {
        p++;
        while (*p && *p != L'"')
            p++;
        if (*p == L'"')
            p++;
    }
    else
    {
        while (*p && *p != L' ' && *p != L'\t')
            p++;
    }
    while (*p == L' ' || *p == L'\t')
        p++;
    return p;
}

/* Cuts a quoted argument out of the command line in place; NULL when it is not quoted */
static
PWSTR
TakeQuoted(PWSTR *Cursor)
{
    PWSTR p = *Cursor, q;

    if (*p != L'"')
        return NULL;
    q = wcschr(p + 1, L'"');
    if (q == NULL)
        return NULL;
    *q = UNICODE_NULL;
    *Cursor = q + 1;
    while (**Cursor == L' ' || **Cursor == L'\t')
        (*Cursor)++;
    return p + 1;
}

/* Nothing read for the subject may be shown: it is a program of unknown origin */
static
void
ForgetSubject(PCONSENT_STATE State)
{
    State->Verified = FALSE;
    State->Package = FALSE;
    State->Publisher[0] = UNICODE_NULL;
    State->DigestSize = 0;
    if (State->SignerCert)
    {
        CertFreeCertificateContext(State->SignerCert);
        State->SignerCert = NULL;
    }
    State->ProductName[0] = UNICODE_NULL;
    State->PackageText[0] = UNICODE_NULL;
    State->Origin[0] = UNICODE_NULL;
}

/* Tells the broker what the prompt shows as verified: the digest the trusted signature covers
 * and the signer's certificate, as DWORD size + bytes each. The broker copies the subject only
 * after the answer and launches the copy only when the copy verifies to the same digest and
 * signer, so a subject changed after this check is refused instead of run as verified. */
static
void
WriteProof(HANDLE Pipe, PCONSENT_STATE State)
{
    DWORD CertSize, Written;

    if (State->SignerCert == NULL || State->DigestSize == 0)
        return;
    CertSize = State->SignerCert->cbCertEncoded;
    if (CertSize == 0 || CertSize > 32768)
        return;
    if (WriteFile(Pipe, &State->DigestSize, sizeof(DWORD), &Written, NULL) &&
        WriteFile(Pipe, State->Digest, State->DigestSize, &Written, NULL) &&
        WriteFile(Pipe, &CertSize, sizeof(DWORD), &Written, NULL))
    {
        WriteFile(Pipe, State->SignerCert->pbCertEncoded, CertSize, &Written, NULL);
    }
}

int
WINAPI
wWinMain(HINSTANCE hInstance, HINSTANCE hPrevInstance, LPWSTR lpCmdLine, int nShowCmd)
{
    CONSENT_ARGS Args = { NULL, L"", L"", NULL, NULL, FALSE, L"", NULL, NULL, NULL, NULL };
    CONSENT_STATE State;
    PWSTR p = GetCommandLineW(), q, Quoted;
    INT_PTR Answer;

    p = SkipArgument(p);
    if (*p == UNICODE_NULL)
        return IDNO;

    /* /f <handle> ...: the subject file as the broker holds it, without write or delete sharing */
    if ((p[0] == L'/' || p[0] == L'-') && (p[1] == L'f' || p[1] == L'F') && (p[2] == L' ' || p[2] == L'\t'))
    {
        p = SkipArgument(p);
        Args.SubjectFile = (HANDLE)(ULONG_PTR)wcstoull(p, &q, 16);
        p = SkipArgument(p);
        if (Args.SubjectFile == NULL || *p == UNICODE_NULL)
            return IDNO;
    }

    /* /v <pipe> ...: where to report a verified subject's signed digest and signer (see WriteProof) */
    if (Args.SubjectFile != NULL && (p[0] == L'/' || p[0] == L'-') && (p[1] == L'v' || p[1] == L'V') &&
        (p[2] == L' ' || p[2] == L'\t'))
    {
        p = SkipArgument(p);
        Args.ProofPipe = (HANDLE)(ULONG_PTR)wcstoull(p, &q, 16);
        p = SkipArgument(p);
        if (Args.ProofPipe == NULL || *p == UNICODE_NULL)
            return IDNO;
    }

    /* /n "<name>" ...: the name of an elevated COM class, which AppInfo read from HKLM */
    if ((p[0] == L'/' || p[0] == L'-') && (p[1] == L'n' || p[1] == L'N') && (p[2] == L' ' || p[2] == L'\t'))
    {
        p = SkipArgument(p);
        Quoted = TakeQuoted(&p);
        if (Quoted == NULL || Quoted[0] == UNICODE_NULL)
            return IDNO;
        Args.DisplayName = Quoted;
    }

    /* /i "<icon reference>": the class's registered icon, shown in place of the shield */
    if ((p[0] == L'/' || p[0] == L'-') && (p[1] == L'i' || p[1] == L'I') && (p[2] == L' ' || p[2] == L'\t'))
    {
        p = SkipArgument(p);
        Quoted = TakeQuoted(&p);
        if (Quoted == NULL)
            return IDNO;
        Args.IconReference = Quoted;
    }

    /* /c "<account>" <record pipe> <verdict pipe> ... : the credential prompt */
    if ((p[0] == L'/' || p[0] == L'-') && (p[1] == L'c' || p[1] == L'C') && (p[2] == L' ' || p[2] == L'\t'))
    {
        p = SkipArgument(p);
        Quoted = TakeQuoted(&p);
        if (Quoted == NULL)
            return IDNO;
        Args.Account = Quoted;
        Args.RecordPipe = (HANDLE)(ULONG_PTR)wcstoull(p, &q, 16);
        p = SkipArgument(p);
        Args.VerdictPipe = (HANDLE)(ULONG_PTR)wcstoull(p, &q, 16);
        p = SkipArgument(p);
        if (Args.RecordPipe == NULL || Args.VerdictPipe == NULL || *p == UNICODE_NULL)
            return IDNO;
        Args.Credentials = TRUE;
    }

    /* <caller hwnd> "<path>" <command line> */
    Args.hwndCaller = (HWND)(ULONG_PTR)wcstoull(p, &q, 16);
    p = SkipArgument(p);
    Quoted = TakeQuoted(&p);
    if (Quoted == NULL)
        return IDNO;
    Args.ImagePath = Quoted;
    Args.CommandLine = p;
    if (Args.hwndCaller != NULL && !IsWindow(Args.hwndCaller))
        Args.hwndCaller = NULL;

    ZeroMemory(&State, sizeof(State));
    State.Args = &Args;
    /* A held subject must still be the file the path names: when it is not, nothing read by
     * path (the package's own description) may speak for it, and it is shown as unknown */
    if (Args.SubjectFile != NULL && !IsSameFile(Args.ImagePath, Args.SubjectFile))
    {
        State.Verified = FALSE;
        State.Package = FALSE;
    }
    else
    {
        State.Verified = GetTrustedPublisher(Args.ImagePath, Args.SubjectFile, State.Publisher,
                                             _countof(State.Publisher), &State.SignerCert,
                                             State.Digest, &State.DigestSize);
        State.Package = IsPackageRequest(Args.ImagePath, Args.CommandLine);
    }
    if (State.Package)
    {
        WCHAR Icon[MAX_PATH];
        UINT Length = GetSystemDirectoryW(Icon, _countof(Icon));

        DescribePackage(&State);
        if (Args.IconReference == NULL && Length != 0 && Length < _countof(Icon) &&
            SUCCEEDED(StringCchCatW(Icon, _countof(Icon), L"\\msiexec.exe,0")))
        {
            static WCHAR PackageIcon[MAX_PATH];
            StringCchCopyW(PackageIcon, _countof(PackageIcon), Icon);
            Args.IconReference = PackageIcon;
        }
    }
    GetFileOrigin(Args.ImagePath, State.Origin, _countof(State.Origin));
    /* The description and the origin were read by path: if the path no longer names the held
     * file now, they may have come from another file, so none of it is shown and the subject
     * counts as unknown */
    if (Args.SubjectFile != NULL && (State.Package || State.Verified || State.Origin[0]) &&
        !IsSameFile(Args.ImagePath, Args.SubjectFile))
    {
        ForgetSubject(&State);
    }
    if (Args.ProofPipe != NULL)
    {
        if (State.Verified)
            WriteProof(Args.ProofPipe, &State);
        CloseHandle(Args.ProofPipe);
        Args.ProofPipe = NULL;
    }

    /* No owner: an owned dialog can be reached through its owner's thread, this one cannot */
    Answer = DialogBoxParamW(hInstance,
                             MAKEINTRESOURCEW(Args.Credentials ? IDD_CONSENT_CREDENTIALS : IDD_CONSENT),
                             NULL, ConsentDlgProc, (LPARAM)&State);
    if (State.SignerCert)
        CertFreeCertificateContext(State.SignerCert);
    if (Args.RecordPipe)
        CloseHandle(Args.RecordPipe);
    if (Args.VerdictPipe)
        CloseHandle(Args.VerdictPipe);
    return (Answer == IDYES) ? IDYES : IDNO;
}
