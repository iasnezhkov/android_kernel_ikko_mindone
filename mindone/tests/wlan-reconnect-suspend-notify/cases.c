/*
 * SPDX-License-Identifier: GPL-2.0
 * SPDX-FileCopyrightText: 2026 The LineageOS Project
 */
static void setup_bss(struct ADAPTER *a, struct GLUE_INFO *g, struct BSS_INFO *b,
		      struct mt66xx_chip_info *ci)
{
	memset(a, 0, sizeof(*a));
	memset(g, 0, sizeof(*g));
	memset(b, 0, sizeof(*b));
	memset(ci, 0, sizeof(*ci));
	ci->rxd_size = sizeof(struct HW_MAC_RX_DESC);
	a->ucHwBssIdNum = 2;
	a->prGlueInfo = g;
	a->chip_info = ci;
	a->aprBssInfo[0] = b;
	a->rWifiVar.ucHostMaxMdtim = 9;
	b->ucBssIndex = 0;
	b->eNetworkType = NETWORK_TYPE_AIS;
	b->eCurrentOPMode = OP_MODE_INFRASTRUCTURE;
	b->eConnectionState = MEDIA_STATE_CONNECTED;
	b->ucDTIMPeriod = 1;
	b->u2BeaconInterval = 100;
	g_cmd_count = 0;
	g_pm_conn_rc = WLAN_STATUS_PENDING;
	g_action_logged = 0;
}

int main(void)
{
	struct ADAPTER a;
	struct GLUE_INFO g;
	struct BSS_INFO b;
	struct mt66xx_chip_info ci;
	size_t body_len;

	setup_bss(&a, &g, &b, &ci);
	g.fgIsInSuspendMode = FALSE;
	assert(nicPmIndicateBssConnected(&a, 0) == WLAN_STATUS_PENDING);
	assert(g_cmd_count == 1);
	assert(g_cmds[0].cid == CMD_ID_INDICATE_PM_BSS_CONNECTED);

	setup_bss(&a, &g, &b, &ci);
	g.fgIsInSuspendMode = TRUE;
	assert(nicPmIndicateBssConnected(&a, 0) == WLAN_STATUS_PENDING);
	assert(g_cmd_count == 2);
	assert(g_cmds[0].cid == CMD_ID_INDICATE_PM_BSS_CONNECTED);
	assert(g_cmds[1].cid == CMD_ID_SET_SUSPEND_MODE);
	assert(g_cmds[1].is_oid == FALSE);
	assert(g_cmds[1].sus.ucBssIndex == 0);
	assert(g_cmds[1].sus.ucEnableSuspendMode == TRUE);
	assert(g_cmds[1].sus.ucMdtim == 9);

	setup_bss(&a, &g, &b, &ci);
	g.fgIsInSuspendMode = TRUE;
	b.fgBssMaxIdlePeriodPresent = TRUE;
	b.u2BssMaxIdlePeriod = 1;
	b.ucDTIMPeriod = 3;
	b.u2BeaconInterval = 100;
	assert(nicPmIndicateBssConnected(&a, 0) == WLAN_STATUS_PENDING);
	assert(g_cmd_count == 2);
	assert(g_cmds[1].sus.ucMdtim == 3);

	setup_bss(&a, &g, &b, &ci);
	g.fgIsInSuspendMode = TRUE;
	b.eNetworkType = NETWORK_TYPE_P2P;
	assert(nicPmIndicateBssConnected(&a, 0) == WLAN_STATUS_PENDING);
	assert(g_cmd_count == 1);

	setup_bss(&a, &g, &b, &ci);
	g.fgIsInSuspendMode = TRUE;
	b.eCurrentOPMode = OP_MODE_IBSS;
	assert(nicPmIndicateBssConnected(&a, 0) == WLAN_STATUS_PENDING);
	assert(g_cmd_count == 1);

	setup_bss(&a, &g, &b, &ci);
	g.fgIsInSuspendMode = TRUE;
	g_pm_conn_rc = WLAN_STATUS_FAILURE;
	assert(nicPmIndicateBssConnected(&a, 0) == WLAN_STATUS_FAILURE);
	assert(g_cmd_count == 1);

	{
		struct CMD_SUSPEND_MODE_SETTING cmd;

		setup_bss(&a, &g, &b, &ci);
		a.fgHalLowLatencyMode = TRUE;
		wlanBuildSuspendModeCmd(&a, 0, TRUE, &cmd);
		assert(cmd.ucEnableSuspendMode == TRUE);
		assert(cmd.ucMdtim == 1);

		setup_bss(&a, &g, &b, &ci);
		a.fgEnLowLatencyMode = TRUE;
		wlanBuildSuspendModeCmd(&a, 0, TRUE, &cmd);
		assert(cmd.ucMdtim == 1);

		setup_bss(&a, &g, &b, &ci);
		a.fgSuspendTrafficActive = TRUE;
		wlanBuildSuspendModeCmd(&a, 0, TRUE, &cmd);
		assert(cmd.ucMdtim == 1);
		assert(a.fgSuspendTrafficActive == TRUE);

		wlanBuildSuspendModeCmd(&a, 0, FALSE, &cmd);
		assert(cmd.ucEnableSuspendMode == FALSE);
		assert(cmd.ucMdtim == 1);
		assert(a.fgSuspendTrafficActive == TRUE);

		setup_bss(&a, &g, &b, &ci);
		wlanBuildSuspendModeCmd(&a, 0, TRUE, &cmd);
		assert(cmd.ucMdtim == 9);
		assert(a.fgSuspendTrafficActive == FALSE);
	}

	setup_bss(&a, &g, &b, &ci);
	for (body_len = 0; body_len <= 64; body_len++) {
		size_t total = sizeof(struct HW_MAC_RX_DESC) + body_len;
		uint8_t *buf = calloc(1, total);
		struct HW_MAC_RX_DESC *rxd = (struct HW_MAC_RX_DESC *)buf;
		struct SW_RFB rfb;

		assert(buf != NULL);
		rxd->u2RxByteCount = (uint16_t)total;
		rxd->u2SwPktType = RXM_RXD_PKT_TYPE_SW_FRAME;
		if (body_len >= 2) {
			uint16_t fc = MAC_FRAME_ACTION;
			memcpy(buf + sizeof(*rxd), &fc, sizeof(fc));
		}
		if (body_len >= offsetof(struct WLAN_ACTION_FRAME, ucActionDetails)) {
			struct WLAN_ACTION_FRAME *af =
				(struct WLAN_ACTION_FRAME *)(buf + sizeof(*rxd));
			af->ucCategory = 0x04;
			af->ucAction = 0x09;
		}
		memset(&rfb, 0, sizeof(rfb));
		rfb.prRxStatus = buf;
		rfb.pucRecvBuff = buf;
		rfb.ucPacketType = RX_PKT_TYPE_SW_DEFINED;
		g_action_logged = 0;
		nic_rxd_v1_check_wakeup_reason(&a, &rfb);
		if (body_len >= offsetof(struct WLAN_ACTION_FRAME, ucActionDetails))
			assert(g_action_logged == 1);
		else
			assert(g_action_logged == 0);
		free(buf);
	}

	printf("PASS wlan-reconnect-suspend-notify (6 reconnect + 65 fuzz lengths)\n");
	return 0;
}
