// SPDX-License-Identifier: GPL-2.0
/* Copyright (C) 2026 The LineageOS Project */
#include <assert.h>
#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>
#include <stdio.h>
#include <string.h>

typedef uint8_t u8;
typedef uint32_t u32;
typedef uint64_t u64;
typedef uint32_t __u32;

#define ARRAY_SIZE(a) (sizeof(a) / sizeof((a)[0]))
#define container_of(ptr, type, member) ((type *)((char *)(ptr) - offsetof(type, member)))
#define VENC_MAX_FB_NUM 32
#define VENC_FLAG_ENCODE_TIMEOUT (1U << 0)
#define V4L2_BUF_FLAG_KEYFRAME (1U << 3)
#define VEN_IPI_MSG_ENC_STATE_FRAME 0
#define VEN_IPI_MSG_ENC_STATE_PART 1
#define VEN_IPI_MSG_ENC_STATE_SKIP 2
#define VEN_IPI_MSG_ENC_STATE_ERROR 3

enum vb2_buffer_state {
	VB2_BUF_STATE_ACTIVE = 0,
	VB2_BUF_STATE_DONE = 1,
	VB2_BUF_STATE_ERROR = 2,
};

struct mutex {
	int locked;
	int lock_ops;
};

static void mutex_lock(struct mutex *m)
{
	assert(!m->locked);
	m->locked = 1;
	m->lock_ops++;
}

static void mutex_unlock(struct mutex *m)
{
	assert(m->locked);
	m->locked = 0;
}

static int virt_addr_valid(void *p)
{
	return p != NULL;
}

struct vb2_plane {
	unsigned int bytesused;
};

struct vb2_buffer {
	u64 timestamp;
	enum vb2_buffer_state state;
	struct vb2_plane planes[1];
};

struct vb2_v4l2_buffer {
	struct vb2_buffer vb2_buf;
	u32 flags;
	u32 timecode;
	u32 sequence;
	int done_cnt;
	enum vb2_buffer_state done_state;
};

struct mtk_vcodec_mem {
	size_t size;
	void *va;
	u64 dma_addr;
	int index;
};

struct venc_frm_buf {
	struct mtk_vcodec_mem fb_addr[3];
	int index;
};

struct mtk_video_enc_buf {
	struct vb2_v4l2_buffer vb;
	struct mtk_vcodec_mem bs_buf;
	struct venc_frm_buf frm_buf;
};

struct venc_done_result {
	unsigned int bs_size;
	bool is_key_frm;
	unsigned long bs_va;
	unsigned long frm_va;
	__u32 flags;
	__u32 is_last_slc;
	bool bs_truncated;
};

struct ring_input_list {
	u64 venc_bs_va_list[VENC_MAX_FB_NUM];
	u64 venc_fb_va_list[VENC_MAX_FB_NUM];
	unsigned int bs_size[VENC_MAX_FB_NUM];
	bool is_key_frm[VENC_MAX_FB_NUM];
	u32 is_last_slice[VENC_MAX_FB_NUM];
	u32 flags[VENC_MAX_FB_NUM];
	int read_idx;
	int write_idx;
	int count;
};

struct venc_vsi {
	struct ring_input_list list_free;
};

struct mtk_vcodec_ctx;

struct venc_vcu_inst {
	struct mtk_vcodec_ctx *ctx;
	struct mutex *ctx_ipi_lock;
	int bs_size;
	int is_key_frm;
	unsigned long pending_bs_va;
	unsigned long truncated_bs_vas[4];
	u8 truncated_bs_cnt;
};

struct venc_inst {
	struct mtk_vcodec_ctx *ctx;
	struct venc_vsi *vsi;
	struct venc_vcu_inst vcu_inst;
};

struct mtk_vcodec_ctx {
	struct mutex buf_lock;
	bool async_mode;
	uintptr_t bs_list[33];
	uintptr_t fb_list[33];
	struct venc_inst *inst;
};

struct venc_vcu_ipi_msg_enc {
	u32 state;
	u32 bs_size;
	u32 is_key_frm;
};

#define mtk_vcodec_debug(inst, fmt, ...) ((void)0)
#define mtk_v4l2_debug(level, fmt, ...) ((void)0)
#define mtk_v4l2_err(fmt, ...) ((void)0)
#define SPRINTF(buf, fmt, ...) snprintf(buf, sizeof(buf), fmt, __VA_ARGS__)

static void v4l2_m2m_buf_done(struct vb2_v4l2_buffer *buf, enum vb2_buffer_state state)
{
	assert(buf->vb2_buf.state == VB2_BUF_STATE_ACTIVE);
	buf->vb2_buf.state = state;
	buf->done_cnt++;
	buf->done_state = state;
}

#include "venc_extracted_get_free.inc"

static void get_free_buffers(struct mtk_vcodec_ctx *ctx, struct venc_done_result *res)
{
	assert(ctx->buf_lock.locked == 1);
	venc_get_free_buffers(ctx->inst, &ctx->inst->vsi->list_free, res);
}

#include "venc_extracted_put_buf.inc"

static int sim_send_rc;
static void (*sim_during_send)(struct venc_vcu_inst *vcu, struct mtk_vcodec_mem *bs_buf);

static void vcu_enc_set_ctx(struct venc_vcu_inst *vcu, struct venc_frm_buf *f,
			    struct mtk_vcodec_mem *b)
{
	(void)vcu;
	(void)f;
	(void)b;
}

static int vcu_enc_send_msg(struct venc_vcu_inst *vcu, void *out, size_t len)
{
	(void)out;
	(void)len;
	if (sim_during_send)
		sim_during_send(vcu, (struct mtk_vcodec_mem *)vcu->pending_bs_va);
	return sim_send_rc;
}

static void sim_encode_done(struct venc_vcu_inst *vcu, u32 state, u32 bs_size, u32 is_key_frm)
{
	struct mtk_vcodec_ctx *ctx = vcu->ctx;
	struct venc_vcu_ipi_msg_enc msg = { state, bs_size, is_key_frm };
	void *data = &msg;

	{
#include "venc_extracted_encode_done.inc"
	}
}

static int sim_vcu_encode_tail(struct venc_vcu_inst *vcu, struct venc_frm_buf *frm_buf,
			       struct mtk_vcodec_mem *bs_buf)
{
	int out = 0;
	int ret = 0;

	mutex_lock(vcu->ctx_ipi_lock);
#include "venc_extracted_enc_tail.inc"
	mutex_unlock(vcu->ctx_ipi_lock);
	return ret;
}

static void ring_push(struct ring_input_list *l, u64 bs_idx, u64 fb_idx, u32 sz,
		      bool key, u32 last_slc)
{
	int w = l->write_idx;

	l->venc_bs_va_list[w] = bs_idx;
	l->venc_fb_va_list[w] = fb_idx;
	l->bs_size[w] = sz;
	l->is_key_frm[w] = key;
	l->is_last_slice[w] = last_slc;
	l->flags[w] = 0;
	l->write_idx = (w == VENC_MAX_FB_NUM - 1) ? 0 : w + 1;
	l->count++;
}

static void setup_env(struct mtk_vcodec_ctx *ctx, struct venc_inst *inst,
		      struct venc_vsi *vsi, struct mutex *ipi_lock,
		      struct mtk_video_enc_buf bs[4], struct mtk_video_enc_buf fb[4])
{
	int i;

	memset(ctx, 0, sizeof(*ctx));
	memset(inst, 0, sizeof(*inst));
	memset(vsi, 0, sizeof(*vsi));
	memset(ipi_lock, 0, sizeof(*ipi_lock));
	memset(bs, 0, sizeof(struct mtk_video_enc_buf) * 4);
	memset(fb, 0, sizeof(struct mtk_video_enc_buf) * 4);
	ctx->inst = inst;
	inst->ctx = ctx;
	inst->vsi = vsi;
	inst->vcu_inst.ctx = ctx;
	inst->vcu_inst.ctx_ipi_lock = ipi_lock;
	for (i = 0; i < 4; i++) {
		bs[i].vb.vb2_buf.state = VB2_BUF_STATE_ACTIVE;
		bs[i].bs_buf.index = i;
		bs[i].bs_buf.size = 8192;
		fb[i].vb.vb2_buf.state = VB2_BUF_STATE_ACTIVE;
		fb[i].frm_buf.index = i;
		ctx->bs_list[i + 1] = (uintptr_t)&bs[i].bs_buf;
		ctx->fb_list[i + 1] = (uintptr_t)&fb[i].frm_buf;
	}
	sim_send_rc = 0;
	sim_during_send = NULL;
}

static struct mtk_vcodec_ctx *g_async_ctx;

static void async_put_before_done_cb(struct venc_vcu_inst *vcu, struct mtk_vcodec_mem *bs_buf)
{
	(void)bs_buf;
	ring_push(&vcu->ctx->inst->vsi->list_free, 1, 1, 8192, true, 1);
	mtk_enc_put_buf(g_async_ctx);
	sim_encode_done(vcu, VEN_IPI_MSG_ENC_STATE_PART, 8192, 1);
}

static void fail_after_part_cb(struct venc_vcu_inst *vcu, struct mtk_vcodec_mem *bs_buf)
{
	(void)bs_buf;
	sim_encode_done(vcu, VEN_IPI_MSG_ENC_STATE_PART, 0, 0);
}

int main(void)
{
	struct mtk_vcodec_ctx ctx;
	struct venc_inst inst;
	struct venc_vsi vsi;
	struct mutex ipi_lock;
	struct mtk_video_enc_buf bs[4];
	struct mtk_video_enc_buf fb[4];
	struct venc_done_result hdr_res;

	setup_env(&ctx, &inst, &vsi, &ipi_lock, bs, fb);
	ring_push(&vsi.list_free, 1, 1, 2048, true, 1);
	sim_vcu_encode_tail(&inst.vcu_inst, &fb[1].frm_buf, &bs[1].bs_buf);
	sim_encode_done(&inst.vcu_inst, VEN_IPI_MSG_ENC_STATE_PART, 4096, 1);
	ring_push(&vsi.list_free, 2, 2, 4096, true, 1);
	mtk_enc_put_buf(&ctx);
	assert(bs[0].vb.done_cnt == 1 && bs[0].vb.done_state == VB2_BUF_STATE_DONE &&
	       bs[0].vb.vb2_buf.planes[0].bytesused == 2048);
	assert(fb[0].vb.done_cnt == 1 && fb[0].vb.done_state == VB2_BUF_STATE_DONE);
	assert(bs[1].vb.done_cnt == 1 && bs[1].vb.done_state == VB2_BUF_STATE_ERROR &&
	       bs[1].vb.vb2_buf.planes[0].bytesused == 0);
	assert((bs[1].vb.flags & V4L2_BUF_FLAG_KEYFRAME) == 0);
	assert(fb[1].vb.done_cnt == 1 && fb[1].vb.done_state == VB2_BUF_STATE_ERROR);
	assert(inst.vcu_inst.truncated_bs_cnt == 0);

	setup_env(&ctx, &inst, &vsi, &ipi_lock, bs, fb);
	sim_vcu_encode_tail(&inst.vcu_inst, &fb[0].frm_buf, &bs[0].bs_buf);
	sim_encode_done(&inst.vcu_inst, VEN_IPI_MSG_ENC_STATE_PART, 3000, 0);
	mtk_enc_put_buf(&ctx);
	assert(inst.vcu_inst.truncated_bs_cnt == 0);
	sim_vcu_encode_tail(&inst.vcu_inst, &fb[0].frm_buf, &bs[0].bs_buf);
	sim_encode_done(&inst.vcu_inst, VEN_IPI_MSG_ENC_STATE_FRAME, 1500, 0);
	ring_push(&vsi.list_free, 1, 1, 1500, false, 1);
	mtk_enc_put_buf(&ctx);
	assert(bs[0].vb.done_cnt == 1 && bs[0].vb.done_state == VB2_BUF_STATE_DONE &&
	       bs[0].vb.vb2_buf.planes[0].bytesused == 1500);

	setup_env(&ctx, &inst, &vsi, &ipi_lock, bs, fb);
	sim_vcu_encode_tail(&inst.vcu_inst, &fb[0].frm_buf, &bs[0].bs_buf);
	sim_encode_done(&inst.vcu_inst, VEN_IPI_MSG_ENC_STATE_PART, 4000, 0);
	ring_push(&vsi.list_free, 1, 1, 4000, false, 0);
	mtk_enc_put_buf(&ctx);
	assert(bs[0].vb.done_cnt == 1 && bs[0].vb.done_state == VB2_BUF_STATE_ERROR &&
	       bs[0].vb.vb2_buf.planes[0].bytesused == 0);
	assert(fb[0].vb.done_cnt == 1 && fb[0].vb.done_state == VB2_BUF_STATE_ERROR);

	setup_env(&ctx, &inst, &vsi, &ipi_lock, bs, fb);
	sim_vcu_encode_tail(&inst.vcu_inst, NULL, &bs[0].bs_buf);
	sim_encode_done(&inst.vcu_inst, VEN_IPI_MSG_ENC_STATE_ERROR, 1024, 0);
	ring_push(&vsi.list_free, 1, 0, 1024, false, 1);
	mtk_enc_put_buf(&ctx);
	assert(bs[0].vb.done_cnt == 1 && bs[0].vb.done_state == VB2_BUF_STATE_ERROR &&
	       bs[0].vb.vb2_buf.planes[0].bytesused == 0);

	setup_env(&ctx, &inst, &vsi, &ipi_lock, bs, fb);
	ctx.async_mode = true;
	g_async_ctx = &ctx;
	sim_during_send = async_put_before_done_cb;
	sim_vcu_encode_tail(&inst.vcu_inst, &fb[0].frm_buf, &bs[0].bs_buf);
	assert(bs[0].vb.done_cnt == 1 && bs[0].vb.done_state == VB2_BUF_STATE_ERROR &&
	       bs[0].vb.vb2_buf.planes[0].bytesused == 0);
	assert(inst.vcu_inst.truncated_bs_cnt == 0);
	sim_during_send = NULL;
	bs[0].vb.vb2_buf.state = VB2_BUF_STATE_ACTIVE;
	fb[0].vb.vb2_buf.state = VB2_BUF_STATE_ACTIVE;
	sim_vcu_encode_tail(&inst.vcu_inst, &fb[0].frm_buf, &bs[0].bs_buf);
	sim_encode_done(&inst.vcu_inst, VEN_IPI_MSG_ENC_STATE_FRAME, 1000, 0);
	ring_push(&vsi.list_free, 1, 1, 1000, false, 1);
	mtk_enc_put_buf(&ctx);
	assert(bs[0].vb.done_cnt == 2 && bs[0].vb.done_state == VB2_BUF_STATE_DONE &&
	       bs[0].vb.vb2_buf.planes[0].bytesused == 1000);

	setup_env(&ctx, &inst, &vsi, &ipi_lock, bs, fb);
	sim_send_rc = -22;
	sim_during_send = fail_after_part_cb;
	assert(sim_vcu_encode_tail(&inst.vcu_inst, &fb[0].frm_buf, &bs[0].bs_buf) == -22);
	assert(inst.vcu_inst.pending_bs_va == 0 && inst.vcu_inst.truncated_bs_cnt == 0);

	setup_env(&ctx, &inst, &vsi, &ipi_lock, bs, fb);
	sim_vcu_encode_tail(&inst.vcu_inst, NULL, &bs[0].bs_buf);
	sim_encode_done(&inst.vcu_inst, VEN_IPI_MSG_ENC_STATE_PART, 128, 0);
	ring_push(&vsi.list_free, 1, 0, 128, false, 1);
	memset(&hdr_res, 0, sizeof(hdr_res));
	mutex_lock(&ctx.buf_lock);
	get_free_buffers(&ctx, &hdr_res);
	mutex_unlock(&ctx.buf_lock);
	assert(hdr_res.bs_va == (unsigned long)&bs[0].bs_buf && hdr_res.bs_truncated);

	setup_env(&ctx, &inst, &vsi, &ipi_lock, bs, fb);
	sim_vcu_encode_tail(&inst.vcu_inst, &fb[0].frm_buf, &bs[0].bs_buf);
	ring_push(&vsi.list_free, 1, 1, 8192, false, 0);
	mtk_enc_put_buf(&ctx);
	assert(bs[0].vb.done_cnt == 1 && bs[0].vb.done_state == VB2_BUF_STATE_DONE &&
	       bs[0].vb.vb2_buf.planes[0].bytesused == 8192);
	assert(fb[0].vb.done_cnt == 0 && fb[0].vb.vb2_buf.state == VB2_BUF_STATE_ACTIVE);
	sim_encode_done(&inst.vcu_inst, VEN_IPI_MSG_ENC_STATE_FRAME, 2048, 0);
	ring_push(&vsi.list_free, 2, 1, 2048, false, 1);
	mtk_enc_put_buf(&ctx);
	assert(bs[1].vb.done_cnt == 1 && bs[1].vb.done_state == VB2_BUF_STATE_DONE &&
	       bs[1].vb.vb2_buf.planes[0].bytesused == 2048);
	assert(fb[0].vb.done_cnt == 1 && fb[0].vb.done_state == VB2_BUF_STATE_DONE);

	return 0;
}
