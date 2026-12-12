/*
 * SPDX-License-Identifier: GPL-2.0
 * SPDX-FileCopyrightText: 2026 The LineageOS Project
 */
static void reset_counters(void)
{
	g_psm_disable_calls = 0;
	g_psm_enable_calls = 0;
	g_get_free_op_calls = 0;
	g_put_act_op_calls = 0;
	g_tx_calls = 0;
	g_rx_calls = 0;
	g_warn_calls = 0;
	g_err_calls = 0;
	g_last_tx_len = 0;
	memset(g_last_tx, 0, sizeof(g_last_tx));
}

static void set_all_ready(void)
{
	gMtkWmtCtx.eDrvStatus[WMTDRV_TYPE_WMT] = DRV_STS_FUNC_ON;
	gDevWmt.state.bits = (1UL << WMT_STAT_PWR) |
			     (1UL << WMT_STAT_STP_EN) |
			     (1UL << WMT_STAT_STP_RDY);
}

int main(void)
{
	WMT_OP op = { .opId = WMT_OPID_UTC_TIME_SYNC };

#ifndef CONFIG_MTK_CONNSYS_DEDICATED_LOG_PATH
	set_all_ready();
	reset_counters();
	assert(wmt_lib_utc_time_sync() == 0);
	assert(g_psm_disable_calls == 0);
	assert(g_psm_enable_calls == 0);
	assert(g_get_free_op_calls == 0);
	assert(g_put_act_op_calls == 0);
	assert(g_warn_calls == 0);

	assert(opfunc_utc_time_sync(&op) == 0);
	assert(opfunc_utc_time_sync(NULL) == 0);
	assert(g_tx_calls == 0 && g_rx_calls == 0 && g_err_calls == 0);

	reset_counters();
	g_now_sec = 1796982565ULL;
	assert(wmt_dev_tm_temp_query() == 32);
	g_now_sec += 86401ULL;
	assert(wmt_dev_tm_temp_query() == 32);
	g_now_sec -= 100ULL;
	assert(wmt_dev_tm_temp_query() == 32);
	assert(g_psm_disable_calls == 0);
	assert(g_put_act_op_calls == 0);
	assert(g_warn_calls == 0);

	printf("PASS wmt-utc-sync Mode A (disabled)\n");
#else
	set_all_ready();
	gMtkWmtCtx.eDrvStatus[WMTDRV_TYPE_WMT] = DRV_STS_POWER_OFF;
	reset_counters();
	assert(wmt_lib_utc_time_sync() == 0);
	assert(g_psm_disable_calls == 0 && g_put_act_op_calls == 0);

	set_all_ready();
	gDevWmt.state.bits &= ~(1UL << WMT_STAT_PWR);
	reset_counters();
	assert(wmt_lib_utc_time_sync() == 0);
	assert(g_psm_disable_calls == 0 && g_put_act_op_calls == 0);

	set_all_ready();
	gDevWmt.state.bits &= ~(1UL << WMT_STAT_STP_EN);
	reset_counters();
	assert(wmt_lib_utc_time_sync() == 0);
	assert(g_psm_disable_calls == 0 && g_put_act_op_calls == 0);

	set_all_ready();
	gDevWmt.state.bits &= ~(1UL << WMT_STAT_STP_RDY);
	reset_counters();
	assert(wmt_lib_utc_time_sync() == 0);
	assert(g_psm_disable_calls == 0 && g_put_act_op_calls == 0);

	set_all_ready();
	reset_counters();
	assert(wmt_lib_utc_time_sync() == 0);
	assert(g_psm_disable_calls == 1 && g_psm_enable_calls == 1);
	assert(g_put_act_op_calls == 1);
	assert(g_tx_calls == 1 && g_rx_calls == 1 && g_warn_calls == 0);
	assert(g_last_tx_len == 13);
	assert(memcmp(&g_last_tx[5], &g_utc_sec, 4) == 0);
	assert(memcmp(&g_last_tx[9], &g_utc_usec, 4) == 0);

	reset_counters();
	gMtkWmtCtx.eDrvStatus[WMTDRV_TYPE_WMT] = DRV_STS_POWER_ON;
	assert(opfunc_utc_time_sync(&op) == 0);
	assert(g_tx_calls == 0);
	assert(opfunc_utc_time_sync(NULL) == 0);
	assert(g_tx_calls == 1 && g_rx_calls == 1);

	set_all_ready();
	reset_counters();
	g_now_sec = 1796982565ULL;
	assert(wmt_dev_tm_temp_query() == 32);
	assert(g_put_act_op_calls == 1);
	g_now_sec += 1000ULL;
	assert(wmt_dev_tm_temp_query() == 32);
	assert(g_put_act_op_calls == 1);
	g_now_sec += 86401ULL;
	assert(wmt_dev_tm_temp_query() == 32);
	assert(g_put_act_op_calls == 2);
	g_now_sec -= 100ULL;
	assert(wmt_dev_tm_temp_query() == 32);
	assert(g_put_act_op_calls == 3);

	printf("PASS wmt-utc-sync Mode B (enabled)\n");
#endif
	return 0;
}
