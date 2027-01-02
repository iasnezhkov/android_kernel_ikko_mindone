// SPDX-License-Identifier: GPL-2.0
/* Copyright (C) 2026 The LineageOS Project */
#include "cam_stubs.h"
#include "mindone_cam_v4l2.h"

static struct {
	u8 reg_mem[0xa000];
	u8 ana_mem[0x10000];
	int has_ana_res;
	struct clk_bulk_data clks[5];
	int clk_enabled;
	int clk_fail_rc;
	struct regulator vcore;
	int opp_added;
	unsigned long last_opp_freq;
	int sysfs_created;
	int link_count;
	int link_fail_rc;
	u32 last_link_flags;
	int sensor_stream_calls;
	int sensor_streaming;
	int sensor_stream_fail_rc;
	int sensor_sof_calls;
	u64 last_sensor_sof_ns;
	bool sensor_has_pdaf;
} ssim;

static void ssim_reset(void)
{
	memset(&ssim, 0, sizeof(ssim));
	ssim.has_ana_res = 1;
	ssim.vcore.name = "dvfsrc-vcore";
	ssim.sensor_has_pdaf = true;
}

static u32 readl(const volatile void __iomem *addr)
{
	u32 v;

	memcpy(&v, (const void *)addr, sizeof(v));
	return v;
}

static void writel(u32 val, volatile void __iomem *addr)
{
	memcpy((void *)addr, &val, sizeof(val));
}

static int of_property_read_u32(const struct device_node *np, const char *prop, u32 *out)
{
	(void)np; (void)prop; (void)out;
	return -EINVAL;
}

static struct resource *platform_get_resource(struct platform_device *pdev, unsigned int type, unsigned int num)
{
	static struct resource r;

	(void)pdev; (void)type;
	if (num == 1 && !ssim.has_ana_res)
		return NULL;
	return &r;
}

static void __iomem *devm_platform_ioremap_resource(struct platform_device *pdev, unsigned int idx)
{
	(void)pdev;
	if (idx == 0)
		return ssim.reg_mem;
	if (idx == 1)
		return ssim.ana_mem;
	return ERR_PTR(-EINVAL);
}

static int devm_clk_bulk_get_all(struct device *dev, struct clk_bulk_data **clks)
{
	(void)dev;
	*clks = ssim.clks;
	return 5;
}

static int clk_bulk_prepare_enable(int num, const struct clk_bulk_data *clks)
{
	(void)num; (void)clks;
	if (ssim.clk_fail_rc)
		return ssim.clk_fail_rc;
	ssim.clk_enabled++;
	return 0;
}

static void clk_bulk_disable_unprepare(int num, const struct clk_bulk_data *clks)
{
	(void)num; (void)clks;
	ssim.clk_enabled--;
}

static struct regulator *devm_regulator_get_optional(struct device *dev, const char *id)
{
	(void)dev;
	if (!strcmp(id, "dvfsrc-vcore"))
		return &ssim.vcore;
	return ERR_PTR(-ENODEV);
}

static int regulator_set_voltage(struct regulator *r, int min_uv, int max_uv)
{
	(void)max_uv;
	if (r)
		r->uv = min_uv;
	return 0;
}

static int dev_pm_opp_of_add_table(struct device *dev)
{
	(void)dev;
	ssim.opp_added = 1;
	return 0;
}

static void dev_pm_opp_of_remove_table(struct device *dev)
{
	(void)dev;
	ssim.opp_added = 0;
}

static struct dev_pm_opp *dev_pm_opp_find_freq_ceil(struct device *dev, unsigned long *freq)
{
	static struct dev_pm_opp opp;

	(void)dev;
	ssim.last_opp_freq = *freq;
	opp.uv = (*freq >= 624000000UL) ? 725000UL : 650000UL;
	return &opp;
}

static unsigned long dev_pm_opp_get_voltage(struct dev_pm_opp *opp) { return opp->uv; }
static void dev_pm_opp_put(struct dev_pm_opp *opp) { (void)opp; }

static struct fwnode_handle *fwnode_graph_get_endpoint_by_id(struct fwnode_handle *fn, u32 port, u32 ep, unsigned long fl)
{
	(void)fn; (void)port; (void)ep; (void)fl;
	return NULL;
}

static int media_create_pad_link(struct media_entity *src, u16 src_pad,
				 struct media_entity *sink, u16 sink_pad, u32 flags)
{
	(void)src; (void)src_pad; (void)sink; (void)sink_pad;
	if (ssim.link_fail_rc)
		return ssim.link_fail_rc;
	ssim.link_count++;
	ssim.last_link_flags = flags;
	return 0;
}

static int sysfs_create_group(struct kobject *kobj, const struct attribute_group *grp)
{
	(void)kobj; (void)grp;
	ssim.sysfs_created = 1;
	return 0;
}

static void sysfs_remove_group(struct kobject *kobj, const struct attribute_group *grp)
{
	(void)kobj; (void)grp;
	ssim.sysfs_created = 0;
}

PRODUCTION_UNIT

static int mock_sensor_s_stream(struct v4l2_subdev *sd, int enable)
{
	(void)sd;
	ssim.sensor_stream_calls++;
	if (enable && ssim.sensor_stream_fail_rc)
		return ssim.sensor_stream_fail_rc;
	ssim.sensor_streaming = enable;
	return 0;
}

static int mock_sensor_get_frame_desc(struct v4l2_subdev *sd, unsigned int pad,
				      struct v4l2_mbus_frame_desc *fd)
{
	(void)sd; (void)pad;
	fd->type = V4L2_MBUS_FRAME_DESC_TYPE_CSI2;
	fd->num_entries = 1;
	fd->entry[0].bus.csi2.vc = 0;
	fd->entry[0].bus.csi2.dt = MINDONE_CSI2_DT_RAW10;
	if (ssim.sensor_has_pdaf) {
		fd->num_entries = 2;
		fd->entry[1].bus.csi2.vc = 0;
		fd->entry[1].bus.csi2.dt = MINDONE_CSI2_DT_PDAF;
	}
	return 0;
}

static long mock_sensor_command(struct v4l2_subdev *sd, unsigned int cmd, void *arg)
{
	const struct mindone_frame_sync *sync = arg;

	(void)sd;
	if (cmd == MINDONE_V4L2_CMD_SOF) {
		ssim.sensor_sof_calls++;
		ssim.last_sensor_sof_ns = sync ? sync->sof_boottime_ns : 0;
		return 0;
	}
	return -ENOTTY;
}

static const struct v4l2_subdev_core_ops mock_sensor_core_ops = {
	.command = mock_sensor_command,
};
static const struct v4l2_subdev_video_ops mock_sensor_video_ops = {
	.s_stream = mock_sensor_s_stream,
};
static const struct v4l2_subdev_pad_ops mock_sensor_pad_ops = {
	.get_frame_desc = mock_sensor_get_frame_desc,
};
static const struct v4l2_subdev_ops mock_sensor_ops = {
	.core = &mock_sensor_core_ops,
	.video = &mock_sensor_video_ops,
	.pad = &mock_sensor_pad_ops,
};

static struct mtk_seninf_isp6s *setup_seninf(struct platform_device *pdev, struct v4l2_subdev *src_sd)
{
	ssim_reset();
	memset(pdev, 0, sizeof(*pdev));
	assert(mtk_seninf_isp6s_probe(pdev) == 0);
	v4l2_subdev_init(src_sd, &mock_sensor_ops);
	struct mtk_seninf_isp6s *seninf = platform_get_drvdata(pdev);
	assert(seninf_async_bound(&seninf->notifier, src_sd, NULL) == 0);
	return seninf;
}

static void case_mux_routing(void)
{
	struct platform_device pdev;
	struct v4l2_subdev src_sd;
	struct mtk_seninf_isp6s *seninf = setup_seninf(&pdev, &src_sd);
	struct mindone_seninf_route r_raw = { MINDONE_SENINF_TARGET_CAMSV_RAW, 4096, 3072, true };
	struct mindone_seninf_route r_pdaf = { MINDONE_SENINF_TARGET_CAMSV_PDAF, 2560, 768, true };
	struct mindone_seninf_route r_cama = { MINDONE_SENINF_TARGET_CAMA_RAW, 8192, 6144, true };

	assert(seninf_command(&seninf->sd, MINDONE_V4L2_CMD_SENINF_ROUTE, &r_raw) == 0);
	assert(seninf_command(&seninf->sd, MINDONE_V4L2_CMD_SENINF_ROUTE, &r_pdaf) == 0);
	assert(seninf_s_stream(&seninf->sd, 1) == 0);
	assert(mtk_seninf_isp6s_suspend(&pdev.dev) == -EBUSY);
	assert(seninf->stream_count == 1 && ssim.sensor_streaming == 1 && ssim.clk_enabled == 1);
	{
		struct mindone_frame_sync sync = { .sof_boottime_ns = 123456789ULL, .sequence = 7 };

		assert(seninf_command(&seninf->sd, MINDONE_V4L2_CMD_SOF, &sync) == 0);
		assert(ssim.sensor_sof_calls == 1 && ssim.last_sensor_sof_ns == 123456789ULL);
	}
	assert(ssim.last_opp_freq == SENINF_OPP_RATE_CAMSV_HZ && ssim.vcore.uv == 650000);

	void __iomem *pbase = seninf_port_base(seninf);
	u32 en = readl(seninf->base + SENINF_CAM_MUX_EN);
	u32 ctrl0 = readl(seninf->base + SENINF_CAM_MUX_CTRL_0);
	u32 ctrl1 = readl(seninf->base + SENINF_CAM_MUX_CTRL_1);
	u32 opt5 = readl(seninf->base + SENINF_CAM_MUX0_OPT + 5 * 4);
	u32 opt6 = readl(seninf->base + SENINF_CAM_MUX0_OPT + 6 * 4);
	u32 s0 = readl(pbase + SENINF_REG_CSI2_S0_DI_CTRL);
	u32 s1 = readl(pbase + SENINF_REG_CSI2_S1_DI_CTRL);
	assert((en & BIT(0)) == 0);
	assert((en & BIT(5)) != 0);
	assert((en & BIT(6)) != 0);
	assert((ctrl0 & 0x0fU) == 0x0fU);
	assert(((ctrl1 >> 8) & 0x0fU) == 0U);
	assert(((ctrl1 >> 16) & 0x0fU) == 1U);
	assert(((opt5 >> 16) & 0x3fU) == MINDONE_CSI2_DT_RAW10);
	assert(((opt6 >> 16) & 0x3fU) == MINDONE_CSI2_DT_PDAF);
	assert(((s0 >> 16) & 0x3fU) == MINDONE_CSI2_DT_RAW10);
	assert(((s1 >> 16) & 0x3fU) == MINDONE_CSI2_DT_PDAF);

	assert(seninf_s_stream(&seninf->sd, 1) == 0);
	assert(seninf->stream_count == 2 && ssim.sensor_stream_calls == 1 && ssim.clk_enabled == 1);

	assert(seninf_command(&seninf->sd, MINDONE_V4L2_CMD_SENINF_ROUTE, &r_cama) == 0);
	en = readl(seninf->base + SENINF_CAM_MUX_EN);
	assert(en == BIT(0));
	assert(readl(pbase + SENINF_REG_CSI2_S1_DI_CTRL) == 0);
	assert(ssim.last_opp_freq == SENINF_OPP_RATE_CAMA_HZ && ssim.vcore.uv == 725000);

	assert(seninf_s_stream(&seninf->sd, 0) == 0);
	assert(seninf->stream_count == 1 && ssim.sensor_streaming == 1);
	assert(seninf_s_stream(&seninf->sd, 0) == 0);
	assert(seninf->stream_count == 0 && ssim.sensor_streaming == 0 && ssim.clk_enabled == 0);
	assert(ssim.vcore.uv == 0);

	struct mindone_seninf_route r_cama_off = { MINDONE_SENINF_TARGET_CAMA_RAW, 0, 0, false };
	struct mindone_seninf_route r_pdaf_off = { MINDONE_SENINF_TARGET_CAMSV_PDAF, 0, 0, false };
	struct mindone_seninf_route r_raw_off = { MINDONE_SENINF_TARGET_CAMSV_RAW, 0, 0, false };
	assert(seninf_command(&seninf->sd, MINDONE_V4L2_CMD_SENINF_ROUTE, &r_cama_off) == 0);
	assert(seninf_command(&seninf->sd, MINDONE_V4L2_CMD_SENINF_ROUTE, &r_pdaf_off) == 0);
	assert(seninf_command(&seninf->sd, MINDONE_V4L2_CMD_SENINF_ROUTE, &r_raw) == 0);
	assert(seninf_s_stream(&seninf->sd, 1) == 0);
	assert(seninf->stream_count == 1);
	writel(readl(seninf->base + SENINF_REG_MUX_CTRL_0) | BIT(20),
	       seninf->base + SENINF_REG_MUX_CTRL_0);
	assert(seninf_command(&seninf->sd, MINDONE_V4L2_CMD_SENINF_ROUTE, &r_pdaf) == 0);
	assert(seninf_s_stream(&seninf->sd, 1) == 0);
	assert(seninf->stream_count == 2);
	assert((readl(seninf->base + SENINF_REG_MUX_CTRL_0) & BIT(20)) != 0);
	assert((readl(seninf->base + SENINF_CAM_MUX_EN) & (BIT(5) | BIT(6))) == (BIT(5) | BIT(6)));
	assert(readl(pbase + SENINF_REG_CSI2_S1_DI_CTRL) != 0);
	writel(readl(seninf->base + SENINF_REG_MUX1_CTRL_0) | BIT(20),
	       seninf->base + SENINF_REG_MUX1_CTRL_0);
	assert(seninf_command(&seninf->sd, MINDONE_V4L2_CMD_SENINF_ROUTE, &r_raw_off) == 0);
	assert(seninf_s_stream(&seninf->sd, 0) == 0);
	assert(seninf->stream_count == 1);
	assert((readl(seninf->base + SENINF_REG_MUX1_CTRL_0) & BIT(20)) != 0);
	assert((readl(seninf->base + SENINF_CAM_MUX_EN) & BIT(5)) == 0);
	assert((readl(seninf->base + SENINF_CAM_MUX_EN) & BIT(6)) != 0);
	assert(readl(pbase + SENINF_REG_CSI2_S0_DI_CTRL) == 0);
	assert(seninf_command(&seninf->sd, MINDONE_V4L2_CMD_SENINF_ROUTE, &r_pdaf_off) == 0);
	assert(seninf_s_stream(&seninf->sd, 0) == 0);
	assert(seninf->stream_count == 0 && ssim.clk_enabled == 0);

	{
		struct mindone_seninf_route r_raw50 = { MINDONE_SENINF_TARGET_CAMSV_RAW, 8192, 6144, true };
		struct v4l2_subdev_state sd_st;

		struct v4l2_mbus_framefmt *cama_fmt;

		memset(&sd_st, 0, sizeof(sd_st));
		assert(seninf_init_state(&seninf->sd, &sd_st) == 0);
		cama_fmt = v4l2_subdev_state_get_format(&sd_st, SENINF_PAD_SRC_CAM_A);
		assert(cama_fmt->width == 4096 && cama_fmt->height == 3072);

		assert(seninf_command(&seninf->sd, MINDONE_V4L2_CMD_SENINF_ROUTE, &r_raw50) == 0);
		assert(seninf_s_stream(&seninf->sd, 1) == 0);
		assert(ssim.last_opp_freq == SENINF_OPP_RATE_CAMA_HZ && ssim.vcore.uv == 725000);
		assert(seninf_command(&seninf->sd, MINDONE_V4L2_CMD_SENINF_ROUTE, &r_raw) == 0);
		assert(ssim.last_opp_freq == SENINF_OPP_RATE_CAMSV_HZ && ssim.vcore.uv == 650000);
		assert(seninf_command(&seninf->sd, MINDONE_V4L2_CMD_SENINF_ROUTE, &r_raw50) == 0);
		assert(ssim.last_opp_freq == SENINF_OPP_RATE_CAMA_HZ && ssim.vcore.uv == 725000);
		assert(seninf_command(&seninf->sd, MINDONE_V4L2_CMD_SENINF_ROUTE, &r_raw_off) == 0);
		assert((readl(seninf->base + SENINF_CAM_MUX_EN) & BIT(5)) == 0);
		assert(ssim.vcore.uv == 725000);
		assert(seninf_s_stream(&seninf->sd, 0) == 0);
		assert(ssim.vcore.uv == 0);
	}

	ssim.sensor_stream_fail_rc = -EIO;
	assert(seninf_s_stream(&seninf->sd, 1) == -EIO);
	assert(seninf->stream_count == 0 && ssim.clk_enabled == 0 && !seninf->phy_powered && ssim.vcore.uv == 0);

	mtk_seninf_isp6s_remove(&pdev);
	stub_free_devm();
}

static void case_dphy_symmetry_and_lifetime(void)
{
	struct platform_device pdev;
	struct v4l2_subdev src_sd;
	struct mtk_seninf_isp6s *seninf = setup_seninf(&pdev, &src_sd);
	void __iomem *ana_port = seninf->ana_base + seninf->csi_port * MIPI_RX_ANA_PORT_STRIDE;
	void __iomem *csi_a = ana_port + MIPI_RX_ANA_CSI_A_OFF;
	void __iomem *dphy = ana_port + MIPI_RX_ANA_DPHY_OFF;
	void __iomem *pbase = seninf_port_base(seninf);

	assert(ssim.link_count == 1);
	assert((ssim.last_link_flags & (MEDIA_LNK_FL_ENABLED | MEDIA_LNK_FL_IMMUTABLE)) ==
	       (MEDIA_LNK_FL_ENABLED | MEDIA_LNK_FL_IMMUTABLE));
	assert(seninf->src_sd == &src_sd);

	assert(seninf_s_stream(&seninf->sd, 1) == 0);
	assert(seninf->phy_powered);
	assert((readl(csi_a + MIPI_RX_ANA00_CSI) & (BIT(0) | BIT(1))) == (BIT(0) | BIT(1)));
	assert((readl(csi_a + MIPI_RX_ANA20_CSI) & SENINF_ANA_LANE_PWR_MASK) == SENINF_ANA_LANE_PWR_MASK);
	assert(readl(dphy + MIPI_RX_DPHY_LANE_SEL) == SENINF_DPHY_4LANE_SEL);
	assert((readl(dphy + MIPI_RX_DPHY_LANE_EN) & SENINF_DPHY_4LANE_EN) == SENINF_DPHY_4LANE_EN);
	assert(((readl(dphy + MIPI_RX_DPHY_SETTLE_0) >> 16) & 0xffU) == SENINF_DPHY_SETTLE_DEF);

	assert(seninf_s_stream(&seninf->sd, 0) == 0);
	assert(!seninf->phy_powered);
	assert((readl(csi_a + MIPI_RX_ANA00_CSI) & (BIT(0) | BIT(1))) == 0);
	assert((readl(csi_a + MIPI_RX_ANA20_CSI) & SENINF_ANA_LANE_PWR_MASK) == 0);
	assert((readl(dphy + MIPI_RX_DPHY_LANE_EN) & SENINF_DPHY_4LANE_EN) == 0);
	assert(readl(seninf->base + SENINF_CAM_MUX_EN) == 0);
	assert(readl(pbase + SENINF_REG_CSI2_EN) == 0);

	seninf->ana_base = NULL;
	seninf_phy_power_ctrl(seninf, true);
	seninf_phy_power_ctrl(seninf, false);

	seninf_async_unbind(&seninf->notifier, &src_sd, NULL);
	assert(seninf->src_sd == NULL && seninf->src_sync_sd == NULL);
	{
		int before = ssim.sensor_sof_calls;
		struct mindone_frame_sync sync = { .sof_boottime_ns = 999ULL, .sequence = 9 };

		assert(seninf_command(&seninf->sd, MINDONE_V4L2_CMD_SOF, &sync) == 0);
		assert(ssim.sensor_sof_calls == before);

		ssim.link_fail_rc = -ENOMEM;
		assert(seninf_async_bound(&seninf->notifier, &src_sd, NULL) == -ENOMEM);
		ssim.link_fail_rc = 0;
		assert(seninf->src_sd == NULL && seninf->src_sync_sd == NULL);
		assert(seninf_command(&seninf->sd, MINDONE_V4L2_CMD_SOF, &sync) == 0);
		assert(ssim.sensor_sof_calls == before);
	}

	mtk_seninf_isp6s_remove(&pdev);
	assert(ssim.sysfs_created == 0 && ssim.opp_added == 0);
	assert(seninf->notifier.cleaned == 1 && seninf->sd.cleaned == 1);
	stub_free_devm();
}

int main(int argc, char **argv)
{
	assert(argc == 2);
	if (!strcmp(argv[1], "mux-routing"))
		case_mux_routing();
	else if (!strcmp(argv[1], "dphy-symmetry-and-lifetime"))
		case_dphy_symmetry_and_lifetime();
	else
		return 2;
	printf("PASS seninf:%s\n", argv[1]);
	return 0;
}
