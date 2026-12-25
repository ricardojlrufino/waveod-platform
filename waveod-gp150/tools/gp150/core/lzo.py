"""LZO1X for the HTFW payload.

Valeton packs GP-150 V1.1.1+ with miniLZO's lzo1x_1_compress. The system liblzo2 runs the same
algorithm, and on GP-150 V1.1.1 its output is byte-identical to the stream in the official file,
so a rebuilt image can be produced on Linux/macOS without Valeton Suite's minilzo_plugin.dll.

liblzo2 is required (Debian/Ubuntu: apt install liblzo2-2).
"""
import ctypes
import ctypes.util

_lib = None


def _load():
    global _lib
    if _lib is None:
        for name in (ctypes.util.find_library('lzo2'), 'liblzo2.so.2', 'liblzo2.dylib', 'lzo2.dll'):
            if not name:
                continue
            try:
                _lib = ctypes.CDLL(name)
                break
            except OSError:
                continue
        else:
            _lib = False
    return _lib or None


def available():
    return _load() is not None


def compress(data):
    lib = _load()
    if lib is None:
        raise RuntimeError('liblzo2 not found: install it (apt install liblzo2-2) to rebuild a packed image')
    data = bytes(data)
    cap = len(data) + len(data) // 16 + 64 + 3
    dst = ctypes.create_string_buffer(cap)
    n = ctypes.c_size_t(cap)
    wrk = ctypes.create_string_buffer(16384 * ctypes.sizeof(ctypes.c_void_p))   # LZO1X_1_MEM_COMPRESS
    r = lib.lzo1x_1_compress(data, ctypes.c_size_t(len(data)), dst, ctypes.byref(n), wrk)
    if r != 0:
        raise RuntimeError('lzo1x_1_compress returned %d' % r)
    return dst.raw[:n.value]


def decompress(data, out_len):
    lib = _load()
    if lib is not None:
        dst = ctypes.create_string_buffer(out_len)
        n = ctypes.c_size_t(out_len)
        r = lib.lzo1x_decompress_safe(bytes(data), ctypes.c_size_t(len(data)), dst, ctypes.byref(n), None)
        if r != 0:
            raise RuntimeError('lzo1x_decompress_safe returned %d' % r)
        return dst.raw[:n.value]
    raise RuntimeError('liblzo2 is required (Debian/Ubuntu: apt install liblzo2-2)')
