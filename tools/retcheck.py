"""retcheck.py - test a name table against how each function returns.

None of the matchers look at how a PC function returns, so this is an
independent test of the names they produce. MSVC compiles member functions
as __thiscall: `this` comes in ecx and the function pops its own stack
arguments with `ret N`. Free functions are __cdecl (pop nothing) unless the
build used /Gr, which makes them __fastcall: the first two integer or pointer
arguments come in ecx and edx and the function pops the rest; float and
double arguments always go on the stack. Varargs functions are __cdecl
either way. The build's choice for free functions is found from the table
(--free auto).

A name whose parameters need N bytes on the stack is consistent with a
function that ends in `ret N`, and contradicted by any other number, except
for four cases reported as ambiguous rather than wrong:

  static?         a member name on a function that pops what a static member
                  (a free function) would;
  struct-return?  a member that pops 4 more than its parameters: a function
                  returning a class by value takes a hidden pointer, and a
                  CodeWarrior name carries no return type;
  convention?     a free function that pops nothing (cdecl) or all of its
                  parameters (stdcall, as Win32 callbacks do);
  sdd?            a destructor name on a function that pops 4, which is the
                  scalar deleting destructor's signature.

A test only counts when the name needs stack bytes or the function pops
some; the rest are listed as "-trivial". The chance of a random name passing
comes from shuffling the names over the same functions, and the estimate of
wrong names among those tested is contradicted / tested / (1 - chance).

Usage: python -I retcheck.py EXE NAMES.tsv XREFS.json [--rows OUT.tsv] [--free auto|fastcall|cdecl]
"""
import argparse, collections, csv, json, random, re

SIZE8 = ('double', 'long double', 'long long', 'unsigned long long', '__int64', 'unsigned __int64')
BUILTIN = {'char', 'signed char', 'unsigned char', 'short', 'unsigned short', 'int', 'unsigned int', 'unsigned',
           'long', 'unsigned long', 'bool', 'float', 'wchar_t', 'void'}
AMBIGUOUS = ('static?', 'struct-return?', 'convention?', 'sdd?')


def split_params(s):
    out, depth, cur = [], 0, ''
    for ch in s:
        if ch in '(<':
            depth += 1
        elif ch in ')>':
            depth -= 1
        if ch == ',' and depth == 0:
            out.append(cur.strip())
            cur = ''
        else:
            cur += ch
    if cur.strip():
        out.append(cur.strip())
    return out


def sig(demangled):
    """(is_member, varargs, stack_bytes, fastcall_stack_bytes, is_destructor) for a demangled
    name, or None if it has no parameter list. The byte counts are None when a parameter is
    a class passed by value (or an enum: the name can't tell them apart)."""
    m = re.match(r'^(.*?)\((.*)\)( const)?$', demangled)
    if not m:
        return None
    head, params = m.group(1), m.group(2)
    member = '::' in head
    dtor = '::~' in head
    ps = [p for p in split_params(params) if p not in ('', 'void')]
    varargs = bool(ps) and ps[-1] == '...'
    if varargs:
        ps = ps[:-1]
    total = fast = 0
    regs = 2
    for p in ps:
        q = re.sub(r'\b(const|volatile)\b', '', p).strip()
        q = re.sub(r'\s+', ' ', q)
        if '*' in q or '&' in q or '(' in q:
            size = 4
        elif q in SIZE8:
            size = 8
        elif q in BUILTIN or q.startswith('unsigned ') or q.startswith('enum '):
            size = 4
        else:
            return member, varargs, None, None, dtor
        total += size
        if size == 4 and regs and q != 'float':
            regs -= 1
        else:
            fast += size
    return member, varargs, total, fast, dtor


def verdict(s, p, free='fastcall'):
    """(verdict, informative) for a name with sig() s on a function that pops p bytes."""
    if s is None:
        return 'unparsed', False
    member, varargs, need, fast, dtor = s
    if need is None:
        return 'by-value', False
    if varargs:
        # cdecl pops nothing whatever the arguments, so only a pop says anything
        return ('consistent' if p == 0 else 'contradicted'), p > 0
    other = fast if free == 'fastcall' else 0
    expect = need if member else other
    informative = expect > 0 or p > 0
    if p == expect:
        return 'consistent', informative
    if member:
        if dtor and p == 4:
            return 'sdd?', True
        if p in (0, fast):
            return 'static?', True
        if p == need + 4:
            return 'struct-return?', True
    elif p in (0, need):
        return 'convention?', True
    return 'contradicted', True


def ret_pops(insns):
    """Bytes a function pops on return, from its instructions (address, size, mnemonic, operands):
    the one value all its returns agree on, or None. Disassembly stops at padding, an int3 after
    a return or jump; an int3 anywhere else is an inline breakpoint and is skipped."""
    seen = set()
    prev = None
    for (_a, _s, mn, ops) in insns:
        if mn in ('ret', 'retn'):
            seen.add(int(ops, 16) if ops else 0)
        if mn == 'int3' and prev in ('ret', 'retn', 'jmp'):
            break
        prev = mn
    return seen.pop() if len(seen) == 1 else None


def detect_free(rows_pops):
    """'fastcall' or 'cdecl' from (sig, pops) of free, non-varargs functions with over 8 bytes of
    parameters, where the two conventions predict different pops."""
    fast = cdecl = 0
    for s, p in rows_pops:
        if not s or s[0] or s[1] or s[2] is None or s[2] <= 8 or s[3] == 0:
            continue
        fast += p == s[3]
        cdecl += p == 0
    return 'fastcall' if fast > cdecl else 'cdecl'


def load_pops(exe, xrefs, addrs):
    import pefile
    from capstone import Cs, CS_ARCH_X86, CS_MODE_32
    pe = pefile.PE(exe)
    base = pe.OPTIONAL_HEADER.ImageBase
    img = pe.get_memory_mapped_image()
    fx = {int(k): v for k, v in json.load(open(xrefs))['functions'].items()}
    md = Cs(CS_ARCH_X86, CS_MODE_32)
    out = {}
    for a in addrs:
        end = fx[a]['end'] if a in fx else a + 0x400
        p = ret_pops(md.disasm_lite(img[a - base:end - base], a))
        if p is not None:
            out[a] = p
    return out


def check(rows, pops, free='auto', trials=20, seed=20261215):
    """Per-row verdicts, per-confidence counts, the chance rate and the free-function convention."""
    tested = [(r, pops[int(r['pc_address'], 16)], sig(r['demangled'])) for r in rows
              if r.get('how') != 'import-thunk' and int(r['pc_address'], 16) in pops]
    if free == 'auto':
        free = detect_free((s, p) for _, p, s in tested)
    per = collections.defaultdict(collections.Counter)
    out = []
    for r, p, s in tested:
        v, inf = verdict(s, p, free)
        key = v if inf or v in ('unparsed', 'by-value') else v + '-trivial'
        per[r['confidence']][key] += 1
        out.append((r, p, s, v, inf))
    usable = [(p, s) for _, p, s in tested if s is not None and s[2] is not None]
    rnd = random.Random(seed)
    rates = []
    for _ in range(trials):
        sigs = [s for _, s in usable]
        rnd.shuffle(sigs)
        c = n = 0
        for (p, _), s in zip(usable, sigs):
            v, inf = verdict(s, p, free)
            if inf:
                n += 1
                c += v == 'consistent'
        rates.append(c / max(1, n))
    return out, per, sum(rates) / len(rates), free


def main():
    ap = argparse.ArgumentParser()
    ap.add_argument('exe'); ap.add_argument('names'); ap.add_argument('xrefs')
    ap.add_argument('--rows', help='write one row per function checked')
    ap.add_argument('--free', default='auto', choices=('auto', 'fastcall', 'cdecl'))
    args = ap.parse_args()
    rows = list(csv.DictReader(open(args.names), delimiter='\t'))
    pops = load_pops(args.exe, args.xrefs, [int(r['pc_address'], 16) for r in rows])
    out, per, q, free = check(rows, pops, args.free)
    print('returns observed for %d of %d named functions; free functions are %s' % (len(pops), len(rows), free))
    print('chance agreement for a random name (informative cases): %.1f%%' % (100 * q))
    print('%-7s %6s %6s %6s %6s  %s' % ('conf', 'tests', 'agree', 'contra', 'ambig', 'estimated wrong among tested'))
    tot = collections.Counter()
    for conf in ('high', 'medium', 'low'):
        c = per[conf]
        amb = sum(c[k] for k in AMBIGUOUS)
        n = c['consistent'] + c['contradicted'] + amb
        if not n:
            continue
        tot.update(dict(n=n, ok=c['consistent'], bad=c['contradicted'], amb=amb))
        print('%-7s %6d %6d %6d %6d  %.1f%% (%.1f%% if every ambiguous one is wrong)' % (
            conf, n, c['consistent'], c['contradicted'], amb, 100 * c['contradicted'] / n / (1 - q),
            100 * (c['contradicted'] + amb) / n / (1 - q)))
    if tot['n']:
        print('%-7s %6d %6d %6d %6d  %.1f%%' % ('all', tot['n'], tot['ok'], tot['bad'], tot['amb'],
                                               100 * tot['bad'] / tot['n'] / (1 - q)))
    if args.rows:
        with open(args.rows, 'w') as o:
            o.write('pc_address\tdemangled\tconfidence\thow\tpops\tneeds\tverdict\n')
            for (r, p, s, v, inf) in out:
                need = '' if s is None or s[2] is None else (s[2] if s[0] or s[1] else (s[3] if free == 'fastcall' else 0))
                o.write('%s\t%s\t%s\t%s\t%d\t%s\t%s\n' % (r['pc_address'], r['demangled'], r['confidence'], r.get('how', ''),
                                                          p, need, v + ('' if inf else '-trivial')))


if __name__ == '__main__':
    main()
