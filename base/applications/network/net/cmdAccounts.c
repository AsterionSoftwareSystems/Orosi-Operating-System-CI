/*
 * COPYRIGHT:       See COPYING in the top level directory
 * PROJECT:         ReactOS net command
 * FILE:            base/applications/network/net/cmdAccounts.c
 * PURPOSE:
 *
 * PROGRAMMERS:     Eric Kohl
 */

#include "net.h"

/* Windows 11 26100 reads an option value as decimal digits only: no sign, no blanks, no hex; more than Max is
   refused like a malformed value */
static
BOOL
ParseCount(
    PCWSTR p,
    ULONG Max,
    PULONG Value)
{
    ULONGLONG n = 0;

    if (*p == UNICODE_NULL)
        return FALSE;
    for (; *p != UNICODE_NULL; p++)
    {
        if (*p < L'0' || *p > L'9')
            return FALSE;
        n = n * 10 + (*p - L'0');
        if (n > Max)
            return FALSE;
    }
    *Value = (ULONG)n;
    return TRUE;
}

static
BOOL
IsOption(
    PCWSTR Arg,
    PCWSTR Name)
{
    return _wcsicmp(Arg, Name) == 0;
}

static
VOID
PrintHelpHint(
    PCWSTR MessageId)
{
    ConMsgPrintf(StdErr, FORMAT_MESSAGE_FROM_HMODULE, hModuleNetMsg, 3514, LANG_USER_DEFAULT, MessageId);
    ConPuts(StdErr, L"\n");
}

static
VOID
PrintSyntaxToStdErr(VOID)
{
    ConPuts(StdErr, L"\n");
    ConMsgPuts(StdErr, FORMAT_MESSAGE_FROM_HMODULE, hModuleNetMsg, 4381, LANG_USER_DEFAULT);
    ConPuts(StdErr, L"\n");
    ConMsgPuts(StdErr, FORMAT_MESSAGE_FROM_HMODULE, GetModuleHandleW(NULL), MSG_ACCOUNTS_SYNTAX, LANG_USER_DEFAULT);
    ConPuts(StdErr, L"\n");
}

/* A bad value: 3952 naming the option and its HELPMSG hint on stderr, exit code 2 (Windows 11) */
static
INT
InvalidValue(
    PCWSTR Option)
{
    ConMsgPrintf(StdErr, FORMAT_MESSAGE_FROM_HMODULE, hModuleNetMsg, 3952, LANG_USER_DEFAULT, Option);
    ConPuts(StdErr, L"\n");
    PrintHelpHint(L"3952");
    return 2;
}

/* An option given without the value it needs: 3505, the syntax and the hint, exit code 1 */
static
INT
MissingValue(VOID)
{
    ConMsgPuts(StdErr, FORMAT_MESSAGE_FROM_HMODULE, hModuleNetMsg, 3505, LANG_USER_DEFAULT);
    PrintSyntaxToStdErr();
    PrintHelpHint(L"3505");
    return 1;
}

/* An option net accounts does not know: 3506 with the option in capitals, the syntax and the hint, exit code 1 */
static
INT
UnknownOption(
    PCWSTR Arg)
{
    WCHAR Upper[64];

    StringCchCopyW(Upper, ARRAYSIZE(Upper), Arg);
    _wcsupr(Upper);
    ConMsgPrintf(StdErr, FORMAT_MESSAGE_FROM_HMODULE, hModuleNetMsg, 3506, LANG_USER_DEFAULT, Upper);
    PrintSyntaxToStdErr();
    PrintHelpHint(L"3506");
    return 1;
}

/* The outcome as Windows prints it: 3500 on stdout; a net error with its hint, or "System error N has occurred."
   and the system text, on stderr with exit code 2 */
static
INT
ReportStatus(
    NET_API_STATUS Status)
{
    WCHAR Number[16];

    if (Status == NERR_Success)
    {
        PrintMessageString(TranslateAppMessage(NERR_Success));
        ConPuts(StdOut, L"\n");
        return 0;
    }

    StringCchPrintfW(Number, ARRAYSIZE(Number), L"%lu", Status);
    if (Status >= MIN_LANMAN_MESSAGE_ID && Status <= MAX_LANMAN_MESSAGE_ID)
    {
        ConMsgPuts(StdErr, FORMAT_MESSAGE_FROM_HMODULE, hModuleNetMsg, Status, LANG_USER_DEFAULT);
        ConPuts(StdErr, L"\n");
        PrintHelpHint(Number);
    }
    else
    {
        ConMsgPrintf(StdErr, FORMAT_MESSAGE_FROM_HMODULE, hModuleNetMsg, 3502, LANG_USER_DEFAULT, Number);
        ConPuts(StdErr, L"\n");
        ConMsgPuts(StdErr, FORMAT_MESSAGE_FROM_SYSTEM, NULL, Status, LANG_USER_DEFAULT);
        ConPuts(StdErr, L"\n");
    }
    return 2;
}


INT
cmdAccounts(
    INT argc,
    WCHAR **argv)
{
    PUSER_MODALS_INFO_0 Info0 = NULL;
    PUSER_MODALS_INFO_1 Info1 = NULL;
    PUSER_MODALS_INFO_3 Info3 = NULL;
    NT_PRODUCT_TYPE ProductType = NtProductWinNt;
    LPWSTR p;
    DWORD ParamErr;
    ULONG value;
    INT i;
    BOOL Modified = FALSE;
    BOOL LockoutModified = FALSE;
#if 0
    BOOL Domain = FALSE;
#endif
    const DWORD nPaddedLength = 58;
    NET_API_STATUS Status;
    INT result = 0;

    for (i = 2; i < argc; i++)
    {
        if (_wcsicmp(argv[i], L"help") == 0)
        {
            /* Print short syntax help */
            PrintMessageString(4381);
            ConPuts(StdOut, L"\n");
            PrintNetMessage(MSG_ACCOUNTS_SYNTAX);
            return 0;
        }

        if (_wcsicmp(argv[i], L"/help") == 0)
        {
            /* Print full help text*/
            PrintMessageString(4381);
            ConPuts(StdOut, L"\n");
            PrintNetMessage(MSG_ACCOUNTS_SYNTAX);
            PrintNetMessage(MSG_ACCOUNTS_HELP);
            return 0;
        }

        if (_wcsicmp(argv[i], L"/domain") == 0)
        {
            ConPuts(StdErr, L"The /DOMAIN option is not supported yet.\n");
#if 0
            Domain = TRUE;
#endif
        }
    }

    Status = NetUserModalsGet(NULL, 0, (LPBYTE*)&Info0);
    if (Status != NERR_Success)
        goto done;

    Status = NetUserModalsGet(NULL, 3, (LPBYTE*)&Info3);
    if (Status != NERR_Success)
        goto done;

    for (i = 2; i < argc; i++)
    {
        if (argv[i][0] != L'/')
            continue;

        /* Every option below takes a value; given bare, Windows answers 3505 */
        if (IsOption(argv[i], L"/forcelogoff") || IsOption(argv[i], L"/minpwlen") ||
            IsOption(argv[i], L"/maxpwage") || IsOption(argv[i], L"/minpwage") ||
            IsOption(argv[i], L"/uniquepw") || IsOption(argv[i], L"/lockoutthreshold") ||
            IsOption(argv[i], L"/lockoutduration") || IsOption(argv[i], L"/lockoutwindow"))
        {
            result = MissingValue();
            goto done;
        }

        if (_wcsnicmp(argv[i], L"/forcelogoff:", 13) == 0)
        {
            p = &argv[i][13];
            if (_wcsicmp(p, L"no") == 0)
            {
                Info0->usrmod0_force_logoff = TIMEQ_FOREVER;
            }
            else
            {
                if (!ParseCount(p, MAXULONG / 60, &value))
                {
                    result = InvalidValue(L"/FORCELOGOFF");
                    goto done;
                }

                Info0->usrmod0_force_logoff = value * 60;
            }
            Modified = TRUE;
        }
        else if (_wcsnicmp(argv[i], L"/minpwlen:", 10) == 0)
        {
            if (!ParseCount(&argv[i][10], MAXULONG, &value))
            {
                result = InvalidValue(L"/MINPWLEN");
                goto done;
            }

            Info0->usrmod0_min_passwd_len = value;
            Modified = TRUE;
        }
        else if (_wcsnicmp(argv[i], L"/maxpwage:", 10) == 0)
        {
            p = &argv[i][10];
            if (_wcsicmp(p, L"unlimited") == 0)
            {
                Info0->usrmod0_max_passwd_age = ULONG_MAX;
            }
            else
            {
                if (!ParseCount(p, 999, &value))
                {
                    result = InvalidValue(L"/MAXPWAGE");
                    goto done;
                }

                Info0->usrmod0_max_passwd_age = value * 86400;
            }
            Modified = TRUE;
        }
        else if (_wcsnicmp(argv[i], L"/minpwage:", 10) == 0)
        {
            if (!ParseCount(&argv[i][10], 999, &value))
            {
                result = InvalidValue(L"/MINPWAGE");
                goto done;
            }

            Info0->usrmod0_min_passwd_age = value * 86400;
            Modified = TRUE;
        }
        else if (_wcsnicmp(argv[i], L"/uniquepw:", 10) == 0)
        {
            if (!ParseCount(&argv[i][10], 24, &value))
            {
                result = InvalidValue(L"/UNIQUEPW");
                goto done;
            }

            Info0->usrmod0_password_hist_len = value;
            Modified = TRUE;
        }
        else if (_wcsnicmp(argv[i], L"/lockoutthreshold:", 18) == 0)
        {
            /* the SAM field is 16 bits wide; 0 never locks */
            if (!ParseCount(&argv[i][18], 0xFFFF, &value))
            {
                result = InvalidValue(L"/LOCKOUTTHRESHOLD");
                goto done;
            }

            Info3->usrmod3_lockout_threshold = value;
            LockoutModified = TRUE;
        }
        else if (_wcsnicmp(argv[i], L"/lockoutduration:", 17) == 0)
        {
            if (!ParseCount(&argv[i][17], MAXULONG / 60, &value))
            {
                result = InvalidValue(L"/LOCKOUTDURATION");
                goto done;
            }

            Info3->usrmod3_lockout_duration = value * 60;
            LockoutModified = TRUE;
        }
        else if (_wcsnicmp(argv[i], L"/lockoutwindow:", 15) == 0)
        {
            if (!ParseCount(&argv[i][15], MAXULONG / 60, &value))
            {
                result = InvalidValue(L"/LOCKOUTWINDOW");
                goto done;
            }

            Info3->usrmod3_lockout_observation_window = value * 60;
            LockoutModified = TRUE;
        }
        else if (_wcsicmp(argv[i], L"/domain") != 0)
        {
            result = UnknownOption(argv[i]);
            goto done;
        }
    }

    if (Modified || LockoutModified)
    {
        if (Modified)
        {
            Status = NetUserModalsSet(NULL, 0, (LPBYTE)Info0, &ParamErr);
            if (Status != NERR_Success)
                goto done;
        }

        if (LockoutModified)
        {
            Status = NetUserModalsSet(NULL, 3, (LPBYTE)Info3, &ParamErr);
            if (Status != NERR_Success)
                goto done;
        }
    }
    else
    {
        Status = NetUserModalsGet(NULL, 1, (LPBYTE*)&Info1);
        if (Status != NERR_Success)
            goto done;

        RtlGetNtProductType(&ProductType);

        PrintPaddedMessageString(4570, nPaddedLength);
        if (Info0->usrmod0_force_logoff == TIMEQ_FOREVER)
            PrintMessageString(4305);
        else
            ConPrintf(StdOut, L"%lu", Info0->usrmod0_force_logoff);
        ConPuts(StdOut, L"\n");

        PrintPaddedMessageString(4572, nPaddedLength);
        ConPrintf(StdOut, L"%lu\n", Info0->usrmod0_min_passwd_age / 86400);

        PrintPaddedMessageString(4573, nPaddedLength);
        ConPrintf(StdOut, L"%lu\n", Info0->usrmod0_max_passwd_age / 86400);

        PrintPaddedMessageString(4574, nPaddedLength);
        ConPrintf(StdOut, L"%lu\n", Info0->usrmod0_min_passwd_len);

        PrintPaddedMessageString(4575, nPaddedLength);
        if (Info0->usrmod0_password_hist_len == 0)
            PrintMessageString(4303);
        else
            ConPrintf(StdOut, L"%lu", Info0->usrmod0_password_hist_len);
        ConPuts(StdOut, L"\n");

        PrintPaddedMessageString(4578, nPaddedLength);
        if (Info3->usrmod3_lockout_threshold == 0)
            PrintMessageString(4305);
        else
            ConPrintf(StdOut, L"%lu", Info3->usrmod3_lockout_threshold);
        ConPuts(StdOut, L"\n");

        PrintPaddedMessageString(4579, nPaddedLength);
        ConPrintf(StdOut, L"%lu\n", Info3->usrmod3_lockout_duration / 60);

        PrintPaddedMessageString(4580, nPaddedLength);
        ConPrintf(StdOut, L"%lu\n", Info3->usrmod3_lockout_observation_window / 60);

        PrintPaddedMessageString(4576, nPaddedLength);
        if (Info1->usrmod1_role == UAS_ROLE_PRIMARY)
        {
            if (ProductType == NtProductLanManNt)
            {
                PrintMessageString(5070);
            }
            else if (ProductType == NtProductServer)
            {
                PrintMessageString(5073);
            }
            else
            {
                PrintMessageString(5072);
            }
        }
        else
        {
            PrintMessageString(5071);
        }
        ConPuts(StdOut, L"\n");
    }

done:
    /* A refused query or set (5 when not elevated) is reported as Windows does instead of exiting quietly */
    if (result == 0)
        result = ReportStatus(Status);

    if (Info3 != NULL)
        NetApiBufferFree(Info3);

    if (Info1 != NULL)
        NetApiBufferFree(Info1);

    if (Info0 != NULL)
        NetApiBufferFree(Info0);

    return result;
}

/* EOF */
