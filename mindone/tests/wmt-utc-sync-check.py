# SPDX-License-Identifier: GPL-2.0
# SPDX-FileCopyrightText: 2026 The LineageOS Project
import argparse
from pathlib import Path
import re
import subprocess
import sys
import tempfile

CHECK = 'wmt-utc-sync'
CORE_SRC = 'mindone/modules/wmt_drv/common_main/core/wmt_core.c'
LIB_SRC = 'mindone/modules/wmt_drv/common_main/core/wmt_lib.c'
DEV_SRC = 'mindone/modules/wmt_drv/common_main/linux/wmt_dev.c'
FLAGS = ['cc', '-std=gnu11', '-O1', '-g', '-Wall', '-Wextra', '-Werror',
         '-Wno-unused-function', '-Wno-unused-parameter', '-Wno-unused-variable',
         '-Wno-sign-compare', '-fsanitize=address,undefined', '-fno-sanitize-recover=all']


def fail(msg):
    raise SystemExit(f'{CHECK}: {msg}')


def extract(source, pattern):
    matches = list(re.finditer(pattern, source, re.S | re.M))
    if len(matches) != 1:
        fail(f'expected 1 match for {pattern}, got {len(matches)}')
    return matches[0].group(0)


def compile_and_run(work, name, code, extra_flags):
    c_path = work / f'{name}.c'
    bin_path = work / name
    c_path.write_text(code)
    res = subprocess.run(FLAGS + extra_flags + [str(c_path), '-o', str(bin_path)],
                         capture_output=True, text=True, timeout=120)
    if res.returncode:
        fail(f'{name} failed to compile:\n{res.stdout}{res.stderr}')
    return subprocess.run([str(bin_path)], capture_output=True, text=True, timeout=120)


def main():
    parser = argparse.ArgumentParser(description='ASan/UBSan check for WMT UTC time sync gating')
    parser.add_argument('tree', type=Path)
    tree = parser.parse_args().tree.resolve()
    here = Path(__file__).resolve().parent / CHECK
    prelude = (here / 'prelude.c').read_text()
    cases = (here / 'cases.c').read_text()

    core = (tree / CORE_SRC).read_text()
    lib = (tree / LIB_SRC).read_text()
    dev = (tree / DEV_SRC).read_text()

    if not re.search(
        r'#ifdef CONFIG_MTK_CONNSYS_DEDICATED_LOG_PATH\s*'
        r'INIT_WORK\(&pDevWmt->utcSyncWorker, wmt_lib_utc_sync_worker_handler\);\s*'
        r'pDevWmt->utc_sync_timer\.timeoutHandler = wmt_lib_utc_sync_timeout_handler;\s*'
        r'osal_timer_create\(&pDevWmt->utc_sync_timer\);\s*'
        r'osal_timer_start\(&pDevWmt->utc_sync_timer, UTC_SYNC_TIME\);\s*'
        r'#endif',
        lib, re.S,
    ):
        fail('wmt_lib_init utc_sync_timer/utcSyncWorker not guarded by CONFIG_MTK_CONNSYS_DEDICATED_LOG_PATH')

    if not re.search(
        r'#ifdef CONFIG_MTK_CONNSYS_DEDICATED_LOG_PATH\s*'
        r'if \(pDevWmt->utc_sync_timer\.timeoutHandler != NULL\) \{\s*'
        r'osal_timer_stop_sync\(&pDevWmt->utc_sync_timer\);\s*'
        r'cancel_work_sync\(&pDevWmt->utcSyncWorker\);\s*'
        r'\}\s*'
        r'#endif',
        lib, re.S,
    ):
        fail('wmt_lib_deinit missing guarded utc_sync_timer/utcSyncWorker teardown')

    cmd_block = extract(
        core,
        r'#ifdef CONFIG_MTK_CONNSYS_DEDICATED_LOG_PATH\nstatic UINT8 WMT_UTC_SYNC_CMD\[.*?#endif',
    )
    fn_op = extract(core, r'^static INT32 opfunc_utc_time_sync\([^\n]*\)\n\{(?:\n.*?)*?^\}')
    fn_lib = extract(lib, r'^INT32 wmt_lib_utc_time_sync\([^\n]*\)\n\{(?:\n.*?)*?^\}')
    fn_dev = extract(dev, r'^LONG wmt_dev_tm_temp_query\([^\n]*\)\n\{(?:\n.*?)*?^\}')

    joined = '\n'.join([prelude, cmd_block, fn_op, fn_lib, fn_dev, cases])

    with tempfile.TemporaryDirectory(prefix=CHECK + '-') as tmp:
        work = Path(tmp)
        for label, flag in (('mode_a', '-UCONFIG_MTK_CONNSYS_DEDICATED_LOG_PATH'),
                            ('mode_b', '-DCONFIG_MTK_CONNSYS_DEDICATED_LOG_PATH')):
            res = compile_and_run(work, label, joined, [flag])
            if res.returncode:
                fail(f'{label} failed:\n{res.stdout}{res.stderr}')
            print(res.stdout.rstrip())

        mutants = (
            ('opfunc-else-returns-err', '-UCONFIG_MTK_CONNSYS_DEDICATED_LOG_PATH',
             '#else\n\treturn 0;\n#endif\n}\nINT32 wmt_lib_utc_time_sync',
             '#else\n\treturn -1;\n#endif\n}\nINT32 wmt_lib_utc_time_sync'),
            ('lib-unconditional-psm-wake', '-UCONFIG_MTK_CONNSYS_DEDICATED_LOG_PATH',
             'INT32 wmt_lib_utc_time_sync(VOID)\n{\n#ifdef CONFIG_MTK_CONNSYS_DEDICATED_LOG_PATH',
             'INT32 wmt_lib_utc_time_sync(VOID)\n{\n#if 1'),
            ('lib-drop-drv-status-guard', '-DCONFIG_MTK_CONNSYS_DEDICATED_LOG_PATH',
             'wmt_lib_get_drv_status(WMTDRV_TYPE_WMT) != DRV_STS_FUNC_ON ||',
             '0 ||'),
            ('lib-drop-pwr-bit-guard', '-DCONFIG_MTK_CONNSYS_DEDICATED_LOG_PATH',
             'osal_test_bit(WMT_STAT_PWR, &gDevWmt.state) == 0 ||',
             '0 ||'),
            ('lib-drop-stp-rdy-guard', '-DCONFIG_MTK_CONNSYS_DEDICATED_LOG_PATH',
             '!osal_test_bit(WMT_STAT_STP_RDY, &gDevWmt.state))',
             '0)'),
            ('opfunc-drop-pwr-guard', '-DCONFIG_MTK_CONNSYS_DEDICATED_LOG_PATH',
             'if (pWmtOp != NULL && gMtkWmtCtx.eDrvStatus[WMTDRV_TYPE_WMT] != DRV_STS_FUNC_ON)',
             'if (0)'),
            ('dev-temp-unconditional-utc-sync', '-UCONFIG_MTK_CONNSYS_DEDICATED_LOG_PATH',
             '#ifdef CONFIG_MTK_CONNSYS_DEDICATED_LOG_PATH\n\tif ((now_time.tv_sec < sync_log_last_time.tv_sec) ||\n\t\t\t((now_time.tv_sec - sync_log_last_time.tv_sec) > ONE_DAY_LONG)) {\n\t\tsync_log_last_time.tv_sec = now_time.tv_sec;\n\t\twmt_lib_utc_time_sync();\n\t}\n#endif',
             'static struct timespec64 sync_log_last_time = {0, 0};\n\tif ((now_time.tv_sec < sync_log_last_time.tv_sec) ||\n\t\t\t((now_time.tv_sec - sync_log_last_time.tv_sec) > 86400)) {\n\t\tsync_log_last_time.tv_sec = now_time.tv_sec;\n\t\tg_warn_calls++;\n\t\twmt_lib_utc_time_sync();\n\t}'),
        )
        for name, flag, before, after in mutants:
            if joined.count(before) != 1:
                fail(f'mutant {name} target count={joined.count(before)}')
            mres = compile_and_run(work, name, joined.replace(before, after, 1), [flag])
            if mres.returncode == 0:
                fail(f'mutant {name} survived')
            print(f'PASS mutant-killed {name}')

    print(f'{CHECK}: PASS ({len(mutants)} mutants killed)')
    return 0


if __name__ == '__main__':
    sys.exit(main())
