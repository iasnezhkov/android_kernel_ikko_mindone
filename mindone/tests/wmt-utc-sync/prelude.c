/*
 * SPDX-License-Identifier: GPL-2.0
 * SPDX-FileCopyrightText: 2026 The LineageOS Project
 */
#include <assert.h>
#include <stdint.h>
#include <stdio.h>
#include <string.h>

typedef void VOID;
typedef int8_t INT8;
typedef int32_t INT32;
typedef uint8_t UINT8;
typedef uint32_t UINT32;
typedef long LONG;
typedef int MTK_WCN_BOOL;

#define MTK_WCN_BOOL_FALSE 0
#define MTK_WCN_BOOL_TRUE 1

#define WMTDRV_TYPE_WMT 4
#define WMTDRV_TYPE_MAX 8
#define DRV_STS_POWER_OFF 0
#define DRV_STS_POWER_ON 1
#define DRV_STS_FUNC_ON 2

#define WMT_STAT_PWR 0
#define WMT_STAT_STP_EN 1
#define WMT_STAT_STP_RDY 2

#define WMT_OPID_UTC_TIME_SYNC 30
#define MAX_EACH_WMT_CMD 1000
#define THERMAL_TEMP_INVALID (-127)
#define WMTTHERM_ENABLE 0
#define WMTTHERM_READ 1
#define WMTTHERM_DISABLE 2
#define WMT_LOG_DBG 4

struct timespec64 {
	unsigned long long tv_sec;
	long tv_nsec;
};

typedef struct {
	unsigned long bits;
} OSAL_BIT_OP_VAR;

typedef struct {
	UINT32 timeoutValue;
} OSAL_SIGNAL, *P_OSAL_SIGNAL;

typedef struct {
	UINT32 opId;
} WMT_OP, *P_WMT_OP;

typedef struct {
	WMT_OP op;
	OSAL_SIGNAL signal;
} OSAL_OP, *P_OSAL_OP;

typedef struct {
	INT32 eDrvStatus[WMTDRV_TYPE_MAX];
} WMT_CTX;

typedef struct {
	OSAL_BIT_OP_VAR state;
} DEV_WMT;

static WMT_CTX gMtkWmtCtx;
static DEV_WMT gDevWmt;
static INT32 gWmtClose;
static INT32 gTemperatureThreshold = 85;
static INT32 gWmtDbgLvl;
static int g_temp_query_spinlock;
static OSAL_OP g_op_slot;

static int g_psm_disable_calls;
static int g_psm_enable_calls;
static int g_get_free_op_calls;
static int g_put_act_op_calls;
static int g_tx_calls;
static int g_rx_calls;
static int g_warn_calls;
static int g_err_calls;
static UINT8 g_last_tx[32];
static UINT32 g_last_tx_len;
static UINT32 g_utc_sec = 0x11223344U;
static UINT32 g_utc_usec = 0x55667788U;
static unsigned long long g_now_sec = 1796982565ULL;

#define osal_sizeof(x) sizeof(x)
#define osal_memcpy memcpy
#define osal_memcmp memcmp
#define osal_assert(x) assert(x)

#define WMT_DBG_FUNC(fmt, ...) ((void)0)
#define WMT_INFO_FUNC(fmt, ...) ((void)0)
#define WMT_WARN_FUNC(fmt, ...) do { g_warn_calls++; } while (0)
#define WMT_ERR_FUNC(fmt, ...) do { g_err_calls++; } while (0)

static INT32 opfunc_utc_time_sync(P_WMT_OP pWmtOp);

static INT32 wmt_lib_get_drv_status(UINT32 type)
{
	return gMtkWmtCtx.eDrvStatus[type];
}

static int osal_test_bit(UINT32 bit, OSAL_BIT_OP_VAR *v)
{
	return (v->bits & (1UL << bit)) != 0;
}

static void osal_lock_unsleepable_lock(int *l)
{
	(void)l;
}

static void osal_unlock_unsleepable_lock(int *l)
{
	(void)l;
}

static void osal_do_gettimeofday(struct timespec64 *ts)
{
	ts->tv_sec = g_now_sec;
	ts->tv_nsec = 0;
}

static INT32 wmt_dev_tra_poll(VOID)
{
	return 1;
}

static INT32 mtk_wcn_wmt_therm_ctrl(INT32 state)
{
	(void)state;
	return 32;
}

static INT32 wmt_lib_trigger_assert_keyword(UINT32 type, UINT32 reason, const char *msg)
{
	(void)type;
	(void)reason;
	(void)msg;
	return 0;
}

static P_OSAL_OP wmt_lib_get_free_op(VOID)
{
	g_get_free_op_calls++;
	memset(&g_op_slot, 0, sizeof(g_op_slot));
	return &g_op_slot;
}

static void wmt_lib_put_op_to_free_queue(P_OSAL_OP pOp)
{
	(void)pOp;
}

static INT32 DISABLE_PSM_MONITOR(VOID)
{
	g_psm_disable_calls++;
	return 0;
}

static INT32 ENABLE_PSM_MONITOR(VOID)
{
	g_psm_enable_calls++;
	return 0;
}

static MTK_WCN_BOOL wmt_lib_put_act_op(P_OSAL_OP pOp)
{
	g_put_act_op_calls++;
	if (pOp->op.opId == WMT_OPID_UTC_TIME_SYNC)
		return opfunc_utc_time_sync(&pOp->op) == 0 ? MTK_WCN_BOOL_TRUE : MTK_WCN_BOOL_FALSE;
	return MTK_WCN_BOOL_TRUE;
}

static void connsys_dedicated_log_get_utc_time(UINT32 *psec, UINT32 *pusec)
{
	*psec = g_utc_sec;
	*pusec = g_utc_usec;
}

static INT32 wmt_core_tx(const UINT8 *pData, UINT32 size, UINT32 *writtenSize,
			 MTK_WCN_BOOL bRawFlag)
{
	(void)bRawFlag;
	g_tx_calls++;
	assert(size <= sizeof(g_last_tx));
	memcpy(g_last_tx, pData, size);
	g_last_tx_len = size;
	*writtenSize = size;
	return 0;
}

static INT32 wmt_core_rx(UINT8 *pBuf, UINT32 bufLen, UINT32 *readSize)
{
	static const UINT8 kEvt[6] = { 0x02, 0xF0, 0x02, 0x00, 0x02, 0x00 };

	g_rx_calls++;
	assert(bufLen == sizeof(kEvt));
	memcpy(pBuf, kEvt, sizeof(kEvt));
	*readSize = sizeof(kEvt);
	return 0;
}

INT32 wmt_lib_utc_time_sync(VOID);
LONG wmt_dev_tm_temp_query(VOID);
