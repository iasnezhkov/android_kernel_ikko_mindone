/*
 * SPDX-License-Identifier: GPL-2.0
 * SPDX-FileCopyrightText: 2026 The LineageOS Project
 */
#include <assert.h>
#include <stdbool.h>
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

#define CFG_SUPPORT_STATISTICS 0
#define CFG_SUPPORT_MULTITHREAD 1
#define WLAN_STATUS_SUCCESS 0U
#define WLAN_STATUS_FAILURE 1U
#define WLAN_STATUS_NOT_INDICATING 0x10000001U

#define SUSPEND_FLAG_CLEAR_WHEN_RESUME 0
#define GLUE_FLAG_INT_BIT 0
#define GLUE_FLAG_HALT_BIT 3
#define GLUE_FLAG_HIF_TX_BIT 13
#define GLUE_FLAG_HIF_TX_CMD_BIT 14
#define GLUE_FLAG_HIF_FW_OWN_BIT 15
#define GLUE_FLAG_HIF_PRT_HIF_DBG_INFO_BIT 16
#define GLUE_FLAG_UPDATE_WMM_QUOTA_BIT 17
#define GLUE_FLAG_NOTIFY_MD_CRASH_BIT 18
#define GLUE_FLAG_DRV_INT_BIT 24

#define GLUE_FLAG_INT BIT(GLUE_FLAG_INT_BIT)
#define GLUE_FLAG_HALT BIT(GLUE_FLAG_HALT_BIT)
#define GLUE_FLAG_HIF_TX BIT(GLUE_FLAG_HIF_TX_BIT)
#define GLUE_FLAG_HIF_TX_CMD BIT(GLUE_FLAG_HIF_TX_CMD_BIT)
#define GLUE_FLAG_HIF_FW_OWN BIT(GLUE_FLAG_HIF_FW_OWN_BIT)
#define GLUE_FLAG_HIF_PRT_HIF_DBG_INFO BIT(GLUE_FLAG_HIF_PRT_HIF_DBG_INFO_BIT)
#define GLUE_FLAG_UPDATE_WMM_QUOTA BIT(GLUE_FLAG_UPDATE_WMM_QUOTA_BIT)
#define GLUE_FLAG_NOTIFY_MD_CRASH BIT(GLUE_FLAG_NOTIFY_MD_CRASH_BIT)
#define GLUE_FLAG_DRV_INT BIT(GLUE_FLAG_DRV_INT_BIT)
#define GLUE_FLAG_HIF_PROCESS \
	(GLUE_FLAG_HALT | GLUE_FLAG_INT | GLUE_FLAG_HIF_TX | \
	 GLUE_FLAG_HIF_TX_CMD | GLUE_FLAG_HIF_FW_OWN | \
	 GLUE_FLAG_HIF_PRT_HIF_DBG_INFO | \
	 GLUE_FLAG_UPDATE_WMM_QUOTA | \
	 GLUE_FLAG_NOTIFY_MD_CRASH | \
	 GLUE_FLAG_DRV_INT)

#define GLUE_GET_REF_CNT(x) (x)
#define GLUE_DEC_REF_CNT(x) (--(x))

#define DBGLOG(mod, lvl, fmt, ...) ((void)0)

struct cfg80211_wowlan {
	int dummy;
};

struct wiphy {
	struct GLUE_INFO *priv;
};

#define WIPHY_PRIV(w, g) ((g) = (w)->priv)

struct BSS_DESC {
	int id;
};

struct SCHED_SCAN_PARAM {
	struct BSS_DESC *aprPendingBssDescToInd[4];
};

struct SCAN_INFO {
	u_int8_t fgSchedScanning;
	struct SCHED_SCAN_PARAM rSchedScanParam;
};

struct WIFI_VAR {
	struct SCAN_INFO rScanInfo;
};

struct QUE {
	uint32_t u4NumElem;
};

struct MSDU_TOKEN_INFO {
	uint32_t u4UsedCnt;
};

struct GL_HIF_INFO {
	bool fgIsPowerOff;
	bool fgIsBackupIntSta;
	uint32_t u4WakeupIntSta;
	struct MSDU_TOKEN_INFO rTokenInfo;
};

struct BUS_INFO {
	void (*setDummyReg)(struct GLUE_INFO *prGlueInfo);
};

struct mt66xx_chip_info {
	struct BUS_INFO *bus_info;
};

struct ADAPTER;

struct GLUE_INFO {
	struct ADAPTER *prAdapter;
	void *hif_thread;
	uint32_t u4ReadyFlag;
	unsigned long ulFlag;
	int waitq_hif;
	struct GL_HIF_INFO rHifInfo;
};

struct ADAPTER {
	struct GLUE_INFO *prGlueInfo;
	struct mt66xx_chip_info *chip_info;
	unsigned long ulSuspendFlag;
	uint32_t u4HostStatusEmiOffset;
	u_int8_t fgIsFwOwn;
	u_int8_t fgWiFiInSleepyState;
	u_int8_t fgIsIntEnableWithLPOwnSet;
	u_int8_t fgSuspendTrafficActive;
	uint32_t u4PwrCtrlBlockCnt;
	struct QUE rPendingCmdQueue;
	struct QUE rTxCmdQueue;
	struct WIFI_VAR rWifiVar;
};

static int g_halt_locked;
static int g_halted;
static int g_resetting;
static int g_mb_calls;
static int g_emi_calls;
static u_int8_t g_emi_last;
static int g_ioctl_calls;
static int g_wake_hif_calls;
static int g_usleep_calls;
static int g_timeout_wl_calls;
static int g_lp_own_set_calls;
static int g_dummy_reg_calls;
static uint32_t g_tx_pending;
static uint32_t g_ist_status;
static int g_hif_auto_complete;
static unsigned long g_hif_inject_busy_after;
static int g_clear_token_after;
static int g_clear_tx_after;
static int g_hif_skip_fw_own_once;

struct device {
	int dummy;
};

static struct GLUE_INFO *g_active_glue;

static struct GLUE_INFO *wlanGetGlueInfo(void)
{
	return g_active_glue;
}

static void set_bit(int nr, unsigned long *addr)
{
	*addr |= BIT(nr);
}

static void clear_bit(int nr, unsigned long *addr)
{
	*addr &= ~BIT(nr);
}

static int test_bit(int nr, const unsigned long *addr)
{
	return (*addr & BIT(nr)) != 0;
}

static int kalHaltTryLock(void)
{
	return g_halt_locked;
}

static void kalHaltUnlock(void)
{
}

static int kalIsHalted(void)
{
	return g_halted;
}

static int kalIsResetting(void)
{
	return g_resetting;
}

static void smp_mb__after_atomic(void)
{
	g_mb_calls++;
}

static void kalSetSuspendFlagToEMI(struct ADAPTER *prAdapter, u_int8_t fgSuspend)
{
	(void)prAdapter;
	g_emi_calls++;
	g_emi_last = fgSuspend;
}

static int32_t kalPerMonStop(struct GLUE_INFO *prGlueInfo)
{
	(void)prGlueInfo;
	return 0;
}

static uint32_t wlanoidIndicateBssInfo(struct ADAPTER *prAdapter, void *pvBuf,
				       uint32_t u4Len, uint32_t *pu4Out)
{
	(void)prAdapter;
	(void)pvBuf;
	(void)u4Len;
	(void)pu4Out;
	return WLAN_STATUS_SUCCESS;
}

typedef uint32_t (*PFN_OID_HANDLER_FUNC)(struct ADAPTER *, void *, uint32_t, uint32_t *);

static uint32_t kalIoctl(struct GLUE_INFO *prGlueInfo, PFN_OID_HANDLER_FUNC fn,
			 void *pvBuf, uint32_t u4Len, u_int8_t a, u_int8_t b,
			 u_int8_t c, uint32_t *pu4Out)
{
	(void)prGlueInfo;
	(void)fn;
	(void)pvBuf;
	(void)u4Len;
	(void)a;
	(void)b;
	(void)c;
	(void)pu4Out;
	g_ioctl_calls++;
	return WLAN_STATUS_SUCCESS;
}

static uint32_t wlanGetTxPendingFrameCount(struct ADAPTER *prAdapter)
{
	(void)prAdapter;
	return g_tx_pending;
}

static uint32_t nicProcessIST(struct ADAPTER *prAdapter)
{
	(void)prAdapter;
	return g_ist_status;
}

static void HAL_LP_OWN_SET(struct ADAPTER *prAdapter, u_int8_t *pfgResult)
{
	(void)prAdapter;
	g_lp_own_set_calls++;
	*pfgResult = TRUE;
}

static void stub_set_dummy_reg(struct GLUE_INFO *prGlueInfo)
{
	(void)prGlueInfo;
	g_dummy_reg_calls++;
}

static void wake_up_interruptible(int *wq)
{
	(void)wq;
	g_wake_hif_calls++;
	if (g_hif_skip_fw_own_once && g_active_glue) {
		g_hif_skip_fw_own_once = 0;
		clear_bit(GLUE_FLAG_HIF_FW_OWN_BIT, &g_active_glue->ulFlag);
		return;
	}
	if (g_hif_auto_complete && g_active_glue && g_active_glue->prAdapter) {
		g_active_glue->prAdapter->fgIsFwOwn = TRUE;
	}
}

static void usleep_range(unsigned long min_us, unsigned long max_us)
{
	(void)min_us;
	(void)max_us;
	g_usleep_calls++;
	if (g_clear_token_after && g_active_glue &&
	    g_usleep_calls == g_clear_token_after) {
		g_active_glue->rHifInfo.rTokenInfo.u4UsedCnt = 0;
	}
	if (g_clear_tx_after && g_usleep_calls == g_clear_tx_after) {
		g_tx_pending = 0;
	}
	if (g_hif_inject_busy_after && g_active_glue && g_usleep_calls == 2) {
		g_active_glue->ulFlag |= g_hif_inject_busy_after;
	}
}

void kalReleaseIdleFwOwnOnSuspend(struct GLUE_INFO *pr);
void halSetFWOwn(IN struct ADAPTER *prAdapter, IN u_int8_t fgEnableGlobalInt);
int mtk_cfg80211_suspend(struct wiphy *wiphy, struct cfg80211_wowlan *wow);
int mtk_cfg80211_resume(struct wiphy *wiphy);
static int mtk_axi_suspend_late(struct device *dev);
