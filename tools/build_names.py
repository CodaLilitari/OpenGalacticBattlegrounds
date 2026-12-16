"""build_names.py - recover function names for the PC exes from the Mac builds.

Runs the whole name-recovery pipeline on your own copies of the game:

  1. pcrecomp's disasm32 catalogs each PC exe's functions
  2. pcrecomp's tools/pef reads each Mac app (PEF) and its CodeWarrior
     traceback names, and matches them onto the PC functions
  3. pc_pair.py pairs the two PC exes with each other and carries names
     across, and merge_pc_names.py writes one table per exe with a confidence

Inputs (none of them ship with this repository):

  --pcrecomp   a checkout of CodaLilitari/pcrecomp with tools/pef
               (branch pef-tools, or main once merged)
  --base-exe   Battlegrounds.exe v1.1 (PE timestamp 0x3C03FD69), without the
               Steam wrapper
  --cc-exe     battlegrounds_x1.exe v1.1 (PE timestamp 0x3CF57142), likewise
  --base-mac   the data fork of the Mac "Galactic Battlegrounds" 1.1.1 app
  --cc-mac     the data fork of the Mac "Clone Campaigns" 1.1.1 app

    python -I tools/build_names.py --pcrecomp ../pcrecomp \
        --base-exe Battlegrounds.exe --cc-exe battlegrounds_x1.exe \
        --base-mac "Galactic Battlegrounds" --cc-mac "Clone Campaigns" \
        -o build/names

Everything it writes is derived from the game. Keep it out of git (build/
is ignored).
"""
import argparse, math, os, subprocess, sys

HERE = os.path.dirname(os.path.abspath(__file__))
EXPECT = {'base': 0x3C03FD69, 'cc': 0x3CF57142}


def entropy(b):
    if not b:
        return 0.0
    c = [0] * 256
    for x in b:
        c[x] += 1
    n = len(b)
    return -sum(v / n * math.log2(v / n) for v in c if v)


def check_exe(path, tag):
    import pefile
    pe = pefile.PE(path, fast_load=True)
    stamp = pe.FILE_HEADER.TimeDateStamp
    if stamp != EXPECT[tag]:
        sys.exit('%s: PE timestamp 0x%08X, expected 0x%08X (v1.1)' % (path, stamp, EXPECT[tag]))
    names = [s.Name.rstrip(b'\0') for s in pe.sections]
    text = next((s for s in pe.sections if s.Name.rstrip(b'\0') == b'.text'), None)
    if b'.bind' in names or (text and entropy(text.get_data()) > 7.5):
        sys.exit('%s: the code is still wrapped (Steam DRM); the tools need the unwrapped exe' % path)


def check_mac(path):
    with open(path, 'rb') as f:
        if f.read(12) != b'Joy!peffpwpc':
            sys.exit('%s: not a PowerPC PEF container (use the app\'s data fork)' % path)


def run(cmd):
    print('+', ' '.join(cmd), flush=True)
    subprocess.run(cmd, check=True)


def main():
    ap = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    ap.add_argument('--pcrecomp', required=True)
    ap.add_argument('--base-exe', required=True); ap.add_argument('--cc-exe', required=True)
    ap.add_argument('--base-mac', required=True); ap.add_argument('--cc-mac', required=True)
    ap.add_argument('-o', '--outdir', required=True)
    args = ap.parse_args()

    pr = os.path.abspath(args.pcrecomp)
    for rel in ('tools/disasm/disasm32.py', 'tools/pef/xrefs.py', 'tools/pef/pe_xrefs.py', 'tools/pef/match.py'):
        if not os.path.exists(os.path.join(pr, rel)):
            sys.exit('%s: no %s (use the pef-tools branch)' % (pr, rel))
    check_exe(args.base_exe, 'base'); check_exe(args.cc_exe, 'cc')
    check_mac(args.base_mac); check_mac(args.cc_mac)

    out = os.path.abspath(args.outdir)
    work = os.path.join(out, 'work')
    os.makedirs(work, exist_ok=True)
    py = [sys.executable, '-I']
    for tag, exe, mac in (('base', args.base_exe, args.base_mac), ('cc', args.cc_exe, args.cc_mac)):
        w = lambda name: os.path.join(work, '%s_%s' % (tag, name))
        if not os.path.exists(w('functions.json')):
            run(py + [os.path.join(pr, 'tools/disasm/disasm32.py'), exe, '-o', w('functions.json')])
        run(py + [os.path.join(pr, 'tools/pef/pe_xrefs.py'), exe, w('functions.json'), '-o', w('pc_xrefs.json')])
        run(py + [os.path.join(pr, 'tools/pef/xrefs.py'), mac, '-o', w('mac_xrefs.json')])
        run(py + [os.path.join(pr, 'tools/pef/match.py'), w('pc_xrefs.json'), w('mac_xrefs.json'),
                  '--tsv', w('match.tsv'), '--names-json', w('names.json')])
    b = lambda name: os.path.join(work, 'base_' + name)
    c = lambda name: os.path.join(work, 'cc_' + name)
    run(py + [os.path.join(HERE, 'pc_pair.py'), args.base_exe, b('functions.json'), b('match.tsv'),
              args.cc_exe, c('functions.json'), c('match.tsv'), '-o', os.path.join(out, 'pair_base_cc')])
    run(py + [os.path.join(HERE, 'merge_pc_names.py'), b('match.tsv'), c('match.tsv'),
              os.path.join(out, 'pair_base_cc'), '-o', out])
    print('done: %s' % out)


if __name__ == '__main__':
    main()
