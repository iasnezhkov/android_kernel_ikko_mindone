/* SPDX-License-Identifier: GPL-2.0 */
/* SPDX-FileCopyrightText: 2026 The LineageOS Project */
#include <assert.h>
#include <errno.h>
#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/types.h>

typedef uint8_t u_int8_t;

#define IN
#define OUT
#define TRUE 1
#define FALSE 0
#define ASSERT(x) assert(x)
#define READ_ONCE(x) (*(volatile typeof(x) *)&(x))
#define DBGLOG(mod, lvl, fmt, ...) ((void)0)
#define kalMemZero(dst, len) memset((dst), 0, (len))
#define kalMemCopy(dst, src, len) memcpy((dst), (src), (len))

#define AIS_DEFAULT_INDEX 0
#define BSS_DEFAULT_NUM 4
#define CFG_SUPPORT_LOWLATENCY_MODE 1
#define SCAN_SPLIT_PACKETS_THRESHOLD 30
#define WLAN_SUSPEND_RSSI_HYST_DB 4
#define WLAN_RSSI_VALID_MIN (-120)
#define WLAN_RSSI_VALID_MAX (-1)

#define WLAN_STATUS_SUCCESS 0U
#define WLAN_STATUS_PENDING 0x00000103U
#define WLAN_STATUS_FAILURE 1U
#define WLAN_STATUS_INVALID_DATA 2U
#define WLAN_STATUS_BUFFER_TOO_SHORT 3U
#define WLAN_STATUS_ADAPTER_NOT_READY 4U

#define MEDIA_STATE_DISCONNECTED 0
#define MEDIA_STATE_CONNECTED 1

#define CMD_ID_SET_SUSPEND_MODE 0x58
#define CMD_ID_RSSI_MONITOR 0xA1

typedef struct {
	int counter;
} atomic_t;

static inline void atomic_set(atomic_t *v, int val)
{
	v->counter = val;
}

struct PARAM_RSSI_MONITOR_T {
	bool enable;
	int8_t max_rssi_value;
	int8_t min_rssi_value;
	uint8_t reserved[1];
	uint8_t reserved2[4];
};

struct CMD_SUSPEND_MODE_SETTING {
	uint8_t ucBssIndex;
	uint8_t ucEnableSuspendMode;
	uint8_t ucMdtim;
	uint8_t aucReserved[1];
};

struct LINK_QUALITY_ENTRY {
	int8_t cRssi;
};

struct LINK_QUALITY_WRAP {
	struct LINK_QUALITY_ENTRY rLq[BSS_DEFAULT_NUM];
};

struct BSS_INFO {
	uint8_t ucBssIndex;
	uint8_t fgIsInUse;
	uint8_t eConnectionState;
};

struct PERF_MONITOR {
	unsigned long ulTxPacketsDiffLastSec[BSS_DEFAULT_NUM];
	unsigned long ulRxPacketsDiffLastSec[BSS_DEFAULT_NUM];
	atomic_t rSuspendBurstPkts;
};

struct ADAPTER;
struct GLUE_INFO {
	struct ADAPTER *prAdapter;
	u_int8_t fgIsInSuspendMode;
};

struct ADAPTER {
	struct GLUE_INFO *prGlueInfo;
	struct BSS_INFO *aprBssInfo[BSS_DEFAULT_NUM];
	struct LINK_QUALITY_WRAP rLinkQuality;
	struct PERF_MONITOR rPerMonitor;
	u_int8_t fgSuspendTrafficActive;
	uint8_t ucSuspendIdleTicks;
	u_int8_t fgEnLowLatencyMode;
	u_int8_t fgHalLowLatencyMode;
	u_int8_t fgRssiMonitorEnabled;
	int8_t cRssiMonitorMin;
	int8_t cRssiMonitorMax;
	u_int8_t fgRssiMonitorApplied;
	int8_t cRssiMonitorAppliedMin;
	int8_t cRssiMonitorAppliedMax;
};

#define GET_BSS_INFO_BY_INDEX(a, idx) ((idx) < BSS_DEFAULT_NUM ? (a)->aprBssInfo[(idx)] : NULL)
#define IS_BSS_ALIVE(a, b) ((b) != NULL && (b)->fgIsInUse)

static uint8_t g_media_state = MEDIA_STATE_CONNECTED;
static uint32_t g_send_rc = WLAN_STATUS_PENDING;
static int g_permon_start_calls;

struct SentCmd {
	uint8_t cid;
	u_int8_t is_oid;
	struct PARAM_RSSI_MONITOR_T rssi;
	struct CMD_SUSPEND_MODE_SETTING sus;
};

static struct SentCmd g_cmds[32];
static int g_cmd_count;

static void reset_cmds(void)
{
	memset(g_cmds, 0, sizeof(g_cmds));
	g_cmd_count = 0;
}

static uint8_t kalGetMediaStateIndicated(struct GLUE_INFO *prGlueInfo, uint8_t ucBssIndex)
{
	(void)prGlueInfo;
	(void)ucBssIndex;
	return g_media_state;
}

static void kalPerMonStart(struct GLUE_INFO *prGlueInfo)
{
	(void)prGlueInfo;
	g_permon_start_calls++;
}

static void nicCmdEventSetCommon(void) {}
static void nicOidCmdTimeoutCommon(void) {}

static void wlanBuildSuspendModeCmd(struct ADAPTER *prAdapter,
				    uint8_t ucBssIndex, u_int8_t fgSuspend,
				    struct CMD_SUSPEND_MODE_SETTING *prSuspendCmd)
{
	(void)prAdapter;
	kalMemZero(prSuspendCmd, sizeof(*prSuspendCmd));
	prSuspendCmd->ucBssIndex = ucBssIndex;
	prSuspendCmd->ucEnableSuspendMode = fgSuspend;
	prSuspendCmd->ucMdtim = fgSuspend ? 9 : 1;
}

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
	assert(g_cmd_count < 32);
	g_cmds[g_cmd_count].cid = ucCID;
	g_cmds[g_cmd_count].is_oid = fgIsOid;
	if (ucCID == CMD_ID_RSSI_MONITOR && u4BufLen == sizeof(struct PARAM_RSSI_MONITOR_T))
		memcpy(&g_cmds[g_cmd_count].rssi, pucBuf, u4BufLen);
	else if (ucCID == CMD_ID_SET_SUSPEND_MODE && u4BufLen == sizeof(struct CMD_SUSPEND_MODE_SETTING))
		memcpy(&g_cmds[g_cmd_count].sus, pucBuf, u4BufLen);
	g_cmd_count++;
	return g_send_rc;
}

void wlanResetRssiMonitorState(struct ADAPTER *prAdapter);
void wlanBuildRssiMonitorCmd(struct ADAPTER *prAdapter, u_int8_t fgSuspend,
			     struct PARAM_RSSI_MONITOR_T *prOut);
void wlanSyncRssiMonitor(struct ADAPTER *prAdapter, u_int8_t fgSuspend);
void wlanRefreshSuspendMode(struct ADAPTER *prAdapter);
uint32_t wlanoidRssiMonitor(IN struct ADAPTER *prAdapter, OUT void *pvQueryBuffer,
			    IN uint32_t u4QueryBufferLen, OUT uint32_t *pu4QueryInfoLen);
uint32_t wlanoidNotifyFwSuspend(IN struct ADAPTER *prAdapter, IN void *pvSetBuffer,
				IN uint32_t u4SetBufferLen, OUT uint32_t *pu4SetInfoLen);
