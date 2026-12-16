"""aitables.py - name the AI script's action and fact functions.

The PC exe registers every AI script command at startup:

  AIExpert::defAction("acknowledge-event", 2, TAAcknowledgeEvent)
  AIExpert::defFact("unit-type-count", type, 1, TFUnitTypeCount)

so each call site pairs a script name with a function. The Mac build names
those functions (TA* actions, TF* facts) with their parameter types, and the
script name maps onto the function name: "acknowledge-event" becomes
TAAcknowledgeEvent (matched case-insensitively when the cases differ).

The call sites are read positionally from the pushes before each call: the
script name is pushed last; the function pointer is three pushes back for an
action and four for a fact (which takes one more argument). The values in
between are never recorded. A function registered under several script names
is a folded stub and gets none of them.

Output is the add format merge_add.py reads. A function the table already
names differently comes out as a "conflict:" row (a correction); a script
name with no Mac function comes out with no name at all, as an audit trail.
NAMES.tsv must already name AIExpert::defAction and AIExpert::defFact.

Usage: python -I aitables.py --pcrecomp DIR MAC_APP EXE FUNCTIONS.json NAMES.tsv -o out.tsv
"""
import argparse, collections, csv, json, os, re, sys

ADD_COLS = ['pc_address', 'demangled', 'mac_name', 'confidence', 'evidence', 'replaces', 'script_name']
DEFINERS = {'AIExpert::defAction': 'TA', 'AIExpert::defFact': 'TF'}


def camel(script):
    """acknowledge-event -> AcknowledgeEvent (first letter up, the rest as written)."""
    return ''.join(p[:1].upper() + p[1:] for p in re.split(r'[-_ ]', script) if p)


def read_cstring(img, base, va):
    """A short printable C string at va in a memory-mapped image, or None."""
    off = va - base
    if not 0 <= off < len(img):
        return None
    e = img.find(b'\0', off)
    s = img[off:e]
    return s.decode('latin1') if 0 < len(s) < 80 and all(32 <= c < 127 for c in s) else None


def index_mac_ai(mangled_names):
    """({TA*/TF* base name: mangled}, {lowercase base: mangled}) from Mac mangled names.

    The base is the part before __F; a later duplicate wins, as in the
    original pass.
    """
    mac = {}
    for m in mangled_names:
        m = (m or '').lstrip('.')
        base = m.split('__F')[0] if '__F' in m else m
        if re.match(r'T[AF][A-Z]', base):
            mac[base] = m
    return mac, {k.lower(): v for k, v in mac.items()}


def find_definers(rows):
    """{address of AIExpert::defAction/defFact: 'TA'/'TF'} from a name table, or None."""
    bydem = {r['demangled'].split('(')[0]: int(r['pc_address'], 16) for r in rows}
    defs = {bydem[k]: v for k, v in DEFINERS.items() if k in bydem}
    return defs if len(defs) == 2 else None


def sites_from_insns(insns, caller, defs, cstring):
    """Registration sites in one function's instructions.

    insns are (address, size, mnemonic, operands); cstring reads a string at
    an address. Returns [(kind, script name, function, caller)]: the pushes
    before a direct call to a definer, the script name last, the function
    three pushes back ('TA') or four ('TF'). Any other call clears the
    pushes, and a non-immediate push still counts as a position.
    """
    sites = []
    pushes = []
    for (_a, _sz, mn, ops) in insns:
        if mn == 'push':
            m = re.fullmatch(r'(0x[0-9a-f]+|\d+)', ops)
            pushes.append(int(m.group(1), 0) if m else None)
        elif mn == 'call':
            t = int(ops, 16) if re.fullmatch(r'0x[0-9a-f]+', ops) else None
            if t in defs and len(pushes) >= 3:
                name = cstring(pushes[-1]) if pushes[-1] else None
                fn = pushes[-3] if defs[t] == 'TA' else (pushes[-4] if len(pushes) >= 4 else None)
                sites.append((defs[t], name, fn, caller))
            pushes = []
    return sites


def assign_names(sites, mac, mac_ci, known, demangle):
    """(add rows, stats) naming each site's function from its script name.

    known is {address: mac_name} (bare, no leading dot) from the table so
    far; demangle turns a Mac mangled name into its demangled form.
    """
    scripts_of = collections.defaultdict(set)
    for _kind, script, fn, _caller in sites:
        scripts_of[fn].add(script)
    used = collections.Counter(known.values())
    stats = collections.Counter()
    out = []

    def add(fn, dem, m, conf, script, caller, replaces=''):
        out.append(dict(pc_address='0x%08X' % fn, demangled=dem, mac_name=m, confidence=conf,
                        evidence='ai-registration: %s (registered in 0x%08X)' % (script, caller),
                        replaces=replaces, script_name=script))

    for kind, script, fn, caller in sites:
        if not script or fn is None:
            stats['site without a name or function'] += 1
            continue
        if len(scripts_of[fn]) > 1:
            stats['folded stub registered under several names'] += 1
            continue
        base_name = kind + camel(script)
        m = mac.get(base_name) or mac_ci.get(base_name.lower())
        if not m:
            stats['no Mac function for the script name'] += 1
            add(fn, '', '', 'unmatched', script, caller)
            continue
        k = known.get(fn)
        if k:
            stats['already named, same' if k == m else 'already named, differs'] += 1
            if k != m:
                add(fn, demangle(m), m, 'conflict: currently ' + k, script, caller, replaces=k)
            continue
        if used[m]:
            stats['name used elsewhere'] += 1
            continue
        used[m] += 1
        stats['named'] += 1
        add(fn, demangle(m), m, 'high', script, caller)
    out.sort(key=lambda r: int(r['pc_address'], 16))
    return out, stats


def main():
    ap = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    ap.add_argument('--pcrecomp', required=True)
    ap.add_argument('mac'); ap.add_argument('exe'); ap.add_argument('funcs'); ap.add_argument('names')
    ap.add_argument('-o', '--out', required=True)
    args = ap.parse_args()
    sys.path.insert(0, os.path.join(args.pcrecomp, 'tools', 'pef'))
    from pef import Pef, names, demangle
    import pefile
    from capstone import Cs, CS_ARCH_X86, CS_MODE_32

    pef = Pef(open(args.mac, 'rb').read())
    mac, mac_ci = index_mac_ai(m for (_s, _tb, _sz, _lang, m, _d) in names(pef))
    rows = list(csv.DictReader(open(args.names), delimiter='\t'))
    known = {int(r['pc_address'], 16): (r.get('mac_name') or '').lstrip('.') for r in rows}
    defs = find_definers(rows)
    if defs is None:
        sys.exit('NAMES.tsv must name AIExpert::defAction and AIExpert::defFact')

    pe = pefile.PE(args.exe, fast_load=True)
    base = pe.OPTIONAL_HEADER.ImageBase
    img = pe.get_memory_mapped_image()
    cat = json.load(open(args.funcs))
    fs = [f for f in cat['functions'] if f['entry_kind'] == 'start' and set(f.get('calls_to', [])) & set(defs)]
    md = Cs(CS_ARCH_X86, CS_MODE_32)
    sites = []
    for f in fs:
        insns = md.disasm_lite(img[f['address'] - base:f['end'] - base], f['address'])
        sites += sites_from_insns(insns, f['address'], defs, lambda va: read_cstring(img, base, va))
    print('registration call sites: %d (actions %d, facts %d) in %d functions' % (
        len(sites), sum(1 for s in sites if s[0] == 'TA'), sum(1 for s in sites if s[0] == 'TF'), len(fs)))
    out, stats = assign_names(sites, mac, mac_ci, known, demangle)
    with open(args.out, 'w') as o:
        o.write('\t'.join(ADD_COLS) + '\n')
        for r in out:
            o.write('\t'.join(r[c] for c in ADD_COLS) + '\n')
    for k, n in sorted(stats.items()):
        print('  %s: %d' % (k, n))


if __name__ == '__main__':
    main()
