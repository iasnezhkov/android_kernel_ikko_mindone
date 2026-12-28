# SPDX-License-Identifier: GPL-2.0
# SPDX-FileCopyrightText: 2026 The LineageOS Project
import argparse
from pathlib import Path
import re
import subprocess
import sys
import tempfile

CHECK = 'wlan-suspend-fw-own'
CFG_SRC = 'mindone/modules/wlan_drv_gen4m_6789/os/linux/gl_cfg80211.c'
KAL_SRC = 'mindone/modules/wlan_drv_gen4m_6789/os/linux/gl_kal.c'
PDMA_SRC = 'mindone/modules/wlan_drv_gen4m_6789/os/linux/hif/common/hal_pdma.c'
AXI_SRC = 'mindone/modules/wlan_drv_gen4m_6789/os/linux/hif/axi/axi.c'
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
    parser = argparse.ArgumentParser(description='ASan/UBSan check for WLAN suspend FW-own release and resume BSS-indication gate')
    parser.add_argument('tree', type=Path)
    tree = parser.parse_args().tree.resolve()
    here = Path(__file__).resolve().parent / CHECK
    prelude = (here / 'prelude.c').read_text()
    cases = (here / 'cases.c').read_text()

    cfg = (tree / CFG_SRC).read_text()
    kal = (tree / KAL_SRC).read_text()
    pdma = (tree / PDMA_SRC).read_text()
    axi = (tree / AXI_SRC).read_text()

    if '.suspend_late = mtk_axi_suspend_late,' not in axi:
        fail('missing mtk_axi_suspend_late in mtk_axi_pm_ops')

    if not re.search(
        r'#if defined\(CONFIG_ANDROID\) && \(CFG_ENABLE_WAKE_LOCK\)\s*'
        r'if \(!\(prGlueInfo->ulFlag & GLUE_FLAG_HIF_PROCESS\) &&\s*'
        r'KAL_WAKE_LOCK_ACTIVE\(prGlueInfo->prAdapter,\s*prHifThreadWakeLock\)\)\s*'
        r'KAL_WAKE_UNLOCK\(prGlueInfo->prAdapter,\s*prHifThreadWakeLock\);\s*'
        r'#endif',
        kal, re.S,
    ):
        fail('missing CONFIG_ANDROID guard around hif_thread wake unlock')

    if not re.search(
        r'if\s*\(\(READ_ONCE\(prGlueInfo->ulFlag\)\s*&\s*GLUE_FLAG_HIF_PROCESS\)\s*!=\s*'
        r'GLUE_FLAG_HIF_FW_OWN\s*&&\s*!KAL_WAKE_LOCK_ACTIVE\(prGlueInfo->prAdapter,\s*'
        r'prHifThreadWakeLock\)\)',
        kal, re.S,
    ):
        fail('missing FW_OWN-only wakelock bypass in hif_thread')

    fn_rel = extract(kal, r'^void kalReleaseIdleFwOwnOnSuspend\([^\n]*(?:\n.*?)*?^\}')
    fn_sus = extract(cfg, r'^int mtk_cfg80211_suspend\([^\n]*(?:\n.*?)*?^\}')
    fn_res = extract(cfg, r'^int mtk_cfg80211_resume\([^\n]*(?:\n.*?)*?^\}')
    fn_fw = extract(pdma, r'^void halSetFWOwn\([^\n]*(?:\n.*?)*?^\}')
    fn_late = extract(axi, r'^static int mtk_axi_suspend_late\([^\n]*(?:\n.*?)*?^\}')

    if 'KAL_WAKE_LOCK_TIMEOUT' in fn_rel:
        fail('kalReleaseIdleFwOwnOnSuspend must not arm rTimeoutWakeLock')

    joined = '\n'.join([prelude, fn_rel, fn_fw, fn_sus, fn_res, fn_late, cases])

    with tempfile.TemporaryDirectory(prefix=CHECK + '-') as tmp:
        work = Path(tmp)
        res = compile_and_run(work, 'candidate', joined)
        if res.returncode:
            fail(f'candidate failed:\n{res.stdout}{res.stderr}')
        print(res.stdout.rstrip())

        mutants = (
            ('drop-resume-bss-gate',
             'if (READ_ONCE(prAdapter->rWifiVar.rScanInfo.fgSchedScanning) ||\n'
             '\t    READ_ONCE(prAdapter->rWifiVar.rScanInfo.rSchedScanParam\n'
             '\t\t\t      .aprPendingBssDescToInd[0]) != NULL)',
             'if (1)'),
            ('drop-sched-scanning-gate',
             'READ_ONCE(prAdapter->rWifiVar.rScanInfo.fgSchedScanning) ||',
             '0 ||'),
            ('drop-resetting-check',
             'if (kalIsResetting() ||',
             'if (0 ||'),
            ('drop-pwr-refcnt-check',
             'GLUE_GET_REF_CNT(prAdapter->u4PwrCtrlBlockCnt) != 0 ||',
             '0 ||'),
            ('drop-tx-pending-check',
             'wlanGetTxPendingFrameCount(prAdapter) != 0 ||',
             '0 ||'),
            ('drop-cmd-queue-check',
             'READ_ONCE(prAdapter->rPendingCmdQueue.u4NumElem) != 0 ||',
             '0 ||'),
            ('drop-tx-cmd-queue-check',
             'READ_ONCE(prAdapter->rTxCmdQueue.u4NumElem) != 0 ||',
             '0 ||'),
            ('drop-busy-flag-check',
             '(READ_ONCE(pr->ulFlag) & ulBusyMask) != 0)\n\t\treturn;',
             '0)\n\t\treturn;'),
            ('drop-ist-race-guard',
             'nicProcessIST(prAdapter) != WLAN_STATUS_NOT_INDICATING)',
             '0)'),
            ('drop-token-settle-wait',
             'READ_ONCE(pr->rHifInfo.rTokenInfo.u4UsedCnt) == 0)',
             '1)'),
            ('drop-axi-suspend-late-call',
             'kalReleaseIdleFwOwnOnSuspend(prGlueInfo);\n#endif\n\t\t}\n\t}',
             '(void)prGlueInfo;\n#endif\n\t\t}\n\t}'),
            ('drop-skip-fw-own-retry',
             'if (u4Wait > 0 && u4Retry < 2 &&',
             'if (0 && u4Wait > 0 && u4Retry < 2 &&'),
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
