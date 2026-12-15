/* SPDX-License-Identifier: GPL-2.0 */
/* SPDX-FileCopyrightText: 2026 The LineageOS Project */
static int gauge_writes[GAUGE_PROP_COUNT];
static int shutdown_cond;
static int temperature_now;
static int hw_info_calls;

static int gauge_set_property(int property, int value)
{
	assert(property >= 0 && property < GAUGE_PROP_COUNT);
	gauge_writes[property]++;
	gauge_values[property] = property == GAUGE_PROP_CON0_SOC ?
		value / 100 : value;
	return 0;
}

static void get_hw_info(void)
{
	hw_info_calls++;
}

static int get_shutdown_cond(struct mtk_battery *gm)
{
	return shutdown_cond;
}

static int force_get_tbat(struct mtk_battery *gm, bool update)
{
	return temperature_now;
}

static struct mtk_battery *get_mtk_battery(void)
{
	return active_gm;
}
