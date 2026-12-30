"""Makes the client's data files from the RePoE export (mods.json, base_items.json): python make_data.py <export folder> <out folder>"""
import json, re, sys
src, out = sys.argv[1], sys.argv[2]
mods = json.load(open(src + '/mods.json', encoding='utf-8'))
bases = json.load(open(src + '/base_items.json', encoding='utf-8'))
NUM = re.compile(r'\((-?\d+(?:\.\d+)?)-(-?\d+(?:\.\d+)?)\)|(?<![\w.])(\d+(?:\.\d+)?)')
SCALES = [1, 0.01, 1 / 60, 0.1, 0.001, 1 / 6000, 0.5, 10, 100]

def plain(t):
    t = re.sub(r'\[([^\]|]+)\|([^\]]+)\]', r'\2', t)
    return re.sub(r'\[([^\]]+)\]', r'\1', t)

def fits(shown, stat):
    """The factor between a stat's range and the numbers the text shows, or None."""
    lo, hi = stat['min'], stat['max']
    for s in SCALES:
        for sign in (1, -1):
            f = s * sign
            tol = 0.0051 if s != 1 else 1e-6
            if (abs(lo * f - shown[0]) <= tol and abs(hi * f - shown[1]) <= tol) or (abs(hi * f - shown[0]) <= tol and abs(lo * f - shown[1]) <= tol):
                if lo or hi: return f
    return None

GEN = {'prefix': 1, 'suffix': 2}
rows, bad = [], 0
for mid, m in mods.items():
    if not m.get('text') or not m.get('stats') or m['domain'] in ('monster', 'area', 'chest'): continue
    left = list(range(len(m['stats']))); lines = []
    for text in plain(m['text']).split('\n'):
        used = []
        def put(match):
            shown = (float(match[1]), float(match[2])) if match[1] is not None else (float(match[3]),) * 2
            for i in left:
                f = fits(shown, m['stats'][i])
                if f is not None:
                    left.remove(i); used.append(i); return '{%d:%.6g}' % (i, f)
            return match[0]
        line = NUM.sub(put, text)
        if used: lines.append('%s\t%d\t%d\t%s' % (m['stats'][used[0]]['id'], used[0], used[1] if len(used) > 1 else -1, line))
        elif re.search(r'\(-?\d', text): bad += 1
        else: lines.append('%s\t%d\t%d\t%s' % (m['stats'][left[0] if left else 0]['id'], left[0] if left else 0, -1, line))
    rows.append('=%s\t%d\t%d' % (mid, GEN.get(m['generation_type'], 0), m['required_level'] or 0)); rows += lines
open(out + '/mods.txt', 'w', encoding='utf-8', newline='\n').write('\n'.join(rows) + '\n')
import os
known = {r[1:].split('\t')[0] for r in rows if r[0] == '='}; take = False   # what the export has no text for, written by hand
with open(out + '/mods.txt', 'a', encoding='utf-8', newline='\n') as f:
    for l in open(os.path.join(os.path.dirname(os.path.abspath(__file__)), 'mods_more.txt'), encoding='utf-8'):
        if l[0] == '=': take = l[1:].split('\t')[0] not in known
        if take: f.write(l)
b = []
for path, v in bases.items():
    if not v.get('name') or v.get('release_state') == 'unreleased': continue
    p = v.get('properties') or {}
    d = [int((p.get(k) or {}).get('max', 0)) if isinstance(p.get(k), dict) else int(p.get(k) or 0) for k in ('armour', 'evasion', 'energy_shield', 'ward')]
    b.append('\t'.join([path, v['name'], str((v.get('requirements') or {}).get('level') or 0), *map(str, d)]))
open(out + '/items.txt', 'w', encoding='utf-8', newline='\n').write('\n'.join(b) + '\n')
print('mods', sum(r[0] == '=' for r in rows), 'lines', len(rows), 'lines without a match', bad, 'items', len(b))
# The art of a unique item -> its name. An art two items share tells nothing.
u = {}
for v in json.load(open(src + '/uniques.json', encoding='utf-8')).values():
    u.setdefault(re.sub(r'\.dds$', '', v['visual_identity']['dds_file'], flags=re.I).lower(), set()).add(v['name'])
one = sorted((a, next(iter(n))) for a, n in u.items() if len(n) == 1)
open(out + '/uniques.txt', 'w', encoding='utf-8', newline='\n').write(''.join('%s\t%s\n' % r for r in one + [('=', x) for x in sorted({x for n in u.values() for x in n} - {r[1] for r in one})]))   # '=': only a name
print('uniques', len(one))
