// SPDX-License-Identifier: GPL-2.0
// SPDX-FileCopyrightText: 2026 The LineageOS Project
#include <assert.h>
#include <stdbool.h>
#include <stdio.h>

#define IBUS_2P5 2500
#define IBUS_2P3 2300
#define IBUS_1P5 1500
#define IBUS_1   1000
#define TEMP_T1_TO_T2_CURR 2600
#define TEMP_T2_TO_T3_CURR 2600

struct mock_pdata {
	int charging_current_limit;
};

struct mock_setting {
	int charging_current_limit1;
};

struct mock_info {
	int pre_battery_ntc;
	struct mock_setting setting;
};

struct mock_pdpm {
	int batt_temp;
	int thermal_curr;
};

static void run_basic_step(struct mock_info *info, struct mock_pdata *pdata,
			   int battery_ntc)
{
	info->setting.charging_current_limit1 = pdata->charging_current_limit;
#include "basic_block.inc"
}

static int run_pdpm_step(struct mock_info *info, struct mock_pdpm *pdpm,
			 int temp)
{
	pdpm->batt_temp = temp;
	pdpm->thermal_curr = (temp <= 400) ? TEMP_T1_TO_T2_CURR : TEMP_T2_TO_T3_CURR;
#include "pdpm_block.inc"
	return pdpm->thermal_curr;
}

int main(void)
{
	struct mock_info info = { .pre_battery_ntc = 300 };
	struct mock_pdata pdata = { .charging_current_limit = 2000000 };
	struct mock_pdpm pdpm = { 0 };
	int i;

	for (i = 0; i < 10; i++) {
		run_basic_step(&info, &pdata, 400);
		assert(info.setting.charging_current_limit1 == 1500000);
		assert(info.pre_battery_ntc == 400);
	}
	run_basic_step(&info, &pdata, 395);
	assert(info.setting.charging_current_limit1 == 1500000);
	assert(info.pre_battery_ntc == 400);
	run_basic_step(&info, &pdata, 389);
	assert(info.setting.charging_current_limit1 == 2000000);
	assert(info.pre_battery_ntc == 389);

	for (i = 0; i < 10; i++) {
		run_basic_step(&info, &pdata, 430);
		assert(info.setting.charging_current_limit1 == 1200000);
		assert(info.pre_battery_ntc == 430);
	}
	run_basic_step(&info, &pdata, 425);
	assert(info.setting.charging_current_limit1 == 1200000);
	run_basic_step(&info, &pdata, 419);
	assert(info.setting.charging_current_limit1 == 1500000);
	assert(info.pre_battery_ntc == 400);

	run_basic_step(&info, &pdata, 450);
	assert(info.setting.charging_current_limit1 == 1000000);
	run_basic_step(&info, &pdata, 442);
	assert(info.setting.charging_current_limit1 == 1000000);
	run_basic_step(&info, &pdata, 439);
	assert(info.setting.charging_current_limit1 == 1200000);

	info.pre_battery_ntc = 300;
	for (i = 0; i < 10; i++) {
		assert(run_pdpm_step(&info, &pdpm, 400) == IBUS_2P3);
		assert(info.pre_battery_ntc == 400);
	}
	assert(run_pdpm_step(&info, &pdpm, 395) == IBUS_2P3);
	assert(run_pdpm_step(&info, &pdpm, 385) == IBUS_2P5);

	for (i = 0; i < 10; i++) {
		assert(run_pdpm_step(&info, &pdpm, 430) == IBUS_1P5);
		assert(info.pre_battery_ntc == 430);
	}
	assert(run_pdpm_step(&info, &pdpm, 440) == IBUS_1P5);
	assert(info.pre_battery_ntc == 430);
	assert(run_pdpm_step(&info, &pdpm, 450) == IBUS_1);
	assert(run_pdpm_step(&info, &pdpm, 445) == IBUS_1);
	assert(run_pdpm_step(&info, &pdpm, 439) == IBUS_1P5);

	printf("PASS charger-thermal-hysteresis\n");
	return 0;
}
