// SPDX-License-Identifier: GPL-2.0
/* Copyright (C) 2026 The LineageOS Project */
#include "cam_stubs.h"
#include "mindone_cam_v4l2.h"

#define IRQF_NO_AUTOEN BIT(18)
typedef int irqreturn_t;
#define IRQ_NONE 0
#define IRQ_HANDLED 1
typedef irqreturn_t (*irq_handler_t)(int, void *);

#define V4L2_BUF_TYPE_VIDEO_CAPTURE 1
#define V4L2_BUF_TYPE_META_CAPTURE 13
#define V4L2_CAP_VIDEO_CAPTURE BIT(0)
#define V4L2_CAP_META_CAPTURE BIT(23)
#define V4L2_CAP_STREAMING BIT(26)
#define V4L2_BUF_FLAG_TIMESTAMP_MONOTONIC 0x2000
#define V4L2_BUF_FLAG_TSTAMP_SRC_SOE 0x10000
#define VFL_TYPE_VIDEO 0

#define VB2_MMAP BIT(0)
#define VB2_DMABUF BIT(2)

enum vb2_buffer_state {
	VB2_BUF_STATE_DEQUEUED = 0,
	VB2_BUF_STATE_QUEUED,
	VB2_BUF_STATE_ACTIVE,
	VB2_BUF_STATE_DONE,
	VB2_BUF_STATE_ERROR,
};

struct vb2_queue;
struct vb2_buffer {
	struct vb2_queue *vb2_queue;
	u64 timestamp;
	u32 plane_size;
	u32 payload;
	dma_addr_t dma_addr;
	int done_count;
	enum vb2_buffer_state last_state;
};

struct vb2_v4l2_buffer {
	struct vb2_buffer vb2_buf;
	u32 sequence;
	u32 field;
};

static inline struct vb2_v4l2_buffer *to_vb2_v4l2_buffer(struct vb2_buffer *vb)
{
	return container_of(vb, struct vb2_v4l2_buffer, vb2_buf);
}

struct vb2_ops {
	int (*queue_setup)(struct vb2_queue *, unsigned int *, unsigned int *, unsigned int *, struct device **);
	int (*buf_prepare)(struct vb2_buffer *);
	void (*buf_queue)(struct vb2_buffer *);
	int (*start_streaming)(struct vb2_queue *, unsigned int);
	void (*stop_streaming)(struct vb2_queue *);
	void (*wait_prepare)(struct vb2_queue *);
	void (*wait_finish)(struct vb2_queue *);
};

struct vb2_mem_ops { int dummy; };
static const struct vb2_mem_ops vb2_dma_contig_memops = { 0 };

struct vb2_queue {
	u32 type;
	u32 io_modes;
	unsigned int allow_cache_hints;
	void *drv_priv;
	u32 buf_struct_size;
	const struct vb2_ops *ops;
	const struct vb2_mem_ops *mem_ops;
	u32 timestamp_flags;
	u32 min_queued_buffers;
	struct mutex *lock;
	struct device *dev;
	int busy;
};

struct file { void *drvdata; };
struct v4l2_fh { int dummy; };
#define V4L2_EVENT_FRAME_SYNC 5U
struct v4l2_event_frame_sync { u32 frame_sequence; };
struct v4l2_event {
	u32 type;
	union { struct v4l2_event_frame_sync frame_sync; } u;
};
struct v4l2_event_subscription { u32 type; };
struct v4l2_capability { char driver[16]; char card[32]; char bus_info[32]; };
struct v4l2_fmtdesc { u32 index; u32 pixelformat; };
struct v4l2_pix_format {
	u32 width, height, pixelformat, field, bytesperline, sizeimage, colorspace;
};
struct v4l2_meta_format { u32 dataformat, buffersize; };
struct v4l2_format {
	union { struct v4l2_pix_format pix; struct v4l2_meta_format meta; } fmt;
};

struct v4l2_ioctl_ops {
	int (*vidioc_querycap)(struct file *, void *, struct v4l2_capability *);
	int (*vidioc_enum_fmt_vid_cap)(struct file *, void *, struct v4l2_fmtdesc *);
	int (*vidioc_g_fmt_vid_cap)(struct file *, void *, struct v4l2_format *);
	int (*vidioc_try_fmt_vid_cap)(struct file *, void *, struct v4l2_format *);
	int (*vidioc_s_fmt_vid_cap)(struct file *, void *, struct v4l2_format *);
	int (*vidioc_enum_fmt_meta_cap)(struct file *, void *, struct v4l2_fmtdesc *);
	int (*vidioc_g_fmt_meta_cap)(struct file *, void *, struct v4l2_format *);
	int (*vidioc_try_fmt_meta_cap)(struct file *, void *, struct v4l2_format *);
	int (*vidioc_s_fmt_meta_cap)(struct file *, void *, struct v4l2_format *);
	int (*vidioc_reqbufs)(void);
	int (*vidioc_querybuf)(void);
	int (*vidioc_qbuf)(void);
	int (*vidioc_dqbuf)(void);
	int (*vidioc_expbuf)(void);
	int (*vidioc_create_bufs)(void);
	int (*vidioc_prepare_buf)(void);
	int (*vidioc_streamon)(void);
	int (*vidioc_streamoff)(void);
	int (*vidioc_subscribe_event)(struct v4l2_fh *, const struct v4l2_event_subscription *);
	int (*vidioc_unsubscribe_event)(struct v4l2_fh *, const struct v4l2_event_subscription *);
};

struct v4l2_file_operations {
	void *owner;
	int (*open)(void);
	int (*release)(void);
	int (*mmap)(void);
	int (*poll)(void);
	long (*unlocked_ioctl)(void);
};

struct video_device {
	char name[32];
	struct v4l2_device *v4l2_dev;
	struct vb2_queue *queue;
	const struct v4l2_file_operations *fops;
	const struct v4l2_ioctl_ops *ioctl_ops;
	void (*release)(struct video_device *);
	struct mutex *lock;
	u32 device_caps;
	struct media_entity entity;
	void *drvdata;
	int registered;
};

static inline void *vb2_get_drv_priv(struct vb2_queue *q) { return q->drv_priv; }
static inline bool vb2_is_busy(struct vb2_queue *q) { return q->busy != 0; }
static inline u32 vb2_plane_size(struct vb2_buffer *vb, unsigned int p) { (void)p; return vb->plane_size; }
static inline void vb2_set_plane_payload(struct vb2_buffer *vb, unsigned int p, u32 sz) { (void)p; vb->payload = sz; }
static inline dma_addr_t vb2_dma_contig_plane_dma_addr(struct vb2_buffer *vb, unsigned int p) { (void)p; return vb->dma_addr; }
static inline int vb2_queue_init(struct vb2_queue *q) { (void)q; return 0; }
static inline void vb2_ops_wait_prepare(struct vb2_queue *q) { (void)q; }
static inline void vb2_ops_wait_finish(struct vb2_queue *q) { (void)q; }
static inline int vb2_ioctl_reqbufs(void) { return 0; }
static inline int vb2_ioctl_querybuf(void) { return 0; }
static inline int vb2_ioctl_qbuf(void) { return 0; }
static inline int vb2_ioctl_dqbuf(void) { return 0; }
static inline int vb2_ioctl_expbuf(void) { return 0; }
static inline int vb2_ioctl_create_bufs(void) { return 0; }
static inline int vb2_ioctl_prepare_buf(void) { return 0; }
static inline int vb2_ioctl_streamon(void) { return 0; }
static inline int vb2_ioctl_streamoff(void) { return 0; }
static inline int v4l2_fh_open(void) { return 0; }
static inline int vb2_fop_release(void) { return 0; }
static inline int vb2_fop_mmap(void) { return 0; }
static inline int vb2_fop_poll(void) { return 0; }
static inline long video_ioctl2(void) { return 0; }
static inline void video_device_release_empty(struct video_device *v) { (void)v; }
static inline void video_set_drvdata(struct video_device *v, void *d) { v->drvdata = d; }
static inline void *video_drvdata(struct file *f) { return f->drvdata; }
static inline int video_register_device(struct video_device *v, int t, int nr) { (void)t; (void)nr; v->registered = 1; return 0; }
static inline void vb2_video_unregister_device(struct video_device *v) { v->registered = 0; }

struct irq_rec {
	int irq;
	unsigned long flags;
	irq_handler_t handler;
	void *priv;
	int requested;
	int enabled;
	int enable_calls;
	int disable_calls;
	int sync_calls;
};

static struct {
	u8 camsv2_mem[0x1000];
	u8 camsv3_mem[0x1000];
	u8 cama_mem[0x8000];
	struct irq_rec irqs[3];
	struct device pd_cam;
	struct device pd_cama;
	struct device larb13;
	struct device larb16;
	int camsv_clks_on;
	int cama_clks_on;
	int camsv_clk_fail_rc;
	int cama_clk_fail_rc;
	u64 dma_mask;
	int total_done_calls;
	int flash_sof_calls;
	int flash_expdon_calls;
	u64 last_flash_boot_ns;
	int vcm_pos;
	int seninf_stream_calls;
	int seninf_stream_on_calls;
	int seninf_stream_off_calls;
	int seninf_stream_on;
	int seninf_stream_fail_rc;
	int seninf_route_calls;
	int seninf_sof_calls;
	u64 last_seninf_sof_ns;
	int sysfs_created;
	int link_calls;
	int link_fail_at;
	int link_fail_rc;
	int remove_links_calls;
	struct media_entity *removed_entities[8];
	int v4l2_frame_sync_events;
	u32 last_frame_sync_seq;
} psim;

static inline int v4l2_event_subscribe(struct v4l2_fh *fh,
				       const struct v4l2_event_subscription *sub,
				       unsigned int elems, const void *ops)
{
	(void)fh; (void)sub; (void)elems; (void)ops;
	return 0;
}

static inline int v4l2_event_unsubscribe(struct v4l2_fh *fh,
					 const struct v4l2_event_subscription *sub)
{
	(void)fh; (void)sub;
	return 0;
}

static inline void v4l2_event_queue(struct video_device *vdev, const struct v4l2_event *ev)
{
	(void)vdev;
	if (ev && ev->type == V4L2_EVENT_FRAME_SYNC) {
		psim.v4l2_frame_sync_events++;
		psim.last_frame_sync_seq = ev->u.frame_sync.frame_sequence;
	}
}

static void psim_reset(void)
{
	memset(&psim, 0, sizeof(psim));
	stub_mono_ns = 1000000000ULL;
	stub_boot_ns = 90000000000ULL;
	psim.pd_cam.pm_enabled = 1;
	psim.pd_cama.pm_enabled = 1;
	psim.larb13.pm_enabled = 1;
	psim.larb16.pm_enabled = 1;
	psim.vcm_pos = 333;
}

static struct irq_rec *irq_slot(int irq)
{
	if (irq == 359)
		return &psim.irqs[0];
	if (irq == 360)
		return &psim.irqs[1];
	if (irq == 352)
		return &psim.irqs[2];
	assert(0);
	return NULL;
}

static int request_irq(unsigned int irq, irq_handler_t handler, unsigned long flags, const char *name, void *dev)
{
	struct irq_rec *r = irq_slot((int)irq);

	(void)name;
	r->irq = (int)irq;
	r->flags = flags;
	r->handler = handler;
	r->priv = dev;
	r->requested = 1;
	r->enabled = (flags & IRQF_NO_AUTOEN) ? 0 : 1;
	return 0;
}

static void free_irq(unsigned int irq, void *dev)
{
	struct irq_rec *r = irq_slot((int)irq);

	(void)dev;
	r->requested = 0;
	r->enabled = 0;
}

static void enable_irq(unsigned int irq)
{
	struct irq_rec *r = irq_slot((int)irq);

	r->enabled = 1;
	r->enable_calls++;
}

static void disable_irq(unsigned int irq)
{
	struct irq_rec *r = irq_slot((int)irq);

	r->enabled = 0;
	r->disable_calls++;
}

static void synchronize_irq(unsigned int irq)
{
	irq_slot((int)irq)->sync_calls++;
}

static u32 readl(const volatile void __iomem *addr)
{
	u32 v;

	memcpy(&v, (const void *)addr, sizeof(v));
	return v;
}

static void writel(u32 val, volatile void __iomem *addr)
{
	const u8 *p = (const u8 *)addr;

	if (p == psim.camsv2_mem + CAMSV_REG_SW_CTL && val == 0x1U)
		val = 0x3U;
	if (p == psim.camsv3_mem + CAMSV_REG_SW_CTL && val == 0x1U)
		val = 0x3U;
	if (p == psim.cama_mem + CAMA_REG_CTL_SW_CTL && val == 0x1U)
		val = 0x3U;
	memcpy((void *)addr, &val, sizeof(val));
}

#define readl_poll_timeout_atomic(addr, val, cond, delay_us, timeout_us) \
	({ (void)(delay_us); (void)(timeout_us); (val) = readl(addr); (cond) ? 0 : -ETIMEDOUT; })

static void vb2_buffer_done(struct vb2_buffer *vb, enum vb2_buffer_state state)
{
	vb->done_count++;
	vb->last_state = state;
	psim.total_done_calls++;
}

static int dma_set_mask_and_coherent(struct device *dev, u64 mask)
{
	(void)dev;
	psim.dma_mask = mask;
	return 0;
}

static struct resource *platform_get_resource(struct platform_device *pdev, unsigned int type, unsigned int num)
{
	static struct resource r;

	(void)pdev; (void)type; (void)num;
	return &r;
}

static void __iomem *devm_platform_ioremap_resource(struct platform_device *pdev, unsigned int idx)
{
	(void)pdev;
	if (idx == 0)
		return psim.camsv2_mem;
	if (idx == 1)
		return psim.camsv3_mem;
	if (idx == 2)
		return psim.cama_mem;
	return ERR_PTR(-EINVAL);
}

static int platform_get_irq(struct platform_device *pdev, unsigned int num)
{
	(void)pdev;
	if (num == 0)
		return 359;
	if (num == 1)
		return 360;
	return -ENXIO;
}

static int platform_get_irq_optional(struct platform_device *pdev, unsigned int num)
{
	(void)pdev;
	if (num == 2)
		return 352;
	return -ENXIO;
}

static int devm_clk_bulk_get_optional(struct device *dev, int num, struct clk_bulk_data *clks)
{
	(void)dev; (void)num; (void)clks;
	return 0;
}

static int clk_bulk_prepare_enable(int num, const struct clk_bulk_data *clks)
{
	(void)clks;
	if (num == 10) {
		if (psim.camsv_clk_fail_rc)
			return psim.camsv_clk_fail_rc;
		psim.camsv_clks_on++;
	} else {
		if (psim.cama_clk_fail_rc)
			return psim.cama_clk_fail_rc;
		psim.cama_clks_on++;
	}
	return 0;
}

static void clk_bulk_disable_unprepare(int num, const struct clk_bulk_data *clks)
{
	(void)clks;
	if (num == 10)
		psim.camsv_clks_on--;
	else
		psim.cama_clks_on--;
}

static struct device_node *of_parse_phandle(const struct device_node *np, const char *prop, int idx)
{
	(void)np; (void)prop; (void)idx;
	return NULL;
}

static struct platform_device *of_find_device_by_node(struct device_node *np)
{
	(void)np;
	return NULL;
}

static struct device_node *of_graph_get_remote_node(const struct device_node *np, u32 p, u32 e)
{
	(void)np; (void)p; (void)e;
	return NULL;
}

static struct fwnode_handle *fwnode_graph_get_endpoint_by_id(struct fwnode_handle *fn, u32 p, u32 e, unsigned long fl)
{
	(void)fn; (void)p; (void)e; (void)fl;
	return NULL;
}

static int of_count_phandle_with_args(const struct device_node *np, const char *list, const char *cells)
{
	(void)np; (void)list; (void)cells;
	return 2;
}

static struct device *dev_pm_domain_attach_by_name(struct device *dev, const char *name)
{
	(void)dev;
	if (!strcmp(name, "cam"))
		return &psim.pd_cam;
	if (!strcmp(name, "cam_rawa"))
		return &psim.pd_cama;
	return ERR_PTR(-ENODEV);
}

static void dev_pm_domain_detach(struct device *dev, bool power_off)
{
	(void)dev; (void)power_off;
}

static int media_create_pad_link(struct media_entity *src, u16 sp, struct media_entity *sink, u16 dp, u32 fl)
{
	(void)src; (void)sp; (void)sink; (void)dp; (void)fl;
	psim.link_calls++;
	if (psim.link_fail_at && psim.link_calls == psim.link_fail_at)
		return psim.link_fail_rc;
	return 0;
}

static void media_entity_remove_links(struct media_entity *entity)
{
	if (psim.remove_links_calls < (int)ARRAY_SIZE(psim.removed_entities))
		psim.removed_entities[psim.remove_links_calls] = entity;
	psim.remove_links_calls++;
}

static int device_create_file(struct device *dev, const struct device_attribute *attr)
{
	(void)dev; (void)attr;
	psim.sysfs_created = 1;
	return 0;
}

static void device_remove_file(struct device *dev, const struct device_attribute *attr)
{
	(void)dev; (void)attr;
	psim.sysfs_created = 0;
}

PRODUCTION_UNIT

static long mock_vcm_cmd(struct v4l2_subdev *sd, unsigned int cmd, void *arg)
{
	struct mindone_vcm_state *st = arg;

	(void)sd;
	if (cmd == MINDONE_V4L2_CMD_GET_VCM_POS && st) {
		st->position = (u16)psim.vcm_pos;
		return 0;
	}
	return -ENOTTY;
}

static long mock_flash_cmd(struct v4l2_subdev *sd, unsigned int cmd, void *arg)
{
	const struct mindone_frame_sync *sync = arg;

	(void)sd;
	if (cmd == MINDONE_V4L2_CMD_SOF) {
		psim.flash_sof_calls++;
		psim.last_flash_boot_ns = sync ? sync->sof_boottime_ns : 0;
		return 0;
	}
	if (cmd == MINDONE_V4L2_CMD_EXPDON) {
		psim.flash_expdon_calls++;
		return 0;
	}
	return -ENOTTY;
}

static long mock_seninf_cmd(struct v4l2_subdev *sd, unsigned int cmd, void *arg)
{
	const struct mindone_frame_sync *sync = arg;

	(void)sd;
	if (cmd == MINDONE_V4L2_CMD_SOF) {
		psim.seninf_sof_calls++;
		psim.last_seninf_sof_ns = sync ? sync->sof_boottime_ns : 0;
		return 0;
	}
	psim.seninf_route_calls++;
	return 0;
}

static int mock_seninf_stream(struct v4l2_subdev *sd, int enable)
{
	int want = enable ? 1 : 0;

	(void)sd;
	assert(psim.seninf_stream_on != want);
	if (want && psim.seninf_stream_fail_rc)
		return psim.seninf_stream_fail_rc;
	psim.seninf_stream_on = want;
	psim.seninf_stream_calls++;
	if (want)
		psim.seninf_stream_on_calls++;
	else
		psim.seninf_stream_off_calls++;
	return 0;
}

static const struct v4l2_subdev_core_ops mock_vcm_core = { .command = mock_vcm_cmd };
static const struct v4l2_subdev_ops mock_vcm_ops = { .core = &mock_vcm_core };
static const struct v4l2_subdev_core_ops mock_flash_core = { .command = mock_flash_cmd };
static const struct v4l2_subdev_ops mock_flash_ops = { .core = &mock_flash_core };
static const struct v4l2_subdev_core_ops mock_seninf_core = { .command = mock_seninf_cmd };
static const struct v4l2_subdev_video_ops mock_seninf_video = { .s_stream = mock_seninf_stream };
static const struct v4l2_subdev_ops mock_seninf_ops = { .core = &mock_seninf_core, .video = &mock_seninf_video };

static struct mtk_isp6s_v4l2 *setup_isp(struct platform_device *pdev,
					struct v4l2_subdev *seninf_sd,
					struct v4l2_subdev *vcm_sd,
					struct v4l2_subdev *flash_sd)
{
	psim_reset();
	memset(pdev, 0, sizeof(*pdev));
	assert(mtk_isp6s_v4l2_probe(pdev) == 0);
	struct mtk_isp6s_v4l2 *isp = platform_get_drvdata(pdev);
	isp->larb13_dev = &psim.larb13;
	isp->larb16_dev = &psim.larb16;
	v4l2_subdev_init(seninf_sd, &mock_seninf_ops);
	seninf_sd->entity.function = MEDIA_ENT_F_VID_IF_BRIDGE;
	v4l2_subdev_init(vcm_sd, &mock_vcm_ops);
	vcm_sd->entity.function = MEDIA_ENT_F_LENS;
	v4l2_subdev_init(flash_sd, &mock_flash_ops);
	flash_sd->entity.function = MEDIA_ENT_F_FLASH;
	assert(isp6s_async_bound(&isp->notifier, seninf_sd, NULL) == 0);
	assert(isp6s_async_bound(&isp->notifier, vcm_sd, NULL) == 0);
	assert(isp6s_async_bound(&isp->notifier, flash_sd, NULL) == 0);
	return isp;
}

static void init_buf(struct isp6s_buffer *b, struct isp6s_video_node *node, dma_addr_t addr)
{
	memset(b, 0, sizeof(*b));
	b->vb.vb2_buf.vb2_queue = &node->queue;
	b->vb.vb2_buf.plane_size = node->sizeimage;
	b->vb.vb2_buf.dma_addr = addr;
	assert(isp6s_buf_prepare(&b->vb.vb2_buf) == 0);
	isp6s_buf_queue(&b->vb.vb2_buf);
}

static void case_irq_and_fbc_lifecycle(void)
{
	struct platform_device pdev;
	struct v4l2_subdev seninf_sd, vcm_sd, flash_sd;
	struct mtk_isp6s_v4l2 *isp = setup_isp(&pdev, &seninf_sd, &vcm_sd, &flash_sd);
	struct isp6s_buffer b0, b1;

	assert(psim.dma_mask == DMA_BIT_MASK(34));
	assert(isp->raw_node.queue.allow_cache_hints == 1);
	assert(isp->pdaf_node.queue.allow_cache_hints == 1);
	assert(isp->cama_node.queue.allow_cache_hints == 1);
	for (int i = 0; i < 3; i++) {
		assert(psim.irqs[i].requested == 1);
		assert((psim.irqs[i].flags & IRQF_NO_AUTOEN) != 0);
		assert(psim.irqs[i].enabled == 0);
	}
	writel(CAMSV_INT_SOF, psim.camsv2_mem + CAMSV_REG_INT_STATUS);
	assert(camsv_irq_handler(359, &isp->raw_node) == IRQ_NONE);
	writel(CAMA_INT_SOF, psim.cama_mem + CAMA_REG_CTL_RAW_INT_STATUS);
	assert(cama_irq_handler(352, &isp->cama_node) == IRQ_NONE);

	init_buf(&b0, &isp->raw_node, 0x200100000ULL);
	init_buf(&b1, &isp->raw_node, 0x200200000ULL);
	assert(isp6s_start_streaming(&isp->raw_node.queue, 2) == 0);
	assert(isp->raw_node.hw_active && isp->raw_node.irq_enabled);
	assert(psim.irqs[0].enabled == 1);
	assert(readl(psim.camsv2_mem + CAMSV_REG_FBC_IMGO_CTL1) == CAMSV_FBC_ENABLE);
	assert(readl(psim.camsv2_mem + CAMSV_REG_INT_EN) == CAMSV_INT_CAPTURE_MASK);

	isp6s_stop_streaming(&isp->raw_node.queue);
	assert(!isp->raw_node.hw_active && !isp->raw_node.irq_enabled);
	assert(psim.irqs[0].enabled == 0);
	assert(readl(psim.camsv2_mem + CAMSV_REG_INT_EN) == 0);
	assert(camsv_irq_handler(359, &isp->raw_node) == IRQ_NONE);
	assert(b0.vb.vb2_buf.done_count == 1 && b1.vb.vb2_buf.done_count == 1);

	init_buf(&b0, &isp->cama_node, 0x200300000ULL);
	init_buf(&b1, &isp->cama_node, 0x200400000ULL);
	assert(isp6s_start_streaming(&isp->cama_node.queue, 2) == 0);
	assert(isp->cama_node.hw_active && isp->cama_node.irq_enabled);
	assert(psim.irqs[2].enabled == 1);
	assert(readl(psim.cama_mem + CAMA_REG_FBC_IMGO_CTL1) == 0);
	assert(readl(psim.cama_mem + CAMA_REG_CTL_SEL) == CAMA_CTL_SEL_IMG_TG);
	assert((readl(psim.cama_mem + CAMA_REG_CTL_FMT_SEL) & CAMA_CTL_FMT_PIX_BUS_2PXL) ==
	       CAMA_CTL_FMT_PIX_BUS_2PXL);
	assert(readl(psim.cama_mem + CAMA_REG_CTL_FMT2_SEL) == CAMA_CTL_FMT2_PIX_BUS_2PXL);
	assert(readl(psim.cama_mem + CAMA_REG_CTL_EN3) == CAMA_CTL_EN3_MRG_R3);
	assert(readl(psim.cama_mem + CAMA_REG_SEP_R1_CTL) == CAMA_SEP_R1_SRAM_DEF);
	assert(readl(psim.cama_mem + CAMA_REG_MRG_R3_CTL) == CAMA_MRG_R3_CTL_DEF);
	assert(readl(psim.cama_mem + CAMA_REG_MRG_R3_CROP) == ((isp->cama_node.width - 1U) << 16));
	assert(readl(psim.cama_mem + CAMA_REG_MRG_R3_VSIZE) == isp->cama_node.height);
	assert(readl(psim.cama_mem + CAMA_REG_CRP_R3_X_POS) ==
	       (((isp->cama_node.width >> 1) - 1U) << 16));
	assert(readl(psim.cama_mem + CAMA_REG_CRP_R3_Y_POS) ==
	       ((isp->cama_node.height - 1U) << 16));
	assert((readl(psim.cama_mem + CAMA_REG_PAK_R1_CONT) & (0x1fU << 16)) ==
	       CAMA_PAK_R1_IN_BIT_14);
	assert((readl(psim.cama_mem + CAMA_REG_TG_PATH_CFG) & (0x3U << 20)) ==
	       CAMA_TG_PATH_CFG_2PXL);
	assert((readl(psim.cama_mem + CAMA_REG_CTL_MISC) & (0xffU << 16)) ==
	       CAMA_CTL_MISC_CAMA_SEL);
	assert((readl(psim.cama_mem + CAMA_REG_TG_SEN_MODE) & ISP6S_TG_SEN_MODE_DBL_DATA_BUS) != 0);
	isp6s_stop_streaming(&isp->cama_node.queue);
	assert(readl(psim.cama_mem + CAMA_REG_CTL_EN3) == 0);
	assert(!isp->cama_node.hw_active && !isp->cama_node.irq_enabled && psim.irqs[2].enabled == 0);

	isp->larb13_dev = NULL;
	isp->larb16_dev = NULL;
	mtk_isp6s_v4l2_remove(&pdev);
	stub_free_devm();
}

static void case_vb2_state_machine(void)
{
	struct platform_device pdev;
	struct v4l2_subdev seninf_sd, vcm_sd, flash_sd;
	struct mtk_isp6s_v4l2 *isp = setup_isp(&pdev, &seninf_sd, &vcm_sd, &flash_sd);
	struct isp6s_buffer bufs[4];

	for (int i = 0; i < 4; i++)
		init_buf(&bufs[i], &isp->raw_node, 0x210000000ULL + (u64)i * 0x1000000ULL);
	assert(isp6s_start_streaming(&isp->raw_node.queue, 4) == 0);
	assert(isp->raw_node.active == &bufs[0] && !bufs[0].latched && isp->raw_node.next == NULL);

	stub_mono_ns = 5000000000ULL;
	stub_boot_ns = 95000000000ULL;
	writel(CAMSV_INT_SOF, psim.camsv2_mem + CAMSV_REG_INT_STATUS);
	assert(camsv_irq_handler(359, &isp->raw_node) == IRQ_HANDLED);
	assert(bufs[0].latched && isp->raw_node.next == &bufs[1]);
	assert(isp->last_sync.sof_boottime_ns == 95000000000ULL);
	assert(isp->last_sync.vcm_code == 333);
	assert(psim.flash_sof_calls == 1 && psim.last_flash_boot_ns == 95000000000ULL);
	assert(psim.seninf_sof_calls == 1 && psim.last_seninf_sof_ns == 95000000000ULL);
	assert(psim.v4l2_frame_sync_events == 1 && psim.last_frame_sync_seq == 0);
	{
		struct v4l2_fh fh = { 0 };
		struct v4l2_event_subscription sub_ok = { .type = V4L2_EVENT_FRAME_SYNC };
		struct v4l2_event_subscription sub_bad = { .type = 99U };

		assert(isp6s_raw_ioctl_ops.vidioc_subscribe_event(&fh, &sub_ok) == 0);
		assert(isp6s_raw_ioctl_ops.vidioc_subscribe_event(&fh, &sub_bad) == -EINVAL);
	}
	assert(readl(psim.camsv2_mem + CAMSV_REG_IMGO_BASE_ADDR) == lower_32_bits(bufs[1].dma_addr));

	stub_mono_ns = 5033000000ULL;
	stub_boot_ns = 95033000000ULL;
	writel(CAMSV_INT_HW_PASS1_DONE | CAMSV_INT_EXPDON, psim.camsv2_mem + CAMSV_REG_INT_STATUS);
	assert(camsv_irq_handler(359, &isp->raw_node) == IRQ_HANDLED);
	assert(bufs[0].vb.vb2_buf.done_count == 1 && bufs[0].vb.vb2_buf.last_state == VB2_BUF_STATE_DONE);
	assert(bufs[0].vb.vb2_buf.timestamp == 5000000000ULL);
	assert(psim.flash_expdon_calls == 1);
	assert(isp->raw_node.active == &bufs[1] && isp->raw_node.next == NULL);

	writel(CAMSV_INT_HW_PASS1_DONE, psim.camsv2_mem + CAMSV_REG_INT_STATUS);
	assert(camsv_irq_handler(359, &isp->raw_node) == IRQ_HANDLED);
	assert(bufs[0].vb.vb2_buf.done_count == 1 && bufs[1].vb.vb2_buf.done_count == 0);
	assert(isp->raw_node.drop_count == 1);

	isp6s_stop_streaming(&isp->raw_node.queue);
	assert(bufs[0].vb.vb2_buf.done_count == 1);
	assert(bufs[1].vb.vb2_buf.done_count == 1 && bufs[1].vb.vb2_buf.last_state == VB2_BUF_STATE_ERROR);
	assert(bufs[2].vb.vb2_buf.done_count == 1 && bufs[2].vb.vb2_buf.last_state == VB2_BUF_STATE_ERROR);
	assert(bufs[3].vb.vb2_buf.done_count == 1 && bufs[3].vb.vb2_buf.last_state == VB2_BUF_STATE_ERROR);

	init_buf(&bufs[0], &isp->raw_node, 0x220000000ULL);
	assert(isp6s_start_streaming(&isp->raw_node.queue, 1) == 0);
	stub_mono_ns = 6000000000ULL;
	writel(CAMSV_INT_SOF, psim.camsv2_mem + CAMSV_REG_INT_STATUS);
	assert(camsv_irq_handler(359, &isp->raw_node) == IRQ_HANDLED);
	assert(isp->raw_node.active == &bufs[0] && bufs[0].latched && isp->raw_node.next == NULL);
	assert(bufs[0].sof_mono_ns == 6000000000ULL);
	u32 drops_before = isp->raw_node.drop_count;
	writel(CAMSV_INT_HW_PASS1_DONE, psim.camsv2_mem + CAMSV_REG_INT_STATUS);
	assert(camsv_irq_handler(359, &isp->raw_node) == IRQ_HANDLED);
	assert(bufs[0].vb.vb2_buf.done_count == 0);
	assert(isp->raw_node.drop_count == drops_before + 1);

	init_buf(&bufs[1], &isp->raw_node, 0x221000000ULL);
	assert(isp->raw_node.active == &bufs[0] && bufs[0].latched && isp->raw_node.next == NULL);
	assert(readl(psim.camsv2_mem + CAMSV_REG_IMGO_BASE_ADDR) == lower_32_bits(bufs[0].dma_addr));
	stub_mono_ns = 6035000000ULL;
	writel(CAMSV_INT_SOF, psim.camsv2_mem + CAMSV_REG_INT_STATUS);
	assert(camsv_irq_handler(359, &isp->raw_node) == IRQ_HANDLED);
	assert(bufs[0].vb.vb2_buf.done_count == 0);
	assert(bufs[0].sof_mono_ns == 6000000000ULL);
	assert(isp->raw_node.active == &bufs[0] && bufs[0].latched && isp->raw_node.next == &bufs[1]);
	assert(readl(psim.camsv2_mem + CAMSV_REG_IMGO_BASE_ADDR) == lower_32_bits(bufs[1].dma_addr));
	writel(CAMSV_INT_HW_PASS1_DONE, psim.camsv2_mem + CAMSV_REG_INT_STATUS);
	assert(camsv_irq_handler(359, &isp->raw_node) == IRQ_HANDLED);
	assert(bufs[0].vb.vb2_buf.done_count == 1 && bufs[0].vb.vb2_buf.last_state == VB2_BUF_STATE_DONE);
	assert(isp->raw_node.active == &bufs[1] && !bufs[1].latched && isp->raw_node.next == NULL);

	for (int e = 0; e < 4; e++) {
		writel(CAMSV_INT_TG_ERR, psim.camsv2_mem + CAMSV_REG_INT_STATUS);
		assert(camsv_irq_handler(359, &isp->raw_node) == IRQ_HANDLED);
	}
	assert(isp->raw_node.recovery_work.scheduled == 1);
	isp6s_recovery_work(&isp->raw_node.recovery_work);
	assert(isp->raw_node.recovery_count == 1 && isp->raw_node.consecutive_errors == 0);
	assert(isp->raw_node.active == &bufs[1]);

	isp6s_stop_streaming(&isp->raw_node.queue);
	assert(bufs[1].vb.vb2_buf.done_count == 1);
	u32 rec_before = isp->raw_node.recovery_count;
	isp6s_recovery_work(&isp->raw_node.recovery_work);
	assert(isp->raw_node.recovery_count == rec_before);

	isp->larb13_dev = NULL;
	isp->larb16_dev = NULL;
	mtk_isp6s_v4l2_remove(&pdev);
	stub_free_devm();
}

static void case_mutual_exclusion_and_pm(void)
{
	struct platform_device pdev;
	struct v4l2_subdev seninf_sd, vcm_sd, flash_sd;
	struct mtk_isp6s_v4l2 *isp = setup_isp(&pdev, &seninf_sd, &vcm_sd, &flash_sd);
	struct isp6s_buffer br, bp, ba;

	init_buf(&br, &isp->raw_node, 0x230000000ULL);
	init_buf(&bp, &isp->pdaf_node, 0x231000000ULL);
	init_buf(&ba, &isp->cama_node, 0x232000000ULL);

	assert(isp6s_start_streaming(&isp->raw_node.queue, 1) == 0);
	assert(mtk_isp6s_v4l2_suspend(&pdev.dev) == -EBUSY);
	assert(psim.pd_cam.pm_usage == 1 && psim.larb13.pm_usage == 1 && psim.camsv_clks_on == 1);
	assert(psim.pd_cama.pm_usage == 0 && psim.larb16.pm_usage == 0 && psim.cama_clks_on == 0);
	assert(psim.seninf_stream_on == 1 && psim.seninf_stream_on_calls == 1 &&
	       psim.seninf_stream_off_calls == 0);
	assert(isp->seninf_stream_nodes == BIT(ISP6S_NODE_CAMSV_RAW));

	assert(isp6s_start_streaming(&isp->pdaf_node.queue, 1) == 0);
	assert(psim.pd_cam.pm_usage == 2 && psim.larb13.pm_usage == 2);
	assert(psim.seninf_stream_on == 1 && psim.seninf_stream_on_calls == 1 &&
	       psim.seninf_stream_off_calls == 0);
	assert(isp->seninf_stream_nodes == (BIT(ISP6S_NODE_CAMSV_RAW) | BIT(ISP6S_NODE_CAMSV_PDAF)));

	assert(isp6s_start_streaming(&isp->cama_node.queue, 1) == -EBUSY);
	assert(ba.vb.vb2_buf.done_count == 1 && ba.vb.vb2_buf.last_state == VB2_BUF_STATE_QUEUED);

	isp6s_stop_streaming(&isp->pdaf_node.queue);
	assert(psim.seninf_stream_on == 1 && psim.seninf_stream_off_calls == 0);
	assert(isp->seninf_stream_nodes == BIT(ISP6S_NODE_CAMSV_RAW));
	isp6s_stop_streaming(&isp->raw_node.queue);
	assert(mtk_isp6s_v4l2_suspend(&pdev.dev) == 0);
	{
		struct file f = { .drvdata = &isp->raw_node };
		struct v4l2_fmtdesc fd = { .index = 3 };
		struct v4l2_format fmt = {};

		assert(isp6s_enum_fmt_vid(&f, NULL, &fd) == 0);
		assert(fd.pixelformat == V4L2_PIX_FMT_SBGGR10P);
		fmt.fmt.pix.width = 4096;
		fmt.fmt.pix.height = 3072;
		fmt.fmt.pix.pixelformat = V4L2_PIX_FMT_SBGGR10P;
		assert(isp6s_s_fmt_vid(&f, NULL, &fmt) == 0);
		assert(isp->raw_node.pixelformat == V4L2_PIX_FMT_SBGGR10P);
	}
	assert(psim.seninf_stream_on == 0 && psim.seninf_stream_off_calls == 1);
	assert(isp->seninf_stream_nodes == 0);
	assert(psim.pd_cam.pm_usage == 0 && psim.larb13.pm_usage == 0 && psim.camsv_clks_on == 0);

	init_buf(&br, &isp->raw_node, 0x230000000ULL);
	psim.seninf_stream_fail_rc = -EIO;
	assert(isp6s_start_streaming(&isp->raw_node.queue, 1) == -EIO);
	psim.seninf_stream_fail_rc = 0;
	assert(psim.seninf_stream_on == 0 && isp->seninf_stream_nodes == 0 && isp->active_nodes == 0);
	assert(psim.pd_cam.pm_usage == 0 && psim.larb13.pm_usage == 0 && psim.camsv_clks_on == 0);
	assert(br.vb.vb2_buf.last_state == VB2_BUF_STATE_QUEUED);

	init_buf(&br, &isp->raw_node, 0x230000000ULL);
	assert(isp6s_start_streaming(&isp->raw_node.queue, 1) == 0);
	assert(psim.seninf_stream_on == 1 && isp->seninf_stream_nodes == BIT(ISP6S_NODE_CAMSV_RAW));
	isp6s_async_unbind(&isp->notifier, &seninf_sd, NULL);
	assert(isp->seninf_sd == NULL && isp->seninf_sync_sd == NULL && isp->seninf_stream_nodes == 0);
	{
		int sof_before = psim.seninf_sof_calls;

		psim.link_calls = 0;
		psim.link_fail_at = 1;
		psim.link_fail_rc = -ENOMEM;
		psim.remove_links_calls = 0;
		assert(isp6s_async_bound(&isp->notifier, &seninf_sd, NULL) == -ENOMEM);
		assert(isp->seninf_sd == NULL && isp->seninf_sync_sd == NULL);
		assert(psim.remove_links_calls == 0);

		psim.link_calls = 0;
		psim.link_fail_at = 2;
		psim.remove_links_calls = 0;
		assert(isp6s_async_bound(&isp->notifier, &seninf_sd, NULL) == -ENOMEM);
		assert(isp->seninf_sd == NULL && isp->seninf_sync_sd == NULL);
		assert(psim.remove_links_calls == 1 &&
		       psim.removed_entities[0] == &isp->raw_node.vdev.entity);

		psim.link_calls = 0;
		psim.link_fail_at = 3;
		psim.remove_links_calls = 0;
		assert(isp6s_async_bound(&isp->notifier, &seninf_sd, NULL) == -ENOMEM);
		assert(isp->seninf_sd == NULL && isp->seninf_sync_sd == NULL);
		assert(psim.remove_links_calls == 2 &&
		       psim.removed_entities[0] == &isp->pdaf_node.vdev.entity &&
		       psim.removed_entities[1] == &isp->raw_node.vdev.entity);

		isp6s_notify_sync(&isp->raw_node, MINDONE_V4L2_CMD_SOF, 1234ULL, 1U);
		assert(psim.seninf_sof_calls == sof_before);

		psim.link_fail_at = 0;
		psim.link_fail_rc = 0;
	}
	assert(isp6s_async_bound(&isp->notifier, &seninf_sd, NULL) == 0);
	assert(isp->seninf_sd == &seninf_sd && isp->seninf_sync_sd == &seninf_sd);
	psim.seninf_stream_on = 0;
	int off_before = psim.seninf_stream_off_calls;
	isp6s_stop_streaming(&isp->raw_node.queue);
	assert(psim.seninf_stream_off_calls == off_before && isp->seninf_stream_nodes == 0);

	init_buf(&ba, &isp->cama_node, 0x232000000ULL);
	assert(isp6s_start_streaming(&isp->cama_node.queue, 1) == 0);
	assert(psim.pd_cam.pm_usage == 1 && psim.pd_cama.pm_usage == 1);
	assert(psim.larb13.pm_usage == 1 && psim.larb16.pm_usage == 1);
	assert(psim.camsv_clks_on == 1 && psim.cama_clks_on == 1);

	init_buf(&br, &isp->raw_node, 0x230000000ULL);
	assert(isp6s_start_streaming(&isp->raw_node.queue, 1) == -EBUSY);
	assert(br.vb.vb2_buf.last_state == VB2_BUF_STATE_QUEUED);
	isp6s_stop_streaming(&isp->cama_node.queue);
	assert(psim.pd_cam.pm_usage == 0 && psim.pd_cama.pm_usage == 0);
	assert(psim.larb13.pm_usage == 0 && psim.larb16.pm_usage == 0);
	assert(psim.camsv_clks_on == 0 && psim.cama_clks_on == 0);

	psim.larb16.pm_fail_rc = -EIO;
	assert(isp6s_power_get(isp, true) == -EIO);
	assert(psim.pd_cam.pm_usage == 0 && psim.pd_cama.pm_usage == 0);
	assert(psim.larb13.pm_usage == 0 && psim.camsv_clks_on == 0 && psim.cama_clks_on == 0);
	psim.larb16.pm_fail_rc = 0;

	struct v4l2_format f;
	memset(&f, 0, sizeof(f));
	f.fmt.pix.width = 4096;
	f.fmt.pix.height = 3072;
	assert(isp6s_try_fmt_vid(NULL, NULL, &f) == 0);
	assert(f.fmt.pix.bytesperline == 5120 && f.fmt.pix.sizeimage == 5120U * 3072U);
	{
		struct file f_raw = { .drvdata = &isp->raw_node };
		struct file f_cama = { .drvdata = &isp->cama_node };

		memset(&f, 0, sizeof(f));
		f.fmt.pix.width = 8192;
		f.fmt.pix.height = 6144;
		assert(isp6s_try_fmt_vid(&f_raw, NULL, &f) == 0);
		assert(f.fmt.pix.width == 8192 && f.fmt.pix.bytesperline == 10240);
		assert(isp6s_s_fmt_vid(&f_raw, NULL, &f) == 0);
		memset(stub_icc_paths, 0, sizeof(stub_icc_paths));
		init_buf(&br, &isp->raw_node, 0x230000000ULL);
		assert(isp6s_start_streaming(&isp->raw_node.queue, 1) == 0);
		assert(isp->camsv_bw && isp->camsv_bw->peak >= 1200000U);
		isp6s_stop_streaming(&isp->raw_node.queue);
		assert(isp->camsv_bw->peak == 0U);

		memset(&f, 0, sizeof(f));
		f.fmt.pix.width = 8192;
		f.fmt.pix.height = 6144;
		assert(isp6s_try_fmt_vid(&f_cama, NULL, &f) == 0);
		assert(f.fmt.pix.width == ISP6S_CAMA_MAX_WIDTH);
	}
	{
		struct isp6s_buffer bc0, bc1;

		init_buf(&bc0, &isp->cama_node, 0x240000000ULL);
		init_buf(&bc1, &isp->cama_node, 0x241000000ULL);
		assert(isp6s_start_streaming(&isp->cama_node.queue, 2) == 0);
		writel(CAMA_INT_SOF, psim.cama_mem + CAMA_REG_CTL_RAW_INT_STATUS);
		assert(cama_irq_handler(352, &isp->cama_node) == IRQ_HANDLED);
		assert(isp->cama_node.active && isp->cama_node.active->latched && isp->cama_node.next);
		writel(CAMA_INT_SOF, psim.cama_mem + CAMA_REG_CTL_RAW_INT_STATUS);
		assert(cama_irq_handler(352, &isp->cama_node) == IRQ_HANDLED);
		assert(bc0.vb.vb2_buf.done_count == 1 &&
		       bc0.vb.vb2_buf.last_state == VB2_BUF_STATE_ERROR);
		u32 err_before = isp->cama_node.error_count;
		writel(CAMA_INT_TG_ERR, psim.cama_mem + CAMA_REG_CTL_RAW_INT_STATUS);
		writel(CAMA_INT5_IMGO_ERR, psim.cama_mem + CAMA_REG_CTL_RAW_INT5_STATUS);
		assert(cama_irq_handler(352, &isp->cama_node) == IRQ_HANDLED);
		assert(isp->cama_node.error_count == err_before + 1U);
		isp6s_stop_streaming(&isp->cama_node.queue);
	}

	u32 bpl = 0, h = 0, sz = 0;
	isp6s_calc_meta_fmt(0, &bpl, &h, &sz);
	assert(bpl == 2560U && h == 768U && sz == 2560U * 768U);
	isp6s_calc_meta_fmt(1280U * 288U, &bpl, &h, &sz);
	assert(bpl == 1280U && h == 288U && sz == 1280U * 288U);
	isp6s_calc_meta_fmt(1280U * 384U, &bpl, &h, &sz);
	assert(bpl == 1280U && h == 384U && sz == 1280U * 384U);

	isp->larb13_dev = NULL;
	isp->larb16_dev = NULL;
	mtk_isp6s_v4l2_remove(&pdev);
	stub_free_devm();
}

int main(int argc, char **argv)
{
	assert(argc == 2);
	if (!strcmp(argv[1], "irq-and-fbc-lifecycle"))
		case_irq_and_fbc_lifecycle();
	else if (!strcmp(argv[1], "vb2-state-machine"))
		case_vb2_state_machine();
	else if (!strcmp(argv[1], "mutual-exclusion-and-pm"))
		case_mutual_exclusion_and_pm();
	else
		return 2;
	printf("PASS isp6s:%s\n", argv[1]);
	return 0;
}
