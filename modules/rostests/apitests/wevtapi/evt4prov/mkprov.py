# PROJECT:     Orosi wevtapi API tests
# LICENSE:     GPL-3.0-or-later (https://spdx.org/licenses/GPL-3.0-or-later)
# PURPOSE:     Writes evt4prov.wevt (WEVT_TEMPLATE) and evt4prov.msg (MESSAGETABLE) for the test provider
# COPYRIGHT:   Copyright 2026 Leeway Open Software
#
# Run: python3 mkprov.py  (rewrites both files next to this script; they are checked in)
# Layout: CRIM header, one WEVT provider, then the CHAN, LEVL, OPCO, TASK, KEYW and EVNT tables,
# each followed by its names (DWORD byte size counting itself, UTF-16 text, 8-byte aligned).
# Every offset is from the start of CRIM.
import os, struct, uuid

GUID = uuid.UUID("{e0c9d55a-6a4f-4c3e-9e0b-0b1c8a7e4d41}")
NONE = 0xFFFFFFFF

PROVIDER_MSG = 0x90000001
CHANNELS = [(16, "Orosi-Test-Evt4/Operational", 0x90000002)]            # value, name, message
LEVELS = [(2, "win:Error", 0x50000002), (4, "win:Informational", 0x50000004)]
OPCODES = [(0 << 16, "win:Info", 0x30000000), (1 << 16, "win:Start", 0x30010000),
           (10 << 16 | 2, "Probe", 0x300A0002)]                           # opcode << 16 | task
TASKS = [(1, "Startup", 0x70000001), (2, "Probe", 0x70000002)]
KEYWORDS = [(0x1, "Alpha", 0x10000001), (0x2, "Beta", 0x10000002)]
# id, version, channel value, level, opcode, task, keywords, message
EVENTS = [(100, 0, 16, 4, 1, 1, 0x1, 0xB0000064),
          (200, 0, 16, 2, 10, 2, 0x3, 0xB00000C8),
          (300, 1, 16, 4, 0, 0, 0x0, NONE)]

MESSAGES = {
    PROVIDER_MSG: "Orosi Test Event Provider",
    0x90000002: "Orosi Test Operational",
    0x50000002: "Error",
    0x50000004: "Information",
    0x30000000: "Info",
    0x30010000: "Start",
    0x300A0002: "Probe Opcode",
    0x70000001: "Startup Task",
    0x70000002: "Probe Task",
    0x10000001: "Alpha Keyword",
    0x10000002: "Beta Keyword",
    0xB0000064: "Service %1 started in %2 ms.",
    0xB00000C8: "Probe failed: %1%nCode: %2",
}


def name_blob(text):
    data = (text + "\0").encode("utf-16-le")
    blob = struct.pack("<I", 4 + len(data)) + data
    return blob + b"\0" * (-len(blob) % 8)


def table(sig, header_extra, entries, entry_size, pack, base, trailer=b""):
    """sig + size + count (+ extra), entries, trailer, then the names; returns bytes and entry offsets"""
    header = 12 + len(header_extra)
    names_at = base + header + entry_size * len(entries) + len(trailer)
    body, names, offsets = b"", b"", []
    for e in entries:
        offsets.append(base + header + len(body))
        name_off = names_at + len(names) if e.get("name") else 0
        if e.get("name"):
            names += name_blob(e["name"])
        body += pack(e, name_off)
    size = header + len(body) + len(trailer) + len(names)
    data = sig + struct.pack("<II", size, len(entries)) + header_extra + body + trailer + names
    return data + b"\0" * (-len(data) % 8), offsets


def build_wevt():
    n_elems = 6
    wevt_at = 16 + 20
    elems_at = wevt_at + 20 + 8 * n_elems
    out, offs, cursor = [], {}, elems_at

    chan, offs["CHAN"] = table(b"CHAN", b"", [dict(v=v, name=n, m=m) for v, n, m in CHANNELS], 16,
                               lambda e, no: struct.pack("<IIII", 0, no, e["v"], e["m"]), cursor)
    out.append(chan); elem_at = [cursor]; cursor += len(chan)
    levl, offs["LEVL"] = table(b"LEVL", b"", [dict(v=v, name=n, m=m) for v, n, m in LEVELS], 12,
                               lambda e, no: struct.pack("<III", e["v"], e["m"], no), cursor)
    out.append(levl); elem_at.append(cursor); cursor += len(levl)
    opco, offs["OPCO"] = table(b"OPCO", b"", [dict(v=v, name=n, m=m) for v, n, m in OPCODES], 12,
                               lambda e, no: struct.pack("<III", e["v"], e["m"], no), cursor)
    out.append(opco); elem_at.append(cursor); cursor += len(opco)
    task, offs["TASK"] = table(b"TASK", b"", [dict(v=v, name=n, m=m) for v, n, m in TASKS], 28,
                               lambda e, no: struct.pack("<II16sI", e["v"], e["m"], b"\0" * 16, no), cursor)
    out.append(task); elem_at.append(cursor); cursor += len(task)
    keyw, offs["KEYW"] = table(b"KEYW", b"", [dict(v=v, name=n, m=m) for v, n, m in KEYWORDS], 16,
                               lambda e, no: struct.pack("<QII", e["v"], e["m"], no), cursor)
    out.append(keyw); elem_at.append(cursor); cursor += len(keyw)

    def def_offset(kind, values, value):
        return offs[kind][values.index(value)] if value in values else 0

    def pack_event(e, _):
        i, ver, ch, lvl, opc, tsk, kw, msg = e["e"]
        return struct.pack("<HBBBBHQIIIIIIII", i, ver, ch, lvl, opc, tsk, kw, msg, 0,
                           def_offset("OPCO", [o[0] for o in OPCODES], opc << 16 | tsk) or
                           def_offset("OPCO", [o[0] for o in OPCODES], opc << 16),
                           def_offset("LEVL", [l[0] for l in LEVELS], lvl),
                           def_offset("TASK", [t[0] for t in TASKS], tsk), 0, 0, 0)
    evnt, _ = table(b"EVNT", struct.pack("<I", 0), [dict(e=e) for e in EVENTS], 48, pack_event, cursor,
                    trailer=b"\0" * 28)
    out.append(evnt); elem_at.append(cursor); cursor += len(evnt)

    wevt = b"WEVT" + struct.pack("<IIII", cursor - wevt_at, PROVIDER_MSG, n_elems, 0)
    wevt += b"".join(struct.pack("<II", at, 0) for at in elem_at)
    crim = b"CRIM" + struct.pack("<IHHI", cursor, 3, 1, 1) + GUID.bytes_le + struct.pack("<I", wevt_at)
    blob = crim + wevt + b"".join(out)
    assert len(blob) == cursor, (len(blob), cursor)
    return blob


def build_msg():
    ids = sorted(MESSAGES)
    entries, blocks = b"", []
    first = 4 + 12 * len(ids)
    for i in ids:
        text = (MESSAGES[i] + "\r\n\0").encode("utf-16-le")
        text += b"\0" * (-(4 + len(text)) % 4)
        blocks.append(struct.pack("<III", i, i, first + len(entries)))
        entries += struct.pack("<HH", 4 + len(text), 1) + text
    return struct.pack("<I", len(ids)) + b"".join(blocks) + entries


here = os.path.dirname(os.path.abspath(__file__))
good = build_wevt()
with open(os.path.join(here, "evt4prov.wevt"), "wb") as f:
    f.write(good)
# Malformed copies whose counts wrap a 32-bit count * size product: the provider count
# (0x0CCCCCCD * 20) and the WEVT element count (0x20000001 * 8)
bad = bytearray(good)
struct.pack_into("<I", bad, 12, 0x0CCCCCCD)
with open(os.path.join(here, "evt4bad1.wevt"), "wb") as f:
    f.write(bad)
bad = bytearray(good)
struct.pack_into("<I", bad, struct.unpack_from("<I", good, 32)[0] + 12, 0x20000001)
with open(os.path.join(here, "evt4bad2.wevt"), "wb") as f:
    f.write(bad)
with open(os.path.join(here, "evt4prov.msg"), "wb") as f:
    f.write(build_msg())
