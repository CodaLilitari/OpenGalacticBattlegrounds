import csv, sys, re, collections
def load(p):
    rows=list(csv.DictReader(open(p), delimiter='\t'))
    return rows
def cls(d):
    m=re.match(r'([A-Za-z_][\w]*)::', d)
    return m.group(1) if m else None
a=load(sys.argv[1]); b=load(sys.argv[2])
na=collections.Counter(r['demangled'] for r in a); nb=collections.Counter(r['demangled'] for r in b)
sa=set(na); sb=set(nb)
print('A', sys.argv[1], len(a), 'unique', len(sa))
print('B', sys.argv[2], len(b), 'unique', len(sb))
print('shared demangled names', len(sa&sb), ' A-only', len(sa-sb), ' B-only', len(sb-sa))
ca=collections.Counter(cls(x) for x in sa); cb=collections.Counter(cls(x) for x in sb)
print('classes A', len([c for c in ca if c]), 'B', len([c for c in cb if c]), 'shared', len(set(ca)&set(cb)-{None}))
# per prefix families
fam=lambda s: (re.match(r'(RGE|TRIBE|TPanel|T[A-Z]\w*Panel|Tribe\w*AIModule|IDirect\w*|HDC|HWND)', s) or [None])[0] if s else None
for tag,S in (('A-only',sa-sb),('B-only',sb-sa),('shared',sa&sb)):
    cc=collections.Counter(cls(x) for x in S)
    print(tag, 'top classes:', ', '.join(f'{c}:{n}' for c,n in cc.most_common(25) if c))
