import sys
from PIL import Image
from winutils import find_splat_window

hwnd, rect = find_splat_window()
img = ImageGrab = None
from PIL import ImageGrab
img = ImageGrab.grab(bbox=rect)
img.save(sys.argv[1])
print("saved", sys.argv[1], img.size)
