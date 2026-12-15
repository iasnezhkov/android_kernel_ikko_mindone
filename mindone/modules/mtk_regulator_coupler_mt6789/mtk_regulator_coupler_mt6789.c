// SPDX-License-Identifier: GPL-2.0-only
/*
 * Copyright (C) 2022 Collabora, Ltd.
 * Copyright 2026 The LineageOS Project
 */

#define pr_fmt(fmt) KBUILD_MODNAME ": " fmt

#include <linux/init.h>
#include <linux/kernel.h>
#include <linux/minmax.h>
#include <linux/module.h>
#include <linux/of.h>
#include <linux/regulator/coupler.h>
#include <linux/regulator/driver.h>
#include <linux/regulator/machine.h>
#include <linux/suspend.h>

#define MT6789_VSRAM_FLOOR_UV	750000
#define MT6789_MAX_SPREAD_UV	200000
#define MT6789_MIN_SPREAD_UV	0
#define MT6789_COUPLE_MAX_STEPS	16

#define to_mediatek_coupler(x) \
	container_of(x, struct mediatek_regulator_coupler, coupler)

struct mediatek_regulator_coupler {
	struct regulator_coupler coupler;
	struct regulator_dev *vgpu_rdev;
	struct regulator_dev *vsram_rdev;
};

static int mt6789_spread(const struct regulator_dev *rdev)
{
	int spread = rdev->constraints->max_spread[0];

	if (spread <= 0 || spread > MT6789_MAX_SPREAD_UV)
		spread = MT6789_MAX_SPREAD_UV;

	return spread;
}

static int mt6789_vsram_target(int vgpu_uV, int vsram_min_uV, int vsram_max_uV,
			       int max_spread_uV)
{
	int lo, hi;

	if (vsram_max_uV < vgpu_uV)
		return -EINVAL;

	lo = max3(vsram_min_uV, vgpu_uV, MT6789_VSRAM_FLOOR_UV);
	hi = min(vsram_max_uV, vgpu_uV + max_spread_uV);

	if (hi < vgpu_uV)
		return -EINVAL;

	return min(lo, hi);
}

static int mt6789_set_vsram(struct mediatek_regulator_coupler *mrc,
			    int target_uV, int vgpu_uV, int max_spread_uV,
			    suspend_state_t state)
{
	int ceiling = min(mrc->vsram_rdev->constraints->max_uV,
			  vgpu_uV + max_spread_uV);

	return regulator_set_voltage_rdev(mrc->vsram_rdev, target_uV,
					  max(target_uV, ceiling), state);
}

static int mt6789_couple_step(struct mediatek_regulator_coupler *mrc,
			      struct regulator_dev *rdev, int vgpu_target_uV,
			      suspend_state_t state)
{
	int vsram_min_uV = mrc->vsram_rdev->constraints->min_uV;
	int vsram_max_uV = mrc->vsram_rdev->constraints->max_uV;
	int vgpu_max_uV = rdev->constraints->max_uV;
	int max_spread_uV = mt6789_spread(rdev);
	int final_vsram;
	int steps = 0;
	int vgpu, vsram, ret;
	int settled;

	ret = regulator_get_voltage_rdev(rdev);
	if (ret < 0)
		return ret;
	vgpu = ret;

	ret = regulator_get_voltage_rdev(mrc->vsram_rdev);
	if (ret < 0)
		return ret;
	vsram = ret;

	final_vsram = mt6789_vsram_target(vgpu_target_uV, vsram_min_uV,
					  vsram_max_uV, max_spread_uV);
	if (final_vsram < 0)
		return -EINVAL;

	while (vgpu != vgpu_target_uV) {
		int next_vgpu, next_vsram, vgpu_ceiling;

		if (++steps > MT6789_COUPLE_MAX_STEPS)
			return -ETIMEDOUT;

		if (vgpu_target_uV > vgpu) {
			next_vsram = min(final_vsram, vgpu + max_spread_uV);
			if (next_vsram > vsram) {
				ret = mt6789_set_vsram(mrc, next_vsram, vgpu,
						       max_spread_uV, state);
				if (ret)
					return ret;
				ret = regulator_get_voltage_rdev(mrc->vsram_rdev);
				if (ret < 0)
					return ret;
				vsram = ret;
			}
			next_vgpu = min(vgpu_target_uV, vsram);
			vgpu_ceiling = min(vgpu_max_uV, vsram);
		} else {
			next_vsram = min(max(final_vsram, vgpu), vsram_max_uV);
			if (next_vsram < vsram) {
				ret = mt6789_set_vsram(mrc, next_vsram, vgpu,
						       max_spread_uV, state);
				if (ret)
					return ret;
				ret = regulator_get_voltage_rdev(mrc->vsram_rdev);
				if (ret < 0)
					return ret;
				vsram = ret;
			}
			next_vgpu = max(vgpu_target_uV, vsram - max_spread_uV);
			vgpu_ceiling = min(vgpu_max_uV, max(next_vgpu, vgpu));
		}

		if (next_vgpu == vgpu)
			return -ERANGE;

		ret = regulator_set_voltage_rdev(rdev, next_vgpu,
						 max(next_vgpu, vgpu_ceiling),
						 state);
		if (ret)
			return ret;

		settled = vgpu;
		ret = regulator_get_voltage_rdev(rdev);
		if (ret < 0)
			return ret;
		vgpu = ret;

		if (vgpu == settled)
			return -ERANGE;
	}

	if (final_vsram != vsram)
		return mt6789_set_vsram(mrc, final_vsram, vgpu, max_spread_uV,
					state);

	return 0;
}

static int mt6789_reconcile_vsram(struct mediatek_regulator_coupler *mrc,
				  suspend_state_t state)
{
	struct regulator_dev *rdev = mrc->vsram_rdev;
	int max_spread_uV, target, vgpu, vsram;

	if (!rdev || !mrc->vgpu_rdev)
		return 0;

	max_spread_uV = mt6789_spread(mrc->vgpu_rdev);

	vgpu = regulator_get_voltage_rdev(mrc->vgpu_rdev);
	if (vgpu < 0)
		return vgpu;

	vsram = regulator_get_voltage_rdev(rdev);
	if (vsram < 0)
		return vsram;

	target = mt6789_vsram_target(vgpu, rdev->constraints->min_uV,
				     rdev->constraints->max_uV, max_spread_uV);
	if (target < 0 || target == vsram)
		return 0;

	return mt6789_set_vsram(mrc, target, vgpu, max_spread_uV, state);
}

static int mediatek_regulator_balance_voltage(struct regulator_coupler *coupler,
					      struct regulator_dev *rdev,
					      suspend_state_t state)
{
	struct mediatek_regulator_coupler *mrc = to_mediatek_coupler(coupler);
	int min_uV = 0;
	int max_uV = INT_MAX;
	int ret;

	if (rdev == mrc->vsram_rdev)
		return mt6789_reconcile_vsram(mrc, state);

	if (rdev != mrc->vgpu_rdev || !mrc->vsram_rdev)
		return -EPERM;

	ret = regulator_check_consumers(rdev, &min_uV, &max_uV, state);
	if (ret < 0)
		return ret;

	if (min_uV == 0) {
		ret = regulator_get_voltage_rdev(rdev);
		if (ret < 0)
			return ret;
		min_uV = ret;
	}

	ret = regulator_check_voltage(rdev, &min_uV, &max_uV);
	if (ret < 0)
		return ret;

	return mt6789_couple_step(mrc, rdev, min_uV, state);
}

static int mediatek_regulator_attach(struct regulator_coupler *coupler,
				     struct regulator_dev *rdev)
{
	struct mediatek_regulator_coupler *mrc = to_mediatek_coupler(coupler);
	const char *rdev_name = rdev_get_name(rdev);

	if (rdev->coupling_desc.n_coupled > 2)
		return 1;

	if (strstr(rdev_name, "sram")) {
		if (mrc->vsram_rdev)
			return -EINVAL;
		mrc->vsram_rdev = rdev;
	} else if (strstr(rdev_name, "vgpu") || strstr(rdev_name, "Vgpu")) {
		if (mrc->vgpu_rdev)
			return -EINVAL;
		mrc->vgpu_rdev = rdev;
	} else {
		return 1;
	}

	if (mrc->vgpu_rdev && mrc->vsram_rdev)
		pr_info("%s and %s attached to mediatek_coupler, max spread %d uV\n",
			rdev_get_name(mrc->vgpu_rdev),
			rdev_get_name(mrc->vsram_rdev),
			mt6789_spread(mrc->vgpu_rdev));

	return 0;
}

static int mediatek_regulator_detach(struct regulator_coupler *coupler,
				     struct regulator_dev *rdev)
{
	struct mediatek_regulator_coupler *mrc = to_mediatek_coupler(coupler);

	if (rdev == mrc->vsram_rdev)
		mrc->vsram_rdev = NULL;
	if (rdev == mrc->vgpu_rdev)
		mrc->vgpu_rdev = NULL;

	return 0;
}

static struct mediatek_regulator_coupler mediatek_coupler = {
	.coupler = {
		.attach_regulator = mediatek_regulator_attach,
		.detach_regulator = mediatek_regulator_detach,
		.balance_voltage = mediatek_regulator_balance_voltage,
	},
};

static int __init mediatek_regulator_coupler_mt6789_init(void)
{
	if (!of_machine_is_compatible("mediatek,MT6789") &&
	    !of_machine_is_compatible("mediatek,mt6789") &&
	    !of_machine_is_compatible("ikko,mindone"))
		return 0;

	return regulator_coupler_register(&mediatek_coupler.coupler);
}
module_init(mediatek_regulator_coupler_mt6789_init);

MODULE_DESCRIPTION("MediaTek MT6789 GPU regulator coupler");
MODULE_LICENSE("GPL");
