"""List DXGI adapters with their LUIDs (to map GPU perf-counter luid_* names to cards)."""
import ctypes, ctypes.wintypes as wt

class GUID(ctypes.Structure):
    _fields_ = [("a", ctypes.c_ulong), ("b", ctypes.c_ushort), ("c", ctypes.c_ushort), ("d", ctypes.c_ubyte * 8)]

class DESC1(ctypes.Structure):
    _fields_ = [("Description", ctypes.c_wchar * 128), ("VendorId", ctypes.c_uint), ("DeviceId", ctypes.c_uint),
                ("SubSysId", ctypes.c_uint), ("Revision", ctypes.c_uint), ("DedicatedVideoMemory", ctypes.c_size_t),
                ("DedicatedSystemMemory", ctypes.c_size_t), ("SharedSystemMemory", ctypes.c_size_t),
                ("LuidLow", ctypes.c_ulong), ("LuidHigh", ctypes.c_long), ("Flags", ctypes.c_uint)]

IID_IDXGIFactory1 = GUID(0x770aae78, 0xf26f, 0x4dba, (ctypes.c_ubyte * 8)(0xa8, 0x29, 0x25, 0x3c, 0x83, 0xd1, 0xb3, 0x87))
dxgi = ctypes.WinDLL("dxgi")
f = ctypes.c_void_p()
assert dxgi.CreateDXGIFactory1(ctypes.byref(IID_IDXGIFactory1), ctypes.byref(f)) == 0

def method(obj, idx, *argtypes):
    vt = ctypes.cast(obj, ctypes.POINTER(ctypes.POINTER(ctypes.c_void_p))).contents
    return ctypes.WINFUNCTYPE(ctypes.c_long, ctypes.c_void_p, *argtypes)(vt[idx])

enum1 = method(f, 12, ctypes.c_uint, ctypes.POINTER(ctypes.c_void_p))   # IDXGIFactory1::EnumAdapters1
i = 0
while True:
    a = ctypes.c_void_p()
    if enum1(f, i, ctypes.byref(a)) != 0:
        break
    d = DESC1()
    method(a, 10, ctypes.POINTER(DESC1))(a, ctypes.byref(d))           # IDXGIAdapter1::GetDesc1
    print(f"adapter {i}: luid_0x{d.LuidHigh & 0xffffffff:08x}_0x{d.LuidLow:08x}  {d.Description}  "
          f"dedicated {d.DedicatedVideoMemory // 2**20} MB  vendor {d.VendorId:04x}")
    i += 1
