# SPDX-License-Identifier: GPL-2.0
# SPDX-FileCopyrightText: 2026 The LineageOS Project
import argparse
from pathlib import Path
import re
import subprocess
import sys
import tempfile

CHECK = 'hynitron-touch-protocol'
HYN_CORE = 'mindone/modules/hynitron_touch/hyn_core.c'
HYN_GESTURE = 'mindone/modules/hynitron_touch/hyn_lib/hyn_gesture.c'
HARNESS = Path(__file__).resolve().parent / CHECK / 'harness.c'


def fail(msg):
    raise SystemExit(f'{CHECK}: {msg}')


def extract_function(source, signature):
    start = source.find(signature)
    if start < 0:
        fail(f'function not found: {signature}')
    brace = source.find('{', start)
    if brace < 0:
        fail(f'opening brace not found for {signature}')
    depth = 0
    for idx in range(brace, len(source)):
        ch = source[idx]
        if ch == '{':
            depth += 1
        elif ch == '}':
            depth -= 1
            if depth == 0:
                return source[start:idx + 1]
    fail(f'unterminated function: {signature}')


def check_mt_protocol_b(src):
    init_fn = extract_function(src, 'static int hyn_input_dev_init(')
    m_init = re.search(r'#if HYN_MT_PROTOCOL_B_EN(.*?)#else(.*?)#endif', init_fn, re.S)
    if not m_init:
        fail('HYN_MT_PROTOCOL_B_EN conditional missing in hyn_input_dev_init')
    if 'input_mt_init_slots(' not in m_init.group(1):
        fail('hyn_input_dev_init missing input_mt_init_slots in Protocol B branch')
    if 'ABS_MT_TRACKING_ID' in m_init.group(1):
        fail('hyn_input_dev_init overrides ABS_MT_TRACKING_ID in Protocol B branch')
    after_init = init_fn[m_init.end():]
    if 'ABS_MT_TRACKING_ID' in after_init:
        fail('hyn_input_dev_init overrides ABS_MT_TRACKING_ID after Protocol B init')

    rel_fn = extract_function(src, 'static void release_all_finger(')
    m_rel = re.search(r'#if HYN_MT_PROTOCOL_B_EN(.*?)#else', rel_fn, re.S)
    if not m_rel:
        fail('HYN_MT_PROTOCOL_B_EN conditional missing in release_all_finger')
    if 'ABS_MT_TRACKING_ID' in m_rel.group(1):
        fail('release_all_finger writes ABS_MT_TRACKING_ID manually in Protocol B')
    if 'input_mt_report_slot_state(ts_data->input_dev, MT_TOOL_FINGER, false)' not in m_rel.group(1):
        fail('release_all_finger missing input_mt_report_slot_state(..., false)')

    upd_fn = extract_function(src, 'static void touch_updata(')
    m_upd = re.search(r'#if HYN_MT_PROTOCOL_B_EN(.*?)#else', upd_fn, re.S)
    if not m_upd:
        fail('HYN_MT_PROTOCOL_B_EN conditional missing in touch_updata')
    if 'ABS_MT_TRACKING_ID' in m_upd.group(1):
        fail('touch_updata overwrites ABS_MT_TRACKING_ID in Protocol B')
    if 'input_mt_report_slot_state(dev, MT_TOOL_FINGER, 1)' not in m_upd.group(1):
        fail('touch_updata missing active input_mt_report_slot_state')
    if 'input_mt_report_slot_state(dev, MT_TOOL_FINGER, 0)' not in m_upd.group(1):
        fail('touch_updata missing release input_mt_report_slot_state')


def check_gesture_store(gesture_src):
    fn_src = extract_function(gesture_src, 'static ssize_t hyn_gesture_store(')
    with tempfile.TemporaryDirectory(prefix='hyn-touch-check-') as tmpdir:
        tmp = Path(tmpdir)
        (tmp / 'hyn_gesture_store_extract.inc').write_text(fn_src + '\n', encoding='utf-8')
        bin_path = tmp / 'test'
        subprocess.run(
            [
                'clang', '-std=gnu11', '-Wall', '-Wextra', '-Werror',
                '-Wno-unused-parameter',
                '-fsanitize=address,undefined', '-fno-sanitize-recover=all',
                f'-I{tmp}', str(HARNESS), '-o', str(bin_path),
            ],
            check=True,
        )
        subprocess.run([str(bin_path)], check=True)


def main():
    parser = argparse.ArgumentParser(
        description='Verify hynitron_touch MT Protocol B tracking IDs and ASCII/binary gesture store'
    )
    parser.add_argument('tree', type=Path)
    tree = parser.parse_args().tree.resolve()
    check_mt_protocol_b((tree / HYN_CORE).read_text(encoding='utf-8'))
    check_gesture_store((tree / HYN_GESTURE).read_text(encoding='utf-8'))
    print(f'{CHECK}: PASS (MT Protocol B tracking IDs intact, hyn_gesture_store ASCII/binary/invalid verified)')


if __name__ == '__main__':
    sys.exit(main())
