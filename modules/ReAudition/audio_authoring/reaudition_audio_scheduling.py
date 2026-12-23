"""Scoped Windows multimedia scheduling for the native preview pump thread."""

import ctypes as c


class AudioThreadScheduling:
    def __init__(self):
        self.handle = None
        self.avrt = None
        self.timer = None
        try:
            timer = c.WinDLL("winmm", winmode=0x800)
            timer.timeBeginPeriod.argtypes = [c.c_uint]
            timer.timeBeginPeriod.restype = c.c_uint
            timer.timeEndPeriod.argtypes = [c.c_uint]
            timer.timeEndPeriod.restype = c.c_uint
            if timer.timeBeginPeriod(1) == 0:
                self.timer = timer
            avrt = c.WinDLL("avrt", winmode=0x800)
            avrt.AvSetMmThreadCharacteristicsW.argtypes = [c.c_wchar_p, c.POINTER(c.c_ulong)]
            avrt.AvSetMmThreadCharacteristicsW.restype = c.c_void_p
            avrt.AvSetMmThreadPriority.argtypes = [c.c_void_p, c.c_int]
            avrt.AvSetMmThreadPriority.restype = c.c_int
            avrt.AvRevertMmThreadCharacteristics.argtypes = [c.c_void_p]
            avrt.AvRevertMmThreadCharacteristics.restype = c.c_int
            index = c.c_ulong()
            self.handle = avrt.AvSetMmThreadCharacteristicsW("Pro Audio", c.byref(index))
            if self.handle:
                self.avrt = avrt
                avrt.AvSetMmThreadPriority(self.handle, 1)  # AVRT_PRIORITY_HIGH
        except (OSError, AttributeError):
            pass  # Preview remains usable when multimedia scheduling is unavailable.

    def close(self):
        if self.handle:
            self.avrt.AvRevertMmThreadCharacteristics(self.handle)
            self.handle = None
        if self.timer:
            self.timer.timeEndPeriod(1)
            self.timer = None
