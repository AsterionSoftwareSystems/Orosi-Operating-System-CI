# exfatlib

The exFAT format and check provider behind `uexfat.dll` (`fmifs` loads it for
the file system name `EXFAT`, as `format.com`, Setup and the disk utility ask
for it).

- `src/core.cpp` is the portable part: FatFs `f_mkfs` (exFAT, superfloppy
  layout inside the volume) and `f_mount`/`f_getfree`/`f_getlabel` behind an
  environment-neutral sector device (`include/exfatcore.h`). The cluster size
  defaults follow Windows: 4 KiB up to 256 MiB, 32 KiB up to 32 GiB, 128 KiB
  beyond. A full format zeroes every sector first; a quick format writes the
  metadata only. The check is read-only.
- `env/nt/ntvolume.cpp` is the NT side: the ULIB `Format`/`Chkdsk` entry points
  (`include/exfatlib.h`), the volume lock/dismount sequence of the other
  providers, raw sector I/O through the volume handle, and the `fmifs`
  progress and text callbacks.
- `host/` builds the same core on a developer machine or in CI with a
  file-backed device: `exfat_image format|check|zeros`, and the CTest rows
  that format images of several sizes and sector sizes, check them, and run
  `fsck.exfat -n` on each when exfatprogs is installed.

## Why FatFs writes the volume

The on-disk writer is FatFs R0.16 `f_mkfs` from `sdk/lib/3rdparty/fatfs`, the
copy the exFAT driver uses, compiled here with UTF-16 names. It is the one
exFAT implementation in the tree, already licence- and patent-reviewed
(`README.reactos`), and the driver reads exactly what the provider writes.
Volumes it creates store every object with `GenFlags = 1` on the FAT; the
NoFatChain flag is never produced. The layout is the one of the public exFAT
specification: boot region with checksum sector and backup region, FAT,
allocation bitmap, compressed up-case table, root directory.

Setup does not offer exFAT (Windows Setup does not either); the provider is
for `format.com`, Disk Management and the disk utility.
