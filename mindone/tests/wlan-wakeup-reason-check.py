# SPDX-License-Identifier: GPL-2.0
# SPDX-FileCopyrightText: 2026 The LineageOS Project
import argparse
from pathlib import Path
import re
import subprocess
import sys
import tempfile

CHECK = 'wlan-wakeup-reason'
RXD_SRC = 'mindone/modules/wlan_drv_gen4m_6789/nic/nic_rxd_v1.c'
RX_SRC = 'mindone/modules/wlan_drv_gen4m_6789/nic/nic_rx.c'
KAL_SRC = 'mindone/modules/wlan_drv_gen4m_6789/os/linux/gl_kal.c'
FLAGS = ['cc', '-std=gnu11', '-O1', '-g', '-Wall', '-Wextra', '-Werror',
         '-Wno-unused-function', '-Wno-unused-parameter', '-Wno-unused-variable',
         '-Wno-sign-compare',
         '-fsanitize=address,undefined', '-fno-sanitize-recover=all']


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
    parser = argparse.ArgumentParser(description='ASan/UBSan check for WLAN wakeup reason logging, 802.11 header-translation gate, deferred 0xed/0x4c un-masking, and kalPrintLog newline termination')
    parser.add_argument('tree', type=Path)
    tree = parser.parse_args().tree.resolve()
    here = Path(__file__).resolve().parent / CHECK
    prelude = (here / 'prelude.c').read_text()
    cases = (here / 'cases.c').read_text()

    rxd = (tree / RXD_SRC).read_text()
    rx = (tree / RX_SRC).read_text()
    kal = (tree / KAL_SRC).read_text()

    if 'nicRxHandleWakeupReason(' not in rx:
        fail('missing nicRxHandleWakeupReason call in nicRxProcessRFBs')
    if 'set_bit(SUSPEND_FLAG_FOR_WAKEUP_REASON,' in rx:
        fail('nic_rx.c must not resurrect SUSPEND_FLAG_FOR_WAKEUP_REASON')

    fn_rxd = extract(rxd, r'^void nic_rxd_v1_check_wakeup_reason\([^\n]*(?:\n.*?)*?^\}')
    fn_def = extract(rx, r'^static u_int8_t nicRxIsDeferredWakeupEvent\([^\n]*(?:\n.*?)*?^\}')
    fn_chk = extract(rx, r'^static void nicRxCheckWakeupReason\([^\n]*(?:\n.*?)*?^\}')
    fn_hdl = extract(rx, r'^static void nicRxHandleWakeupReason\([^\n]*(?:\n.*?)*?^\}')
    fn_log = extract(kal, r'^void kalPrintLog\([^\n]*(?:\n.*?)*?^\}')

    joined = '\n'.join([prelude, fn_rxd, fn_def, fn_chk, fn_hdl, fn_log, cases])

    with tempfile.TemporaryDirectory(prefix=CHECK + '-') as tmp:
        work = Path(tmp)
        res = compile_and_run(work, 'candidate', joined)
        if res.returncode:
            fail(f'candidate failed:\n{res.stdout}{res.stderr}')
        print(res.stdout.rstrip())

        mutants = (
            ('drop-ipv4-newline',
             '"IP Pkt [" IPV4STR ",IPID:0x%04x] wakeup host\\n",',
             '"IP Pkt [" IPV4STR ",IPID:0x%04x] wakeup host",'),
            ('drop-hdr-tran-guard',
             'if (!HAL_RX_STATUS_IS_HEADER_TRAN(prRxStatus)) {',
             'if (0 && !HAL_RX_STATUS_IS_HEADER_TRAN(prRxStatus)) {'),
            ('drop-deferred-event-check',
             'return prEvent->ucEID == EVENT_ID_LAYER_0_EXT_MAGIC_NUM &&\n\t       prEvent->ucExtenEID == EXT_EVENT_ID_MAX_AMSDU_LENGTH_UPDATE;',
             'return FALSE;'),
            ('drop-deferred-more-pending',
             'if (fgMorePending && nicRxIsDeferredWakeupEvent(prAdapter, prSwRfb)) {',
             'if (nicRxIsDeferredWakeupEvent(prAdapter, prSwRfb)) {'),
            ('drop-deferred-min-len-check',
             'u4PktLen - prChipInfo->rxd_size < u4MinEventLen)',
             'u4PktLen - prChipInfo->rxd_size < u4MinEventLen - 1)'),
            ('drop-deferred-max-len-check',
             'if (u4PktLen > CFG_RX_MAX_PKT_SIZE ||',
             'if (0 ||'),
            ('drop-kalprintlog-newline',
             'pr_info("%s%s\\n", WLAN_TAG, buffer);',
             'pr_info("%s%s", WLAN_TAG, buffer);'),
            ('drop-standalone-empty-guard',
             'if (len > 0)\n\t\t\t\tkalPrintTrace(buffer, len);',
             'kalPrintTrace(buffer, len);'),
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
