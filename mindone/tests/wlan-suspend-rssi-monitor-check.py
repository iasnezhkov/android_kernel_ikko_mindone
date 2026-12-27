# SPDX-License-Identifier: GPL-2.0
# SPDX-FileCopyrightText: 2026 The LineageOS Project
import argparse
from pathlib import Path
import re
import subprocess
import sys
import tempfile

CHECK = 'wlan-suspend-rssi-monitor'
LIB_SRC = 'mindone/modules/wlan_drv_gen4m_6789/common/wlan_lib.c'
OID_SRC = 'mindone/modules/wlan_drv_gen4m_6789/common/wlan_oid.c'
VENDOR_SRC = 'mindone/modules/wlan_drv_gen4m_6789/os/linux/gl_vendor.c'
AIS_SRC = 'mindone/modules/wlan_drv_gen4m_6789/mgmt/ais_fsm.c'
FLAGS = ['cc', '-std=gnu11', '-O1', '-g', '-Wall', '-Wextra', '-Werror',
         '-Wno-unused-function', '-Wno-unused-parameter', '-Wno-unused-variable',
         '-Wno-unused-but-set-variable', '-Wno-parentheses-equality',
         '-Wno-sign-compare', '-fsanitize=address,undefined', '-fno-sanitize-recover=all']


def fail(msg):
    raise SystemExit(f'{CHECK}: {msg}')


def extract(source, pattern):
    matches = list(re.finditer(pattern, source, re.S | re.M))
    if len(matches) != 1:
        fail(f'expected 1 match for {pattern}, got {len(matches)}')
    return matches[0].group(0)


def compile_and_run(work, name, code):
    c_path = work / f'{name}.c'
    bin_path = work / name
    c_path.write_text(code)
    res = subprocess.run(FLAGS + [str(c_path), '-o', str(bin_path)],
                         capture_output=True, text=True, timeout=120)
    if res.returncode:
        fail(f'{name} failed to compile:\n{res.stdout}{res.stderr}')
    return subprocess.run([str(bin_path)], capture_output=True, text=True, timeout=120)


def main():
    parser = argparse.ArgumentParser(
        description='ASan/UBSan check for suspend RSSI monitor hysteresis, dedup, and disconnect reset')
    parser.add_argument('tree', type=Path)
    tree = parser.parse_args().tree.resolve()
    here = Path(__file__).resolve().parent / CHECK
    prelude = (here / 'prelude.c').read_text()
    cases = (here / 'cases.c').read_text()

    lib = (tree / LIB_SRC).read_text()
    oid = (tree / OID_SRC).read_text()
    vendor = (tree / VENDOR_SRC).read_text()
    ais = (tree / AIS_SRC).read_text()

    if 'wlanResetRssiMonitorState(prAdapter);' not in ais:
        fail('missing wlanResetRssiMonitorState() on AIS disconnect in ais_fsm.c')
    if 'i4Val < -128' not in vendor or 'i4Val > 127' not in vendor:
        fail('missing int8_t clamping in mtk_cfg80211_vendor_set_rssi_monitoring')

    fn_reset = extract(lib, r'^void\nwlanResetRssiMonitorState\([^\n]*(?:\n.*?)*?^\}')
    fn_build = extract(lib, r'^void\nwlanBuildRssiMonitorCmd\([^\n]*(?:\n.*?)*?^\}')
    fn_sync = extract(lib, r'^void\nwlanSyncRssiMonitor\([^\n]*(?:\n.*?)*?^\}')
    fn_refresh = extract(lib, r'^void\nwlanRefreshSuspendMode\([^\n]*(?:\n.*?)*?^\}')
    fn_oid_rssi = extract(oid, r'^uint32_t\nwlanoidRssiMonitor\([^\n]*(?:\n.*?)*?^\}')
    fn_oid_sus = extract(oid, r'^uint32_t\nwlanoidNotifyFwSuspend\([^\n]*(?:\n.*?)*?^\}')

    joined = '\n'.join([prelude, fn_reset, fn_build, fn_sync, fn_refresh, fn_oid_rssi, fn_oid_sus, cases])

    with tempfile.TemporaryDirectory(prefix=CHECK + '-') as tmp:
        work = Path(tmp)
        res = compile_and_run(work, 'candidate', joined)
        if res.returncode:
            fail(f'candidate failed:\n{res.stdout}{res.stderr}')
        print(res.stdout.rstrip())

        mutants = (
            ('drop-suspend-hyst',
             'fgApplyHyst = fgSuspend &&',
             'fgApplyHyst = 0 &&'),
            ('drop-traffic-guard',
             'fgApplyHyst = fgSuspend &&\n\t\t!prAdapter->fgSuspendTrafficActive',
             'fgApplyHyst = fgSuspend &&\n\t\t1'),
            ('drop-lowlatency-guard',
             '&& !prAdapter->fgEnLowLatencyMode &&\n\t\t!prAdapter->fgHalLowLatencyMode',
             '&& 1'),
            ('drop-max-sentinel-guard',
             'if (i4Max < 0 &&\n\t\t\t    i4Max < i4Rssi + WLAN_SUSPEND_RSSI_HYST_DB)',
             'if (1 &&\n\t\t\t    i4Max < i4Rssi + WLAN_SUSPEND_RSSI_HYST_DB)'),
            ('drop-min-sentinel-guard',
             'if (i4Min > WLAN_RSSI_VALID_MIN &&\n\t\t\t    i4Min > i4Rssi - WLAN_SUSPEND_RSSI_HYST_DB)',
             'if (1 &&\n\t\t\t    i4Min > i4Rssi - WLAN_SUSPEND_RSSI_HYST_DB)'),
            ('drop-sync-dedup',
             'if (prAdapter->fgRssiMonitorApplied == rRssi.enable &&',
             'if (0 &&'),
            ('drop-suspend-sync-call',
             'if (prReq->ucBssIndex == AIS_DEFAULT_INDEX)\n\t\twlanSyncRssiMonitor(prAdapter, fgSuspend);',
             'if (0)\n\t\twlanSyncRssiMonitor(prAdapter, fgSuspend);'),
            ('drop-refresh-sync-call',
             'if (ucBssIndex == AIS_DEFAULT_INDEX)\n\t\t\twlanSyncRssiMonitor(prAdapter, TRUE);',
             'if (0)\n\t\t\twlanSyncRssiMonitor(prAdapter, TRUE);'),
        )
        for name, before, after in mutants:
            if joined.count(before) != 1:
                fail(f'mutant {name} target count={joined.count(before)}')
            mres = compile_and_run(work, name, joined.replace(before, after, 1))
            if mres.returncode == 0:
                fail(f'mutant {name} survived')
            print(f'PASS mutant-killed {name}')

    print(f'{CHECK}: PASS ({len(mutants)} mutants killed)')
    return 0


if __name__ == '__main__':
    sys.exit(main())
