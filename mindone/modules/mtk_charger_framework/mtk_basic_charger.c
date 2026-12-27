// SPDX-License-Identifier: GPL-2.0
/*
 * Copyright (c) 2019 MediaTek Inc.
 */

/*
 *
 * Filename:
 * ---------
 *    mtk_basic_charger.c
 *
 * Project:
 * --------
 *   Android_Software
 *
 * Description:
 * ------------
 *   This Module defines functions of Battery charging
 *
 * Author:
 * -------
 * Wy Chuang
 *
 */
#include <linux/init.h>		/* For init/exit macros */
#include <linux/module.h>	/* For MODULE_ marcros  */
#include <linux/fs.h>
#include <mindone/compat-power-supply.h>
#include <linux/delay.h>
#include <linux/device.h>
#include <linux/interrupt.h>
#include <linux/spinlock.h>
#include <linux/platform_device.h>
#include <linux/device.h>
#include <linux/kdev_t.h>
#include <linux/fs.h>
#include <linux/cdev.h>
#include <linux/delay.h>
#include <linux/kernel.h>
#include <linux/init.h>
#include <linux/types.h>
#include <linux/wait.h>
#include <linux/slab.h>
#include <linux/fs.h>
#include <linux/sched.h>
#include <linux/poll.h>
#include <linux/power_supply.h>
#include <linux/pm_wakeup.h>
#include <linux/time.h>
#include <linux/mutex.h>
#include <linux/kthread.h>
#include <linux/proc_fs.h>
#include <linux/platform_device.h>
#include <linux/seq_file.h>
#include <linux/scatterlist.h>
#include <linux/suspend.h>
#include <linux/of.h>
#include <linux/of_irq.h>
#include <linux/of_address.h>
#include <linux/reboot.h>

#include "mtk_charger.h"

#if IS_ENABLED(CONFIG_PRIZE_CHARGE_CTRL_POLICY)
extern bool g_charge_is_screen_on;
#endif /* CONFIG_PRIZE_CHARGE_CTRL_POLICY */

static int _uA_to_mA(int uA)
{
	if (uA == -1)
		return -1;
	else
		return uA / 1000;
}

static void select_cv(struct mtk_charger *info)
{
	u32 constant_voltage;

	if (info->enable_sw_jeita)
		if (info->sw_jeita.cv != 0) {
			info->setting.cv = info->sw_jeita.cv;
			return;
		}

	constant_voltage = info->data.battery_cv;
	info->setting.cv = constant_voltage;
}

static bool is_typec_adapter(struct mtk_charger *info)
{
	int rp;

	rp = adapter_dev_get_property(info->pd_adapter, TYPEC_RP_LEVEL);
	if (info->pd_type == MTK_PD_CONNECT_TYPEC_ONLY_SNK &&
			rp != 500 &&
			info->chr_type != POWER_SUPPLY_TYPE_USB &&
			info->chr_type != POWER_SUPPLY_TYPE_USB_CDP)
		return true;

	return false;
}

static bool is_pd_ready(const struct mtk_charger *info)
{
	switch (info->pd_type) {
	case MTK_PD_CONNECT_PE_READY_SNK:
	case MTK_PD_CONNECT_PE_READY_SNK_PD30:
	case MTK_PD_CONNECT_PE_READY_SNK_APDO:
		return true;
	default:
		return false;
	}
}

static bool skip_legacy_algorithm(struct mtk_charger *info,
	struct chg_alg_device *alg)
{
	if (alg->alg_id != PE_ID && alg->alg_id != PE2_ID)
		return false;

	return info->pd_reset || is_pd_ready(info);
}

static void set_algorithm_current_limit(struct mtk_charger *info,
	struct chg_alg_device *alg)
{
	struct chg_limit_setting setting = info->setting;
	struct charger_data *pdata = &info->chg_data[CHG1_SETTING];
	struct charger_data *pdata2 = &info->chg_data[CHG2_SETTING];

	if (alg->alg_id == PDC_ID) {
		setting.input_current_limit1 = setting.input_current_limit1 < 0 ?
			pdata->input_current_limit :
			min(setting.input_current_limit1, pdata->input_current_limit);
		setting.charging_current_limit1 = setting.charging_current_limit1 < 0 ?
			pdata->charging_current_limit :
			min(setting.charging_current_limit1, pdata->charging_current_limit);
		if (info->config == DUAL_CHARGERS_IN_SERIES) {
			if (pdata2->input_current_limit >= 0) {
				setting.input_current_limit2 = setting.input_current_limit2 < 0 ?
					pdata2->input_current_limit :
					min(setting.input_current_limit2, pdata2->input_current_limit);
			}
			if (pdata2->charging_current_limit >= 0) {
				setting.charging_current_limit2 = setting.charging_current_limit2 < 0 ?
					pdata2->charging_current_limit :
					min(setting.charging_current_limit2, pdata2->charging_current_limit);
			}
		}
	}
	chg_alg_set_current_limit(alg, &setting);
}

static bool support_fast_charging(struct mtk_charger *info)
{
	struct chg_alg_device *alg;
	int i = 0, state = 0;
	bool ret = false;

	for (i = 0; i < MAX_ALG_NO; i++) {
		alg = info->alg[i];
		if (alg == NULL || skip_legacy_algorithm(info, alg))
			continue;

		if (info->enable_fast_charging_indicator &&
		    ((alg->alg_id & info->fast_charging_indicator) == 0))
			continue;

		set_algorithm_current_limit(info, alg);
		state = chg_alg_is_algo_ready(alg);
		chr_debug("%s %s ret:%s\n", __func__, dev_name(&alg->dev),
			chg_alg_state_to_str(state));

		if (state == ALG_READY || state == ALG_RUNNING) {
			ret = true;
			break;
		}
	}
	return ret;
}

static int usb_sdp_limit(struct mtk_charger *info)
{
	union power_supply_propval val;
	int rp;

	if (info->chr_type != POWER_SUPPLY_TYPE_USB ||
	    info->usb_type != POWER_SUPPLY_USB_TYPE_SDP)
		return -1;
	if (is_pd_ready(info))
		return -1;
	rp = adapter_dev_get_property(info->pd_adapter, TYPEC_RP_LEVEL);
	if (rp == 1500 || rp == 3000)
		return -1;
	if (IS_ERR_OR_NULL(info->chg_psy) ||
	    power_supply_get_property(info->chg_psy,
			POWER_SUPPLY_PROP_INPUT_CURRENT_LIMIT, &val) ||
	    val.intval <= 0)
		return -1;
	return clamp(val.intval, 100000, 500000);
}

void mtk_usb_sdp_update(struct mtk_charger *info)
{
	u32 input;
	int limit = usb_sdp_limit(info);
	int ret;

	if (limit < 0)
		return;
	ret = charger_dev_get_input_current(info->chg1_dev, &input);
	if (!ret && input && input <= limit)
		return;
	ret = charger_dev_set_input_current(info->chg1_dev, limit);
	if (ret)
		chr_err("%s: input limit failed: %d\n", __func__, ret);
}

static bool select_charging_current_limit(struct mtk_charger *info,
	struct chg_limit_setting *setting)
{
	struct charger_data *pdata, *pdata2, *pdata_dvchg, *pdata_dvchg2;
	bool is_basic = false;
	u32 ichg1_min = 0, aicr1_min = 0;
	int ret;
	int usb_limit = usb_sdp_limit(info);
	// drv add by liuruiqian for temp limit current,20240731 start
	int battery_ntc;
	union power_supply_propval prop;
	struct power_supply *bat_psy = info->bat_psy;
	struct chg_alg_device *alg_pe = get_chg_alg_by_name("pe");
	// drv add by liuruiqian for temp limit current,20240731 end

	select_cv(info);

	pdata = &info->chg_data[CHG1_SETTING];
	pdata2 = &info->chg_data[CHG2_SETTING];
	pdata_dvchg = &info->chg_data[DVCHG1_SETTING];
	pdata_dvchg2 = &info->chg_data[DVCHG2_SETTING];
	if (info->usb_unlimited) {
		pdata->input_current_limit =
					info->data.ac_charger_input_current;
		pdata->charging_current_limit =
					info->data.ac_charger_current;
		is_basic = true;
		goto done;
	}

	if (info->water_detected) {
		pdata->input_current_limit = info->data.usb_charger_current;
		pdata->charging_current_limit = info->data.usb_charger_current;
		is_basic = true;
		goto done;
	}

	if (((info->bootmode == 1) ||
	    (info->bootmode == 5)) && info->enable_meta_current_limit != 0) {
		pdata->input_current_limit = 200000; // 200mA
		is_basic = true;
		goto done;
	}

	if (info->atm_enabled == true
		&& (info->chr_type == POWER_SUPPLY_TYPE_USB ||
		info->chr_type == POWER_SUPPLY_TYPE_USB_CDP)
		) {
		pdata->input_current_limit = 100000; /* 100mA */
		is_basic = true;
		goto done;
	}

	if (is_pd_ready(info)) {
		pdata->input_current_limit =
			info->data.ac_charger_input_current;
		pdata->charging_current_limit =
			info->data.ac_charger_current;
		if (info->config == DUAL_CHARGERS_IN_SERIES) {
			pdata2->input_current_limit =
				pdata->input_current_limit;
			pdata2->charging_current_limit = 2000000;
		}
	} else if (info->chr_type == POWER_SUPPLY_TYPE_USB &&
	    info->usb_type == POWER_SUPPLY_USB_TYPE_SDP) {
		pdata->input_current_limit =
				info->data.usb_charger_current;
		/* it can be larger */
		pdata->charging_current_limit =
				info->data.usb_charger_current;
		is_basic = true;
	} else if (info->chr_type == POWER_SUPPLY_TYPE_USB_CDP) {
		pdata->input_current_limit =
			info->data.charging_host_charger_current;
		pdata->charging_current_limit =
			info->data.charging_host_charger_current;
		is_basic = true;

	} else if (info->chr_type == POWER_SUPPLY_TYPE_USB_DCP) {
		pdata->input_current_limit =
			info->data.ac_charger_input_current;
		pdata->charging_current_limit =
			info->data.ac_charger_current;
		if (info->config == DUAL_CHARGERS_IN_SERIES) {
			pdata2->input_current_limit =
				pdata->input_current_limit;
			pdata2->charging_current_limit = 2000000;
		}
	} else if (info->chr_type == POWER_SUPPLY_TYPE_USB &&
	    info->usb_type == POWER_SUPPLY_USB_TYPE_DCP) {
		/* NONSTANDARD_CHARGER */
		pdata->input_current_limit =
			info->data.usb_charger_current;
		pdata->charging_current_limit =
			info->data.usb_charger_current;
		is_basic = true;
	} else {
		/*chr_type && usb_type cannot match above, set 500mA*/
		pdata->input_current_limit =
				info->data.usb_charger_current;
		pdata->charging_current_limit =
				info->data.usb_charger_current;
		is_basic = true;
	}

	if (info->enable_sw_jeita) {
		if (IS_ENABLED(CONFIG_USBIF_COMPLIANCE)
			&& info->chr_type == POWER_SUPPLY_TYPE_USB)
			chr_debug("USBIF & STAND_HOST skip current check\n");
		else {
				int jeita_limit = -1;

				if (info->sw_jeita.sm == TEMP_T0_TO_T1)
					jeita_limit = 500000;
				else if (info->sw_jeita.sm == TEMP_T1_TO_T2)
					jeita_limit = 1320000;
				else if (info->sw_jeita.sm == TEMP_T3_TO_T4)
					jeita_limit = 1500000;
				if (jeita_limit > 0) {
					pdata->input_current_limit =
						min(pdata->input_current_limit, jeita_limit);
					pdata->charging_current_limit =
						min(pdata->charging_current_limit, jeita_limit);
					pdata2->charging_current_limit = 0;
				} else if (info->sw_jeita.sm == TEMP_BELOW_T0 ||
					   info->sw_jeita.sm == TEMP_ABOVE_T4) {
					pdata2->charging_current_limit = 0;
				}
			}

			pr_debug("sm:%d,in_curr:%d,cc:%d\n",info->sw_jeita.sm,pdata->input_current_limit,pdata->charging_current_limit);
	}

	sc_select_charging_current(info, pdata);

	if (pdata->thermal_charging_current_limit != -1) {
		if (pdata->thermal_charging_current_limit <=
			pdata->charging_current_limit) {
			pdata->charging_current_limit =
					pdata->thermal_charging_current_limit;
			info->setting.charging_current_limit1 =
					pdata->thermal_charging_current_limit;
		}
		pdata->thermal_throttle_record = true;
	} else
		info->setting.charging_current_limit1 = info->sc.sc_ibat;

	if (pdata->thermal_input_current_limit != -1) {
		if (pdata->thermal_input_current_limit <=
			pdata->input_current_limit) {
			pdata->input_current_limit =
					pdata->thermal_input_current_limit;
			info->setting.input_current_limit1 =
					pdata->input_current_limit;
		}
		pdata->thermal_throttle_record = true;
	} else
		info->setting.input_current_limit1 = -1;

	if (pdata2->thermal_charging_current_limit != -1) {
		if (pdata2->thermal_charging_current_limit <=
			pdata2->charging_current_limit) {
			pdata2->charging_current_limit =
					pdata2->thermal_charging_current_limit;
			info->setting.charging_current_limit2 =
					pdata2->charging_current_limit;
		}
	} else
		info->setting.charging_current_limit2 = info->sc.sc_ibat;

	if (pdata2->thermal_input_current_limit != -1) {
		if (pdata2->thermal_input_current_limit <=
			pdata2->input_current_limit) {
			pdata2->input_current_limit =
					pdata2->thermal_input_current_limit;
			info->setting.input_current_limit2 =
					pdata2->input_current_limit;
		}
	} else
		info->setting.input_current_limit2 = -1;

	info->setting.input_current_limit_dvchg1 =
		pdata_dvchg->thermal_input_current_limit;

	if (bat_psy == NULL || IS_ERR(bat_psy)) {
		chr_err("%s retry to get bat_psy\n", __func__);
		bat_psy = mindone_devm_power_supply_get_by_reference(&info->pdev->dev, "gauge");
		info->bat_psy = bat_psy;
	}
	if (bat_psy == NULL || IS_ERR(bat_psy)) {
		chr_err("%s Couldn't get bat_psy\n", __func__);
		battery_ntc = 300;
		if (info->config == DUAL_CHARGERS_IN_SERIES) {
			pdata2->charging_current_limit = 0;
			info->setting.charging_current_limit2 = 0;
		}
	} else {
		if (power_supply_get_property(bat_psy, POWER_SUPPLY_PROP_TEMP, &prop) == 0) {
			battery_ntc = prop.intval;
			if (info->config == DUAL_CHARGERS_IN_SERIES &&
			    (battery_ntc < 150 || battery_ntc >= 400)) {
				pdata2->charging_current_limit = 0;
				info->setting.charging_current_limit2 = 0;
			}
		} else {
			battery_ntc = 300;
			if (info->config == DUAL_CHARGERS_IN_SERIES) {
				pdata2->charging_current_limit = 0;
				info->setting.charging_current_limit2 = 0;
			}
		}
	}

	if (usb_limit < 0 && support_fast_charging(info))
		is_basic = false;
	else {
		is_basic = true;
		if (usb_limit < 0 && !info->disable_aicl &&
		    pdata->input_current_limit_by_aicl == -1)
			charger_dev_run_aicl(info->chg1_dev,
				&pdata->input_current_limit_by_aicl);
		if (info->enable_dynamic_mivr) {
			if (pdata->input_current_limit_by_aicl >
				info->data.max_dmivr_charger_current)
				pdata->input_current_limit_by_aicl =
					info->data.max_dmivr_charger_current;
		}
		if (is_typec_adapter(info)) {
			if (adapter_dev_get_property(info->pd_adapter, TYPEC_RP_LEVEL)
				== 3000) {
				pdata->input_current_limit = 3000000;
				pdata->charging_current_limit = 3000000;
			} else if (adapter_dev_get_property(info->pd_adapter,
				TYPEC_RP_LEVEL) == 1500) {
				pdata->input_current_limit = 1500000;
				pdata->charging_current_limit = 2000000;
			} else {
				chr_err("type-C: inquire rp error\n");
				pdata->input_current_limit = 500000;
				pdata->charging_current_limit = 500000;
			}

			chr_err("type-C:%d current:%d\n",
				info->pd_type,
				adapter_dev_get_property(info->pd_adapter,
					TYPEC_RP_LEVEL));
			if (info->enable_sw_jeita) {
				int jeita_limit = -1;

				if (info->sw_jeita.sm == TEMP_T0_TO_T1)
					jeita_limit = 500000;
				else if (info->sw_jeita.sm == TEMP_T1_TO_T2)
					jeita_limit = 1320000;
				else if (info->sw_jeita.sm == TEMP_T3_TO_T4)
					jeita_limit = 1500000;
				if (jeita_limit > 0) {
					pdata->input_current_limit =
						min(pdata->input_current_limit, jeita_limit);
					pdata->charging_current_limit =
						min(pdata->charging_current_limit, jeita_limit);
				}
			}
			if (!info->sc.disable_in_this_plug &&
			    (info->sc.solution == SC_REDUCE || info->sc.solution == SC_KEEP) &&
			    info->sc.sc_ibat >= 0 &&
			    info->sc.sc_ibat < pdata->charging_current_limit)
				pdata->charging_current_limit = info->sc.sc_ibat;
			if (pdata->thermal_charging_current_limit != -1 &&
			    pdata->thermal_charging_current_limit <= pdata->charging_current_limit)
				pdata->charging_current_limit =
					pdata->thermal_charging_current_limit;
			if (pdata->thermal_input_current_limit != -1 &&
			    pdata->thermal_input_current_limit <= pdata->input_current_limit)
				pdata->input_current_limit =
					pdata->thermal_input_current_limit;
		}
	}

	if (is_basic == true && pdata->input_current_limit_by_aicl != -1
		&& !info->charger_unlimited
		&& !info->disable_aicl) {
		if (pdata->input_current_limit_by_aicl <
		    pdata->input_current_limit)
			pdata->input_current_limit =
					pdata->input_current_limit_by_aicl;
	}

	if (alg_pe != NULL) {
		if (chg_alg_is_algo_ready(alg_pe) == ALG_RUNNING ||
		    skip_legacy_algorithm(info, alg_pe)) {
			int eff_ntc = battery_ntc;

			if (battery_ntc >= 450 ||
			    (info->pre_battery_ntc >= 450 && battery_ntc >= 440)) {
				eff_ntc = 450;
				if (pdata->charging_current_limit > 1000000 ||
					pdata->charging_current_limit == -1)
					info->setting.charging_current_limit1 = 1000000;
			} else if (battery_ntc >= 430 ||
				   (info->pre_battery_ntc >= 430 && battery_ntc >= 420)) {
				eff_ntc = 430;
				if (pdata->charging_current_limit > 1200000 ||
					pdata->charging_current_limit == -1)
					info->setting.charging_current_limit1 = 1200000;
			} else if (battery_ntc >= 400 ||
				   (info->pre_battery_ntc >= 400 && battery_ntc >= 390)) {
				eff_ntc = 400;
				if (pdata->charging_current_limit > 1500000 ||
					pdata->charging_current_limit == -1)
					info->setting.charging_current_limit1 = 1500000;
			}
			info->pre_battery_ntc = eff_ntc;
		}
		pr_debug("%s:battery ntc: %d,limit input current:%d\n", __func__,battery_ntc,info->setting.input_current_limit1);
	}

#if IS_ENABLED(CONFIG_PRIZE_CHARGE_CTRL_POLICY)
	if (g_charge_is_screen_on){
				if (pdata->charging_current_limit > 1000000 ||
					pdata->charging_current_limit == -1) {
					setting->charging_current_limit1 = 1000000;
					pr_debug("pe is running!input_current_limit:(%d,%d)\n",
						pdata->input_current_limit,
						setting->input_current_limit1);
				}
	}
		pr_debug("PRIZE master  charge current %d:%d\n",pdata->input_current_limit,pdata->charging_current_limit);
#endif	/* CONFIG_PRIZE_CHARGE_CTRL_POLICY */
// drv mod by liuruiqian for battery_ntc charge limit 20240726 start

done:
	if (usb_limit >= 0) {
		pdata->input_current_limit =
			min(pdata->input_current_limit, usb_limit);
		pdata->charging_current_limit =
			min(pdata->charging_current_limit, usb_limit);
		setting->input_current_limit1 = pdata->input_current_limit;
		setting->charging_current_limit1 = pdata->charging_current_limit;
		is_basic = true;
	}

	ret = charger_dev_get_min_charging_current(info->chg1_dev, &ichg1_min);
	if (ret != -EOPNOTSUPP && pdata->charging_current_limit < ichg1_min) {
		pdata->charging_current_limit = 0;
		/* For TC_018, pleasae don't modify the format */
		chr_err("min_charging_current is too low %d %d\n",
			pdata->charging_current_limit, ichg1_min);
		is_basic = true;
	}

	ret = charger_dev_get_min_input_current(info->chg1_dev, &aicr1_min);
	if (ret != -EOPNOTSUPP && pdata->input_current_limit < aicr1_min) {
		pdata->input_current_limit = 0;
		/* For TC_018, pleasae don't modify the format */
		chr_err("min_input_current is too low %d %d\n",
			pdata->input_current_limit, aicr1_min);
		is_basic = true;
	}
	/* For TC_018, pleasae don't modify the format */
	chr_debug("m:%d chg1:%d,%d,%d,%d chg2:%d,%d,%d,%d dvchg1:%d sc:%d %d %d type:%d:%d usb_unlimited:%d usbif:%d usbsm:%d aicl:%d atm:%d bm:%d b:%d\n",
		info->config,
		_uA_to_mA(pdata->thermal_input_current_limit),
		_uA_to_mA(pdata->thermal_charging_current_limit),
		_uA_to_mA(pdata->input_current_limit),
		_uA_to_mA(pdata->charging_current_limit),
		_uA_to_mA(pdata2->thermal_input_current_limit),
		_uA_to_mA(pdata2->thermal_charging_current_limit),
		_uA_to_mA(pdata2->input_current_limit),
		_uA_to_mA(pdata2->charging_current_limit),
		_uA_to_mA(pdata_dvchg->thermal_input_current_limit),
		info->sc.pre_ibat,
		info->sc.sc_ibat,
		info->sc.solution,
		info->chr_type, info->pd_type,
		info->usb_unlimited,
		IS_ENABLED(CONFIG_USBIF_COMPLIANCE), info->usb_state,
		pdata->input_current_limit_by_aicl, info->atm_enabled,
		info->bootmode, is_basic);

	return is_basic;
}

static void mtk_basic_update_termination(struct mtk_charger *info, bool chg_done)
{
	u32 hw_cv_uV = 0, iterm_uA = 0;
	int hw_cv_mV, iterm_mA, vbat_mV, ibat_mA;

	if (chg_done)
		return;
	if (charger_dev_get_constant_voltage(info->chg1_dev, &hw_cv_uV) || !hw_cv_uV)
		hw_cv_uV = info->setting.cv;
	if (charger_dev_get_eoc_current(info->chg1_dev, &iterm_uA) || !iterm_uA)
		iterm_uA = 120000;
	hw_cv_mV = (int)(hw_cv_uV / 1000);
	iterm_mA = (int)(iterm_uA / 1000);
	if (hw_cv_mV <= 0)
		return;
	vbat_mV = get_battery_voltage(info);
	ibat_mA = get_battery_current(info);
	if (!info->term_en) {
		if (vbat_mV >= hw_cv_mV - 15 && ibat_mA >= 0 && ibat_mA <= iterm_mA + 100) {
			if (++info->term_ready_cnt >= 2) {
				charger_dev_enable_termination(info->chg1_dev, true);
				info->term_en = true;
			}
		} else {
			info->term_ready_cnt = 0;
		}
	} else {
		if (vbat_mV < hw_cv_mV - 30 || ibat_mA > iterm_mA + 180) {
			info->term_ready_cnt = 0;
			charger_dev_enable_termination(info->chg1_dev, false);
			info->term_en = false;
		}
	}
}

static bool mtk_basic_validate_chg_done(struct mtk_charger *info, bool chg_done)
{
	u32 hw_cv_uV = 0;
	int hw_cv_mV, vbat_mV;

	if (!chg_done || info->is_chg_done)
		return chg_done;
	if (charger_dev_get_constant_voltage(info->chg1_dev, &hw_cv_uV) || !hw_cv_uV)
		hw_cv_uV = info->setting.cv;
	hw_cv_mV = (int)(hw_cv_uV / 1000);
	vbat_mV = get_battery_voltage(info);
	if (hw_cv_mV > 0 && vbat_mV > 0 && vbat_mV < hw_cv_mV - 50 && info->false_eoc_retry < 3) {
		info->false_eoc_retry++;
		info->term_en = false;
		info->term_ready_cnt = 0;
		chr_err("%s premature HW EOC rejected: vbat=%d cv=%d retry=%u\n",
			__func__, vbat_mV, hw_cv_mV, info->false_eoc_retry);
		charger_dev_enable_termination(info->chg1_dev, false);
		charger_dev_enable(info->chg1_dev, false);
		msleep(50);
		charger_dev_enable(info->chg1_dev, true);
		return false;
	}
	return true;
}

static int do_algorithm(struct mtk_charger *info)
{
	struct chg_alg_device *alg;
	struct charger_data *pdata;
	struct chg_alg_notify notify;
	bool is_basic = true;
	bool chg_done = false;
	int i;
	int ret;
	int val = 0;
	//u32 curr = 0;
	pdata = &info->chg_data[CHG1_SETTING];
	if (charger_dev_is_charging_done(info->chg1_dev, &chg_done))
		chg_done = info->is_chg_done;
	chg_done = mtk_basic_validate_chg_done(info, chg_done);
	is_basic = select_charging_current_limit(info, &info->setting);

	if (info->is_chg_done != chg_done) {
		if (chg_done) {
			charger_dev_do_event(info->chg1_dev, EVENT_FULL, 0);
			info->polling_interval = CHARGING_FULL_INTERVAL;
			chr_err("%s battery full\n", __func__);
		} else {
			charger_dev_do_event(info->chg1_dev, EVENT_RECHARGE, 0);
			info->polling_interval = CHARGING_INTERVAL;
			chr_err("%s battery recharge\n", __func__);
		}
		power_supply_changed(info->psy1);
	}

	chr_debug("%s is_basic:%d\n", __func__, is_basic);
	if (is_basic != true) {
		is_basic = true;
		for (i = 0; i < MAX_ALG_NO; i++) {
			alg = info->alg[i];
			if (alg == NULL || skip_legacy_algorithm(info, alg))
				continue;

			if (info->enable_fast_charging_indicator &&
			    ((alg->alg_id & info->fast_charging_indicator) == 0))
				continue;

			if (!info->enable_hv_charging ||
			    pdata->charging_current_limit == 0 ||
			    pdata->input_current_limit == 0) {
				chg_alg_get_prop(alg, ALG_MAX_VBUS, &val);
				if (val > 5000)
					chg_alg_stop_algo(alg);
				chr_err("%s: alg:%s alg_vbus:%d\n", __func__,
					dev_name(&alg->dev), val);
				continue;
			}

			if (chg_done != info->is_chg_done) {
				if (chg_done) {
					notify.evt = EVT_FULL;
					notify.value = 0;
				} else {
					notify.evt = EVT_RECHARGE;
					notify.value = 0;
				}
				chg_alg_notifier_call(alg, &notify);
				chr_err("%s notify:%d\n", __func__, notify.evt);
			}

			set_algorithm_current_limit(info, alg);
			ret = chg_alg_is_algo_ready(alg);

			chr_err("%s %s ret:%s\n", __func__,
				dev_name(&alg->dev),
				chg_alg_state_to_str(ret));

			if (ret == ALG_INIT_FAIL || ret == ALG_TA_NOT_SUPPORT) {
				/* try next algorithm */
				continue;
			} else if (ret == ALG_TA_CHECKING || ret == ALG_DONE ||
						ret == ALG_NOT_READY) {
				/* wait checking , use basic first */
				is_basic = true;
				break;
			} else if (ret == ALG_READY || ret == ALG_RUNNING) {
				is_basic = false;
				if (chg_alg_start_algo(alg) == ALG_DONE)
					is_basic = true;
				break;
			} else {
				chr_err("algorithm ret is error");
				is_basic = true;
			}
		}
	} else {
		for (i = 0; i < MAX_ALG_NO; i++) {
			alg = info->alg[i];
			if (alg == NULL)
				continue;

			if (chg_alg_is_algo_running(alg)) {
				chg_alg_get_prop(alg, ALG_MAX_VBUS, &val);
				chg_alg_stop_algo(alg);
				chr_err("%s: Stop hv charging. en_hv:%d alg:%s alg_vbus:%d\n",
					__func__, info->enable_hv_charging,
					dev_name(&alg->dev), val);
			}
		}
	}
	info->is_chg_done = chg_done;

	if (is_basic == true) {
		//prize begin
		//charger_dev_get_input_current(info->chg1_dev, &curr);
		//pr_err("gezi charger_dev_get_input_current = %d\n",curr);
		//if(curr == 100000){
			
		//}else{
			charger_dev_set_input_current(info->chg1_dev,pdata->input_current_limit);
		//}
		
		charger_dev_set_charging_current(info->chg1_dev,pdata->charging_current_limit);
		//prize end
		chr_debug("%s:old_cv=%d,cv=%d, vbat_mon_en=%d\n",
			__func__,
			info->old_cv,
			info->setting.cv,
			info->setting.vbat_mon_en);
		if (info->old_cv == 0 || (info->old_cv != info->setting.cv)
		    || info->setting.vbat_mon_en == 0) {
			charger_dev_enable_6pin_battery_charging(
				info->chg1_dev, false);
			charger_dev_set_constant_voltage(info->chg1_dev,
				info->setting.cv);
			if (info->setting.vbat_mon_en && info->stop_6pin_re_en != 1)
				charger_dev_enable_6pin_battery_charging(
					info->chg1_dev, true);
			info->old_cv = info->setting.cv;
		} else {
			if (info->setting.vbat_mon_en && info->stop_6pin_re_en != 1) {
				info->stop_6pin_re_en = 1;
				charger_dev_enable_6pin_battery_charging(
					info->chg1_dev, true);
			}
		}
		mtk_basic_update_termination(info, chg_done);
	}

	if (pdata->input_current_limit == 0 ||
	    pdata->charging_current_limit == 0)
		charger_dev_enable(info->chg1_dev, false);
	else {
		alg = get_chg_alg_by_name("pe5");
		ret = chg_alg_is_algo_ready(alg);
		if (!(ret == ALG_READY || ret == ALG_RUNNING))
			charger_dev_enable(info->chg1_dev, true);
	}

	if (info->chg1_dev != NULL)
		charger_dev_dump_registers(info->chg1_dev);

	if (info->chg2_dev != NULL)
		charger_dev_dump_registers(info->chg2_dev);

	return 0;
}

static int enable_charging(struct mtk_charger *info,
						bool en)
{
	int i, ret, first_error = 0;
	struct chg_alg_device *alg;


	chr_err("%s %d\n", __func__, en);

	if (en == false) {
		for (i = 0; i < MAX_ALG_NO; i++) {
			alg = info->alg[i];
			if (alg == NULL)
				continue;
			ret = chg_alg_stop_algo(alg);
			if (ret && !first_error)
				first_error = ret;
		}
	}

	ret = charger_dev_enable(info->chg1_dev, en);
	if (ret)
		return first_error ? first_error : ret;
	ret = charger_dev_do_event(info->chg1_dev,
			en ? EVENT_RECHARGE : EVENT_DISCHARGE, 0);
	return first_error ? first_error : ret;
}

static int charger_dev_event(struct notifier_block *nb, unsigned long event,
				void *v)
{
	struct chg_alg_device *alg;
	struct chg_alg_notify notify;
	struct mtk_charger *info =
			container_of(nb, struct mtk_charger, chg1_nb);
	struct chgdev_notify *data = v;
	int i;

	chr_err("%s %lu\n", __func__, event);

	switch (event) {
	case CHARGER_DEV_NOTIFY_EOC:
		info->stop_6pin_re_en = 1;
		notify.evt = EVT_FULL;
		notify.value = 0;
		for (i = 0; i < 10; i++) {
			alg = info->alg[i];
			chg_alg_notifier_call(alg, &notify);
		}

		break;
	case CHARGER_DEV_NOTIFY_RECHG:
		pr_info("%s: recharge\n", __func__);
		break;
	case CHARGER_DEV_NOTIFY_SAFETY_TIMEOUT:
		info->safety_timeout = true;
		pr_info("%s: safety timer timeout\n", __func__);
		break;
	case CHARGER_DEV_NOTIFY_VBUS_OVP:
		info->vbusov_stat = data->vbusov_stat;
		pr_info("%s: vbus ovp = %d\n", __func__, info->vbusov_stat);
		break;
	case CHARGER_DEV_NOTIFY_BATPRO_DONE:
		info->batpro_done = true;
		info->setting.vbat_mon_en = 0;
		notify.evt = EVT_BATPRO_DONE;
		notify.value = 0;
		for (i = 0; i < 10; i++) {
			alg = info->alg[i];
			chg_alg_notifier_call(alg, &notify);
		}
		pr_info("%s: batpro_done = %d\n", __func__, info->batpro_done);
		break;
	default:
		return NOTIFY_DONE;
	}

	if (info->chg1_dev->is_polling_mode == false)
		_wake_up_charger(info);

	return NOTIFY_DONE;
}

static int to_alg_notify_evt(unsigned long evt)
{
	switch (evt) {
	case CHARGER_DEV_NOTIFY_VBUS_OVP:
		return EVT_VBUSOVP;
	case CHARGER_DEV_NOTIFY_IBUSOCP:
		return EVT_IBUSOCP;
	case CHARGER_DEV_NOTIFY_IBUSUCP_FALL:
		return EVT_IBUSUCP_FALL;
	case CHARGER_DEV_NOTIFY_BAT_OVP:
		return EVT_VBATOVP;
	case CHARGER_DEV_NOTIFY_IBATOCP:
		return EVT_IBATOCP;
	case CHARGER_DEV_NOTIFY_VBATOVP_ALARM:
		return EVT_VBATOVP_ALARM;
	case CHARGER_DEV_NOTIFY_VBUSOVP_ALARM:
		return EVT_VBUSOVP_ALARM;
	case CHARGER_DEV_NOTIFY_VOUTOVP:
		return EVT_VOUTOVP;
	case CHARGER_DEV_NOTIFY_VDROVP:
		return EVT_VDROVP;
	default:
		return -EINVAL;
	}
}

static int dvchg1_dev_event(struct notifier_block *nb, unsigned long event,
			    void *data)
{
	struct mtk_charger *info =
		container_of(nb, struct mtk_charger, dvchg1_nb);
	int alg_evt = to_alg_notify_evt(event);

	chr_info("%s %ld", __func__, event);
	if (alg_evt < 0)
		return NOTIFY_DONE;
	mtk_chg_alg_notify_call(info, alg_evt, 0);
	return NOTIFY_OK;
}

static int dvchg2_dev_event(struct notifier_block *nb, unsigned long event,
			    void *data)
{
	struct mtk_charger *info =
		container_of(nb, struct mtk_charger, dvchg2_nb);
	int alg_evt = to_alg_notify_evt(event);

	chr_info("%s %ld", __func__, event);
	if (alg_evt < 0)
		return NOTIFY_DONE;
	mtk_chg_alg_notify_call(info, alg_evt, 0);
	return NOTIFY_OK;
}


int mtk_basic_charger_init(struct mtk_charger *info)
{

	info->algo.do_algorithm = do_algorithm;
	info->algo.enable_charging = enable_charging;
	info->algo.do_event = charger_dev_event;
	info->algo.do_dvchg1_event = dvchg1_dev_event;
	info->algo.do_dvchg2_event = dvchg2_dev_event;
	//info->change_current_setting = mtk_basic_charging_current;
	return 0;
}
