"""Synthetic unit tests for tools/lift_game.py and tools/gen_glue.py (no game data)."""
import json
import os
import sys

import pytest

sys.path.insert(0, os.path.join(os.path.dirname(os.path.abspath(__file__)), '..', 'tools'))
import gen_glue  # noqa: E402
import lift_game  # noqa: E402


def _make_part_c(entries):
    rows = ''.join('    { 0x%08Xu, sub_%08X },\n' % (a, a) for a in entries)
    return (
        '/* synthetic recomp_part.c */\n'
        '#include "recomp_types.h"\n'
        'static const recomp_dispatch_entry_t part[] = {\n'
        + rows
        + '    { 0, 0 }\n'
        '};\n'
    )


def test_parse_part_entries_sorts_and_deduplicates():
    part = (
        '    { 0x00402000u, sub_00402000 },\n'
        '    { 0x00401000u, sub_00401000 },\n'
        '    { 0x00401000u, sub_00401000 },\n'
        '    { 0x004010a0u, sub_004010a0 },\n'
    )
    entries = gen_glue.parse_part_entries(part)
    assert entries == [
        (0x00401000, 'sub_00401000'),
        (0x004010A0, 'sub_004010A0'),
        (0x00402000, 'sub_00402000'),
    ]


def test_parse_part_entries_rejects_empty():
    with pytest.raises(ValueError, match='no dispatch entries'):
        gen_glue.parse_part_entries('static const int empty = 0;\n')


def test_build_identifier_map_sanitizes_keywords_and_duplicates():
    entries = [
        (0x00401000, 'sub_00401000'),
        (0x00401010, 'sub_00401010'),
        (0x00401020, 'sub_00401020'),
        (0x00401030, 'sub_00401030'),
        (0x00401040, 'sub_00401040'),
    ]
    names = {
        0x00401000: 'Widget_draw',
        0x00401010: 'Widget_draw',      # duplicate
        0x00401020: 'return',           # reserved C keyword
        0x00401030: '123::bad-name',    # invalid identifier chars + leading digit
    }
    ident, stats = gen_glue.build_identifier_map(entries, names=names)
    assert ident['sub_00401000'] == 'Widget_draw'
    assert ident['sub_00401010'] == 'Widget_draw_00401010'
    assert ident['sub_00401020'] == 'return_00401020'
    assert ident['sub_00401030'] == '_123__bad_name'
    assert ident['sub_00401040'] == 'sub_00401040'
    assert len(set(ident.values())) == len(entries)
    assert stats == {'entries': 5, 'named': 4, 'fragments_seen': 0, 'fragments_unnamed': 0}

    with pytest.raises(ValueError, match='duplicate'):
        gen_glue.build_identifier_map(entries[:2], names=names, strict=True)
    with pytest.raises(ValueError, match='invalid'):
        gen_glue.build_identifier_map([entries[2]], names=names, strict=True)


def test_fragment_handling_strips_bogus_names_but_keeps_dispatchable(tmp_path):
    frags_tsv = tmp_path / 'synth.fragments.tsv'
    frags_tsv.write_text(
        'fragment\tinside\tlast_instruction_before\n'
        '0x0040100A\t0x00401000\tmov eax, ebx\n'
        '0x00409999\t0x00409900\tadd ecx, 1\n',
        encoding='utf-8',
    )
    frags = gen_glue.load_fragments(str(frags_tsv))
    assert frags == {0x0040100A: 0x00401000, 0x00409999: 0x00409900}

    entries = [
        (0x00401000, 'sub_00401000'),
        (0x0040100A, 'sub_0040100A'),
        (0x00401020, 'sub_00401020'),
    ]
    names = {
        0x00401000: 'Parent_run',
        0x0040100A: 'ShouldBeDropped',
        0x00401020: 'Sibling_run',
    }
    ident, stats = gen_glue.build_identifier_map(entries, names=names, fragments=frags)
    assert ident == {
        'sub_00401000': 'Parent_run',
        'sub_0040100A': 'sub_0040100A',
        'sub_00401020': 'Sibling_run',
    }
    assert stats == {'entries': 3, 'named': 2, 'fragments_seen': 1, 'fragments_unnamed': 1}


def test_generate_glue_end_to_end_and_idempotent(tmp_path):
    gen_dir = tmp_path / 'gen'
    gen_dir.mkdir()
    (gen_dir / 'recomp_part.c').write_text(
        _make_part_c([0x00401000, 0x0040100A, 0x00402000]),
        encoding='utf-8',
    )
    chunk_src = (
        '#define RECOMP_GENERATED_CODE\n'
        '#include "recomp_types.h"\n'
        '#include "recomp_funcs.h"\n\n'
        'void sub_00401000(void) {\n'
        '    RECOMP_CALL(sub_00402000);\n'
        '}\n'
        'void sub_0040100A(void) { g_alias_entry = 0x0040100Au; sub_00401000(); }\n'
        'void sub_00402000(void) { /* leaf */ }\n'
    )
    (gen_dir / 'recomp_0000.c').write_text(chunk_src, encoding='utf-8')

    names_json = tmp_path / 'merged.json'
    names_json.write_text(json.dumps({
        '0x00401000': {'name': 'Alpha_entry'},
        '0x0040100A': {'name': 'FragNameToIgnore'},
        '0x00402000': {'name': 'Beta_helper'},
    }), encoding='utf-8')
    frags_tsv = tmp_path / 'frags.tsv'
    frags_tsv.write_text(
        'fragment\tinside\tlast_instruction_before\n'
        '0x0040100A\t0x00401000\tmov eax, 1\n',
        encoding='utf-8',
    )

    stats = gen_glue.generate_glue(str(gen_dir), str(names_json), str(frags_tsv))
    assert stats == {
        'entries': 3,
        'named': 2,
        'fragments_seen': 1,
        'fragments_unnamed': 1,
        'renamed_uses': 4,
        'files_updated': 1,
    }

    hdr = (gen_dir / 'recomp_funcs.h').read_text(encoding='utf-8')
    assert 'setjmp' not in hdr
    assert 'void Alpha_entry(void);' in hdr
    assert 'void sub_0040100A(void);' in hdr
    assert 'void Beta_helper(void);' in hdr

    disp = (gen_dir / 'recomp_dispatch.c').read_text(encoding='utf-8')
    assert 'setjmp' not in disp
    assert '{ 0x00401000u, Alpha_entry },' in disp
    assert '{ 0x0040100Au, sub_0040100A },' in disp
    assert '{ 0x00402000u, Beta_helper },' in disp
    assert 'recomp_dispatch_count = 3u;' in disp

    chunk = (gen_dir / 'recomp_0000.c').read_text(encoding='utf-8')
    assert 'void Alpha_entry(void)' in chunk
    assert 'RECOMP_CALL(Beta_helper);' in chunk
    assert 'void sub_0040100A(void) { g_alias_entry = 0x0040100Au; Alpha_entry(); }' in chunk
    assert 'void Beta_helper(void)' in chunk

    # recomp_part.c must stay untouched so re-running gen_glue is idempotent.
    assert 'sub_00401000' in (gen_dir / 'recomp_part.c').read_text(encoding='utf-8')
    stats2 = gen_glue.generate_glue(str(gen_dir), str(names_json), str(frags_tsv))
    assert stats2['renamed_uses'] == 0
    assert stats2['files_updated'] == 0


def test_generate_glue_without_names_keeps_sub_identifiers(tmp_path):
    gen_dir = tmp_path / 'gen'
    gen_dir.mkdir()
    (gen_dir / 'recomp_part.c').write_text(_make_part_c([0x00401000]), encoding='utf-8')
    (gen_dir / 'recomp_0000.c').write_text('void sub_00401000(void) {}\n', encoding='utf-8')

    stats = gen_glue.generate_glue(str(gen_dir))
    assert stats['entries'] == 1 and stats['named'] == 0 and stats['renamed_uses'] == 0
    assert 'void sub_00401000(void);' in (gen_dir / 'recomp_funcs.h').read_text(encoding='utf-8')
    assert '{ 0x00401000u, sub_00401000 },' in (gen_dir / 'recomp_dispatch.c').read_text(encoding='utf-8')


def test_lift_game_parse_seeds_and_validation(tmp_path):
    assert lift_game.parse_seeds(['0x401000, 0x402000', '4198400', '0x403000']) == [
        0x401000, 0x402000, 0x403000,
    ]

    with pytest.raises(FileNotFoundError, match='missing required pcrecomp files'):
        lift_game.validate_pcrecomp(str(tmp_path))

    for rel in lift_game.REQUIRED_PCRECOMP_FILES:
        p = tmp_path / rel
        p.parent.mkdir(parents=True, exist_ok=True)
        p.write_text('# synthetic stub\n', encoding='utf-8')
    assert lift_game.validate_pcrecomp(str(tmp_path)) == str(tmp_path)


def test_lift_game_invokes_disasm_and_lift_image_cleanly(tmp_path):
    pr = tmp_path / 'pcrecomp'
    for rel in lift_game.REQUIRED_PCRECOMP_FILES:
        p = pr / rel
        p.parent.mkdir(parents=True, exist_ok=True)
        p.write_text('# stub\n', encoding='utf-8')

    exe = tmp_path / 'fake.exe'
    exe.write_bytes(b'MZ' + b'\x00' * 64)
    out = tmp_path / 'out_gen'

    seen_cmds = []
    seen_lifts = []

    def fake_runner(cmd, check=True):
        seen_cmds.append(cmd)
        # Write synthetic catalog at the -o path
        out_idx = cmd.index('-o') + 1
        with open(cmd[out_idx], 'w', encoding='utf-8') as f:
            json.dump({'functions': []}, f)

    def fake_lift(img, cat, outdir, seeds=(), split=400, precise_carry=True):
        # Catalog must live outside outdir so drive32's rmtree(outdir) cannot delete it
        assert os.path.isfile(cat)
        assert not os.path.abspath(cat).startswith(os.path.abspath(outdir) + os.sep)
        seen_lifts.append((img, cat, outdir, list(seeds), split, precise_carry))
        return {'lifted': 2, 'alias_stubs': 1, 'errors': 0, 'files': 1}, [0x401000, 0x401010]

    # Case 1: no catalog given -> auto-disassembles into temp catalog outside outdir
    stats, entries = lift_game.lift_game(
        str(pr), str(exe), str(out), seeds=['0x401000'], split=200,
        lift_fn=fake_lift, runner=fake_runner,
    )
    assert len(seen_cmds) == 1 and seen_cmds[0][2].endswith('disasm32.py')
    assert seen_lifts[0][3:] == ([0x401000], 200, True)
    assert stats['lifted'] == 2 and entries == [0x401000, 0x401010]

    # Case 2: pre-existing catalog -> disasm32 is skipped
    cat = tmp_path / 'existing.json'
    cat.write_text('{"functions": []}', encoding='utf-8')
    lift_game.lift_game(
        str(pr), str(exe), str(out), catalog_path=str(cat),
        lift_fn=fake_lift, runner=fake_runner,
    )
    assert len(seen_cmds) == 1
    assert seen_lifts[1][1] == str(cat)

    # Case 3: lift error raises unless allow_errors=True
    def failing_lift(*_a, **_kw):
        return {'lifted': 1, 'errors': 2, 'files': 1}, [0x401000]

    with pytest.raises(RuntimeError, match='2 error'):
        lift_game.lift_game(
            str(pr), str(exe), str(out), catalog_path=str(cat),
            lift_fn=failing_lift, runner=fake_runner,
        )
    stats_ok, _ = lift_game.lift_game(
        str(pr), str(exe), str(out), catalog_path=str(cat),
        allow_errors=True, lift_fn=failing_lift, runner=fake_runner,
    )
    assert stats_ok['errors'] == 2
