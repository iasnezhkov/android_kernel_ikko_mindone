/*
 * SPDX-License-Identifier: GPL-2.0
 * SPDX-FileCopyrightText: 2026 The LineageOS Project
 */
static void reset_log(void)
{
	g_last_log[0] = '\0';
	g_last_pr_info[0] = '\0';
	g_log_count = 0;
	g_warn_count = 0;
	g_mem8_count = 0;
	g_standalone_mode = 0;
	g_trace_calls = 0;
}

static void build_ipv4_rfb(uint8_t *buf, struct SW_RFB *rfb)
{
	struct HW_MAC_RX_DESC *desc = (struct HW_MAC_RX_DESC *)buf;
	uint8_t *eth = buf + sizeof(*desc);

	memset(buf, 0, 128);
	desc->u2RxByteCount = (uint16_t)(sizeof(*desc) + ETH_HLEN + 20);
	desc->ucHdrTran = 1;
	eth[ETH_TYPE_LEN_OFFSET] = 0x08;
	eth[ETH_TYPE_LEN_OFFSET + 1] = 0x00;
	eth[ETH_HLEN + 4] = 0x34;
	eth[ETH_HLEN + 5] = 0x12;
	eth[ETH_HLEN + 12] = 172;
	eth[ETH_HLEN + 13] = 253;
	eth[ETH_HLEN + 14] = 1;
	eth[ETH_HLEN + 15] = 188;

	memset(rfb, 0, sizeof(*rfb));
	rfb->prRxStatus = desc;
	rfb->pucRecvBuff = buf;
	rfb->ucPacketType = RX_PKT_TYPE_RX_DATA;
}

static void build_ext_event_rfb(uint8_t *buf, struct SW_RFB *rfb,
				uint8_t eid, uint8_t ext_eid, uint16_t pkt_len)
{
	struct HW_MAC_RX_DESC *desc = (struct HW_MAC_RX_DESC *)buf;
	struct WIFI_EVENT *ev = (struct WIFI_EVENT *)(buf + sizeof(*desc));

	memset(buf, 0, 128);
	desc->u2RxByteCount = pkt_len;
	desc->u2SwPktType = RXM_RXD_PKT_TYPE_SW_EVENT;
	ev->ucEID = eid;
	ev->ucExtenEID = ext_eid;

	memset(rfb, 0, sizeof(*rfb));
	rfb->prRxStatus = desc;
	rfb->pucRecvBuff = buf;
	rfb->ucPacketType = RX_PKT_TYPE_SW_DEFINED;
}

int main(void)
{
	struct RX_DESC_OPS_T rx_ops = {
		.nic_rxd_get_rx_byte_count = stub_get_rx_byte_count,
		.nic_rxd_check_wakeup_reason = nic_rxd_v1_check_wakeup_reason,
	};
	struct mt66xx_chip_info ci = {
		.rxd_size = (unsigned int)sizeof(struct HW_MAC_RX_DESC),
		.u2RxSwPktBitMap = RXM_RXD_PKT_TYPE_SW_BITMAP,
		.u2RxSwPktEvent = RXM_RXD_PKT_TYPE_SW_EVENT,
		.prRxDescOps = &rx_ops,
	};
	struct ADAPTER a;
	struct SW_RFB rfb1, rfb2;
	uint8_t buf1[128], buf2[128];
	struct HW_MAC_RX_DESC *desc;
	struct WLAN_MAC_HEADER *mac;
	u_int8_t fgWakeupPending;
	char long_msg[200];

	memset(&a, 0, sizeof(a));
	a.chip_info = &ci;

	reset_log();
	build_ipv4_rfb(buf1, &rfb1);
	nic_rxd_v1_check_wakeup_reason(&a, &rfb1);
	assert(g_log_count == 1);
	assert(g_warn_count == 0);
	assert(strstr(g_last_log, "IP Pkt [172.253.1.188,IPID:0x1234] wakeup host\n") != NULL);
	assert(g_last_log[strlen(g_last_log) - 1] == '\n');

	reset_log();
	memset(buf1, 0, sizeof(buf1));
	desc = (struct HW_MAC_RX_DESC *)buf1;
	desc->u2RxByteCount = (uint16_t)(sizeof(*desc) + sizeof(struct WLAN_MAC_HEADER));
	desc->ucHdrTran = 0;
	mac = (struct WLAN_MAC_HEADER *)(buf1 + sizeof(*desc));
	mac->u2FrameCtrl = 0x00c8;
	mac->aucAddr2[0] = 0x16;
	mac->aucAddr2[1] = 0x11;
	mac->aucAddr2[2] = 0x5d;
	mac->aucAddr2[3] = 0x94;
	mac->aucAddr2[4] = 0x9f;
	mac->aucAddr2[5] = 0x72;
	memset(&rfb1, 0, sizeof(rfb1));
	rfb1.prRxStatus = desc;
	rfb1.pucRecvBuff = buf1;
	rfb1.ucPacketType = RX_PKT_TYPE_RX_DATA;
	nic_rxd_v1_check_wakeup_reason(&a, &rfb1);
	assert(g_log_count == 1);
	assert(g_warn_count == 0);
	assert(g_mem8_count == 0);
	assert(strstr(g_last_log, "802.11 frame fc=0x00c8 len=24 wakeup host\n") != NULL);

	reset_log();
	desc->u2RxByteCount = (uint16_t)(sizeof(*desc) + 14);
	nic_rxd_v1_check_wakeup_reason(&a, &rfb1);
	assert(g_log_count == 1);
	assert(g_warn_count == 0);
	assert(strstr(g_last_log, "802.11 short frame len=14 wakeup host\n") != NULL);

	reset_log();
	desc->u2RxByteCount = (uint16_t)(sizeof(*desc) + sizeof(struct WLAN_MAC_HEADER));
	desc->u2StatusFlag = RXS_DW2_RX_nDATA_VALUE;
	mac->u2FrameCtrl = MAC_FRAME_BLOCK_ACK_REQ;
	rfb1.u2SSN = 7;
	rfb1.ucTid = 3;
	nic_rxd_v1_check_wakeup_reason(&a, &rfb1);
	assert(g_log_count == 1);
	assert(g_warn_count == 0);
	assert(strstr(g_last_log, "BAR frame[SSN:7,TID:3] wakeup host\n") != NULL);

	reset_log();
	build_ext_event_rfb(buf1, &rfb1, EVENT_ID_LAYER_0_EXT_MAGIC_NUM,
			    EXT_EVENT_ID_MAX_AMSDU_LENGTH_UPDATE,
			    (uint16_t)(sizeof(struct HW_MAC_RX_DESC) + sizeof(struct WIFI_EVENT)));
	build_ipv4_rfb(buf2, &rfb2);
	fgWakeupPending = FALSE;
	set_bit(SUSPEND_FLAG_FOR_WAKEUP_REASON, &a.ulSuspendFlag);
	nicRxHandleWakeupReason(&a, &rfb1, TRUE, &fgWakeupPending);
	assert(fgWakeupPending == TRUE);
	assert(g_log_count == 0);
	assert((a.ulSuspendFlag & BIT(SUSPEND_FLAG_FOR_WAKEUP_REASON)) == 0);
	nicRxHandleWakeupReason(&a, &rfb2, FALSE, &fgWakeupPending);
	assert(fgWakeupPending == FALSE);
	assert(g_log_count == 1);
	assert(strstr(g_last_log, "IP Pkt [172.253.1.188,IPID:0x1234] wakeup host\n") != NULL);
	assert((a.ulSuspendFlag & BIT(SUSPEND_FLAG_FOR_WAKEUP_REASON)) == 0);

	reset_log();
	build_ext_event_rfb(buf1, &rfb1, EVENT_ID_LAYER_0_EXT_MAGIC_NUM,
			    EXT_EVENT_ID_MAX_AMSDU_LENGTH_UPDATE,
			    (uint16_t)(sizeof(struct HW_MAC_RX_DESC) + sizeof(struct WIFI_EVENT)));
	fgWakeupPending = FALSE;
	set_bit(SUSPEND_FLAG_FOR_WAKEUP_REASON, &a.ulSuspendFlag);
	nicRxHandleWakeupReason(&a, &rfb1, FALSE, &fgWakeupPending);
	assert(fgWakeupPending == FALSE);
	assert(g_log_count == 1);
	assert(strstr(g_last_log, "Event 0xed ext 0x4c wakeup host\n") != NULL);
	assert((a.ulSuspendFlag & BIT(SUSPEND_FLAG_FOR_WAKEUP_REASON)) == 0);

	assert(offsetof(struct WIFI_EVENT, ucExtenEID) == 8);
	build_ext_event_rfb(buf1, &rfb1, EVENT_ID_LAYER_0_EXT_MAGIC_NUM,
			    EXT_EVENT_ID_MAX_AMSDU_LENGTH_UPDATE,
			    (uint16_t)(sizeof(struct HW_MAC_RX_DESC) + 8));
	assert(nicRxIsDeferredWakeupEvent(&a, &rfb1) == FALSE);
	build_ext_event_rfb(buf1, &rfb1, EVENT_ID_LAYER_0_EXT_MAGIC_NUM,
			    EXT_EVENT_ID_MAX_AMSDU_LENGTH_UPDATE,
			    (uint16_t)(sizeof(struct HW_MAC_RX_DESC) + 9));
	assert(nicRxIsDeferredWakeupEvent(&a, &rfb1) == TRUE);
	build_ext_event_rfb(buf1, &rfb1, EVENT_ID_LAYER_0_EXT_MAGIC_NUM,
			    EXT_EVENT_ID_MAX_AMSDU_LENGTH_UPDATE,
			    (uint16_t)(CFG_RX_MAX_PKT_SIZE + 1));
	assert(nicRxIsDeferredWakeupEvent(&a, &rfb1) == FALSE);

	reset_log();
	kalPrintLog("no newline %d", 42);
	assert(strcmp(g_last_pr_info, "[wlan]no newline 42\n") == 0);

	reset_log();
	kalPrintLog("has newline %d\n", 7);
	assert(strcmp(g_last_pr_info, "[wlan]has newline 7\n") == 0);

	reset_log();
	kalPrintLog("%s", "");
	assert(strcmp(g_last_pr_info, "[wlan]\n") == 0);

	reset_log();
	g_standalone_mode = 1;
	kalPrintLog("%s", "");
	assert(g_trace_calls == 0);
	kalPrintLog("trace line\n");
	assert(g_trace_calls == 1);

	reset_log();
	memset(long_msg, 'A', sizeof(long_msg) - 1);
	long_msg[sizeof(long_msg) - 1] = '\0';
	kalPrintLog("%s\n", long_msg);
	assert(strlen(g_last_pr_info) > 0);
	assert(g_last_pr_info[strlen(g_last_pr_info) - 1] == '\n');

	printf("PASS wlan-wakeup-reason (13 cases)\n");
	return 0;
}
