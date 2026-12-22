#!/usr/bin/env python3
# Scan the NTFS partitions of a disk image (or a bare NTFS volume) and fail if
# an $ATTRIBUTE_LIST entry carries a name offset other than 0x1A. Windows
# chkdsk reports such an entry as corrupt and orphans the extension records.
import struct
import sys


def volumes(f):
    f.seek(0)
    sector0 = f.read(512)
    if sector0[3:11] == b'NTFS    ':
        yield 0
        return
    if sector0[510:512] != b'\x55\xaa':
        return
    for slot in range(4):
        kind = sector0[446 + 16 * slot + 4]
        start = struct.unpack_from('<I', sector0, 446 + 16 * slot + 8)[0] * 512
        if kind and start:
            f.seek(start)
            if f.read(11)[3:11] == b'NTFS    ':
                yield start


def runs(attr):
    pos = struct.unpack_from('<H', attr, 0x20)[0]
    lcn = 0
    out = []
    while pos < len(attr) and attr[pos]:
        length_size, offset_size = attr[pos] & 15, attr[pos] >> 4
        length = int.from_bytes(attr[pos + 1:pos + 1 + length_size], 'little')
        if offset_size:
            lcn += int.from_bytes(attr[pos + 1 + length_size:pos + 1 + length_size + offset_size],
                                  'little', signed=True)
            out.append((lcn, length))
        else:
            out.append((None, length))
        pos += 1 + length_size + offset_size
    return out


def scan(f, base):
    f.seek(base)
    boot = f.read(512)
    sector = struct.unpack_from('<H', boot, 0x0B)[0]
    cluster = sector * boot[0x0D]
    raw = struct.unpack_from('<b', boot, 0x40)[0]
    size = 1 << -raw if raw < 0 else raw * cluster
    mft = base + struct.unpack_from('<Q', boot, 0x30)[0] * cluster

    def record_at(offset):
        f.seek(offset)
        r = bytearray(f.read(size))
        if r[0:4] != b'FILE':
            return None
        usa, count = struct.unpack_from('<HH', r, 4)
        for i in range(1, count):
            if i * 512 > size or usa + 2 * i + 2 > size:
                return None
            r[i * 512 - 2:i * 512] = r[usa + 2 * i:usa + 2 * i + 2]
        return r

    def attrs(r):
        pos = struct.unpack_from('<H', r, 0x14)[0]
        while pos + 8 <= len(r):
            kind, length = struct.unpack_from('<II', r, pos)
            if kind == 0xFFFFFFFF or length == 0 or pos + length > len(r):
                return
            yield kind, r[pos:pos + length]
            pos += length

    def content(a):
        if not a[8]:
            start = struct.unpack_from('<H', a, 0x14)[0]
            return bytes(a[start:start + struct.unpack_from('<I', a, 0x10)[0]])
        body = b''
        for lcn, length in runs(a):
            if lcn is None:
                body += bytes(length * cluster)
            else:
                f.seek(base + lcn * cluster)
                body += f.read(length * cluster)
        return body[:struct.unpack_from('<Q', a, 0x30)[0]]

    first = record_at(mft)
    if first is None:
        sys.exit('volume at %d: record 0 is not a FILE record' % base)
    # Record 0 names the first extent of $MFT, which is enough for the walk;
    # a $MFT that itself has a list continues in records this scan reaches.
    offsets = []
    for kind, a in attrs(first):
        if kind == 0x80 and a[8] and not a[9]:
            for lcn, length in runs(a):
                if lcn is not None:
                    offsets += [base + lcn * cluster + i * size for i in range(length * cluster // size)]
    lists = bad = 0
    for number, offset in enumerate(offsets):
        r = record_at(offset)
        if r is None or not struct.unpack_from('<H', r, 0x16)[0] & 1:
            continue
        for kind, a in attrs(r):
            if kind != 0x20:
                continue
            lists += 1
            body, at = content(a), 0
            while at + 26 <= len(body):
                entry_kind, length = struct.unpack_from('<IH', body, at)
                if length < 26:
                    break
                if body[at + 7] != 0x1A:
                    bad += 1
                    print('volume at %d: record %d: list entry type %#x has name offset %#x'
                          % (base, number, entry_kind, body[at + 7]))
                at += length
    print('volume at %d: %d records, %d attribute lists, %d bad entries' % (base, len(offsets), lists, bad))
    return bad


def main():
    if len(sys.argv) != 2:
        sys.exit('usage: image_attrlist_scan.py <disk-image-or-ntfs-volume>')
    with open(sys.argv[1], 'rb') as f:
        found = list(volumes(f))
        if not found:
            sys.exit('no NTFS volume found in %s' % sys.argv[1])
        bad = sum(scan(f, base) for base in found)
    sys.exit(1 if bad else 0)


main()
