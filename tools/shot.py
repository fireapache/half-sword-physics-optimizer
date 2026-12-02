"""Screenshot the primary screen, downscaled: python shot.py <out.png> [width]"""
import sys
from PIL import ImageGrab
img = ImageGrab.grab(all_screens=False)
w = int(sys.argv[2]) if len(sys.argv) > 2 else 1280
img = img.resize((w, int(img.height * w / img.width)))
img.save(sys.argv[1])
print(img.size)
