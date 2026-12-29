"""CUDA discovery for the packaged Fast server. Only the Windows driver is queried."""
import ctypes as C
import os
import stat
import struct
from pathlib import Path
from uuid import UUID


_CUDA_DLLS = ("cudart64_13.dll", "cublas64_13.dll", "cublasLt64_13.dll")


def _x64_dll(path):
    """Mirror setup_downloader.cpp's x64Image without loading the DLL."""
    try:
        info = path.lstat()
        if (not stat.S_ISREG(info.st_mode) or
                getattr(info, "st_file_attributes", 0) & stat.FILE_ATTRIBUTE_REPARSE_POINT):
            return False
        with path.open("rb") as stream:
            dos = stream.read(64)
            if len(dos) != 64 or dos[:2] != b"MZ":
                return False
            offset, = struct.unpack_from("<i", dos, 60)
            if offset < 64:
                return False
            stream.seek(offset)
            nt = stream.read(24 + 240)  # Signature, COFF header, PE32+ optional header
            if len(nt) != 264 or nt[:4] != b"PE\0\0":
                return False
            machine, count = struct.unpack_from("<HH", nt, 4)
            optional_size, flags, magic = struct.unpack_from("<HHH", nt, 20)
            if (machine != 0x8664 or not 1 <= count <= 96 or optional_size != 240
                    or not flags & 0x2000 or magic != 0x20B):
                return False
            for _ in range(count):
                section = stream.read(40)
                if len(section) != 40:
                    return False
                size, start = struct.unpack_from("<II", section, 16)
                if start + size > info.st_size:
                    return False
        return True
    except OSError:
        return False


def _invalid_cuda_dll(folder):
    """Return the first malformed or unreadable candidate, allowing absent DLLs."""
    for name in _CUDA_DLLS:
        path = folder / name
        try:
            path.lstat()
        except FileNotFoundError:
            continue
        except OSError:
            return path
        if not _x64_dll(path):
            return path
    return None


def dll_folders(engine, toolkit_root):
    # CDLL searches the loaded DLL's own directory even when it is absent
    # from AddDllDirectory. Check it before accepting a managed toolkit.
    invalid = _invalid_cuda_dll(engine)
    if invalid is not None:
        raise RuntimeError(f"Invalid or unreadable CUDA DLL beside the engine: {invalid}")
    cuda = os.environ.get("CUDA_PATH")
    if cuda and Path(cuda).is_absolute():
        managed = Path(cuda) / "bin" / "x64"
        if all(_x64_dll(managed / name) for name in _CUDA_DLLS):
            # AddDllDirectory has no ordering guarantee. Use a single directory.
            return [managed]
    roots = sorted(toolkit_root.glob("v*"), reverse=True)
    if cuda and Path(cuda).is_absolute():
        roots.insert(0, Path(cuda))
    # Keep partial installs usable, but never register a directory containing
    # a broken CUDA DLL that could shadow a valid copy from another Toolkit.
    folders = [engine]
    for root in roots:
        for folder in (root / "bin/x64", root / "bin"):
            if _invalid_cuda_dll(folder) is None:
                folders.append(folder)
    return folders


def default_device():
    """Respect CUDA visibility and choose the largest supported visible GPU."""
    driver = C.WinDLL("nvcuda.dll", winmode=0x800)
    count = C.c_int()
    if driver.cuInit(0) or driver.cuDeviceGetCount(C.byref(count)):
        raise RuntimeError("Cannot enumerate CUDA devices")
    best, largest = None, -1
    for ordinal in range(count.value):
        device, major, minor = C.c_int(), C.c_int(), C.c_int()
        size = C.c_size_t()
        if (driver.cuDeviceGet(C.byref(device), ordinal) or
                driver.cuDeviceComputeCapability(C.byref(major), C.byref(minor), device) or
                driver.cuDeviceTotalMem_v2(C.byref(size), device)):
            continue
        if major.value < 12 and (major.value, minor.value) not in {(7, 5), (8, 6), (8, 9)}:
            continue
        if size.value > largest:  # Keep the first visible device on ties.
            best, largest = ordinal, size.value
    if best is None:
        raise RuntimeError("No supported CUDA GPU. Select Vulkan in setup.")
    return best


def bound_device_uuid():
    """Read the engine's current context on the creating thread, after CUDA filtering."""
    driver = C.WinDLL("nvcuda.dll", winmode=0x800)
    device, raw = C.c_int(), C.create_string_buffer(16)
    if driver.cuCtxGetDevice(C.byref(device)) or driver.cuDeviceGetUuid(raw, device):
        raise RuntimeError("Cannot query the active CUDA device")
    return "GPU-" + str(UUID(bytes=raw.raw))
