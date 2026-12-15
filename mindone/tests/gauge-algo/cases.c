// SPDX-License-Identifier: GPL-2.0
// SPDX-FileCopyrightText: 2026 The LineageOS Project
static struct mtk_battery fixture(void)
{
	memset(gauge_values, 0, sizeof(gauge_values));
	memset(gauge_errors, 0, sizeof(gauge_errors));
	memset(gauge_reads, 0, sizeof(gauge_reads));
	memset(battery_values, 0, sizeof(battery_values));
	reset_calls = 0;
	reset_error = 0;
	read_error = 0;
	charger_present = false;
	clock_now = 0;
	shutdown_seconds = 0;
	return (struct mtk_battery){
		.algo_lock = { .held = true },
		.model_capacity_mah = 2000,
		.algo = { .quse_tb1 = 20000, .qmax_t_0ma_tb1 = 20000, .aging_factor = 10000 },
		.fg_cust_data = { .shutdown_system_iboot = 5000, .discharge_tracking_time = 40, .charge_tracking_time = 60, .sleep_current_avg = 100 },
	};
}

static void check_timer(void)
{
	struct mtk_battery gm = fixture();
	const ktime_t times[] = { 0, INT64_C(123456789), INT64_C(987654321012345), INT64_C(2147483647) * NSEC_PER_SEC + 999999999 };
	const int intervals[] = { 1, 40, 3600, 86400 };
	for (size_t i = 0; i < sizeof(times) / sizeof(times[0]); i++) {
		for (size_t j = 0; j < sizeof(intervals) / sizeof(intervals[0]); j++) {
			clock_now = times[i];
			set_fg_time(&gm, intervals[j]);
			assert(gm.tracking_timer.active);
			assert(gm.tracking_timer.deadline == times[i] + (ktime_t)intervals[j] * NSEC_PER_SEC);
		}
	}
	set_fg_time(&gm, 0);
	assert(!gm.tracking_timer.active);
	set_fg_time(&gm, -1);
	assert(!gm.tracking_timer.active);
	assert(gm.tracking_timer.starts == 16 && gm.tracking_timer.cancels == 2);
}

static void check_dlpt(void)
{
	struct mtk_battery gm = fixture();
	active_gm = &gm;
	gm.ui_soc = 5;
	gm.algo.ui_soc = 500;
	gm.algo.low_tracking_enable = 1;
	gm.tracking_timer.active = true;
	fgr_dlpt_sd_handler(&gm);
	assert(gm.algo.ui_soc == 0);
	assert(gm.ui_soc == 0 && battery_values[BAT_PROP_UISOC] == 0);
	assert(gm.algo.low_tracking_enable == 0 && !gm.tracking_timer.active);
	assert(battery_values[BAT_PROP_ENABLE_UISOC_HT_INT] == 0);
	assert(battery_values[BAT_PROP_ENABLE_UISOC_LT_INT] == 0);
	assert(reset_calls == 0);
	gm.imix = 100;
	fgr_dlpt_sd_handler(&gm);
	assert(reset_calls == 1);
	gm.imix = 500;
	fgr_dlpt_sd_handler(&gm);
	assert(reset_calls == 1);
}

static void check_boot(void)
{
	struct mtk_battery gm = fixture();
	active_gm = &gm;
	gauge_values[GAUGE_PROP_PTIM_BATTERY_VOLTAGE] = 3900;
	gauge_values[GAUGE_PROP_COULOMB] = 7654;
	fgr_dod_init(&gm);
	assert(reset_calls == 1 && gm.algo.fg_c_d0_car == 0);
	assert(gm.algo.rtc_ui_soc == 5000 && gm.algo.ui_soc == 5000);
	assert(gm.algo.fg_c_soc == 5000 && gm.algo.soc == 5000);
	gm = fixture();
	active_gm = &gm;
	gauge_values[GAUGE_PROP_PTIM_BATTERY_VOLTAGE] = 4300;
	gauge_values[GAUGE_PROP_CON0_SOC] = 61;
	gauge_values[GAUGE_PROP_RTC_UI_SOC] = 63;
	gauge_values[GAUGE_PROP_COULOMB] = -4321;
	fgr_dod_init(&gm);
	assert(reset_calls == 1 && gm.algo.fg_c_d0_car == 0);
	assert(gm.algo.ui_soc == 6300 && gm.algo.soc == 6100);
	assert(gm.algo.fg_c_d0_ocv == 40100);
	gm = fixture();
	active_gm = &gm;
	reset_error = -5;
	gauge_values[GAUGE_PROP_PTIM_BATTERY_VOLTAGE] = 3900;
	gauge_values[GAUGE_PROP_COULOMB] = 7654;
	struct mtk_battery_algo before = gm.algo;
	assert(fgr_dod_init(&gm) == -EIO);
	assert(reset_calls == 1);
	assert(memcmp(&gm.algo, &before, sizeof(before)) == 0);
}

static void check_car(void)
{
	struct mtk_battery gm = fixture();
	gm.algo.fg_c_d0_ocv = 40000;
	gm.algo.fg_c_d0_car = 1200;
	gauge_values[GAUGE_PROP_COULOMB] = 1200;
	fgr_update_c_dod(&gm);
	assert(gm.algo.fg_c_soc == 6000);
	gauge_values[GAUGE_PROP_COULOMB] = 200;
	fgr_update_c_dod(&gm);
	assert(gm.algo.fg_c_soc == 5500);
	gauge_values[GAUGE_PROP_COULOMB] = 2200;
	fgr_update_c_dod(&gm);
	assert(gm.algo.fg_c_soc == 6500);
	gm.algo.fg_c_d0_car -= 2200;
	gauge_values[GAUGE_PROP_COULOMB] = 0;
	fgr_update_c_dod(&gm);
	assert(gm.algo.fg_c_soc == 6500);
}

static void check_cycles(void)
{
	struct mtk_battery gm = fixture();
	gauge_values[GAUGE_PROP_COULOMB] = 1000;
	fgr_sw_cycle_accu(&gm);
	assert(gm.algo.sw_cycle_valid && gm.algo.sw_cycle_ncar == 0);
	gauge_values[GAUGE_PROP_COULOMB] = 3000;
	fgr_sw_cycle_accu(&gm);
	assert(gm.algo.sw_cycle_ncar == 0);
	gauge_values[GAUGE_PROP_COULOMB] = -1000;
	fgr_sw_cycle_accu(&gm);
	assert(gm.algo.sw_cycle_ncar == 4000 && gm.bat_cycle == 0);
	gauge_values[GAUGE_PROP_COULOMB] = 1000;
	fgr_sw_cycle_accu(&gm);
	gauge_values[GAUGE_PROP_COULOMB] = -38000;
	fgr_sw_cycle_accu(&gm);
	assert(gm.algo.sw_cycle_ncar == 3000 && gm.bat_cycle == 2);
	gm.model_capacity_mah = 0;
	gauge_values[GAUGE_PROP_COULOMB] = -38001;
	fgr_sw_cycle_accu(&gm);
	assert(gm.algo.sw_cycle_ncar == 3001 && gm.bat_cycle == 2);
}

static void check_aging(void)
{
	struct mtk_battery gm = fixture();
	fgr_learn_aging_factor(&gm, 0, 8000);
	assert(gm.algo.zcv_learn_valid && gm.algo.aging_factor == 10000);
	fgr_learn_aging_factor(&gm, -4000, 6000);
	assert(gm.algo.aging_factor == 10000);
	fgr_learn_aging_factor(&gm, -7600, 4000);
	assert(gm.algo.aging_factor == 9875);
	fgr_learn_aging_factor(&gm, -7700, 3900);
	assert(gm.algo.aging_factor == 9875);
	fgr_learn_aging_factor(&gm, -8200, 1900);
	assert(gm.algo.aging_factor == 9875);
	fgr_learn_aging_factor(&gm, -16200, 4000);
	assert(gm.algo.aging_factor == 9875);
	assert(gm.algo.zcv_learn_car == -16200 && gm.algo.zcv_learn_soc == 4000);
}

static void check_zcv(void)
{
	struct mtk_battery gm = fixture();
	gm.algo.fg_c_d0_ocv = 40000;
	gm.algo.fg_c_d0_car = 1200;
	gauge_values[GAUGE_PROP_COULOMB] = -2800;
	gauge_values[GAUGE_PROP_ZCV] = 39000;
	gauge_values[GAUGE_PROP_ZCV_CURRENT] = 100;
	fgr_zcv_recal_handler(&gm);
	assert(gm.algo.fg_c_d0_car == 1200 && !gm.algo.zcv_learn_valid);
	gauge_values[GAUGE_PROP_ZCV_CURRENT] = -100;
	fgr_zcv_recal_handler(&gm);
	assert(gm.algo.fg_c_d0_car == 1200);
	gauge_values[GAUGE_PROP_ZCV_CURRENT] = -99;
	fgr_zcv_recal_handler(&gm);
	assert(gm.algo.fg_c_d0_car == -2800 && gm.algo.fg_c_d0_soc == 5000);
	assert(gm.algo.soc == 5000 && gm.algo.aging_factor == 10000);
	gauge_values[GAUGE_PROP_COULOMB] = -3000;
	fgr_update_c_dod(&gm);
	assert(gm.algo.fg_c_soc == 4900);
	gauge_values[GAUGE_PROP_ZCV] = 0;
	fgr_zcv_recal_handler(&gm);
	assert(gm.algo.fg_c_d0_car == -2800);
}

static void check_eoc(void)
{
	struct mtk_battery gm = fixture();
	gm.algo.ui_soc = 9800;
	gm.algo.soc = 9500;
	fgr_learn_aging_factor(&gm, 0, 8000);
	gauge_values[GAUGE_PROP_COULOMB] = 4000;
	fgr_chr_full_int_handler(&gm);
	assert(gm.algo.zcv_learn_soc == 10000 && gm.algo.zcv_learn_car == 4000);
	assert(gm.algo.aging_factor == 10000);
	assert(gm.algo.ui_soc == 10000 && gm.algo.soc == 10000);
	assert(gm.algo.fg_c_d0_soc == 10000 && gm.algo.fg_c_d0_car == 4000);
	assert(gm.algo.full_tracking_enable == 0 && !gm.tracking_timer.active);
	assert(gm.algo.quse_tb1 == 20000 && gm.algo.qmax_t_0ma_tb1 == 20000);
}

static void check_tracking(void)
{
	struct mtk_battery gm = fixture();
	gm.algo.low_tracking_enable = 1;
	gm.algo.ui_soc = 200;
	clock_now = INT64_C(123456789);
	fgr_time_handler(&gm);
	assert(gm.algo.ui_soc == 100 && gm.tracking_timer.active);
	assert(gm.tracking_timer.deadline == clock_now + 40 * NSEC_PER_SEC);
	charger_present = true;
	fgr_time_handler(&gm);
	assert(gm.algo.ui_soc == 100);
	charger_present = false;
	fgr_time_handler(&gm);
	assert(gm.algo.ui_soc == 0 && gm.algo.low_tracking_enable == 0);
	assert(!gm.tracking_timer.active);
}

static struct mtk_battery learning_fixture(void)
{
	struct mtk_battery gm = fixture();
	gm.algo.aging_factor = 9875;
	gm.algo.fg_c_d0_ocv = 40500;
	gm.algo.fg_c_d0_soc = 6500;
	gm.algo.fg_c_d0_dod = 3500;
	gm.algo.fg_c_d0_car = 4500;
	gm.algo.zcv_learn_valid = true;
	gm.algo.zcv_learn_car = 4500;
	gm.algo.zcv_learn_soc = 6500;
	gm.algo.sw_cycle_valid = true;
	gm.algo.sw_cycle_ncar = 3000;
	gm.algo.ui_soc = 6700;
	gm.algo.soc = 6600;
	gm.ui_soc = 67;
	gm.bat_cycle = 12;
	gauge_values[GAUGE_PROP_ZCV] = 39000;
	gauge_values[GAUGE_PROP_ZCV_CURRENT] = 0;
	gauge_values[GAUGE_PROP_COULOMB] = -4000;
	return gm;
}

static void check_zcv_error_property(int property)
{
	const int properties[] = { GAUGE_PROP_ZCV, GAUGE_PROP_ZCV_CURRENT, GAUGE_PROP_COULOMB };
	const int errors[] = { -EIO, -ETIMEDOUT, -EACCES };
	unsigned int failure_position = 0;
	while (properties[failure_position] != property)
		failure_position++;
	for (unsigned int j = 0; j < sizeof(errors) / sizeof(errors[0]); j++) {
		struct mtk_battery gm = learning_fixture();
		struct mtk_battery before = gm;
		gauge_errors[property] = errors[j];
		fgr_zcv_recal_handler(&gm);
		assert(memcmp(&gm, &before, sizeof(gm)) == 0);
		assert(reset_calls == 0 && battery_values[BAT_PROP_UISOC] == 0);
		for (unsigned int k = 0; k < sizeof(properties) / sizeof(properties[0]); k++)
			assert(gauge_reads[properties[k]] == (k <= failure_position ? 1 : 0));
	}
}

static void check_zcv_errors(void)
{
	check_zcv_error_property(GAUGE_PROP_ZCV);
	check_zcv_error_property(GAUGE_PROP_ZCV_CURRENT);
	check_zcv_error_property(GAUGE_PROP_COULOMB);
}

static void check_eoc_error(void)
{
	struct mtk_battery gm = learning_fixture();
	struct mtk_battery before = gm;
	gauge_errors[GAUGE_PROP_COULOMB] = -EIO;
	fgr_chr_full_int_handler(&gm);
	assert(memcmp(&gm, &before, sizeof(gm)) == 0);
	assert(gauge_reads[GAUGE_PROP_COULOMB] == 1);
	assert(reset_calls == 0 && battery_values[BAT_PROP_UISOC] == 0);
}

static void check_learning_zero(void)
{
	struct mtk_battery gm = learning_fixture();
	gauge_values[GAUGE_PROP_COULOMB] = 0;
	fgr_zcv_recal_handler(&gm);
	assert(gm.algo.fg_c_d0_car == 0 && gm.algo.zcv_learn_car == 0);
	assert(gm.algo.fg_c_d0_soc == 5000 && gm.algo.soc == 5000);
	assert(gm.algo.zcv_learn_valid && gm.algo.zcv_learn_soc == 5000);
	assert(gm.algo.aging_factor == 9875);
	assert(gauge_reads[GAUGE_PROP_ZCV] == 1 && gauge_reads[GAUGE_PROP_ZCV_CURRENT] == 1);
	assert(gauge_reads[GAUGE_PROP_COULOMB] == 1);
	gm = learning_fixture();
	gm.algo.zcv_learn_car = -4000;
	gm.algo.zcv_learn_soc = 8000;
	gauge_values[GAUGE_PROP_COULOMB] = 0;
	fgr_chr_full_int_handler(&gm);
	assert(gm.algo.zcv_learn_car == 0 && gm.algo.zcv_learn_soc == 10000);
	assert(gm.algo.aging_factor == 9890 && gm.algo.ui_soc == 6700);
	assert(gm.algo.soc == 10000 && gm.algo.full_tracking_enable == 1);
	assert(gm.tracking_timer.active);
	assert(gauge_reads[GAUGE_PROP_COULOMB] == 3);
	assert(battery_values[BAT_PROP_UISOC_HT_INT_GAP] == gm.algo.ht_gap);
	assert(battery_values[BAT_PROP_UISOC_LT_INT_GAP] == gm.algo.lt_gap);
}

static void check_shutdown_timer(void)
{
	struct mtk_battery gm = fixture();
	clock_now = INT64_C(2147483647) * NSEC_PER_SEC + 123456789;
	shutdown_seconds = 10;
	power_misc_handler(&gm);
	assert(gm.sdc.kthread_fgtimer.active);
	assert(gm.sdc.kthread_fgtimer.deadline == clock_now + 10 * NSEC_PER_SEC);
	assert(gm.sdc.kthread_fgtimer.starts == 1);
	shutdown_seconds = 0;
	power_misc_handler(&gm);
	assert(gm.sdc.kthread_fgtimer.starts == 1);
	shutdown_seconds = -1;
	power_misc_handler(&gm);
	assert(gm.sdc.kthread_fgtimer.starts == 1);
	shutdown_seconds = 10;
	gm.disableGM30 = true;
	power_misc_handler(&gm);
	assert(gm.sdc.kthread_fgtimer.starts == 1);
}

static struct mtk_battery flow_fixture(void)
{
	struct mtk_battery gm = fixture();

	memset(gauge_writes, 0, sizeof(gauge_writes));
	shutdown_cond = 0;
	temperature_now = 25;
	hw_info_calls = 0;
	gm.fg_cust_data.diff_soc_setting = 100;
	gm.fg_cust_data.shutdown_1_time = 5;
	gm.fg_cust_data.pmic_shutdown_time = 1800;
	gm.fg_cust_data.r_fg_value = 100;
	gm.fg_cust_data.fg_meter_resistance = 70;
	gauge_values[GAUGE_PROP_BATTERY_VOLTAGE] = 4400;
	return gm;
}

static void anchor(struct mtk_battery *gm, int soc, int car)
{
	gm->algo.fg_c_d0_ocv = 34000 + soc;
	gm->algo.fg_c_d0_soc = soc;
	gm->algo.fg_c_d0_dod = 10000 - soc;
	gm->algo.fg_c_d0_car = car;
	gm->algo.fg_c_soc = soc;
	gm->algo.soc = soc;
	gm->algo.ui_soc = soc;
	gm->algo.prev_car_bat0 = car;
	gauge_values[GAUGE_PROP_COULOMB] = car;
}

static void check_eoc_convergence(void)
{
	struct mtk_battery gm = flow_fixture();

	active_gm = &gm;
	charger_present = true;
	anchor(&gm, 9500, 4500);
	gm.algo.ui_soc = 9800;
	dispatch(&gm, FG_INTR_CHR_FULL);
	assert(gm.algo.ui_soc == 10000 && gm.algo.soc == 10000);
	assert(gm.algo.fg_c_soc == 10000 && gm.algo.fg_c_d0_soc == 10000);
	assert(gm.algo.fg_c_d0_dod == 0 && gm.algo.fg_c_d0_ocv == 44000);
	assert(gm.algo.fg_c_d0_car == 4500 && gm.algo.prev_car_bat0 == 4500);
	assert(gm.algo.full_tracking_enable == 0 && !gm.tracking_timer.active);
	assert(gm.algo.low_tracking_enable == 0);
	assert(gm.soc == 100 && gm.ui_soc == 100);
	assert(battery_values[BAT_PROP_UISOC] == 10000);
	assert(gauge_values[GAUGE_PROP_RTC_UI_SOC] == 100);
	assert(gauge_values[GAUGE_PROP_CON0_SOC] == 100);
	assert(gauge_writes[GAUGE_PROP_CON0_SOC] == 1 && hw_info_calls == 1);

	gm = flow_fixture();
	active_gm = &gm;
	charger_present = true;
	anchor(&gm, 9900, 4500);
	gm.algo.ui_soc = 10000;
	dispatch(&gm, FG_INTR_CHR_FULL);
	assert(gm.algo.ui_soc == 10000 && gm.algo.soc == 10000);
	assert(gm.algo.full_tracking_enable == 0);

	gm = flow_fixture();
	active_gm = &gm;
	charger_present = true;
	anchor(&gm, 9900, 4500);
	gm.algo.ui_soc = 10400;
	dispatch(&gm, FG_INTR_CHR_FULL);
	assert(gm.algo.ui_soc == 10000 && gm.ui_soc == 100);
	assert(gauge_values[GAUGE_PROP_RTC_UI_SOC] == 100);

	gm = flow_fixture();
	active_gm = &gm;
	charger_present = true;
	anchor(&gm, 9500, 4500);
	gm.algo.ui_soc = 9800;
	gauge_errors[GAUGE_PROP_COULOMB] = -EIO;
	dispatch(&gm, FG_INTR_CHR_FULL);
	assert(gm.algo.ui_soc == 9800 && gm.algo.soc == 9500);
	assert(gm.algo.full_tracking_enable == 0);
}

static void check_eoc_full_tracking(void)
{
	struct mtk_battery gm = flow_fixture();

	active_gm = &gm;
	charger_present = true;
	gm.b_EOC = true;
	clock_now = INT64_C(1000) * NSEC_PER_SEC;
	anchor(&gm, 9700, 4500);
	dispatch(&gm, FG_INTR_CHR_FULL);
	assert(gm.algo.ui_soc == 9700 && gm.algo.full_tracking_enable == 1);
	assert(gm.algo.soc == 10000 && gauge_values[GAUGE_PROP_CON0_SOC] == 100);
	assert(gm.tracking_timer.active);
	assert(gm.tracking_timer.deadline == clock_now + 60 * NSEC_PER_SEC);
	dispatch(&gm, FG_INTR_FG_TIME);
	assert(gm.algo.ui_soc == 9800 && gm.algo.full_tracking_enable == 1);
	assert(gm.tracking_timer.active);
	dispatch(&gm, FG_INTR_FG_TIME);
	assert(gm.algo.ui_soc == 9900 && gm.algo.full_tracking_enable == 1);
	dispatch(&gm, FG_INTR_FG_TIME);
	assert(gm.algo.ui_soc == 10000 && gm.algo.full_tracking_enable == 0);
	assert(!gm.tracking_timer.active && gm.ui_soc == 100);
	dispatch(&gm, FG_INTR_FG_TIME);
	assert(gm.algo.ui_soc == 10000 && !gm.tracking_timer.active);

	gm = flow_fixture();
	active_gm = &gm;
	charger_present = true;
	gm.b_EOC = true;
	anchor(&gm, 5000, 4500);
	dispatch(&gm, FG_INTR_CHR_FULL);
	assert(gm.algo.ui_soc == 5000 && gm.algo.full_tracking_enable == 1);
	charger_present = false;
	dispatch(&gm, FG_INTR_FG_TIME);
	assert(gm.algo.ui_soc == 5000 && gm.algo.full_tracking_enable == 0);
	assert(!gm.tracking_timer.active);

	gm = flow_fixture();
	active_gm = &gm;
	charger_present = true;
	gm.b_EOC = true;
	anchor(&gm, 5000, 4500);
	dispatch(&gm, FG_INTR_CHR_FULL);
	assert(gm.algo.full_tracking_enable == 1);
	assert(gm.algo.fg_bat_int1_gap == 200);
	assert(battery_values[BAT_PROP_COULOMB_INT_GAP] == 200);
	assert(battery_values[BAT_PROP_UISOC_HT_INT_GAP] == gm.algo.ht_gap);
	assert(battery_values[BAT_PROP_UISOC_LT_INT_GAP] == gm.algo.lt_gap);
	gm.b_EOC = false;
	dispatch(&gm, FG_INTR_FG_TIME);
	assert(gm.algo.ui_soc == 5000 && gm.algo.full_tracking_enable == 0);
	assert(!gm.tracking_timer.active);

	gm = flow_fixture();
	active_gm = &gm;
	charger_present = true;
	gm.b_EOC = true;
	anchor(&gm, 5000, 4500);
	gm.algo.full_tracking_enable = 1;
	fgr_dlpt_sd_handler(&gm);
	assert(gm.algo.full_tracking_enable == 0);
	gm.algo.full_tracking_enable = 1;
	fgr_shutdown_int_handler(&gm);
	assert(gm.algo.full_tracking_enable == 0);
}

static void check_charger_events(void)
{
	struct mtk_battery gm = flow_fixture();

	active_gm = &gm;
	clock_now = INT64_C(500) * NSEC_PER_SEC;
	anchor(&gm, 1400, 4500);
	gm.algo.low_tracking_enable = 1;
	gm.tracking_timer.active = true;
	shutdown_cond = 1;
	charger_present = true;
	dispatch(&gm, FG_INTR_CHARGER_IN);
	assert(gm.algo.low_tracking_enable == 0 && !gm.tracking_timer.active);
	assert(gm.algo.car == 4500 && gm.algo.prev_car_bat0 == 4500);
	assert(gm.algo.fg_c_soc == 1400 && gm.algo.soc == 1400);
	assert(gm.algo.fg_bat_int1_gap == 200);
	assert(battery_values[BAT_PROP_COULOMB_INT_GAP] == 200);
	assert(battery_values[BAT_PROP_UISOC_HT_INT_GAP] == gm.algo.ht_gap);
	assert(battery_values[BAT_PROP_UISOC_LT_INT_GAP] == gm.algo.lt_gap);
	assert(battery_values[BAT_PROP_UISOC] == 1400 && gm.ui_soc == 14);
	dispatch(&gm, FG_INTR_FG_TIME);
	assert(gm.algo.ui_soc == 1400 && gm.algo.low_tracking_enable == 0);

	gauge_values[GAUGE_PROP_COULOMB] = 4700;
	fgr_bat_int2_handler(&gm, 0);
	assert(gm.algo.ui_soc == 1500 && gm.algo.prev_car_bat0 == 4700);

	shutdown_cond = 1;
	charger_present = false;
	gauge_values[GAUGE_PROP_COULOMB] = 4500;
	dispatch(&gm, FG_INTR_CHARGER_OUT);
	assert(gm.algo.low_tracking_enable == 1);
	assert(gm.algo.prev_car_bat0 == 4500);
	assert(gm.tracking_timer.active);
	assert(gm.tracking_timer.deadline == clock_now + 40 * NSEC_PER_SEC);
	dispatch(&gm, FG_INTR_FG_TIME);
	assert(gm.algo.ui_soc == 1400 && gm.algo.low_tracking_enable == 1);

	shutdown_cond = 0;
	charger_present = true;
	dispatch(&gm, FG_INTR_CHARGER_IN);
	assert(gm.algo.low_tracking_enable == 0 && !gm.tracking_timer.active);

	gm = flow_fixture();
	active_gm = &gm;
	anchor(&gm, 1400, 4500);
	gm.algo.full_tracking_enable = 1;
	shutdown_cond = 0;
	charger_present = false;
	dispatch(&gm, FG_INTR_CHARGER_OUT);
	assert(gm.algo.full_tracking_enable == 0);
	assert(gm.algo.low_tracking_enable == 0 && !gm.tracking_timer.active);
}

static void check_cold_boot(void)
{
	struct mtk_battery gm = flow_fixture();

	active_gm = &gm;
	gauge_values[GAUGE_PROP_PTIM_BATTERY_VOLTAGE] = 3900;
	gauge_values[GAUGE_PROP_CON0_SOC] = 61;
	gauge_values[GAUGE_PROP_RTC_UI_SOC] = 63;
	gauge_values[GAUGE_PROP_COULOMB] = 0;
	gauge_values[GAUGE_PROP_PTIM_RESIST] = 90;
	gm.ptim_lk_v = 42657;
	gm.ptim_lk_i = -2792;
	assert(fgr_dod_init(&gm) == 0);
	assert(gm.algo.ui_soc == 6300 && gm.algo.fg_c_d0_soc == 6100);
	assert(gauge_reads[GAUGE_PROP_PTIM_RESIST] == 0);

	gm = flow_fixture();
	active_gm = &gm;
	gauge_values[GAUGE_PROP_PTIM_BATTERY_VOLTAGE] = 3900;
	gauge_values[GAUGE_PROP_CON0_SOC] = 61;
	gauge_values[GAUGE_PROP_RTC_UI_SOC] = 63;
	gauge_values[GAUGE_PROP_COULOMB] = 0;
	gauge_values[GAUGE_PROP_PTIM_RESIST] = 90;
	gm.ptim_lk_v = 42657;
	gm.ptim_lk_i = -2792;
	gm.pl_shutdown_time = 1799;
	assert(fgr_dod_init(&gm) == 0);
	assert(gm.algo.ui_soc == 6300 && gm.algo.fg_c_d0_soc == 6100);
	assert(gauge_reads[GAUGE_PROP_PTIM_RESIST] == 0);

	gm = flow_fixture();
	active_gm = &gm;
	gauge_values[GAUGE_PROP_PTIM_BATTERY_VOLTAGE] = 3900;
	gauge_values[GAUGE_PROP_CON0_SOC] = 61;
	gauge_values[GAUGE_PROP_RTC_UI_SOC] = 63;
	gauge_values[GAUGE_PROP_COULOMB] = 0;
	gauge_values[GAUGE_PROP_PTIM_RESIST] = 90;
	gm.ptim_lk_v = 42657;
	gm.ptim_lk_i = -2792;
	gm.pl_shutdown_time = 1800;
	assert(fgr_dod_init(&gm) == 0);
	assert(gauge_reads[GAUGE_PROP_PTIM_RESIST] == 1);
	assert(gm.algo.rtc_ui_soc == 8908 && gm.algo.ui_soc == 8908);
	assert(gm.algo.fg_c_d0_soc == 8908);

	gm = flow_fixture();
	active_gm = &gm;
	gauge_values[GAUGE_PROP_PTIM_BATTERY_VOLTAGE] = 3900;
	gauge_values[GAUGE_PROP_CON0_SOC] = 61;
	gauge_values[GAUGE_PROP_RTC_UI_SOC] = 0;
	gauge_values[GAUGE_PROP_COULOMB] = 0;
	gauge_values[GAUGE_PROP_PTIM_RESIST] = 90;
	gm.ptim_lk_v = 42657;
	gm.ptim_lk_i = -2792;
	assert(fgr_dod_init(&gm) == 0);
	assert(gm.algo.rtc_ui_soc == 8908 && gm.algo.ui_soc == 8908);

	gm = flow_fixture();
	active_gm = &gm;
	gauge_values[GAUGE_PROP_PTIM_BATTERY_VOLTAGE] = 3900;
	gauge_values[GAUGE_PROP_CON0_SOC] = 0;
	gauge_values[GAUGE_PROP_RTC_UI_SOC] = 63;
	gauge_values[GAUGE_PROP_COULOMB] = 0;
	gauge_values[GAUGE_PROP_PTIM_RESIST] = 90;
	gm.ptim_lk_v = 43235;
	gm.ptim_lk_i = 0;
	assert(fgr_dod_init(&gm) == 0);
	assert(gm.algo.rtc_ui_soc == 9235 && gm.algo.ui_soc == 9235);

	gm = flow_fixture();
	active_gm = &gm;
	gauge_values[GAUGE_PROP_PTIM_BATTERY_VOLTAGE] = 3900;
	gauge_values[GAUGE_PROP_CON0_SOC] = 61;
	gauge_values[GAUGE_PROP_RTC_UI_SOC] = 63;
	gauge_values[GAUGE_PROP_COULOMB] = 0;
	gm.pl_shutdown_time = 1800;
	assert(fgr_dod_init(&gm) == 0);
	assert(gm.algo.rtc_ui_soc == 5000 && gm.algo.ui_soc == 5000);
	assert(gm.algo.fg_c_d0_soc == 5000);

	gm = flow_fixture();
	active_gm = &gm;
	gauge_values[GAUGE_PROP_PTIM_BATTERY_VOLTAGE] = 3900;
	gauge_values[GAUGE_PROP_COULOMB] = 0;
	gm.fg_cust_data.pmic_shutdown_time = 0;
	gm.pl_shutdown_time = 1800;
	assert(fgr_dod_init(&gm) == 0);
	assert(gm.algo.ui_soc == 5000);
}

static void check_cold_boot_relax(void)
{
	struct mtk_battery gm = flow_fixture();

	active_gm = &gm;
	gm.pl_shutdown_time = 1799;
	assert(fgr_cold_boot_relaxed(&gm) == false);
	gm.pl_shutdown_time = 1800;
	assert(fgr_cold_boot_relaxed(&gm) == true);
	gm.pl_shutdown_time = 100000;
	assert(fgr_cold_boot_relaxed(&gm) == true);

	gm.fg_cust_data.shutdown_1_time = 5;
	gm.fg_cust_data.pmic_shutdown_time = 1800;
	gm.pl_shutdown_time = 300;
	assert(fgr_cold_boot_relaxed(&gm) == false);
	gm.pl_shutdown_time = 1799;
	assert(fgr_cold_boot_relaxed(&gm) == false);

	gm.fg_cust_data.pmic_shutdown_time = 0;
	gm.pl_shutdown_time = FGR_COLD_BOOT_RELAX_SECONDS - 1;
	assert(fgr_cold_boot_relaxed(&gm) == false);
	gm.pl_shutdown_time = FGR_COLD_BOOT_RELAX_SECONDS;
	assert(fgr_cold_boot_relaxed(&gm) == true);

	gm.fg_cust_data.pmic_shutdown_time = 60;
	gm.pl_shutdown_time = 59;
	assert(fgr_cold_boot_relaxed(&gm) == false);
	gm.pl_shutdown_time = 60;
	assert(fgr_cold_boot_relaxed(&gm) == true);
}

static int cold_boot_ocv(struct mtk_battery *gm, int volt, int curr, int rac)
{
	gm->ptim_lk_v = volt;
	gm->ptim_lk_i = curr;
	gauge_values[GAUGE_PROP_PTIM_RESIST] = rac;
	return fgr_cold_boot_ocv(gm, 39000);
}

static void check_cold_boot_ocv(void)
{
	struct mtk_battery gm = flow_fixture();
	const int bad_volt[] = { 0, -1, 1799, 5001, 17999, 50001, 100000 };
	const int bad_curr[] = { 50001, -50001, 1000000, -1000000 };
	size_t i;

	active_gm = &gm;
	assert(fgr_cold_boot_vbat(&gm) == 0);

	assert(cold_boot_ocv(&gm, 42657, -2792, 90) == 42908);
	assert(fgr_cold_boot_vbat(&gm) == 42657);
	assert(fgr_cold_boot_rac(&gm) == 900);

	assert(cold_boot_ocv(&gm, 42657, 2500, 90) == 42432);
	assert(cold_boot_ocv(&gm, 42657, 2500, 90) < 42657);
	assert(cold_boot_ocv(&gm, 43235, 0, 90) == 43235);
	assert(cold_boot_ocv(&gm, 43235, 0, 0) == 43235);
	assert(cold_boot_ocv(&gm, 4265, -2792, 90) == 42901);
	assert(fgr_cold_boot_vbat(&gm) == 42650);
	assert(cold_boot_ocv(&gm, 1800, 0, 90) == 18000);
	assert(cold_boot_ocv(&gm, 5000, 0, 90) == 50000);
	assert(cold_boot_ocv(&gm, 18000, 0, 90) == 18000);
	assert(cold_boot_ocv(&gm, 50000, 0, 90) == 50000);

	for (i = 0; i < sizeof(bad_volt) / sizeof(bad_volt[0]); i++)
		assert(cold_boot_ocv(&gm, bad_volt[i], -2792, 90) == 39000);
	for (i = 0; i < sizeof(bad_curr) / sizeof(bad_curr[0]); i++)
		assert(cold_boot_ocv(&gm, 42657, bad_curr[i], 90) == 39000);

	assert(cold_boot_ocv(&gm, 42657, 50000, 90) == 38157);
	assert(cold_boot_ocv(&gm, 42657, -50000, 90) == 47157);

	assert(cold_boot_ocv(&gm, 42657, -50, 90) == 42661);
	assert(cold_boot_ocv(&gm, 42657, 50, 90) == 42653);

	assert(cold_boot_ocv(&gm, 42657, -300, 3000) == 43257);
	gauge_values[GAUGE_PROP_PTIM_RESIST] = 3000;
	assert(fgr_cold_boot_rac(&gm) == FGR_COLD_BOOT_RAC_MAX);
	assert(cold_boot_ocv(&gm, 42657, -2792, 2000) == 47657);
	assert(cold_boot_ocv(&gm, 42657, 2792, 2000) == 37657);

	gm = flow_fixture();
	active_gm = &gm;
	gauge_errors[GAUGE_PROP_PTIM_RESIST] = -ENODATA;
	assert(fgr_cold_boot_rac(&gm) == 1070);
	assert(cold_boot_ocv(&gm, 42657, -2792, 90) == 42955);

	gm.algo.fg_resistance_bat = 917;
	assert(fgr_cold_boot_rac(&gm) == 1087);
	assert(cold_boot_ocv(&gm, 42657, -2792, 90) == 42960);

	gm = flow_fixture();
	active_gm = &gm;
	assert(cold_boot_ocv(&gm, 42657, -2792, 0) == 42955);
}

static void check_boot_modes(void)
{
	const int modes[] = { 0, 1, 2, 8, 9 };

	for (size_t i = 0; i < sizeof(modes) / sizeof(modes[0]); i++) {
		struct mtk_battery gm = flow_fixture();

		active_gm = &gm;
		gm.bootmode = modes[i];
		assert(is_recovery_mode() == (modes[i] == 2));
		assert(is_kernel_power_off_charging() == (modes[i] == 8));
		gauge_values[GAUGE_PROP_PTIM_BATTERY_VOLTAGE] = 3900;
		gauge_values[GAUGE_PROP_COULOMB] = 0;
		assert(fgr_dod_init(&gm) == 0);
		assert(gm.algo.ui_soc == 5000 && gm.algo.soc == 5000);
		assert(reset_calls == 1);
		charger_present = true;
		dispatch(&gm, FG_INTR_CHARGER_IN);
		assert(gm.algo.low_tracking_enable == 0);
		assert(battery_values[BAT_PROP_UISOC] == 5000);
		gm.algo.ui_soc = 9900;
		dispatch(&gm, FG_INTR_CHR_FULL);
		assert(gm.algo.ui_soc == 10000 && gm.algo.soc == 10000);
		assert(gauge_values[GAUGE_PROP_CON0_SOC] == 100);
		assert(gm.ui_soc == 100 && gm.soc == 100);
		dispatch(&gm, FG_INTR_TIMER_UPDATE);
		assert(gm.algo.ui_soc == 10000);
		gauge_reads[GAUGE_PROP_ZCV] = 0;
		gauge_reads[GAUGE_PROP_ZCV_CURRENT] = 0;
		gauge_reads[GAUGE_PROP_COULOMB] = 0;
		dispatch(&gm, FG_INTR_NAG_C_DLTV);
		assert(gm.algo.ui_soc == 10000);
		assert(gauge_reads[GAUGE_PROP_ZCV] == 0);
		assert(gauge_reads[GAUGE_PROP_ZCV_CURRENT] == 0);
		assert(gauge_reads[GAUGE_PROP_COULOMB] > 0);
	}
}

int main(int argc, char **argv)
{
	assert(argc == 2);
	if (strcmp(argv[1], "timer") == 0)
		check_timer();
	else if (strcmp(argv[1], "dlpt") == 0)
		check_dlpt();
	else if (strcmp(argv[1], "boot") == 0)
		check_boot();
	else if (strcmp(argv[1], "car") == 0)
		check_car();
	else if (strcmp(argv[1], "cycles") == 0)
		check_cycles();
	else if (strcmp(argv[1], "aging") == 0)
		check_aging();
	else if (strcmp(argv[1], "zcv") == 0)
		check_zcv();
	else if (strcmp(argv[1], "eoc") == 0)
		check_eoc();
	else if (strcmp(argv[1], "tracking") == 0)
		check_tracking();
	else if (strcmp(argv[1], "shutdown-timer") == 0)
		check_shutdown_timer();
	else if (strcmp(argv[1], "zcv-errors") == 0)
		check_zcv_errors();
	else if (strcmp(argv[1], "zcv-current-error") == 0)
		check_zcv_error_property(GAUGE_PROP_ZCV_CURRENT);
	else if (strcmp(argv[1], "zcv-car-error") == 0)
		check_zcv_error_property(GAUGE_PROP_COULOMB);
	else if (strcmp(argv[1], "eoc-error") == 0)
		check_eoc_error();
	else if (strcmp(argv[1], "learning-zero") == 0)
		check_learning_zero();
	else if (strcmp(argv[1], "eoc-convergence") == 0)
		check_eoc_convergence();
	else if (strcmp(argv[1], "eoc-full-tracking") == 0)
		check_eoc_full_tracking();
	else if (strcmp(argv[1], "charger-events") == 0)
		check_charger_events();
	else if (strcmp(argv[1], "cold-boot") == 0)
		check_cold_boot();
	else if (strcmp(argv[1], "cold-boot-ocv") == 0)
		check_cold_boot_ocv();
	else if (strcmp(argv[1], "cold-boot-relax") == 0)
		check_cold_boot_relax();
	else if (strcmp(argv[1], "boot-modes") == 0)
		check_boot_modes();
	else
		abort();
	printf("PASS %s\n", argv[1]);
	return 0;
}
