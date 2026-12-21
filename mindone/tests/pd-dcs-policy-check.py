# SPDX-License-Identifier: GPL-2.0
# SPDX-FileCopyrightText: 2026 The LineageOS Project
import argparse
from pathlib import Path
import subprocess
import tempfile

CHECK = 'pd-dcs-policy'
SOURCE = 'mindone/modules/mtk_pd_charging/mtk_pd.c'
FLAGS = ['cc', '-std=gnu11', '-g', '-Wall', '-Wextra', '-Werror', '-Wno-unused-function',
         '-Wno-unused-parameter', '-Wno-sign-compare',
         '-fsanitize=address,undefined', '-fno-sanitize-recover=all']

STUBS = r'''
#include <assert.h>
#include <errno.h>
#include <stdbool.h>
#include <stdint.h>
#include <stdio.h>
#include <string.h>

typedef uint32_t u32;

#define pr_notice(...) ((void)0)
#define pd_err(...) ((void)0)
#define pd_dbg(...) ((void)0)
#define PD_VBUS_IR_DROP_THRESHOLD 1200
#define PD_FAIL_CURRENT 500000

enum { SINGLE_CHARGER = 0, DUAL_CHARGERS_IN_SERIES = 1 };
enum { CHG1 = 0, CHG2 = 1 };
enum { ALG_RUNNING = 2, ALG_DONE = 3 };
enum { PD_HW_READY = 2, PD_RUN = 4, PD_TUNING = 5, PD_POSTCC = 6 };

struct mutex { int locked; };
static void mutex_lock(struct mutex *m) { assert(!m->locked); m->locked = 1; }
static void mutex_unlock(struct mutex *m) { assert(m->locked); m->locked = 0; }

struct device { void *drvdata; };
struct chg_alg_device { struct device dev; int config; };
static void *dev_get_drvdata(struct device *d) { return d->drvdata; }

struct mtk_pd {
	struct mutex data_lock;
	int state;
	int cv;
	int input_current_limit1;
	int input_current_limit2;
	int charging_current_limit1;
	int charging_current_limit2;
	int dcs_input_current;
	int dcs_chg1_charger_current;
	int dcs_chg2_charger_current;
	int input_current1;
	int input_current2;
	int charging_current1;
	int charging_current2;
	int dual_polling_ieoc;
	int pd_stop_battery_soc;
	int ref_vbat;
	int vbat_threshold;
	int min_charger_voltage;
	bool enable_inductor_protect;
};

struct mock_hal {
	int uisoc;
	int vbus;
	int cur;
	int idx;
	bool chg2_chip_en;
	bool chg2_en;
	bool chg1_term;
	int chg1_ichg;
	int chg1_iin;
	int chg1_cv;
	int chg2_ichg;
	int chg2_iin;
	int chg2_cv;
	int chg1_mivr;
	int chg2_mivr_calls;
	int chg2_chip_on_calls;
	int chg2_chip_off_calls;
	int chg1_iin_at_chg2_on;
	int max_combined_iin;
	int pdc_reset_calls;
	int sc_calls;
};

static struct mock_hal hal;

static int pd_hal_get_min_input_current(struct chg_alg_device *a, int c, int *v) { (void)a; (void)c; (void)v; return -EOPNOTSUPP; }
static int pd_hal_get_min_charging_current(struct chg_alg_device *a, int c, int *v) { (void)a; (void)c; (void)v; return -EOPNOTSUPP; }
static bool pd_hal_is_chip_enable(struct chg_alg_device *a, int c) { (void)a; assert(c == CHG2); return hal.chg2_chip_en; }
static int pd_hal_charger_enable_chip(struct chg_alg_device *a, int c, bool en)
{
	(void)a;
	assert(c == CHG2);
	hal.chg2_chip_en = en;
	if (en) {
		hal.chg2_chip_on_calls++;
		hal.chg1_iin_at_chg2_on = hal.chg1_iin;
	} else {
		hal.chg2_chip_off_calls++;
	}
	return 0;
}
static int pd_hal_enable_charger(struct chg_alg_device *a, int c, bool en) { (void)a; assert(c == CHG2); hal.chg2_en = en; return 0; }
static int pd_hal_get_input_current(struct chg_alg_device *a, int c, unsigned int *ua)
{
	(void)a;
	*ua = (unsigned int)(c == CHG1 ? hal.chg1_iin : hal.chg2_iin);
	return 0;
}
static int pd_hal_set_input_current(struct chg_alg_device *a, int c, int ua)
{
	(void)a;
	if (c == CHG1) hal.chg1_iin = ua; else hal.chg2_iin = ua;
	if (hal.chg2_chip_en && hal.chg1_iin + hal.chg2_iin > hal.max_combined_iin)
		hal.max_combined_iin = hal.chg1_iin + hal.chg2_iin;
	return 0;
}
static int pd_hal_set_charging_current(struct chg_alg_device *a, int c, int ua)
{
	(void)a;
	if (c == CHG1) hal.chg1_ichg = ua; else hal.chg2_ichg = ua;
	return 0;
}
static int pd_hal_set_cv(struct chg_alg_device *a, int c, int uv)
{
	(void)a;
	if (c == CHG1) hal.chg1_cv = uv; else hal.chg2_cv = uv;
	return 0;
}
static int pd_hal_set_mivr(struct chg_alg_device *a, int c, int uv)
{
	(void)a;
	(void)c;
	hal.chg1_mivr = uv;
	if (hal.chg2_chip_en)
		hal.chg2_mivr_calls++;
	return 0;
}
static int pd_hal_set_eoc_current(struct chg_alg_device *a, int c, int ua) { (void)a; (void)c; (void)ua; return 0; }
static int pd_hal_enable_termination(struct chg_alg_device *a, int c, bool en) { (void)a; assert(c == CHG1); hal.chg1_term = en; return 0; }
static int pd_hal_safety_check(struct chg_alg_device *a, int ua) { (void)a; (void)ua; return -EOPNOTSUPP; }
static int pd_hal_get_uisoc(struct chg_alg_device *a) { (void)a; return hal.uisoc; }
static int __mtk_pdc_get_setting(struct chg_alg_device *a, int *vbus, int *cur, int *idx)
{
	(void)a;
	*vbus = hal.vbus;
	*cur = hal.cur;
	*idx = hal.idx;
	return 0;
}
static int __mtk_pdc_setup(struct chg_alg_device *a, int idx) { (void)a; (void)idx; return 0; }
static void mtk_pdc_reset(struct chg_alg_device *a) { (void)a; hal.pdc_reset_calls++; }
static void mtk_pd_input_current_protection(struct chg_alg_device *a, int vbus) { (void)a; (void)vbus; }
static int pd_sc_set_charger(struct chg_alg_device *a) { (void)a; hal.sc_calls++; return 0; }
'''

TESTS = r'''
static void init_pd(struct mtk_pd *pd, struct chg_alg_device *alg)
{
	memset(pd, 0, sizeof(*pd));
	memset(alg, 0, sizeof(*alg));
	memset(&hal, 0, sizeof(hal));
	alg->dev.drvdata = pd;
	alg->config = DUAL_CHARGERS_IN_SERIES;
	pd->state = PD_RUN;
	pd->cv = 4400000;
	pd->input_current_limit1 = 2000000;
	pd->input_current_limit2 = -1;
	pd->charging_current_limit1 = 2000000;
	pd->charging_current_limit2 = 2000000;
	pd->dcs_input_current = 3000000;
	pd->dcs_chg1_charger_current = 1680000;
	pd->dcs_chg2_charger_current = 1680000;
	pd->dual_polling_ieoc = 60000;
	pd->pd_stop_battery_soc = 80;
	pd->min_charger_voltage = 4600000;
	hal.uisoc = 50;
}

int main(void)
{
	struct mtk_pd pd;
	struct chg_alg_device alg;

	init_pd(&pd, &alg);
	hal.vbus = 5000;
	hal.cur = 2000;
	hal.idx = 0;
	hal.chg1_term = true;
	assert(__pd_run(&alg) == ALG_RUNNING);
	assert(!hal.chg2_chip_en && !hal.chg2_en && hal.chg2_chip_on_calls == 0);
	assert(!hal.chg1_term);
	assert(hal.chg1_iin == 2000000 && hal.chg1_ichg == 1680000 && hal.chg1_cv == 4400000);

	init_pd(&pd, &alg);
	pd.cv = 4040000;
	hal.chg1_iin = 2000000;
	hal.vbus = 9000;
	hal.cur = 2000;
	hal.idx = 1;
	assert(__pd_run(&alg) == ALG_RUNNING);
	assert(hal.chg2_chip_en && hal.chg2_en && hal.chg2_chip_on_calls == 1);
	assert(hal.chg1_iin == 1000000 && hal.chg2_iin == 1000000);
	assert(hal.chg1_iin + hal.chg2_iin <= 2000000);
	assert(hal.chg1_iin_at_chg2_on == 1000000);
	assert(hal.chg2_cv == 4040000 && hal.chg1_cv == 4040000);
	assert(hal.chg2_mivr_calls == 1 && hal.chg1_mivr == 7800000);
	assert(!hal.chg1_term);

	pd.state = PD_TUNING;
	pd.input_current_limit1 = 1500000;
	assert(__pd_run(&alg) == ALG_RUNNING);
	assert(hal.chg1_iin == 800000 && hal.chg2_iin == 700000);
	assert(hal.chg1_iin + hal.chg2_iin <= 1500000);

	pd.state = PD_RUN;
	pd.input_current_limit1 = 2000000;
	pd.input_current_limit2 = 500000;
	assert(__pd_run(&alg) == ALG_RUNNING);
	assert(hal.chg1_iin == 1500000 && hal.chg2_iin == 500000);
	hal.max_combined_iin = 0;
	pd.input_current_limit2 = -1;
	assert(__pd_run(&alg) == ALG_RUNNING);
	assert(hal.chg1_iin == 1000000 && hal.chg2_iin == 1000000);
	assert(hal.max_combined_iin <= 2000000);

	pd.state = PD_RUN;
	pd.charging_current_limit2 = 0;
	assert(__pd_run(&alg) == ALG_DONE);
	assert(!hal.chg2_chip_en && !hal.chg2_en);
	assert(pd.state == PD_HW_READY);
	assert(hal.pdc_reset_calls == 1);

	init_pd(&pd, &alg);
	hal.vbus = 9000;
	hal.cur = 2000;
	hal.idx = 1;
	assert(__pd_run(&alg) == ALG_RUNNING);
	assert(hal.chg2_chip_en && hal.chg2_en);
	hal.uisoc = 80;
	assert(__pd_run(&alg) == ALG_DONE);
	assert(!hal.chg2_chip_en && !hal.chg2_en);
	assert(!hal.chg1_term);
	assert(pd.state == PD_HW_READY);

	init_pd(&pd, &alg);
	hal.vbus = 9000;
	hal.cur = 2000;
	hal.idx = 1;
	hal.chg2_chip_en = true;
	hal.chg2_en = true;
	hal.chg1_term = true;
	pd.state = PD_POSTCC;
	assert(__pd_run(&alg) == ALG_RUNNING);
	assert(!hal.chg2_chip_en && !hal.chg2_en && !hal.chg1_term);

	return 0;
}
'''

MUTATIONS = [
    ('enable CHG2 at 5V', 'bool chg2_enable = vbus > 5000;', 'bool chg2_enable = true;'),
    ('enable CHG1 termination at 5V',
     '\t\tpd_hal_enable_termination(alg, CHG1, false);\n\t} else if (pd->state == PD_RUN) {',
     '\t\tpd_hal_enable_termination(alg, CHG1, true);\n\t} else if (pd->state == PD_RUN) {'),
    ('drop CHG2 CV programming',
     '\t\tpd_hal_set_cv(alg, CHG2, pd->cv);\n\t\tif (!chg2_chip_enabled)\n\t\t\tpd_hal_charger_enable_chip(alg, CHG2, true);\n\t\tpd_hal_enable_charger(alg, CHG2, true);\n\t\tif (!chg2_chip_enabled) {\n\t\t\tmivr = pd->min_charger_voltage / 1000;\n\t\t\tif (vbus > PD_VBUS_IR_DROP_THRESHOLD &&\n\t\t\t    (unsigned int)(vbus - PD_VBUS_IR_DROP_THRESHOLD) > mivr)\n\t\t\t\tmivr = vbus - PD_VBUS_IR_DROP_THRESHOLD;\n\t\t\tpd_hal_set_mivr(alg, CHG1, mivr * 1000);\n\t\t}\n\n\t\tpd_hal_set_eoc_current(alg, CHG1,',
     '\t\tif (!chg2_chip_enabled)\n\t\t\tpd_hal_charger_enable_chip(alg, CHG2, true);\n\t\tpd_hal_enable_charger(alg, CHG2, true);\n\t\tif (!chg2_chip_enabled) {\n\t\t\tmivr = pd->min_charger_voltage / 1000;\n\t\t\tif (vbus > PD_VBUS_IR_DROP_THRESHOLD &&\n\t\t\t    (unsigned int)(vbus - PD_VBUS_IR_DROP_THRESHOLD) > mivr)\n\t\t\t\tmivr = vbus - PD_VBUS_IR_DROP_THRESHOLD;\n\t\t\tpd_hal_set_mivr(alg, CHG1, mivr * 1000);\n\t\t}\n\n\t\tpd_hal_set_eoc_current(alg, CHG1,'),
    ('drop SOC 80 exit', 'if (uisoc >= pd->pd_stop_battery_soc ||', 'if (0 && (uisoc >= pd->pd_stop_battery_soc ||'),
    ('drop CHG2 MIVR sync', 'pd_hal_set_mivr(alg, CHG1, mivr * 1000);\n\t\t}\n\n\t\tpd_hal_set_eoc_current(alg, CHG1,',
     '(void)mivr;\n\t\t}\n\n\t\tpd_hal_set_eoc_current(alg, CHG1,'),
    ('drop 9V input current split', 'if (chg2_enable && (pd->state == PD_RUN || pd->state == PD_TUNING)) {',
     'if (0 && chg2_enable && (pd->state == PD_RUN || pd->state == PD_TUNING)) {'),
    ('enable CHG2 before lowering CHG1 IINLIM',
     '\t\t} else {\n\t\t\tpd_hal_set_input_current(alg, CHG1, pd->input_current1);\n\t\t\tpd_hal_set_input_current(alg, CHG2, pd->input_current2);\n\t\t}\n\t\tpd_hal_set_charging_current(alg, CHG2, pd->charging_current2);\n\t\tpd_hal_set_cv(alg, CHG2, pd->cv);\n\t\tif (!chg2_chip_enabled)\n\t\t\tpd_hal_charger_enable_chip(alg, CHG2, true);\n\t\tpd_hal_enable_charger(alg, CHG2, true);\n\t\tif (!chg2_chip_enabled) {\n\t\t\tmivr = pd->min_charger_voltage / 1000;\n\t\t\tif (vbus > PD_VBUS_IR_DROP_THRESHOLD &&\n\t\t\t    (unsigned int)(vbus - PD_VBUS_IR_DROP_THRESHOLD) > mivr)\n\t\t\t\tmivr = vbus - PD_VBUS_IR_DROP_THRESHOLD;\n\t\t\tpd_hal_set_mivr(alg, CHG1, mivr * 1000);\n\t\t}\n\n\t\tpd_hal_set_eoc_current(alg, CHG1,',
     '\t\t} else {\n\t\t\tpd_hal_set_input_current(alg, CHG2, pd->input_current2);\n\t\t}\n\t\tpd_hal_set_charging_current(alg, CHG2, pd->charging_current2);\n\t\tpd_hal_set_cv(alg, CHG2, pd->cv);\n\t\tif (!chg2_chip_enabled)\n\t\t\tpd_hal_charger_enable_chip(alg, CHG2, true);\n\t\tpd_hal_enable_charger(alg, CHG2, true);\n\t\tif (!chg2_chip_enabled) {\n\t\t\tmivr = pd->min_charger_voltage / 1000;\n\t\t\tif (vbus > PD_VBUS_IR_DROP_THRESHOLD &&\n\t\t\t    (unsigned int)(vbus - PD_VBUS_IR_DROP_THRESHOLD) > mivr)\n\t\t\t\tmivr = vbus - PD_VBUS_IR_DROP_THRESHOLD;\n\t\t\tpd_hal_set_mivr(alg, CHG1, mivr * 1000);\n\t\t}\n\n\t\tpd_hal_set_eoc_current(alg, CHG1,'),
    ('skip CHG2 disable on early zero limit',
     '\t\tpr_notice("input/charging current is 0, end PD\\n");\n\t\tpd_hal_enable_charger(alg, CHG2, false);\n\t\tpd_hal_charger_enable_chip(alg, CHG2, false);',
     '\t\tpr_notice("input/charging current is 0, end PD\\n");'),
    ('leave pd->state stuck on zero limit',
     '\t\tpd_hal_enable_termination(alg, CHG1, false);\n\t\tmtk_pdc_reset(alg);\n\t\tpd->state = PD_HW_READY;\n\t\treturn -1;\n\t}\n\n\tmutex_lock(&pd->data_lock);',
     '\t\tpd_hal_enable_termination(alg, CHG1, false);\n\t\treturn -1;\n\t}\n\n\tmutex_lock(&pd->data_lock);'),
]


def extract_funcs(source):
    s = source.index('static int pd_dcs_set_charger(')
    e = source.index('static int _pd_start_algo(', s)
    return source[s:e]


def build_and_run(source, work, tag):
    c_path = work / (tag + '.c')
    bin_path = work / tag
    c_path.write_text(STUBS + '\n' + extract_funcs(source) + '\n' + TESTS)
    comp = subprocess.run(FLAGS + [str(c_path), '-o', str(bin_path)], capture_output=True, text=True)
    if comp.returncode:
        return False, 'compile: ' + comp.stderr.strip().splitlines()[0]
    run = subprocess.run([str(bin_path)], capture_output=True, text=True)
    if run.returncode:
        return False, 'run: ' + (run.stderr.strip().splitlines()[-1] if run.stderr.strip() else str(run.returncode))
    return True, 'ok'


def main():
    parser = argparse.ArgumentParser(description='Verify PD dual-charger 5V/9V gating, CHG2 CV/MIVR, and SOC exit.')
    parser.add_argument('tree', type=Path)
    args = parser.parse_args()
    tree = args.tree.resolve()
    source = (tree / SOURCE).read_text()
    with tempfile.TemporaryDirectory(prefix='pd-dcs-') as d:
        work = Path(d)
        ok, msg = build_and_run(source, work, 'real')
        if not ok:
            raise SystemExit(CHECK + ': real driver failed: ' + msg)
        for idx, (label, old, new) in enumerate(MUTATIONS):
            if source.count(old) != 1:
                raise SystemExit(CHECK + ': mutation does not match once: ' + label)
            ok, _ = build_and_run(source.replace(old, new, 1), work, 'mut%d' % idx)
            if ok:
                raise SystemExit(CHECK + ': mutation survived: ' + label)
    print('PASS %s: 5V single-chg + 9V dual-chg CV/MIVR + SOC80/POSTCC exit + %d mutations caught' % (CHECK, len(MUTATIONS)))


if __name__ == '__main__':
    main()
