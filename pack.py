# Everything the program carries inside itself: pack.py <Plugins/MarketPricer folder of a plugin release> <out folder> [a Farm Counter folder [a folder with pictures of runes [a Resources folder with pictures]], for a copy of your own]
import sys, os, struct
from PIL import Image, ImageDraw
here = os.path.dirname(os.path.abspath(__file__))
price, out = sys.argv[1:3]
rd = lambda *p: open(os.path.join(*p), 'rb').read()
files = {}
for f in sorted(os.listdir(os.path.join(here, 'data'))): files['data/' + f] = rd(here, 'data', f)
files['data/third_party.txt'] = rd(here, 'THIRD_PARTY.txt')
files['Plugins/MarketPricer/MarketPricer.dll'] = rd(price, 'MarketPricer.dll')
for f in sorted(os.listdir(os.path.join(price, 'data'))): files['Plugins/MarketPricer/data/' + f] = rd(price, 'data', f)
def say(dll, change):   # the texts that speak of Fixer; the packed copy only
    for old, new in change.items():
        old, new = old.encode(), new.encode()
        assert files[dll].count(old) == 1 and len(new) <= len(old), old
        files[dll] = files[dll].replace(old, new.ljust(len(old)))
say('Plugins/MarketPricer/MarketPricer.dll', {
    'Price source and league are chosen in Settings -> Prices (host); this plugin follows that choice.': 'Prices come from poe.ninja. The league is the one chosen in the Market tab.',
    'while the Fixer menu is open (so it can still be dragged or collapsed) or while the window is out of the game (its gear menu).': 'while this window is open, so it can still be dragged or collapsed.',
    'Price Service (host):': 'Price list:'})
if len(sys.argv) > 3:   # it has no licence: never in a copy that others get
    files['Plugins/FarmCounter/FarmCounter.dll'] = rd(sys.argv[3], 'FarmCounter.dll')
    say('Plugins/FarmCounter/FarmCounter.dll', {
        'League is configured in POEFixer Settings.': 'Set the league under Prices, Market tab.',
        'Check that the disk has free space and that the plugin folder is writable, then save the price again.': 'Check that the disk has free space, then save the price again.',
        'Check the plugin folder is writable.': 'Check the disk has free space.'})
for sub in ('runes', 'ui') if len(sys.argv) > 4 else ():
    for f in sorted(os.listdir(os.path.join(sys.argv[4], sub))): files['Resources/runeshape/%s/%s' % (sub, f)] = rd(sys.argv[4], sub, f)
if len(sys.argv) > 5:   # the pictures the Farm Counter draws: items, monsters, currency
    for d, _, fs in os.walk(sys.argv[5]):
        for f in sorted(fs): files['Resources/' + os.path.relpath(os.path.join(d, f), sys.argv[5]).replace(os.sep, '/')] = rd(d, f)
os.makedirs(out, exist_ok=True)
with open(os.path.join(out, 'pack.bin'), 'wb') as f:
    f.write(struct.pack('<I', len(files)))
    for name, data in files.items(): n = name.encode(); f.write(struct.pack('<II', len(n), len(data)) + n + data)
# the icon: a cut gem on a dark tile
S = 1024; im = Image.new('RGBA', (S, S)); d = ImageDraw.Draw(im)
d.rounded_rectangle((24, 24, S-24, S-24), 230, fill=(21, 24, 31, 255), outline=(58, 62, 74, 255), width=14)
a, b, c, e = (330, 300), (694, 300), (836, 470), (188, 470); m1, m2, low = (400, 470), (624, 470), (512, 800); top = (512, 300)
for pts, col in (((a, top, m1), (255, 222, 140)), ((a, m1, e), (240, 190, 90)), ((top, m1, m2), (255, 238, 184)), ((top, b, m2), (246, 204, 112)), ((b, c, m2), (222, 164, 62)),
                 ((e, m1, low), (222, 164, 62)), ((m1, m2, low), (246, 200, 104)), ((m2, c, low), (190, 130, 40))): d.polygon(pts, fill=col + (255,))
im.save(os.path.join(out, 'app.ico'), sizes=[(s, s) for s in (16, 20, 24, 32, 40, 48, 64, 128, 256)])
im.resize((256, 256), Image.LANCZOS).save(os.path.join(out, 'app.png'))
print(len(files), 'files,', os.path.getsize(os.path.join(out, 'pack.bin')), 'bytes')
