#!/usr/bin/env python3
"""Makes NXDrop's pictures and its spare font. make_assets.py LUCIDE_ICONS_FOLDER INTER.ttf
LUCIDE_ICONS_FOLDER: "icons" from the npm package lucide-static (ISC licence). INTER.ttf: the font Inter (SIL OFL).
Needs rsvg-convert, Pillow and fonttools. The results are kept in the project, so this only runs after a change."""
import io, os, subprocess, sys
from fontTools import subset
from PIL import Image
here = os.path.dirname(os.path.dirname(os.path.abspath(__file__))); out = os.path.join(here, 'romfs')
icons = """usb folder settings info file file-text file-archive file-image file-music file-video-camera package gamepad-2 check x
circle-check circle-x triangle-alert monitor download upload hard-drive chevron-right shield-check loader-circle folder-plus trash-2 copy
scissors clipboard-paste pencil rocket clock package-plus ban circle-help shield-alert smartphone
archive archive-restore radio-tower send user-round users history wifi save arrow-left-right eject""".split()
os.makedirs(out + '/icons', exist_ok=True)
def png(svg, w, h): return subprocess.run(['rsvg-convert', '-w', str(w), '-h', str(h)], input=svg.encode(), capture_output=True, check=True).stdout
for n in icons:
    s = open(f'{sys.argv[1]}/{n}.svg').read().replace('currentColor', '#ffffff')
    open(f'{out}/icons/{n}.png', 'wb').write(png(s, 72, 72))
for n, w, h in (('console', 510, 222), ('pc', 345, 240)):
    open(f'{out}/{n}.png', 'wb').write(png(open(f'{here}/assets/svg/{n}.svg').read(), w, h))
raw = png(open(here + '/assets/svg/appicon.svg').read(), 1024, 1024)
im = Image.open(io.BytesIO(raw)).convert('RGB').resize((256, 256), Image.LANCZOS)
im.save(here + '/assets/icon.jpg', quality=95, subsampling=0, progressive=False)
im.resize((144, 144), Image.LANCZOS).save(out + '/appicon.png')
o = subset.Options(); o.layout_features = []; o.hinting = False; o.name_IDs = [0, 1, 2, 13, 14]
f = subset.load_font(sys.argv[2], o); s = subset.Subsetter(o)
s.populate(unicodes=[*range(0x20, 0x250), *range(0x370, 0x530), *range(0x2010, 0x2070), 0x20AC, 0x2122, 0x2190, 0x2192, 0x25CF])
s.subset(f); subset.save_font(f, out + '/font.ttf', o)
print(sum(os.path.getsize(os.path.join(d, x)) for d, _, fs in os.walk(out) for x in fs) // 1024, 'KB')
