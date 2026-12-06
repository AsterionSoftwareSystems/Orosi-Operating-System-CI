/*
 * Copyright 2023 Akihiro Sagawa
 *
 * This library is free software; you can redistribute it and/or
 * modify it under the terms of the GNU Lesser General Public
 * License as published by the Free Software Foundation; either
 * version 2.1 of the License, or (at your option) any later version.
 *
 * This library is distributed in the hope that it will be useful,
 * but WITHOUT ANY WARRANTY; without even the implied warranty of
 * MERCHANTABILITY or FITNESS FOR A PARTICULAR PURPOSE.  See the GNU
 * Lesser General Public License for more details.
 *
 * You should have received a copy of the GNU Lesser General Public
 * License along with this library; if not, write to the Free Software
 * Foundation, Inc., 51 Franklin St, Fifth Floor, Boston, MA 02110-1301, USA
 */

#include <windows.h>
#include "wine/test.h"

#define MAX_BUFFER 65536

static char stdout_buffer[MAX_BUFFER], stderr_buffer[MAX_BUFFER];
static DWORD stdout_size, stderr_size;
static char work_dir[MAX_PATH];

typedef BOOL (*find_line_callback)(const char* line, void *data);

static void read_all_from_handle(HANDLE handle, char *buffer, DWORD *size)
{
    char bytes[4096];
    DWORD bytes_read;

    memset(buffer, 0, MAX_BUFFER);
    *size = 0;
    for (;;)
    {
        BOOL success = ReadFile(handle, bytes, sizeof(bytes), &bytes_read, NULL);
        if (!success || !bytes_read)
            break;
        if (*size + bytes_read > MAX_BUFFER)
        {
            ok(FALSE, "Insufficient buffer.\n");
            break;
        }
        memcpy(buffer + *size, bytes, bytes_read);
        *size += bytes_read;
    }
}

#define run_dir(a, b) _run_cmd(__FILE__, __LINE__, "dir", a, b)
#define run_type(a, b) _run_cmd(__FILE__, __LINE__, "type", a, b)
static void _run_cmd(const char *file, int line, const char *builtin, const char *commandline, int exitcode_expected)
{
    HANDLE child_stdout_write, child_stderr_write, parent_stdout_read, parent_stderr_read;
    SECURITY_ATTRIBUTES security_attributes = {0};
    PROCESS_INFORMATION process_info = {0};
    STARTUPINFOA startup_info = {0};
    DWORD exitcode;
    char cmd[256];

    security_attributes.nLength = sizeof(SECURITY_ATTRIBUTES);
    security_attributes.bInheritHandle = TRUE;

    CreatePipe(&parent_stdout_read, &child_stdout_write, &security_attributes, 0);
    CreatePipe(&parent_stderr_read, &child_stderr_write, &security_attributes, 0);
    SetHandleInformation(parent_stdout_read, HANDLE_FLAG_INHERIT, 0);
    SetHandleInformation(parent_stderr_read, HANDLE_FLAG_INHERIT, 0);

    startup_info.cb = sizeof(STARTUPINFOA);
    startup_info.hStdOutput = child_stdout_write;
    startup_info.hStdError = child_stderr_write;
    startup_info.dwFlags |= STARTF_USESTDHANDLES;

    sprintf(cmd, "cmd.exe /d /c %s %s", builtin, commandline);
    CreateProcessA(NULL, cmd, NULL, NULL, TRUE, 0, NULL, NULL, &startup_info, &process_info);
    CloseHandle(child_stdout_write);
    CloseHandle(child_stderr_write);

    read_all_from_handle(parent_stdout_read, stdout_buffer, &stdout_size);
    read_all_from_handle(parent_stderr_read, stderr_buffer, &stderr_size);
    CloseHandle(parent_stdout_read);
    CloseHandle(parent_stderr_read);

    WaitForSingleObject(process_info.hProcess, INFINITE);
    GetExitCodeProcess(process_info.hProcess, &exitcode);
    CloseHandle(process_info.hProcess);
    CloseHandle(process_info.hThread);
    ok_(file, line)(exitcode == exitcode_expected, "expected exitcode %d, got %ld\n",
                    exitcode_expected, exitcode);
}

static BOOL find_line(const char* buf, find_line_callback callback, void *data)
{
    BOOL found = FALSE;
    const char* p = buf;
    char *line = NULL;
    size_t size = 0;

    while (*p)
    {
        size_t len;
        const char* eol = strpbrk(p, "\r\n");
        len = eol ? (eol - p) : strlen(p);
        if (len + 1 > size)
        {
            char *ptr = realloc(line, len + 1);
            if (!ptr) break;
            line = ptr;
            size = len + 1;
        }
        memcpy(line, p, len);
        line[len] = '\0';
        found = callback(line, data);
        if (found) break;
        if (*eol == '\r' && *(eol+1) == '\n') eol++;
        p = eol + 1;
    }
    free(line);
    return found;
}

static void test_basic(void)
{
    /* no options */
    run_dir("", 0);
    ok(stdout_size > 0, "unexpected stdout buffer size %ld.\n", stdout_size);
    ok(stderr_size == 0, "unexpected stderr buffer size %ld.\n", stderr_size);

    /* if file doesn't exist, cmd.exe prints an error message to stderr. */
    run_dir("nonexistent", 1);
    ok(stdout_size > 0, "unexpected stdout buffer size %ld.\n", stdout_size);
    ok(stderr_size > 0, "unexpected stderr buffer size %ld.\n", stderr_size);
    if (PRIMARYLANGID(GetUserDefaultUILanguage()) == LANG_ENGLISH)
    {
        /* Win11 prints its own short text, not the ERROR_FILE_NOT_FOUND system message. */
        stderr_buffer[strcspn(stderr_buffer, "\r\n")] = '\0';
        ok(!strcmp(stderr_buffer, "File Not Found"), "got %s\n", wine_dbgstr_a(stderr_buffer));
    }

    /* unknown option produces an error message to stderr. */
    run_dir("/*", 1);
    ok(stdout_size == 0, "unexpected stdout buffer size %ld.\n", stdout_size);
    ok(stderr_size > 0, "unexpected stderr buffer size %ld.\n", stderr_size);

    /* errorlevel for usage is 0. But, cmd.exe's exit code is 1. */
    run_dir("/?", 1);
    ok(stdout_size > 0, "unexpected stdout buffer size %ld.\n", stdout_size);
    ok(stderr_size == 0, "unexpected stderr buffer size %ld.\n", stderr_size);
}

struct timestamp_param {
    SYSTEMTIME st;
    const char* filename;
};

static BOOL match_timestamp(const char* line, void *data)
{
    const struct timestamp_param *param = (const struct timestamp_param *)data;
    char pattern[MAX_BUFFER], *ptr;

    if ((ptr = strstr(line, "      0 ")) && strstr(ptr, param->filename)) {
        char format[60];

        while (*ptr == ' ') *ptr-- = '\0';

        GetLocaleInfoA(LOCALE_USER_DEFAULT, LOCALE_SSHORTDATE, format, sizeof(format));
        if ((ptr = strstr(format, "d")) && strncmp(ptr, "ddd", 3) &&
                (!strncmp(ptr, "dd", 2) || !strncmp(ptr, "d", 1)))
        {
            sprintf(pattern, "%02hd", param->st.wDay);
            ok(!!strstr(line, pattern), "expected day %s, got %s\n", pattern, wine_dbgstr_a(line));
        }
        else
            skip("date format %s doesn't represent day of the month as digits\n", wine_dbgstr_a(format));

        if ((ptr = strstr(format, "M")) && strncmp(ptr, "MMM", 3) &&
                (!strncmp(ptr, "MM", 2) || !strncmp(ptr, "M", 1)))
        {
            sprintf(pattern, "%02hd", param->st.wMonth);
            ok(!!strstr(line, pattern), "expected month %s, got %s\n", pattern, wine_dbgstr_a(line));
        }
        else
            skip("date format %s doesn't represent month as digits\n", wine_dbgstr_a(format));

        GetLocaleInfoA(LOCALE_USER_DEFAULT, LOCALE_STIMEFORMAT, format, sizeof(format));
        if (strstr(format, "h") || strstr(format, "H"))
        {
            sprintf(pattern, "%02hd", param->st.wHour);
            ok(!!strstr(line, pattern), "expected hour %s, got %s\n", pattern, wine_dbgstr_a(line));
        }
        else
            skip("time format %s doesn't represent hour as digits\n", wine_dbgstr_a(format));

        if (strstr(format, "m"))
        {
            sprintf(pattern, "%02hd", param->st.wMinute);
            ok(!!strstr(line, pattern), "expected minute %s, got %s\n", pattern, wine_dbgstr_a(line));
        }
        else
            skip("time format %s doesn't represent minute as digits\n", wine_dbgstr_a(format));

        return TRUE;
    }
    return FALSE;
}

static void test_timestamp(void)
{
    static const char* filename = "test.dir";
    FILETIME local, ft;
    SYSTEMTIME st = {
        /* Use single digits for leading zeros except the year */
        .wYear = 2009, .wMonth = 1, .wDay = 3, .wHour = 5, .wMinute = 7,
    };
    struct timestamp_param param = {
        .filename = filename,
    };
    HANDLE file;
    BOOL ret;

    file = CreateFileA(filename, GENERIC_WRITE, 0, NULL, CREATE_NEW, FILE_ATTRIBUTE_NORMAL, NULL);
    ok(file != INVALID_HANDLE_VALUE, "Can't create file, err %lu\n", GetLastError());

    SystemTimeToFileTime(&st, &local);
    LocalFileTimeToFileTime(&local, &ft);
    SetFileTime(file, NULL, NULL, &ft);
    FileTimeToLocalFileTime(&ft, &local);
    FileTimeToSystemTime(&local, &param.st);

    CloseHandle(file);

    run_dir(filename, 0);
    stdout_buffer[stdout_size] = '\0';
    ret = find_line(stdout_buffer, match_timestamp, &param);
    ok(ret, "file name is not found in the output\n");

    ret = DeleteFileA(filename);
    ok(ret, "Can't delete file, err %lu\n", GetLastError());
}

static void test_find_error(void)
{
    static const char* filename = "test.err";
    char message[512], notfound[512], *eol;
    WIN32_FIND_DATAA fd;
    HANDLE file;
    DWORD error;
    BOOL ret;

    file = CreateFileA(filename, GENERIC_WRITE, 0, NULL, CREATE_NEW, FILE_ATTRIBUTE_NORMAL, NULL);
    ok(file != INVALID_HANDLE_VALUE, "Can't create file, err %lu\n", GetLastError());
    CloseHandle(file);

    /* A file name used as a directory: the error comes from the file system. */
    SetLastError(0xdeadbeef);
    file = FindFirstFileA("test.err\\", &fd);
    error = GetLastError();
    ok(file == INVALID_HANDLE_VALUE, "FindFirstFileA succeeded\n");
    if (file != INVALID_HANDLE_VALUE)
        FindClose(file);

    if (error == ERROR_FILE_NOT_FOUND || error == ERROR_PATH_NOT_FOUND ||
        !FormatMessageA(FORMAT_MESSAGE_FROM_SYSTEM, NULL, error, 0, message, sizeof(message), NULL) ||
        !FormatMessageA(FORMAT_MESSAGE_FROM_SYSTEM, NULL, ERROR_FILE_NOT_FOUND, 0, notfound, sizeof(notfound), NULL))
    {
        skip("file system reports error %lu for a file used as a directory\n", error);
    }
    else
    {
        if ((eol = strpbrk(message, "\r\n"))) *eol = '\0';
        if ((eol = strpbrk(notfound, "\r\n"))) *eol = '\0';

        run_dir("test.err\\", 1);
        stderr_buffer[stderr_size] = '\0';
        ok(!!strstr(stderr_buffer, message), "expected %s for error %lu, got %s\n",
           wine_dbgstr_a(message), error, wine_dbgstr_a(stderr_buffer));
        ok(!strstr(stderr_buffer, notfound), "got not-found message %s\n", wine_dbgstr_a(stderr_buffer));
    }

    ret = DeleteFileA(filename);
    ok(ret, "Can't delete file, err %lu\n", GetLastError());
}

static BOOL match_dot_entry(const char* line, void *data)
{
    const char *name = data;
    size_t len = strlen(line), name_len = strlen(name);

    return len > name_len && line[len - name_len - 1] == ' ' && !strcmp(line + len - name_len, name);
}

static void test_dotdot_attributes(void)
{
    char volume[MAX_PATH], fsname[16];
    BOOL ret;

    if (!GetVolumePathNameA(work_dir, volume, sizeof(volume)) ||
        !GetVolumeInformationA(volume, NULL, 0, NULL, NULL, NULL, fsname, sizeof(fsname)) ||
        strcmp(fsname, "NTFS"))
    {
        skip("\"..\" attributes are only checked on NTFS\n");
        return;
    }

    ret = CreateDirectoryA("dd_parent", NULL);
    ok(ret, "Can't create directory, err %lu\n", GetLastError());
    ret = CreateDirectoryA("dd_parent\\child", NULL);
    ok(ret, "Can't create directory, err %lu\n", GetLastError());
    ret = SetFileAttributesA("dd_parent", FILE_ATTRIBUTE_HIDDEN);
    ok(ret, "Can't hide directory, err %lu\n", GetLastError());

    /* ".." carries the hidden parent's attributes, like ".." of a root child on C: */
    run_dir("dd_parent\\child", 0);
    ok(find_line(stdout_buffer, match_dot_entry, (void *)"."), "\".\" missing: %s\n", stdout_buffer);
    ok(!find_line(stdout_buffer, match_dot_entry, (void *)".."), "\"..\" listed: %s\n", stdout_buffer);

    run_dir("/a dd_parent\\child", 0);
    ok(find_line(stdout_buffer, match_dot_entry, (void *)"."), "\".\" missing: %s\n", stdout_buffer);
    ok(find_line(stdout_buffer, match_dot_entry, (void *)".."), "\"..\" missing: %s\n", stdout_buffer);

    run_dir("/a:h dd_parent\\child", 0);
    ok(!find_line(stdout_buffer, match_dot_entry, (void *)"."), "\".\" listed: %s\n", stdout_buffer);
    ok(find_line(stdout_buffer, match_dot_entry, (void *)".."), "\"..\" missing: %s\n", stdout_buffer);

    SetFileAttributesA("dd_parent", FILE_ATTRIBUTE_NORMAL);
    ret = RemoveDirectoryA("dd_parent\\child");
    ok(ret, "Can't remove directory, err %lu\n", GetLastError());
    ret = RemoveDirectoryA("dd_parent");
    ok(ret, "Can't remove directory, err %lu\n", GetLastError());
}

static void test_type_errors(void)
{
    static const char data[] = "type test\r\n";
    const DWORD size = sizeof(data) - 1;
    char buffer[16];
    HANDLE file, reader;
    DWORD done;
    BOOL ret;

    /* a pattern that matches nothing fails like a missing file */
    run_type("nosuch*.zzz", 1);
    ok(stderr_size > 0, "no error message\n");
    run_type("nosuch.zzz", 1);

    file = CreateFileA("type.txt", GENERIC_READ | GENERIC_WRITE, FILE_SHARE_READ | FILE_SHARE_WRITE,
                       NULL, CREATE_ALWAYS, FILE_ATTRIBUTE_NORMAL, NULL);
    ok(file != INVALID_HANDLE_VALUE, "Can't create file, err %lu\n", GetLastError());
    if (file == INVALID_HANDLE_VALUE)
        return;
    ret = WriteFile(file, data, size, &done, NULL);
    ok(ret && done == size, "Can't write file, err %lu\n", GetLastError());

    run_type("type.txt", 0);
    ok(stdout_size == size && !memcmp(stdout_buffer, data, size), "got %s\n", wine_dbgstr_an(stdout_buffer, stdout_size));
    ok(stderr_size == 0, "got error %s\n", wine_dbgstr_an(stderr_buffer, stderr_size));

    /* An exclusive byte-range lock makes the read fail after the open succeeded.
     * Windows 26100 prints the error and leaves errorlevel at 0. */
    ret = LockFile(file, 0, 0, size, 0);
    ok(ret, "Can't lock file, err %lu\n", GetLastError());
    reader = CreateFileA("type.txt", GENERIC_READ, FILE_SHARE_READ | FILE_SHARE_WRITE, NULL, OPEN_EXISTING,
                         FILE_ATTRIBUTE_NORMAL, NULL);
    ok(reader != INVALID_HANDLE_VALUE, "Can't open file, err %lu\n", GetLastError());
    ret = ReadFile(reader, buffer, sizeof(buffer), &done, NULL);
    CloseHandle(reader);
    if (ret)
    {
        skip("byte-range locks are not enforced on this volume\n");
    }
    else
    {
        run_type("type.txt", 0);
        ok(stdout_size == 0, "got %s\n", wine_dbgstr_an(stdout_buffer, stdout_size));
        ok(stderr_size > 0, "the read failure was not reported\n");
    }
    UnlockFile(file, 0, 0, size, 0);

    CloseHandle(file);
    ret = DeleteFileA("type.txt");
    ok(ret, "Can't delete file, err %lu\n", GetLastError());
}

static void test_redirect_codepage(void)
{
    static const char utf8[] = "\xc3\xb1" "and" "\xc3\xba" ".cp\r\n";
    static const char cp1252[] = "\xf1" "and" "\xfa" ".cp\r\n";
    UINT old_cp = GetConsoleOutputCP();
    HANDLE file;

    if (!old_cp || !SetConsoleOutputCP(CP_UTF8))
    {
        skip("no console, or the console code page cannot be changed\n");
        return;
    }

    file = CreateFileW(L"\x00f1" L"and" L"\x00fa.cp", GENERIC_WRITE, 0, NULL, CREATE_ALWAYS, FILE_ATTRIBUTE_NORMAL, NULL);
    ok(file != INVALID_HANDLE_VALUE, "Can't create file, err %lu\n", GetLastError());
    CloseHandle(file);

    /* redirected output is encoded in the console output code page, not the OEM one */
    run_dir("/b *.cp", 0);
    ok(stdout_size == sizeof(utf8) - 1 && !memcmp(stdout_buffer, utf8, stdout_size),
       "65001: got %s\n", wine_dbgstr_an(stdout_buffer, stdout_size));

    if (SetConsoleOutputCP(1252))
    {
        run_dir("/b *.cp", 0);
        ok(stdout_size == sizeof(cp1252) - 1 && !memcmp(stdout_buffer, cp1252, stdout_size),
           "1252: got %s\n", wine_dbgstr_an(stdout_buffer, stdout_size));
    }
    else
        skip("code page 1252 is not available\n");

    SetConsoleOutputCP(old_cp);
    ok(DeleteFileW(L"\x00f1" L"and" L"\x00fa.cp"), "Can't delete file, err %lu\n", GetLastError());
}

START_TEST(directory)
{
    WCHAR curdir[MAX_PATH];
    BOOL ret;

    GetCurrentDirectoryW(ARRAY_SIZE(curdir), curdir);
    GetTempPathA(ARRAY_SIZE(work_dir), work_dir);
    lstrcatA(work_dir, "winetest.dir");
    ret = CreateDirectoryA(work_dir, NULL);
    ok(ret, "Failed to create %s\n", work_dir);
    ret = SetCurrentDirectoryA(work_dir);
    ok(ret, "Failed to set the working directory\n");

    test_basic();
    test_timestamp();
    test_find_error();
    test_dotdot_attributes();
    test_type_errors();
    test_redirect_codepage();

    ret = SetCurrentDirectoryW(curdir);
    ok(ret, "Failed to restore the current directory\n");
    ret = RemoveDirectoryA(work_dir);
    ok(ret, "Failed to remove the working directory\n");
}
