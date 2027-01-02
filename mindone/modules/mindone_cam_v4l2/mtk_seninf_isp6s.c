// SPDX-License-Identifier: GPL-2.0
/* Copyright (C) 2026 The LineageOS Project */
#include <linux/clk.h>
#include <linux/delay.h>
#include <linux/io.h>
#include <linux/limits.h>
#include <linux/module.h>
#include <linux/mutex.h>
#include <linux/of.h>
#include <linux/of_graph.h>
#include <linux/platform_device.h>
#include <linux/pm_opp.h>
#include <linux/pm_runtime.h>
#include <linux/regulator/consumer.h>
#include <linux/spinlock.h>
#include <media/v4l2-async.h>
#include <media/v4l2-device.h>
#include <media/v4l2-fwnode.h>
#include <media/v4l2-subdev.h>

#include "mindone_cam_v4l2.h"

#define SENINF_MUX_CAMA_DEFAULT		0
#define SENINF_MUX_CAMSV2_DEFAULT	5
#define SENINF_MUX_CAMSV3_DEFAULT	6
#define SENINF_CSI_PORT_DEFAULT		1
#define SENINF_SRC_PORT_DEFAULT		2
#define SENINF_MAX_CAM_MUX		13
#define SENINF_MAX_SRC_PORT		6
#define SENINF_ANA_MAX_PORT		3
#define SENINF_OPP_RATE_CAMSV_HZ	392000000UL
#define SENINF_OPP_RATE_CAMA_HZ		624000000UL
#define SENINF_DPHY_SETTLE_DEF		0x20U
#define SENINF_DPHY_4LANE_SEL		0x80403102U
#define SENINF_DPHY_4LANE_EN		0x00000f01U
#define SENINF_ANA_LANE_PWR_MASK	0x003f0000U

struct mtk_seninf_isp6s {
	struct device *dev;
	void __iomem *base;
	void __iomem *ana_base;
	struct clk_bulk_data *clks;
	int num_clks;
	struct regulator *vcore_reg;
	struct v4l2_subdev sd;
	struct v4l2_async_notifier notifier;
	struct v4l2_subdev *src_sd;
	struct v4l2_subdev *src_sync_sd;
	struct media_pad pads[SENINF_PAD_MAX];
	struct mutex lock;
	spinlock_t sync_lock;
	unsigned int stream_count;
	bool opp_enabled;
	bool phy_powered;
	u32 csi_port;
	u32 src_port;
	u32 cama_mux_id;
	u32 raw_mux_id;
	u32 pdaf_mux_id;
	bool route_raw;
	bool route_pdaf;
	bool route_cama;
	u32 raw_w;
	u32 raw_h;
	u32 pdaf_w;
	u32 pdaf_h;
	u32 cama_w;
	u32 cama_h;
};

static inline struct mtk_seninf_isp6s *to_seninf(struct v4l2_subdev *sd)
{
	return container_of(sd, struct mtk_seninf_isp6s, sd);
}

static inline void __iomem *seninf_port_base(struct mtk_seninf_isp6s *seninf)
{
	return seninf->base + seninf->src_port * SENINF_PORT_STRIDE;
}

static void seninf_phy_power_ctrl(struct mtk_seninf_isp6s *seninf, bool enable)
{
	u32 ana_port = min_t(u32, seninf->csi_port, SENINF_ANA_MAX_PORT);
	void __iomem *csi_a;
	void __iomem *csi_b;
	void __iomem *dphy;
	void __iomem *phys[2];
	u32 val;
	u32 settle;
	int i;

	if (!seninf->ana_base)
		return;

	csi_a = seninf->ana_base + ana_port * MIPI_RX_ANA_PORT_STRIDE + MIPI_RX_ANA_CSI_A_OFF;
	csi_b = seninf->ana_base + ana_port * MIPI_RX_ANA_PORT_STRIDE + MIPI_RX_ANA_CSI_B_OFF;
	dphy = seninf->ana_base + ana_port * MIPI_RX_ANA_PORT_STRIDE + MIPI_RX_ANA_DPHY_OFF;
	phys[0] = csi_a;
	phys[1] = csi_b;

	for (i = 0; i < 2; i++) {
		val = readl(phys[i] + MIPI_RX_ANA20_CSI);
		val &= ~SENINF_ANA_LANE_PWR_MASK;
		writel(val, phys[i] + MIPI_RX_ANA20_CSI);

		val = readl(phys[i] + MIPI_RX_ANA00_CSI);
		val &= ~(BIT(0) | BIT(1));
		writel(val, phys[i] + MIPI_RX_ANA00_CSI);
	}
	usleep_range(200, 250);

	if (!enable) {
		val = readl(dphy + MIPI_RX_DPHY_LANE_EN);
		val &= ~SENINF_DPHY_4LANE_EN;
		writel(val, dphy + MIPI_RX_DPHY_LANE_EN);
		seninf->phy_powered = false;
		return;
	}

	for (i = 0; i < 2; i++) {
		val = readl(phys[i] + MIPI_RX_ANA00_CSI) | BIT(0);
		writel(val, phys[i] + MIPI_RX_ANA00_CSI);
	}
	usleep_range(30, 50);

	for (i = 0; i < 2; i++) {
		val = readl(phys[i] + MIPI_RX_ANA00_CSI) | BIT(1);
		writel(val, phys[i] + MIPI_RX_ANA00_CSI);
	}
	usleep_range(1, 5);

	for (i = 0; i < 2; i++) {
		val = readl(phys[i] + MIPI_RX_ANA20_CSI) | SENINF_ANA_LANE_PWR_MASK;
		writel(val, phys[i] + MIPI_RX_ANA20_CSI);
	}
	usleep_range(1, 5);

	for (i = 0; i < 2; i++) {
		writel((readl(phys[i] + MIPI_RX_ANA04_CSI) & ~0x00070f77U) | 0x00020844U,
		       phys[i] + MIPI_RX_ANA04_CSI);
		writel((readl(phys[i] + MIPI_RX_ANA08_CSI) & ~0x77031f1fU) | 0x44001010U,
		       phys[i] + MIPI_RX_ANA08_CSI);
		writel((readl(phys[i] + MIPI_RX_ANA0C_CSI) & ~0x1f1fU) | 0x1010U,
		       phys[i] + MIPI_RX_ANA0C_CSI);
		writel((readl(phys[i] + MIPI_RX_ANA10_CSI) & ~0x1f1fU) | 0x1010U,
		       phys[i] + MIPI_RX_ANA10_CSI);
		writel((readl(phys[i] + MIPI_RX_ANA14_CSI) & ~0xff7fU) | 0x0077U,
		       phys[i] + MIPI_RX_ANA14_CSI);
		writel((readl(phys[i] + MIPI_RX_ANA18_CSI) & ~0x3f00003fU) | 0x09U,
		       phys[i] + MIPI_RX_ANA18_CSI);
		writel(readl(phys[i] + MIPI_RX_ANA1C_CSI) & ~0x3f000000U,
		       phys[i] + MIPI_RX_ANA1C_CSI);
		writel((readl(phys[i] + MIPI_RX_ANA24_CSI) & 0x0000ffffU) | 0x30030000U,
		       phys[i] + MIPI_RX_ANA24_CSI);
		writel((readl(phys[i] + MIPI_RX_ANA_F0_CSI) & ~0x30000U) | 0x20000U,
		       phys[i] + MIPI_RX_ANA_F0_CSI);
		writel(readl(phys[i] + MIPI_RX_ANA00_CSI) & ~(BIT(21) | BIT(22)),
		       phys[i] + MIPI_RX_ANA00_CSI);
	}

	val = readl(csi_a + MIPI_RX_ANA00_CSI);
	val &= ~(BIT(20) | 0x7000U);
	val |= 0x4700U;
	writel(val, csi_a + MIPI_RX_ANA00_CSI);

	val = readl(csi_b + MIPI_RX_ANA00_CSI);
	val &= ~(BIT(20) | 0x7000U);
	val |= 0x0700U;
	writel(val, csi_b + MIPI_RX_ANA00_CSI);

	writel((readl(csi_a + MIPI_RX_ANA14_CSI) & ~0xff7fU) | 0x0047U,
	       csi_a + MIPI_RX_ANA14_CSI);
	writel((readl(csi_b + MIPI_RX_ANA14_CSI) & ~0xff7fU) | 0x0047U,
	       csi_b + MIPI_RX_ANA14_CSI);

	writel(readl(dphy + MIPI_RX_DPHY_TRAIL_0) & ~0x00ff0000U,
	       dphy + MIPI_RX_DPHY_TRAIL_0);
	writel(readl(dphy + MIPI_RX_DPHY_TRAIL_1) & ~0x00ff0000U,
	       dphy + MIPI_RX_DPHY_TRAIL_1);

	settle = (SENINF_DPHY_SETTLE_DEF << 16) | 0x1702U;
	writel((readl(dphy + MIPI_RX_DPHY_SETTLE_0) & ~0x00ffffffU) | settle,
	       dphy + MIPI_RX_DPHY_SETTLE_0);
	writel((readl(dphy + MIPI_RX_DPHY_SETTLE_1) & ~0x00ffffffU) | settle,
	       dphy + MIPI_RX_DPHY_SETTLE_1);
	writel((readl(dphy + MIPI_RX_DPHY_SETTLE_2) & ~0x00ffffffU) | settle,
	       dphy + MIPI_RX_DPHY_SETTLE_2);
	writel((readl(dphy + MIPI_RX_DPHY_SETTLE_3) & ~0x00ffffffU) | settle,
	       dphy + MIPI_RX_DPHY_SETTLE_3);

	val = readl(dphy + MIPI_RX_DPHY_LANE_SEL);
	val = (val & ~0x80777707U) | SENINF_DPHY_4LANE_SEL;
	writel(val, dphy + MIPI_RX_DPHY_LANE_SEL);
	val = readl(dphy + MIPI_RX_DPHY_LANE_EN);
	val &= ~BIT(1);
	val |= SENINF_DPHY_4LANE_EN;
	writel(val, dphy + MIPI_RX_DPHY_LANE_EN);
	writel(readl(dphy + MIPI_RX_DPHY_LANE_SEL) | BIT(31),
	       dphy + MIPI_RX_DPHY_LANE_SEL);
	seninf->phy_powered = true;
}

static void seninf_update_opp_voltage_locked(struct mtk_seninf_isp6s *seninf, unsigned long rate_hz)
{
	struct dev_pm_opp *opp;
	unsigned long freq = rate_hz;
	unsigned long uv;

	if (!seninf->opp_enabled)
		return;

	if (rate_hz == 0) {
		if (seninf->vcore_reg)
			regulator_set_voltage(seninf->vcore_reg, 0, INT_MAX);
		return;
	}

	opp = dev_pm_opp_find_freq_ceil(seninf->dev, &freq);
	if (IS_ERR(opp))
		return;
	uv = dev_pm_opp_get_voltage(opp);
	dev_pm_opp_put(opp);
	if (seninf->vcore_reg && uv)
		regulator_set_voltage(seninf->vcore_reg, (int)uv, INT_MAX);
}

static void seninf_set_top_mux(struct mtk_seninf_isp6s *seninf, u32 mux_id, u32 seninf_idx)
{
	u32 reg_off = (mux_id < 4U) ? SENINF_TOP_MUX_CTRL_0 : SENINF_TOP_MUX_CTRL_1;
	u32 shift = (mux_id % 4U) * 8U;
	u32 val;

	if (mux_id >= 8U)
		return;
	val = readl(seninf->base + reg_off);
	val &= ~(0x0fU << shift);
	val |= (seninf_idx & 0x0fU) << shift;
	writel(val, seninf->base + reg_off);
}

static void seninf_program_cam_mux(struct mtk_seninf_isp6s *seninf, u32 cam_mux,
				   u32 src_mux, u32 vc, u32 dt,
				   u32 width, u32 height, bool enable)
{
	u32 ctrl_off = SENINF_CAM_MUX_CTRL_0 + 4U * (cam_mux / 4U);
	u32 shift = (cam_mux % 4U) * 8U;
	u32 ctrl_val;
	u32 opt_val;
	u32 en_val;

	if (cam_mux >= SENINF_MAX_CAM_MUX)
		return;

	ctrl_val = readl(seninf->base + ctrl_off);
	ctrl_val &= ~(0x0fU << shift);
	ctrl_val |= (enable ? (src_mux & 0x0fU) : 0x0fU) << shift;
	writel(ctrl_val, seninf->base + ctrl_off);

	if (enable) {
		opt_val = BIT(0) | BIT(1) | ((vc & 0x1fU) << 8) | ((dt & 0x3fU) << 16);
		writel(opt_val, seninf->base + SENINF_CAM_MUX0_OPT + cam_mux * 4U);
		if (width && height)
			writel((width & 0xffffU) | ((height & 0xffffU) << 16),
			       seninf->base + SENINF_CAM_MUX0_CHK_CTL_1 + cam_mux * 0x10U);
		writel(0, seninf->base + SENINF_CAM_MUX0_CHK_CTL_0 + cam_mux * 0x10U);
		writel(0x3U << (cam_mux * 2U), seninf->base + SENINF_CAM_MUX_IRQ_STATUS);
		en_val = readl(seninf->base + SENINF_CAM_MUX_EN) | BIT(cam_mux);
		writel(en_val, seninf->base + SENINF_CAM_MUX_EN);
	} else {
		en_val = readl(seninf->base + SENINF_CAM_MUX_EN) & ~BIT(cam_mux);
		writel(en_val, seninf->base + SENINF_CAM_MUX_EN);
		writel(0, seninf->base + SENINF_CAM_MUX0_OPT + cam_mux * 4U);
		writel(0, seninf->base + SENINF_CAM_MUX0_CHK_CTL_0 + cam_mux * 0x10U);
	}
}

static void seninf_query_sensor_vc_dt(struct mtk_seninf_isp6s *seninf,
				      u32 *raw_vc, u32 *raw_dt,
				      u32 *pdaf_vc, u32 *pdaf_dt,
				      bool *has_pdaf)
{
	struct v4l2_mbus_frame_desc fd;
	unsigned int i;

	*raw_vc = 0;
	*raw_dt = MINDONE_CSI2_DT_RAW10;
	*pdaf_vc = 0;
	*pdaf_dt = MINDONE_CSI2_DT_PDAF;
	*has_pdaf = false;

	if (!seninf->src_sd)
		return;
	memset(&fd, 0, sizeof(fd));
	if (v4l2_subdev_call(seninf->src_sd, pad, get_frame_desc, 0, &fd))
		return;

	for (i = 0; i < fd.num_entries; i++) {
		if (fd.entry[i].bus.csi2.dt == MINDONE_CSI2_DT_PDAF) {
			*pdaf_vc = fd.entry[i].bus.csi2.vc;
			*pdaf_dt = fd.entry[i].bus.csi2.dt;
			*has_pdaf = true;
		} else if (fd.entry[i].bus.csi2.dt) {
			*raw_vc = fd.entry[i].bus.csi2.vc;
			*raw_dt = fd.entry[i].bus.csi2.dt;
		}
	}
}

static void seninf_apply_raw_mux_locked(struct mtk_seninf_isp6s *seninf,
					u32 raw_vc, u32 raw_dt)
{
	void __iomem *pbase = seninf_port_base(seninf);
	u32 val;

	if (seninf->route_cama || seninf->route_raw) {
		val = BIT(0) | BIT(4) | ((raw_vc & 0x03U) << 8) | ((raw_dt & 0x3fU) << 16);
		writel(val, pbase + SENINF_REG_CSI2_S0_DI_CTRL);
		writel(readl(pbase + SENINF_REG_CSI2_S0_CH_CTRL) | BIT(8),
		       pbase + SENINF_REG_CSI2_S0_CH_CTRL);

		writel(0xffffffffU, seninf->base + SENINF_REG_MUX_IRQ_STATUS);
		seninf_set_top_mux(seninf, 0U, seninf->src_port);
		val = (readl(seninf->base + SENINF_REG_MUX_CTRL_1) & ~0x30fU) | 0x108U;
		writel(val, seninf->base + SENINF_REG_MUX_CTRL_1);
		writel(readl(seninf->base + SENINF_REG_MUX_CTRL_2) & ~0x30000U,
		       seninf->base + SENINF_REG_MUX_CTRL_2);
		val = readl(seninf->base + SENINF_REG_MUX_CTRL_0);
		writel(val | 0x6U, seninf->base + SENINF_REG_MUX_CTRL_0);
		writel((val & ~0x6U) | BIT(0), seninf->base + SENINF_REG_MUX_CTRL_0);
	} else {
		seninf_program_cam_mux(seninf, seninf->cama_mux_id, 0U,
				       0, 0, 0, 0, false);
		seninf_program_cam_mux(seninf, seninf->raw_mux_id, 0U,
				       0, 0, 0, 0, false);
		writel(readl(seninf->base + SENINF_REG_MUX_CTRL_0) & ~BIT(0),
		       seninf->base + SENINF_REG_MUX_CTRL_0);
		writel(0, pbase + SENINF_REG_CSI2_S0_DI_CTRL);
		writel(readl(pbase + SENINF_REG_CSI2_S0_CH_CTRL) & ~BIT(8),
		       pbase + SENINF_REG_CSI2_S0_CH_CTRL);
		return;
	}

	if (seninf->route_cama) {
		seninf_program_cam_mux(seninf, seninf->raw_mux_id, 0U,
				       0, 0, 0, 0, false);
		seninf_program_cam_mux(seninf, seninf->cama_mux_id, 0U,
				       raw_vc, raw_dt, seninf->cama_w, seninf->cama_h, true);
		return;
	}

	seninf_program_cam_mux(seninf, seninf->cama_mux_id, 0U,
			       0, 0, 0, 0, false);
	seninf_program_cam_mux(seninf, seninf->raw_mux_id, 0U,
			       raw_vc, raw_dt, seninf->raw_w, seninf->raw_h, true);
}

static void seninf_apply_pdaf_mux_locked(struct mtk_seninf_isp6s *seninf,
					 u32 pdaf_vc, u32 pdaf_dt, bool has_pdaf)
{
	void __iomem *pbase = seninf_port_base(seninf);
	u32 val;

	if (seninf->route_pdaf && has_pdaf && !seninf->route_cama) {
		val = BIT(0) | BIT(4) | ((pdaf_vc & 0x03U) << 8) | ((pdaf_dt & 0x3fU) << 16);
		writel(val, pbase + SENINF_REG_CSI2_S1_DI_CTRL);
		writel(readl(pbase + SENINF_REG_CSI2_S1_CH_CTRL) | BIT(9),
		       pbase + SENINF_REG_CSI2_S1_CH_CTRL);

		writel(0xffffffffU, seninf->base + SENINF_REG_MUX1_IRQ_STATUS);
		seninf_set_top_mux(seninf, 1U, seninf->src_port);
		val = (readl(seninf->base + SENINF_REG_MUX1_CTRL_1) & ~0x30fU) | 0x109U;
		writel(val, seninf->base + SENINF_REG_MUX1_CTRL_1);
		writel(readl(seninf->base + SENINF_REG_MUX1_CTRL_2) & ~0x30000U,
		       seninf->base + SENINF_REG_MUX1_CTRL_2);
		val = readl(seninf->base + SENINF_REG_MUX1_CTRL_0);
		writel(val | 0x6U, seninf->base + SENINF_REG_MUX1_CTRL_0);
		writel((val & ~0x6U) | BIT(0), seninf->base + SENINF_REG_MUX1_CTRL_0);

		seninf_program_cam_mux(seninf, seninf->pdaf_mux_id, 1U,
				       pdaf_vc, pdaf_dt, seninf->pdaf_w, seninf->pdaf_h, true);
	} else {
		seninf_program_cam_mux(seninf, seninf->pdaf_mux_id, 0U,
				       0, 0, 0, 0, false);
		writel(readl(seninf->base + SENINF_REG_MUX1_CTRL_0) & ~BIT(0),
		       seninf->base + SENINF_REG_MUX1_CTRL_0);
		writel(0, pbase + SENINF_REG_CSI2_S1_DI_CTRL);
		writel(readl(pbase + SENINF_REG_CSI2_S1_CH_CTRL) & ~BIT(9),
		       pbase + SENINF_REG_CSI2_S1_CH_CTRL);
	}
}

static void seninf_apply_routes_locked(struct mtk_seninf_isp6s *seninf)
{
	void __iomem *pbase = seninf_port_base(seninf);
	unsigned long opp_rate;
	u32 raw_vc;
	u32 raw_dt;
	u32 pdaf_vc;
	u32 pdaf_dt;
	bool has_pdaf;
	u32 val;

	opp_rate = (seninf->route_cama || (seninf->route_raw && seninf->raw_w > 4096U))
		   ? SENINF_OPP_RATE_CAMA_HZ : SENINF_OPP_RATE_CAMSV_HZ;
	seninf_update_opp_voltage_locked(seninf, opp_rate);

	val = readl(seninf->base + SENINF_TOP_PHY_CTL_CSI0 + seninf->csi_port * 4U);
	val = (val & ~0x303U) | BIT(0);
	writel(val, seninf->base + SENINF_TOP_PHY_CTL_CSI0 + seninf->csi_port * 4U);

	if (!seninf->phy_powered)
		seninf_phy_power_ctrl(seninf, true);

	seninf_query_sensor_vc_dt(seninf, &raw_vc, &raw_dt, &pdaf_vc, &pdaf_dt, &has_pdaf);

	writel(0xffffffffU, pbase + SENINF_CRC_ECC_ERR);
	writel(0xffffffffU, seninf->base + SENINF_REG_MUX_IRQ_STATUS);
	writel(0xffffffffU, seninf->base + SENINF_CAM_MUX_IRQ_STATUS);

	writel(readl(pbase + SENINF_REG_CSI2_DGB_CTRL) | BIT(17),
	       pbase + SENINF_REG_CSI2_DGB_CTRL);
	writel(readl(pbase + SENINF_REG_CSI2_RESYNC_CTRL) | BIT(8),
	       pbase + SENINF_REG_CSI2_RESYNC_CTRL);
	writel(readl(pbase + SENINF_REG_CSI2_OPT) & ~BIT(0), pbase + SENINF_REG_CSI2_OPT);
	writel(readl(pbase + SENINF_REG_CSI2_HDR_MODE_0) & ~0x7ffU,
	       pbase + SENINF_REG_CSI2_HDR_MODE_0);
	writel(0x0fU, pbase + SENINF_REG_CSI2_EN);

	writel(readl(pbase + SENINF_REG_CSI2_CTRL) | BIT(0), pbase + SENINF_REG_CSI2_CTRL);
	writel(readl(pbase + SENINF_REG_CTRL) | BIT(0), pbase + SENINF_REG_CTRL);

	seninf_apply_raw_mux_locked(seninf, raw_vc, raw_dt);
	seninf_apply_pdaf_mux_locked(seninf, pdaf_vc, pdaf_dt, has_pdaf);
}

static void seninf_disable_hw_locked(struct mtk_seninf_isp6s *seninf)
{
	void __iomem *pbase = seninf_port_base(seninf);

	seninf_program_cam_mux(seninf, seninf->cama_mux_id, 0U,
			       0, 0, 0, 0, false);
	seninf_program_cam_mux(seninf, seninf->raw_mux_id, 0U,
			       0, 0, 0, 0, false);
	seninf_program_cam_mux(seninf, seninf->pdaf_mux_id, 0U,
			       0, 0, 0, 0, false);
	writel(readl(seninf->base + SENINF_REG_MUX_CTRL_0) & ~BIT(0),
	       seninf->base + SENINF_REG_MUX_CTRL_0);
	writel(readl(seninf->base + SENINF_REG_MUX1_CTRL_0) & ~BIT(0),
	       seninf->base + SENINF_REG_MUX1_CTRL_0);
	writel(0, pbase + SENINF_REG_CSI2_S0_DI_CTRL);
	writel(0, pbase + SENINF_REG_CSI2_S1_DI_CTRL);
	writel(readl(pbase + SENINF_REG_CSI2_S1_CH_CTRL) & ~BIT(9),
	       pbase + SENINF_REG_CSI2_S1_CH_CTRL);
	writel(0, pbase + SENINF_REG_CSI2_EN);
	writel(readl(pbase + SENINF_REG_CSI2_CTRL) & ~BIT(0), pbase + SENINF_REG_CSI2_CTRL);
	writel(readl(pbase + SENINF_REG_CTRL) & ~BIT(0), pbase + SENINF_REG_CTRL);
	seninf_phy_power_ctrl(seninf, false);
}

static long seninf_command(struct v4l2_subdev *sd, unsigned int cmd, void *arg)
{
	struct mtk_seninf_isp6s *seninf = to_seninf(sd);
	const struct mindone_seninf_route *route = arg;
	u32 raw_vc;
	u32 raw_dt;
	u32 pdaf_vc;
	u32 pdaf_dt;
	bool has_pdaf;

	if (cmd == MINDONE_V4L2_CMD_SOF) {
		unsigned long flags;
		long ret = 0;

		spin_lock_irqsave(&seninf->sync_lock, flags);
		if (seninf->src_sync_sd)
			ret = v4l2_subdev_call(seninf->src_sync_sd, core, command, cmd, arg);
		spin_unlock_irqrestore(&seninf->sync_lock, flags);
		return ret;
	}

	if (cmd == MINDONE_V4L2_CMD_GET_FPS && arg) {
		struct media_pad *remote_pad;
		struct v4l2_subdev *src_sd;
		struct v4l2_subdev_frame_interval fi = {
			.which = V4L2_SUBDEV_FORMAT_ACTIVE,
		};
		u32 *out_fps = arg;
		int ret;

		mutex_lock(&seninf->lock);
		remote_pad = media_pad_remote_pad_first(&seninf->pads[SENINF_PAD_SINK]);
		src_sd = remote_pad ? media_entity_to_v4l2_subdev(remote_pad->entity) : seninf->src_sd;
		ret = src_sd ? v4l2_subdev_call(src_sd, pad, get_frame_interval, NULL, &fi) : -ENODATA;
		mutex_unlock(&seninf->lock);
		if (ret != 0 || !fi.interval.numerator || !fi.interval.denominator)
			return -ENODATA;
		*out_fps = clamp_t(u32, DIV_ROUND_UP(fi.interval.denominator,
						     fi.interval.numerator),
				   10U, 120U);
		return 0;
	}

	if (cmd != MINDONE_V4L2_CMD_SENINF_ROUTE || !route)
		return -ENOTTY;

	mutex_lock(&seninf->lock);
	switch (route->target) {
	case MINDONE_SENINF_TARGET_CAMSV_RAW:
		seninf->route_raw = route->enable;
		seninf->raw_w = route->width;
		seninf->raw_h = route->height;
		if (seninf->stream_count > 0 && !seninf->route_cama) {
			unsigned long opp_rate =
				(seninf->route_raw && seninf->raw_w > 4096U)
				? SENINF_OPP_RATE_CAMA_HZ : SENINF_OPP_RATE_CAMSV_HZ;

			if (opp_rate == SENINF_OPP_RATE_CAMA_HZ)
				seninf_update_opp_voltage_locked(seninf, opp_rate);
			seninf_query_sensor_vc_dt(seninf, &raw_vc, &raw_dt,
						  &pdaf_vc, &pdaf_dt, &has_pdaf);
			seninf_apply_raw_mux_locked(seninf, raw_vc, raw_dt);
			if (opp_rate != SENINF_OPP_RATE_CAMA_HZ &&
			    (seninf->route_raw || seninf->route_pdaf))
				seninf_update_opp_voltage_locked(seninf, opp_rate);
		}
		break;
	case MINDONE_SENINF_TARGET_CAMSV_PDAF:
		seninf->route_pdaf = route->enable;
		seninf->pdaf_w = route->width;
		seninf->pdaf_h = route->height;
		if (seninf->stream_count > 0 && !seninf->route_cama) {
			seninf_query_sensor_vc_dt(seninf, &raw_vc, &raw_dt,
						  &pdaf_vc, &pdaf_dt, &has_pdaf);
			seninf_apply_pdaf_mux_locked(seninf, pdaf_vc, pdaf_dt, has_pdaf);
		}
		break;
	case MINDONE_SENINF_TARGET_CAMA_RAW:
		seninf->route_cama = route->enable;
		seninf->cama_w = route->width;
		seninf->cama_h = route->height;
		if (seninf->stream_count > 0)
			seninf_apply_routes_locked(seninf);
		break;
	default:
		mutex_unlock(&seninf->lock);
		return -EINVAL;
	}
	mutex_unlock(&seninf->lock);
	return 0;
}

static int seninf_s_stream(struct v4l2_subdev *sd, int enable)
{
	struct mtk_seninf_isp6s *seninf = to_seninf(sd);
	struct media_pad *remote_pad;
	struct v4l2_subdev *src_sd;
	int ret = 0;

	mutex_lock(&seninf->lock);
	remote_pad = media_pad_remote_pad_first(&seninf->pads[SENINF_PAD_SINK]);
	src_sd = remote_pad ? media_entity_to_v4l2_subdev(remote_pad->entity) : seninf->src_sd;
	seninf->src_sd = src_sd;

	if (enable) {
		if (seninf->stream_count > 0) {
			seninf->stream_count++;
			goto out_unlock;
		}
		ret = pm_runtime_resume_and_get(seninf->dev);
		if (ret < 0)
			goto out_unlock;
		ret = clk_bulk_prepare_enable(seninf->num_clks, seninf->clks);
		if (ret) {
			pm_runtime_put(seninf->dev);
			goto out_unlock;
		}
		if (!seninf->route_raw && !seninf->route_pdaf && !seninf->route_cama) {
			seninf->route_raw = true;
			seninf->route_pdaf = true;
		}
		seninf_apply_routes_locked(seninf);
		if (src_sd) {
			ret = v4l2_subdev_call(src_sd, video, s_stream, 1);
			if (ret) {
				seninf_disable_hw_locked(seninf);
				clk_bulk_disable_unprepare(seninf->num_clks, seninf->clks);
				seninf_update_opp_voltage_locked(seninf, 0);
				pm_runtime_put(seninf->dev);
				goto out_unlock;
			}
		}
		seninf->stream_count = 1;
	} else {
		if (seninf->stream_count == 0)
			goto out_unlock;
		seninf->stream_count--;
		if (seninf->stream_count > 0)
			goto out_unlock;
		if (src_sd)
			v4l2_subdev_call(src_sd, video, s_stream, 0);
		seninf_disable_hw_locked(seninf);
		clk_bulk_disable_unprepare(seninf->num_clks, seninf->clks);
		seninf_update_opp_voltage_locked(seninf, 0);
		pm_runtime_put(seninf->dev);
	}

out_unlock:
	mutex_unlock(&seninf->lock);
	return ret;
}

static int seninf_init_state(struct v4l2_subdev *sd, struct v4l2_subdev_state *sd_state)
{
	struct v4l2_mbus_framefmt *fmt;
	unsigned int i;

	for (i = 0; i < SENINF_PAD_MAX; i++) {
		fmt = v4l2_subdev_state_get_format(sd_state, i);
		fmt->width = 4096;
		fmt->height = 3072;
		fmt->code = (i == SENINF_PAD_SRC_PDAF) ? MEDIA_BUS_FMT_FIXED
						       : MEDIA_BUS_FMT_SRGGB10_1X10;
		fmt->field = V4L2_FIELD_NONE;
		fmt->colorspace = V4L2_COLORSPACE_RAW;
	}
	return 0;
}

static int seninf_set_fmt(struct v4l2_subdev *sd, struct v4l2_subdev_state *sd_state,
			  struct v4l2_subdev_format *fmt)
{
	struct v4l2_mbus_framefmt *dst;

	if (fmt->pad >= SENINF_PAD_MAX)
		return -EINVAL;
	dst = v4l2_subdev_state_get_format(sd_state, fmt->pad);
	*dst = fmt->format;
	if (fmt->pad == SENINF_PAD_SINK) {
		struct v4l2_mbus_framefmt *raw_src =
			v4l2_subdev_state_get_format(sd_state, SENINF_PAD_SRC_RAW);
		struct v4l2_mbus_framefmt *cama_src =
			v4l2_subdev_state_get_format(sd_state, SENINF_PAD_SRC_CAM_A);

		*raw_src = fmt->format;
		*cama_src = fmt->format;
	}
	return 0;
}

static int seninf_async_bound(struct v4l2_async_notifier *notifier,
			      struct v4l2_subdev *sd, struct v4l2_async_connection *asc)
{
	struct mtk_seninf_isp6s *seninf = container_of(notifier, struct mtk_seninf_isp6s, notifier);
	unsigned long flags;
	int src_pad;
	int ret;

	src_pad = media_entity_get_fwnode_pad(&sd->entity, sd->fwnode, MEDIA_PAD_FL_SOURCE);
	if (src_pad < 0)
		src_pad = 0;

	ret = media_create_pad_link(&sd->entity, src_pad,
				    &seninf->sd.entity, SENINF_PAD_SINK,
				    MEDIA_LNK_FL_ENABLED | MEDIA_LNK_FL_IMMUTABLE);
	if (ret)
		return ret;

	mutex_lock(&seninf->lock);
	seninf->src_sd = sd;
	mutex_unlock(&seninf->lock);

	spin_lock_irqsave(&seninf->sync_lock, flags);
	seninf->src_sync_sd = sd;
	spin_unlock_irqrestore(&seninf->sync_lock, flags);

	return 0;
}

static void seninf_async_unbind(struct v4l2_async_notifier *notifier,
				struct v4l2_subdev *sd, struct v4l2_async_connection *asc)
{
	struct mtk_seninf_isp6s *seninf = container_of(notifier, struct mtk_seninf_isp6s, notifier);
	unsigned long flags;

	spin_lock_irqsave(&seninf->sync_lock, flags);
	if (seninf->src_sync_sd == sd)
		seninf->src_sync_sd = NULL;
	spin_unlock_irqrestore(&seninf->sync_lock, flags);

	mutex_lock(&seninf->lock);
	if (seninf->src_sd == sd)
		seninf->src_sd = NULL;
	mutex_unlock(&seninf->lock);
}

static const struct v4l2_async_notifier_operations seninf_async_ops = {
	.bound = seninf_async_bound,
	.unbind = seninf_async_unbind,
};

static ssize_t crc_ecc_err_show(struct device *dev, struct device_attribute *attr, char *buf)
{
	struct mtk_seninf_isp6s *seninf = dev_get_drvdata(dev);
	u32 err_val = 0;

	mutex_lock(&seninf->lock);
	if (seninf->stream_count > 0 && pm_runtime_get_if_in_use(dev) > 0) {
		err_val = readl(seninf_port_base(seninf) + SENINF_CRC_ECC_ERR);
		pm_runtime_put(dev);
	}
	mutex_unlock(&seninf->lock);
	return sysfs_emit(buf, "0x%08x\n", err_val);
}
static DEVICE_ATTR_RO(crc_ecc_err);

static ssize_t pkt_cnt_show(struct device *dev, struct device_attribute *attr, char *buf)
{
	struct mtk_seninf_isp6s *seninf = dev_get_drvdata(dev);
	u32 pkt_val = 0;

	mutex_lock(&seninf->lock);
	if (seninf->stream_count > 0 && pm_runtime_get_if_in_use(dev) > 0) {
		pkt_val = readl(seninf_port_base(seninf) + SENINF_CSI2_PACKET_CNT);
		pm_runtime_put(dev);
	}
	mutex_unlock(&seninf->lock);
	return sysfs_emit(buf, "0x%08x\n", pkt_val);
}
static DEVICE_ATTR_RO(pkt_cnt);

static ssize_t mux_status_show(struct device *dev, struct device_attribute *attr, char *buf)
{
	struct mtk_seninf_isp6s *seninf = dev_get_drvdata(dev);
	u32 ctrl0 = 0;
	u32 chk_cama = 0;
	u32 chk_raw = 0;
	u32 chk_pdaf = 0;
	u32 mux_sz = 0;

	mutex_lock(&seninf->lock);
	if (seninf->stream_count > 0 && pm_runtime_get_if_in_use(dev) > 0) {
		ctrl0 = readl(seninf->base + SENINF_CAM_MUX_CTRL_0);
		chk_cama = readl(seninf->base + SENINF_CAM_MUX0_CHK_RES +
				 seninf->cama_mux_id * 0x10U);
		chk_raw = readl(seninf->base + SENINF_CAM_MUX0_CHK_RES +
				seninf->raw_mux_id * 0x10U);
		chk_pdaf = readl(seninf->base + SENINF_CAM_MUX0_CHK_RES +
				 seninf->pdaf_mux_id * 0x10U);
		mux_sz = readl(seninf->base + SENINF_REG_MUX_SIZE);
		pm_runtime_put(dev);
	}
	mutex_unlock(&seninf->lock);
	return sysfs_emit(buf, "ctrl0=0x%08x cama=0x%08x raw=0x%08x pdaf=0x%08x size=0x%08x\n",
			  ctrl0, chk_cama, chk_raw, chk_pdaf, mux_sz);
}
static DEVICE_ATTR_RO(mux_status);

static struct attribute *seninf_attrs[] = {
	&dev_attr_crc_ecc_err.attr,
	&dev_attr_pkt_cnt.attr,
	&dev_attr_mux_status.attr,
	NULL,
};

static const struct attribute_group seninf_attr_group = {
	.attrs = seninf_attrs,
};

static const struct v4l2_subdev_core_ops seninf_core_ops = {
	.command = seninf_command,
};

static const struct v4l2_subdev_video_ops seninf_video_ops = {
	.s_stream = seninf_s_stream,
};

static const struct v4l2_subdev_pad_ops seninf_pad_ops = {
	.get_fmt = v4l2_subdev_get_fmt,
	.set_fmt = seninf_set_fmt,
};

static const struct v4l2_subdev_ops seninf_subdev_ops = {
	.core = &seninf_core_ops,
	.video = &seninf_video_ops,
	.pad = &seninf_pad_ops,
};

static const struct v4l2_subdev_internal_ops seninf_internal_ops = {
	.init_state = seninf_init_state,
};

static int seninf_register_notifier(struct mtk_seninf_isp6s *seninf)
{
	struct fwnode_handle *ep;
	struct v4l2_async_connection *asc;
	int ret;

	v4l2_async_subdev_nf_init(&seninf->notifier, &seninf->sd);
	ep = fwnode_graph_get_endpoint_by_id(dev_fwnode(seninf->dev), SENINF_PAD_SINK, 0, 0);
	if (ep) {
		asc = v4l2_async_nf_add_fwnode_remote(&seninf->notifier, ep,
						      struct v4l2_async_connection);
		fwnode_handle_put(ep);
		if (IS_ERR(asc)) {
			v4l2_async_nf_cleanup(&seninf->notifier);
			return PTR_ERR(asc);
		}
	}
	seninf->notifier.ops = &seninf_async_ops;
	ret = v4l2_async_nf_register(&seninf->notifier);
	if (ret)
		v4l2_async_nf_cleanup(&seninf->notifier);
	return ret;
}

static int mtk_seninf_isp6s_probe(struct platform_device *pdev)
{
	struct mtk_seninf_isp6s *seninf;
	int ret;

	seninf = devm_kzalloc(&pdev->dev, sizeof(*seninf), GFP_KERNEL);
	if (!seninf)
		return -ENOMEM;

	seninf->dev = &pdev->dev;
	seninf->csi_port = SENINF_CSI_PORT_DEFAULT;
	seninf->src_port = SENINF_SRC_PORT_DEFAULT;
	seninf->cama_mux_id = SENINF_MUX_CAMA_DEFAULT;
	seninf->raw_mux_id = SENINF_MUX_CAMSV2_DEFAULT;
	seninf->pdaf_mux_id = SENINF_MUX_CAMSV3_DEFAULT;
	of_property_read_u32(pdev->dev.of_node, "mediatek,csi-port", &seninf->csi_port);
	of_property_read_u32(pdev->dev.of_node, "mediatek,seninf-port", &seninf->src_port);
	of_property_read_u32(pdev->dev.of_node, "mediatek,cama-mux-id", &seninf->cama_mux_id);
	of_property_read_u32(pdev->dev.of_node, "mediatek,raw-mux-id", &seninf->raw_mux_id);
	of_property_read_u32(pdev->dev.of_node, "mediatek,pdaf-mux-id", &seninf->pdaf_mux_id);
	if (seninf->csi_port > SENINF_ANA_MAX_PORT ||
	    seninf->src_port >= SENINF_MAX_SRC_PORT ||
	    seninf->cama_mux_id >= SENINF_MAX_CAM_MUX ||
	    seninf->raw_mux_id >= SENINF_MAX_CAM_MUX ||
	    seninf->pdaf_mux_id >= SENINF_MAX_CAM_MUX)
		return -EINVAL;

	mutex_init(&seninf->lock);
	spin_lock_init(&seninf->sync_lock);
	platform_set_drvdata(pdev, seninf);

	seninf->base = devm_platform_ioremap_resource(pdev, 0);
	if (IS_ERR(seninf->base))
		return PTR_ERR(seninf->base);

	seninf->ana_base = NULL;
	if (platform_get_resource(pdev, IORESOURCE_MEM, 1)) {
		seninf->ana_base = devm_platform_ioremap_resource(pdev, 1);
		if (IS_ERR(seninf->ana_base))
			return PTR_ERR(seninf->ana_base);
	}

	seninf->num_clks = devm_clk_bulk_get_all(&pdev->dev, &seninf->clks);
	if (seninf->num_clks < 0)
		return seninf->num_clks;

	seninf->vcore_reg = devm_regulator_get_optional(&pdev->dev, "dvfsrc-vcore");
	if (IS_ERR(seninf->vcore_reg)) {
		ret = PTR_ERR(seninf->vcore_reg);
		if (ret == -EPROBE_DEFER)
			return ret;
		seninf->vcore_reg = NULL;
	}

	if (dev_pm_opp_of_add_table(&pdev->dev) == 0)
		seninf->opp_enabled = true;

	v4l2_subdev_init(&seninf->sd, &seninf_subdev_ops);
	seninf->sd.dev = &pdev->dev;
	seninf->sd.internal_ops = &seninf_internal_ops;
	seninf->sd.flags |= V4L2_SUBDEV_FL_HAS_DEVNODE;
	seninf->sd.entity.function = MEDIA_ENT_F_VID_IF_BRIDGE;
	strscpy(seninf->sd.name, "mtk-seninf-isp6s", sizeof(seninf->sd.name));

	seninf->pads[SENINF_PAD_SINK].flags = MEDIA_PAD_FL_SINK;
	seninf->pads[SENINF_PAD_SRC_RAW].flags = MEDIA_PAD_FL_SOURCE;
	seninf->pads[SENINF_PAD_SRC_PDAF].flags = MEDIA_PAD_FL_SOURCE;
	seninf->pads[SENINF_PAD_SRC_CAM_A].flags = MEDIA_PAD_FL_SOURCE;

	ret = media_entity_pads_init(&seninf->sd.entity, SENINF_PAD_MAX, seninf->pads);
	if (ret)
		goto err_opp;

	ret = v4l2_subdev_init_finalize(&seninf->sd);
	if (ret)
		goto err_entity;

	ret = seninf_register_notifier(seninf);
	if (ret)
		goto err_subdev;

	pm_runtime_enable(&pdev->dev);

	ret = sysfs_create_group(&pdev->dev.kobj, &seninf_attr_group);
	if (ret)
		goto err_pm;

	ret = v4l2_async_register_subdev(&seninf->sd);
	if (ret)
		goto err_sysfs;

	return 0;

err_sysfs:
	sysfs_remove_group(&pdev->dev.kobj, &seninf_attr_group);
err_pm:
	pm_runtime_disable(&pdev->dev);
	v4l2_async_nf_unregister(&seninf->notifier);
	v4l2_async_nf_cleanup(&seninf->notifier);
err_subdev:
	v4l2_subdev_cleanup(&seninf->sd);
err_entity:
	media_entity_cleanup(&seninf->sd.entity);
err_opp:
	if (seninf->opp_enabled)
		dev_pm_opp_of_remove_table(&pdev->dev);
	return ret;
}

static void mtk_seninf_isp6s_remove(struct platform_device *pdev)
{
	struct mtk_seninf_isp6s *seninf = platform_get_drvdata(pdev);

	v4l2_async_unregister_subdev(&seninf->sd);
	sysfs_remove_group(&pdev->dev.kobj, &seninf_attr_group);
	pm_runtime_disable(&pdev->dev);
	v4l2_async_nf_unregister(&seninf->notifier);
	v4l2_async_nf_cleanup(&seninf->notifier);
	v4l2_subdev_cleanup(&seninf->sd);
	media_entity_cleanup(&seninf->sd.entity);
	if (seninf->opp_enabled)
		dev_pm_opp_of_remove_table(&pdev->dev);
}

static int mtk_seninf_isp6s_suspend(struct device *dev)
{
	struct mtk_seninf_isp6s *seninf = dev_get_drvdata(dev);
	int ret = 0;

	mutex_lock(&seninf->lock);
	if (seninf->stream_count > 0)
		ret = -EBUSY;
	mutex_unlock(&seninf->lock);
	return ret;
}

static const struct dev_pm_ops mtk_seninf_isp6s_pm_ops = {
	SET_SYSTEM_SLEEP_PM_OPS(mtk_seninf_isp6s_suspend, NULL)
};

static const struct of_device_id mtk_seninf_isp6s_of_match[] = {
	{ .compatible = "mediatek,mt6789-seninf-isp6s-v4l2" },
	{ }
};
MODULE_DEVICE_TABLE(of, mtk_seninf_isp6s_of_match);

static struct platform_driver mtk_seninf_isp6s_driver = {
	.driver = {
		.name = "mtk-seninf-isp6s",
		.of_match_table = mtk_seninf_isp6s_of_match,
		.pm = &mtk_seninf_isp6s_pm_ops,
	},
	.probe = mtk_seninf_isp6s_probe,
	.remove = mtk_seninf_isp6s_remove,
};
module_platform_driver(mtk_seninf_isp6s_driver);

MODULE_DESCRIPTION("MediaTek MT6789 ISP6s SENINF V4L2 CSI-2 receiver subdevice");
MODULE_LICENSE("GPL");
