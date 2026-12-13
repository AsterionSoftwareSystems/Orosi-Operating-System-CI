# PROJECT:     Orosi Task Scheduler service
# LICENSE:     GPL-3.0-or-later (https://spdx.org/licenses/GPL-3.0-or-later)
# PURPOSE:     Writes schedsvc_evt.wevt (WEVT_TEMPLATE) and schedsvc_evt.msg (MESSAGETABLE): the
#              Microsoft-Windows-TaskScheduler provider whose Operational channel is Task Scheduler's history
# COPYRIGHT:   Copyright 2026 Leeway Open Software
#
# Run: python3 mkschedevt.py  (rewrites both files next to this script; they are checked in)
# Same layout as modules/rostests/apitests/wevtapi/evt4prov/mkprov.py. Ids, task categories, opcodes and the
# insertion order of each message follow the events schedsvc writes (events.c), as on Windows 11.
import os, struct, uuid

GUID = uuid.UUID("{de7b24ea-73c8-4a09-985d-5bdadcfa9017}")
NONE = 0xFFFFFFFF

PROVIDER_MSG = 0x90000001
CHANNELS = [(16, "Microsoft-Windows-TaskScheduler/Operational", 0x90000002)]
LEVELS = [(4, "win:Informational", 0x50000004)]
OPCODES = [(0 << 16, "win:Info", 0x30000000), (1 << 16, "win:Start", 0x30010000), (2 << 16, "win:Stop", 0x30020000)]
TASK_NAMES = {100: "Task Started", 102: "Task completed", 106: "Task registered", 107: "Task triggered on scheduler",
              110: "Task triggered by user", 129: "Created Task Process", 140: "Task registration updated",
              141: "Task registration deleted", 200: "Action started", 201: "Action completed"}
TASKS = [(t, n, 0x70000000 | t) for t, n in sorted(TASK_NAMES.items())]
KEYWORDS = [(0x8000000000000000, "Microsoft-Windows-TaskScheduler/Operational", 0x10000001)]
OPCODE_OF = {100: 1, 102: 2, 200: 1, 201: 2}
EVENTS = [(t, 0, 16, 4, OPCODE_OF.get(t, 0), t, 0x8000000000000000, 0xB0000000 | t) for t in sorted(TASK_NAMES)]

MESSAGES = {
    PROVIDER_MSG: "Microsoft-Windows-TaskScheduler",
    0x90000002: "Microsoft-Windows-TaskScheduler/Operational",
    0x50000004: "Information",
    0x30000000: "Info",
    0x30010000: "Start",
    0x30020000: "Stop",
    0x10000001: "Microsoft-Windows-TaskScheduler/Operational",
    0xB0000000 | 100: 'Task Scheduler started "%3" instance of the "%1" task for user "%2".',
    0xB0000000 | 102: 'Task Scheduler successfully finished "%3" instance of the "%1" task for user "%2".',
    0xB0000000 | 106: 'User "%2" registered Task Scheduler task "%1"',
    0xB0000000 | 107: 'Task Scheduler launched "%2" instance of task "%1" due to a time trigger condition.',
    0xB0000000 | 110: 'Task Scheduler launched "%2" instance of task "%1" for user "%3".',
    0xB0000000 | 129: 'Task Scheduler launch task "%1" , instance "%2" with process ID %3.',
    0xB0000000 | 140: 'User "%2" updated Task Scheduler task "%1"',
    0xB0000000 | 141: 'User "%2" deleted Task Scheduler task "%1"',
    0xB0000000 | 200: 'Task Scheduler launched action "%2" in instance "%3" of task "%1".',
    0xB0000000 | 201: 'Task Scheduler successfully completed task "%1" , instance "%2" , action "%3" with return code %4.',
}
MESSAGES.update({0x70000000 | t: n for t, n in TASK_NAMES.items()})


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
with open(os.path.join(here, "schedsvc_evt.wevt"), "wb") as f:
    f.write(build_wevt())
with open(os.path.join(here, "schedsvc_evt.msg"), "wb") as f:
    f.write(build_msg())
