# SPDX-License-Identifier: GPL-2.0
# SPDX-FileCopyrightText: 2026 The LineageOS Project
import argparse
from pathlib import Path
import re
import sys


CHECK = 'mali-reset-recovery'


def require(cond: bool, msg: str) -> None:
    if not cond:
        raise SystemExit(f'FAIL {CHECK}: {msg}')


def main() -> int:
    ap = argparse.ArgumentParser()
    ap.add_argument('kernel_tree', type=Path)
    args = ap.parse_args()
    root = args.kernel_tree / 'mindone/modules'

    common = (root / 'mali_kbase_r54/platform/mtk_platform_common/mtk_platform_common.c').read_text(encoding='utf-8')
    mmu = (root / 'mali_kbase_r54/mmu/mali_kbase_mmu_hw_direct.c').read_text(encoding='utf-8')
    pm = (root / 'mali_kbase_r54/backend/gpu/mali_kbase_pm_driver.c').read_text(encoding='utf-8')
    hdr = (root / 'include/drivers/gpu/mediatek/gpufreq/v2_legacy/include/gpufreq_v2_legacy.h').read_text(encoding='utf-8')
    gf = (root / 'mtk_gpufreq_mt6789/gpufreq_mt6789.c').read_text(encoding='utf-8')

    m_mask = re.search(r'kbdev->exception_mask\s*=\s*([^;]+);', common)
    require(m_mask is not None, 'exception_mask initialization not found in mtk_platform_common.c')
    init_expr = m_mask.group(1)
    require('EXCEPTION_RESET_FAILED' in init_expr, f'EXCEPTION_RESET_FAILED missing from default exception_mask: {init_expr}')
    require('EXCEPTION_BIT_STUCK' not in init_expr, f'EXCEPTION_BIT_STUCK must not be in default exception_mask: {init_expr}')

    m_wait = re.search(r'static int wait_ready\b.*?\n\}', mmu, re.S)
    require(m_wait is not None, 'wait_ready not found in mali_kbase_mmu_hw_direct.c')
    wait_body = m_wait.group(0)
    idx_bug = wait_body.find('EXCEPTION_BIT_STUCK')
    idx_reset = wait_body.find('kbase_reset_gpu_locked')
    require(idx_bug > 0 and idx_reset > idx_bug, 'wait_ready must fall through to kbase_reset_gpu_locked when EXCEPTION_BIT_STUCK is clear')

    m_hard = re.search(
        r'Failed to hard-reset the GPU.*?return -EINVAL;',
        pm,
        re.S,
    )
    require(m_hard is not None, 'hard-reset failure block not found in mali_kbase_pm_driver.c')
    hard_body = m_hard.group(0)
    require('EXCEPTION_RESET_FAILED' in hard_body, 'hard-reset failure path must honor EXCEPTION_RESET_FAILED')
    require('gpufreq_dump_infra_status_try' in hard_body, 'hard-reset failure path must dump infra status before BUG_ON')
    require('BUG_ON(1)' in hard_body, 'hard-reset failure path must trigger warm panic under EXCEPTION_RESET_FAILED')

    require(re.search(r'#define\s+GPUFREQ_LOGE\b[^\n]*\\\n\s*pr_err\(', hdr) is not None, 'GPUFREQ_LOGE must use pr_err')
    require(re.search(r'#define\s+GPUFREQ_LOGB\b.*?pr_err\(', hdr, re.S) is not None, 'GPUFREQ_LOGB must use pr_err')

    m_infra = re.search(r'void __gpufreq_dump_infra_status\b.*?\n\}', gf, re.S)
    require(m_infra is not None, '__gpufreq_dump_infra_status not found')
    infra_body = m_infra.group(0)
    require('GPUFREQ_LOGI(' not in infra_body, '__gpufreq_dump_infra_status must not use GPUFREQ_LOGI (dropped at console_loglevel=4)')
    require('GPUFREQ_LOGE(' in infra_body, '__gpufreq_dump_infra_status must log via GPUFREQ_LOGE')

    print(f'PASS {CHECK}: default mask=EXCEPTION_RESET_FAILED only, wait_ready falls through to GPU reset, hard-reset fail panics with pr_err infra dump')
    return 0


if __name__ == '__main__':
    sys.exit(main())
