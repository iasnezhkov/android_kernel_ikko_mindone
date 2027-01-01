/* SPDX-License-Identifier: GPL-2.0 */
/*
 * Copyright 2019 Collabora ltd.
 */

#ifndef __PANFROST_DEVFREQ_H__
#define __PANFROST_DEVFREQ_H__

#include <linux/devfreq.h>
#include <linux/hrtimer.h>
#include <linux/mutex.h>
#include <linux/pm_qos.h>
#include <linux/spinlock.h>
#include <linux/ktime.h>
#include <linux/workqueue.h>

struct devfreq;
struct icc_path;
struct thermal_cooling_device;

struct panfrost_device;

struct panfrost_devfreq {
	struct devfreq *devfreq;
	struct thermal_cooling_device *cooling;
	struct devfreq_simple_ondemand_data gov_data;
	struct dev_pm_qos_request boost_req;
	struct work_struct boost_work;
	struct hrtimer boost_timer;
	struct delayed_work boost_release_work;
	struct icc_path *icc_path;
	bool opp_of_table_added;
	bool opp_suspended;
	bool boost_req_added;
	bool boost_pending;
	bool boost_active;
	bool boost_compute;
	bool compute_boost;
	u32 cur_bw_kbps;
	u32 boost_target_khz;
	u32 boost_active_khz;
	struct mutex opp_lock;
	struct mutex boost_lock;

	unsigned long current_frequency;
	unsigned long min_freq;
	unsigned long fast_rate;

	ktime_t busy_time;
	ktime_t idle_time;
	u64 total_busy_ns;
	ktime_t time_last_update;
	ktime_t last_idle_time;
	u32 ewma_util;
	u32 last_util;
	u32 empty_windows;
	int busy_count;
	int compute_count;

	spinlock_t lock;
};

#define PANFROST_BOOST_FREQ_HZ		790000000UL

int panfrost_devfreq_init(struct panfrost_device *pfdev);
void panfrost_devfreq_fini(struct panfrost_device *pfdev);

void panfrost_devfreq_resume(struct panfrost_device *pfdev);
void panfrost_devfreq_suspend(struct panfrost_device *pfdev);
void panfrost_devfreq_update_bw_locked(struct panfrost_devfreq *pfdevfreq,
				       unsigned long freq, u32 util);

void panfrost_devfreq_record_busy(struct panfrost_devfreq *devfreq, bool compute);
void panfrost_devfreq_record_idle(struct panfrost_devfreq *devfreq, bool compute);
u64 panfrost_devfreq_get_busy_time_ns(struct panfrost_device *pfdev);

#endif
