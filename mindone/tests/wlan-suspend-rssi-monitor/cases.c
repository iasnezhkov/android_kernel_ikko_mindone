/* SPDX-License-Identifier: GPL-2.0 */
/* SPDX-FileCopyrightText: 2026 The LineageOS Project */

int main(void)
{
	struct GLUE_INFO glue;
	struct ADAPTER ad;
	struct BSS_INFO bss0;
	struct PARAM_RSSI_MONITOR_T req;
	struct PARAM_RSSI_MONITOR_T eff;
	struct CMD_SUSPEND_MODE_SETTING sus;
	uint32_t out_len = 0;
	uint32_t rc;

	memset(&glue, 0, sizeof(glue));
	memset(&ad, 0, sizeof(ad));
	memset(&bss0, 0, sizeof(bss0));
	glue.prAdapter = &ad;
	ad.prGlueInfo = &glue;
	bss0.ucBssIndex = 0;
	bss0.fgIsInUse = TRUE;
	bss0.eConnectionState = MEDIA_STATE_CONNECTED;
	ad.aprBssInfo[0] = &bss0;
	ad.rLinkQuality.rLq[0].cRssi = -79;
	g_media_state = MEDIA_STATE_CONNECTED;
	g_send_rc = WLAN_STATUS_PENDING;

	reset_cmds();
	memset(&req, 0, sizeof(req));
	req.enable = true;
	req.min_rssi_value = -85;
	req.max_rssi_value = -78;
	rc = wlanoidRssiMonitor(&ad, &req, sizeof(req), &out_len);
	assert(rc == WLAN_STATUS_PENDING);
	assert(g_cmd_count == 1 && g_cmds[0].cid == CMD_ID_RSSI_MONITOR);
	assert(g_cmds[0].rssi.enable == true);
	assert(g_cmds[0].rssi.min_rssi_value == -85);
	assert(g_cmds[0].rssi.max_rssi_value == -78);

	reset_cmds();
	glue.fgIsInSuspendMode = TRUE;
	memset(&sus, 0, sizeof(sus));
	sus.ucBssIndex = 0;
	sus.ucEnableSuspendMode = TRUE;
	rc = wlanoidNotifyFwSuspend(&ad, &sus, sizeof(sus), &out_len);
	assert(rc == WLAN_STATUS_PENDING);
	assert(g_cmd_count == 2);
	assert(g_cmds[0].cid == CMD_ID_RSSI_MONITOR && g_cmds[0].is_oid == FALSE);
	assert(g_cmds[0].rssi.min_rssi_value == -85);
	assert(g_cmds[0].rssi.max_rssi_value == -75);
	assert(g_cmds[1].cid == CMD_ID_SET_SUSPEND_MODE && g_cmds[1].is_oid == TRUE);

	reset_cmds();
	wlanSyncRssiMonitor(&ad, TRUE);
	assert(g_cmd_count == 0);

	reset_cmds();
	ad.rLinkQuality.rLq[0].cRssi = -76;
	req.enable = true;
	req.min_rssi_value = -78;
	req.max_rssi_value = -75;
	rc = wlanoidRssiMonitor(&ad, &req, sizeof(req), &out_len);
	assert(rc == WLAN_STATUS_PENDING);
	assert(g_cmd_count == 1 && g_cmds[0].cid == CMD_ID_RSSI_MONITOR);
	assert(g_cmds[0].rssi.min_rssi_value == -80);
	assert(g_cmds[0].rssi.max_rssi_value == -72);

	reset_cmds();
	ad.fgSuspendTrafficActive = TRUE;
	wlanRefreshSuspendMode(&ad);
	assert(g_cmd_count == 2);
	assert(g_cmds[0].cid == CMD_ID_SET_SUSPEND_MODE);
	assert(g_cmds[1].cid == CMD_ID_RSSI_MONITOR);
	assert(g_cmds[1].rssi.min_rssi_value == -78);
	assert(g_cmds[1].rssi.max_rssi_value == -75);

	reset_cmds();
	ad.fgSuspendTrafficActive = FALSE;
	wlanRefreshSuspendMode(&ad);
	assert(g_cmd_count == 2);
	assert(g_cmds[1].cid == CMD_ID_RSSI_MONITOR);
	assert(g_cmds[1].rssi.min_rssi_value == -80);
	assert(g_cmds[1].rssi.max_rssi_value == -72);

	ad.fgHalLowLatencyMode = TRUE;
	wlanBuildRssiMonitorCmd(&ad, TRUE, &eff);
	assert(eff.min_rssi_value == -78 && eff.max_rssi_value == -75);
	ad.fgHalLowLatencyMode = FALSE;

	reset_cmds();
	glue.fgIsInSuspendMode = FALSE;
	sus.ucEnableSuspendMode = FALSE;
	rc = wlanoidNotifyFwSuspend(&ad, &sus, sizeof(sus), &out_len);
	assert(rc == WLAN_STATUS_PENDING);
	assert(g_cmd_count == 2);
	assert(g_cmds[0].cid == CMD_ID_RSSI_MONITOR);
	assert(g_cmds[0].rssi.min_rssi_value == -78);
	assert(g_cmds[0].rssi.max_rssi_value == -75);

	ad.fgRssiMonitorEnabled = TRUE;
	ad.cRssiMonitorMin = -75;
	ad.cRssiMonitorMax = 127;
	ad.rLinkQuality.rLq[0].cRssi = -70;
	wlanBuildRssiMonitorCmd(&ad, TRUE, &eff);
	assert(eff.min_rssi_value == -75 && eff.max_rssi_value == 127);

	ad.cRssiMonitorMin = -75;
	ad.cRssiMonitorMax = 0;
	ad.rLinkQuality.rLq[0].cRssi = -2;
	wlanBuildRssiMonitorCmd(&ad, TRUE, &eff);
	assert(eff.min_rssi_value == -75 && eff.max_rssi_value == 0);

	ad.cRssiMonitorMin = -128;
	ad.cRssiMonitorMax = -88;
	ad.rLinkQuality.rLq[0].cRssi = -90;
	wlanBuildRssiMonitorCmd(&ad, TRUE, &eff);
	assert(eff.min_rssi_value == -128 && eff.max_rssi_value == -86);

	ad.cRssiMonitorMin = -121;
	ad.cRssiMonitorMax = -90;
	ad.rLinkQuality.rLq[0].cRssi = -120;
	wlanBuildRssiMonitorCmd(&ad, TRUE, &eff);
	assert(eff.min_rssi_value == -121 && eff.max_rssi_value == -90);

	ad.cRssiMonitorMin = -20;
	ad.cRssiMonitorMax = -5;
	ad.rLinkQuality.rLq[0].cRssi = -3;
	wlanBuildRssiMonitorCmd(&ad, TRUE, &eff);
	assert(eff.min_rssi_value == -20 && eff.max_rssi_value == -1);

	ad.cRssiMonitorMin = -119;
	ad.cRssiMonitorMax = -90;
	ad.rLinkQuality.rLq[0].cRssi = -118;
	wlanBuildRssiMonitorCmd(&ad, TRUE, &eff);
	assert(eff.min_rssi_value == -120 && eff.max_rssi_value == -90);

	ad.cRssiMonitorMin = -78;
	ad.cRssiMonitorMax = -75;
	ad.rLinkQuality.rLq[0].cRssi = 0;
	wlanBuildRssiMonitorCmd(&ad, TRUE, &eff);
	assert(eff.min_rssi_value == -78 && eff.max_rssi_value == -75);

	reset_cmds();
	wlanResetRssiMonitorState(&ad);
	wlanSyncRssiMonitor(&ad, TRUE);
	assert(g_cmd_count == 0);

	ad.fgRssiMonitorEnabled = TRUE;
	g_media_state = MEDIA_STATE_DISCONNECTED;
	reset_cmds();
	wlanSyncRssiMonitor(&ad, TRUE);
	assert(g_cmd_count == 0);

	req.enable = true;
	rc = wlanoidRssiMonitor(&ad, &req, sizeof(req), &out_len);
	assert(rc == WLAN_STATUS_ADAPTER_NOT_READY);
	assert(ad.fgRssiMonitorEnabled == FALSE);
	assert(g_cmd_count == 0);

	req.enable = false;
	rc = wlanoidRssiMonitor(&ad, &req, sizeof(req), &out_len);
	assert(rc == WLAN_STATUS_ADAPTER_NOT_READY);
	assert(g_cmd_count == 1 && g_cmds[0].cid == CMD_ID_RSSI_MONITOR);
	assert(g_cmds[0].rssi.enable == false && g_cmds[0].is_oid == FALSE);

	printf("PASS wlan-suspend-rssi-monitor candidate (17 cases)\n");
	return 0;
}
