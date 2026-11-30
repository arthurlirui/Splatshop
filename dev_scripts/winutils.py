import ctypes
from ctypes import wintypes

user32 = ctypes.windll.user32

class RECT(ctypes.Structure):
    _fields_ = [("left", ctypes.c_long), ("top", ctypes.c_long),
                ("right", ctypes.c_long), ("bottom", ctypes.c_long)]

def find_splat_window():
    """Find the SplatEditor window by title prefix; returns (hwnd, rect) or None."""
    found = []
    @ctypes.WINFUNCTYPE(ctypes.c_bool, wintypes.HWND, wintypes.LPARAM)
    def enum_proc(hwnd, lparam):
        length = user32.GetWindowTextLengthW(hwnd)
        if length > 0:
            buf = ctypes.create_unicode_buffer(length + 1)
            user32.GetWindowTextW(hwnd, buf, length + 1)
            if buf.value.startswith("Splat Editor"):
                rect = RECT()
                user32.GetWindowRect(hwnd, ctypes.byref(rect))
                found.append((hwnd, (rect.left, rect.top, rect.right, rect.bottom)))
        return True
    user32.EnumWindows(enum_proc, 0)
    return found[0] if found else None

if __name__ == "__main__":
    r = find_splat_window()
    print(r if r else "window not found")
