# PROJECT:     Orosi event providers
# LICENSE:     GPL-3.0-or-later (https://spdx.org/licenses/GPL-3.0-or-later)
# PURPOSE:     Writes the WEVT_TEMPLATE (.wevt) and MESSAGETABLE (.msg) resources of the providers whose
#              Operational channels show up in Event Viewer: Microsoft-Windows-GroupPolicy (gpsvc) and
#              Microsoft-Windows-User Profile Service (winlogon)
# COPYRIGHT:   Copyright 2026 Leeway Open Software
#
# Run: python3 mkwevt.py  (rewrites gpsvc_evt.* here and winlogon_evt.* in ../winlogon; they are checked in)
# Same binary layout as base/services/schedsvc/mkschedevt.py. Ids, versions, opcodes and the order of the
# message inserts follow the events as they appear on Windows 11 (c23/golden/eventlog-w11/gp-operational.xml).
import os, struct, uuid

NONE = 0xFFFFFFFF
INFO_LEVEL = (4, "win:Informational", 0x50000004)
OPCODES = [(0 << 16, "win:Info", 0x30000000), (1 << 16, "win:Start", 0x30010000), (2 << 16, "win:Stop", 0x30020000)]


def spec(guid, provider, channel, keyword, events, extra_messages=None):
    """events: (id, version, opcode, message). Classic System messages (id -> text) ride in the same table."""
    msgs = {0x90000001: provider, 0x90000002: channel, 0x50000004: "Information", 0x30000000: "Info",
            0x30010000: "Start", 0x30020000: "Stop", 0x10000001: channel}
    evs = []
    for i, ver, opc, text in events:
        msgs[0xB0000000 | i] = text
        evs.append((i, ver, 16, 4, opc, 0, keyword, 0xB0000000 | i))
    msgs.update(extra_messages or {})
    return dict(guid=uuid.UUID(guid), provider=provider, channels=[(16, channel, 0x90000002)],
                keywords=[(keyword, channel, 0x10000001)], events=evs, messages=msgs)


GP_KW = 0x4000000000000000
GROUPPOLICY = spec(
    "{aea1b4fa-97d1-45f2-a64c-4d69fffd92c9}", "Microsoft-Windows-GroupPolicy",
    "Microsoft-Windows-GroupPolicy/Operational", GP_KW,
    [(4000, 1, 1, "Starting computer boot policy processing for %2.\r\nActivity id: %1"),
     (8000, 1, 2, "Completed computer boot policy processing for %3 in %1 seconds.")])

UPS_KW = 0x8000000000000000
USERPROFILE = spec(
    "{89b1e9f0-5aff-44a6-9b44-0a07a4c4bd19}", "Microsoft-Windows-User Profile Service",
    "Microsoft-Windows-User Profile Service/Operational", UPS_KW,
    [(1, 0, 0, "Received user logon notification on session %1."),
     (2, 0, 0, "Finished processing user logon notification on session %1.")],
    {0x40001B59: "User Logon Notification for Customer Experience Improvement Program",
     0x40001B5A: "User Logoff Notification for Customer Experience Improvement Program"})


def name_blob(text):
    data = (text + "\0").encode("utf-16-le")
    blob = struct.pack("<I", 4 + len(data)) + data
    return blob + b"\0" * (-len(blob) % 8)


def table(sig, header_extra, entries, entry_size, pack, base, trailer=b""):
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


def build_wevt(s):
    n_elems = 6
    wevt_at = 16 + 20
    elems_at = wevt_at + 20 + 8 * n_elems
    out, offs, cursor = [], {}, elems_at
    levels = [INFO_LEVEL]
    chan, offs["CHAN"] = table(b"CHAN", b"", [dict(v=v, name=n, m=m) for v, n, m in s["channels"]], 16,
                               lambda e, no: struct.pack("<IIII", 0, no, e["v"], e["m"]), cursor)
    out.append(chan); elem_at = [cursor]; cursor += len(chan)
    levl, offs["LEVL"] = table(b"LEVL", b"", [dict(v=v, name=n, m=m) for v, n, m in levels], 12,
                               lambda e, no: struct.pack("<III", e["v"], e["m"], no), cursor)
    out.append(levl); elem_at.append(cursor); cursor += len(levl)
    opco, offs["OPCO"] = table(b"OPCO", b"", [dict(v=v, name=n, m=m) for v, n, m in OPCODES], 12,
                               lambda e, no: struct.pack("<III", e["v"], e["m"], no), cursor)
    out.append(opco); elem_at.append(cursor); cursor += len(opco)
    task, offs["TASK"] = table(b"TASK", b"", [], 28, lambda e, no: b"", cursor)
    out.append(task); elem_at.append(cursor); cursor += len(task)
    keyw, offs["KEYW"] = table(b"KEYW", b"", [dict(v=v, name=n, m=m) for v, n, m in s["keywords"]], 16,
                               lambda e, no: struct.pack("<QII", e["v"], e["m"], no), cursor)
    out.append(keyw); elem_at.append(cursor); cursor += len(keyw)

    def def_offset(kind, values, value):
        return offs[kind][values.index(value)] if value in values else 0

    def pack_event(e, _):
        i, ver, ch, lvl, opc, tsk, kw, msg = e["e"]
        return struct.pack("<HBBBBHQIIIIIIII", i, ver, ch, lvl, opc, tsk, kw, msg, 0,
                           def_offset("OPCO", [o[0] for o in OPCODES], opc << 16 | tsk) or
                           def_offset("OPCO", [o[0] for o in OPCODES], opc << 16),
                           def_offset("LEVL", [l[0] for l in levels], lvl), 0, 0, 0, 0)
    evnt, _ = table(b"EVNT", struct.pack("<I", 0), [dict(e=e) for e in s["events"]], 48, pack_event, cursor,
                    trailer=b"\0" * 28)
    out.append(evnt); elem_at.append(cursor); cursor += len(evnt)

    wevt = b"WEVT" + struct.pack("<IIII", cursor - wevt_at, 0x90000001, n_elems, 0)
    wevt += b"".join(struct.pack("<II", at, 0) for at in elem_at)
    crim = b"CRIM" + struct.pack("<IHHI", cursor, 3, 1, 1) + s["guid"].bytes_le + struct.pack("<I", wevt_at)
    blob = crim + wevt + b"".join(out)
    assert len(blob) == cursor, (len(blob), cursor)
    return blob


def build_msg(s):
    ids = sorted(s["messages"])
    entries, blocks = b"", []
    first = 4 + 12 * len(ids)
    for i in ids:
        text = (s["messages"][i] + "\r\n\0").encode("utf-16-le")
        text += b"\0" * (-(4 + len(text)) % 4)
        blocks.append(struct.pack("<III", i, i, first + len(entries)))
        entries += struct.pack("<HH", 4 + len(text), 1) + text
    return struct.pack("<I", len(ids)) + b"".join(blocks) + entries


here = os.path.dirname(os.path.abspath(__file__))
for s, where, base in ((GROUPPOLICY, here, "gpsvc_evt"), (USERPROFILE, os.path.join(here, "..", "winlogon"), "winlogon_evt")):
    with open(os.path.join(where, base + ".wevt"), "wb") as f:
        f.write(build_wevt(s))
    with open(os.path.join(where, base + ".msg"), "wb") as f:
        f.write(build_msg(s))
