/*
 * SPDX-License-Identifier: GPL-2.0
 * SPDX-FileCopyrightText: 2026 The LineageOS Project
 */
static void reset_env(struct wiphy *w, struct GLUE_INFO *g, struct ADAPTER *a,
		      struct mt66xx_chip_info *ci, struct BUS_INFO *bi)
{
	memset(w, 0, sizeof(*w));
	memset(g, 0, sizeof(*g));
	memset(a, 0, sizeof(*a));
	memset(ci, 0, sizeof(*ci));
	memset(bi, 0, sizeof(*bi));
	bi->setDummyReg = stub_set_dummy_reg;
	ci->bus_info = bi;
	a->chip_info = ci;
	a->prGlueInfo = g;
	a->u4HostStatusEmiOffset = 0x703dfffc;
	g->prAdapter = a;
	g->hif_thread = (void *)0x1234;
	g->u4ReadyFlag = 1;
	w->priv = g;
	g_active_glue = g;
	g_halt_locked = 0;
	g_halted = 0;
	g_resetting = 0;
	g_mb_calls = 0;
	g_emi_calls = 0;
	g_emi_last = 0;
	g_ioctl_calls = 0;
	g_wake_hif_calls = 0;
	g_usleep_calls = 0;
	g_timeout_wl_calls = 0;
	g_lp_own_set_calls = 0;
	g_dummy_reg_calls = 0;
	g_tx_pending = 0;
	g_ist_status = WLAN_STATUS_NOT_INDICATING;
	g_hif_auto_complete = 0;
	g_hif_inject_busy_after = 0;
	g_clear_token_after = 0;
	g_clear_tx_after = 0;
	g_hif_skip_fw_own_once = 0;
}

int main(void)
{
	struct wiphy w;
	struct GLUE_INFO g;
	struct ADAPTER a;
	struct mt66xx_chip_info ci;
	struct BUS_INFO bi;
	struct BSS_DESC bss = { .id = 1 };

	reset_env(&w, &g, &a, &ci, &bi);
	assert(mtk_cfg80211_resume(&w) == 0);
	assert(g_ioctl_calls == 0);
	assert(g_mb_calls == 1);
	assert(g_emi_calls == 1 && g_emi_last == FALSE);

	reset_env(&w, &g, &a, &ci, &bi);
	a.rWifiVar.rScanInfo.fgSchedScanning = TRUE;
	assert(mtk_cfg80211_resume(&w) == 0);
	assert(g_ioctl_calls == 1);
	assert(g_emi_calls == 1 && g_emi_last == FALSE);

	reset_env(&w, &g, &a, &ci, &bi);
	a.rWifiVar.rScanInfo.rSchedScanParam.aprPendingBssDescToInd[0] = &bss;
	assert(mtk_cfg80211_resume(&w) == 0);
	assert(g_ioctl_calls == 1);
	assert(g_emi_calls == 1 && g_emi_last == FALSE);

	reset_env(&w, &g, &a, &ci, &bi);
	a.fgIsFwOwn = TRUE;
	assert(mtk_cfg80211_suspend(&w, NULL) == 0);
	assert(g_wake_hif_calls == 0);
	assert((g.ulFlag & GLUE_FLAG_HIF_FW_OWN) == 0);

	reset_env(&w, &g, &a, &ci, &bi);
	g_hif_auto_complete = 1;
	assert(mtk_cfg80211_suspend(&w, NULL) == 0);
	assert(g_wake_hif_calls == 1);
	assert((g.ulFlag & GLUE_FLAG_HIF_FW_OWN) != 0);
	assert(g_usleep_calls == 0);
	assert(g_timeout_wl_calls == 0);

	reset_env(&w, &g, &a, &ci, &bi);
	g_hif_inject_busy_after = GLUE_FLAG_INT;
	assert(mtk_cfg80211_suspend(&w, NULL) == 0);
	assert(g_wake_hif_calls == 1);
	assert(g_usleep_calls == 2);

	reset_env(&w, &g, &a, &ci, &bi);
	a.u4PwrCtrlBlockCnt = 1;
	assert(mtk_cfg80211_suspend(&w, NULL) == 0);
	assert(g_wake_hif_calls == 0);

	reset_env(&w, &g, &a, &ci, &bi);
	g_tx_pending = 1;
	assert(mtk_cfg80211_suspend(&w, NULL) == 0);
	assert(g_wake_hif_calls == 0);

	reset_env(&w, &g, &a, &ci, &bi);
	a.rPendingCmdQueue.u4NumElem = 1;
	assert(mtk_cfg80211_suspend(&w, NULL) == 0);
	assert(g_wake_hif_calls == 0);

	reset_env(&w, &g, &a, &ci, &bi);
	a.rTxCmdQueue.u4NumElem = 1;
	assert(mtk_cfg80211_suspend(&w, NULL) == 0);
	assert(g_wake_hif_calls == 0);

	reset_env(&w, &g, &a, &ci, &bi);
	g_resetting = 1;
	assert(mtk_cfg80211_suspend(&w, NULL) == 0);
	assert(g_wake_hif_calls == 0);

	reset_env(&w, &g, &a, &ci, &bi);
	g.ulFlag = GLUE_FLAG_NOTIFY_MD_CRASH;
	assert(mtk_cfg80211_suspend(&w, NULL) == 0);
	assert(g_wake_hif_calls == 0);

	reset_env(&w, &g, &a, &ci, &bi);
	g.ulFlag = GLUE_FLAG_HIF_TX_CMD;
	assert(mtk_cfg80211_suspend(&w, NULL) == 0);
	assert(g_wake_hif_calls == 0);

	reset_env(&w, &g, &a, &ci, &bi);
	g.rHifInfo.fgIsPowerOff = true;
	assert(mtk_cfg80211_suspend(&w, NULL) == 0);
	assert(g_wake_hif_calls == 0);

	reset_env(&w, &g, &a, &ci, &bi);
	a.u4PwrCtrlBlockCnt = 1;
	a.fgWiFiInSleepyState = TRUE;
	g_ist_status = WLAN_STATUS_SUCCESS;
	halSetFWOwn(&a, FALSE);
	assert(a.fgIsFwOwn == FALSE);
	assert(g_lp_own_set_calls == 0);

	reset_env(&w, &g, &a, &ci, &bi);
	a.u4PwrCtrlBlockCnt = 1;
	a.fgWiFiInSleepyState = TRUE;
	g_ist_status = WLAN_STATUS_NOT_INDICATING;
	halSetFWOwn(&a, FALSE);
	assert(a.fgIsFwOwn == TRUE);
	assert(g_lp_own_set_calls == 1);
	assert(g_dummy_reg_calls == 1);

	reset_env(&w, &g, &a, &ci, &bi);
	g_hif_auto_complete = 1;
	g.rHifInfo.rTokenInfo.u4UsedCnt = 1;
	g_clear_token_after = 3;
	assert(mtk_cfg80211_suspend(&w, NULL) == 0);
	assert(g_usleep_calls == 3);
	assert(g_wake_hif_calls == 1);
	assert(a.fgIsFwOwn == TRUE);

	reset_env(&w, &g, &a, &ci, &bi);
	g_hif_auto_complete = 1;
	g_tx_pending = 1;
	g_clear_tx_after = 2;
	assert(mtk_cfg80211_suspend(&w, NULL) == 0);
	assert(g_usleep_calls == 2);
	assert(g_wake_hif_calls == 1);
	assert(a.fgIsFwOwn == TRUE);

	reset_env(&w, &g, &a, &ci, &bi);
	g_hif_auto_complete = 1;
	g.rHifInfo.rTokenInfo.u4UsedCnt = 1;
	assert(mtk_cfg80211_suspend(&w, NULL) == 0);
	assert(g_usleep_calls == 15);
	assert(g_wake_hif_calls == 1);
	assert(a.fgIsFwOwn == TRUE);

	reset_env(&w, &g, &a, &ci, &bi);
	g_hif_auto_complete = 1;
	assert(mtk_axi_suspend_late(NULL) == 0);
	assert(g_wake_hif_calls == 1);
	assert(a.fgIsFwOwn == TRUE);

	reset_env(&w, &g, &a, &ci, &bi);
	a.fgIsFwOwn = TRUE;
	assert(mtk_axi_suspend_late(NULL) == 0);
	assert(g_wake_hif_calls == 0);

	reset_env(&w, &g, &a, &ci, &bi);
	g_hif_auto_complete = 1;
	g_hif_skip_fw_own_once = 1;
	assert(mtk_cfg80211_suspend(&w, NULL) == 0);
	assert(g_wake_hif_calls == 2);
	assert(a.fgIsFwOwn == TRUE);

	printf("PASS wlan-suspend-fw-own (22 cases)\n");
	return 0;
}
