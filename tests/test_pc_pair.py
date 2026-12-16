"""Synthetic checks for tools/pc_pair.py's pairing logic (no game files)."""
import os, sys

sys.path.insert(0, os.path.join(os.path.dirname(os.path.abspath(__file__)), '..', 'tools'))
import pc_pair  # noqa: E402


def fn(addr, size, tight, loose=None, mn='m', calls=()):
    return dict(addr=addr, end=addr + size, size=size, n=size // 4, tight=tight,
                loose=loose or tight, mn=mn, calls=list(calls))


def build():
    # B is A shifted by 0x1000, with the same link order.
    A = [
        fn(0x401000, 120, 't1', calls=[0x401200]),   # calls the ambiguous one
        fn(0x401100, 64, 't2'),
        fn(0x401200, 80, 'dup', loose='dup', mn='x'),  # same shape twice in A
        fn(0x401300, 80, 'dup', loose='dup', mn='x'),
        fn(0x401400, 200, 't5a', loose='L5'),          # constants differ in B
        fn(0x401500, 8, 'tiny'),                       # tiny getter
        fn(0x401600, 96, 't7'),
    ]
    B = [
        fn(0x402000, 120, 't1', calls=[0x402200]),
        fn(0x402100, 64, 't2'),
        fn(0x402200, 80, 'dup', loose='dup', mn='x'),
        fn(0x402300, 80, 'dup', loose='dup', mn='x'),
        fn(0x402400, 200, 't5b', loose='L5'),
        fn(0x402600, 96, 't7'),
        # the same tiny body, but far away from where the link order puts it
        fn(0x480000, 8, 'tiny'),
    ]
    return A, B


def test_pairs_and_methods():
    A, B = build()
    p, how = pc_pair.pair(A, B)
    assert p[0x401000] == 0x402000 and how[0x401000] == 'identical'
    assert p[0x401100] == 0x402100
    assert p[0x401400] == 0x402400 and how[0x401400] == 'same-shape'
    assert p[0x401600] == 0x402600
    # the duplicated bodies still pair, by order or as the callee of a pair
    assert p[0x401200] == 0x402200
    assert p[0x401300] == 0x402300


def test_tiny_out_of_order_pair_is_dropped():
    A, B = build()
    p, how = pc_pair.pair(A, B)
    assert 0x401500 not in p
    assert pc_pair.pair.dropped_tiny == 1
