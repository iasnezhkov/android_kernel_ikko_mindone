// SPDX-License-Identifier: GPL-2.0
/* Copyright (C) 2026 The LineageOS Project */
#include <linux/clk.h>
#include <linux/delay.h>
#include <linux/dma-mapping.h>
#include <linux/interrupt.h>
#include <linux/io.h>
#include <linux/iopoll.h>
#include <linux/ktime.h>
#include <linux/list.h>
#include <linux/module.h>
#include <linux/mutex.h>
#include <linux/of.h>
#include <linux/of_graph.h>
#include <linux/of_platform.h>
#include <linux/platform_device.h>
#include <linux/pm_domain.h>
#include <linux/pm_runtime.h>
#include <linux/spinlock.h>
#include <linux/workqueue.h>
#include <media/media-device.h>
#include <media/v4l2-async.h>
#include <media/v4l2-device.h>
#include <media/v4l2-event.h>
#include <media/v4l2-ioctl.h>
#include <media/videobuf2-dma-contig.h>
#include <media/videobuf2-v4l2.h>
#include <mtk-interconnect.h>

#include "mindone_cam_v4l2.h"

#define ISP6S_DEFAULT_WIDTH		4096
#define ISP6S_DEFAULT_HEIGHT		3072
#define ISP6S_CAMA_MAX_WIDTH		5200U
#define ISP6S_CAMA_DEFAULT_WIDTH	4096
#define ISP6S_CAMA_DEFAULT_HEIGHT	3072
#define ISP6S_PDAF_DEFAULT_BPL		2560U
#define ISP6S_PDAF_DEFAULT_LINES	768U
#define ISP6S_PDAF_MAX_BYTES		(ISP6S_PDAF_DEFAULT_BPL * ISP6S_PDAF_DEFAULT_LINES)
#define ISP6S_RECOVERY_ERR_THRESH	4U
#define ISP6S_CAMSV_BURST_PEAK_KBPS	640000U
#define ISP6S_CAMSV_50MP_PEAK_KBPS	1200000U
#define ISP6S_PDAF_BURST_PEAK_KBPS	128000U
#define ISP6S_CAMA_BURST_PEAK_KBPS	928000U

enum isp6s_node_kind {
	ISP6S_NODE_NONE = 0,
	ISP6S_NODE_CAMSV_RAW,
	ISP6S_NODE_CAMSV_PDAF,
	ISP6S_NODE_CAMA_RAW,
};

struct isp6s_buffer {
	struct vb2_v4l2_buffer vb;
	struct list_head list;
	dma_addr_t dma_addr;
	u64 sof_mono_ns;
	bool latched;
};

struct isp6s_video_node {
	struct mtk_isp6s_v4l2 *isp;
	struct video_device vdev;
	struct media_pad pad;
	struct vb2_queue queue;
	struct mutex lock;
	spinlock_t buf_lock;
	struct list_head pending;
	struct isp6s_buffer *active;
	struct isp6s_buffer *next;
	struct work_struct recovery_work;
	void __iomem *regs;
	int irq;
	enum isp6s_node_kind kind;
	bool registered;
	bool irq_requested;
	bool irq_enabled;
	bool hw_active;
	bool streaming;
	u32 width;
	u32 height;
	u32 pixelformat;
	u32 bytesperline;
	u32 sizeimage;
	u32 sequence;
	u32 error_count;
	u32 drop_count;
	u32 consecutive_errors;
	u32 recovery_count;
	u32 stream_gen;
	u32 recovery_gen;
	u64 last_sof_mono_ns;
};

struct mtk_isp6s_v4l2 {
	struct device *dev;
	struct device *pd_cam;
	struct device *pd_cama;
	struct device *larb13_dev;
	struct device *larb16_dev;
	struct icc_path *camsv_bw;
	struct icc_path *pdaf_bw;
	struct icc_path *cama_bw;
	bool multi_pd;
	struct media_device mdev;
	struct v4l2_device v4l2_dev;
	struct v4l2_async_notifier notifier;
	struct v4l2_subdev *seninf_sd;
	struct v4l2_subdev *seninf_sync_sd;
	struct v4l2_subdev *vcm_sd;
	struct v4l2_subdev *flash_sd;
	struct clk_bulk_data *camsv_clks;
	int num_camsv_clks;
	struct clk_bulk_data *cama_clks;
	int num_cama_clks;
	struct mutex stream_lock;
	unsigned long active_nodes;
	unsigned long seninf_stream_nodes;
	spinlock_t sync_lock;
	struct mindone_frame_sync last_sync;
	struct isp6s_video_node raw_node;
	struct isp6s_video_node pdaf_node;
	struct isp6s_video_node cama_node;
};

static const char *const isp6s_camsv_clk_names[] = {
	"cam",
	"camtg",
	"camsv1",
	"camsv2",
	"camsv3",
	"larb13",
	"larb14",
	"seninf",
	"cam2mm_gals",
	"camtm",
};

static const char *const isp6s_cama_clk_names[] = {
	"rawa_larbx",
	"rawa_cam",
	"rawa_camtg",
};

static inline struct isp6s_buffer *to_isp6s_buf(struct vb2_buffer *vb)
{
	return container_of(to_vb2_v4l2_buffer(vb), struct isp6s_buffer, vb);
}

static inline bool isp6s_node_is_cama(const struct isp6s_video_node *node)
{
	return node->kind == ISP6S_NODE_CAMA_RAW;
}

static inline bool isp6s_node_is_meta(const struct isp6s_video_node *node)
{
	return node->kind == ISP6S_NODE_CAMSV_PDAF;
}

static inline bool isp6s_node_is_raw(const struct isp6s_video_node *node)
{
	return node->kind == ISP6S_NODE_CAMSV_RAW || node->kind == ISP6S_NODE_CAMA_RAW;
}

static u32 isp6s_query_fps_locked(struct mtk_isp6s_v4l2 *isp, u32 fallback_fps)
{
	u32 fps = 0;

	if (isp->seninf_sd &&
	    v4l2_subdev_call(isp->seninf_sd, core, command,
			     MINDONE_V4L2_CMD_GET_FPS, &fps) == 0 &&
	    fps >= 10U && fps <= 120U)
		return fps;
	return fallback_fps;
}

static void isp6s_update_bw_locked(struct mtk_isp6s_v4l2 *isp)
{
	u32 camsv_avg = 0;
	u32 camsv_peak = 0;
	u32 pdaf_avg = 0;
	u32 pdaf_peak = 0;
	u32 cama_avg = 0;
	u32 cama_peak = 0;
	u32 camsv_fps;
	u32 cama_fps;

	if (isp->active_nodes & (BIT(ISP6S_NODE_CAMSV_RAW) | BIT(ISP6S_NODE_CAMSV_PDAF))) {
		camsv_fps = isp6s_query_fps_locked(isp, 30U);
		if (isp->active_nodes & BIT(ISP6S_NODE_CAMSV_RAW)) {
			u32 raw_floor = (isp->raw_node.width > 4096U)
					? ISP6S_CAMSV_50MP_PEAK_KBPS
					: ISP6S_CAMSV_BURST_PEAK_KBPS;

			camsv_avg = (u32)div_u64((u64)isp->raw_node.sizeimage * camsv_fps, 1000ULL);
			camsv_peak = max_t(u32, camsv_avg + (camsv_avg / 2U), raw_floor);
		}
		if (isp->active_nodes & BIT(ISP6S_NODE_CAMSV_PDAF)) {
			pdaf_avg = (u32)div_u64((u64)isp->pdaf_node.sizeimage * camsv_fps, 1000ULL);
			pdaf_peak = max_t(u32, pdaf_avg * 2U, ISP6S_PDAF_BURST_PEAK_KBPS);
			if (!isp->pdaf_bw) {
				camsv_avg += pdaf_avg;
				camsv_peak = max_t(u32, camsv_peak + pdaf_peak,
						   camsv_avg + (camsv_avg / 2U));
			}
		}
	}

	if (isp->active_nodes & BIT(ISP6S_NODE_CAMA_RAW)) {
		cama_fps = isp6s_query_fps_locked(isp, 15U);
		cama_avg = (u32)div_u64((u64)isp->cama_node.sizeimage * cama_fps, 1000ULL);
		cama_peak = max_t(u32, cama_avg + (cama_avg / 2U),
				  ISP6S_CAMA_BURST_PEAK_KBPS);
	}

	if (isp->camsv_bw)
		mtk_icc_set_bw(isp->camsv_bw, kBps_to_icc(camsv_avg),
			       kBps_to_icc(camsv_peak));
	if (isp->pdaf_bw)
		mtk_icc_set_bw(isp->pdaf_bw, kBps_to_icc(pdaf_avg),
			       kBps_to_icc(pdaf_peak));
	if (isp->cama_bw)
		mtk_icc_set_bw(isp->cama_bw, kBps_to_icc(cama_avg),
			       kBps_to_icc(cama_peak));
}

static int isp6s_power_get(struct mtk_isp6s_v4l2 *isp, bool need_cama)
{
	struct device *cam_dev = isp->pd_cam ? isp->pd_cam : isp->dev;
	int ret;

	ret = pm_runtime_resume_and_get(cam_dev);
	if (ret < 0)
		return ret;

	if (need_cama && isp->pd_cama) {
		ret = pm_runtime_resume_and_get(isp->pd_cama);
		if (ret < 0)
			goto err_cam_pd;
	}

	ret = clk_bulk_prepare_enable(isp->num_camsv_clks, isp->camsv_clks);
	if (ret)
		goto err_cama_pd;

	if (need_cama && isp->num_cama_clks > 0) {
		ret = clk_bulk_prepare_enable(isp->num_cama_clks, isp->cama_clks);
		if (ret)
			goto err_camsv_clk;
	}

	if (isp->larb13_dev) {
		ret = pm_runtime_resume_and_get(isp->larb13_dev);
		if (ret < 0)
			goto err_cama_clk;
	}

	if (need_cama && isp->larb16_dev) {
		ret = pm_runtime_resume_and_get(isp->larb16_dev);
		if (ret < 0)
			goto err_larb13;
	}

	return 0;

err_larb13:
	if (isp->larb13_dev)
		pm_runtime_put(isp->larb13_dev);
err_cama_clk:
	if (need_cama && isp->num_cama_clks > 0)
		clk_bulk_disable_unprepare(isp->num_cama_clks, isp->cama_clks);
err_camsv_clk:
	clk_bulk_disable_unprepare(isp->num_camsv_clks, isp->camsv_clks);
err_cama_pd:
	if (need_cama && isp->pd_cama)
		pm_runtime_put(isp->pd_cama);
err_cam_pd:
	pm_runtime_put(cam_dev);
	return ret;
}

static void isp6s_power_put(struct mtk_isp6s_v4l2 *isp, bool need_cama)
{
	struct device *cam_dev = isp->pd_cam ? isp->pd_cam : isp->dev;

	if (need_cama && isp->larb16_dev)
		pm_runtime_put(isp->larb16_dev);
	if (isp->larb13_dev)
		pm_runtime_put(isp->larb13_dev);
	if (need_cama && isp->num_cama_clks > 0)
		clk_bulk_disable_unprepare(isp->num_cama_clks, isp->cama_clks);
	clk_bulk_disable_unprepare(isp->num_camsv_clks, isp->camsv_clks);
	if (need_cama && isp->pd_cama)
		pm_runtime_put(isp->pd_cama);
	pm_runtime_put(cam_dev);
}

static void camsv_hw_reset(void __iomem *regs)
{
	u32 val;

	writel(0x0, regs + CAMSV_REG_SW_CTL);
	writel(0x1, regs + CAMSV_REG_SW_CTL);
	readl_poll_timeout_atomic(regs + CAMSV_REG_SW_CTL, val,
				  (val & 0x3U) == 0x3U, 10, 5000);
	writel(0x4, regs + CAMSV_REG_SW_CTL);
	writel(0x0, regs + CAMSV_REG_SW_CTL);
}

static void cama_hw_reset(void __iomem *regs)
{
	u32 val;

	writel(0x0, regs + CAMA_REG_CTL_SW_CTL);
	writel(0x1, regs + CAMA_REG_CTL_SW_CTL);
	readl_poll_timeout_atomic(regs + CAMA_REG_CTL_SW_CTL, val,
				  (val & 0x2U) == 0x2U, 10, 5000);
	writel(0x4, regs + CAMA_REG_CTL_SW_CTL);
	writel(0x0, regs + CAMA_REG_CTL_SW_CTL);
}

static void isp6s_write_dma_addr(struct isp6s_video_node *node, dma_addr_t dma_addr)
{
	if (isp6s_node_is_cama(node)) {
		writel(lower_32_bits(dma_addr), node->regs + CAMA_REG_IMGO_BASE_ADDR);
		writel(0, node->regs + CAMA_REG_IMGO_OFST_ADDR);
	} else {
		writel(lower_32_bits(dma_addr), node->regs + CAMSV_REG_IMGO_BASE_ADDR);
		writel(0, node->regs + CAMSV_REG_IMGO_OFST_ADDR);
		writel(BIT(0), node->regs + CAMSV_REG_FBC_RCNT_INC);
	}
}

static void isp6s_arm_initial_locked(struct isp6s_video_node *node)
{
	struct isp6s_buffer *buf;

	if (node->active || list_empty(&node->pending))
		return;
	buf = list_first_entry(&node->pending, struct isp6s_buffer, list);
	list_del(&buf->list);
	buf->sof_mono_ns = 0;
	buf->latched = false;
	node->active = buf;
	isp6s_write_dma_addr(node, buf->dma_addr);
}

static void isp6s_arm_next_locked(struct isp6s_video_node *node)
{
	struct isp6s_buffer *buf;

	if (!node->active || node->next || list_empty(&node->pending))
		return;
	buf = list_first_entry(&node->pending, struct isp6s_buffer, list);
	list_del(&buf->list);
	buf->sof_mono_ns = 0;
	buf->latched = false;
	node->next = buf;
	isp6s_write_dma_addr(node, buf->dma_addr);
}

static void isp6s_notify_sync(struct isp6s_video_node *node, unsigned int cmd,
			      u64 boot_ns, u32 seq)
{
	struct mtk_isp6s_v4l2 *isp = node->isp;
	struct mindone_frame_sync sync;
	struct mindone_vcm_state vcm;
	unsigned long flags;

	if (!isp6s_node_is_raw(node))
		return;

	memset(&sync, 0, sizeof(sync));
	sync.sof_boottime_ns = boot_ns;
	sync.sequence = seq;

	spin_lock_irqsave(&isp->sync_lock, flags);
	if (isp->vcm_sd) {
		memset(&vcm, 0, sizeof(vcm));
		if (v4l2_subdev_call(isp->vcm_sd, core, command,
				     MINDONE_V4L2_CMD_GET_VCM_POS, &vcm) == 0)
			sync.vcm_code = vcm.position;
	}

	if (cmd == MINDONE_V4L2_CMD_SOF) {
		isp->last_sync = sync;
		if (isp->seninf_sync_sd)
			v4l2_subdev_call(isp->seninf_sync_sd, core, command, cmd, &sync);
	}

	if (isp->flash_sd)
		v4l2_subdev_call(isp->flash_sd, core, command, cmd, &sync);
	spin_unlock_irqrestore(&isp->sync_lock, flags);
}

static void isp6s_handle_irq_events(struct isp6s_video_node *node,
				    bool got_done, bool got_sof,
				    bool got_expdon, bool got_err)
{
	u64 now_mono_ns = 0;
	u64 now_boot_ns = 0;
	u32 seq_for_sync = 0;
	u32 stale_seq = 0;
	u32 err_cnt_snap = 0;
	u32 drop_cnt_snap = 0;
	bool stale_evicted = false;
	bool need_recovery = false;
	unsigned long flags;

	if (got_sof || got_expdon || got_done) {
		now_mono_ns = ktime_get_ns();
		now_boot_ns = ktime_get_boottime_ns();
	}

	spin_lock_irqsave(&node->buf_lock, flags);
	if (got_err) {
		node->error_count++;
		node->consecutive_errors++;
		if (node->consecutive_errors >= ISP6S_RECOVERY_ERR_THRESH)
			need_recovery = true;
	}

	if (got_done && node->active) {
		if (node->active->latched && node->next) {
			struct isp6s_buffer *done = node->active;

			node->active = node->next;
			node->next = NULL;
			done->vb.vb2_buf.timestamp = done->sof_mono_ns ? done->sof_mono_ns
								       : (node->last_sof_mono_ns
									  ? node->last_sof_mono_ns
									  : now_mono_ns);
			done->vb.sequence = node->sequence++;
			done->vb.field = V4L2_FIELD_NONE;
			vb2_set_plane_payload(&done->vb.vb2_buf, 0, node->sizeimage);
			vb2_buffer_done(&done->vb.vb2_buf,
					got_err ? VB2_BUF_STATE_ERROR : VB2_BUF_STATE_DONE);
			if (!got_err)
				node->consecutive_errors = 0;
		} else {
			node->drop_count++;
		}
	}

	if (got_sof) {
		if (node->active && node->active->latched && node->next) {
			struct isp6s_buffer *stale = node->active;

			node->active = node->next;
			node->next = NULL;
			stale->vb.vb2_buf.timestamp = stale->sof_mono_ns ? stale->sof_mono_ns
									 : now_mono_ns;
			stale->vb.sequence = node->sequence++;
			stale->vb.field = V4L2_FIELD_NONE;
			stale_seq = stale->vb.sequence;
			vb2_set_plane_payload(&stale->vb.vb2_buf, 0, node->sizeimage);
			vb2_buffer_done(&stale->vb.vb2_buf, VB2_BUF_STATE_ERROR);
			stale_evicted = true;
			err_cnt_snap = node->error_count;
			drop_cnt_snap = node->drop_count;
		}
		node->last_sof_mono_ns = now_mono_ns;
		if (node->active) {
			if (!node->active->latched || isp6s_node_is_cama(node) ||
			    !node->active->sof_mono_ns)
				node->active->sof_mono_ns = now_mono_ns;
			node->active->latched = true;
		}
		isp6s_arm_next_locked(node);
	}

	if (got_sof || got_expdon)
		seq_for_sync = node->sequence;
	spin_unlock_irqrestore(&node->buf_lock, flags);

	if (stale_evicted && node->isp && node->isp->dev)
		dev_warn_ratelimited(node->isp->dev,
				     "%s: stale frame seq=%u evicted on SOF without DONE (err=%u drop=%u)\n",
				     node->vdev.name, stale_seq, err_cnt_snap, drop_cnt_snap);
	if (got_sof) {
		struct v4l2_event ev = {
			.type = V4L2_EVENT_FRAME_SYNC,
			.u.frame_sync.frame_sequence = seq_for_sync,
		};

		v4l2_event_queue(&node->vdev, &ev);
		isp6s_notify_sync(node, MINDONE_V4L2_CMD_SOF, now_boot_ns, seq_for_sync);
	}
	if (got_expdon)
		isp6s_notify_sync(node, MINDONE_V4L2_CMD_EXPDON, now_boot_ns, seq_for_sync);
	if (need_recovery && READ_ONCE(node->hw_active)) {
		WRITE_ONCE(node->recovery_gen, READ_ONCE(node->stream_gen));
		schedule_work(&node->recovery_work);
	}
}

static irqreturn_t camsv_irq_handler(int irq, void *priv)
{
	struct isp6s_video_node *node = priv;
	u32 status;

	if (!READ_ONCE(node->hw_active))
		return IRQ_NONE;

	status = readl(node->regs + CAMSV_REG_INT_STATUS);
	if (!status)
		return IRQ_NONE;

	isp6s_handle_irq_events(node,
				!!(status & CAMSV_INT_HW_PASS1_DONE),
				!!(status & CAMSV_INT_SOF),
				!!(status & CAMSV_INT_EXPDON),
				!!(status & CAMSV_INT_ERR_MASK));
	return IRQ_HANDLED;
}

static irqreturn_t cama_irq_handler(int irq, void *priv)
{
	struct isp6s_video_node *node = priv;
	u32 status;
	u32 dma_status;
	u32 warn_status;

	if (!READ_ONCE(node->hw_active))
		return IRQ_NONE;

	status = readl(node->regs + CAMA_REG_CTL_RAW_INT_STATUS);
	dma_status = readl(node->regs + CAMA_REG_CTL_RAW_INT2_STATUS);
	warn_status = readl(node->regs + CAMA_REG_CTL_RAW_INT5_STATUS);
	if (!status && !dma_status && !warn_status)
		return IRQ_NONE;

	if (((status & CAMA_INT_ERR_MASK) || (warn_status & CAMA_INT5_IMGO_ERR)) &&
	    node->isp && node->isp->dev) {
		dev_warn_ratelimited(node->isp->dev,
				     "cam_a err: int=0x%08x int2=0x%08x int5=0x%08x imgo_err=0x%08x tg_st=0x%08x fbc2=0x%08x\n",
				     status, dma_status, warn_status,
				     readl(node->regs + CAMA_REG_IMGO_ERR_STAT),
				     readl(node->regs + CAMA_REG_TG_INTER_ST),
				     readl(node->regs + CAMA_REG_FBC_IMGO_CTL2));
	}

	isp6s_handle_irq_events(node,
				!!(dma_status & CAMA_INT2_IMGO_DONE),
				!!(status & CAMA_INT_SOF),
				!!(status & CAMA_INT_EXPDON),
				!!((status & CAMA_INT_ERR_MASK) ||
				   (warn_status & CAMA_INT5_IMGO_ERR)));
	return IRQ_HANDLED;
}

static void isp6s_configure_hw_start(struct isp6s_video_node *node)
{
	bool is_meta = isp6s_node_is_meta(node);
	u32 grab_pxl = is_meta ? node->bytesperline : node->width;
	unsigned long flags;

	if (isp6s_node_is_cama(node)) {
		cama_hw_reset(node->regs);
		writel(0, node->regs + CAMA_REG_CTL_RAW_INT_EN);
		writel(0, node->regs + CAMA_REG_CTL_RAW_INT2_EN);
		writel(0, node->regs + CAMA_REG_CTL_RAW_INT5_EN);
		writel(readl(node->regs + CAMA_REG_CTL_MISC) &
		       ~(CAMA_CTL_MISC_DB_EN | CAMA_CTL_MISC_DB_HOLD),
		       node->regs + CAMA_REG_CTL_MISC);
		writel(0, node->regs + CAMA_REG_CTL_TWIN_STATUS);
		writel(CAMA_CTL_SEL_IMG_TG, node->regs + CAMA_REG_CTL_SEL);
		writel(0, node->regs + CAMA_REG_CTL_SEL2);
		writel(CAMA_CTL_FMT_IMGO_RAW10P | CAMA_CTL_FMT_PIX_BUS_2PXL |
		       CAMA_CTL_FMT_TG_RAW10,
		       node->regs + CAMA_REG_CTL_FMT_SEL);
		writel(CAMA_CTL_FMT2_PIX_BUS_2PXL, node->regs + CAMA_REG_CTL_FMT2_SEL);
		writel(CAMA_CTL_EN_TG_R1 | CAMA_CTL_EN_SEP_R1 |
		       CAMA_CTL_EN_PAK_R1 | CAMA_CTL_EN_CRP_R3,
		       node->regs + CAMA_REG_CTL_EN);
		writel(0, node->regs + CAMA_REG_CTL_EN2);
		writel(CAMA_CTL_EN3_MRG_R3, node->regs + CAMA_REG_CTL_EN3);
		writel(CAMA_CTL_DMA_IMGO_R1, node->regs + CAMA_REG_CTL_DMA_EN);
		writel(0, node->regs + CAMA_REG_CTL_DMA2_EN);
		writel(0, node->regs + CAMA_REG_DMA_FH_EN1);
		writel((readl(node->regs + CAMA_REG_PAK_R1_CONT) & ~(0x1fU << 16)) |
		       CAMA_PAK_R1_IN_BIT_14,
		       node->regs + CAMA_REG_PAK_R1_CONT);
		writel(CAMA_SEP_R1_SRAM_DEF, node->regs + CAMA_REG_SEP_R1_CTL);
		writel((node->width - 1U) << 16, node->regs + CAMA_REG_SEP_R1_CROP);
		writel(node->height, node->regs + CAMA_REG_SEP_R1_VSIZE);
		writel(CAMA_MRG_R3_CTL_DEF, node->regs + CAMA_REG_MRG_R3_CTL);
		writel((node->width - 1U) << 16, node->regs + CAMA_REG_MRG_R3_CROP);
		writel(node->height, node->regs + CAMA_REG_MRG_R3_VSIZE);
		writel(((node->width >> 1) - 1U) << 16, node->regs + CAMA_REG_CRP_R3_X_POS);
		writel((node->height - 1U) << 16, node->regs + CAMA_REG_CRP_R3_Y_POS);
		writel(node->width << 16, node->regs + CAMA_REG_TG_SEN_GRAB_PXL);
		writel(node->height << 16, node->regs + CAMA_REG_TG_SEN_GRAB_LIN);
		writel((readl(node->regs + CAMA_REG_TG_PATH_CFG) & ~(0x3U << 20)) |
		       CAMA_TG_PATH_CFG_2PXL,
		       node->regs + CAMA_REG_TG_PATH_CFG);
		writel(ISP6S_TG_SEN_MODE_TIME_STP | ISP6S_TG_SEN_MODE_DBL_DATA_BUS,
		       node->regs + CAMA_REG_TG_SEN_MODE);
		writel(0, node->regs + CAMA_REG_IMGO_OFST_ADDR);
		writel(node->bytesperline - 1U, node->regs + CAMA_REG_IMGO_XSIZE);
		writel(node->height - 1U, node->regs + CAMA_REG_IMGO_YSIZE);
		writel(node->bytesperline, node->regs + CAMA_REG_IMGO_STRIDE);
		writel(ISP6S_V3_IMGO_DRS, node->regs + CAMA_REG_IMGO_DRS);
		writel(ISP6S_V3_IMGO_CON, node->regs + CAMA_REG_IMGO_CON);
		writel(ISP6S_V3_IMGO_CON2, node->regs + CAMA_REG_IMGO_CON2);
		writel(ISP6S_V3_IMGO_CON3, node->regs + CAMA_REG_IMGO_CON3);
		writel(0, node->regs + CAMA_REG_IMGO_CROP);
		writel(ISP6S_FBC_RESET, node->regs + CAMA_REG_FBC_IMGO_CTL1);
		writel(0, node->regs + CAMA_REG_FBC_IMGO_CTL1);

		spin_lock_irqsave(&node->buf_lock, flags);
		isp6s_arm_initial_locked(node);
		spin_unlock_irqrestore(&node->buf_lock, flags);

		writel((readl(node->regs + CAMA_REG_CTL_MISC) &
			~(CAMA_CTL_MISC_DB_HOLD | (0xffU << 16))) |
		       CAMA_CTL_MISC_DB_EN | CAMA_CTL_MISC_CAMA_SEL,
		       node->regs + CAMA_REG_CTL_MISC);

		(void)readl(node->regs + CAMA_REG_CTL_RAW_INT_STATUS);
		(void)readl(node->regs + CAMA_REG_CTL_RAW_INT2_STATUS);
		(void)readl(node->regs + CAMA_REG_CTL_RAW_INT5_STATUS);

		WRITE_ONCE(node->hw_active, true);
		smp_wmb();
		writel(CAMA_INT_CAPTURE_MASK, node->regs + CAMA_REG_CTL_RAW_INT_EN);
		writel(CAMA_INT2_IMGO_DONE, node->regs + CAMA_REG_CTL_RAW_INT2_EN);
		writel(CAMA_INT5_IMGO_ERR, node->regs + CAMA_REG_CTL_RAW_INT5_EN);
		if (!node->irq_enabled) {
			enable_irq(node->irq);
			node->irq_enabled = true;
		}
		writel(ISP6S_TG_SEN_MODE_CMOS_EN | ISP6S_TG_SEN_MODE_TIME_STP |
		       ISP6S_TG_SEN_MODE_DBL_DATA_BUS,
		       node->regs + CAMA_REG_TG_SEN_MODE);
		writel(BIT(0), node->regs + CAMA_REG_TG_VF_CON);
		return;
	}

	camsv_hw_reset(node->regs);
	writel(0, node->regs + CAMSV_REG_INT_EN);
	writel(readl(node->regs + CAMSV_REG_SPARE0) & ~0x80U,
	       node->regs + CAMSV_REG_SPARE0);
	writel(readl(node->regs + CAMSV_REG_CLK_EN) | 0x8005U,
	       node->regs + CAMSV_REG_CLK_EN);
	writel(CAMSV_MOD_TG_EN | CAMSV_MOD_PAK_EN | CAMSV_MOD_IMGO_EN |
	       CAMSV_MOD_DB_LOAD_SRC,
	       node->regs + CAMSV_REG_MODULE_EN);
	writel(is_meta ? CAMSV_FMT_RAW8 : CAMSV_FMT_RAW10,
	       node->regs + CAMSV_REG_FMT_SEL);
	writel(is_meta ? CAMSV_PAK_RAW8 : CAMSV_PAK_RAW10,
	       node->regs + CAMSV_REG_PAK);
	writel((readl(node->regs + CAMSV_REG_TG_PATH_CFG) & ~0x001f0000U) | 0x000e0000U,
	       node->regs + CAMSV_REG_TG_PATH_CFG);
	writel(0, node->regs + CAMSV_REG_DMA_FH_EN);
	writel(grab_pxl << 16, node->regs + CAMSV_REG_TG_SEN_GRAB_PXL);
	writel(node->height << 16, node->regs + CAMSV_REG_TG_SEN_GRAB_LIN);
	writel(ISP6S_TG_SEN_MODE_TIME_STP | ISP6S_TG_SEN_MODE_DBL_DATA_BUS,
	       node->regs + CAMSV_REG_TG_SEN_MODE);
	writel(0, node->regs + CAMSV_REG_IMGO_OFST_ADDR);
	writel(node->bytesperline - 1U, node->regs + CAMSV_REG_IMGO_XSIZE);
	writel(node->height - 1U, node->regs + CAMSV_REG_IMGO_YSIZE);
	writel((node->bytesperline & 0xffffU) | BIT(27) | (0x03U << 16),
	       node->regs + CAMSV_REG_IMGO_STRIDE);
	writel(CAMSV_IMGO_CON_VAL, node->regs + CAMSV_REG_IMGO_CON);
	writel(CAMSV_IMGO_CON2_VAL, node->regs + CAMSV_REG_IMGO_CON2);
	writel(CAMSV_IMGO_CON3_VAL, node->regs + CAMSV_REG_IMGO_CON3);
	writel(0, node->regs + CAMSV_REG_IMGO_CROP);
	writel(ISP6S_FBC_RESET, node->regs + CAMSV_REG_FBC_IMGO_CTL1);
	writel(CAMSV_FBC_ENABLE, node->regs + CAMSV_REG_FBC_IMGO_CTL1);

	spin_lock_irqsave(&node->buf_lock, flags);
	isp6s_arm_initial_locked(node);
	spin_unlock_irqrestore(&node->buf_lock, flags);

	writel(CAMSV_MOD_TG_EN | CAMSV_MOD_PAK_EN | CAMSV_MOD_IMGO_EN |
	       CAMSV_MOD_DB_LOAD_SRC | CAMSV_MOD_DB_EN,
	       node->regs + CAMSV_REG_MODULE_EN);

	(void)readl(node->regs + CAMSV_REG_INT_STATUS);

	WRITE_ONCE(node->hw_active, true);
	smp_wmb();
	writel(is_meta ? CAMSV_INT_META_CAPTURE_MASK : CAMSV_INT_CAPTURE_MASK,
	       node->regs + CAMSV_REG_INT_EN);
	if (!node->irq_enabled) {
		enable_irq(node->irq);
		node->irq_enabled = true;
	}
	writel(ISP6S_TG_SEN_MODE_CMOS_EN | ISP6S_TG_SEN_MODE_TIME_STP |
	       ISP6S_TG_SEN_MODE_DBL_DATA_BUS,
	       node->regs + CAMSV_REG_TG_SEN_MODE);
	writel(BIT(0), node->regs + CAMSV_REG_TG_VF_CON);
}

static void isp6s_configure_hw_stop(struct isp6s_video_node *node)
{
	if (isp6s_node_is_cama(node)) {
		writel(0, node->regs + CAMA_REG_CTL_RAW_INT_EN);
		writel(0, node->regs + CAMA_REG_CTL_RAW_INT2_EN);
		writel(0, node->regs + CAMA_REG_CTL_RAW_INT5_EN);
		writel(readl(node->regs + CAMA_REG_TG_VF_CON) & ~BIT(0),
		       node->regs + CAMA_REG_TG_VF_CON);
		writel(readl(node->regs + CAMA_REG_TG_SEN_MODE) & ~ISP6S_TG_SEN_MODE_CMOS_EN,
		       node->regs + CAMA_REG_TG_SEN_MODE);
		writel(0, node->regs + CAMA_REG_CTL_DMA_EN);
		writel(0, node->regs + CAMA_REG_CTL_EN);
		writel(0, node->regs + CAMA_REG_CTL_EN3);
		(void)readl(node->regs + CAMA_REG_CTL_RAW_INT_STATUS);
		(void)readl(node->regs + CAMA_REG_CTL_RAW_INT2_STATUS);
		(void)readl(node->regs + CAMA_REG_CTL_RAW_INT5_STATUS);
		if (node->irq_enabled) {
			disable_irq(node->irq);
			node->irq_enabled = false;
		}
		(void)readl(node->regs + CAMA_REG_CTL_RAW_INT_STATUS);
		(void)readl(node->regs + CAMA_REG_CTL_RAW_INT2_STATUS);
		(void)readl(node->regs + CAMA_REG_CTL_RAW_INT5_STATUS);
		WRITE_ONCE(node->hw_active, false);
		cama_hw_reset(node->regs);
		return;
	}

	writel(0, node->regs + CAMSV_REG_INT_EN);
	writel(readl(node->regs + CAMSV_REG_TG_VF_CON) & ~BIT(0),
	       node->regs + CAMSV_REG_TG_VF_CON);
	writel(readl(node->regs + CAMSV_REG_TG_SEN_MODE) & ~ISP6S_TG_SEN_MODE_CMOS_EN,
	       node->regs + CAMSV_REG_TG_SEN_MODE);
	writel(0, node->regs + CAMSV_REG_MODULE_EN);
	(void)readl(node->regs + CAMSV_REG_INT_STATUS);
	if (node->irq_enabled) {
		disable_irq(node->irq);
		node->irq_enabled = false;
	}
	(void)readl(node->regs + CAMSV_REG_INT_STATUS);
	WRITE_ONCE(node->hw_active, false);
	camsv_hw_reset(node->regs);
}

static void isp6s_recovery_work(struct work_struct *work)
{
	struct isp6s_video_node *node = container_of(work, struct isp6s_video_node, recovery_work);
	u32 gen = READ_ONCE(node->recovery_gen);
	unsigned long flags;

	if (!READ_ONCE(node->streaming) || READ_ONCE(node->stream_gen) != gen)
		return;
	mutex_lock(&node->lock);
	if (!READ_ONCE(node->streaming) || node->stream_gen != gen) {
		mutex_unlock(&node->lock);
		return;
	}
	isp6s_configure_hw_stop(node);
	spin_lock_irqsave(&node->buf_lock, flags);
	if (node->next) {
		node->next->latched = false;
		node->next->sof_mono_ns = 0;
		list_add(&node->next->list, &node->pending);
		node->next = NULL;
	}
	if (node->active) {
		node->active->latched = false;
		node->active->sof_mono_ns = 0;
		list_add(&node->active->list, &node->pending);
		node->active = NULL;
	}
	node->consecutive_errors = 0;
	node->recovery_count++;
	spin_unlock_irqrestore(&node->buf_lock, flags);
	isp6s_configure_hw_start(node);
	mutex_unlock(&node->lock);
}

static int isp6s_route_seninf_locked(struct isp6s_video_node *node, bool enable)
{
	struct mtk_isp6s_v4l2 *isp = node->isp;
	struct mindone_seninf_route route;

	if (!isp->seninf_sd)
		return 0;

	memset(&route, 0, sizeof(route));
	if (node->kind == ISP6S_NODE_CAMA_RAW)
		route.target = MINDONE_SENINF_TARGET_CAMA_RAW;
	else if (node->kind == ISP6S_NODE_CAMSV_PDAF)
		route.target = MINDONE_SENINF_TARGET_CAMSV_PDAF;
	else
		route.target = MINDONE_SENINF_TARGET_CAMSV_RAW;
	route.width = isp6s_node_is_meta(node) ? node->bytesperline : node->width;
	route.height = node->height;
	route.enable = enable;
	return v4l2_subdev_call(isp->seninf_sd, core, command,
				MINDONE_V4L2_CMD_SENINF_ROUTE, &route);
}

static int isp6s_queue_setup(struct vb2_queue *vq, unsigned int *nbuffers,
			     unsigned int *nplanes, unsigned int sizes[],
			     struct device *alloc_devs[])
{
	struct isp6s_video_node *node = vb2_get_drv_priv(vq);

	if (*nbuffers < 3)
		*nbuffers = 3;
	if (*nplanes)
		return sizes[0] < node->sizeimage ? -EINVAL : 0;
	*nplanes = 1;
	sizes[0] = node->sizeimage;
	return 0;
}

static int isp6s_buf_prepare(struct vb2_buffer *vb)
{
	struct isp6s_video_node *node = vb2_get_drv_priv(vb->vb2_queue);
	struct isp6s_buffer *buf = to_isp6s_buf(vb);

	if (vb2_plane_size(vb, 0) < node->sizeimage)
		return -EINVAL;
	buf->dma_addr = vb2_dma_contig_plane_dma_addr(vb, 0);
	buf->sof_mono_ns = 0;
	buf->latched = false;
	vb2_set_plane_payload(vb, 0, node->sizeimage);
	return 0;
}

static void isp6s_buf_queue(struct vb2_buffer *vb)
{
	struct isp6s_video_node *node = vb2_get_drv_priv(vb->vb2_queue);
	struct isp6s_buffer *buf = to_isp6s_buf(vb);
	unsigned long flags;

	spin_lock_irqsave(&node->buf_lock, flags);
	list_add_tail(&buf->list, &node->pending);
	spin_unlock_irqrestore(&node->buf_lock, flags);
}

static void isp6s_return_buffers(struct isp6s_video_node *node, enum vb2_buffer_state state)
{
	struct isp6s_buffer *buf, *tmp;
	unsigned long flags;

	spin_lock_irqsave(&node->buf_lock, flags);
	if (node->active) {
		vb2_buffer_done(&node->active->vb.vb2_buf, state);
		node->active = NULL;
	}
	if (node->next) {
		vb2_buffer_done(&node->next->vb.vb2_buf, state);
		node->next = NULL;
	}
	list_for_each_entry_safe(buf, tmp, &node->pending, list) {
		list_del(&buf->list);
		vb2_buffer_done(&buf->vb.vb2_buf, state);
	}
	spin_unlock_irqrestore(&node->buf_lock, flags);
}

static int isp6s_start_streaming(struct vb2_queue *vq, unsigned int count)
{
	struct isp6s_video_node *node = vb2_get_drv_priv(vq);
	struct mtk_isp6s_v4l2 *isp = node->isp;
	bool is_cama = isp6s_node_is_cama(node);
	unsigned long node_bit = BIT(node->kind);
	unsigned long conflict_mask;
	int ret;

	conflict_mask = is_cama ? (BIT(ISP6S_NODE_CAMSV_RAW) |
				   BIT(ISP6S_NODE_CAMSV_PDAF) |
				   BIT(ISP6S_NODE_CAMA_RAW))
				: (BIT(ISP6S_NODE_CAMA_RAW) | node_bit);

	mutex_lock(&isp->stream_lock);
	if (isp->active_nodes & conflict_mask) {
		mutex_unlock(&isp->stream_lock);
		ret = -EBUSY;
		goto err_bufs;
	}
	isp->active_nodes |= node_bit;
	isp6s_update_bw_locked(isp);
	mutex_unlock(&isp->stream_lock);

	ret = isp6s_power_get(isp, is_cama);
	if (ret)
		goto err_claim;

	node->sequence = 0;
	node->last_sof_mono_ns = 0;
	node->consecutive_errors = 0;
	WRITE_ONCE(node->stream_gen, node->stream_gen + 1U);
	isp6s_configure_hw_start(node);
	WRITE_ONCE(node->streaming, true);

	mutex_lock(&isp->stream_lock);
	ret = isp6s_route_seninf_locked(node, true);
	if (!ret && isp->seninf_sd) {
		if (!isp->seninf_stream_nodes)
			ret = v4l2_subdev_call(isp->seninf_sd, video, s_stream, 1);
		if (ret)
			isp6s_route_seninf_locked(node, false);
		else
			isp->seninf_stream_nodes |= node_bit;
	}
	mutex_unlock(&isp->stream_lock);
	if (ret)
		goto err_hw;

	return 0;

err_hw:
	WRITE_ONCE(node->streaming, false);
	WRITE_ONCE(node->stream_gen, node->stream_gen + 1U);
	cancel_work(&node->recovery_work);
	isp6s_configure_hw_stop(node);
	isp6s_power_put(isp, is_cama);
err_claim:
	mutex_lock(&isp->stream_lock);
	isp->active_nodes &= ~node_bit;
	isp6s_update_bw_locked(isp);
	mutex_unlock(&isp->stream_lock);
err_bufs:
	isp6s_return_buffers(node, VB2_BUF_STATE_QUEUED);
	return ret;
}

static void isp6s_stop_streaming(struct vb2_queue *vq)
{
	struct isp6s_video_node *node = vb2_get_drv_priv(vq);
	struct mtk_isp6s_v4l2 *isp = node->isp;
	bool is_cama = isp6s_node_is_cama(node);

	unsigned long node_bit = BIT(node->kind);

	WRITE_ONCE(node->streaming, false);
	WRITE_ONCE(node->stream_gen, node->stream_gen + 1U);
	cancel_work(&node->recovery_work);

	mutex_lock(&isp->stream_lock);
	if (isp->seninf_sd) {
		isp6s_route_seninf_locked(node, false);
		if (isp->seninf_stream_nodes & node_bit) {
			isp->seninf_stream_nodes &= ~node_bit;
			if (!isp->seninf_stream_nodes)
				v4l2_subdev_call(isp->seninf_sd, video, s_stream, 0);
		}
	} else {
		isp->seninf_stream_nodes &= ~node_bit;
	}
	mutex_unlock(&isp->stream_lock);

	isp6s_configure_hw_stop(node);
	isp6s_return_buffers(node, VB2_BUF_STATE_ERROR);
	isp6s_power_put(isp, is_cama);

	mutex_lock(&isp->stream_lock);
	isp->active_nodes &= ~node_bit;
	isp6s_update_bw_locked(isp);
	mutex_unlock(&isp->stream_lock);
}

static const struct vb2_ops isp6s_vb2_ops = {
	.queue_setup = isp6s_queue_setup,
	.buf_prepare = isp6s_buf_prepare,
	.buf_queue = isp6s_buf_queue,
	.start_streaming = isp6s_start_streaming,
	.stop_streaming = isp6s_stop_streaming,
	.wait_prepare = vb2_ops_wait_prepare,
	.wait_finish = vb2_ops_wait_finish,
};

static int isp6s_querycap(struct file *file, void *priv, struct v4l2_capability *cap)
{
	struct isp6s_video_node *node = video_drvdata(file);

	strscpy(cap->driver, "mtk-isp6s-v4l2", sizeof(cap->driver));
	strscpy(cap->card, node->vdev.name, sizeof(cap->card));
	snprintf(cap->bus_info, sizeof(cap->bus_info), "platform:%s", dev_name(node->isp->dev));
	return 0;
}

static const u32 isp6s_raw10_fmts[] = {
	V4L2_PIX_FMT_SRGGB10P,
	V4L2_PIX_FMT_SGRBG10P,
	V4L2_PIX_FMT_SGBRG10P,
	V4L2_PIX_FMT_SBGGR10P,
};

static u32 isp6s_sanitize_raw10_fmt(u32 fourcc)
{
	size_t i;

	for (i = 0; i < ARRAY_SIZE(isp6s_raw10_fmts); i++) {
		if (isp6s_raw10_fmts[i] == fourcc)
			return fourcc;
	}
	return V4L2_PIX_FMT_SRGGB10P;
}

static int isp6s_enum_fmt_vid(struct file *file, void *priv, struct v4l2_fmtdesc *f)
{
	if (f->index >= ARRAY_SIZE(isp6s_raw10_fmts))
		return -EINVAL;
	f->pixelformat = isp6s_raw10_fmts[f->index];
	return 0;
}

static int isp6s_g_fmt_vid(struct file *file, void *priv, struct v4l2_format *f)
{
	struct isp6s_video_node *node = video_drvdata(file);

	f->fmt.pix.width = node->width;
	f->fmt.pix.height = node->height;
	f->fmt.pix.pixelformat = node->pixelformat ? node->pixelformat : V4L2_PIX_FMT_SRGGB10P;
	f->fmt.pix.field = V4L2_FIELD_NONE;
	f->fmt.pix.bytesperline = node->bytesperline;
	f->fmt.pix.sizeimage = node->sizeimage;
	f->fmt.pix.colorspace = V4L2_COLORSPACE_RAW;
	return 0;
}

static int isp6s_try_fmt_vid(struct file *file, void *priv, struct v4l2_format *f)
{
	struct isp6s_video_node *node = file ? video_drvdata(file) : NULL;
	u32 max_w = (node && isp6s_node_is_cama(node)) ? ISP6S_CAMA_MAX_WIDTH : 8192U;
	u32 w = clamp_t(u32, ALIGN(f->fmt.pix.width, 4), 64, max_w);
	u32 h = clamp_t(u32, ALIGN(f->fmt.pix.height, 2), 64, 6144);
	u32 bpl = ALIGN((w / 4U) * 5U, 16);

	f->fmt.pix.width = w;
	f->fmt.pix.height = h;
	f->fmt.pix.pixelformat = isp6s_sanitize_raw10_fmt(f->fmt.pix.pixelformat);
	f->fmt.pix.field = V4L2_FIELD_NONE;
	f->fmt.pix.bytesperline = bpl;
	f->fmt.pix.sizeimage = bpl * h;
	f->fmt.pix.colorspace = V4L2_COLORSPACE_RAW;
	return 0;
}

static int isp6s_s_fmt_vid(struct file *file, void *priv, struct v4l2_format *f)
{
	struct isp6s_video_node *node = video_drvdata(file);

	if (vb2_is_busy(&node->queue))
		return -EBUSY;
	isp6s_try_fmt_vid(file, priv, f);
	node->width = f->fmt.pix.width;
	node->height = f->fmt.pix.height;
	node->pixelformat = f->fmt.pix.pixelformat;
	node->bytesperline = f->fmt.pix.bytesperline;
	node->sizeimage = f->fmt.pix.sizeimage;
	return 0;
}

static void isp6s_calc_meta_fmt(u32 req_sz, u32 *bpl, u32 *height, u32 *sizeimage)
{
	u32 sz = req_sz ? req_sz : ISP6S_PDAF_MAX_BYTES;

	sz = clamp_t(u32, ALIGN(sz, 256), 1280U * 288U, ISP6S_PDAF_MAX_BYTES);
	if (sz == 1280U * 288U) {
		*bpl = 1280U;
		*height = 288U;
	} else if (sz == 1280U * 384U) {
		*bpl = 1280U;
		*height = 384U;
	} else if (sz == 2560U * 576U) {
		*bpl = 2560U;
		*height = 576U;
	} else {
		*bpl = ISP6S_PDAF_DEFAULT_BPL;
		*height = DIV_ROUND_UP(sz, ISP6S_PDAF_DEFAULT_BPL);
		sz = (*bpl) * (*height);
	}
	*sizeimage = sz;
}

static int isp6s_enum_fmt_meta(struct file *file, void *priv, struct v4l2_fmtdesc *f)
{
	if (f->index > 0)
		return -EINVAL;
	f->pixelformat = V4L2_META_FMT_MTK_PDAF;
	return 0;
}

static int isp6s_g_fmt_meta(struct file *file, void *priv, struct v4l2_format *f)
{
	struct isp6s_video_node *node = video_drvdata(file);

	f->fmt.meta.dataformat = V4L2_META_FMT_MTK_PDAF;
	f->fmt.meta.buffersize = node->sizeimage;
	return 0;
}

static int isp6s_try_fmt_meta(struct file *file, void *priv, struct v4l2_format *f)
{
	u32 bpl;
	u32 height;
	u32 sz;

	isp6s_calc_meta_fmt(f->fmt.meta.buffersize, &bpl, &height, &sz);
	f->fmt.meta.dataformat = V4L2_META_FMT_MTK_PDAF;
	f->fmt.meta.buffersize = sz;
	return 0;
}

static int isp6s_s_fmt_meta(struct file *file, void *priv, struct v4l2_format *f)
{
	struct isp6s_video_node *node = video_drvdata(file);
	u32 bpl;
	u32 height;
	u32 sz;

	if (vb2_is_busy(&node->queue))
		return -EBUSY;
	isp6s_calc_meta_fmt(f->fmt.meta.buffersize, &bpl, &height, &sz);
	node->bytesperline = bpl;
	node->height = height;
	node->sizeimage = sz;
	f->fmt.meta.dataformat = V4L2_META_FMT_MTK_PDAF;
	f->fmt.meta.buffersize = sz;
	return 0;
}

static int isp6s_subscribe_event(struct v4l2_fh *fh,
				 const struct v4l2_event_subscription *sub)
{
	if (sub->type == V4L2_EVENT_FRAME_SYNC)
		return v4l2_event_subscribe(fh, sub, 8, NULL);
	return -EINVAL;
}

static const struct v4l2_ioctl_ops isp6s_raw_ioctl_ops = {
	.vidioc_querycap = isp6s_querycap,
	.vidioc_enum_fmt_vid_cap = isp6s_enum_fmt_vid,
	.vidioc_g_fmt_vid_cap = isp6s_g_fmt_vid,
	.vidioc_try_fmt_vid_cap = isp6s_try_fmt_vid,
	.vidioc_s_fmt_vid_cap = isp6s_s_fmt_vid,
	.vidioc_reqbufs = vb2_ioctl_reqbufs,
	.vidioc_querybuf = vb2_ioctl_querybuf,
	.vidioc_qbuf = vb2_ioctl_qbuf,
	.vidioc_dqbuf = vb2_ioctl_dqbuf,
	.vidioc_expbuf = vb2_ioctl_expbuf,
	.vidioc_create_bufs = vb2_ioctl_create_bufs,
	.vidioc_prepare_buf = vb2_ioctl_prepare_buf,
	.vidioc_streamon = vb2_ioctl_streamon,
	.vidioc_streamoff = vb2_ioctl_streamoff,
	.vidioc_subscribe_event = isp6s_subscribe_event,
	.vidioc_unsubscribe_event = v4l2_event_unsubscribe,
};

static const struct v4l2_ioctl_ops isp6s_meta_ioctl_ops = {
	.vidioc_querycap = isp6s_querycap,
	.vidioc_enum_fmt_meta_cap = isp6s_enum_fmt_meta,
	.vidioc_g_fmt_meta_cap = isp6s_g_fmt_meta,
	.vidioc_try_fmt_meta_cap = isp6s_try_fmt_meta,
	.vidioc_s_fmt_meta_cap = isp6s_s_fmt_meta,
	.vidioc_reqbufs = vb2_ioctl_reqbufs,
	.vidioc_querybuf = vb2_ioctl_querybuf,
	.vidioc_qbuf = vb2_ioctl_qbuf,
	.vidioc_dqbuf = vb2_ioctl_dqbuf,
	.vidioc_expbuf = vb2_ioctl_expbuf,
	.vidioc_streamon = vb2_ioctl_streamon,
	.vidioc_streamoff = vb2_ioctl_streamoff,
	.vidioc_subscribe_event = isp6s_subscribe_event,
	.vidioc_unsubscribe_event = v4l2_event_unsubscribe,
};

static const struct v4l2_file_operations isp6s_fops = {
	.owner = THIS_MODULE,
	.open = v4l2_fh_open,
	.release = vb2_fop_release,
	.mmap = vb2_fop_mmap,
	.poll = vb2_fop_poll,
	.unlocked_ioctl = video_ioctl2,
};

static int isp6s_register_node(struct mtk_isp6s_v4l2 *isp, struct isp6s_video_node *node,
			       const char *name, enum isp6s_node_kind kind,
			       void __iomem *regs, int irq)
{
	struct vb2_queue *q = &node->queue;
	struct video_device *vdev = &node->vdev;
	bool is_meta = (kind == ISP6S_NODE_CAMSV_PDAF);
	bool is_cama = (kind == ISP6S_NODE_CAMA_RAW);
	irq_handler_t handler = is_cama ? cama_irq_handler : camsv_irq_handler;
	int ret;

	node->isp = isp;
	node->kind = kind;
	node->regs = regs;
	node->irq = irq;
	mutex_init(&node->lock);
	spin_lock_init(&node->buf_lock);
	INIT_LIST_HEAD(&node->pending);
	INIT_WORK(&node->recovery_work, isp6s_recovery_work);

	if (is_meta) {
		node->bytesperline = ISP6S_PDAF_DEFAULT_BPL;
		node->height = ISP6S_PDAF_DEFAULT_LINES;
		node->sizeimage = ISP6S_PDAF_MAX_BYTES;
	} else {
		node->width = is_cama ? ISP6S_CAMA_DEFAULT_WIDTH : ISP6S_DEFAULT_WIDTH;
		node->height = is_cama ? ISP6S_CAMA_DEFAULT_HEIGHT : ISP6S_DEFAULT_HEIGHT;
		node->pixelformat = V4L2_PIX_FMT_SRGGB10P;
		node->bytesperline = ALIGN((node->width / 4U) * 5U, 16);
		node->sizeimage = node->bytesperline * node->height;
	}

	ret = request_irq(irq, handler, IRQF_NO_AUTOEN, name, node);
	if (ret)
		return ret;
	node->irq_requested = true;
	node->irq_enabled = false;

	q->type = is_meta ? V4L2_BUF_TYPE_META_CAPTURE : V4L2_BUF_TYPE_VIDEO_CAPTURE;
	q->io_modes = VB2_MMAP | VB2_DMABUF;
	q->allow_cache_hints = 1;
	q->drv_priv = node;
	q->buf_struct_size = sizeof(struct isp6s_buffer);
	q->ops = &isp6s_vb2_ops;
	q->mem_ops = &vb2_dma_contig_memops;
	q->timestamp_flags = V4L2_BUF_FLAG_TIMESTAMP_MONOTONIC | V4L2_BUF_FLAG_TSTAMP_SRC_SOE;
	q->min_queued_buffers = 2;
	q->lock = &node->lock;
	q->dev = isp->dev;

	ret = vb2_queue_init(q);
	if (ret)
		goto err_irq;

	node->pad.flags = MEDIA_PAD_FL_SINK;
	ret = media_entity_pads_init(&vdev->entity, 1, &node->pad);
	if (ret)
		goto err_irq;

	strscpy(vdev->name, name, sizeof(vdev->name));
	vdev->v4l2_dev = &isp->v4l2_dev;
	vdev->queue = q;
	vdev->fops = &isp6s_fops;
	vdev->ioctl_ops = is_meta ? &isp6s_meta_ioctl_ops : &isp6s_raw_ioctl_ops;
	vdev->release = video_device_release_empty;
	vdev->lock = &node->lock;
	vdev->device_caps = (is_meta ? V4L2_CAP_META_CAPTURE : V4L2_CAP_VIDEO_CAPTURE) |
			    V4L2_CAP_STREAMING;
	video_set_drvdata(vdev, node);

	ret = video_register_device(vdev, VFL_TYPE_VIDEO, -1);
	if (ret)
		goto err_entity;

	node->registered = true;
	return 0;

err_entity:
	media_entity_cleanup(&vdev->entity);
err_irq:
	free_irq(node->irq, node);
	node->irq_requested = false;
	return ret;
}

static void isp6s_unregister_node(struct isp6s_video_node *node)
{
	if (!node->registered)
		return;
	vb2_video_unregister_device(&node->vdev);
	cancel_work_sync(&node->recovery_work);
	if (node->irq_requested) {
		free_irq(node->irq, node);
		node->irq_requested = false;
		node->irq_enabled = false;
	}
	media_entity_cleanup(&node->vdev.entity);
	node->registered = false;
}

static void isp6s_sync_all_irqs(struct mtk_isp6s_v4l2 *isp)
{
	if (isp->raw_node.irq_requested)
		synchronize_irq(isp->raw_node.irq);
	if (isp->pdaf_node.irq_requested)
		synchronize_irq(isp->pdaf_node.irq);
	if (isp->cama_node.irq_requested)
		synchronize_irq(isp->cama_node.irq);
}

static int isp6s_async_bound(struct v4l2_async_notifier *notifier,
			     struct v4l2_subdev *sd, struct v4l2_async_connection *asc)
{
	struct mtk_isp6s_v4l2 *isp = container_of(notifier, struct mtk_isp6s_v4l2, notifier);
	unsigned long flags;
	int ret;

	if (sd->entity.function == MEDIA_ENT_F_LENS) {
		spin_lock_irqsave(&isp->sync_lock, flags);
		isp->vcm_sd = sd;
		spin_unlock_irqrestore(&isp->sync_lock, flags);
		return 0;
	}

	if (sd->entity.function == MEDIA_ENT_F_FLASH) {
		spin_lock_irqsave(&isp->sync_lock, flags);
		isp->flash_sd = sd;
		spin_unlock_irqrestore(&isp->sync_lock, flags);
		return 0;
	}

	if (sd->entity.function != MEDIA_ENT_F_VID_IF_BRIDGE)
		return 0;

	ret = media_create_pad_link(&sd->entity, SENINF_PAD_SRC_RAW,
				    &isp->raw_node.vdev.entity, 0,
				    MEDIA_LNK_FL_ENABLED);
	if (ret)
		return ret;
	ret = media_create_pad_link(&sd->entity, SENINF_PAD_SRC_PDAF,
				    &isp->pdaf_node.vdev.entity, 0,
				    MEDIA_LNK_FL_ENABLED);
	if (ret) {
		media_entity_remove_links(&isp->raw_node.vdev.entity);
		return ret;
	}
	if (isp->cama_node.registered) {
		ret = media_create_pad_link(&sd->entity, SENINF_PAD_SRC_CAM_A,
					    &isp->cama_node.vdev.entity, 0, 0);
		if (ret) {
			media_entity_remove_links(&isp->pdaf_node.vdev.entity);
			media_entity_remove_links(&isp->raw_node.vdev.entity);
			return ret;
		}
	}

	mutex_lock(&isp->stream_lock);
	isp->seninf_sd = sd;
	mutex_unlock(&isp->stream_lock);

	spin_lock_irqsave(&isp->sync_lock, flags);
	isp->seninf_sync_sd = sd;
	spin_unlock_irqrestore(&isp->sync_lock, flags);

	return 0;
}

static void isp6s_async_unbind(struct v4l2_async_notifier *notifier,
			       struct v4l2_subdev *sd, struct v4l2_async_connection *asc)
{
	struct mtk_isp6s_v4l2 *isp = container_of(notifier, struct mtk_isp6s_v4l2, notifier);
	unsigned long flags;
	bool sync_irqs = false;

	mutex_lock(&isp->stream_lock);
	if (isp->seninf_sd == sd) {
		isp->seninf_sd = NULL;
		isp->seninf_stream_nodes = 0;
	}
	mutex_unlock(&isp->stream_lock);

	spin_lock_irqsave(&isp->sync_lock, flags);
	if (isp->seninf_sync_sd == sd) {
		isp->seninf_sync_sd = NULL;
		sync_irqs = true;
	}
	if (isp->vcm_sd == sd) {
		isp->vcm_sd = NULL;
		sync_irqs = true;
	}
	if (isp->flash_sd == sd) {
		isp->flash_sd = NULL;
		sync_irqs = true;
	}
	spin_unlock_irqrestore(&isp->sync_lock, flags);

	if (sync_irqs)
		isp6s_sync_all_irqs(isp);
}

static int isp6s_async_complete(struct v4l2_async_notifier *notifier)
{
	struct mtk_isp6s_v4l2 *isp = container_of(notifier, struct mtk_isp6s_v4l2, notifier);

	return v4l2_device_register_subdev_nodes(&isp->v4l2_dev);
}

static const struct v4l2_async_notifier_operations isp6s_async_ops = {
	.bound = isp6s_async_bound,
	.unbind = isp6s_async_unbind,
	.complete = isp6s_async_complete,
};

static int isp6s_add_aux_subdevs(struct mtk_isp6s_v4l2 *isp)
{
	static const char *const aux_props[] = { "lens-focus", "flash-leds" };
	struct device_node *seninf_np;
	struct device_node *sensor_np;
	struct device_node *aux_np;
	struct v4l2_async_connection *asc;
	unsigned int i;
	int ret = 0;

	seninf_np = of_graph_get_remote_node(isp->dev->of_node, 0, 0);
	if (!seninf_np)
		return 0;
	sensor_np = of_graph_get_remote_node(seninf_np, 0, 0);
	of_node_put(seninf_np);
	if (!sensor_np)
		return 0;

	for (i = 0; i < ARRAY_SIZE(aux_props); i++) {
		aux_np = of_parse_phandle(sensor_np, aux_props[i], 0);
		if (!aux_np)
			continue;
		if (!of_device_is_available(aux_np)) {
			of_node_put(aux_np);
			continue;
		}
		asc = v4l2_async_nf_add_fwnode(&isp->notifier,
					       of_fwnode_handle(aux_np),
					       struct v4l2_async_connection);
		of_node_put(aux_np);
		if (IS_ERR(asc)) {
			ret = PTR_ERR(asc);
			break;
		}
	}
	of_node_put(sensor_np);
	return ret;
}

static ssize_t frame_sync_show(struct device *dev, struct device_attribute *attr, char *buf)
{
	struct mtk_isp6s_v4l2 *isp = dev_get_drvdata(dev);
	struct mindone_frame_sync sync;
	unsigned long flags;

	spin_lock_irqsave(&isp->sync_lock, flags);
	sync = isp->last_sync;
	spin_unlock_irqrestore(&isp->sync_lock, flags);

	return sysfs_emit(buf, "%u %llu %u %u %u %u\n",
			  sync.sequence, sync.sof_boottime_ns, sync.vcm_code,
			  isp->raw_node.error_count, isp->pdaf_node.error_count,
			  isp->cama_node.error_count);
}
static DEVICE_ATTR_RO(frame_sync);

static int isp6s_init_clocks(struct mtk_isp6s_v4l2 *isp)
{
	int i;
	int ret;

	isp->num_camsv_clks = ARRAY_SIZE(isp6s_camsv_clk_names);
	isp->camsv_clks = devm_kcalloc(isp->dev, isp->num_camsv_clks,
				       sizeof(*isp->camsv_clks), GFP_KERNEL);
	if (!isp->camsv_clks)
		return -ENOMEM;
	for (i = 0; i < isp->num_camsv_clks; i++)
		isp->camsv_clks[i].id = isp6s_camsv_clk_names[i];
	ret = devm_clk_bulk_get_optional(isp->dev, isp->num_camsv_clks, isp->camsv_clks);
	if (ret)
		return ret;

	isp->num_cama_clks = ARRAY_SIZE(isp6s_cama_clk_names);
	isp->cama_clks = devm_kcalloc(isp->dev, isp->num_cama_clks,
				      sizeof(*isp->cama_clks), GFP_KERNEL);
	if (!isp->cama_clks)
		return -ENOMEM;
	for (i = 0; i < isp->num_cama_clks; i++)
		isp->cama_clks[i].id = isp6s_cama_clk_names[i];
	return devm_clk_bulk_get_optional(isp->dev, isp->num_cama_clks, isp->cama_clks);
}

static int isp6s_parse_one_larb(struct device *dev, const char *prop, int index,
				struct device **out_dev)
{
	struct device_node *np;
	struct platform_device *pdev;

	np = of_parse_phandle(dev->of_node, prop, index);
	if (!np)
		return 0;
	pdev = of_find_device_by_node(np);
	of_node_put(np);
	if (!pdev)
		return -EPROBE_DEFER;
	if (!dev_get_drvdata(&pdev->dev)) {
		put_device(&pdev->dev);
		return -EPROBE_DEFER;
	}
	*out_dev = &pdev->dev;
	return 0;
}

static void isp6s_put_larbs(struct mtk_isp6s_v4l2 *isp)
{
	if (isp->larb16_dev) {
		put_device(isp->larb16_dev);
		isp->larb16_dev = NULL;
	}
	if (isp->larb13_dev) {
		put_device(isp->larb13_dev);
		isp->larb13_dev = NULL;
	}
}

static int isp6s_parse_larbs(struct mtk_isp6s_v4l2 *isp)
{
	int ret;

	ret = isp6s_parse_one_larb(isp->dev, "mediatek,larbs", 0, &isp->larb13_dev);
	if (ret)
		return ret;
	if (!isp->larb13_dev) {
		ret = isp6s_parse_one_larb(isp->dev, "mediatek,larb", 0, &isp->larb13_dev);
		if (ret)
			return ret;
	}

	ret = isp6s_parse_one_larb(isp->dev, "mediatek,larbs", 1, &isp->larb16_dev);
	if (ret) {
		isp6s_put_larbs(isp);
		return ret;
	}
	return 0;
}

static int isp6s_attach_power_domains(struct mtk_isp6s_v4l2 *isp)
{
	int pd_count;

	pd_count = of_count_phandle_with_args(isp->dev->of_node, "power-domains",
					      "#power-domain-cells");
	if (pd_count <= 1) {
		pm_runtime_enable(isp->dev);
		return 0;
	}

	isp->pd_cam = dev_pm_domain_attach_by_name(isp->dev, "cam");
	if (IS_ERR_OR_NULL(isp->pd_cam)) {
		int ret = isp->pd_cam ? PTR_ERR(isp->pd_cam) : -ENODEV;

		isp->pd_cam = NULL;
		return ret;
	}
	isp->pd_cama = dev_pm_domain_attach_by_name(isp->dev, "cam_rawa");
	if (IS_ERR_OR_NULL(isp->pd_cama)) {
		int ret = isp->pd_cama ? PTR_ERR(isp->pd_cama) : -ENODEV;

		isp->pd_cama = NULL;
		dev_pm_domain_detach(isp->pd_cam, true);
		isp->pd_cam = NULL;
		return ret;
	}
	isp->multi_pd = true;
	return 0;
}

static void isp6s_detach_power_domains(struct mtk_isp6s_v4l2 *isp)
{
	if (isp->multi_pd) {
		if (isp->pd_cama)
			dev_pm_domain_detach(isp->pd_cama, true);
		if (isp->pd_cam)
			dev_pm_domain_detach(isp->pd_cam, true);
		isp->pd_cama = NULL;
		isp->pd_cam = NULL;
		isp->multi_pd = false;
	} else {
		pm_runtime_disable(isp->dev);
	}
}

static int mtk_isp6s_v4l2_probe(struct platform_device *pdev)
{
	struct mtk_isp6s_v4l2 *isp;
	struct fwnode_handle *ep;
	struct v4l2_async_connection *asc;
	void __iomem *camsv2_regs;
	void __iomem *camsv3_regs;
	void __iomem *cama_regs;
	int camsv2_irq;
	int camsv3_irq;
	int cama_irq;
	int ret;

	isp = devm_kzalloc(&pdev->dev, sizeof(*isp), GFP_KERNEL);
	if (!isp)
		return -ENOMEM;

	isp->dev = &pdev->dev;
	mutex_init(&isp->stream_lock);
	spin_lock_init(&isp->sync_lock);
	platform_set_drvdata(pdev, isp);

	ret = dma_set_mask_and_coherent(&pdev->dev, DMA_BIT_MASK(34));
	if (ret)
		return ret;

	camsv2_regs = devm_platform_ioremap_resource(pdev, 0);
	if (IS_ERR(camsv2_regs))
		return PTR_ERR(camsv2_regs);
	camsv3_regs = devm_platform_ioremap_resource(pdev, 1);
	if (IS_ERR(camsv3_regs))
		return PTR_ERR(camsv3_regs);
	cama_regs = NULL;
	if (platform_get_resource(pdev, IORESOURCE_MEM, 2)) {
		cama_regs = devm_platform_ioremap_resource(pdev, 2);
		if (IS_ERR(cama_regs))
			return PTR_ERR(cama_regs);
	}

	camsv2_irq = platform_get_irq(pdev, 0);
	if (camsv2_irq < 0)
		return camsv2_irq;
	camsv3_irq = platform_get_irq(pdev, 1);
	if (camsv3_irq < 0)
		return camsv3_irq;
	cama_irq = platform_get_irq_optional(pdev, 2);

	ret = isp6s_init_clocks(isp);
	if (ret)
		return ret;

	ret = isp6s_parse_larbs(isp);
	if (ret)
		return ret;

	isp->camsv_bw = of_mtk_icc_get(&pdev->dev, "camsv-imgo-bw");
	if (IS_ERR(isp->camsv_bw)) {
		ret = PTR_ERR(isp->camsv_bw);
		isp->camsv_bw = NULL;
		if (ret == -EPROBE_DEFER)
			goto err_larbs;
	}
	isp->pdaf_bw = of_mtk_icc_get(&pdev->dev, "camsv-pdaf-bw");
	if (IS_ERR(isp->pdaf_bw)) {
		ret = PTR_ERR(isp->pdaf_bw);
		isp->pdaf_bw = NULL;
		if (ret == -EPROBE_DEFER)
			goto err_larbs;
	}
	isp->cama_bw = of_mtk_icc_get(&pdev->dev, "cama-imgo-bw");
	if (IS_ERR(isp->cama_bw)) {
		ret = PTR_ERR(isp->cama_bw);
		isp->cama_bw = NULL;
		if (ret == -EPROBE_DEFER)
			goto err_larbs;
	}

	ret = isp6s_attach_power_domains(isp);
	if (ret)
		goto err_larbs;

	strscpy(isp->mdev.model, "mtk-isp6s-mindone", sizeof(isp->mdev.model));
	isp->mdev.dev = &pdev->dev;
	media_device_init(&isp->mdev);
	isp->v4l2_dev.mdev = &isp->mdev;

	ret = v4l2_device_register(&pdev->dev, &isp->v4l2_dev);
	if (ret)
		goto err_mdev;

	ret = isp6s_register_node(isp, &isp->raw_node, "mtk-camsv-raw",
				  ISP6S_NODE_CAMSV_RAW, camsv2_regs, camsv2_irq);
	if (ret)
		goto err_v4l2;

	ret = isp6s_register_node(isp, &isp->pdaf_node, "mtk-camsv-pdaf",
				  ISP6S_NODE_CAMSV_PDAF, camsv3_regs, camsv3_irq);
	if (ret)
		goto err_raw;

	if (cama_regs && cama_irq >= 0) {
		ret = isp6s_register_node(isp, &isp->cama_node, "mtk-cam-raw-a",
					  ISP6S_NODE_CAMA_RAW, cama_regs, cama_irq);
		if (ret)
			goto err_pdaf;
	}

	v4l2_async_nf_init(&isp->notifier, &isp->v4l2_dev);
	ep = fwnode_graph_get_endpoint_by_id(dev_fwnode(&pdev->dev), 0, 0, 0);
	if (ep) {
		asc = v4l2_async_nf_add_fwnode_remote(&isp->notifier, ep,
						      struct v4l2_async_connection);
		fwnode_handle_put(ep);
		if (IS_ERR(asc)) {
			ret = PTR_ERR(asc);
			goto err_nf;
		}
	}

	ret = isp6s_add_aux_subdevs(isp);
	if (ret)
		goto err_nf;

	isp->notifier.ops = &isp6s_async_ops;
	ret = v4l2_async_nf_register(&isp->notifier);
	if (ret)
		goto err_nf;

	ret = media_device_register(&isp->mdev);
	if (ret)
		goto err_nf_reg;

	ret = device_create_file(&pdev->dev, &dev_attr_frame_sync);
	if (ret)
		goto err_mdev_reg;

	return 0;

err_mdev_reg:
	isp6s_unregister_node(&isp->cama_node);
	isp6s_unregister_node(&isp->pdaf_node);
	isp6s_unregister_node(&isp->raw_node);
	media_device_unregister(&isp->mdev);
err_nf_reg:
	isp6s_unregister_node(&isp->cama_node);
	isp6s_unregister_node(&isp->pdaf_node);
	isp6s_unregister_node(&isp->raw_node);
	v4l2_async_nf_unregister(&isp->notifier);
err_nf:
	v4l2_async_nf_cleanup(&isp->notifier);
	isp6s_unregister_node(&isp->cama_node);
err_pdaf:
	isp6s_unregister_node(&isp->pdaf_node);
err_raw:
	isp6s_unregister_node(&isp->raw_node);
err_v4l2:
	v4l2_device_unregister(&isp->v4l2_dev);
err_mdev:
	media_device_cleanup(&isp->mdev);
	isp6s_detach_power_domains(isp);
err_larbs:
	if (isp->cama_bw) {
		mtk_icc_set_bw(isp->cama_bw, 0, 0);
		mtk_icc_put(isp->cama_bw);
	}
	if (isp->pdaf_bw) {
		mtk_icc_set_bw(isp->pdaf_bw, 0, 0);
		mtk_icc_put(isp->pdaf_bw);
	}
	if (isp->camsv_bw) {
		mtk_icc_set_bw(isp->camsv_bw, 0, 0);
		mtk_icc_put(isp->camsv_bw);
	}
	isp6s_put_larbs(isp);
	return ret;
}

static void mtk_isp6s_v4l2_remove(struct platform_device *pdev)
{
	struct mtk_isp6s_v4l2 *isp = platform_get_drvdata(pdev);

	device_remove_file(&pdev->dev, &dev_attr_frame_sync);
	isp6s_unregister_node(&isp->cama_node);
	isp6s_unregister_node(&isp->pdaf_node);
	isp6s_unregister_node(&isp->raw_node);
	media_device_unregister(&isp->mdev);
	v4l2_async_nf_unregister(&isp->notifier);
	v4l2_async_nf_cleanup(&isp->notifier);
	v4l2_device_unregister(&isp->v4l2_dev);
	media_device_cleanup(&isp->mdev);
	isp6s_detach_power_domains(isp);
	if (isp->cama_bw) {
		mtk_icc_set_bw(isp->cama_bw, 0, 0);
		mtk_icc_put(isp->cama_bw);
	}
	if (isp->pdaf_bw) {
		mtk_icc_set_bw(isp->pdaf_bw, 0, 0);
		mtk_icc_put(isp->pdaf_bw);
	}
	if (isp->camsv_bw) {
		mtk_icc_set_bw(isp->camsv_bw, 0, 0);
		mtk_icc_put(isp->camsv_bw);
	}
	isp6s_put_larbs(isp);
}

static int mtk_isp6s_v4l2_suspend(struct device *dev)
{
	struct mtk_isp6s_v4l2 *isp = dev_get_drvdata(dev);
	int ret = 0;

	mutex_lock(&isp->stream_lock);
	if (isp->active_nodes)
		ret = -EBUSY;
	mutex_unlock(&isp->stream_lock);
	return ret;
}

static const struct dev_pm_ops mtk_isp6s_v4l2_pm_ops = {
	SET_SYSTEM_SLEEP_PM_OPS(mtk_isp6s_v4l2_suspend, NULL)
};

static const struct of_device_id mtk_isp6s_v4l2_of_match[] = {
	{ .compatible = "mediatek,mt6789-isp6s-v4l2" },
	{ }
};
MODULE_DEVICE_TABLE(of, mtk_isp6s_v4l2_of_match);

static struct platform_driver mtk_isp6s_v4l2_driver = {
	.driver = {
		.name = "mtk-isp6s-v4l2",
		.of_match_table = mtk_isp6s_v4l2_of_match,
		.pm = &mtk_isp6s_v4l2_pm_ops,
	},
	.probe = mtk_isp6s_v4l2_probe,
	.remove = mtk_isp6s_v4l2_remove,
};
module_platform_driver(mtk_isp6s_v4l2_driver);

MODULE_DESCRIPTION("MediaTek MT6789 ISP6s CAMSV and CAM_A V4L2 Media-Controller capture driver");
MODULE_LICENSE("GPL");
