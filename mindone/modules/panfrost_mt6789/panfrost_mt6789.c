// SPDX-License-Identifier: GPL-2.0
/*
 * Copyright 2026 The LineageOS Project
 */

#include <linux/mfd/syscon.h>
#include <linux/of.h>
#include <linux/regmap.h>
#include <linux/regulator/consumer.h>

#include "panfrost_device.h"
#include "panfrost_mt6789.h"

int panfrost_mt6789_init(struct panfrost_device *pfdev)
{
	struct regmap *regmap;

	if (pfdev->mfg_top_config)
		return 0;

	regmap = syscon_regmap_lookup_by_phandle(pfdev->dev->of_node,
						 MFG_TOP_CONFIG_PHANDLE);
	if (IS_ERR(regmap)) {
		dev_warn(pfdev->dev, "no %s syscon (%ld), external CG left as-is\n",
			 MFG_TOP_CONFIG_PHANDLE, PTR_ERR(regmap));
		return 0;
	}

	pfdev->mfg_top_config = regmap;

	return 0;
}

static int panfrost_mt6789_rails_verify(struct panfrost_device *pfdev)
{
	int vsram_uV, vgpu_uV;

	vsram_uV = regulator_get_voltage(pfdev->vsram_reg);
	if (vsram_uV < 0) {
		dev_err(pfdev->dev, "failed to read the sram voltage: %d\n",
			vsram_uV);
		return vsram_uV;
	}

	vgpu_uV = regulator_get_voltage(pfdev->vgpu_reg);
	if (vgpu_uV < 0) {
		dev_err(pfdev->dev, "failed to read the mali voltage: %d\n",
			vgpu_uV);
		return vgpu_uV;
	}

	if (vsram_uV < MT6789_VSRAM_FLOOR_UV || vsram_uV < vgpu_uV ||
	    vsram_uV - vgpu_uV > MT6789_MAX_SPREAD_UV) {
		dev_err(pfdev->dev,
			"unsafe rails: sram %d uV, mali %d uV, floor %d uV, max spread %d uV\n",
			vsram_uV, vgpu_uV, MT6789_VSRAM_FLOOR_UV,
			MT6789_MAX_SPREAD_UV);
		return -EINVAL;
	}

	return 0;
}

int panfrost_mt6789_rails_init(struct panfrost_device *pfdev)
{
	struct regulator *vsram, *vgpu;
	int ret;

	vsram = devm_regulator_get(pfdev->dev, "sram");
	if (IS_ERR(vsram)) {
		ret = PTR_ERR(vsram);
		if (ret != -EPROBE_DEFER)
			dev_err(pfdev->dev,
				"failed to get the sram supply: %d\n", ret);
		return ret;
	}

	vgpu = devm_regulator_get(pfdev->dev, "mali");
	if (IS_ERR(vgpu)) {
		ret = PTR_ERR(vgpu);
		if (ret != -EPROBE_DEFER)
			dev_err(pfdev->dev,
				"failed to get the mali supply: %d\n", ret);
		return ret;
	}

	pfdev->vsram_reg = vsram;
	pfdev->vgpu_reg = vgpu;

	return 0;
}

int panfrost_mt6789_rails_enable(struct panfrost_device *pfdev)
{
	int ret;

	if (!pfdev->vsram_reg || !pfdev->vgpu_reg || pfdev->rails_enabled)
		return 0;

	ret = panfrost_mt6789_rails_verify(pfdev);
	if (ret)
		return ret;

	ret = regulator_enable(pfdev->vsram_reg);
	if (ret) {
		dev_err(pfdev->dev, "failed to enable the sram supply: %d\n",
			ret);
		return ret;
	}

	ret = regulator_enable(pfdev->vgpu_reg);
	if (ret) {
		dev_err(pfdev->dev, "failed to enable the mali supply: %d\n",
			ret);
		regulator_disable(pfdev->vsram_reg);
		return ret;
	}

	pfdev->rails_enabled = true;

	return 0;
}

void panfrost_mt6789_rails_disable(struct panfrost_device *pfdev)
{
	if (!pfdev->rails_enabled)
		return;

	pfdev->rails_enabled = false;
	regulator_disable(pfdev->vgpu_reg);
	regulator_disable(pfdev->vsram_reg);
}

void panfrost_mt6789_quirk(struct panfrost_device *pfdev)
{
	struct regmap *regmap = pfdev->mfg_top_config;
	int ret = 0;

	if (!regmap)
		return;

	ret |= regmap_update_bits(regmap, MFG_CG_CON, MFG_CG_CON_EXT_MASK,
				  MFG_CG_CON_EXT_MASK);
	ret |= regmap_update_bits(regmap, MFG_GLOBAL_CON,
				  MFG_GLOBAL_CON_DIS_MASK, 0);
	ret |= regmap_update_bits(regmap, MFG_ASYNC_CON_3,
				  MFG_ASYNC_CON_3_CG_FAXI,
				  MFG_ASYNC_CON_3_CG_FAXI);
	ret |= regmap_update_bits(regmap, MFG_GLOBAL_CON,
				  MFG_GLOBAL_CON_PWR_CG_FREE |
				  MFG_GLOBAL_CON_SODI_MASK,
				  MFG_GLOBAL_CON_PWR_CG_FREE);
	ret |= regmap_update_bits(regmap, MFG_CG_CLR, MFG_CG_CLR_EN,
				  MFG_CG_CLR_EN);
	ret |= regmap_update_bits(regmap, MFG_QCHANNEL_CON,
				  MFG_QCHANNEL_CON_EN, MFG_QCHANNEL_CON_EN);
	ret |= regmap_write(regmap, MFG_TIMESTAMP_CON, MFG_TIMESTAMP_CON_EN);

	if (ret)
		dev_warn_once(pfdev->dev, "external CG programming failed\n");
}
