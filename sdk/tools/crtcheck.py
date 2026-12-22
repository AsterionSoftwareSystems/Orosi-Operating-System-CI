#!/usr/bin/env python3
#
# PROJECT:     LiberNT Build Tools
# LICENSE:     GPL-3.0-or-later (https://spdx.org/licenses/GPL-3.0-or-later)
# PURPOSE:     Fail a module whose FILE*/stdio imports come from more than one C runtime DLL
# COPYRIGHT:   Copyright 2026 Leeway Open Software
#
# A FILE opened by one CRT and positioned by another never comes back (the stream lock belongs
# to the other instance), so a module takes its stdio from exactly one of msvcrt.dll and
# ucrtbase.dll. Both the import directory and the delay-load import directory count.
# --known-mixed marks a module still on OROSI_MIXED_CRT_MODULES in sdk/cmake/CMakeMacros.cmake:
# it is reported, not failed, until it links a single CRT.

import re
import struct
import sys

CRT_DLL = re.compile(r"^(msvcrt|ucrtbase|msvcr\d+|crtdll|api-ms-win-crt-stdio-l1-1-0)\.dll$", re.I)

# Functions that take or return a FILE, the standard stream accessors, and the stream locks.
STDIO = re.compile(r"""^(
    _?w?f(open|open_s|sopen|dopen|reopen|reopen_s|close|closeall|flush|lush_nolock|
          read|read_s|read_nolock|read_nolock_s|write|write_nolock|
          seek|seeki64|seeki64_nolock|tell|telli64|telli64_nolock|getpos|setpos|eof|error|ileno|
          getc|getc_nolock|putc|putc_nolock|gets|puts|getwc|getwc_nolock|putwc|putwc_nolock|getws|putws|
          getchar|putchar|getwchar|putwchar|
          printf|printf_s|printf_l|printf_s_l|printf_p|printf_p_l|
          wprintf|wprintf_s|wprintf_l|wprintf_s_l|wprintf_p|wprintf_p_l|
          scanf|scanf_s|scanf_l|scanf_s_l|wscanf|wscanf_s|wscanf_l|wscanf_s_l)|
    _?v?f?(printf|wprintf|scanf|wscanf)(_s|_l|_s_l|_p|_p_l)?|
    __stdio_common_vf(printf|wprintf|printf_s|wprintf_s|printf_p|wprintf_p|scanf|wscanf)|
    __acrt_iob_func|__iob_func|_iob|__p__iob|_lock_file|_unlock_file|_get_stream_buffer_pointers|
    setbuf|setvbuf|ungetc|ungetwc|_ungetc_nolock|_ungetwc_nolock|
    getc|getwc|putc|putwc|getchar|getwchar|putchar|putwchar|gets|gets_s|puts|_putws|_getws|_getws_s|
    _getc_nolock|_getwc_nolock|_putc_nolock|_putwc_nolock|
    _getchar_nolock|_getwchar_nolock|_putchar_nolock|_putwchar_nolock|
    clearerr|clearerr_s|rewind|tmpfile|tmpfile_s|_popen|_wpopen|_pclose|_rmtmp|_flushall|
    _filbuf|_flsbuf|_filwbuf|_flswbuf|_setmaxstdio|_getmaxstdio|
    perror|_wperror|_fgetchar|_fputchar|_fgetwchar|_fputwchar|_fcloseall|_fdopen|_wfdopen|_fsopen|_wfsopen
)$""", re.X)

IMAGE_DIRECTORY_ENTRY_IMPORT = 1
IMAGE_DIRECTORY_ENTRY_DELAY_IMPORT = 13


class Image:
    def __init__(self, path):
        self.data = data = open(path, "rb").read()
        if data[:2] != b"MZ":
            raise ValueError("no MZ header")
        pe = struct.unpack_from("<I", data, 0x3C)[0]
        if data[pe:pe + 4] != b"PE\0\0":
            raise ValueError("no PE header")
        section_count = struct.unpack_from("<H", data, pe + 6)[0]
        optional_size = struct.unpack_from("<H", data, pe + 20)[0]
        optional = pe + 24
        self.plus = struct.unpack_from("<H", data, optional)[0] == 0x20B
        if self.plus:
            self.image_base = struct.unpack_from("<Q", data, optional + 24)[0]
        else:
            self.image_base = struct.unpack_from("<I", data, optional + 28)[0]
        self.directories = optional + (112 if self.plus else 96)
        self.sections = []
        for index in range(section_count):
            header = optional + optional_size + index * 40
            virtual_size, virtual_address, raw_size, raw_pointer = struct.unpack_from("<IIII", data, header + 8)
            self.sections.append((virtual_address, virtual_size, raw_pointer, raw_size))

    def directory(self, index):
        return struct.unpack_from("<I", self.data, self.directories + index * 8)[0]

    def offset(self, rva):
        for virtual_address, virtual_size, raw_pointer, raw_size in self.sections:
            if virtual_address <= rva < virtual_address + max(virtual_size, raw_size):
                return rva - virtual_address + raw_pointer
        raise ValueError("RVA %#x is in no section" % rva)

    def string(self, rva):
        offset = self.offset(rva)
        return self.data[offset:self.data.index(b"\0", offset)].decode("ascii", "replace")

    def thunks(self, dll, name_table_rva):
        """Yield (dll, symbol) for every named entry of an import name table."""
        thunk = self.offset(name_table_rva)
        step, fmt, ordinal_bit = (8, "<Q", 1 << 63) if self.plus else (4, "<I", 1 << 31)
        while True:
            value = struct.unpack_from(fmt, self.data, thunk)[0]
            if not value:
                break
            if not value & ordinal_bit:
                yield dll, self.string((value & 0x7FFFFFFF) + 2)
            thunk += step

    def imports(self):
        descriptor_rva = self.directory(IMAGE_DIRECTORY_ENTRY_IMPORT)
        if not descriptor_rva:
            return
        descriptor = self.offset(descriptor_rva)
        while True:
            original_thunks, _, _, name_rva, thunks = struct.unpack_from("<IIIII", self.data, descriptor)
            if not name_rva:
                break
            yield from self.thunks(self.string(name_rva), original_thunks or thunks)
            descriptor += 20

    def delay_imports(self):
        """The delay-load descriptors (ImgDelayDescr): the DLL is bound on first call, the names
        are a regular import name table. Attribute bit 0 clear means the old VA-based layout."""
        descriptor_rva = self.directory(IMAGE_DIRECTORY_ENTRY_DELAY_IMPORT)
        if not descriptor_rva:
            return
        descriptor = self.offset(descriptor_rva)
        while True:
            attributes, name, _, _, name_table, _, _, _ = struct.unpack_from("<IIIIIIII", self.data, descriptor)
            if not name:
                break
            if not attributes & 1:
                name -= self.image_base
                name_table -= self.image_base
            yield from self.thunks(self.string(name), name_table)
            descriptor += 32


def main(argv):
    known_mixed = "--known-mixed" in argv
    paths = [arg for arg in argv if not arg.startswith("--")]
    if len(paths) != 1:
        print("usage: crtcheck.py [--known-mixed] <image>", file=sys.stderr)
        return 2
    path = paths[0]
    try:
        image = Image(path)
        per_dll = {}
        for dll, symbol in list(image.imports()) + list(image.delay_imports()):
            if CRT_DLL.match(dll) and STDIO.match(symbol):
                per_dll.setdefault(dll.lower(), []).append(symbol)
    except (OSError, ValueError, struct.error) as error:
        print("crtcheck: %s: cannot read the import table: %s" % (path, error), file=sys.stderr)
        return 2
    if len(per_dll) < 2:
        if known_mixed:
            print("crtcheck: %s takes its stdio from one CRT now; drop it from OROSI_MIXED_CRT_MODULES" % path)
        return 0
    if known_mixed:
        return 0
    print("crtcheck: %s: FILE*/stdio imported from %d C runtimes; a module links one of them"
          % (path, len(per_dll)), file=sys.stderr)
    for dll, symbols in sorted(per_dll.items()):
        print("  %s: %s" % (dll, " ".join(sorted(set(symbols)))), file=sys.stderr)
    return 1


if __name__ == "__main__":
    sys.exit(main(sys.argv[1:]))
