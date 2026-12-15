/* SPDX-License-Identifier: GPL-2.0 */
/* SPDX-FileCopyrightText: 2026 The LineageOS Project */
#include <assert.h>
#include <errno.h>
#include <stdbool.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#define UNIT_TRANS_10 10
#define UNIT_TRANS_100 100
#define UNIT_TRANS_60 60
#define READ_ONCE(value) (value)
#define bm_debug(...) mock_log(__VA_ARGS__)
#define bm_err(...) mock_log(__VA_ARGS__)
#define NSEC_PER_SEC INT64_C(1000000000)
#define lockdep_assert_held(lock) assert((lock)->held)

typedef int64_t ktime_t;
typedef int64_t s64;

static inline s64 div_s64(s64 dividend, int32_t divisor)
{
	return dividend / divisor;
}

struct timespec64 {
	int64_t tv_sec;
	long tv_nsec;
};

struct alarm {
	ktime_t deadline;
	bool active;
	int starts;
	int cancels;
};

struct mutex {
	bool held;
};

struct mtk_gauge {
	struct mutex ops_lock;
};

struct shutdown_controller {
	struct alarm kthread_fgtimer;
};

struct mtk_battery_algo {
	int ui_soc;
	int low_tracking_enable;
	int full_tracking_enable;
	int fg_bat_int1_gap;
	int prev_car_bat0;
	int ht_gap;
	int lt_gap;
	int uisoc_ht_en;
	int uisoc_lt_en;
	int fg_vbat2_lt;
	int fg_bat_tmp_c_gap;
	int DC_ratio;
	int last_temp;
	int T_table_c;
	bool active;
	int fg_c_d0_ocv;
	int fg_c_d0_dod;
	int fg_c_d0_soc;
	int fg_c_d0_car;
	int fg_c_dod;
	int fg_c_soc;
	int car;
	int quse_tb1;
	int rtc_ui_soc;
	int ui_d0_soc;
	int soc;
	int sw_cycle_car;
	int sw_cycle_ncar;
	bool sw_cycle_valid;
	int zcv_learn_car;
	int zcv_learn_soc;
	bool zcv_learn_valid;
	int qmax_t_0ma_tb1;
	int aging_factor;
	int fg_resistance_bat;
};

struct fuel_gauge_table_custom_data {
	int temperature_tb1;
};

struct fuel_gauge_custom_data {
	int d0_sel;
	int shutdown_system_iboot;
	int discharge_tracking_time;
	int charge_tracking_time;
	int sleep_current_avg;
	int diff_soc_setting;
	int uisoc_update_type;
	int vbat2_det_voltage1;
	int qmax_sel;
	int shutdown_1_time;
	int pmic_shutdown_time;
	int r_fg_value;
	int fg_meter_resistance;
};

struct mtk_battery {
	struct mutex algo_lock;
	struct mtk_gauge *gauge;
	bool disableGM30;
	bool kernel_setup_in_progress;
	bool kernel_setup_mutated;
	int kernel_setup_error;
	int init_flag;
	unsigned int BAT_EC_cmd;
	unsigned int BAT_EC_param;
	int soc;
	int bootmode;
	int ptim_lk_v;
	int ptim_lk_i;
	int pl_shutdown_time;
	bool b_EOC;
	struct shutdown_controller sdc;
	int ui_soc;
	int imix;
	int bat_cycle;
	int model_capacity_mah;
	struct mtk_battery_algo algo;
	struct fuel_gauge_custom_data fg_cust_data;
	struct fuel_gauge_table_custom_data fg_table_cust_data;
	struct alarm tracking_timer;
};

enum {
	GAUGE_PROP_COULOMB,
	GAUGE_PROP_CON0_SOC,
	GAUGE_PROP_RTC_UI_SOC,
	GAUGE_PROP_PTIM_BATTERY_VOLTAGE,
	GAUGE_PROP_ZCV,
	GAUGE_PROP_ZCV_CURRENT,
	GAUGE_PROP_PTIM_RESIST,
	GAUGE_PROP_BATTERY_VOLTAGE,
	GAUGE_PROP_BATTERY_EXIST,
	GAUGE_PROP_IS_NVRAM_FAIL_MODE,
	GAUGE_PROP_BATTERY_CURRENT,
	GAUGE_PROP_VBAT_LT_INTR_THRESHOLD,
	GAUGE_PROP_EN_LOW_VBAT_INTERRUPT,
	GAUGE_PROP_COUNT,
};

enum {
	BAT_PROP_FG_RESET,
	BAT_PROP_ENABLE_UISOC_HT_INT,
	BAT_PROP_ENABLE_UISOC_LT_INT,
	BAT_PROP_UISOC,
	BAT_PROP_INIT_DONE,
	BAT_PROP_COULOMB_INT_GAP,
	BAT_PROP_UISOC_HT_INT_GAP,
	BAT_PROP_UISOC_LT_INT_GAP,
	BAT_PROP_TEMP_TH_GAP,
	BAT_PROP_COUNT,
};

static struct mtk_battery *active_gm;
static int gauge_values[GAUGE_PROP_COUNT];
static int gauge_errors[GAUGE_PROP_COUNT];
static int gauge_reads[GAUGE_PROP_COUNT];
static int battery_values[BAT_PROP_COUNT];
static int reset_calls;
static int reset_error;
static int read_error;
static bool charger_present;
static ktime_t clock_now;
static int shutdown_seconds;

static void mock_log(const char *format, ...)
{
}

static int shutdown_event_handler(struct mtk_battery *gm)
{
	return shutdown_seconds;
}

static ktime_t ktime_get_boottime(void)
{
	return clock_now;
}

struct timespec64 ktime_to_timespec64(ktime_t value)
{
	return (struct timespec64){ value / NSEC_PER_SEC, value % NSEC_PER_SEC };
}

static ktime_t ktime_set(int64_t seconds, long nanoseconds)
{
	assert(nanoseconds >= 0 && nanoseconds < NSEC_PER_SEC);
	return seconds * NSEC_PER_SEC + nanoseconds;
}

ktime_t ktime_add(ktime_t first, ktime_t second)
{
	return first + second;
}

static void alarm_start(struct alarm *alarm, ktime_t deadline)
{
	alarm->active = true;
	alarm->deadline = deadline;
	alarm->starts++;
}

static void alarm_cancel(struct alarm *alarm)
{
	alarm->active = false;
	alarm->cancels++;
}

int gauge_get_property(int property, int *value);

static int gauge_get_int_property(int property)
{
	int value = 0;
	gauge_get_property(property, &value);
	return value;
}

int gauge_get_property(int property, int *value)
{
	assert(property >= 0 && property < GAUGE_PROP_COUNT);
	gauge_reads[property]++;
	if (read_error)
		return read_error;
	if (gauge_errors[property])
		return gauge_errors[property];
	*value = gauge_values[property];
	return 0;
}

static int battery_set_property(int property, int value)
{
	assert(property >= 0 && property < BAT_PROP_COUNT);
	battery_values[property] = value;
	if (property == BAT_PROP_UISOC)
		active_gm->ui_soc = (value + 50) / 100;
	if (property == BAT_PROP_FG_RESET) {
		reset_calls++;
		if (reset_error)
			return reset_error;
		gauge_values[GAUGE_PROP_COULOMB] = 0;
	}
	return 0;
}

int battery_reset_charge_locked(struct mtk_battery *gm)
{
	lockdep_assert_held(&gm->algo_lock);
	assert(active_gm == gm);
	return battery_set_property(BAT_PROP_FG_RESET, 0);
}

int get_ptim_vbat(void)
{
	return gauge_get_int_property(GAUGE_PROP_PTIM_BATTERY_VOLTAGE) * 10;
}

static int OCV_to_SOC_c(struct mtk_battery *gm, int voltage)
{
	assert(voltage >= 34000 && voltage <= 44000);
	return voltage - 34000;
}

static int SOC_to_OCV_c(struct mtk_battery *gm, int soc)
{
	assert(soc >= 0 && soc <= 10000);
	return soc + 34000;
}

static int OCV_to_DOD_c(struct mtk_battery *gm, int voltage)
{
	return 10000 - OCV_to_SOC_c(gm, voltage);
}

static void fgr_update_quse(struct mtk_battery *gm, int table)
{
	assert(table == 1);
	assert(gm->algo.quse_tb1 > 0);
}

static int get_charger_exist(struct mtk_battery *gm)
{
	return charger_present;
}

static int mtk_battery_get_learned_q_max(struct mtk_battery *gm)
{
	return gm->model_capacity_mah;
}

int battery_reset_charge_init_locked(struct mtk_battery *gm)
{
	int car;
	int ret = gauge_get_property(GAUGE_PROP_COULOMB, &car);

	if (ret < 0)
		return ret;
	return battery_reset_charge_locked(gm);
}
