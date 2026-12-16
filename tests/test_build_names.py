"""Synthetic checks for tools/build_names.py's helpers (no game files)."""
import os, sys

sys.path.insert(0, os.path.join(os.path.dirname(os.path.abspath(__file__)), '..', 'tools'))
from build_names import count_rows, rematch_label, round_converged, names_json  # noqa: E402


def test_round_labels_and_convergence():
    assert [rematch_label(n) for n in (1, 2, 3)] == ['rematch', 'rematch2', 'rematch3']
    assert round_converged(9, 1000)
    assert not round_converged(10, 1000)
    assert round_converged(0, 0)


def test_count_rows(tmp_path):
    p = tmp_path / 't.tsv'
    p.write_text('a\tb\n1\t2\n3\t4\n')
    assert count_rows(str(p)) == 2


def test_names_json_shape_and_order():
    rows = [dict(pc_address='0x00402000', demangled='B::g()', mac_name='.g__1BFv', how='order', confidence='low'),
            dict(pc_address='0x00401000', demangled='A::f()', mac_name='f__1AFv', how='strings', confidence='high')]
    out = names_json(rows)
    assert list(out) == ['0x00401000', '0x00402000']
    assert out['0x00401000'] == dict(name='A::f()', mangled='f__1AFv', how='strings', confidence='high')
    assert out['0x00402000']['mangled'] == '.g__1BFv'      # the leading dot is kept verbatim
