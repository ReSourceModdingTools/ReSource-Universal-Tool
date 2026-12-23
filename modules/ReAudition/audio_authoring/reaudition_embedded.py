"""Close the embedded editor cleanly when its Win32 host requests it."""

import ctypes as c
from ctypes import wintypes as w


def watch_host(root, parent, close, set_dormant):
    user = c.WinDLL("user32")
    user.IsWindow.argtypes = [w.HWND]
    user.IsWindow.restype = w.BOOL
    user.GetPropW.argtypes = [w.HWND, w.LPCWSTR]
    user.GetPropW.restype = w.HANDLE
    user.GetAncestor.argtypes = [w.HWND, w.UINT]
    user.GetAncestor.restype = w.HWND
    user.IsIconic.argtypes = [w.HWND]
    user.IsIconic.restype = w.BOOL
    owner = user.GetAncestor(parent, 2)  # GA_ROOT

    def poll():
        if not user.IsWindow(parent) or user.GetPropW(parent, "ReSource.EditorClosing"):
            close()
        else:
            dormant = bool(user.GetPropW(parent, "ReSource.EditorDormant") or user.IsIconic(owner))
            root.after(250 if dormant else 100, poll)
            set_dormant(dormant)

    root.after(100, poll)
