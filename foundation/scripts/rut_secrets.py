"""Secrets of the user in the Windows Credential Manager, where the user can also see and delete them.

A secret is never an argument of a program, never in a file of RUT and never in an answer or a log.
"""

import ctypes
from ctypes import wintypes

GENERIC, KEEP_ON_THIS_PC, NOT_FOUND = 1, 2, 1168


class _Credential(ctypes.Structure):
    _fields_ = [
        ('Flags', wintypes.DWORD), ('Type', wintypes.DWORD), ('TargetName', wintypes.LPWSTR), ('Comment', wintypes.LPWSTR),
        ('LastWritten', wintypes.FILETIME), ('BlobSize', wintypes.DWORD), ('Blob', ctypes.POINTER(ctypes.c_char)), ('Persist', wintypes.DWORD),
        ('AttributeCount', wintypes.DWORD), ('Attributes', ctypes.c_void_p), ('TargetAlias', wintypes.LPWSTR), ('UserName', wintypes.LPWSTR)]


def _api():
    api = ctypes.WinDLL('advapi32', use_last_error=True)
    api.CredWriteW.argtypes = [ctypes.POINTER(_Credential), wintypes.DWORD]
    api.CredReadW.argtypes = [wintypes.LPCWSTR, wintypes.DWORD, wintypes.DWORD, ctypes.POINTER(ctypes.POINTER(_Credential))]
    api.CredDeleteW.argtypes = [wintypes.LPCWSTR, wintypes.DWORD, wintypes.DWORD]
    api.CredFree.argtypes = [ctypes.c_void_p]
    return api


def save(name, secret):
    data = secret.encode('utf-8')
    blob = ctypes.create_string_buffer(data, len(data))
    row = _Credential(Type=GENERIC, TargetName=name, UserName='RUT', BlobSize=len(data), Blob=ctypes.cast(blob, ctypes.POINTER(ctypes.c_char)),
                      Persist=KEEP_ON_THIS_PC)
    if not _api().CredWriteW(ctypes.byref(row), 0):
        raise ctypes.WinError(ctypes.get_last_error())


def read(name):
    """The secret, or None when there is none with this name."""
    api, found = _api(), ctypes.POINTER(_Credential)()
    if not api.CredReadW(name, GENERIC, 0, ctypes.byref(found)):
        if ctypes.get_last_error() == NOT_FOUND:
            return None
        raise ctypes.WinError(ctypes.get_last_error())
    try:
        return ctypes.string_at(found.contents.Blob, found.contents.BlobSize).decode('utf-8')
    finally:
        api.CredFree(found)


def forget(name):
    """True when there was one."""
    if _api().CredDeleteW(name, GENERIC, 0):
        return True
    if ctypes.get_last_error() == NOT_FOUND:
        return False
    raise ctypes.WinError(ctypes.get_last_error())
