"""Time synchronous Win32 client redraws in a disposable FreeCell session."""
import ctypes as c
from ctypes import wintypes as w
import os
from pathlib import Path
import statistics
import subprocess
import sys
import tempfile
import time

u = c.windll.user32
u.FindWindowW.argtypes = [w.LPCWSTR, w.LPCWSTR]
u.FindWindowW.restype = w.HWND
u.SendMessageW.argtypes = [w.HWND, w.UINT, w.WPARAM, w.LPARAM]
u.SendMessageW.restype = c.c_ssize_t
u.SetProcessDpiAwarenessContext(c.c_void_p(-4))

def measure(hwnd, moving, pos):
    samples = []
    for i in range(35):
        start = time.perf_counter()
        if moving=="focus":
            u.SendMessageW(hwnd,0x100,9,0)
        elif moving:
            u.SendMessageW(hwnd, 0x200, 1, pos(110+i%15, 210+i%12))
        u.InvalidateRect(hwnd, None, False)
        u.SendMessageW(hwnd, 0xF, 0, 0)
        samples.append((time.perf_counter()-start)*1000)
    samples=sorted(samples[5:])
    return f"median={statistics.median(samples):.2f} ms p95={samples[28]:.2f} ms"

def run(exe):
    with tempfile.TemporaryDirectory(prefix="OrosiBench-") as profile:
        proc=subprocess.Popen([exe],env=dict(os.environ,OROSI_SOLITAIRE_PROFILE=profile))
        hwnd=None
        try:
            for _ in range(120):
                candidate=u.FindWindowW("OrosiSolitaireCollection",None)
                pid=w.DWORD()
                if candidate:
                    u.GetWindowThreadProcessId(w.HWND(candidate),c.byref(pid))
                if pid.value==proc.pid:
                    hwnd=w.HWND(candidate)
                    break
                time.sleep(.05)
            if not hwnd:
                raise RuntimeError("Close other instances before timing")
            u.SetWindowPos(hwnd,None,40,40,1100,800,4)
            time.sleep(.5)
            rect=w.RECT()
            u.GetClientRect(hwnd,c.byref(rect))
            scale=min(rect.right/880,rect.bottom/635)
            width,height=rect.right/scale,rect.bottom/scale
            def pos(x,y):return int(x*scale)|(int(y*scale)<<16)
            def click(x,y):
                u.SendMessageW(hwnd,0x201,1,pos(x,y))
                u.SendMessageW(hwnd,0x202,0,pos(x,y))
                time.sleep(.35)
            print(f"Client {rect.right}x{rect.bottom}; 30 warmed samples per phase.")
            selection_only=sys.argv[2:]==["--selection"]
            if not selection_only:print("Home",measure(hwnd,False,pos))
            click(230,104)
            click(48+2*((width-86)/3+15),172)
            saved=(Path(profile)/"library.dat").read_text().split()
            if saved[1]!="7":raise AssertionError("Daily FreeCell not active")
            if not selection_only:
                print("FreeCell",measure(hwnd,False,pos))
                print("Focus change",measure(hwnd,"focus",pos))
            cw=min(95,(width-52)/8.65,(height-170)/3.5)
            step=min(cw*1.18,(width-52-cw)/7)
            left=(width-7*step-cw)/2
            y=103+cw*1.39+20
            dy=min(24,(height-72-y-cw*1.39)/6)
            if selection_only:
                point=pos(left+cw/2,y+6*dy+15)
                samples=[]
                for _ in range(35):
                    start=time.perf_counter()
                    u.SendMessageW(hwnd,0x201,1,point)
                    u.SendMessageW(hwnd,0x202,0,point)
                    u.SendMessageW(hwnd,0xf,0,0)
                    samples.append((time.perf_counter()-start)*1000)
                samples=sorted(samples[5:])
                print(f"Select/deselect median={statistics.median(samples):.2f} ms p95={samples[28]:.2f} ms")
                return
            u.SendMessageW(hwnd,0x201,1,pos(left+cw/2,y+6*dy+15))
            print("Drag",measure(hwnd,True,pos))
            u.SendMessageW(hwnd,0x202,0,pos(left+cw/2,125))
            save=(Path(profile)/"library.dat").read_text().split()
            if save[save.index("OROSI1")+4]!="1":raise AssertionError("Drag did not move a card")
        finally:
            if hwnd:u.SendMessageW(hwnd,0x10,0,0)
            elif proc.poll() is None:proc.terminate()
            proc.wait(timeout=10)
if __name__=="__main__":run(str(Path(sys.argv[1]).resolve()))

