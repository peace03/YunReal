"""Starts Edge headless on a separate, never-displayed Windows desktop with a pre-created absolute profile folder.
Any window or dialog Edge might open belongs to that desktop, so it cannot appear on the interactive one."""
import ctypes, os, shutil, subprocess, tempfile, time
from ctypes import wintypes as w
EDGE = r"C:\Program Files (x86)\Microsoft\Edge\Application\msedge.exe"
u32, k32 = ctypes.WinDLL("user32", use_last_error=True), ctypes.WinDLL("kernel32", use_last_error=True)
class SI(ctypes.Structure):
    _fields_ = [("cb", w.DWORD), ("r", w.LPWSTR), ("desk", w.LPWSTR), ("title", w.LPWSTR), *[(n, w.DWORD) for n in ("x", "y", "xs", "ys", "xc", "yc", "fill", "flags")],
                ("show", w.WORD), ("cb2", w.WORD), ("r2", ctypes.c_void_p), ("i", w.HANDLE), ("o", w.HANDLE), ("e", w.HANDLE)]
class PI(ctypes.Structure): _fields_ = [("p", w.HANDLE), ("t", w.HANDLE), ("pid", w.DWORD), ("tid", w.DWORD)]
u32.CreateDesktopW.restype = w.HANDLE; u32.CreateDesktopW.argtypes = [w.LPCWSTR, ctypes.c_void_p, ctypes.c_void_p, w.DWORD, w.DWORD, ctypes.c_void_p]
k32.CreateJobObjectW.restype = w.HANDLE; k32.CreateJobObjectW.argtypes = [ctypes.c_void_p, w.LPCWSTR]
k32.AssignProcessToJobObject.argtypes = [w.HANDLE, w.HANDLE]; k32.TerminateJobObject.argtypes = [w.HANDLE, w.UINT]; k32.ResumeThread.argtypes = [w.HANDLE]
k32.QueryInformationJobObject.argtypes = [w.HANDLE, ctypes.c_int, ctypes.c_void_p, w.DWORD, ctypes.c_void_p]
class HiddenEdge:
    def __init__(self, port, extra=()):
        self.profile = os.path.abspath(tempfile.mkdtemp(prefix="yr_edge_"))
        assert os.path.isabs(self.profile) and os.path.isdir(self.profile)
        with open(os.path.join(self.profile, "probe"), "w") as f: f.write("x")
        os.remove(os.path.join(self.profile, "probe"))
        name = f"yr_hidden_{os.getpid()}"; self.desk = u32.CreateDesktopW(name, None, None, 0, 0x10000000, None)
        if not self.desk: raise OSError("CreateDesktop failed; refusing to start the browser on the visible desktop")
        cmd = subprocess.list2cmdline([EDGE, "--headless=new", f"--remote-debugging-port={port}", f"--user-data-dir={self.profile}", "--no-first-run",
            "--no-default-browser-check", "--mute-audio", "--window-size=1920,1080", "--hide-scrollbars", "--force-device-scale-factor=1", "--noerrdialogs", "--disable-extensions", *extra, "about:blank"])
        si = SI(); si.cb = ctypes.sizeof(SI); si.desk = "WinSta0\\" + name; pi = PI(); self.job = k32.CreateJobObjectW(None, None)
        if not k32.CreateProcessW(EDGE, ctypes.create_unicode_buffer(cmd), None, None, False, 0x08000004, None, None, ctypes.byref(si), ctypes.byref(pi)):
            raise ctypes.WinError(ctypes.get_last_error())
        k32.AssignProcessToJobObject(self.job, pi.p); k32.ResumeThread(pi.t); self.pid = pi.pid
    def pids(self):
        b = (ctypes.c_byte * 8192)(); k32.QueryInformationJobObject(self.job, 3, b, 8192, None)
        n = ctypes.cast(b, ctypes.POINTER(w.DWORD))[1]; a = ctypes.cast(ctypes.addressof(b) + 8, ctypes.POINTER(ctypes.c_size_t)); return [a[i] for i in range(n)]
    def windows(self, visible_desktop=True):
        mine, hits = set(self.pids()), []
        def cb(h, _):
            p = w.DWORD(); u32.GetWindowThreadProcessId(w.HWND(h), ctypes.byref(p))
            if p.value in mine: hits.append((h, bool(u32.IsWindowVisible(w.HWND(h)))))
            return True
        T = ctypes.WINFUNCTYPE(w.BOOL, w.HWND, w.LPARAM)(cb)
        if visible_desktop: u32.EnumWindows(T, 0)
        else: u32.EnumDesktopWindows(w.HANDLE(self.desk), T, 0)
        return hits
    def close(self):
        k32.TerminateJobObject(self.job, 0); u32.CloseDesktop(w.HANDLE(self.desk))
        for _ in range(20):
            shutil.rmtree(self.profile, ignore_errors=True)
            if not os.path.exists(self.profile): break
            time.sleep(.3)
