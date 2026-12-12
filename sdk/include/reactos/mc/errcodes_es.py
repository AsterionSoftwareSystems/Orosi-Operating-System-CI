#!/usr/bin/env python3
"""Inject (or refresh) the Spanish message blocks of errcodes.mc from a side table.

Usage: python -I errcodes_es.py <errcodes.mc in> <errcodes-es.tsv> <errcodes.mc out> --langs 0x0C0A,0x040A [--names Spanish,SpanishTraditional]

The side table has columns SymbolicName and es (tab separated, UTF-8). A message whose Spanish text is empty
gets the English text under the Spanish block(s) (the loader falls back per TABLE, not per message: a missing
id in the Spanish table would be reported as "message not found", never as English), and is counted as pending.
Every language in --langs gets its own block with the same text; the LanguageNames header is rewritten with
them (name=<id>:MSG<id5>). Existing Spanish blocks (same names) are replaced, so the script is idempotent.
"""
import csv, re, sys

args = sys.argv[1:]
src, tsv, dst = args[0], args[1], args[2]
langs = [int(x, 16) for x in args[args.index("--langs") + 1].split(",")]
names = args[args.index("--names") + 1].split(",") if "--names" in args else (["Spanish"] if len(langs) == 1 else [f"Spanish{l:04X}" for l in langs])
assert len(names) == len(langs)

es = {}
lines = [l for l in open(tsv, encoding="utf-8-sig") if not l.startswith("#")]   # leading '#' lines are comments
for r in csv.DictReader(lines, delimiter="\t"):
    if r.get("es", "").strip():
        es[r["SymbolicName"]] = r["es"].strip().replace("\\n", "\n")

text = open(src, encoding="utf-8").read()
assert "\r" not in text, "errcodes.mc must stay LF"

# 1) LanguageNames: drop our names, append ours
m = re.search(r"LanguageNames=\((.*?)\)\n", text, re.S)
assert m, "LanguageNames block not found"
entries = [e.strip() for e in m.group(1).split("\n") if e.strip()]
entries = [e for e in entries if e.split("=")[0].strip() not in names]
for n, l in zip(names, langs):
    entries.append(f"{n}=0x{l:X}:MSG{l:05X}")
block = "LanguageNames=(" + "\n               ".join(entries) + ")\n"
text = text[:m.start()] + block + text[m.end():]

# 2) message blocks: after each English block, remove old Spanish blocks of our names and add fresh ones
pat = re.compile(r"(^MessageId\s*=\s*\S+\n(?:Severity=\S+\n)?(?:Facility=\S+\n)?SymbolicName=(\w+)\n)(Language=English\n.*?^\.\n)((?:Language=\w+\n.*?^\.\n)*)", re.M | re.S)
pending, done, total = 0, 0, 0
def repl(mo):
    global pending, done, total
    total += 1
    head, sym, en_block, others = mo.group(1), mo.group(2), mo.group(3), mo.group(4)
    en_text = en_block[len("Language=English\n"):-len(".\n")]
    # remove existing blocks of our names
    keep = re.sub(r"^Language=(?:" + "|".join(map(re.escape, names)) + r")\n.*?^\.\n", "", others, flags=re.M | re.S)
    if sym in es:
        t = es[sym]; done += 1
    else:
        t = en_text.rstrip("\n"); pending += 1
    if not t.endswith("\n"): t += "\n"
    ours = "".join(f"Language={n}\n{t}.\n" for n in names)
    return head + en_block + ours + keep
text = pat.sub(repl, text)
open(dst, "w", encoding="utf-8", newline="\n").write(text)
print(f"messages {total}: translated {done}, pending (english duplicated) {pending}; langs {[hex(l) for l in langs]} names {names}")
