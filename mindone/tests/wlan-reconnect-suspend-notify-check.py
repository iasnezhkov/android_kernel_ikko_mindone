# SPDX-License-Identifier: GPL-2.0
# SPDX-FileCopyrightText: 2026 The LineageOS Project
import argparse
from pathlib import Path
import re
import subprocess
import sys
import tempfile

CHECK = 'wlan-reconnect-suspend-notify'
HDR_SRC = 'mindone/modules/wlan_drv_gen4m_6789/include/wlan_lib.h'
LIB_SRC = 'mindone/modules/wlan_drv_gen4m_6789/common/wlan_lib.c'
NIC_SRC = 'mindone/modules/wlan_drv_gen4m_6789/nic/nic.c'
RXD_SRC = 'mindone/modules/wlan_drv_gen4m_6789/nic/nic_rxd_v1.c'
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
    parser = argparse.ArgumentParser(description='ASan/UBSan check for screen-off reconnect suspend restore and Action wakeup parser bounds')
    parser.add_argument('tree', type=Path)
    tree = parser.parse_args().tree.resolve()
    here = Path(__file__).resolve().parent / CHECK
    prelude = (here / 'prelude.c').read_text()
    cases = (here / 'cases.c').read_text()

    hdr = (tree / HDR_SRC).read_text()
    lib = (tree / LIB_SRC).read_text()
    nic = (tree / NIC_SRC).read_text()
    rxd = (tree / RXD_SRC).read_text()

    proto_block = extract(
        hdr,
        r'(?:^struct CMD_SUSPEND_MODE_SETTING;\n\n)?^void wlanBuildSuspendModeCmd\([^\n]*(?:\n.*?)*?\);',
    )
    fn_build = extract(lib, r'^void\nwlanBuildSuspendModeCmd\([^\n]*(?:\n.*?)*?^\}')
    fn_conn = extract(nic, r'^uint32_t nicPmIndicateBssConnected\([^\n]*(?:\n.*?)*?^\}')
    fn_rxd = extract(rxd, r'^void nic_rxd_v1_check_wakeup_reason\([^\n]*(?:\n.*?)*?^\}')

    anchor = 'typedef uint8_t u_int8_t;\n'
    if anchor not in prelude:
        fail('missing typedef anchor in prelude')
    prelude_with_proto = prelude.replace(
        anchor,
        anchor + 'struct ADAPTER;\n' + proto_block + '\n',
        1,
    )
    joined = '\n'.join([prelude_with_proto, fn_build, fn_conn, fn_rxd, cases])

    with tempfile.TemporaryDirectory(prefix=CHECK + '-') as tmp:
        work = Path(tmp)
        res = compile_and_run(work, 'candidate', joined)
        if res.returncode:
            fail(f'candidate failed:\n{res.stdout}{res.stderr}')
        print(res.stdout.rstrip())

        mutants = (
            ('drop-suspend-check',
             'READ_ONCE(prAdapter->prGlueInfo->fgIsInSuspendMode))',
             '1)'),
            ('drop-ais-check',
             'prBssInfo->eNetworkType == NETWORK_TYPE_AIS &&',
             '1 &&'),
            ('drop-status-check',
             'if ((rStatus == WLAN_STATUS_PENDING ||\n'
             '\t     rStatus == WLAN_STATUS_SUCCESS) &&',
             'if (1 &&'),
            ('drop-pending-status',
             'rStatus == WLAN_STATUS_PENDING ||',
             '0 ||'),
            ('drop-action-bounds',
             'u2PktLen >= offsetof(struct WLAN_ACTION_FRAME,\n\t\t\t\t\t\t\tucActionDetails) &&',
             '1 &&'),
            ('drop-low-latency-mdtim',
             '|| prAdapter->fgEnLowLatencyMode ||\n'
             '\t     prAdapter->fgHalLowLatencyMode',
             '|| 0'),
            ('drop-traffic-mdtim',
             '(prAdapter->fgSuspendTrafficActive',
             '(0'),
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
