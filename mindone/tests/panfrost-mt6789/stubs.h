/* SPDX-License-Identifier: GPL-2.0 */
/* SPDX-FileCopyrightText: 2026 The LineageOS Project */
#include <assert.h>
#include <errno.h>
#include <stdbool.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <stddef.h>
#include <string.h>

#define INT_MAX 2147483647

#define min(a, b) ((a) < (b) ? (a) : (b))
#define max(a, b) ((a) > (b) ? (a) : (b))
#define max3(a, b, c) max(max((a), (b)), (c))

typedef int suspend_state_t;

#define container_of(ptr, type, member) \
	((type *)((char *)(ptr) - offsetof(type, member)))

#define to_mediatek_coupler(x) \
	container_of(x, struct mediatek_regulator_coupler, coupler)

#define pr_info(...) ((void)0)

struct regulator_dev;

struct regulator_coupler {
	int (*attach_regulator)(struct regulator_coupler *coupler,
				struct regulator_dev *rdev);
	int (*detach_regulator)(struct regulator_coupler *coupler,
				struct regulator_dev *rdev);
	int (*balance_voltage)(struct regulator_coupler *coupler,
			       struct regulator_dev *rdev,
			       suspend_state_t state);
};

struct regulation_constraints {
	int min_uV;
	int max_uV;
	int max_spread[2];
};

struct coupling_desc {
	int n_coupled;
};

struct regulator_dev {
	const char *name;
	struct regulation_constraints *constraints;
	struct coupling_desc coupling_desc;
	int use_count;
	int voltage_uV;
	int request_uV;
	int step_uV;
	int fail_after;
	int writes;
};

struct mediatek_regulator_coupler {
	struct regulator_coupler coupler;
	struct regulator_dev *vgpu_rdev;
	struct regulator_dev *vsram_rdev;
};

static struct regulator_dev *rail_vgpu;
static struct regulator_dev *rail_vsram;
static int spread_violations;
static int order_violations;
static int transitions;
static int worst_spread;

static void rail_check(void)
{
	int delta;

	if (!rail_vgpu || !rail_vsram)
		return;

	delta = rail_vsram->voltage_uV - rail_vgpu->voltage_uV;
	if (delta < 0)
		order_violations++;
	if (delta > MT6789_MAX_SPREAD_UV)
		spread_violations++;
	if (delta > worst_spread)
		worst_spread = delta;
}

static int regulator_get_voltage_rdev(struct regulator_dev *rdev)
{
	return rdev->voltage_uV;
}

static int regulator_set_voltage_rdev(struct regulator_dev *rdev, int min_uV,
				      int max_uV, suspend_state_t state)
{
	int target = min_uV;

	assert(min_uV <= max_uV);
	if (rdev->fail_after > 0 && ++rdev->writes >= rdev->fail_after)
		return -EIO;
	if (min_uV < rdev->constraints->min_uV ||
	    min_uV > rdev->constraints->max_uV)
		return -EINVAL;
	if (rdev->step_uV > 1) {
		int rounded = ((min_uV + rdev->step_uV - 1) / rdev->step_uV) *
			rdev->step_uV;

		target = rounded <= max_uV ? rounded : min_uV;
	}
	rdev->voltage_uV = target;
	transitions++;
	rail_check();
	return 0;
}

static int regulator_do_balance_voltage(struct regulator_dev *rdev,
					suspend_state_t state, bool skip)
{
	rdev->voltage_uV = rdev->constraints->min_uV;
	transitions++;
	rail_check();
	return 0;
}

static int regulator_check_consumers(struct regulator_dev *rdev, int *min_uV,
				     int *max_uV, suspend_state_t state)
{
	*min_uV = rdev->request_uV;
	return 0;
}

static int regulator_check_voltage(struct regulator_dev *rdev, int *min_uV,
				   int *max_uV)
{
	if (*min_uV < rdev->constraints->min_uV)
		*min_uV = rdev->constraints->min_uV;
	if (*max_uV > rdev->constraints->max_uV)
		*max_uV = rdev->constraints->max_uV;
	return *min_uV > *max_uV ? -EINVAL : 0;
}

static const char *rdev_get_name(const struct regulator_dev *rdev)
{
	return rdev->name;
}
