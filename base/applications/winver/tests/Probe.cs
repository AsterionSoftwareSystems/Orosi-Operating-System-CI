using System;
using System.Text;
using System.Diagnostics;
using System.Collections.Generic;
using System.Runtime.InteropServices;
using System.Threading;
public static class Probe {
    [DllImport("oleacc.dll")]
    static extern int AccessibleObjectFromWindow(IntPtr w, uint id, ref Guid iid,
                                                 [MarshalAs(UnmanagedType.IDispatch)] out object p);
    public static object Accessible(IntPtr w) {
        var iid = new Guid("618736e0-3c3d-11cf-810c-00aa00389b71");
        object p;
        int hr = AccessibleObjectFromWindow(w, 0xfffffffc, ref iid, out p);
        if (hr < 0)
            Marshal.ThrowExceptionForHR(hr);
        return p;
    }
    [DllImport("user32")]
    public static extern bool IsWindowVisible(IntPtr h);
    public delegate bool Visitor(IntPtr h, IntPtr arg);
    [StructLayout(LayoutKind.Sequential)]
    public struct Rect {
        public int left, top, right, bottom;
    }
    [DllImport("user32")]
    static extern bool EnumChildWindows(IntPtr h, Visitor cb, IntPtr a);
    [DllImport("user32")]
    static extern bool GetWindowRect(IntPtr h, out Rect r);
    [DllImport("user32", CharSet = CharSet.Unicode)]
    static extern int GetClassName(IntPtr h, StringBuilder b, int n);
    [DllImport("user32")]
    static extern int GetDlgCtrlID(IntPtr h);
    [DllImport("user32")]
    static extern uint GetDpiForWindow(IntPtr h);
    [DllImport("user32")]
    public static extern IntPtr SetThreadDpiAwarenessContext(IntPtr ctx);
    [DllImport("user32", CharSet = CharSet.Unicode)]
    static extern IntPtr SendMessageTimeout(IntPtr h, uint m, IntPtr a, StringBuilder b, uint flags,
                                            uint ms, out IntPtr result);
    [DllImport("user32")]
    public static extern bool PostMessage(IntPtr h, uint m, IntPtr a, IntPtr b);
    [DllImport("user32")]
    public static extern IntPtr GetDlgItem(IntPtr h, int id);
    public static string Text(IntPtr h) {
        var b = new StringBuilder(4096);
        IntPtr n;
        SendMessageTimeout(h, 13, (IntPtr)b.Capacity, b, 2, 500, out n);
        return b.ToString();
    }
    public static string[] Describe(IntPtr h) {
        var rows = new List<string>();
        Rect root;
        GetWindowRect(h, out root);
        rows.Add("Dialog " + (root.right - root.left) + "x" + (root.bottom - root.top) + " DPI " +
                 GetDpiForWindow(h) + " " + Text(h));
        EnumChildWindows(h, delegate(IntPtr c, IntPtr arg) {
            Rect r;
            GetWindowRect(c, out r);
            var b = new StringBuilder(80);
            GetClassName(c, b, 80);
            rows.Add(GetDlgCtrlID(c) + " " + b + " " + (r.left - root.left) + "," + (r.top - root.top) +
                     " " + (r.right - r.left) + "x" + (r.bottom - r.top) + " " + Text(c));
            return true;
        }, IntPtr.Zero);
        return rows.ToArray();
    }
    public static IntPtr Ready(Process p) {
        var timer = Stopwatch.StartNew();
        while (timer.ElapsedMilliseconds < 8000) {
            p.Refresh();
            if (p.HasExited)
                throw new Exception("early exit");
            var h = p.MainWindowHandle;
            if (h != IntPtr.Zero && GetDlgItem(h, 1) != IntPtr.Zero && Text(h).Length > 0)
                return h;
            Thread.Sleep(2);
        }
        throw new TimeoutException();
    }
}