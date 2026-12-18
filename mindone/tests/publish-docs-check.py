# SPDX-License-Identifier: GPL-2.0
# SPDX-FileCopyrightText: 2026 The LineageOS Project
import argparse
import importlib.util
import json
from pathlib import Path
import re
import sys


def load_tsv_module(tree):
    path = tree / 'mindone/tests/modules-tsv-check.py'
    spec = importlib.util.spec_from_file_location('modules_tsv_check', path)
    mod = importlib.util.module_from_spec(spec)
    spec.loader.exec_module(mod)
    return mod


def resolve_doc_root(tree):
    if (tree / 'README.md').is_file() and (tree / 'docs/BUILD.md').is_file():
        return tree
    candidate = tree / 'mindone/publish'
    if (candidate / 'README.md').is_file() and (candidate / 'docs/BUILD.md').is_file():
        return candidate
    raise FileNotFoundError(f'cannot locate published README.md and docs/ under {tree}')


def check_gki_pins(rel, text, ack_tag, build_id, require_both, errors):
    found_tags = sorted(set(re.findall(r'android\d+-\d+\.\d+-\d{4}-\d{2}_r\d+', text)))
    for tag in found_tags:
        if tag != ack_tag:
            errors.append(f'{rel}: stale ACK tag {tag} (expected {ack_tag})')
    found_ids = sorted(set(re.findall(r'\bCI\s+\*{0,2}(\d{7,10})\*{0,2}', text)))
    for cid in found_ids:
        if cid != build_id:
            errors.append(f'{rel}: stale GKI build ID {cid} (expected {build_id})')
    if require_both:
        if ack_tag not in text:
            errors.append(f'{rel}: missing current ACK tag {ack_tag}')
        if build_id not in text:
            errors.append(f'{rel}: missing current GKI build ID {build_id}')


def check_patterns(rel, text, expected, errors):
    for label, pattern in expected:
        if not re.search(pattern, text, re.M | re.S):
            errors.append(f'{rel}: missing or stale {label}')


def main():
    parser = argparse.ArgumentParser(
        description='Verify published README.md and docs/*.md match MODULES.tsv counts and gki-base.json'
    )
    parser.add_argument('kernel_tree', type=Path, nargs='?', default=Path(__file__).resolve().parents[2])
    args = parser.parse_args()
    tree = args.kernel_tree.resolve()
    doc_root = resolve_doc_root(tree)

    tsv_mod = load_tsv_module(tree)
    _, rows = tsv_mod.generate(tree)
    ddk_total = sum(row[2] == 'ddk' for row in rows)
    ddk_selected = sum(row[2] == 'ddk' and row[3] == 'yes' for row in rows)
    in_tree = sum(row[2] == 'in-tree' for row in rows)
    gki_count = sum(row[2] == 'gki' for row in rows)
    stage_counts = {stage: sum(stage in row[4] for row in rows) for stage, _ in tsv_mod.LISTS}
    combined = stage_counts['vendor_boot'] + stage_counts['vendor_dlkm']
    gki_stems = [name[:-3] for name in tsv_mod.GKI_MODULES]

    pin = json.loads((tree / 'mindone/gki-base.json').read_text(encoding='utf-8'))
    ack_tag = pin['ack_tag']
    build_id = str(pin['gki_build_id'])

    errors = []
    docs = {
        'README.md': True,
        'docs/BUILD.md': True,
        'docs/MODULES.md': True,
        'docs/PORTING.md': True,
        'docs/HARDWARE.md': False,
    }
    texts = {}
    for rel, require_pin in docs.items():
        path = doc_root / rel
        if not path.is_file():
            errors.append(f'{rel}: missing file at {path}')
            continue
        text = path.read_text(encoding='utf-8')
        texts[rel] = text
        check_gki_pins(rel, text, ack_tag, build_id, require_pin, errors)

    vb = stage_counts['vendor_boot']
    vd = stage_counts['vendor_dlkm']
    rec = stage_counts['recovery']

    if 'README.md' in texts:
        check_patterns('README.md', texts['README.md'], [
            (f'vendor_boot count ({vb})', rf'`mindone/vendor_boot\.modules\.load`\s*\({vb}\)'),
            (f'vendor_dlkm count ({vd})', rf'`mindone/vendor_dlkm\.modules\.load`\s*\({vd}\)'),
            (f'combined count ({combined})', rf'`mindone/modules/modules\.load`\s*\({combined}\)'),
            (f'recovery count ({rec})', rf'`mindone/vendor_boot\.modules\.load\.recovery`\s*\({rec}\)'),
        ], errors)

    if 'docs/BUILD.md' in texts:
        check_patterns('docs/BUILD.md', texts['docs/BUILD.md'], [
            (f'in-tree count ({in_tree})', rf'defines\s+{in_tree}\s+in-tree'),
            (f'ddk target count ({ddk_total} total / {ddk_selected} selected)',
             rf'defines\s+{ddk_total}\s+`ddk_module`\s+targets\s*\({ddk_selected}\s+selected'),
            (f'listed modules total ({combined})', rf'\*\*{combined}\s+listed\s+modules\*\*'),
            (f'modules.load count ({combined})', rf'`mindone/modules/modules\.load`\s+contains\s+{combined}\s+entries'),
            (f'vendor_boot count ({vb})', rf'`mindone/vendor_boot\.modules\.load`\s*\({vb}\s+modules'),
            (f'vendor_dlkm count ({vd})', rf'`mindone/vendor_dlkm\.modules\.load`\s*\({vd},'),
            (f'selected DDK count ({ddk_selected}/{ddk_total})',
             rf'Of the {combined} listed modules,\s+{ddk_selected}\s+come from the {ddk_selected} selected DDK targets\s*\(out of {ddk_total}'),
            (f'GKI count ({gki_count})', rf'last\s+{gki_count}\s+listed\s+modules'),
            (f'recovery count ({rec})', rf'`mindone/vendor_boot\.modules\.load\.recovery`\s*\({rec}\s+modules'),
        ], errors)
        for stem in gki_stems:
            if f'`{stem}`' not in texts['docs/BUILD.md']:
                errors.append(f'docs/BUILD.md: missing GKI module `{stem}`')

    if 'docs/MODULES.md' in texts:
        check_patterns('docs/MODULES.md', texts['docs/MODULES.md'], [
            (f'ddk target count ({ddk_total})', rf'declares\s+{ddk_total}\s+`ddk_module`\s+targets'),
            (f'ddk selected count ({ddk_selected})', rf'selects\s+{ddk_selected}\s+of\s+them'),
            (f'normal boot total ({combined})', rf'normal boot load lists contain\s+{combined}\s+modules'),
            (f'GKI count ({gki_count})', rf'and\s+{gki_count}\s+GKI\s+modules'),
            (f'in-tree count ({in_tree})', rf'{in_tree}\s+device\s+in-tree\s+outputs'),
            (f'vendor_boot count ({vb})', rf'`mindone/vendor_boot\.modules\.load`\s*\({vb}\s+modules'),
            (f'vendor_dlkm count ({vd})', rf'`mindone/vendor_dlkm\.modules\.load`\s*\({vd},'),
            (f'requested combined ({combined})', rf'request\s+{combined}\s+modules'),
            (f'recovery count ({rec})', rf'`mindone/vendor_boot\.modules\.load\.recovery`\s*\({rec}\)'),
            (f'modules.load combined ({combined})', rf'`mindone/modules/modules\.load`\s+has\s+{combined}\s+entries'),
        ], errors)

    if 'docs/PORTING.md' in texts:
        for stem in gki_stems:
            if f'`{stem}`' not in texts['docs/PORTING.md']:
                errors.append(f'docs/PORTING.md: missing GKI module `{stem}`')
        if re.search(r'\bFour\s+more\b', texts['docs/PORTING.md']):
            errors.append('docs/PORTING.md: stale "Four more" GKI count')

    if errors:
        for err in errors:
            print('FAIL ' + err, file=sys.stderr)
        return 1
    print(f'PASS publish-docs: {ack_tag} CI {build_id}; {ddk_total} ddk ({ddk_selected} selected), '
          f'{in_tree} in-tree, {gki_count} GKI; vendor_boot {vb}, vendor_dlkm {vd}, recovery {rec}')
    return 0


if __name__ == '__main__':
    sys.exit(main())
