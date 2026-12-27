# SPDX-License-Identifier: GPL-2.0
# SPDX-FileCopyrightText: 2026 The LineageOS Project
import argparse
from pathlib import Path
import subprocess
import sys
import tempfile

CHECK = 'charger-thermal-hysteresis'
BASIC_SRC = 'mindone/modules/mtk_charger_framework/mtk_basic_charger.c'
PDPM_SRC = 'mindone/modules/mtk_charger_framework/pd_policy_manager.c'
HARNESS = Path(__file__).resolve().parent / CHECK / 'harness.c'


def fail(msg):
    raise SystemExit(f'{CHECK}: {msg}')


def extract_block(source, anchor):
    pos = source.find(anchor)
    if pos < 0:
        fail(f'anchor not found: {anchor}')
    open_brace = source.rfind('{', 0, pos)
    if open_brace < 0:
        fail(f'block start not found for: {anchor}')
    depth = 0
    for idx in range(open_brace, len(source)):
        if source[idx] == '{':
            depth += 1
        elif source[idx] == '}':
            depth -= 1
            if depth == 0:
                return source[open_brace:idx + 1]
    fail(f'unterminated block for: {anchor}')


def main():
    parser = argparse.ArgumentParser(
        description='Verify charger thermal hysteresis does not ratchet upward and honors 450 decidegree threshold'
    )
    parser.add_argument('tree', type=Path)
    tree = parser.parse_args().tree.resolve()
    basic = (tree / BASIC_SRC).read_text(encoding='utf-8')
    pdpm = (tree / PDPM_SRC).read_text(encoding='utf-8')

    if 'pre_battery_ntc >= 45 &&' in pdpm:
        fail('pd_policy_manager.c still has 45 instead of 450 typo')

    basic_block = extract_block(basic, 'int eff_ntc = battery_ntc;')
    pdpm_block = extract_block(pdpm, 'int eff_temp = pdpm->batt_temp;')

    with tempfile.TemporaryDirectory(prefix=CHECK + '-') as tmpdir:
        tmp = Path(tmpdir)
        (tmp / 'basic_block.inc').write_text(basic_block + '\n', encoding='utf-8')
        (tmp / 'pdpm_block.inc').write_text(pdpm_block + '\n', encoding='utf-8')
        exe = tmp / 'check'
        subprocess.run(
            [
                'cc', '-std=gnu11', '-g', '-O1', '-Wall', '-Wextra', '-Werror',
                '-fsanitize=address,undefined', '-fno-sanitize-recover=all',
                f'-I{tmp}', str(HARNESS), '-o', str(exe),
            ],
            check=True,
            timeout=60,
        )
        res = subprocess.run([str(exe)], check=True, capture_output=True, text=True, timeout=30)
        print(res.stdout.rstrip())
    return 0


if __name__ == '__main__':
    sys.exit(main())
