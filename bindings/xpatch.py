"""Zero-dependency ctypes wrapper around xpatch.dll / libxpatch.so."""

import ctypes
import os
import platform

class Options(ctypes.Structure):
    _fields_ = [("reloc", ctypes.c_int), ("anchored", ctypes.c_int), ("fuzzy", ctypes.c_int)]


def default_library_name():
    if platform.system() == "Windows":
        return "xpatch.dll"
    if platform.system() == "Darwin":
        return "libxpatch.dylib"
    return "libxpatch.so"


class XPatch:
    def __init__(self, library=None):
        if library is None:
            library = os.environ.get("XPATCH_LIBRARY", default_library_name())
        self.lib = ctypes.CDLL(str(library))
        self.lib.xpatch_diff_with.argtypes = [
            ctypes.c_char_p, ctypes.c_size_t, ctypes.c_char_p, ctypes.c_size_t,
            ctypes.POINTER(Options), ctypes.POINTER(ctypes.POINTER(ctypes.c_ubyte)),
            ctypes.POINTER(ctypes.c_size_t),
        ]
        self.lib.xpatch_diff_with.restype = ctypes.c_int
        self.lib.xpatch_apply_with.argtypes = self.lib.xpatch_diff_with.argtypes
        self.lib.xpatch_apply_with.restype = ctypes.c_int
        self.lib.xpatch_free.argtypes = [ctypes.c_void_p]
        self.lib.xpatch_last_error.restype = ctypes.c_char_p
        self.lib.xpatch_version.restype = ctypes.c_uint32

    def _error(self):
        return self.lib.xpatch_last_error().decode("utf-8", "replace")

    def _call(self, function, a, b, options):
        output = ctypes.POINTER(ctypes.c_ubyte)()
        size = ctypes.c_size_t()
        result = function(a, len(a), b, len(b), ctypes.byref(options),
                          ctypes.byref(output), ctypes.byref(size))
        if result != 0:
            raise RuntimeError(self._error())
        try:
            return ctypes.string_at(output, size.value)
        finally:
            self.lib.xpatch_free(output)

    def diff(self, old, new, reloc=False, anchored=False):
        return self._call(self.lib.xpatch_diff_with, old, new, Options(int(reloc), int(anchored), 0))

    def apply(self, old, patch, fuzzy=False):
        return self._call(self.lib.xpatch_apply_with, old, patch, Options(0, 0, int(fuzzy)))

    @property
    def version(self):
        value = self.lib.xpatch_version()
        return (value >> 16, value & 0xFFFF)
