// SPDX-License-Identifier: GPL-2.0
// SPDX-FileCopyrightText: 2026 The LineageOS Project
static struct regulation_constraints vgpu_limits = {
	.min_uV = 500000,
	.max_uV = 1293750,
	.max_spread = { MT6789_MAX_SPREAD_UV, 0 },
};

static struct regulation_constraints vsram_limits = {
	.min_uV = 500000,
	.max_uV = 1293750,
	.max_spread = { MT6789_MAX_SPREAD_UV, 0 },
};

static struct regulator_dev vgpu;
static struct regulator_dev vsram;
static struct mediatek_regulator_coupler coupler;

static void fixture(int vgpu_uV, int vsram_uV)
{
	memset(&vgpu, 0, sizeof(vgpu));
	memset(&vsram, 0, sizeof(vsram));
	vgpu.name = "vgpu";
	vgpu.constraints = &vgpu_limits;
	vgpu.coupling_desc.n_coupled = 2;
	vgpu.voltage_uV = vgpu_uV;
	vgpu.step_uV = 6250;
	vsram.name = "vsram_gpu";
	vsram.constraints = &vsram_limits;
	vsram.coupling_desc.n_coupled = 2;
	vsram.voltage_uV = vsram_uV;
	vsram.step_uV = 6250;
	vgpu.use_count = 1;
	vsram.use_count = 1;
	coupler.coupler.balance_voltage = mediatek_regulator_balance_voltage;
	coupler.vgpu_rdev = &vgpu;
	coupler.vsram_rdev = &vsram;
	rail_vgpu = &vgpu;
	rail_vsram = &vsram;
	rail_check();
}

static void settle(int vgpu_target)
{
	int ret = mt6789_couple_step(&coupler, &vgpu, vgpu_target, 0);

	assert(ret == 0);
	assert(vgpu.voltage_uV == vgpu_target);
	assert(vsram.voltage_uV >= vgpu.voltage_uV);
	assert(vsram.voltage_uV - vgpu.voltage_uV <= MT6789_MAX_SPREAD_UV);
	assert(spread_violations == 0 && order_violations == 0);
}

static void check_target(void)
{
	size_t i;

	for (i = 0; i < opp_count; i++) {
		int vgpu_uV = opp_microvolt[i];
		int target = mt6789_vsram_target(vgpu_uV, vsram_limits.min_uV,
						 vsram_limits.max_uV,
						 MT6789_MAX_SPREAD_UV);

		assert(target >= 0);
		assert(target >= vgpu_uV);
		assert(target - vgpu_uV <= MT6789_MAX_SPREAD_UV);
		assert(target >= MT6789_VSRAM_FLOOR_UV);
		assert(target == MT6789_VSRAM_FLOOR_UV);
	}

	for (i = 0; i < opp_count; i++) {
		fixture(opp_microvolt[i],
			opp_microvolt[i] + MT6789_MAX_SPREAD_UV);
		settle(opp_microvolt[i]);
		assert(vsram.voltage_uV == MT6789_VSRAM_FLOOR_UV);
	}

	assert(mt6789_vsram_target(900000, 500000, 1293750,
				   MT6789_MAX_SPREAD_UV) == 900000);
	assert(mt6789_vsram_target(1293750, 500000, 1293750,
				   MT6789_MAX_SPREAD_UV) == 1293750);
	assert(mt6789_vsram_target(500000, 500000, 700000,
				   MT6789_MAX_SPREAD_UV) == 700000);
	assert(mt6789_vsram_target(500000, 500000, 600000,
				   MT6789_MAX_SPREAD_UV) == 600000);
	assert(mt6789_vsram_target(900000, 500000, 800000,
				   MT6789_MAX_SPREAD_UV) < 0);
}

static void check_ascending(void)
{
	size_t i;

	fixture(opp_microvolt[0], MT6789_VSRAM_FLOOR_UV);
	for (i = 0; i < opp_count; i++)
		settle(opp_microvolt[i]);
	assert(vgpu.voltage_uV == opp_microvolt[opp_count - 1]);
}

static void check_descending(void)
{
	size_t i;

	fixture(opp_microvolt[opp_count - 1], MT6789_VSRAM_FLOOR_UV);
	for (i = opp_count; i > 0; i--)
		settle(opp_microvolt[i - 1]);
	assert(vgpu.voltage_uV == opp_microvolt[0]);
}

static void check_jumps(void)
{
	uint32_t seed = 0x6789c0de;
	int round;

	fixture(opp_microvolt[0], MT6789_VSRAM_FLOOR_UV);
	for (round = 0; round < 20000; round++) {
		seed = seed * 1103515245u + 12345u;
		settle(opp_microvolt[(seed >> 16) % opp_count]);
	}
}

static void check_wide_range(void)
{
	const int rails[] = { 500000, 575000, 700000, 750000, 800000, 900000,
			      1000000, 1100000, 1293750 };
	size_t i, j;

	for (i = 0; i < sizeof(rails) / sizeof(rails[0]); i++) {
		for (j = 0; j < sizeof(rails) / sizeof(rails[0]); j++) {
			int start = rails[i];
			int seed_vsram = mt6789_vsram_target(start,
							     vsram_limits.min_uV,
							     vsram_limits.max_uV,
							     MT6789_MAX_SPREAD_UV);

			assert(seed_vsram >= 0);
			fixture(start, seed_vsram);
			settle(rails[j]);
		}
	}
}

static void check_faults(void)
{
	size_t i;
	int ret;

	for (i = 1; i <= 6; i++) {
		fixture(opp_microvolt[0], MT6789_VSRAM_FLOOR_UV);
		vsram.fail_after = (int)i;
		ret = mt6789_couple_step(&coupler, &vgpu, 900000, 0);
		assert(ret == 0 || ret == -EIO);
		assert(spread_violations == 0 && order_violations == 0);

		fixture(900000, 900000);
		vgpu.fail_after = (int)i;
		ret = mt6789_couple_step(&coupler, &vgpu, opp_microvolt[0], 0);
		assert(ret == 0 || ret == -EIO);
		assert(spread_violations == 0 && order_violations == 0);
	}

	fixture(opp_microvolt[0], MT6789_VSRAM_FLOOR_UV);
	vsram_limits.max_uV = 600000;
	ret = mt6789_couple_step(&coupler, &vgpu, 900000, 0);
	vsram_limits.max_uV = 1293750;
	assert(ret == -EINVAL);
	assert(spread_violations == 0 && order_violations == 0);
}

static void check_spread_clamp(void)
{
	struct regulation_constraints wide = {
		.min_uV = 500000,
		.max_uV = 1293750,
		.max_spread = { 400000, 0 },
	};

	fixture(opp_microvolt[0], MT6789_VSRAM_FLOOR_UV);
	vgpu.constraints = &wide;
	assert(mt6789_spread(&vgpu) == MT6789_MAX_SPREAD_UV);
	settle(900000);
	vgpu.constraints = &vgpu_limits;

	fixture(opp_microvolt[0], MT6789_VSRAM_FLOOR_UV);
	assert(mt6789_spread(&vgpu) == MT6789_MAX_SPREAD_UV);
}

static void check_balance(void)
{
	size_t i;
	int ret;

	for (i = 0; i < opp_count; i++) {
		fixture(opp_microvolt[i],
			opp_microvolt[i] + MT6789_MAX_SPREAD_UV);
		vgpu.request_uV = 0;
		ret = mediatek_regulator_balance_voltage(&coupler.coupler, &vgpu, 0);
		assert(ret == 0);
		assert(vgpu.voltage_uV == opp_microvolt[i]);
		assert(vsram.voltage_uV == MT6789_VSRAM_FLOOR_UV);
		assert(spread_violations == 0 && order_violations == 0);
	}

	for (i = 0; i < opp_count; i++) {
		fixture(opp_microvolt[i], MT6789_VSRAM_FLOOR_UV);
		vgpu.request_uV = opp_microvolt[opp_count - 1 - i];
		ret = mediatek_regulator_balance_voltage(&coupler.coupler, &vgpu, 0);
		assert(ret == 0);
		assert(vgpu.voltage_uV == opp_microvolt[opp_count - 1 - i]);
		assert(vsram.voltage_uV == MT6789_VSRAM_FLOOR_UV);
		assert(spread_violations == 0 && order_violations == 0);
	}

	fixture(900000, 1100000);
	vgpu.request_uV = 0;
	ret = mediatek_regulator_balance_voltage(&coupler.coupler, &vgpu, 0);
	assert(ret == 0);
	assert(vgpu.voltage_uV == 900000);
	assert(vsram.voltage_uV == 900000);
	assert(spread_violations == 0 && order_violations == 0);
}

static void check_vsram_entry(void)
{
	size_t i;
	int ret;

	for (i = 0; i < opp_count; i++) {
		fixture(opp_microvolt[i], MT6789_VSRAM_FLOOR_UV);
		vsram.use_count = 0;
		ret = mediatek_regulator_balance_voltage(&coupler.coupler, &vsram, 0);
		assert(ret == 0);
		assert(vsram.voltage_uV >= vgpu.voltage_uV);
		assert(vsram.voltage_uV == MT6789_VSRAM_FLOOR_UV);
		assert(spread_violations == 0 && order_violations == 0);
	}

	fixture(900000, 1100000);
	vsram.use_count = 0;
	ret = mediatek_regulator_balance_voltage(&coupler.coupler, &vsram, 0);
	assert(ret == 0);
	assert(vsram.voltage_uV == 900000);
	assert(spread_violations == 0 && order_violations == 0);

	fixture(900000, 900000);
	vsram.use_count = 0;
	coupler.vgpu_rdev = NULL;
	ret = mediatek_regulator_balance_voltage(&coupler.coupler, &vsram, 0);
	coupler.vgpu_rdev = &vgpu;
	assert(ret == 0);
	assert(vsram.voltage_uV == 900000);
	assert(spread_violations == 0 && order_violations == 0);

	fixture(900000, 900000);
	coupler.vsram_rdev = NULL;
	ret = mediatek_regulator_balance_voltage(&coupler.coupler, &vgpu, 0);
	coupler.vsram_rdev = &vsram;
	assert(ret == -EPERM);
	assert(vgpu.voltage_uV == 900000 && vsram.voltage_uV == 900000);
	assert(spread_violations == 0 && order_violations == 0);
}

static void check_drift(void)
{
	const int drift[] = { 500000, 575000, 700000, 750000, 800000, 900000,
			      1000000, 1100000, 1293750 };
	size_t i, j;

	for (i = 0; i < opp_count; i++) {
		for (j = 0; j < sizeof(drift) / sizeof(drift[0]); j++) {
			int settled;

			if (drift[j] < opp_microvolt[i] ||
			    drift[j] > opp_microvolt[i] + MT6789_MAX_SPREAD_UV)
				continue;
			fixture(opp_microvolt[i], drift[j]);
			settle(opp_microvolt[i]);
			settled = mt6789_vsram_target(opp_microvolt[i],
						      vsram_limits.min_uV,
						      vsram_limits.max_uV,
						      MT6789_MAX_SPREAD_UV);
			assert(vsram.voltage_uV == settled);
		}
	}
}

static void check_quantization(void)
{
	const int offsets[] = { 1, 3125, 6249 };
	size_t i, j;
	int ret;

	for (i = 0; i < opp_count; i++) {
		for (j = 0; j < sizeof(offsets) / sizeof(offsets[0]); j++) {
			int target = opp_microvolt[i] + offsets[j];

			fixture(opp_microvolt[0], MT6789_VSRAM_FLOOR_UV);
			ret = mt6789_couple_step(&coupler, &vgpu, target, 0);
			assert(ret == 0 || ret == -ERANGE);
			assert(ret != 0 || vgpu.voltage_uV == target);
			assert(vsram.voltage_uV >= vgpu.voltage_uV);
			assert(vsram.voltage_uV - vgpu.voltage_uV <=
			       MT6789_MAX_SPREAD_UV);
			assert(vgpu.voltage_uV % 6250 == 0);
			assert(spread_violations == 0 && order_violations == 0);

			fixture(opp_microvolt[opp_count - 1], 900000);
			ret = mt6789_couple_step(&coupler, &vgpu, target, 0);
			assert(ret == 0 || ret == -ERANGE);
			assert(ret != 0 || vgpu.voltage_uV == target);
			assert(vsram.voltage_uV >= vgpu.voltage_uV);
			assert(vsram.voltage_uV - vgpu.voltage_uV <=
			       MT6789_MAX_SPREAD_UV);
			assert(vgpu.voltage_uV % 6250 == 0);
			assert(spread_violations == 0 && order_violations == 0);
		}
	}
}

int main(int argc, char **argv)
{
	assert(argc == 2);
	assert(opp_count == 38);
	if (strcmp(argv[1], "target") == 0)
		check_target();
	else if (strcmp(argv[1], "ascending") == 0)
		check_ascending();
	else if (strcmp(argv[1], "descending") == 0)
		check_descending();
	else if (strcmp(argv[1], "jumps") == 0)
		check_jumps();
	else if (strcmp(argv[1], "wide-range") == 0)
		check_wide_range();
	else if (strcmp(argv[1], "faults") == 0)
		check_faults();
	else if (strcmp(argv[1], "spread-clamp") == 0)
		check_spread_clamp();
	else if (strcmp(argv[1], "balance") == 0)
		check_balance();
	else if (strcmp(argv[1], "vsram-entry") == 0)
		check_vsram_entry();
	else if (strcmp(argv[1], "drift") == 0)
		check_drift();
	else if (strcmp(argv[1], "quantization") == 0)
		check_quantization();
	else
		abort();
	printf("PASS %s (%d transitions, worst spread %d uV)\n", argv[1],
	       transitions, worst_spread);
	return 0;
}
