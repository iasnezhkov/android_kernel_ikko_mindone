# SPDX-License-Identifier: GPL-2.0
# SPDX-FileCopyrightText: 2026 The LineageOS Project
import argparse
from pathlib import Path
import re
import sys

CHECK = 'vdec-stop-streaming'
VDEC = 'mindone/modules/mtk_vcodec_dec_v2/mtk-vcodec-dec.c'


def fail(msg):
    raise SystemExit(f'{CHECK}: {msg}')


def main():
    parser = argparse.ArgumentParser(description='Verify mtk-vcodec-dec does not orphan CAPTURE buffers on res_chg or leak dmabuf/used state on stop_streaming')
    parser.add_argument('tree', type=Path)
    tree = parser.parse_args().tree.resolve()
    src = (tree / VDEC).read_text()

    m_res = re.search(r'if \(res_chg\)\s*\{([^}]*)\}', src)
    if not m_res:
        fail('res_chg block not found')
    if 'v4l2_m2m_dst_buf_remove' in m_res.group(1):
        fail('res_chg still pops CAPTURE buffers without returning them to vb2')

    if 'else if (free_frame_buffer->status == FB_ST_FREE)' in src:
        fail('get_free_buffer still checks exact == FB_ST_FREE instead of bitmask')
    if '(free_frame_buffer->status & FB_ST_FREE) &&\n\t\t\t\t!(free_frame_buffer->status & FB_ST_DISPLAY)' not in src:
        fail('get_free_buffer missing bitmask check for FB_ST_FREE without FB_ST_DISPLAY')

    m_stop = re.search(r'still owned by driver after reset, forcing it back(.*?)v4l2_m2m_buf_done\(&dstbuf->vb, VB2_BUF_STATE_ERROR\);', src, re.S)
    if not m_stop:
        fail('stop_streaming fallback block not found')
    body = m_stop.group(1)
    for required in (
        'if (dstbuf->used)',
        'fput(dstbuf->frame_buffer.fb_base[j].dmabuf->file)',
        'dstbuf->used = false;',
        'vb2_set_plane_payload(&dst_vb2_v4l2->vb2_buf, j, 0);',
        'dstbuf->queued_in_vb2 = false;',
        'dstbuf->queued_in_v4l2 = false;',
        'dstbuf->ready_to_display = false;',
    ):
        if required not in body:
            fail(f'stop_streaming fallback missing {required!r}')

    util = (tree / 'mindone/modules/mtk_vcodec_dec_v2/common/mtk_vcodec_util.c').read_text()
    m_sync = re.search(r'int mtk_dma_sync_sg_range\(.*?\n\}', util, re.S)
    if not m_sync:
        fail('mtk_dma_sync_sg_range not found in mtk_vcodec_util.c')
    if 'sg_alloc_table' in m_sync.group(0) or 'kzalloc' in m_sync.group(0):
        fail('mtk_dma_sync_sg_range must sync in-place without per-frame sg_alloc_table/kzalloc')
    if 'dma_sync_sg_for_device(' not in m_sync.group(0) or 'dma_sync_sg_for_cpu(' not in m_sync.group(0):
        fail('mtk_dma_sync_sg_range missing dma_sync_sg_for_device/cpu')

    for req in ('vdec_dma_buf_is_uncached(', 'dc_buf->dma_sgt', 'DMA_ATTR_SKIP_CPU_SYNC'):
        if req not in src:
            fail(f'mtk-vcodec-dec.c missing {req!r}')

    dec_pm = (tree / 'mindone/modules/mtk_vcodec_dec_v2/mtk_vcodec_dec_pm.c').read_text()
    m_flush = re.search(r'void mtk_vcodec_dec_flush_larb_hold\(.*?\n\}', dec_pm, re.S)
    if not m_flush:
        fail('mtk_vcodec_dec_flush_larb_hold not found')
    fb = m_flush.group(0)
    if fb.index('mutex_unlock(&pm->larb_hold_lock);') > fb.index('cancel_delayed_work_sync(&pm->larb_idle_work);'):
        fail('mtk_vcodec_dec_flush_larb_hold must clear larb_held under lock before cancel_delayed_work_sync')
    if 'if (pm->larb_held && !READ_ONCE(pm->mtkdev->is_codec_suspending))' not in dec_pm:
        fail('mtk_vcodec_dec_pm.c must guard mod_delayed_work with !READ_ONCE(is_codec_suspending)')

    dec_drv = (tree / 'mindone/modules/mtk_vcodec_dec_v2/mtk_vcodec_dec_drv.c').read_text()
    if 'WQ_HIGHPRI' not in dec_drv:
        fail('mtk_vcodec_dec_drv.c missing WQ_HIGHPRI on decode_workqueue')
    m_not = re.search(r'static int mtk_vcodec_dec_suspend_notifier\(.*?\n\}', dec_drv, re.S)
    if not m_not:
        fail('mtk_vcodec_dec_suspend_notifier not found')
    nb = m_not.group(0)
    nb_vcp = re.sub(r'#if !IS_ENABLED\(CONFIG_MTK_TINYSYS_VCP_SUPPORT\).*?#endif', '', nb, flags=re.S)
    for req in (
        'WRITE_ONCE(dev->is_codec_suspending, 1);',
        'mtk_vcodec_dec_flush_larb_hold(dev);',
        'WRITE_ONCE(dev->is_codec_suspending, 0);',
    ):
        if req not in nb_vcp:
            fail(f'mtk_vcodec_dec_suspend_notifier missing unconditional {req!r} when VCP_SUPPORT=1')

    m_find = re.search(r'static struct mtk_video_fmt \*mtk_find_fmt_by_pixel\(.*?\n\}', src, re.S)
    if not m_find:
        fail('mtk_find_fmt_by_pixel not found')
    fb_find = m_find.group(0)
    if 'pixelformat != 0' not in fb_find or 'mtk_vdec_formats[k].fourcc != 0' not in fb_find:
        fail('mtk_find_fmt_by_pixel must skip fourcc==0 slots')
    if 'default_cap_fmt_idx' not in fb_find:
        fail('mtk_find_fmt_by_pixel must fall back to default_cap_fmt_idx')

    m_gfmt = re.search(r'static int vidioc_vdec_g_fmt\(.*?\n\}', src, re.S)
    if not m_gfmt:
        fail('vidioc_vdec_g_fmt not found')
    fb_gfmt = m_gfmt.group(0)
    if 'ctx->picinfo.fourcc ? &ctx->picinfo : &ctx->last_decoded_picinfo' not in fb_gfmt:
        fail('vidioc_vdec_g_fmt missing last_decoded_picinfo fallback when picinfo.fourcc==0')
    if 'q_data->bytesperline[i] = pic->buf_w;' not in fb_gfmt:
        fail('vidioc_vdec_g_fmt must derive bytesperline from pic->buf_w')
    if 'q_data->fmt = fmt;' not in fb_gfmt or fb_gfmt.index('q_data->fmt = fmt;') < fb_gfmt.index('return -EINVAL;'):
        fail('vidioc_vdec_g_fmt must validate fmt before mutating q_data->fmt')

    m_gctrl = re.search(r'static int mtk_vdec_g_v_ctrl\(.*?\n\}', src, re.S)
    if not m_gctrl or 'ctx->dpb_size ? ctx->dpb_size : ctx->last_dpb_size' not in m_gctrl.group(0):
        fail('mtk_vdec_g_v_ctrl missing last_dpb_size fallback')

    m_start = re.search(r'static int vb2ops_vdec_start_streaming\(.*?\n\}', src, re.S)
    if not m_start:
        fail('vb2ops_vdec_start_streaming not found')
    fb_start = m_start.group(0)
    for required in (
        'if (V4L2_TYPE_IS_CAPTURE(q->type) && ctx->picinfo.fb_sz[0] > 0) {',
        'unsigned long hw_total = (unsigned long)ctx->picinfo.fb_sz[0] +',
        '(unsigned long)ctx->picinfo.fb_sz[1];',
        'struct vb2_buffer *vb = vb2_get_buffer(q, i);',
        'if (vb->num_planes == 1) {',
        'if (vb2_plane_size(vb, 0) >= hw_total)',
        'for (j = 0; j < vb->num_planes && j < VIDEO_MAX_PLANES; j++) {',
        '(unsigned long)ctx->picinfo.fb_sz[j])',
        'return -EINVAL;',
    ):
        if required not in fb_start:
            fail(f'vb2ops_vdec_start_streaming missing {required!r}')
    guard = fb_start.index('if (V4L2_TYPE_IS_CAPTURE(q->type) && ctx->picinfo.fb_sz[0] > 0) {')
    for mutator, why in (
        ('ctx->state = MTK_STATE_HEADER;', 'promotes ctx->state'),
        ('mtk_vdec_check_vcp_active(ctx', 'pokes VCP'),
        ('*(ctx->ipi_blocked) = false;', 'unblocks IPI'),
        ('mtk_vdec_dvfs_begin_inst(ctx);', 'begins DVFS'),
        ('mtk_vdec_pmqos_begin_inst(ctx);', 'begins PMQoS'),
        ('mtk_vdec_set_param(ctx);', 'pushes decoder params'),
    ):
        if mutator not in fb_start:
            fail(f'vb2ops_vdec_start_streaming lost {mutator!r}')
        if fb_start.index(mutator) < guard:
            fail(f'vb2ops_vdec_start_streaming {why} before rejecting an undersized CAPTURE buffer')

    print(f'{CHECK}: PASS (res_chg, get_free_buffer, stop_streaming, zero-alloc DMA sync, uncached bypass, VCP-safe larb_hold, g_fmt/g_ctrl DRC fallback, start_streaming plane-size gate before state/VCP mutation)')


if __name__ == '__main__':
    sys.exit(main())
