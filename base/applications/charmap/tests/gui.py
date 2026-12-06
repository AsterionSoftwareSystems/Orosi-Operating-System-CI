"""Drive the release executable in a private Windows station, clipboard and profile."""
import ctypes as c
from ctypes import wintypes as w
import os
import subprocess
import sys
import time
import uuid
import winreg

u = c.WinDLL('user32', use_last_error=True)
k = c.WinDLL('kernel32', use_last_error=True)
ptr = c.c_void_p
word = c.c_size_t
signed = c.c_ssize_t


def api(lib, name, result, *args):
    fn = getattr(lib, name)
    fn.restype = result
    fn.argtypes = args
    return fn


def required(result):
    if not result:
        raise c.WinError(c.get_last_error())
    return result


def until(fn, what, timeout=12):
    end = time.monotonic() + timeout
    while time.monotonic() < end:
        result = fn()
        if result:
            return result
        time.sleep(.035)
    raise AssertionError(what)


api(u,'CreateWindowStationW',ptr,w.LPCWSTR,w.DWORD,w.DWORD,ptr)
api(u,'SetProcessWindowStation',w.BOOL,ptr)
api(u,'CreateDesktopW',ptr,w.LPCWSTR,ptr,ptr,w.DWORD,w.DWORD,ptr)
api(u,'SetThreadDesktop',w.BOOL,ptr)
api(u,'GetDlgItem',ptr,ptr,c.c_int)
api(u,'GetWindowThreadProcessId',w.DWORD,ptr,c.POINTER(w.DWORD))
api(u,'SendMessageTimeoutW',signed,ptr,w.UINT,word,signed,w.UINT,w.UINT,c.POINTER(word))
api(u,'OpenClipboard',w.BOOL,ptr)
api(u,'GetClipboardData',ptr,w.UINT)
api(u,'IsClipboardFormatAvailable',w.BOOL,w.UINT)
api(k,'GlobalLock',ptr,ptr)
api(k,'GlobalUnlock',w.BOOL,ptr)
api(u,'PostMessageW',w.BOOL,ptr,w.UINT,word,signed)
api(u,'IsWindowEnabled',w.BOOL,ptr)
enum_cb = c.WINFUNCTYPE(w.BOOL,ptr,signed)
api(u,'EnumDesktopWindows',w.BOOL,ptr,enum_cb,signed)

api(u,'SetProcessDpiAwarenessContext',w.BOOL,ptr)
required(u.SetProcessDpiAwarenessContext(ptr(-4)))
profile = uuid.uuid4().hex
api(u,'GetProcessWindowStation',ptr)
api(u,'GetUserObjectInformationW',w.BOOL,ptr,c.c_int,ptr,w.DWORD,ptr)
def object_name(handle):
    buf=c.create_unicode_buffer(256)
    required(u.GetUserObjectInformationW(handle,2,buf,c.sizeof(buf),None))
    return buf.value
original_station=object_name(u.GetProcessWindowStation())
station = required(u.CreateWindowStationW(None,0,0x37f,None))
station_name=object_name(station)
assert station_name!=original_station and station_name.lower()!='winsta0'
required(u.SetProcessWindowStation(station))
desktop_name='Map'+profile
desktop = required(u.CreateDesktopW(desktop_name,None,None,0,0x1ff,None))
required(u.SetThreadDesktop(desktop))
class Startup(c.Structure):
    _fields_ = [('cb',w.DWORD),('reserved',w.LPWSTR),('desktop',w.LPWSTR),('title',w.LPWSTR),
                ('geometry',w.DWORD*8),('show',w.WORD),('reserved_size',w.WORD),
                ('reserved_ptr',ptr),('stdin',ptr),('stdout',ptr),('stderr',ptr)]

class ProcessInfo(c.Structure):
    _fields_ = [('process',ptr),('thread',ptr),('pid',w.DWORD),('tid',w.DWORD)]

api(k,'CreateProcessW',w.BOOL,w.LPCWSTR,w.LPWSTR,ptr,ptr,w.BOOL,w.DWORD,ptr,w.LPCWSTR,
    c.POINTER(Startup),c.POINTER(ProcessInfo))
api(k,'CloseHandle',w.BOOL,ptr)
api(k,'WaitForSingleObject',w.DWORD,ptr,w.DWORD)
api(k,'GetExitCodeProcess',w.BOOL,ptr,c.POINTER(w.DWORD))
api(k,'TerminateProcess',w.BOOL,ptr,w.UINT)

class Process:
    def __init__(self):
        si=Startup()
        si.cb=c.sizeof(si)
        si.desktop=station_name+'\\'+desktop_name
        pi=ProcessInfo()
        exe=os.path.abspath(sys.argv[1])
        required(k.CreateProcessW(exe,c.create_unicode_buffer(subprocess.list2cmdline([exe])),
            None,None,False,0,None,None,c.byref(si),c.byref(pi)))
        self.handle,self.pid=pi.process,pi.pid
        k.CloseHandle(pi.thread)
        self.exit_code=None

    def poll(self):
        if self.handle and k.WaitForSingleObject(self.handle,0)==0:
            code=w.DWORD()
            required(k.GetExitCodeProcess(self.handle,c.byref(code)))
            self.exit_code=code.value
            k.CloseHandle(self.handle)
            self.handle=None
        return self.exit_code

    def wait(self,timeout):
        if self.handle:
            assert k.WaitForSingleObject(self.handle,int(timeout*1000))==0,'Application shutdown timed out'
        return self.poll()

    def kill(self):
        if self.poll() is None:
            required(k.TerminateProcess(self.handle,1))

os.environ['OROSI_CHARMAP_PROFILE']=profile
profile_key = 'Software\\Orosi\\Character Map\\'+profile


def send(hwnd, msg, a=0, b=0):
    result = word()
    required(u.SendMessageTimeoutW(hwnd,msg,a,b,2,5000,c.byref(result)))
    return signed(result.value).value


class Map:
    def __enter__(self):
        self.p = Process()
        def find():
            status=self.p.poll()
            if status is not None:
                raise RuntimeError(f'Application exited during launch: {status:#x}')
            matches = []
            @enum_cb
            def visit(hwnd, unused):
                pid = w.DWORD()
                u.GetWindowThreadProcessId(hwnd,c.byref(pid))
                if pid.value == self.p.pid and u.GetDlgItem(hwnd,1003):
                    matches.append(hwnd)
                return True
            u.EnumDesktopWindows(desktop,visit,0)
            return next(iter(matches),None)
        try:
            self.h = until(find,'Main dialog failed to open')
            until(lambda:self.count()>0,'Font coverage empty')
        except BaseException:
            self.p.kill()
            self.p.wait(timeout=5)
            raise
        return self

    def __exit__(self,*exc):
        try:
            required(u.PostMessageW(self.h,0x10,0,0))
            assert self.p.wait(timeout=6)==0
        finally:
            if self.p.poll() is None:
                self.p.kill()
                self.p.wait(timeout=5)

    def item(self,id):
        return required(u.GetDlgItem(self.h,id))

    def count(self):
        return send(self.item(1003),0x1004)

    def text(self,id):
        buf = c.create_unicode_buffer(4096)
        send(self.item(id),0xD,len(buf),c.addressof(buf))
        return buf.value

    def click(self,id):
        send(self.item(id),0xF5)

    def edit(self,id,s):
        buf = c.create_unicode_buffer(s)
        send(self.item(id),0xC,0,c.addressof(buf))

    def combo(self,id,*,index=None,text=None):
        h = self.item(id)
        if text is not None:
            buf=c.create_unicode_buffer(text)
            index=send(h,0x158,-1,c.addressof(buf))
        assert index is not None and index>=0,(id,text)
        assert send(h,0x14e,index)==index
        send(self.h,0x111,id|(1<<16),h)

    def search(self,s,predicate):
        self.edit(1104,s)
        until(predicate,'Search failed for '+s)


def accessible_children(hwnd):
    ole = c.OleDLL('ole32')
    acc = c.OleDLL('oleacc')
    guid=(c.c_byte*16)()
    ole.CLSIDFromString('{618736E0-3C3D-11CF-810C-00AA00389B71}',c.byref(guid))
    iface=ptr()
    api(acc,'AccessibleObjectFromWindow',c.c_long,ptr,w.DWORD,ptr,c.POINTER(ptr))
    acc.AccessibleObjectFromWindow(hwnd,0xfffffffc,c.byref(guid),c.byref(iface))
    vtable=c.cast(iface,c.POINTER(c.POINTER(ptr))).contents
    try:
        count=c.c_long()
        hr=c.WINFUNCTYPE(c.c_long,ptr,c.POINTER(c.c_long))(vtable[8])(iface,c.byref(count))
        assert hr==0
        return count.value
    finally:
        c.WINFUNCTYPE(w.ULONG,ptr)(vtable[2])(iface)

try:
    with Map() as app:
        app.combo(1001,text='Segoe UI Emoji')
        assert app.count()>500
        assert accessible_children(app.item(1003))>0
        before=app.count()
        for dpi in (96,144,192,96):
            r=w.RECT(0,0,832*dpi//96,650*dpi//96)
            send(app.h,0x02e0,dpi|(dpi<<16),c.addressof(r))
            button=w.RECT()
            required(u.GetWindowRect(app.item(1005),c.byref(button)))
            assert button.right-button.left==80*dpi//96 and app.count()==before
        send(app.h,0x112,0x130)
        light=send(app.item(1003),0x1000)
        send(app.h,0x112,0x140)
        dark=send(app.item(1003),0x1000)
        assert light!=dark
        app.click(1017)
        app.search('U+1F600',lambda: app.count()==1 and 'GRINNING FACE' in app.text(202))
        assert app.text(1008)=='😀'
        app.click(1005)
        assert app.text(1004)=='😀'
        assert u.IsWindowEnabled(app.item(1006))
        app.click(1006)
        assert u.IsClipboardFormatAvailable(13)
        assert u.IsClipboardFormatAvailable(u.RegisterClipboardFormatW('Rich Text Format'))
        required(u.OpenClipboard(None))
        try:
            handle=required(u.GetClipboardData(13))
            locked=required(k.GlobalLock(handle))
            try:
                assert c.wstring_at(locked)=='😀'
            finally:
                k.GlobalUnlock(handle)
        finally:
            u.CloseClipboard()
        app.click(1103)
        app.combo(1102,index=1)
        assert app.count()==1
        app.combo(1102,index=2)
        assert app.count()==1
        app.combo(1102,index=0)
        app.search('GRINNING FACE',lambda:app.count()>=1 and 'GRINNING FACE' in app.text(202))
        app.search('FACE',lambda:app.count()>10)
        app.search('U+D800',lambda:app.count()==0)
        assert not u.IsWindowEnabled(app.item(1005))
        app.search('Emoticons',lambda:app.count()>10)
        app.search('Uppercase Letter',lambda:app.count()>0 and 'Lu Uppercase' in app.text(202))
        app.search('',lambda:app.count()>500)
        app.combo(1105,index=1)
        app.combo(1106,text='Emoticons')
        assert 10<app.count()<=80
        app.combo(1105,index=2)
        app.combo(1106,text='Lu')
        assert app.count()>0 and 'Lu Uppercase' in app.text(202)
        app.combo(1105,index=0)
        app.combo(1107,index=1)
        assert 0<app.count()<=256
    with Map() as app:
        assert send(app.item(1107),0x147)==1
        app.combo(1107,index=0)
        for scope in (1,2):
            app.combo(1102,index=scope)
            assert app.count()==1 and app.text(1008)=='😀'
        app.combo(1102,index=1)
        app.click(1103)
        assert app.count()==0
        app.combo(1102,index=0)
        app.combo(1001,text='Segoe UI')
        app.edit(1113,'0041')
        app.click(1114)
        assert app.text(1008)=='A' and app.count()>500
        required(u.PostMessageW(app.item(1003),0x100,0x27,0))
        until(lambda:app.text(1008)=='B','Arrow navigation failed')
        required(u.PostMessageW(app.item(1003),0x100,13,0))
        until(lambda:app.text(1004)=='B','Keyboard insertion failed')
        # A stale second instance must merge collections written by its peer.
        with Map() as peer:
            app.click(1103)
            peer.edit(1113,'0043')
            peer.click(1114)
            peer.click(1103)
            app.combo(1102,index=1)
            assert app.count()==2
        app.combo(1102,index=0)
        app.combo(1001,text='SimSun')
        app.search('U+4E00',lambda:app.count()==1)
        for group,sub in [(3,'001 ⼀'),(4,'ㄧ'),(5,'Y'),(6,'일'),(7,'い'),(8,'001 ⼀'),(9,'Level one kanji')]:
            app.combo(1105,index=group)
            app.combo(1106,text=sub)
            assert app.count()==1 and app.text(1008)=='一',(group,sub)
        app.combo(1105,index=0)
        app.combo(1001,text='SimSun-ExtB')
        app.search('U+20000',lambda:app.text(1008)=='𠀀')
        assert 'CJK UNIFIED IDEOGRAPH-20000' in app.text(202)
    print('Passed Unicode, CJK, rich clipboard, MSAA, themes, keyboard, profiles and restart.')
finally:
    try:
        winreg.DeleteKey(winreg.HKEY_CURRENT_USER,profile_key)
    except FileNotFoundError:
        pass
