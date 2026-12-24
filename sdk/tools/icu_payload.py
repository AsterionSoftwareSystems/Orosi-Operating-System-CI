#!/usr/bin/env python3
# SPDX-License-Identifier: GPL-3.0-or-later
# SPDX-FileCopyrightText: 2026 Ahmed ARIF <arif.ing@outlook.com>
#
# Builds the ICU payload of an Orosi release in a Docker container:
#   orosi-icu-<release>-<arch>.zip  system32\icu.dll and the license, cataloged by the build
#   orosi-icu-<release>-<arch>.msi  what the second stage installs over the stub icu.dll
# icu.dll is ICU4C with the data built in, the unversioned C API exported, like the
# icu.dll of Windows 11. The MSI is written by wixl and msibuild (msitools).

import argparse
import hashlib
import json
import platform
import shutil
import subprocess
import sys
import tempfile
import uuid
import zipfile
from pathlib import Path
from xml.sax.saxutils import quoteattr

ICU_VERSION = "79.1"
ICU_SOURCE = "https://github.com/unicode-org/icu/releases/download/release-79.1/icu4c-79.1-sources.tgz"
ICU_SHA256 = "06fa63ecb521048f8082f12ad988f6b678d90cbd88aafce24cbc94902b191d99"
# The llvm-mingw host build and the container platform follow the build machine; each one cross-builds every arch.
LLVM_MINGW_RELEASE = "20260616"
LLVM_MINGW_HOST = {
    "aarch64": ("linux/arm64", "llvm-mingw-20260616-ucrt-ubuntu-22.04-aarch64",
                "e7e5d135d93d3f2a3beaaea633a5b0e66ac75391a53feae654391913dd76102b"),
    "x86_64": ("linux/amd64", "llvm-mingw-20260616-ucrt-ubuntu-22.04-x86_64",
               "534b92e067b22a6b4441f48ae9240a3341b17825d04d577eab0cf85c44b4deda"),
}
LLVM_MINGW_HOST["arm64"] = LLVM_MINGW_HOST["aarch64"]
LLVM_MINGW_HOST["AMD64"] = LLVM_MINGW_HOST["x86_64"]
LICENSE = "ICU-LICENSE"
# A zip records each entry's mtime and mode, so the archives are written from memory in sorted
# order with this fixed timestamp and mode to keep them reproducible.
ZIP_DATE_TIME = (1980, 1, 1, 0, 0, 0)
ZIP_MODE = 0o644
TRIPLE = {"amd64": "x86_64-w64-mingw32", "arm64": "aarch64-w64-mingw32", "i386": "i686-w64-mingw32"}
MSI_ARCH = {
    "amd64": ("x64", "System64Folder", "yes", "x64;1033"),
    "arm64": ("x64", "System64Folder", "yes", "Arm64;1033"),
    "i386": ("x86", "SystemFolder", "no", "Intel;1033"),
}
UPGRADE_NAMESPACE = uuid.UUID("3d1f6a52-8b0e-4c47-a6f2-9e57c1b4d208")

BUILD = r'''
set -euo pipefail
export DEBIAN_FRONTEND=noninteractive
apt-get update -qq
apt-get install -y -qq --no-install-recommends build-essential python3 curl ca-certificates xz-utils >/dev/null
cd /build
curl -sSL -o icu.tgz "$ICU_SOURCE"
echo "$ICU_SHA256  icu.tgz" | sha256sum -c -
curl -sSL -o llvm-mingw.tar.xz "$LLVM_MINGW_URL"
echo "$LLVM_MINGW_SHA256  llvm-mingw.tar.xz" | sha256sum -c -
tar -xzf icu.tgz
tar -xJf llvm-mingw.tar.xz
export PATH="/build/$LLVM_MINGW/bin:$PATH"
mkdir host cross
(cd host && ../icu/source/runConfigureICU Linux --disable-tests --disable-samples >/dev/null && make -j"$(nproc)" >/dev/null)
(cd cross && ../icu/source/configure --host="$TRIPLE" --with-cross-build=/build/host \
    --enable-static --disable-shared --with-data-packaging=static --disable-renaming \
    --disable-tests --disable-samples --disable-extras --disable-tools \
    CC="$TRIPLE-clang" CXX="$TRIPLE-clang++" >/dev/null && make -j"$(nproc)" >/dev/null)
# ICU names the data library sicudt.a on x86_64 mingw and libsicudt.a on i686.
LIBS="cross/lib/libsicuin.a cross/lib/libsicuuc.a $(echo cross/lib/*sicudt.a)"
# Only i386 decorates C names with a leading underscore; on x64 and ARM64 a leading underscore is
# part of the name (ICU's internal _isUnicodeLocaleTypeSubtag), so stripping it there exports a missing symbol.
strip_cdecl_underscore() {
    if [ "$TRIPLE" = i686-w64-mingw32 ]; then sed 's/^_//'; else cat; fi
}
{
    echo "LIBRARY icu.dll"
    echo "EXPORTS"
    llvm-nm --defined-only --extern-only -P cross/lib/libsicuuc.a cross/lib/libsicuin.a 2>/dev/null |
        awk '$2 == "T" { print $1 }' | grep -v '^_Z' | strip_cdecl_underscore |
        grep -E '^[A-Za-z][A-Za-z0-9_]*$' | grep -v '^uprv_' | sort -u
} > icu.def
cat > icu.rc <<RC
1 VERSIONINFO
FILEVERSION 79,1,0,0
PRODUCTVERSION 79,1,0,0
FILEOS 0x40004
FILETYPE 0x2
BEGIN
  BLOCK "StringFileInfo"
  BEGIN
    BLOCK "040904B0"
    BEGIN
      VALUE "CompanyName", "Unicode, Inc."
      VALUE "FileDescription", "ICU for Orosi"
      VALUE "FileVersion", "79.1.0.0"
      VALUE "InternalName", "icu"
      VALUE "OriginalFilename", "icu.dll"
      VALUE "ProductName", "International Components for Unicode"
      VALUE "ProductVersion", "79.1.0.0"
    END
  END
  BLOCK "VarFileInfo"
  BEGIN
    VALUE "Translation", 0x409, 1200
  END
END
RC
"$TRIPLE-windres" icu.rc -O coff -o icu.res
# --no-insert-timestamp zeroes the PE TimeDateStamp, the only bytes that differed between builds.
"$TRIPLE-clang++" -shared -o /out/icu.dll icu.def icu.res \
    -Wl,--whole-archive $LIBS -Wl,--no-whole-archive -Wl,--no-insert-timestamp -static -s -ladvapi32
[ "$(stat -c %s /out/icu.dll)" -gt 20000000 ] || { echo "icu.dll lacks the ICU data" >&2; exit 1; }
cp icu/LICENSE /out/ICU-LICENSE
'''


def sha256(path):
    digest = hashlib.sha256()
    with open(path, "rb") as stream:
        for chunk in iter(lambda: stream.read(1 << 20), b""):
            digest.update(chunk)
    return digest.hexdigest()


def build(arch, out):
    host = platform.machine()
    if host not in LLVM_MINGW_HOST:
        sys.exit(f"no llvm-mingw host build for a {host} build machine")
    container, llvm_mingw, llvm_mingw_sha256 = LLVM_MINGW_HOST[host]
    env = {
        "ICU_SOURCE": ICU_SOURCE, "ICU_SHA256": ICU_SHA256,
        "LLVM_MINGW": llvm_mingw, "LLVM_MINGW_SHA256": llvm_mingw_sha256,
        "LLVM_MINGW_URL": "https://github.com/mstorsjo/llvm-mingw/releases/download/"
                          f"{LLVM_MINGW_RELEASE}/{llvm_mingw}.tar.xz",
        "TRIPLE": TRIPLE[arch],
    }
    command = ["docker", "run", "--rm", "--platform", container, "-v", f"{out}:/out"]
    for key, value in env.items():
        command += ["-e", f"{key}={value}"]
    command += ["debian:bookworm", "bash", "-c", "mkdir -p /build && " + BUILD]
    subprocess.run(command, check=True)


def write_zip(root, arch, release, output):
    manifest = json.dumps({
        "name": "orosi-icu",
        "release": release,
        "arch": arch,
        "icu": ICU_VERSION,
        "license": "Unicode-3.0",
        "system32": ["icu.dll"],
    }, indent=2) + "\n"
    entries = {
        (Path("system32") / "icu.dll").as_posix(): (root / "icu.dll").read_bytes(),
        (Path("licenses") / LICENSE).as_posix(): (root / LICENSE).read_bytes(),
        "payload.json": manifest.encode(),
    }
    with zipfile.ZipFile(output, "w", zipfile.ZIP_DEFLATED) as archive:
        for name in sorted(entries):
            info = zipfile.ZipInfo(name, date_time=ZIP_DATE_TIME)
            info.compress_type = zipfile.ZIP_DEFLATED
            info.create_system = 3                      # Unix, so external_attr is read as a mode
            info.external_attr = ZIP_MODE << 16
            archive.writestr(info, entries[name])


def write_msi(root, arch, release, version, output, work):
    wixl_arch, folder, win64, template = MSI_ARCH[arch]
    upgrade = str(uuid.uuid5(UPGRADE_NAMESPACE, arch)).upper()
    wxs = work / "icu.wxs"
    # The image owns ICU-LICENSE and administrators cannot replace it, so the package has its own name.
    # Permanent: removing the package must not leave the system without icu.dll.
    wxs.write_text(f'''<?xml version="1.0" encoding="utf-8"?>
<Wix xmlns="http://schemas.microsoft.com/wix/2006/wi">
  <Product Id="*" Name="Orosi ICU {release}" Language="1033" Version="{version}"
           Manufacturer="Orosi" UpgradeCode="{upgrade}">
    <Package InstallerVersion="500" Compressed="yes" InstallScope="perMachine"/>
    <MajorUpgrade DowngradeErrorMessage="A newer Orosi ICU is already installed."/>
    <Media Id="1" Cabinet="icu.cab" EmbedCab="yes"/>
    <Directory Id="TARGETDIR" Name="SourceDir">
      <Directory Id="{folder}">
        <Component Id="icu" Guid="*" Win64="{win64}" Permanent="yes"><File Id="icu" Source={quoteattr(str(root / "icu.dll"))} KeyPath="yes"/></Component>
      </Directory>
      <Directory Id="WindowsFolder">
        <Directory Id="ThirdParty" Name="3rdParty">
          <Component Id="license" Guid="*" Win64="{win64}" Permanent="yes"><File Id="license" Name="ICU-{ICU_VERSION}-LICENSE" Source={quoteattr(str(root / LICENSE))} KeyPath="yes"/></Component>
        </Directory>
      </Directory>
    </Directory>
    <Feature Id="ICU" Level="1">
      <ComponentRef Id="icu"/>
      <ComponentRef Id="license"/>
    </Feature>
  </Product>
</Wix>
''')
    subprocess.run(["wixl", "-a", wixl_arch, "-o", str(output), str(wxs)], check=True)
    # wixl writes no file version, and a file without one does not replace a DLL that has one
    subprocess.run(["msibuild", str(output), "-q",
                    f"UPDATE `File` SET `Version` = '{ICU_VERSION}.0.0', `Language` = '1033' WHERE `File` = 'icu'"],
                   check=True)
    if arch == "arm64":
        subprocess.run(["msibuild", str(output), "-s", f"Orosi ICU {release}", "Orosi",
                        template, "{" + str(uuid.uuid4()).upper() + "}"], check=True)


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--arch", required=True, choices=sorted(MSI_ARCH))
    parser.add_argument("--release", required=True, help="payload release, e.g. 79.1-1")
    parser.add_argument("--out", required=True, type=Path)
    parser.add_argument("--no-build", action="store_true", help="package an existing icu.dll in --out")
    parser.add_argument("--no-msi", action="store_true",
                        help="write only the .zip the build catalogs; skips the .msi and needs no msitools")
    args = parser.parse_args()

    for tool in (() if args.no_msi else ("wixl", "msibuild")) + (() if args.no_build else ("docker",)):
        if not shutil.which(tool):
            sys.exit(f"{tool} is required")
    args.out = args.out.resolve()
    args.out.mkdir(parents=True, exist_ok=True)
    if not args.no_build:
        build(args.arch, args.out)
    if not (args.out / "icu.dll").is_file() or not (args.out / LICENSE).is_file():
        sys.exit(f"{args.out} lacks icu.dll or {LICENSE}")

    # Windows Installer compares three fields only, so the package release goes into the third
    version = ".".join(ICU_VERSION.split(".") + [args.release.rsplit("-", 1)[1]])
    stem = f"orosi-icu-{args.release}-{args.arch}"
    with tempfile.TemporaryDirectory() as work:
        write_zip(args.out, args.arch, args.release, args.out / f"{stem}.zip")
        if not args.no_msi:
            write_msi(args.out, args.arch, args.release, version, args.out / f"{stem}.msi", Path(work))
    for suffix in ((".zip",) if args.no_msi else (".zip", ".msi")):
        path = args.out / f"{stem}{suffix}"
        print(f"{sha256(path)}  {path.name}  {path.stat().st_size} bytes")


if __name__ == "__main__":
    main()
