/*
 * SPDX-License-Identifier: GPL-2.0
 * SPDX-FileCopyrightText: 2026 The LineageOS Project
 */
#include <assert.h>
#include <stddef.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

typedef uint8_t u_int8_t;

#define IN
#define OUT
#define TRUE 1
#define FALSE 0
#define BIT(n) (1U << (n))
#define ASSERT(x) assert(x)
#define READ_ONCE(x) (*(volatile typeof(x) *)&(x))
#define __KAL_ATTRIB_PACKED__ __attribute__((packed))

#define MAC_ADDR_LEN 6
#define ETH_HLEN 14
#define ETH_TYPE_LEN_OFFSET 12
#define ARP_SENDER_IP_OFFSET 14
#define ARP_PRO_REQ 1
#define ETH_P_IPV4 0x0800
#define ETH_P_ARP 0x0806
#define ETH_P_IPV6 0x86DD
#define ETH_P_1X 0x888E
#define ETH_P_PRE_1X 0x88C7
#define ETH_P_AARP 0x80F3
#define ETH_P_IPX 0x8137
#define CFG_SUPPORT_WAPI 0
#define CFG_SUPPORT_WAKEUP_STATISTICS 0
#define CFG_ENABLE_WIFI_DIRECT 0
#define CFG_SUPPORT_LOWLATENCY_MODE 1
#define CFG_RX_MAX_PKT_SIZE 2048
#define BSS_DEFAULT_NUM 4
#define SCAN_SPLIT_PACKETS_THRESHOLD 30

#define WLAN_STATUS_SUCCESS 0U
#define WLAN_STATUS_PENDING 0x00000103U
#define WLAN_STATUS_FAILURE 1U

#define NETWORK_TYPE_AIS 0
#define NETWORK_TYPE_P2P 1
#define OP_MODE_INFRASTRUCTURE 0
#define OP_MODE_IBSS 1
#define MEDIA_STATE_DISCONNECTED 0
#define MEDIA_STATE_CONNECTED 1

#define CMD_ID_INDICATE_PM_BSS_CONNECTED 0x41
#define CMD_ID_SET_SUSPEND_MODE 0x58

#define RX_PKT_TYPE_RX_DATA 2
#define RX_PKT_TYPE_SW_DEFINED 7
#define RXM_RXD_PKT_TYPE_SW_BITMAP 0x3800
#define RXM_RXD_PKT_TYPE_SW_EVENT 0x3800
#define RXM_RXD_PKT_TYPE_SW_FRAME 0x3000
#define RX_GROUP_VLD_1 0
#define RX_GROUP_VLD_2 1
#define RX_GROUP_VLD_3 2
#define RX_GROUP_VLD_4 3
#define RXS_DW2_RX_nERR_BITMAP 0x1
#define RXS_DW2_RX_nDATA_BITMAP 0x2
#define RXS_DW2_RX_nDATA_VALUE 0x2

#define EVENT_ID_LAYER_0_EXT_MAGIC_NUM 0xED
#define MASK_FRAME_TYPE 0x00FC
#define MASK_FC_SUBTYPE 0x00F0
#define OFFSET_OF_FC_SUBTYPE 4
#define MAC_FRAME_TYPE_MGT 0x0000
#define MAC_FRAME_DEAUTH (MAC_FRAME_TYPE_MGT | 0x00C0)
#define MAC_FRAME_DISASSOC (MAC_FRAME_TYPE_MGT | 0x00A0)
#define MAC_FRAME_ACTION (MAC_FRAME_TYPE_MGT | 0x00D0)
#define MAC_FRAME_BLOCK_ACK_REQ 0x0084

#define IPV4STR "%u.%u.%u.%u"
#define IPV4TOSTR(p) (p)[0], (p)[1], (p)[2], (p)[3]
#define MACSTR "%02x:%02x:%02x:%02x:%02x:%02x"
#define MAC2STR(a) (a)[0], (a)[1], (a)[2], (a)[3], (a)[4], (a)[5]

#define kalMemZero(p, n) memset((p), 0, (n))
#define DBGLOG_MEM8(mod, lvl, buf, len) ((void)(buf), (void)(len))

static int g_action_logged;

#define DBGLOG(mod, lvl, fmt, ...) \
	do { \
		if (strstr((fmt), "MGMT action DA[")) \
			g_action_logged++; \
	} while (0)

struct HW_MAC_RX_DESC {
	uint16_t u2RxByteCount;
	uint16_t u2StatusFlag;
	uint16_t u2SwPktType;
	uint8_t ucHeaderOffset;
	uint8_t ucOfld;
	uint8_t fgHdrTran;
	uint8_t fgLlcMis;
};

struct HW_MAC_RX_STS_GROUP_1 { uint8_t pad[16]; };
struct HW_MAC_RX_STS_GROUP_2 { uint8_t pad[8]; };
struct HW_MAC_RX_STS_GROUP_3 { uint8_t pad[16]; };
struct HW_MAC_RX_STS_GROUP_4 { uint8_t pad[16]; };

#define HAL_RX_STATUS_GET_RX_BYTE_CNT(p) ((p)->u2RxByteCount)
#define HAL_RX_STATUS_GET_HEADER_OFFSET(p) ((p)->ucHeaderOffset)
#define HAL_RX_STATUS_GET_GROUP_VLD(p) (0)
#define NIC_RX_GET_U2_SW_PKT_TYPE(p) (((struct HW_MAC_RX_DESC *)(p))->u2SwPktType)
#define HAL_RX_STATUS_GET_OFLD(p) ((p)->ucOfld)
#define HAL_RX_STATUS_IS_HEADER_TRAN(p) ((p)->fgHdrTran)
#define HAL_RX_STATUS_IS_LLC_MIS(p) ((p)->fgLlcMis)

struct WIFI_EVENT {
	uint8_t ucEID;
	uint8_t ucExtenEID;
};

struct WLAN_MAC_HEADER {
	uint16_t u2FrameCtrl;
	uint16_t u2DurationID;
	uint8_t aucAddr1[MAC_ADDR_LEN];
	uint8_t aucAddr2[MAC_ADDR_LEN];
	uint8_t aucAddr3[MAC_ADDR_LEN];
	uint16_t u2SeqCtrl;
} __KAL_ATTRIB_PACKED__;

struct WLAN_MAC_MGMT_HEADER {
	uint16_t u2FrameCtrl;
	uint16_t u2DurationID;
	uint8_t aucDestAddr[MAC_ADDR_LEN];
	uint8_t aucSrcAddr[MAC_ADDR_LEN];
	uint8_t aucBSSID[MAC_ADDR_LEN];
	uint16_t u2SeqCtrl;
} __KAL_ATTRIB_PACKED__;

struct WLAN_DEAUTH_FRAME {
	uint16_t u2FrameCtrl;
	uint16_t u2DurationID;
	uint8_t aucDestAddr[MAC_ADDR_LEN];
	uint8_t aucSrcAddr[MAC_ADDR_LEN];
	uint8_t aucBSSID[MAC_ADDR_LEN];
	uint16_t u2SeqCtrl;
	uint16_t u2ReasonCode;
	uint8_t aucInfoElem[1];
} __KAL_ATTRIB_PACKED__;

struct WLAN_ACTION_FRAME {
	uint16_t u2FrameCtrl;
	uint16_t u2DurationID;
	uint8_t aucDestAddr[MAC_ADDR_LEN];
	uint8_t aucSrcAddr[MAC_ADDR_LEN];
	uint8_t aucBSSID[MAC_ADDR_LEN];
	uint16_t u2SeqCtrl;
	uint8_t ucCategory;
	uint8_t ucAction;
	uint8_t ucActionDetails[1];
} __KAL_ATTRIB_PACKED__;

struct SW_RFB {
	void *prRxStatus;
	uint8_t *pucRecvBuff;
	uint8_t ucPacketType;
	uint8_t ucGroupVLD;
	uint16_t u2SSN;
	uint8_t ucTid;
};

struct CMD_INDICATE_PM_BSS_CONNECTED {
	uint8_t ucBssIndex;
	uint8_t ucDtimPeriod;
	uint16_t u2AssocId;
	uint16_t u2BeaconInterval;
	uint16_t u2AtimWindow;
	uint8_t ucBmpDeliveryAC;
	uint8_t ucBmpTriggerAC;
	uint8_t fgIsUapsdConnection;
};

struct CMD_SUSPEND_MODE_SETTING {
	uint8_t ucBssIndex;
	uint8_t ucEnableSuspendMode;
	uint8_t ucMdtim;
	uint8_t aucReserved[1];
};

struct PM_PROFILE_SETUP_INFO {
	uint8_t ucBmpDeliveryAC;
	uint8_t ucBmpTriggerAC;
};

struct STA_RECORD {
	uint8_t fgIsUapsdSupported;
};

struct BSS_INFO {
	uint8_t ucBssIndex;
	uint8_t eNetworkType;
	uint8_t eCurrentOPMode;
	uint8_t eConnectionState;
	uint8_t ucDTIMPeriod;
	uint16_t u2AssocId;
	uint16_t u2BeaconInterval;
	uint16_t u2ATIMWindow;
	uint8_t fgBssMaxIdlePeriodPresent;
	uint16_t u2BssMaxIdlePeriod;
	struct PM_PROFILE_SETUP_INFO rPmProfSetupInfo;
	struct STA_RECORD *prStaRecOfAP;
};

struct WOW_CTRL {
	u_int8_t fgWowEnable;
};

struct WIFI_VAR {
	uint8_t ucWow;
	uint8_t ucAdvPws;
	uint8_t ucWowOnMdtim;
	uint8_t ucWowOffMdtim;
	uint8_t ucHostMaxMdtim;
};

struct mt66xx_chip_info {
	uint16_t rxd_size;
};

struct GLUE_INFO {
	u_int8_t fgIsInSuspendMode;
};

struct PERF_MONITOR {
	unsigned long ulTxPacketsDiffLastSec[BSS_DEFAULT_NUM];
	unsigned long ulRxPacketsDiffLastSec[BSS_DEFAULT_NUM];
};

struct ADAPTER {
	uint8_t ucHwBssIdNum;
	struct BSS_INFO *aprBssInfo[4];
	struct GLUE_INFO *prGlueInfo;
	struct mt66xx_chip_info *chip_info;
	struct WIFI_VAR rWifiVar;
	struct WOW_CTRL rWowCtrl;
	struct PERF_MONITOR rPerMonitor;
	u_int8_t fgSuspendTrafficActive;
	uint8_t ucSuspendIdleTicks;
	u_int8_t fgEnLowLatencyMode;
	u_int8_t fgHalLowLatencyMode;
};

#define GET_BSS_INFO_BY_INDEX(a, idx) ((idx) < 4 ? (a)->aprBssInfo[(idx)] : NULL)

static uint8_t wmmCalculateUapsdSetting(struct ADAPTER *a, uint8_t idx)
{
	(void)a;
	(void)idx;
	return 0;
}

struct SentCmd {
	uint8_t cid;
	u_int8_t is_oid;
	struct CMD_SUSPEND_MODE_SETTING sus;
};

static struct SentCmd g_cmds[8];
static int g_cmd_count;
static uint32_t g_pm_conn_rc;

static uint32_t wlanSendSetQueryCmd(struct ADAPTER *prAdapter, uint8_t ucCID,
				    u_int8_t fgSetQuery, u_int8_t fgNeedResp,
				    u_int8_t fgIsOid, void *pfDone, void *pfTimeout,
				    uint32_t u4BufLen, uint8_t *pucBuf,
				    void *pvSetBuf, uint32_t u4SetLen)
{
	(void)prAdapter;
	(void)fgSetQuery;
	(void)fgNeedResp;
	(void)pfDone;
	(void)pfTimeout;
	(void)pvSetBuf;
	(void)u4SetLen;
	assert(g_cmd_count < 8);
	g_cmds[g_cmd_count].cid = ucCID;
	g_cmds[g_cmd_count].is_oid = fgIsOid;
	if (ucCID == CMD_ID_SET_SUSPEND_MODE && u4BufLen == sizeof(struct CMD_SUSPEND_MODE_SETTING))
		memcpy(&g_cmds[g_cmd_count].sus, pucBuf, u4BufLen);
	g_cmd_count++;
	if (ucCID == CMD_ID_INDICATE_PM_BSS_CONNECTED)
		return g_pm_conn_rc;
	return WLAN_STATUS_PENDING;
}

void wlanBuildSuspendModeCmd(struct ADAPTER *prAdapter, uint8_t ucBssIndex,
			     u_int8_t fgSuspend, struct CMD_SUSPEND_MODE_SETTING *prSuspendCmd);
uint32_t nicPmIndicateBssConnected(IN struct ADAPTER *prAdapter, IN uint8_t ucBssIndex);
void nic_rxd_v1_check_wakeup_reason(struct ADAPTER *prAdapter, struct SW_RFB *prSwRfb);
