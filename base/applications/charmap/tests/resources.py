"""Validate the linked PE, all locale resources and the embedded Unicode indexes."""
import bisect
import ctypes as c
from ctypes import wintypes as w
from pathlib import Path
import struct
import sys
import xml.etree.ElementTree as ET

exe=Path(sys.argv[1]).resolve()
root=Path(__file__).resolve().parents[1]
k=c.WinDLL('kernel32',use_last_error=True)
ptr=c.c_void_p


def api(name,result,*args):
    f=getattr(k,name)
    f.restype=result
    f.argtypes=args
    return f


api('LoadLibraryExW',ptr,w.LPCWSTR,ptr,w.DWORD)
api('FindResourceW',ptr,ptr,ptr,ptr)
api('LoadResource',ptr,ptr,ptr)
api('LockResource',ptr,ptr)
api('SizeofResource',w.DWORD,ptr,ptr)
module=k.LoadLibraryExW(str(exe),None,0x22)
assert module


def resource(type,id):
    r=k.FindResourceW(module,id,type)
    assert r,(type,id)
    return c.string_at(k.LockResource(k.LoadResource(module,r)),k.SizeofResource(module,r))


langs=set()
cb=c.WINFUNCTYPE(w.BOOL,ptr,ptr,ptr,w.WORD,c.c_ssize_t)
api('EnumResourceLanguagesW',w.BOOL,ptr,ptr,ptr,cb,c.c_ssize_t)
assert k.EnumResourceLanguagesW(module,5,200,cb(lambda h,t,n,l,p: not langs.add(l)),0)
expected={p.stem for folder in ('lang','classic/lang') for p in (root/folder).glob('*.rc')}
assert len(langs)==len(expected),(len(langs),len(expected))
manifest=ET.fromstring(resource(24,1).rstrip(b'\0'))
assert any(n.tag.endswith('dpiAwareness') and 'PerMonitorV2' in n.text for n in manifest.iter())
assert any(n.attrib.get('name')=='Microsoft.Windows.Common-Controls' for n in manifest.iter())
assert 'charmap.exe'.encode('utf-16-le') in resource(16,1)
assert resource(14,100)

tables={}
for id in range(1,10):
    b=resource(10,id)
    size,=struct.unpack_from('<I',b)
    pool_pos=4+size*12
    pool=b[pool_pos:]
    strings={}
    pairs=[]
    last=-1
    for first,end,offset in struct.iter_unpack('<III',b[4:pool_pos]):
        assert last<first<=end<=0x10ffff
        last=end
        if offset not in strings:
            assert offset<len(pool) and (offset==0 or pool[offset-1]==0)
            strings[offset]=pool[offset:pool.index(0,offset)].decode('utf8')
        pairs.append((first,end,strings[offset]))
    tables[id]=pairs


def lookup(id,cp):
    rows=tables[id]
    i=bisect.bisect_right(rows,(cp,0x110000,''))-1
    return rows[i][2] if i>=0 and cp<=rows[i][1] else ''


assert sum(b-a+1 for a,b,_ in tables[1])==159801
assert sum(b-a+1 for a,b,_ in tables[2])==0x110000
assert lookup(1,0x1f600)=='GRINNING FACE'
assert lookup(1,0x20000)=='CJK UNIFIED IDEOGRAPH-*'
assert lookup(1,0xac00)=='HANGUL SYLLABLE GA'
assert lookup(2,0xd800)=='Cs' and lookup(2,0x10ffff)=='Cn'
assert lookup(3,0xe0100)=='Variation Selectors Supplement'
assert 'BYTE ORDER MARK' in lookup(4,0xfeff)
assert lookup(5,0x4e00)=='001 ⼀'
print(f'Validated {len(langs)} locale dialogs, PE manifest, icon, version and nine Unicode indexes.')
