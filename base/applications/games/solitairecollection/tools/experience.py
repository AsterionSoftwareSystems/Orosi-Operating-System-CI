"""Exercise the real window with disposable data. Run one architecture at a time."""
import ctypes as c
from ctypes import wintypes as w
from collections import defaultdict
import math
import os
from pathlib import Path
import statistics
import subprocess
import sys
import tempfile
import time
sys.dont_write_bytecode=True
from benchmark import u

send = u.SendMessageW
u.GetDlgItem.restype = w.HWND
u.GetDlgItem.argtypes = [w.HWND, c.c_int]
u.PostMessageW.argtypes = [w.HWND,w.UINT,w.WPARAM,w.LPARAM]
def until(fn):
    deadline=time.monotonic()+12
    while time.monotonic()<deadline:
        value=fn()
        if value:return value
        time.sleep(.005)
    raise RuntimeError("Timeout waiting for "+str(fn))
def ms(start):
    return (time.perf_counter()-start)*1000
def report(name, values):
    values=sorted(values)
    print(f"{name}: n={len(values)} median={statistics.median(values):.3f} p95={values[math.ceil(len(values)*.95)-1]:.3f} ms")
class Memory(c.Structure):
    _fields_=[("cb",w.DWORD),("faults",w.DWORD)]+[(n,c.c_size_t) for n in ("peak","resident","a","b","c","d","e","f","private")]
def run(exe):
    with tempfile.TemporaryDirectory(prefix="OrosiExperience-") as tmp:
        start=time.perf_counter()
        p=subprocess.Popen([exe],env=dict(os.environ,OROSI_SOLITAIRE_PROFILE=tmp,OROSI_SOLITAIRE_MEASURE="1"))
        def owned(cls,title=None):
            h=u.FindWindowW(cls,title)
            pid=w.DWORD()
            if h:u.GetWindowThreadProcessId(w.HWND(h),c.byref(pid))
            return w.HWND(h) if pid.value==p.pid else None
        h=None
        try:
            h=until(lambda:owned("OrosiSolitaireCollection"))
            def paint():send(h,15,0,0)
            paint()
            report("process start to first synchronous home paint",[ms(start)])
            u.SetWindowPos(h,None,40,40,1100,800,4)
            time.sleep(.5)
            r=w.RECT();u.GetClientRect(h,c.byref(r))
            scale=min(r.right/880,r.bottom/635)
            width,height=r.right/scale,r.bottom/scale
            def pos(x,y):return int(x*scale)|(int(y*scale)<<16)
            def click(x,y):
                point=pos(x,y)
                send(h,0x201,1,point);send(h,0x202,0,point);paint()
            def dialog(title):
                def ready():
                    d=owned("#32770",title)
                    return d if d and u.IsWindowVisible(d) else None
                return until(ready)
            path=Path(tmp)/"library.dat"
            start=time.perf_counter()
            click(48+2*((width-86)/3+15),172)
            report("first FreeCell deal to paint",[ms(start)])
            assert path.read_text().split()[1]=="2"
            time.sleep(.35)
            switch=[]
            for i in (0,1,2,3,4,2):
                click(55,36)
                start=time.perf_counter()
                tw=(width-86)/3
                th=max(164,min(226,(height-216)/2))
                click(48+(i%3)*(tw+15),169+(i//3)*(th+15))
                switch.append(ms(start))
                assert path.read_text().split()[1]==str(i)
                time.sleep(.24)
            report("game selection to first board paint",switch)
            u.GetPropW.argtypes=[w.HWND,w.LPCWSTR]
            u.GetPropW.restype=w.HANDLE
            def generation():return u.GetPropW(h,"OrosiSolitaire.ArtGeneration") or 0
            until(lambda:generation()==1)
            for face,back,table in ((2,2,2),(3,3,3),(3,4,2),(0,0,0)):
                assert u.PostMessageW(h,0x100,0x71,0)
                d=dialog("Table studio")
                until(lambda: u.GetDlgItem(d,313) and send(u.GetDlgItem(d,313),0x147,0,0)==7)
                idle=until(lambda:u.GetDlgItem(d,314))
                assert send(idle,0xf0,0,0)==int(face==2)
                if face in (2,0):
                    send(idle,0xf5,0,0)
                for control,idx in ((301,face),(302,back),(303,table)):
                    combo=until(lambda:u.GetDlgItem(d,control))
                    until(lambda:send(combo,0x146,0,0)>0)
                    assert send(combo,0x146,0,0)>idx,(control,idx,send(combo,0x146,0,0))
                    assert send(combo,0x14e,idx,0)==idx
                prior=generation()
                send(d,0x111,1,0)
                until(lambda:generation()==prior+1)
                assert ("IDLE1 0" in path.read_text())==(face!=0)
                ids=path.read_text().split("EXTRA1 ")[1].split()[:3]
                assert ids[0]=={0:"classic",2:"clasica_renovada/faces",3:"orosi_geometrica/faces"}[face]
                assert ids[2]=={0:"jade",2:"linen",3:"slate"}[table]
                assert ids[1]==("jade" if back==0 else "clasica_renovada/"+sorted((Path(exe).parent/"Assets/packs/clasica_renovada/backs").glob("*.png"))[back-2].stem)
            # Cancel must leave the profile choices unchanged.
            before=path.read_bytes()
            u.PostMessageW(h,0x100,0x71,0);d=dialog("Table studio")
            send(u.GetDlgItem(d,301),0x14e,3,0);send(d,0x111,2,0)
            assert before==path.read_bytes()
            # Select deterministic seed including the zero boundary.
            u.PostMessageW(h,0x100,0x72,0);d=dialog("Numbered deal")
            entry=until(lambda:u.GetDlgItem(d,320))
            initial=next(line.split()[3] for line in path.read_text().splitlines() if line.startswith("OROSI1 2 "))
            buf=c.create_unicode_buffer(32)
            def edit_value():
                send(entry,0xd,32,c.addressof(buf))
                return buf.value
            until(lambda:edit_value()==initial)
            new_seed=c.create_unicode_buffer("0")
            assert send(entry,0xc,0,c.addressof(new_seed))
            assert edit_value()=="0",edit_value()
            assert u.PostMessageW(d,0x111,1,0)
            time.sleep(.6)
            until(lambda: p.poll() is not None or "OROSI1 2 0 0 " in path.read_text())
            assert p.poll() is None,p.returncode
            time.sleep(.35)
            fields=path.read_text().split()
            # FreeCell is the third slot in the profile.
            states=[fields[i:i+7] for i,k in enumerate(fields) if k=="OROSI1"]
            assert any(s[1]=="2" and s[3]=="0" for s in states),states
            u.PostMessageW(h,0x100,0x70,0)
            guide=dialog("Table guide")
            selector=until(lambda:u.GetDlgItem(guide,330))
            until(lambda:send(selector,0x147,0,0)==2)
            profile_before_practice=path.read_bytes()
            sequences=[[(0,1),(0,2),(3,),(4,2)],[(1,0),(1,0),(2,0)],
                       [(0,1),(0,2),(1,3),(4,2)],[(2,1),(0,),(4,),(3,5)],
                       [(1,),(2,),(3,),(4,),(5,)]]
            def label(d,id):
                buf=c.create_unicode_buffer(256)
                send(u.GetDlgItem(d,id),0xd,256,c.addressof(buf))
                return buf.value
            for game in range(5):
                send(selector,0x14e,game,0)
                send(guide,0x111,(1<<16)|330,selector)
                strategies=[[(0,1),(2,0),(2,3)],[(0,1),(1,3),(1,3)],
                            [(0,1),(2,0),(1,2)],[(2,1),(0,4),(3,5)],
                            [(1,),(2,),(4,),(3,)]]
                why=[["landing place","whole run","frees the column"],
                     ["Matching suits","keeping the run intact","frees column"],
                     ["free cell available","exposes a black six","stays mobile"],
                     ["neighbors","stock card","kept a partner"],
                     ["no follow-up","reveals","bridges","without a draw"]]
                for command,sequence,endings in (
                    (339,sequences[game],[(2,"2♠"),(3,"(13)"),(2,"2♠"),(3,"Empty"),(0,"A♠")]),
                    (340,strategies[game],[(3,"A♠"),(3,"5♠"),(2,"4♠"),(5,"Empty"),(0,"2♠")])):
                    u.PostMessageW(guide,0x111,command,0)
                    practice=dialog("Guided practice")
                    def press(index):
                        button=u.GetDlgItem(practice,360+index)
                        send(button,0xf5,0,0)
                    until(lambda:"Move 1 of" in label(practice,351))
                    wrong=next(i for i in range(4) if i not in sequence[0])
                    press(wrong)
                    assert "Try the outlined pile" in label(practice,352)
                    for i in sequence[0]:press(i)
                    assert "Move 2 of" in label(practice,351)
                    send(practice,0x111,353,0)
                    for k,step in enumerate(sequence):
                        assert f"Move {k+1} of {len(sequence)}" in label(practice,351)
                        if command==340:
                            reason=label(practice,354)
                            assert why[game][k] in reason,(game,k,reason)
                        for i in step:press(i)
                    assert "Practice complete" in label(practice,351)
                    final_pile,visible=endings[game]
                    assert visible in label(practice,360+final_pile)
                    send(practice,0x111,353,0)
                    for i in sequence[0]:press(i)
                    send(practice,0x111,2,0)
                    assert path.read_bytes()==profile_before_practice
                correct=[1,0,1,0,1][game]
                response=c.create_unicode_buffer(128)
                for answer in (1-correct,correct):
                    send(guide,0x111,336+answer,0)
                    send(u.GetDlgItem(guide,338),0xd,128,c.addressof(response))
                    assert response.value.startswith("Legal move.")==(answer==correct)
                for page in range(4):
                    heading=c.create_unicode_buffer(128)
                    send(u.GetDlgItem(guide,331),0xd,128,c.addressof(heading))
                    assert heading.value.startswith(f"{page+1} of 4"), heading.value
                    if page<3:send(guide,0x111,335,0)
            send(guide,0x111,1,0)
            print("Ten guided boards: 20 basic moves and 16 strategy moves with explanations, wrong choices, replay, partial exit and unchanged profile verified.")
            cw=min(95,(width-52)/8.65,(height-170)/3.5)
            step=min(cw*1.18,(width-52-cw)/7);left=(width-7*step-cw)/2
            y=103+cw*1.39+20;dy=min(24,(height-72-y-cw*1.39)/6)
            point=pos(left+cw/2,y+6*dy+15)
            samples=[]
            for i in range(36):
                start=time.perf_counter();send(h,0x201,1,point);send(h,0x202,0,point);paint()
                if i>=6:samples.append(ms(start))
            report("selection or deselection",samples)
            releases=[]
            for col in range(4):
                source=pos(left+(col*step)+cw/2,y+6*dy+15)
                target=pos(left+(col*step)+cw/2,125)
                send(h,0x201,1,source);send(h,0x200,1,target);paint()
                start=time.perf_counter();send(h,0x202,0,target);paint();releases.append(ms(start))
                time.sleep(.28)
            fields=path.read_text().split()
            assert any(fields[i+1]=="2" and fields[i+4]=="4" for i,k in enumerate(fields) if k=="OROSI1")
            report("valid release to first rendered board",releases)
            # Validate that the native records list exposes all five games.
            click(55,36)
            u.PostMessageW(h,0x201,1,pos(90,height-32))
            u.PostMessageW(h,0x202,0,pos(90,height-32))
            d=dialog("Collection records")
            until(lambda:send(u.GetDlgItem(d,321),0x1004,0,0)==5)
            selector=until(lambda:u.GetDlgItem(d,323))
            assert send(selector,0x146,0,0)==4
            for selection in (1,2,3,0):
                send(selector,0x14e,selection,0);send(d,0x111,(1<<16)|323,selector)
                assert send(u.GetDlgItem(d,321),0x1004,0,0)==5
                header=send(u.GetDlgItem(d,321),0x101f,0,0)
                assert send(header,0x1200,0,0)==8
            print("All difficulty filters and best-time column verified.")
            send(d,0x111,1,0)
            time.sleep(.2)
            click(48+2*((width-86)/3+15),172)
            time.sleep(.3)
            mem=Memory();mem.cb=c.sizeof(mem)
            assert c.windll.psapi.GetProcessMemoryInfo(w.HANDLE(int(p._handle)),c.byref(mem),mem.cb)
            print(f"resident={mem.resident/1048576:.2f} MiB private={mem.private/1048576:.2f} MiB")
        finally:
            if h and p.poll() is None:u.PostMessageW(h,0x10,0,0)
            try:p.wait(timeout=2)
            except subprocess.TimeoutExpired:p.kill();p.wait()
        stats=defaultdict(list)
        for line in (Path(tmp)/"timings.tsv").read_text().splitlines():
            key,value=line.split();stats[key].append(float(value))
        assert len(stats["asset_ms"])==5
        print("Asset publication ms (initial, first engraving, first geometric, back/table only, Studio reload):",
              ", ".join(f"{v:.2f}" for v in stats["asset_ms"]))
        for key in sorted(stats):report(key,stats[key])

if __name__=="__main__":run(str(Path(sys.argv[1]).resolve()))

