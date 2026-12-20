"""Generate Win32 resources from the checked-in Orosi locales and Unicode 17 data."""
import pathlib
import re
import struct
import sys
from han import indexes

root = pathlib.Path(__file__).resolve().parents[1]
out = pathlib.Path(sys.argv[1]).resolve()
out.mkdir(exist_ok=True, parents=True)


def make_table(source, target, aliases=False):
    records = {}
    for line in (root / 'data' / source).read_text(encoding='utf-8').splitlines():
        line = line.partition('#')[0].strip()
        if not line:
            continue
        fields = [s.strip() for s in line.split(';')]
        bounds = [int(s, 16) for s in fields[0].split('..')]
        key = bounds[0], bounds[-1]
        if aliases and key in records:
            records[key] += ' / ' + fields[1]
        else:
            records[key] = fields[1]
    write_table(records, target)


def write_table(records, target):
    pool = bytearray()
    index = bytearray()
    offsets = {}
    for (first, last), value in sorted(records.items()):
        if value not in offsets:
            offsets[value] = len(pool)
            pool.extend(value.encode('utf-8') + b'\0')
        index.extend(struct.pack('<III', first, last, offsets[value]))
    (out / target).write_bytes(struct.pack('<I', len(records)) + index + pool)


tables = ['DerivedName', 'DerivedGeneralCategory', 'Blocks', 'NameAliases']
rc = ['#pragma code_page(65001)', '#include <windows.h>', '#include <commctrl.h>', '#include "resource.h"',
      'LANGUAGE LANG_NEUTRAL, SUBLANG_NEUTRAL',
      'IDI_ICON ICON "' + (root/'res/charmap.ico').as_posix() + '"']
for i, table in enumerate(tables, 1):
    make_table(table + '.txt', table + '.bin', i == 4)
    rc.append(f'{i} RCDATA "{(out / (table + ".bin")).as_posix()}"')

for i, records in enumerate(indexes(root/'data/Unihan.zip'), 5):
    target = f'han{i}.bin'
    write_table(records,target)
    rc.append(f'{i} RCDATA "{(out/target).as_posix()}"')

locales = {p.name for path in ['lang', 'classic/lang'] for p in (root/path).glob('*.rc')}
for locale in sorted(locales):
    def read(path):
        return path.read_text(encoding='utf-8')
    new = root/'lang'/locale
    old = root/'classic/lang'/locale
    primary = read(new if new.exists() else old)
    classic = read(old if old.exists() else root/'classic/lang/en-US.rc')
    def field(pattern, source, default):
        m = re.search(pattern, source, re.M)
        return m[1] if m else default
    literal = r'"((?:[^"\n]|"")*)"'
    def ctrl(id, default):
        return field(literal + r',\s*' + id + r'\b', primary, default)
    labels = re.findall(r'LTEXT\s+' + literal, primary.split('STRINGTABLE')[0])
    title = field(r'^CAPTION\s+' + literal, primary, '') if new.exists() else ''
    title = title or field(r'IDS_TITLE\s+' + literal, primary, 'Character Map')
    advanced = classic.partition('IDD_ADVANCED DIALOGEX')[2].partition('END')[0]
    fields = re.findall(r'LTEXT\s+' + literal,advanced)
    charset,group,search,jump = (fields+['']*4)[:4]
    es = locale=='es-ES.rc'
    def button(id, default):
        return field(literal+r',\s*'+id,classic,default)
    rc += [field(r'^(LANGUAGE[^\n]+)', primary, 'LANGUAGE LANG_ENGLISH, SUBLANG_DEFAULT'),
           'IDD_CHARMAP DIALOGEX 0,0,490,340',
           'STYLE DS_SETFONT | WS_OVERLAPPEDWINDOW | WS_CLIPCHILDREN',
           *(['EXSTYLE WS_EX_LAYOUTRTL'] if 'EXSTYLE WS_EX_LAYOUTRTL' in primary else []),
           f'CAPTION "{title}"', 'FONT 9,"Segoe UI"', 'BEGIN']
    for line in [
        f'LTEXT "{labels[0]}",1100,0,0,1,1',
        'COMBOBOX IDC_FONTCOMBO,0,0,1,120,CBS_DROPDOWNLIST | CBS_SORT | WS_VSCROLL | WS_TABSTOP',
        f'LTEXT "{("Colección" if es else "&Collection")}",1111,0,0,1,1',
        'COMBOBOX 1102,0,0,1,160,CBS_DROPDOWNLIST | WS_VSCROLL | WS_TABSTOP',
        f'CONTROL "{field(literal + r",\s*IDC_CHECK_ADVANCED", classic, "Advanced view")}",IDC_CHECK_ADVANCED,"Button",BS_AUTOCHECKBOX | WS_TABSTOP,0,0,1,1',
        f'PUSHBUTTON "{("Favorito" if es else "&Favorite")}",1103,0,0,1,1',
        f'LTEXT "{search or "Sea&rch"}",1108,0,0,1,1',
        'EDITTEXT 1104,0,0,1,1,ES_AUTOHSCROLL',
        f'LTEXT "{charset or "Character se&t"}",1110,0,0,1,1',
        'COMBOBOX 1107,0,0,1,160,CBS_DROPDOWNLIST | WS_VSCROLL | WS_TABSTOP',
        f'LTEXT "{group or "&Group by"}",1109,0,0,1,1',
        'COMBOBOX 1105,0,0,1,160,CBS_DROPDOWNLIST | WS_VSCROLL | WS_TABSTOP',
        'COMBOBOX 1106,0,0,1,160,CBS_DROPDOWNLIST | WS_VSCROLL | WS_TABSTOP',
        f'LTEXT "{jump or "&Unicode"}",1112,0,0,1,1',
        'EDITTEXT 1113,0,0,1,1,ES_AUTOHSCROLL',
        f'PUSHBUTTON "{("Ir" if es else "Go")}",1114,0,0,1,1',
        'CONTROL "Characters",IDC_FONTMAP,"SysListView32",LVS_ICON | LVS_OWNERDATA | LVS_SINGLESEL | LVS_AUTOARRANGE | LVS_SHOWSELALWAYS | WS_BORDER | WS_TABSTOP,0,0,1,1',
        'LTEXT "",IDC_DISPLAY,0,0,1,1,SS_CENTER | SS_CENTERIMAGE | WS_BORDER',
        'LTEXT "",IDD_STATUSBAR,0,0,1,1,SS_NOPREFIX',
        f'LTEXT "{labels[1]}",1101,0,0,1,1',
        'CONTROL "",IDC_TEXTBOX,"RichEdit20W",ES_AUTOHSCROLL | WS_TABSTOP | WS_BORDER,0,0,1,1',
        f'DEFPUSHBUTTON "{ctrl("IDC_SELECT","Select")}",IDC_SELECT,0,0,1,1',
        f'PUSHBUTTON "{ctrl("IDC_COPY","Copy")}",IDC_COPY,0,0,1,1',
        'END', 'STRINGTABLE','BEGIN',
        f'IDS_ABOUT "{field(r"IDS_ABOUT\s+" + literal, primary, "About")}"',
        f'IDS_TITLE "{title}"',
        f'3010 "{field(r"IDS_ALL\s+"+literal,classic,"All")}"',
        f'3011 "{field(r"IDS_UNICODE\s+"+literal,classic,"Unicode")}"',
        f'3012 "{button("IDC_CMHELP","Help")}"',
        'END']:
        rc.append(line)
(out/'app.rc').write_text('\n'.join(rc)+'\n', encoding='utf-8')
