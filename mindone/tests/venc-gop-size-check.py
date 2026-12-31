# SPDX-License-Identifier: GPL-2.0
# SPDX-FileCopyrightText: 2026 The LineageOS Project
import argparse
from pathlib import Path
import re
import sys

CHECK = 'venc-gop-size'
ENC = 'mindone/modules/mtk_vcodec_enc_v2/mtk-vcodec-enc.c'
VCU = 'mindone/modules/mtk_vcodec_enc_v2/venc/venc_vcu_if.c'
COMMON = 'mindone/modules/mtk_vcodec_enc_v2/venc/venc_common_if.c'


def fail(msg):
    raise SystemExit(f'{CHECK}: {msg}')


def main():
    parser = argparse.ArgumentParser(
        description='Verify mtk_vcodec_enc_v2 does not leak default GOP_SIZE=0 onto frame 0 or send 0 as ALL-INTRA'
    )
    parser.add_argument('tree', type=Path)
    tree = parser.parse_args().tree.resolve()
    enc = (tree / ENC).read_text()
    vcu = (tree / VCU).read_text()
    common = (tree / COMMON).read_text()

    m_setup = re.search(
        r'v4l2_ctrl_handler_setup\(&ctx->ctrl_hdl\);\s*ctx->param_change\s*=\s*MTK_ENCODE_PARAM_NONE;',
        enc,
    )
    if not m_setup:
        fail('mtk_vcodec_enc_ctrls_setup must clear ctx->param_change after v4l2_ctrl_handler_setup')

    m_bq = re.search(
        r'static void vb2ops_venc_buf_queue\(struct vb2_buffer \*vb\)(.*?)v4l2_m2m_buf_queue_check',
        enc,
        re.S,
    )
    if not m_bq:
        fail('vb2ops_venc_buf_queue not found')
    bq_body = m_bq.group(1)
    for req in (
        'vb2_start_streaming_called(&ctx->m2m_ctx->out_q_ctx.q)',
        'vb2_start_streaming_called(&ctx->m2m_ctx->cap_q_ctx.q)',
        'mtk_buf->param_change = MTK_ENCODE_PARAM_NONE;',
    ):
        if req not in bq_body:
            fail(f'vb2ops_venc_buf_queue missing {req!r}')

    m_gop = re.search(
        r'case VENC_SET_PARAM_GOP_SIZE:(.*?)break;',
        vcu,
        re.S,
    )
    if not m_gop:
        fail('VENC_SET_PARAM_GOP_SIZE case not found in venc_vcu_if.c')
    if 'enc_param->gop_size ? enc_param->gop_size : ~0U' not in m_gop.group(1):
        fail('VENC_SET_PARAM_GOP_SIZE must translate 0 to ~0U for VCU infinite GOP')

    if 'vsi->config.gop_size = enc_prm->gop_size;' not in common:
        fail('VENC_SET_PARAM_ENC in venc_common_if.c must preserve raw enc_prm->gop_size (0 = infinite GOP)')

    for req in ('venc_dma_buf_is_uncached(', 'dc_buf->dma_sgt', 'DMA_ATTR_SKIP_CPU_SYNC', '&venc_dma_contig_memops'):
        if req not in enc:
            fail(f'mtk-vcodec-enc.c missing {req!r}')

    enc_pm = (tree / 'mindone/modules/mtk_vcodec_enc_v2/mtk_vcodec_enc_pm.c').read_text()
    m_idle = re.search(r'static void mtk_vcodec_enc_larb_idle_work\(.*?\n\}', enc_pm, re.S)
    if not m_idle:
        fail('mtk_vcodec_enc_larb_idle_work not found')
    ib = m_idle.group(0)
    for tok in (
        'mutex_lock(&dev->enc_dvfs_mutex);',
        'mutex_lock(&pm->larb_hold_lock);',
        'mutex_unlock(&pm->larb_hold_lock);',
        'mtk_venc_dvfs_idle_park_locked(dev);',
        'mutex_unlock(&dev->enc_dvfs_mutex);',
    ):
        if tok not in ib:
            fail(f'mtk_vcodec_enc_larb_idle_work missing {tok!r}')
    if not (
        ib.index('mutex_lock(&dev->enc_dvfs_mutex);')
        < ib.index('mutex_lock(&pm->larb_hold_lock);')
        < ib.index('mutex_unlock(&pm->larb_hold_lock);')
        < ib.index('mtk_venc_dvfs_idle_park_locked(dev);')
        < ib.index('mutex_unlock(&dev->enc_dvfs_mutex);')
    ):
        fail('mtk_vcodec_enc_larb_idle_work lock order must be enc_dvfs_mutex -> larb_hold_lock -> park')

    m_flush = re.search(r'void mtk_vcodec_enc_flush_larb_hold\(.*?\n\}', enc_pm, re.S)
    if not m_flush:
        fail('mtk_vcodec_enc_flush_larb_hold not found')
    fb = m_flush.group(0)
    for tok in (
        'mutex_lock(&dev->enc_dvfs_mutex);',
        'mutex_lock(&pm->larb_hold_lock);',
        'mutex_unlock(&pm->larb_hold_lock);',
        'mtk_venc_dvfs_idle_park_locked(dev);',
        'mutex_unlock(&dev->enc_dvfs_mutex);',
        'cancel_delayed_work_sync(&pm->larb_idle_work);',
    ):
        if tok not in fb:
            fail(f'mtk_vcodec_enc_flush_larb_hold missing {tok!r}')
    if not (
        fb.index('mutex_lock(&dev->enc_dvfs_mutex);')
        < fb.index('mutex_lock(&pm->larb_hold_lock);')
        < fb.index('mutex_unlock(&pm->larb_hold_lock);')
        < fb.index('mtk_venc_dvfs_idle_park_locked(dev);')
        < fb.index('mutex_unlock(&dev->enc_dvfs_mutex);')
        < fb.index('cancel_delayed_work_sync(&pm->larb_idle_work);')
    ):
        fail('mtk_vcodec_enc_flush_larb_hold must unlock larb_hold_lock and enc_dvfs_mutex before cancel_delayed_work_sync')
    if 'if (pm->larb_held && !READ_ONCE(dev->is_codec_suspending))' not in enc_pm:
        fail('mtk_vcodec_enc_pm.c must guard mod_delayed_work with !READ_ONCE(is_codec_suspending)')

    m_clkon = re.search(r'void mtk_vcodec_enc_clock_on\(.*?\n\}', enc_pm, re.S)
    if not m_clkon:
        fail('mtk_vcodec_enc_clock_on not found')
    cb = m_clkon.group(0)
    if 'mtk_venc_dvfs_unpark(ctx);' not in cb:
        fail('mtk_vcodec_enc_clock_on missing mtk_venc_dvfs_unpark(ctx)')
    if cb.index('mutex_unlock(&pm->larb_hold_lock);') > cb.index('mtk_venc_dvfs_unpark(ctx);'):
        fail('mtk_vcodec_enc_clock_on must call mtk_venc_dvfs_unpark(ctx) strictly after mutex_unlock(&pm->larb_hold_lock)')

    enc_pm_plat = (tree / 'mindone/modules/mtk_vcodec_enc_v2/mtk_vcodec_enc_pm_plat.c').read_text()
    m_park = re.search(r'void mtk_venc_dvfs_idle_park_locked\(.*?\n\}', enc_pm_plat, re.S)
    if not m_park:
        fail('mtk_venc_dvfs_idle_park_locked not found')
    pb = m_park.group(0)
    if 'park_freq = (u32)dev->venc_freqs[0];' not in pb:
        fail('mtk_venc_dvfs_idle_park_locked must park at park_freq = (u32)dev->venc_freqs[0]')
    if 'min_freq' in pb:
        fail('mtk_venc_dvfs_idle_park_locked must not use min_freq (250 MHz ceil-matches OPP1 instead of OPP0)')
    if 'set_venc_opp(dev, park_freq);' not in pb:
        fail('mtk_venc_dvfs_idle_park_locked missing set_venc_opp(dev, park_freq)')

    m_unprep = re.search(r'void mtk_unprepare_venc_dvfs\(.*?\n\}', enc_pm_plat, re.S)
    if not m_unprep:
        fail('mtk_unprepare_venc_dvfs not found')
    ub = m_unprep.group(0)
    for tok in (
        'mutex_lock(&dev->enc_dvfs_mutex);',
        'mtk_enc_tput_deinit(dev);',
        'mutex_unlock(&dev->enc_dvfs_mutex);',
    ):
        if tok not in ub:
            fail(f'mtk_unprepare_venc_dvfs missing {tok!r}')
    if not (
        ub.index('mutex_lock(&dev->enc_dvfs_mutex);')
        < ub.index('mtk_enc_tput_deinit(dev);')
        < ub.index('mutex_unlock(&dev->enc_dvfs_mutex);')
    ):
        fail('mtk_unprepare_venc_dvfs must serialize mtk_enc_tput_deinit under enc_dvfs_mutex')

    enc_drv = (tree / 'mindone/modules/mtk_vcodec_enc_v2/mtk_vcodec_enc_drv.c').read_text()
    if 'mutex_init(&dev->enc_dvfs_mutex);' in enc_drv:
        fail('mtk_vcodec_enc_drv.c still has duplicate mutex_init(&dev->enc_dvfs_mutex)')
    if 'WQ_HIGHPRI' not in enc_drv:
        fail('mtk_vcodec_enc_drv.c missing WQ_HIGHPRI on encode_workqueue')
    m_not = re.search(r'static int mtk_vcodec_enc_suspend_notifier\(.*?\n\}', enc_drv, re.S)
    if not m_not or m_not.group(0).count('mtk_vcodec_enc_flush_larb_hold(dev);') < 2:
        fail('mtk_vcodec_enc_suspend_notifier must flush larb_hold on both normal and wait_cnt>5 paths')

    print(f'{CHECK}: PASS (ctrl_handler_setup, buf_queue, GOP_SIZE, zero-attach DMA sync, larb_hold suspend safety, idle DVFS park/unpark)')


if __name__ == '__main__':
    sys.exit(main())
