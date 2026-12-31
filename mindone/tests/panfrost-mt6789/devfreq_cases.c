/* SPDX-License-Identifier: GPL-2.0 */
/* SPDX-FileCopyrightText: 2026 The LineageOS Project */

static void init_fixture(struct panfrost_device *pfdev, struct device *dev,
			 struct devfreq *df, struct clk *clk, struct icc_path *icc)
{
	memset(pfdev, 0, sizeof(*pfdev));
	memset(dev, 0, sizeof(*dev));
	memset(df, 0, sizeof(*df));
	memset(clk, 0, sizeof(*clk));
	memset(icc, 0, sizeof(*icc));
	dev->drvdata = pfdev;
	clk->rate = 390000000UL;
	pfdev->dev = dev;
	pfdev->clock = clk;
	pfdev->pfdevfreq.devfreq = df;
	pfdev->pfdevfreq.icc_path = icc;
	pfdev->pfdevfreq.boost_req_added = true;
	pfdev->pfdevfreq.boost_req.active = true;
	pfdev->pfdevfreq.current_frequency = 390000000UL;
	pfdev->pfdevfreq.min_freq = 390000000UL;
	pfdev->pfdevfreq.fast_rate = 1003000000UL;
	pfdev->pfdevfreq.gov_data.upthreshold = 20;
	pfdev->pfdevfreq.gov_data.downdifferential = 6;
	fake_now_ns = 1000ULL * NSEC_PER_MSEC;
	pfdev->pfdevfreq.time_last_update = fake_now_ns;
	pfdev->pfdevfreq.last_idle_time = fake_now_ns - 50ULL * NSEC_PER_MSEC;
	g_pfdev = pfdev;
	qos_invoke_status = true;
	cancel_boost_runs_release_probe = false;
	trace_seq = seq_devfreq_rm = seq_boost_cancel = seq_release_cancel = seq_qos_rm = 0;
}

int main(void)
{
	struct panfrost_device pfdev;
	struct device dev;
	struct devfreq df;
	struct clk clk;
	struct icc_path icc;
	struct devfreq_dev_status st;
	struct panfrost_devfreq *pf = &pfdev.pfdevfreq;

	init_fixture(&pfdev, &dev, &df, &clk, &icc);
	panfrost_devfreq_record_busy(pf);
	assert(pf->boost_target_khz == 790000U);
	assert(pf->boost_pending);
	assert(pf->boost_work.pending);
	assert(pf->boost_work.delay == PANFROST_BOOST_DELAY_MS);
	pf->boost_work.pending = false;
	panfrost_devfreq_boost_work(&pf->boost_work.work);
	assert(pf->boost_req.val == 790000);
	assert(pf->boost_active_khz == 790000U);
	assert(pf->boost_active);
	assert(pf->boost_release_work.pending);
	assert(pf->boost_release_work.delay == PANFROST_BOOST_HOLD_MS);
	pf->current_frequency = 790000000UL;

	fake_now_ns += 2ULL * NSEC_PER_MSEC;
	panfrost_devfreq_record_busy(pf);
	assert(pf->boost_target_khz == 1003000U);
	assert(pf->boost_pending);
	assert(pf->boost_work.pending);
	assert(pf->boost_work.delay == 0U);
	pf->boost_work.pending = false;
	panfrost_devfreq_boost_work(&pf->boost_work.work);
	assert(pf->boost_req.val == 1003000);
	assert(pf->boost_active_khz == 1003000U);
	assert(pf->boost_release_work.pending);

	{
		unsigned int arms_before = pf->boost_work.arm_count;
		pf->current_frequency = 790000000UL;
		fake_now_ns += 1ULL * NSEC_PER_MSEC;
		panfrost_devfreq_record_busy(pf);
		assert(pf->boost_work.arm_count == arms_before);
		panfrost_devfreq_record_idle(pf);
	}

	pf->boost_release_work.pending = false;
	panfrost_devfreq_boost_release_work(&pf->boost_release_work.work);
	assert(pf->boost_req.val == 1003000);
	assert(pf->boost_active);
	assert(pf->boost_target_khz == 1003000U);
	assert(pf->boost_active_khz == 1003000U);
	assert(pf->boost_release_work.pending);
	assert(pf->boost_release_work.delay == PANFROST_BOOST_HOLD_MS);

	panfrost_devfreq_record_idle(pf);
	panfrost_devfreq_record_idle(pf);
	assert(pf->busy_count == 0);

	pf->boost_pending = true;
	pf->boost_release_work.pending = false;
	panfrost_devfreq_boost_release_work(&pf->boost_release_work.work);
	assert(pf->boost_req.val == 1003000);
	assert(pf->boost_target_khz == 1003000U);
	assert(pf->boost_release_work.pending);
	assert(pf->boost_release_work.delay == PANFROST_BOOST_HOLD_MS);
	pf->boost_pending = false;

	pf->boost_release_work.pending = true;
	pf->boost_release_work.delay = PANFROST_BOOST_HOLD_MS;
	pf->ewma_util = 80;
	pf->busy_time = 0;
	pf->idle_time = 0;
	pf->time_last_update = fake_now_ns;
	for (int w = 0; w < 3; w++) {
		fake_now_ns += 8ULL * NSEC_PER_MSEC;
		panfrost_devfreq_get_dev_status(&dev, &st);
		assert(pf->boost_release_work.delay == PANFROST_BOOST_HOLD_MS);
	}
	fake_now_ns += 8ULL * NSEC_PER_MSEC;
	panfrost_devfreq_get_dev_status(&dev, &st);
	assert(pf->ewma_util == 0U);
	assert(pf->boost_release_work.pending);
	assert(pf->boost_release_work.delay == 0U);
	pf->boost_release_work.pending = false;
	panfrost_devfreq_boost_release_work(&pf->boost_release_work.work);
	assert(pf->boost_req.val == 0);
	assert(!pf->boost_active);
	assert(pf->boost_target_khz == 0U);
	assert(pf->boost_active_khz == 0U);

	init_fixture(&pfdev, &dev, &df, &clk, &icc);
	pf->fast_rate = 907000000UL;
	pf->busy_time = 2ULL * NSEC_PER_MSEC;
	panfrost_devfreq_record_busy(pf);
	assert(pf->boost_target_khz == 907000U);
	init_fixture(&pfdev, &dev, &df, &clk, &icc);
	pf->fast_rate = 1200000000UL;
	pf->busy_time = 2ULL * NSEC_PER_MSEC;
	panfrost_devfreq_record_busy(pf);
	assert(pf->boost_target_khz == 1003000U);

	init_fixture(&pfdev, &dev, &df, &clk, &icc);
	pf->last_idle_time = fake_now_ns - 15ULL * NSEC_PER_MSEC;
	pf->busy_time = 1ULL * NSEC_PER_MSEC;
	panfrost_devfreq_record_busy(pf);
	assert(pf->boost_target_khz == 0U);
	assert(!pf->boost_work.pending);

	init_fixture(&pfdev, &dev, &df, &clk, &icc);
	pf->ewma_util = 85;
	pf->empty_windows = 3;
	pf->last_util = 85;
	pf->busy_time = 6ULL * NSEC_PER_MSEC;
	pf->boost_target_khz = 1003000U;
	pf->boost_active_khz = 1003000U;
	pf->boost_active = true;
	pf->boost_pending = true;
	pf->boost_work.pending = true;
	pf->boost_release_work.pending = true;
	pf->cur_bw_kbps = 10200000U;
	cancel_boost_runs_release_probe = true;
	panfrost_devfreq_suspend(&pfdev);
	assert(seq_boost_cancel > 0 && seq_release_cancel > seq_boost_cancel);
	assert(!pf->boost_work.pending);
	assert(!pf->boost_release_work.pending);
	assert(!pf->boost_pending);
	assert(!pf->boost_active);
	assert(pf->boost_target_khz == 0U);
	assert(pf->boost_active_khz == 0U);
	assert(pf->ewma_util == 0U);
	assert(pf->empty_windows == 0U);
	assert(pf->last_util == 0U);
	assert(pf->busy_time == 0);
	assert(pf->idle_time == 0);
	assert(pf->boost_req.val == 0);
	assert(pf->cur_bw_kbps == 0U);

	pf->ewma_util = 55;
	pf->empty_windows = 3;
	pf->last_util = 55;
	pf->boost_target_khz = 790000U;
	pf->boost_active_khz = 790000U;
	pf->boost_active = true;
	pf->boost_req.val = 790000;
	panfrost_devfreq_resume(&pfdev);
	assert(pf->ewma_util == 0U);
	assert(pf->empty_windows == 0U);
	assert(pf->last_util == 0U);
	assert(pf->boost_target_khz == 0U);
	assert(pf->boost_active_khz == 0U);
	assert(!pf->boost_pending);
	assert(!pf->boost_active);
	assert(pf->boost_req.val == 0);
	assert(!pf->boost_release_work.pending);

	init_fixture(&pfdev, &dev, &df, &clk, &icc);
	pf->boost_target_khz = 1003000U;
	pf->boost_active_khz = 1003000U;
	pf->boost_pending = true;
	pf->boost_work.pending = true;
	pf->boost_release_work.pending = true;
	pf->busy_count = 1;
	pf->cur_bw_kbps = 7600000U;
	panfrost_devfreq_fini(&pfdev);
	assert(seq_devfreq_rm > 0);
	assert(seq_boost_cancel > seq_devfreq_rm);
	assert(seq_release_cancel > seq_boost_cancel);
	assert(seq_qos_rm > seq_release_cancel);
	assert(!pf->boost_work.pending);
	assert(!pf->boost_release_work.pending);
	assert(!pf->boost_req_added);
	assert(pf->boost_target_khz == 0U);
	assert(pf->boost_active_khz == 0U);
	assert(pf->opp_suspended);
	assert(pf->cur_bw_kbps == 0U);

	init_fixture(&pfdev, &dev, &df, &clk, &icc);
	pf->current_frequency = 790000000UL;
	pf->busy_count = 1;
	pf->busy_time = 500000ULL;
	pf->ewma_util = 20U;
	panfrost_devfreq_record_busy(pf);
	assert(pf->boost_target_khz == 1003000U);
	assert(pf->boost_pending);
	assert(pf->boost_work.pending);

	init_fixture(&pfdev, &dev, &df, &clk, &icc);
	pf->devfreq = NULL;
	pf->boost_req_added = false;
	pf->boost_target_khz = 790000U;
	pf->boost_active_khz = 790000U;
	pf->boost_pending = true;
	pf->lock.locked = 1;
	panfrost_devfreq_fini(&pfdev);
	assert(seq_devfreq_rm == 0);
	assert(seq_boost_cancel == 0);
	assert(seq_release_cancel == 0);
	assert(seq_qos_rm == 0);
	assert(!pf->boost_pending);
	assert(pf->boost_target_khz == 0U);
	assert(pf->boost_active_khz == 0U);
	assert(pf->opp_suspended);

	if (PANFROST_BOOST_DELAY_MS) {
		init_fixture(&pfdev, &dev, &df, &clk, &icc);
		panfrost_devfreq_record_busy(pf);
		assert(pf->boost_target_khz == 790000U);
		assert(pf->boost_pending);
		assert(pf->boost_work.pending);
		assert(pf->boost_work.delay == PANFROST_BOOST_DELAY_MS);
		fake_now_ns += 1ULL * NSEC_PER_MSEC;
		panfrost_devfreq_record_idle(pf);
		assert(!pf->boost_pending);
		assert(pf->boost_target_khz == 0U);
		assert(!pf->boost_work.pending);
		assert(pf->boost_req.val == 0);

		init_fixture(&pfdev, &dev, &df, &clk, &icc);
		panfrost_devfreq_record_busy(pf);
		assert(pf->boost_work.delay == PANFROST_BOOST_DELAY_MS);
		panfrost_devfreq_record_busy(pf);
		assert(pf->boost_work.delay == 0U);
		panfrost_devfreq_record_idle(pf);
		panfrost_devfreq_record_idle(pf);

		init_fixture(&pfdev, &dev, &df, &clk, &icc);
		pf->boost_active = true;
		pf->boost_active_khz = 790000U;
		pf->boost_target_khz = 790000U;
		pf->boost_req.val = 790000;
		pf->current_frequency = 790000000UL;
		pf->busy_time = 2ULL * NSEC_PER_MSEC;
		panfrost_devfreq_record_busy(pf);
		assert(pf->boost_target_khz == 1003000U);
		assert(pf->boost_pending);
		assert(pf->boost_work.delay == PANFROST_BOOST_DELAY_MS);
		pf->boost_release_work.pending = false;
		panfrost_devfreq_boost_release_work(&pf->boost_release_work.work);
		assert(pf->boost_req.val == 790000);
		assert(pf->boost_release_work.pending);
		assert(pf->boost_release_work.delay == PANFROST_BOOST_HOLD_MS);
		panfrost_devfreq_record_idle(pf);
		assert(!pf->boost_pending);
		assert(pf->boost_target_khz == 790000U);
		assert(!pf->boost_work.pending);
		assert(pf->boost_release_work.pending);
		pf->boost_release_work.pending = false;
		panfrost_devfreq_boost_release_work(&pf->boost_release_work.work);
		assert(pf->boost_req.val == 0);
		assert(!pf->boost_active);
		assert(pf->boost_target_khz == 0U);
		assert(pf->boost_active_khz == 0U);

		init_fixture(&pfdev, &dev, &df, &clk, &icc);
		pf->boost_active = true;
		pf->boost_active_khz = 790000U;
		pf->boost_target_khz = 1003000U;
		pf->boost_pending = true;
		pf->boost_req.val = 790000;
		pf->busy_count = 0;
		pf->boost_release_work.pending = false;
		panfrost_devfreq_boost_release_work(&pf->boost_release_work.work);
		assert(pf->boost_req.val == 790000);
		assert(pf->boost_release_work.pending);
		assert(pf->boost_release_work.delay == PANFROST_BOOST_HOLD_MS);

		init_fixture(&pfdev, &dev, &df, &clk, &icc);
		pf->boost_pending = true;
		pf->boost_target_khz = 790000U;
		pf->boost_active_khz = 0U;
		pf->boost_req.val = 0;
		pf->busy_count = 0;
		pf->boost_release_work.pending = false;
		panfrost_devfreq_boost_release_work(&pf->boost_release_work.work);
		assert(pf->boost_req.val == 0);
		assert(!pf->boost_release_work.pending);
	}

	return 0;
}
