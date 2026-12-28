/*
 * SPDX-License-Identifier: GPL-2.0
 * SPDX-FileCopyrightText: 2026 The LineageOS Project
 */
#include <assert.h>
#include <stdarg.h>
#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>
#include <stdio.h>
#include <string.h>

typedef uint8_t u_int8_t;

#define IN
#define OUT
#define TRUE 1
#define FALSE 0
#define BIT(n) (1UL << (n))
#define ASSERT(x) assert(x)
#define READ_ONCE(x) (*(volatile typeof(x) *)&(x))

#define CFG_SUPPORT_WAKEUP_REASON_DEBUG 1
#define CFG_SUPPORT_WAKEUP_STATISTICS 0
#define CFG_SUPPORT_WAPI 0
#define CFG_RX_MAX_PKT_SIZE 2048
#define WIFI_LOG_MSG_BUFFER 128
#define WLAN_TAG "[wlan]"

#define SUSPEND_FLAG_FOR_WAKEUP_REASON 1

#define RX_PKT_TYPE_RX_DATA 1
#define RX_PKT_TYPE_SW_DEFINED 7
#define RXM_RXD_PKT_TYPE_SW_BITMAP 0xE00F
#define RXM_RXD_PKT_TYPE_SW_EVENT 0xE000
#define RXM_RXD_PKT_TYPE_SW_FRAME 0xE001

#define RX_GROUP_VLD_1 0
#define RX_GROUP_VLD_2 1
#define RX_GROUP_VLD_3 2
#define RX_GROUP_VLD_4 3

#define RXS_DW2_RX_nERR_BITMAP 0x0100
#define RXS_DW2_RX_nDATA_BITMAP 0x0200
#define RXS_DW2_RX_nDATA_VALUE 0x0200

#define MASK_FRAME_TYPE 0x00fc
#define MASK_FC_SUBTYPE 0x00f0
#define OFFSET_OF_FC_SUBTYPE 4
#define MAC_FRAME_BLOCK_ACK_REQ 0x0084
#define MAC_FRAME_DEAUTH 0x00c0
#define MAC_FRAME_DISASSOC 0x00a0
#define MAC_FRAME_ACTION 0x00d0

#define ETH_HLEN 14
#define ETH_TYPE_LEN_OFFSET 12
#define ETH_P_IPV4 0x0800
#define ETH_P_ARP 0x0806
#define ETH_P_IPV6 0x86dd
#define ETH_P_1X 0x888e
#define ETH_P_PRE_1X 0x88c7
#define ETH_P_AARP 0x80f3
#define ETH_P_IPX 0x8137
#define ARP_PRO_REQ 1
#define ARP_SENDER_IP_OFFSET 14

#define EVENT_ID_LAYER_0_EXT_MAGIC_NUM 0xed
#define EXT_EVENT_ID_MAX_AMSDU_LENGTH_UPDATE 0x4c

#define IPV4STR "%u.%u.%u.%u"
#define IPV4TOSTR(a) ((a)[0]), ((a)[1]), ((a)[2]), ((a)[3])
#define MACSTR "%02x:%02x:%02x:%02x:%02x:%02x"
#define MAC2STR(a) (a)[0], (a)[1], (a)[2], (a)[3], (a)[4], (a)[5]

#define DBG_CLASS_ERROR 1
#define DBG_CLASS_WARN 2
#define DBG_CLASS_STATE 3
#define DBG_CLASS_INFO 4

struct HW_MAC_RX_DESC {
	uint16_t u2RxByteCount;
	uint16_t u2StatusFlag;
	uint16_t u2SwPktType;
	uint8_t ucGroupVld;
	uint8_t ucHdrOffset;
	uint8_t ucHdrTran;
	uint8_t ucLlcMis;
	uint8_t ucOfld;
	uint8_t ucPad;
};

struct HW_MAC_RX_STS_GROUP_1 { uint8_t b[16]; };
struct HW_MAC_RX_STS_GROUP_2 { uint8_t b[8]; };
struct HW_MAC_RX_STS_GROUP_3 { uint8_t b[24]; };
struct HW_MAC_RX_STS_GROUP_4 { uint8_t b[16]; };

struct WLAN_MAC_HEADER {
	uint16_t u2FrameCtrl;
	uint16_t u2DurationID;
	uint8_t aucAddr1[6];
	uint8_t aucAddr2[6];
	uint8_t aucAddr3[6];
	uint16_t u2SeqCtrl;
};

struct WLAN_MAC_MGMT_HEADER {
	uint16_t u2FrameCtrl;
	uint16_t u2Duration;
	uint8_t aucDestAddr[6];
	uint8_t aucSrcAddr[6];
	uint8_t aucBSSID[6];
	uint16_t u2SeqCtrl;
};

struct WLAN_DEAUTH_FRAME {
	uint16_t u2FrameCtrl;
	uint16_t u2Duration;
	uint8_t aucDestAddr[6];
	uint8_t aucSrcAddr[6];
	uint8_t aucBSSID[6];
	uint16_t u2SeqCtrl;
	uint16_t u2ReasonCode;
	uint8_t aucInfoElem[1];
};

struct WLAN_ACTION_FRAME {
	uint16_t u2FrameCtrl;
	uint16_t u2Duration;
	uint8_t aucDestAddr[6];
	uint8_t aucSrcAddr[6];
	uint8_t aucBSSID[6];
	uint16_t u2SeqCtrl;
	uint8_t ucCategory;
	uint8_t ucAction;
	uint8_t ucActionDetails[1];
};

struct WIFI_EVENT {
	uint16_t u2PacketLength;
	uint16_t u2PacketType;
	uint8_t ucEID;
	uint8_t ucSeqNum;
	uint8_t ucEventVersion;
	uint8_t aucReserved[1];
	uint8_t ucExtenEID;
	uint8_t aucReserved2[2];
	uint8_t ucS2DIndex;
	uint8_t aucBuffer[];
};

struct SW_RFB {
	struct SW_RFB *prNext;
	void *prRxStatus;
	uint8_t *pucRecvBuff;
	uint8_t ucPacketType;
	uint8_t ucGroupVLD;
	uint16_t u2SSN;
	uint8_t ucTid;
};

struct QUE {
	struct SW_RFB *prHead;
	struct SW_RFB *prTail;
	uint32_t u4NumElem;
};

#define QUEUE_INITIALIZE(q) do { (q)->prHead = NULL; (q)->prTail = NULL; (q)->u4NumElem = 0; } while (0)
#define QUEUE_IS_NOT_EMPTY(q) ((q)->u4NumElem != 0)
#define QUEUE_INSERT_TAIL(q, e) do { \
	(e)->prNext = NULL; \
	if ((q)->prTail) (q)->prTail->prNext = (e); else (q)->prHead = (e); \
	(q)->prTail = (e); \
	(q)->u4NumElem++; \
} while (0)
#define QUEUE_REMOVE_HEAD(q, e, t) do { \
	(e) = (t)(q)->prHead; \
	if (e) { \
		(q)->prHead = (e)->prNext; \
		if (!(q)->prHead) (q)->prTail = NULL; \
		(e)->prNext = NULL; \
		(q)->u4NumElem--; \
	} \
} while (0)

struct ADAPTER;
struct RX_DESC_OPS_T {
	uint16_t (*nic_rxd_get_rx_byte_count)(void *);
	void (*nic_rxd_check_wakeup_reason)(struct ADAPTER *, struct SW_RFB *);
};

struct mt66xx_chip_info {
	unsigned int rxd_size;
	uint16_t u2RxSwPktBitMap;
	uint16_t u2RxSwPktEvent;
	struct RX_DESC_OPS_T *prRxDescOps;
};

struct RX_CTRL {
	struct QUE rReceivedRfbList;
};

struct ADAPTER {
	struct mt66xx_chip_info *chip_info;
	unsigned long ulSuspendFlag;
	struct RX_CTRL rRxCtrl;
};

#define HAL_RX_STATUS_GET_GROUP_VLD(p) ((p)->ucGroupVld)
#define HAL_RX_STATUS_GET_RX_BYTE_CNT(p) ((p)->u2RxByteCount)
#define HAL_RX_STATUS_GET_HEADER_OFFSET(p) ((p)->ucHdrOffset)
#define HAL_RX_STATUS_IS_HEADER_TRAN(p) ((p)->ucHdrTran)
#define HAL_RX_STATUS_IS_LLC_MIS(p) ((p)->ucLlcMis)
#define HAL_RX_STATUS_GET_OFLD(p) ((p)->ucOfld)
#define NIC_RX_GET_U2_SW_PKT_TYPE(p) (((struct HW_MAC_RX_DESC *)(p))->u2SwPktType)

static char g_last_log[512];
static char g_last_pr_info[512];
static int g_log_count;
static int g_warn_count;
static int g_mem8_count;
static int g_standalone_mode;
static int g_trace_calls;

static uint16_t stub_get_rx_byte_count(void *prRxStatus)
{
	return ((struct HW_MAC_RX_DESC *)prRxStatus)->u2RxByteCount;
}

static int get_wifi_standalone_log_mode(void)
{
	return g_standalone_mode;
}

static void kalPrintTrace(char *buf, const int len)
{
	assert(len > 0);
	assert(buf[len - 1] != '\xfe');
	g_trace_calls++;
}

static void pr_info(const char *fmt, ...)
{
	va_list ap;

	va_start(ap, fmt);
	vsnprintf(g_last_pr_info, sizeof(g_last_pr_info), fmt, ap);
	va_end(ap);
}

static void stub_dbglog(int cls, const char *fmt, ...)
{
	va_list ap;

	g_log_count++;
	if (cls == DBG_CLASS_WARN)
		g_warn_count++;
	va_start(ap, fmt);
	vsnprintf(g_last_log, sizeof(g_last_log), fmt, ap);
	va_end(ap);
}

#define DBGLOG(mod, lvl, fmt, ...) stub_dbglog(DBG_CLASS_##lvl, fmt, ##__VA_ARGS__)
#define DBGLOG_MEM8(mod, lvl, buf, len) do { (void)(buf); (void)(len); g_mem8_count++; } while (0)

static void set_bit(int nr, unsigned long *addr)
{
	*addr |= BIT(nr);
}

static int test_and_clear_bit(int nr, unsigned long *addr)
{
	int was = (*addr & BIT(nr)) != 0;

	*addr &= ~BIT(nr);
	return was;
}

static u_int8_t kalIsWakeupByWlan(struct ADAPTER *prAdapter)
{
	if (test_and_clear_bit(SUSPEND_FLAG_FOR_WAKEUP_REASON,
			       &prAdapter->ulSuspendFlag) == 0)
		return FALSE;
	return TRUE;
}

void nic_rxd_v1_check_wakeup_reason(struct ADAPTER *prAdapter, struct SW_RFB *prSwRfb);
void kalPrintLog(const char *fmt, ...);
