// SPDX-License-Identifier: GPL-2.0
/*
 * Copyright 2019 Collabora ltd.
 */

#include <linux/clk.h>
#include <linux/devfreq.h>
#include <linux/devfreq_cooling.h>
#include <linux/interconnect.h>
#include <linux/math64.h>
#include <linux/moduleparam.h>
#include <linux/nvmem-consumer.h>
#include <linux/platform_device.h>
#include <linux/pm_opp.h>

#include "panfrost_device.h"
#include "panfrost_devfreq.h"

#define PANFROST_BOOST_FREQ_KHZ		790000U
#define PANFROST_COMPUTE_BOOST_KHZ	1003000U
#define PANFROST_COMPUTE_BUSY_NS	(9ULL * NSEC_PER_MSEC)
#define PANFROST_PURE_COMPUTE_BUSY_NS	(1500ULL * NSEC_PER_USEC)
#define PANFROST_PERF_BW_FREQ_HZ	700000000UL
#define PANFROST_MID_BW_FREQ_HZ		545000000UL
#define PANFROST_BOOST_IDLE_GAP_NS	(40ULL * NSEC_PER_MSEC)
#define PANFROST_BOOST_DELAY_NS		(1500ULL * NSEC_PER_USEC)
#define PANFROST_BOOST_HOLD_MS		50U
#define PANFROST_COMPUTE_BOOST_HOLD_MS	250U
#define PANFROST_MIN_SAMPLE_NS		(3ULL * NSEC_PER_MSEC)
#define PANFROST_GPU_LOW_BW_UTIL	12U
#define PANFROST_GPU_PERF_BW_UTIL	45U
#define PANFROST_GPU_LOW_BW_KBPS	5100000U
#define PANFROST_GPU_MID_BW_KBPS	7600000U
#define PANFROST_GPU_PERF_BW_KBPS	10200000U
#define PANFROST_GOV_UPTHRESHOLD	30U
#define PANFROST_GOV_DOWNDIFFERENTIAL	8U

static unsigned int devfreq_boost_hold_ms = PANFROST_BOOST_HOLD_MS;
module_param(devfreq_boost_hold_ms, uint, 0644);

static unsigned int compute_boost_hold_ms = PANFROST_COMPUTE_BOOST_HOLD_MS;
module_param(compute_boost_hold_ms, uint, 0644);

static unsigned int devfreq_boost_khz = PANFROST_BOOST_FREQ_KHZ;
module_param(devfreq_boost_khz, uint, 0644);

static unsigned int compute_boost_khz = PANFROST_COMPUTE_BOOST_KHZ;
module_param(compute_boost_khz, uint, 0644);

static unsigned int gov_upthreshold = PANFROST_GOV_UPTHRESHOLD;
module_param(gov_upthreshold, uint, 0644);

static unsigned int panfrost_devfreq_gov_upthreshold(void)
{
	return clamp_t(unsigned int, READ_ONCE(gov_upthreshold),
		       PANFROST_GOV_DOWNDIFFERENTIAL + 1U, 95U);
}

void panfrost_devfreq_update_bw_locked(struct panfrost_devfreq *pfdevfreq,
				       unsigned long freq, u32 util)
{
	bool compute = READ_ONCE(pfdevfreq->compute_boost);
	u32 want_bw = 0;

	if (!pfdevfreq->icc_path)
		return;

	if (!pfdevfreq->opp_suspended) {
		if (freq >= PANFROST_PERF_BW_FREQ_HZ &&
		    (compute || util >= PANFROST_GPU_PERF_BW_UTIL))
			want_bw = PANFROST_GPU_PERF_BW_KBPS;
		else if (freq >= PANFROST_MID_BW_FREQ_HZ)
			want_bw = PANFROST_GPU_MID_BW_KBPS;
		else if (util >= PANFROST_GPU_LOW_BW_UTIL)
			want_bw = PANFROST_GPU_LOW_BW_KBPS;
	}
	if (want_bw == pfdevfreq->cur_bw_kbps)
		return;

	if (!icc_set_bw(pfdevfreq->icc_path, 0, want_bw))
		pfdevfreq->cur_bw_kbps = want_bw;
}

static void panfrost_devfreq_boost_work(struct work_struct *work)
{
	struct panfrost_devfreq *pfdevfreq =
		container_of(work, struct panfrost_devfreq, boost_work);
	unsigned long irqflags;
	u32 target_khz;
	bool compute;

	if (!pfdevfreq->boost_req_added)
		return;

	mutex_lock(&pfdevfreq->boost_lock);
	spin_lock_irqsave(&pfdevfreq->lock, irqflags);
	target_khz = pfdevfreq->boost_target_khz;
	compute = pfdevfreq->boost_compute &&
		  pfdevfreq->compute_count > 0 &&
		  pfdevfreq->busy_count == pfdevfreq->compute_count;
	if (target_khz && pfdevfreq->boost_compute && !compute) {
		target_khz = 0;
		pfdevfreq->boost_target_khz = pfdevfreq->boost_active_khz;
		pfdevfreq->boost_compute = false;
	}
	pfdevfreq->boost_pending = false;
	if (target_khz)
		pfdevfreq->boost_active_khz = target_khz;
	spin_unlock_irqrestore(&pfdevfreq->lock, irqflags);

	if (target_khz) {
		unsigned int hold_ms = compute ?
			clamp_t(unsigned int, READ_ONCE(compute_boost_hold_ms), 10U, 5000U) :
			clamp_t(unsigned int, READ_ONCE(devfreq_boost_hold_ms), 10U, 5000U);

		WRITE_ONCE(pfdevfreq->compute_boost, compute);
		WRITE_ONCE(pfdevfreq->boost_active, true);
		dev_pm_qos_update_request(&pfdevfreq->boost_req, (s32)target_khz);
		mod_delayed_work(system_highpri_wq, &pfdevfreq->boost_release_work,
				 msecs_to_jiffies(hold_ms));
	}
	mutex_unlock(&pfdevfreq->boost_lock);
}

static enum hrtimer_restart panfrost_devfreq_boost_timer(struct hrtimer *timer)
{
	struct panfrost_devfreq *pfdevfreq =
		container_of(timer, struct panfrost_devfreq, boost_timer);

	queue_work(system_highpri_wq, &pfdevfreq->boost_work);
	return HRTIMER_NORESTART;
}

static void panfrost_devfreq_boost_release_work(struct work_struct *work)
{
	struct panfrost_devfreq *pfdevfreq =
		container_of(work, struct panfrost_devfreq,
			     boost_release_work.work);
	unsigned long irqflags;

	if (!pfdevfreq->boost_req_added)
		return;

	mutex_lock(&pfdevfreq->boost_lock);
	if (!delayed_work_pending(&pfdevfreq->boost_release_work)) {
		bool pending;
		bool active;
		bool busy;

		spin_lock_irqsave(&pfdevfreq->lock, irqflags);
		pending = pfdevfreq->boost_pending;
		active = pfdevfreq->boost_active_khz != 0;
		busy = pfdevfreq->busy_count > 0 &&
		       (pfdevfreq->boost_target_khz || pfdevfreq->boost_active_khz);
		if (!pending && !busy) {
			pfdevfreq->boost_target_khz = 0;
			pfdevfreq->boost_active_khz = 0;
			pfdevfreq->boost_compute = false;
		}
		spin_unlock_irqrestore(&pfdevfreq->lock, irqflags);

		if (busy || (pending && active)) {
			unsigned int hold_ms = READ_ONCE(pfdevfreq->compute_boost) ?
				clamp_t(unsigned int, READ_ONCE(compute_boost_hold_ms), 10U, 5000U) :
				clamp_t(unsigned int, READ_ONCE(devfreq_boost_hold_ms), 10U, 5000U);

			mod_delayed_work(system_highpri_wq,
					 &pfdevfreq->boost_release_work,
					 msecs_to_jiffies(hold_ms));
		} else if (!pending) {
			WRITE_ONCE(pfdevfreq->compute_boost, false);
			WRITE_ONCE(pfdevfreq->boost_active, false);
			dev_pm_qos_update_request(&pfdevfreq->boost_req, 0);
		}
	}
	mutex_unlock(&pfdevfreq->boost_lock);
}

static void panfrost_devfreq_update_utilization(struct panfrost_devfreq *pfdevfreq)
{
	ktime_t now, last, delta;

	now = ktime_get();
	last = pfdevfreq->time_last_update;
	delta = ktime_sub(now, last);

	if (pfdevfreq->busy_count > 0) {
		pfdevfreq->busy_time = ktime_add(pfdevfreq->busy_time, delta);
		pfdevfreq->total_busy_ns += ktime_to_ns(delta);
	} else {
		pfdevfreq->idle_time = ktime_add(pfdevfreq->idle_time, delta);
	}

	pfdevfreq->time_last_update = now;
}

static int panfrost_devfreq_target(struct device *dev, unsigned long *freq,
				   u32 flags)
{
	struct panfrost_device *pfdev = dev_get_drvdata(dev);
	struct dev_pm_opp *opp;
	int err;

	opp = devfreq_recommended_opp(dev, freq, flags);
	if (IS_ERR(opp))
		return PTR_ERR(opp);

	mutex_lock(&pfdev->pfdevfreq.opp_lock);
	if (pfdev->pfdevfreq.opp_suspended) {
		WRITE_ONCE(pfdev->pfdevfreq.current_frequency, *freq);
		mutex_unlock(&pfdev->pfdevfreq.opp_lock);
		dev_pm_opp_put(opp);
		return 0;
	}

	if (pfdev->pfdevfreq.current_frequency == *freq) {
		panfrost_devfreq_update_bw_locked(&pfdev->pfdevfreq, *freq,
						  READ_ONCE(pfdev->pfdevfreq.last_util));
		mutex_unlock(&pfdev->pfdevfreq.opp_lock);
		dev_pm_opp_put(opp);
		return 0;
	}

	err = dev_pm_opp_set_opp(dev, opp);
	if (!err) {
		WRITE_ONCE(pfdev->pfdevfreq.current_frequency, *freq);
		panfrost_devfreq_update_bw_locked(&pfdev->pfdevfreq, *freq,
						  READ_ONCE(pfdev->pfdevfreq.last_util));
	}
	mutex_unlock(&pfdev->pfdevfreq.opp_lock);
	dev_pm_opp_put(opp);

	return err;
}

static void panfrost_devfreq_reset(struct panfrost_devfreq *pfdevfreq)
{
	pfdevfreq->busy_time = 0;
	pfdevfreq->idle_time = 0;
	pfdevfreq->time_last_update = ktime_get();
}

static int panfrost_devfreq_get_dev_status(struct device *dev,
					   struct devfreq_dev_status *status)
{
	struct panfrost_device *pfdev = dev_get_drvdata(dev);
	struct panfrost_devfreq *pfdevfreq = &pfdev->pfdevfreq;
	unsigned long irqflags;
	u64 raw_busy, raw_total;
	u32 cur_util, smoothed;

	status->current_frequency =
		READ_ONCE(pfdevfreq->current_frequency) ?: clk_get_rate(pfdev->clock);

	spin_lock_irqsave(&pfdevfreq->lock, irqflags);

	panfrost_devfreq_update_utilization(pfdevfreq);

	raw_total = ktime_to_ns(ktime_add(pfdevfreq->busy_time,
					  pfdevfreq->idle_time));
	raw_busy = ktime_to_ns(pfdevfreq->busy_time);

	if (raw_total >= PANFROST_MIN_SAMPLE_NS) {
		cur_util = min_t(u32, 100U,
				 div64_u64(raw_busy * 100ULL, raw_total));
		if (cur_util == 0U) {
			pfdevfreq->empty_windows++;
			if (pfdevfreq->empty_windows >= 4U) {
				pfdevfreq->ewma_util = 0U;
				if (pfdevfreq->boost_req_added &&
				    (pfdevfreq->boost_target_khz ||
				     pfdevfreq->boost_active_khz) &&
				    !pfdevfreq->boost_pending &&
				    !pfdevfreq->boost_compute &&
				    !READ_ONCE(pfdevfreq->compute_boost) &&
				    pfdevfreq->busy_count == 0)
					mod_delayed_work(system_highpri_wq,
							 &pfdevfreq->boost_release_work,
							 0);
			} else {
				pfdevfreq->ewma_util =
					(pfdevfreq->ewma_util * 3U) / 4U;
			}
		} else {
			pfdevfreq->empty_windows = 0U;
			if (cur_util >= pfdevfreq->ewma_util)
				pfdevfreq->ewma_util = cur_util;
			else
				pfdevfreq->ewma_util =
					(pfdevfreq->ewma_util * 3U + cur_util) / 4U;
		}
		smoothed = pfdevfreq->ewma_util;
		WRITE_ONCE(pfdevfreq->last_util, smoothed);
		status->total_time = raw_total;
		status->busy_time = min_t(u64, raw_total,
					  div64_u64(raw_total * (u64)smoothed, 100ULL));
		panfrost_devfreq_reset(pfdevfreq);
	} else {
		smoothed = pfdevfreq->ewma_util;
		status->total_time = PANFROST_MIN_SAMPLE_NS;
		status->busy_time = div64_u64(PANFROST_MIN_SAMPLE_NS * (u64)smoothed, 100ULL);
	}
	pfdevfreq->gov_data.upthreshold = panfrost_devfreq_gov_upthreshold();

	spin_unlock_irqrestore(&pfdevfreq->lock, irqflags);

	dev_dbg(pfdev->dev, "busy %lu total %lu %lu %% freq %lu MHz\n",
		status->busy_time, status->total_time,
		status->total_time >= 100 ? status->busy_time / (status->total_time / 100) : 0,
		status->current_frequency / 1000 / 1000);

	return 0;
}

static struct devfreq_dev_profile panfrost_devfreq_profile = {
	.timer = DEVFREQ_TIMER_DELAYED,
	.polling_ms = 16,
	.target = panfrost_devfreq_target,
	.get_dev_status = panfrost_devfreq_get_dev_status,
};

static int panfrost_read_speedbin(struct device *dev)
{
	u32 val;
	int ret;

	ret = nvmem_cell_read_variable_le_u32(dev, "speed-bin", &val);
	if (ret) {

		if (ret != -ENOENT && ret != -EOPNOTSUPP) {
			DRM_DEV_ERROR(dev, "Cannot read speed-bin (%d).", ret);
			return ret;
		}

		return 0;
	}
	DRM_DEV_DEBUG(dev, "Using speed-bin = 0x%x\n", val);

	return devm_pm_opp_set_supported_hw(dev, &val, 1);
}

int panfrost_devfreq_init(struct panfrost_device *pfdev)
{
	int ret;
	struct dev_pm_opp *opp;
	unsigned long cur_freq;
	struct device *dev = &pfdev->pdev->dev;
	struct devfreq *devfreq;
	struct thermal_cooling_device *cooling;
	struct panfrost_devfreq *pfdevfreq = &pfdev->pfdevfreq;
	unsigned long freq = ULONG_MAX;
	unsigned long min_freq = 0;

	if (pfdev->comp->num_supplies > 1) {

		DRM_DEV_INFO(dev, "More than 1 supply is not supported yet\n");
		return 0;
	}

	ret = panfrost_read_speedbin(dev);
	if (ret)
		return ret;

	ret = devm_pm_opp_set_regulators(dev, pfdev->comp->supply_names);
	if (ret) {

		if (ret != -ENODEV) {
			if (ret != -EPROBE_DEFER)
				DRM_DEV_ERROR(dev, "Couldn't set OPP regulators\n");
			return ret;
		}
	}

	ret = devm_pm_opp_of_add_table(dev);
	if (ret) {

		if (ret == -ENODEV)
			ret = 0;
		return ret;
	}
	pfdevfreq->opp_of_table_added = true;

	spin_lock_init(&pfdevfreq->lock);
	mutex_init(&pfdevfreq->boost_lock);

	panfrost_devfreq_reset(pfdevfreq);

	cur_freq = clk_get_rate(pfdev->clock);

	opp = devfreq_recommended_opp(dev, &cur_freq, 0);
	if (IS_ERR(opp))
		return PTR_ERR(opp);

	panfrost_devfreq_profile.initial_freq = cur_freq;

	WRITE_ONCE(pfdevfreq->current_frequency, cur_freq);

	ret = dev_pm_opp_set_opp(dev, opp);
	dev_pm_opp_put(opp);
	if (ret) {
		DRM_DEV_ERROR(dev, "Couldn't set recommended OPP\n");
		return ret;
	}

	opp = dev_pm_opp_find_freq_ceil(dev, &min_freq);
	if (IS_ERR(opp))
		return PTR_ERR(opp);
	pfdevfreq->min_freq = min_freq;

	dev_pm_opp_put(opp);

	opp = dev_pm_opp_find_freq_floor(dev, &freq);
	if (IS_ERR(opp))
		return PTR_ERR(opp);
	pfdevfreq->fast_rate = freq;

	dev_pm_opp_put(opp);

	pfdevfreq->gov_data.upthreshold = panfrost_devfreq_gov_upthreshold();
	pfdevfreq->gov_data.downdifferential = PANFROST_GOV_DOWNDIFFERENTIAL;

	devfreq = devm_devfreq_add_device(dev, &panfrost_devfreq_profile,
					  DEVFREQ_GOV_SIMPLE_ONDEMAND,
					  &pfdevfreq->gov_data);
	if (IS_ERR(devfreq)) {
		DRM_DEV_ERROR(dev, "Couldn't initialize GPU devfreq\n");
		return PTR_ERR(devfreq);
	}
	pfdevfreq->devfreq = devfreq;

	INIT_WORK(&pfdevfreq->boost_work, panfrost_devfreq_boost_work);
	hrtimer_setup(&pfdevfreq->boost_timer, panfrost_devfreq_boost_timer,
		      CLOCK_MONOTONIC, HRTIMER_MODE_REL);
	INIT_DELAYED_WORK(&pfdevfreq->boost_release_work,
			  panfrost_devfreq_boost_release_work);
	pfdevfreq->last_idle_time = ktime_get();

	ret = dev_pm_qos_add_request(dev, &pfdevfreq->boost_req,
				     DEV_PM_QOS_MIN_FREQUENCY, 0);
	if (!ret)
		pfdevfreq->boost_req_added = true;

	{
		struct icc_path *icc = devm_of_icc_get(dev, "gpu-perf-bw");

		if (IS_ERR(icc)) {
			if (PTR_ERR(icc) == -EPROBE_DEFER) {
				if (pfdevfreq->boost_req_added) {
					dev_pm_qos_remove_request(&pfdevfreq->boost_req);
					pfdevfreq->boost_req_added = false;
				}
				return -EPROBE_DEFER;
			}
		} else {
			pfdevfreq->icc_path = icc;
		}
	}

	cooling = devfreq_cooling_em_register(devfreq, NULL);
	if (IS_ERR(cooling))
		DRM_DEV_INFO(dev, "Failed to register cooling device\n");
	else
		pfdevfreq->cooling = cooling;

	return 0;
}

void panfrost_devfreq_fini(struct panfrost_device *pfdev)
{
	struct panfrost_devfreq *pfdevfreq = &pfdev->pfdevfreq;
	unsigned long irqflags;

	if (pfdevfreq->cooling) {
		devfreq_cooling_unregister(pfdevfreq->cooling);
		pfdevfreq->cooling = NULL;
	}

	if (pfdevfreq->devfreq) {
		devm_devfreq_remove_device(pfdev->dev, pfdevfreq->devfreq);
		pfdevfreq->devfreq = NULL;
		hrtimer_cancel(&pfdevfreq->boost_timer);
		cancel_work_sync(&pfdevfreq->boost_work);
		spin_lock_irqsave(&pfdevfreq->lock, irqflags);
		pfdevfreq->boost_pending = false;
		pfdevfreq->boost_target_khz = 0;
		pfdevfreq->boost_active_khz = 0;
		pfdevfreq->boost_compute = false;
		spin_unlock_irqrestore(&pfdevfreq->lock, irqflags);
		cancel_delayed_work_sync(&pfdevfreq->boost_release_work);
	}

	pfdevfreq->boost_pending = false;
	pfdevfreq->boost_target_khz = 0;
	pfdevfreq->boost_active_khz = 0;
	pfdevfreq->boost_compute = false;
	WRITE_ONCE(pfdevfreq->compute_boost, false);
	WRITE_ONCE(pfdevfreq->boost_active, false);

	if (pfdevfreq->boost_req_added) {
		dev_pm_qos_remove_request(&pfdevfreq->boost_req);
		pfdevfreq->boost_req_added = false;
	}

	mutex_lock(&pfdevfreq->opp_lock);
	pfdevfreq->opp_suspended = true;
	if (pfdevfreq->icc_path) {
		icc_set_bw(pfdevfreq->icc_path, 0, 0);
		pfdevfreq->cur_bw_kbps = 0;
	}
	mutex_unlock(&pfdevfreq->opp_lock);
}

void panfrost_devfreq_resume(struct panfrost_device *pfdev)
{
	struct panfrost_devfreq *pfdevfreq = &pfdev->pfdevfreq;
	unsigned long irqflags;

	if (!pfdevfreq->devfreq)
		return;

	if (pfdevfreq->boost_req_added) {
		mutex_lock(&pfdevfreq->boost_lock);
		spin_lock_irqsave(&pfdevfreq->lock, irqflags);
		pfdevfreq->boost_target_khz = 0;
		pfdevfreq->boost_active_khz = 0;
		pfdevfreq->boost_pending = false;
		pfdevfreq->boost_compute = false;
		pfdevfreq->ewma_util = 0;
		pfdevfreq->empty_windows = 0;
		WRITE_ONCE(pfdevfreq->last_util, 0);
		panfrost_devfreq_reset(pfdevfreq);
		spin_unlock_irqrestore(&pfdevfreq->lock, irqflags);
		WRITE_ONCE(pfdevfreq->compute_boost, false);
		WRITE_ONCE(pfdevfreq->boost_active, false);
		dev_pm_qos_update_request(&pfdevfreq->boost_req, 0);
		mutex_unlock(&pfdevfreq->boost_lock);
	} else {
		spin_lock_irqsave(&pfdevfreq->lock, irqflags);
		pfdevfreq->ewma_util = 0;
		pfdevfreq->empty_windows = 0;
		WRITE_ONCE(pfdevfreq->last_util, 0);
		panfrost_devfreq_reset(pfdevfreq);
		spin_unlock_irqrestore(&pfdevfreq->lock, irqflags);
	}

	devfreq_resume_device(pfdevfreq->devfreq);
}

void panfrost_devfreq_suspend(struct panfrost_device *pfdev)
{
	struct panfrost_devfreq *pfdevfreq = &pfdev->pfdevfreq;
	unsigned long irqflags;

	if (!pfdevfreq->devfreq)
		return;

	devfreq_suspend_device(pfdevfreq->devfreq);

	hrtimer_cancel(&pfdevfreq->boost_timer);
	cancel_work_sync(&pfdevfreq->boost_work);

	spin_lock_irqsave(&pfdevfreq->lock, irqflags);
	pfdevfreq->boost_pending = false;
	pfdevfreq->boost_target_khz = 0;
	pfdevfreq->boost_active_khz = 0;
	pfdevfreq->boost_compute = false;
	pfdevfreq->ewma_util = 0;
	pfdevfreq->empty_windows = 0;
	panfrost_devfreq_reset(pfdevfreq);
	pfdevfreq->last_idle_time = pfdevfreq->time_last_update;
	WRITE_ONCE(pfdevfreq->last_util, 0);
	WRITE_ONCE(pfdevfreq->compute_boost, false);
	WRITE_ONCE(pfdevfreq->boost_active, false);
	spin_unlock_irqrestore(&pfdevfreq->lock, irqflags);

	cancel_delayed_work_sync(&pfdevfreq->boost_release_work);

	if (pfdevfreq->boost_req_added) {
		mutex_lock(&pfdevfreq->boost_lock);
		WRITE_ONCE(pfdevfreq->boost_active, false);
		dev_pm_qos_update_request(&pfdevfreq->boost_req, 0);
		mutex_unlock(&pfdevfreq->boost_lock);
	}

	mutex_lock(&pfdevfreq->opp_lock);
	if (pfdevfreq->icc_path && pfdevfreq->cur_bw_kbps) {
		icc_set_bw(pfdevfreq->icc_path, 0, 0);
		pfdevfreq->cur_bw_kbps = 0;
	}
	mutex_unlock(&pfdevfreq->opp_lock);
}

void panfrost_devfreq_record_busy(struct panfrost_devfreq *pfdevfreq, bool compute)
{
	unsigned long irqflags;
	unsigned long cur_freq;
	u32 want_khz = 0;
	bool compute_arm = false;
	bool pure_compute;

	if (!pfdevfreq->devfreq)
		return;

	spin_lock_irqsave(&pfdevfreq->lock, irqflags);

	if (pfdevfreq->busy_count > 0 &&
	    (!pfdevfreq->boost_req_added ||
	     (!pfdevfreq->boost_pending &&
	      READ_ONCE(pfdevfreq->compute_boost) &&
	      pfdevfreq->fast_rate &&
	      READ_ONCE(pfdevfreq->current_frequency) >= pfdevfreq->fast_rate))) {
		if (compute)
			pfdevfreq->compute_count++;
		pfdevfreq->busy_count++;
		spin_unlock_irqrestore(&pfdevfreq->lock, irqflags);
		return;
	}

	panfrost_devfreq_update_utilization(pfdevfreq);

	pure_compute = compute &&
		       pfdevfreq->busy_count == pfdevfreq->compute_count;

	if (pfdevfreq->boost_req_added) {
		u64 busy_ns = ktime_to_ns(pfdevfreq->busy_time);
		unsigned long fast_hz = pfdevfreq->fast_rate;
		unsigned int upthr = panfrost_devfreq_gov_upthreshold();
		u32 comp_khz = clamp_t(u32, READ_ONCE(compute_boost_khz), 390000U, 1100000U);
		u32 ui_khz = clamp_t(u32, READ_ONCE(devfreq_boost_khz), 390000U, 1100000U);
		u32 max_khz = fast_hz ? (u32)(fast_hz / 1000UL) : PANFROST_COMPUTE_BOOST_KHZ;
		u32 comp_target_khz = min_t(u32, comp_khz, max_khz);
		u32 ui_target_khz = min_t(u32, ui_khz, max_khz);
		bool sustained;

		if (pure_compute)
			sustained = busy_ns >= PANFROST_PURE_COMPUTE_BUSY_NS ||
				    pfdevfreq->compute_count > 0;
		else
			sustained = busy_ns >= PANFROST_COMPUTE_BUSY_NS ||
				    (pfdevfreq->busy_count > 0 &&
				     pfdevfreq->ewma_util >= upthr);

		cur_freq = READ_ONCE(pfdevfreq->current_frequency);
		if (fast_hz && sustained &&
		    (cur_freq < (unsigned long)comp_target_khz * 1000UL ||
		     (pure_compute && !READ_ONCE(pfdevfreq->compute_boost)))) {
			want_khz = comp_target_khz;
			compute_arm = pure_compute;
		} else if (pfdevfreq->busy_count == 0) {
			u64 idle_ns = ktime_to_ns(ktime_sub(pfdevfreq->time_last_update,
							    pfdevfreq->last_idle_time));

			if (idle_ns > PANFROST_BOOST_IDLE_GAP_NS &&
			    cur_freq < (unsigned long)ui_target_khz * 1000UL)
				want_khz = ui_target_khz;
		}

		if (want_khz > pfdevfreq->boost_target_khz ||
		    (compute_arm && !pfdevfreq->boost_compute &&
		     want_khz >= pfdevfreq->boost_target_khz)) {
			pfdevfreq->boost_target_khz = want_khz;
			pfdevfreq->boost_pending = true;
			pfdevfreq->boost_compute = compute_arm;
			if (pfdevfreq->busy_count > 0)
				queue_work(system_highpri_wq,
					   &pfdevfreq->boost_work);
			else
				hrtimer_start(&pfdevfreq->boost_timer,
					      ns_to_ktime(PANFROST_BOOST_DELAY_NS),
					      HRTIMER_MODE_REL);
		} else if (pfdevfreq->boost_pending && pfdevfreq->busy_count > 0) {
			queue_work(system_highpri_wq, &pfdevfreq->boost_work);
		}
	}

	if (compute)
		pfdevfreq->compute_count++;
	pfdevfreq->busy_count++;

	spin_unlock_irqrestore(&pfdevfreq->lock, irqflags);
}

void panfrost_devfreq_record_idle(struct panfrost_devfreq *pfdevfreq, bool compute)
{
	unsigned long irqflags;

	if (!pfdevfreq->devfreq)
		return;

	spin_lock_irqsave(&pfdevfreq->lock, irqflags);

	if (pfdevfreq->busy_count > 1) {
		if (compute)
			WARN_ON(--pfdevfreq->compute_count < 0);
		pfdevfreq->busy_count--;
		spin_unlock_irqrestore(&pfdevfreq->lock, irqflags);
		return;
	}

	panfrost_devfreq_update_utilization(pfdevfreq);

	if (compute)
		WARN_ON(--pfdevfreq->compute_count < 0);
	WARN_ON(--pfdevfreq->busy_count < 0);
	if (pfdevfreq->busy_count <= 0) {
		pfdevfreq->last_idle_time = pfdevfreq->time_last_update;
		pfdevfreq->compute_count = 0;
	}

	spin_unlock_irqrestore(&pfdevfreq->lock, irqflags);
}

u64 panfrost_devfreq_get_busy_time_ns(struct panfrost_device *pfdev)
{
	struct panfrost_devfreq *pfdevfreq = &pfdev->pfdevfreq;
	unsigned long irqflags;
	u64 busy_ns;

	if (!pfdevfreq->devfreq)
		return 0;

	spin_lock_irqsave(&pfdevfreq->lock, irqflags);
	if (pfdevfreq->busy_count > 0)
		panfrost_devfreq_update_utilization(pfdevfreq);
	busy_ns = pfdevfreq->total_busy_ns;
	spin_unlock_irqrestore(&pfdevfreq->lock, irqflags);

	return busy_ns;
}
