// SPDX-License-Identifier: GPL-2.0
// SPDX-FileCopyrightText: 2026 The LineageOS Project
#include <assert.h>
#include <errno.h>
#include <stdarg.h>
#include <stdbool.h>
#include <stddef.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/types.h>

#define POWER_SUPPLY_TYPE_UNKNOWN 0
#define POWER_SUPPLY_TYPE_USB 4
#define EVENT_DISCHARGE 1
#define EVENT_RECHARGE 2

struct class {};
struct class_attribute {};
struct charger_device { int id; };
struct power_supply { void *drvdata; };
struct mutex { int locked; };
static void mutex_lock(struct mutex *m) { assert(!m->locked); m->locked = 1; }
static void mutex_unlock(struct mutex *m) { assert(m->locked); m->locked = 0; }

struct mtk_charger {
	struct mutex charger_lock;
	bool cmd_discharging;
	int chr_type;
	struct charger_device *chg1_dev;
	struct charger_device *chg2_dev;
};

static struct power_supply *g_psy;
static int g_refcount;
static int g_wake_calls;
static int g_changed_calls;
static int g_chg1_en_calls;
static bool g_chg1_last_en;
static int g_chg2_en_calls;
static int g_chg2_chip_calls;
static int g_last_event;

static struct power_supply *power_supply_get_by_name(const char *name)
{
	assert(strcmp(name, "mtk-master-charger") == 0);
	if (!g_psy)
		return NULL;
	g_refcount++;
	return g_psy;
}

static void power_supply_put(struct power_supply *psy)
{
	assert(psy == g_psy && g_refcount > 0);
	g_refcount--;
}

static void *power_supply_get_drvdata(struct power_supply *psy)
{
	return psy->drvdata;
}

static void power_supply_changed(struct power_supply *psy)
{
	assert(psy == g_psy);
	g_changed_calls++;
}

static void _wake_up_charger(struct mtk_charger *info)
{
	assert(info != NULL);
	g_wake_calls++;
}

static int charger_dev_enable(struct charger_device *dev, bool en)
{
	if (dev->id == 1) {
		g_chg1_en_calls++;
		g_chg1_last_en = en;
	} else {
		g_chg2_en_calls++;
	}
	return 0;
}

static int charger_dev_enable_chip(struct charger_device *dev, bool en)
{
	assert(dev->id == 2 && !en);
	g_chg2_chip_calls++;
	return 0;
}

static int charger_dev_do_event(struct charger_device *dev, int event, int arg)
{
	assert(dev->id == 1 && arg == 0);
	g_last_event = event;
	return 0;
}

static int kstrtouint(const char *s, unsigned int base, unsigned int *res)
{
	char *end = NULL;
	unsigned long v;

	assert(base == 10);
	if (!s || *s == '\0' || *s == '-')
		return -EINVAL;
	errno = 0;
	v = strtoul(s, &end, (int)base);
	if (errno || end == s)
		return -EINVAL;
	if (*end != '\0' && *end != '\n')
		return -EINVAL;
	if (v > 0xffffffffUL)
		return -ERANGE;
	*res = (unsigned int)v;
	return 0;
}

static int sysfs_emit(char *buf, const char *fmt, ...)
{
	va_list ap;
	int n;

	va_start(ap, fmt);
	n = vsnprintf(buf, 4096, fmt, ap);
	va_end(ap);
	return n;
}

#include "functions.h"

int main(void)
{
	struct charger_device chg1 = { .id = 1 };
	struct charger_device chg2 = { .id = 2 };
	struct mtk_charger info = {
		.cmd_discharging = false,
		.chr_type = POWER_SUPPLY_TYPE_USB,
		.chg1_dev = &chg1,
		.chg2_dev = &chg2,
	};
	struct power_supply psy = { .drvdata = &info };
	char buf[64];
	ssize_t r;

	g_psy = NULL;
	assert(show_cmd_charge_disable(NULL, NULL, buf) == -ENODEV);
	assert(store_cmd_charge_disable(NULL, NULL, "1\n", 2) == -ENODEV);
	assert(g_refcount == 0);

	g_psy = &psy;
	psy.drvdata = NULL;
	assert(show_cmd_charge_disable(NULL, NULL, buf) == -ENODEV);
	assert(store_cmd_charge_disable(NULL, NULL, "1\n", 2) == -ENODEV);
	assert(g_refcount == 0);

	psy.drvdata = &info;
	r = show_cmd_charge_disable(NULL, NULL, buf);
	assert(r == 2 && strcmp(buf, "0\n") == 0 && g_refcount == 0);

	assert(store_cmd_charge_disable(NULL, NULL, "1\n", 2) == 2);
	assert(info.cmd_discharging == true);
	assert(g_refcount == 0);
	assert(g_chg1_en_calls == 1 && g_chg1_last_en == false);
	assert(g_chg2_en_calls == 1 && g_chg2_chip_calls == 1);
	assert(g_last_event == EVENT_DISCHARGE);
	assert(g_wake_calls == 1 && g_changed_calls == 1);

	assert(store_cmd_charge_disable(NULL, NULL, "bad\n", 4) == -EINVAL);
	assert(store_cmd_charge_disable(NULL, NULL, "2\n", 2) == -EINVAL);
	assert(store_cmd_charge_disable(NULL, NULL, "", 0) == -EINVAL);
	assert(info.cmd_discharging == true);
	assert(g_refcount == 0);
	assert(g_wake_calls == 1 && g_changed_calls == 1);

	r = show_cmd_charge_disable(NULL, NULL, buf);
	assert(r == 2 && strcmp(buf, "1\n") == 0 && g_refcount == 0);

	assert(store_cmd_charge_disable(NULL, NULL, "0\n", 2) == 2);
	assert(info.cmd_discharging == false);
	assert(g_refcount == 0);
	assert(g_chg1_en_calls == 2 && g_chg1_last_en == true);
	assert(g_last_event == EVENT_RECHARGE);
	assert(g_wake_calls == 2 && g_changed_calls == 2);

	info.chr_type = POWER_SUPPLY_TYPE_UNKNOWN;
	assert(store_cmd_charge_disable(NULL, NULL, "1\n", 2) == 2);
	assert(info.cmd_discharging == true);
	assert(g_chg1_en_calls == 2);
	assert(g_wake_calls == 3 && g_changed_calls == 3);
	assert(g_refcount == 0);
	assert(!info.charger_lock.locked);

	return 0;
}
