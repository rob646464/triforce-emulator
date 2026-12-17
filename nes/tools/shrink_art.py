"""Downscale library art in place to at most 640 px on the long side.
Opaque images become JPEG (q90); images with real transparency stay PNG."""
import os, sys
from PIL import Image
before = after = 0; jpg = png = 0
for root, _, files in os.walk(sys.argv[1]):
    for f in files:
        p = os.path.join(root, f); before += os.path.getsize(p)
        im = Image.open(p); im.load()
        if max(im.size) > 640:
            k = 640 / max(im.size)
            im = im.convert("RGBA").resize((max(1, round(im.size[0]*k)), max(1, round(im.size[1]*k))), Image.LANCZOS)
        rgba = im.convert("RGBA")
        lo, hi = rgba.getchannel("A").getextrema()
        stem = os.path.splitext(p)[0]
        if lo >= 250:
            os.remove(p); out = stem + ".jpg"
            rgba.convert("RGB").save(out, quality=90, optimize=True, progressive=True); jpg += 1
        else:
            out = stem + ".png"
            rgba.save(out, optimize=True); png += 1
        after += os.path.getsize(out)
print(f"{jpg} jpeg, {png} png: {round(before/2**20)} MiB -> {round(after/2**20)} MiB")
