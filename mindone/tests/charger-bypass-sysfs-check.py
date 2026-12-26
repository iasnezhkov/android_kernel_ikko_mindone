# SPDX-License-Identifier: GPL-2.0
# SPDX-FileCopyrightText: 2026 The LineageOS Project
import argparse
from pathlib import Path
import re
import subprocess
import tempfile


def extract_fn(source, name):
    match = re.search(r'^static ssize_t ' + re.escape(name) + r'\(', source, re.M)
    if not match:
        raise ValueError('missing function: ' + name)
    start = source.index('{', match.start())
    end, depth = start + 1, 1
    while depth:
        depth += (source[end] == '{') - (source[end] == '}')
        end += 1
    return source[match.start():end] + '\n'


def main():
    parser = argparse.ArgumentParser(
        description='Verify cmd_charge_disable sysfs refcount safety, validation, and immediate wake/uevent sync'
    )
    parser.add_argument('kernel_tree', type=Path)
    args = parser.parse_args()
    root = args.kernel_tree.resolve()
    src = (root / 'mindone/modules/mtk_charger_framework/mtk_charger.c').read_text(encoding='utf-8')
    bodies = (
        extract_fn(src, 'show_cmd_charge_disable')
        + '\n'
        + extract_fn(src, 'store_cmd_charge_disable')
    )
    if 'pr_info(' in bodies:
        raise SystemExit('cmd_charge_disable still logs pr_info noise')
    if 'kstrtouint(buf, 16,' in bodies:
        raise SystemExit('store_cmd_charge_disable still parses base-16')
    fixture = Path(__file__).with_name('charger-bypass-sysfs') / 'cases.c'
    with tempfile.TemporaryDirectory(prefix='charger-bypass-sysfs-') as tmp:
        work = Path(tmp)
        (work / 'functions.h').write_text(bodies, encoding='utf-8')
        exe = work / 'check'
        subprocess.run(
            ['clang', '-std=c11', '-g', '-O1', '-Wall', '-Wextra', '-Werror',
             '-Wno-unused-parameter', '-fsanitize=address,undefined',
             '-I', str(work), str(fixture), '-o', str(exe)],
            check=True,
            timeout=60,
        )
        subprocess.run([str(exe)], check=True, timeout=30)
    print('PASS charger-bypass-sysfs-check (refcounts balanced, invalid writes rejected, wake+uevent synced)')
    return 0


if __name__ == '__main__':
    raise SystemExit(main())
