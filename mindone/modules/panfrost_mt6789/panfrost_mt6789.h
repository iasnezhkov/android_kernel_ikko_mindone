/* SPDX-License-Identifier: GPL-2.0 */
/*
 * Copyright 2026 The LineageOS Project
 */

#ifndef __PANFROST_MT6789_H__
#define __PANFROST_MT6789_H__

#include <linux/bits.h>

struct panfrost_device;

#define MFG_TOP_CONFIG_PHANDLE		"mediatek,mfg-top-config"

#define MT6789_VSRAM_FLOOR_UV		750000
#define MT6789_MAX_SPREAD_UV		200000

#define MFG_CG_CON			0x020
#define MFG_CG_CON_EXT_MASK		(BIT(22) | BIT(23) | BIT(24) | BIT(25))
#define MFG_CG_CLR			0x024
#define MFG_CG_CLR_EN			BIT(0)
#define MFG_GLOBAL_CON			0x0B0
#define MFG_GLOBAL_CON_DIS_MASK		(BIT(9) | BIT(10))
#define MFG_GLOBAL_CON_SODI_MASK	BIT(8)
#define MFG_GLOBAL_CON_PWR_CG_FREE	BIT(19)
#define MFG_ASYNC_CON_3			0x0B4
#define MFG_ASYNC_CON_3_CG_FAXI		BIT(4)
#define MFG_QCHANNEL_CON		0xF60
#define MFG_QCHANNEL_CON_EN		BIT(0)
#define MFG_TIMESTAMP_CON		0x130
#define MFG_TIMESTAMP_CON_EN		0x3

int panfrost_mt6789_init(struct panfrost_device *pfdev);
void panfrost_mt6789_quirk(struct panfrost_device *pfdev);
int panfrost_mt6789_rails_init(struct panfrost_device *pfdev);
int panfrost_mt6789_rails_enable(struct panfrost_device *pfdev);
void panfrost_mt6789_rails_disable(struct panfrost_device *pfdev);

#endif
