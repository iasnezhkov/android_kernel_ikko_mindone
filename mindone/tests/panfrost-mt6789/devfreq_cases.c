/* SPDX-License-Identifier: GPL-2.0 */
/* SPDX-FileCopyrightText: 2026 The LineageOS Project */

_Static_assert(PANFROST_BOOST_HOLD_MS == 50U,
	       "PANFROST_BOOST_HOLD_MS must stay at 50 ms: ~5 frames at 96 Hz");
_Static_assert(PANFROST_COMPUTE_BOOST_HOLD_MS == 250U,
	       "PANFROST_COMPUTE_BOOST_HOLD_MS must hold pure compute bursts across short pass gaps");
_Static_assert(PANFROST_PURE_COMPUTE_BUSY_NS == 1500ULL * NSEC_PER_USEC,
	       "pure-compute boost must arm after 1.5 ms of busy time");
_Static_assert(PANFROST_COMPUTE_BUSY_NS == 9ULL * NSEC_PER_MSEC,
	       "mixed UI workloads must sustain 9 ms before the compute boost");
_Static_assert(PANFROST_COMPUTE_BOOST_KHZ == 1003000U,
	       "compute boost targets the 1003 MHz OPP");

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
	pfdev->pfdevfreq.gov_data.upthreshold = PANFROST_GOV_UPTHRESHOLD;
	pfdev->pfdevfreq.gov_data.downdifferential = PANFROST_GOV_DOWNDIFFERENTIAL;
	hrtimer_setup(&pfdev->pfdevfreq.boost_timer, panfrost_devfreq_boost_timer,
		      CLOCK_MONOTONIC, HRTIMER_MODE_REL);
	fake_now_ns = 1000ULL * NSEC_PER_MSEC;
	pfdev->pfdevfreq.time_last_update = fake_now_ns;
	pfdev->pfdevfreq.last_idle_time = fake_now_ns - 50ULL * NSEC_PER_MSEC;
	g_pfdev = pfdev;
	qos_invoke_status = true;
	cancel_boost_runs_release_probe = false;
	trace_seq = seq_devfreq_rm = seq_timer_cancel = 0;
	seq_boost_cancel = seq_release_cancel = seq_qos_rm = 0;
}

static void fire_boost_timer(struct panfrost_devfreq *pf)
{
	assert(pf->boost_timer.pending);
	assert(pf->boost_timer.delay_ns == (ktime_t)PANFROST_BOOST_DELAY_NS);
	pf->boost_timer.pending = false;
	assert(panfrost_devfreq_boost_timer(&pf->boost_timer) == HRTIMER_NORESTART);
	assert(pf->boost_work.pending);
}

static void run_boost_work(struct panfrost_devfreq *pf)
{
	pf->boost_work.pending = false;
	panfrost_devfreq_boost_work(&pf->boost_work);
}

static void run_release_work(struct panfrost_devfreq *pf)
{
	pf->boost_release_work.pending = false;
	panfrost_devfreq_boost_release_work(&pf->boost_release_work.work);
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
	assert(pf->boost_timer.function == panfrost_devfreq_boost_timer);
	panfrost_devfreq_record_busy(pf, false);
	assert(pf->boost_target_khz == 790000U);
	assert(pf->boost_pending);
	assert(!pf->boost_compute);
	assert(!pf->boost_work.pending);
	fire_boost_timer(pf);
	run_boost_work(pf);
	assert(pf->boost_req.val == 790000);
	assert(pf->boost_active_khz == 790000U);
	assert(pf->boost_active);
	assert(!pf->compute_boost);
	assert(pf->boost_release_work.pending);
	assert(pf->boost_release_work.delay == PANFROST_BOOST_HOLD_MS);
	pf->current_frequency = 790000000UL;

	fake_now_ns += 9ULL * NSEC_PER_MSEC;
	panfrost_devfreq_record_busy(pf, false);
	assert(pf->boost_target_khz == 1003000U);
	assert(pf->boost_pending);
	assert(pf->boost_work.pending);
	assert(!pf->boost_timer.pending);
	run_boost_work(pf);
	assert(pf->boost_req.val == 1003000);
	assert(pf->boost_active_khz == 1003000U);
	assert(!pf->compute_boost);
	assert(pf->boost_release_work.pending);

	{
		unsigned int arms_before = pf->boost_work.arm_count;

		pf->current_frequency = 790000000UL;
		fake_now_ns += 1ULL * NSEC_PER_MSEC;
		panfrost_devfreq_record_busy(pf, false);
		assert(pf->boost_work.arm_count == arms_before);
		panfrost_devfreq_record_idle(pf, false);
	}

	run_release_work(pf);
	assert(pf->boost_req.val == 1003000);
	assert(pf->boost_active);
	assert(pf->boost_target_khz == 1003000U);
	assert(pf->boost_active_khz == 1003000U);
	assert(pf->boost_release_work.pending);
	assert(pf->boost_release_work.delay == PANFROST_BOOST_HOLD_MS);

	panfrost_devfreq_record_idle(pf, false);
	panfrost_devfreq_record_idle(pf, false);
	assert(pf->busy_count == 0);
	assert(pf->compute_count == 0);

	pf->boost_pending = true;
	run_release_work(pf);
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
	run_release_work(pf);
	assert(pf->boost_req.val == 0);
	assert(!pf->boost_active);
	assert(!pf->compute_boost);
	assert(pf->boost_target_khz == 0U);
	assert(pf->boost_active_khz == 0U);

	init_fixture(&pfdev, &dev, &df, &clk, &icc);
	pf->busy_time = (ktime_t)PANFROST_PURE_COMPUTE_BUSY_NS;
	panfrost_devfreq_record_busy(pf, true);
	assert(pf->boost_target_khz == 1003000U);
	assert(pf->boost_compute);
	assert(pf->boost_pending);
	assert(pf->compute_count == 1);
	assert(pf->busy_count == 1);
	assert(!pf->boost_work.pending);
	fire_boost_timer(pf);
	run_boost_work(pf);
	assert(pf->boost_req.val == 1003000);
	assert(pf->boost_active_khz == 1003000U);
	assert(pf->boost_active);
	assert(pf->compute_boost);
	assert(pf->boost_release_work.pending);
	assert(pf->boost_release_work.delay == PANFROST_COMPUTE_BOOST_HOLD_MS);
	run_release_work(pf);
	assert(pf->boost_req.val == 1003000);
	assert(pf->boost_active);
	assert(pf->compute_boost);
	assert(pf->boost_release_work.pending);
	assert(pf->boost_release_work.delay == PANFROST_COMPUTE_BOOST_HOLD_MS);
	panfrost_devfreq_record_idle(pf, true);
	assert(pf->busy_count == 0);
	assert(pf->compute_count == 0);
	pf->ewma_util = 80;
	pf->busy_time = 0;
	pf->idle_time = 0;
	pf->time_last_update = fake_now_ns;
	for (int w = 0; w < 4; w++) {
		fake_now_ns += 16ULL * NSEC_PER_MSEC;
		panfrost_devfreq_get_dev_status(&dev, &st);
		assert(pf->boost_release_work.pending);
		assert(pf->boost_release_work.delay == PANFROST_COMPUTE_BOOST_HOLD_MS);
	}
	assert(pf->ewma_util == 0U);
	assert(pf->boost_active);
	assert(pf->compute_boost);
	assert(pf->boost_req.val == 1003000);
	run_release_work(pf);
	assert(pf->boost_req.val == 0);
	assert(!pf->boost_active);
	assert(!pf->compute_boost);
	assert(!pf->boost_compute);
	assert(pf->boost_target_khz == 0U);
	assert(pf->boost_active_khz == 0U);

	init_fixture(&pfdev, &dev, &df, &clk, &icc);
	pf->current_frequency = 1003000000UL;
	pf->boost_active = true;
	pf->boost_active_khz = 1003000U;
	pf->boost_target_khz = 1003000U;
	pf->boost_req.val = 1003000;
	pf->busy_time = (ktime_t)PANFROST_PURE_COMPUTE_BUSY_NS;
	panfrost_devfreq_record_busy(pf, true);
	assert(pf->boost_target_khz == 1003000U);
	assert(pf->boost_compute);
	assert(pf->boost_pending);
	fire_boost_timer(pf);
	run_boost_work(pf);
	assert(pf->compute_boost);
	assert(pf->boost_release_work.delay == PANFROST_COMPUTE_BOOST_HOLD_MS);
	panfrost_devfreq_record_idle(pf, true);

	init_fixture(&pfdev, &dev, &df, &clk, &icc);
	pf->busy_time = (ktime_t)PANFROST_PURE_COMPUTE_BUSY_NS;
	panfrost_devfreq_record_busy(pf, true);
	assert(pf->boost_compute);
	panfrost_devfreq_record_busy(pf, true);
	assert(pf->busy_count == 2);
	assert(pf->compute_count == 2);
	assert(pf->boost_compute);
	assert(pf->boost_work.pending);
	assert(pf->boost_timer.arm_count == 1);
	run_boost_work(pf);
	assert(pf->boost_req.val == 1003000);
	assert(pf->boost_active_khz == 1003000U);
	assert(pf->compute_boost);
	panfrost_devfreq_record_idle(pf, true);
	panfrost_devfreq_record_idle(pf, true);
	assert(pf->busy_count == 0);
	assert(pf->compute_count == 0);

	init_fixture(&pfdev, &dev, &df, &clk, &icc);
	pf->busy_time = (ktime_t)PANFROST_PURE_COMPUTE_BUSY_NS;
	panfrost_devfreq_record_busy(pf, true);
	assert(pf->boost_target_khz == 1003000U);
	assert(pf->boost_compute);
	assert(pf->boost_timer.pending);
	panfrost_devfreq_record_busy(pf, false);
	assert(pf->compute_count == 1);
	assert(pf->busy_count == 2);
	assert(pf->boost_work.pending);
	run_boost_work(pf);
	assert(!pf->boost_compute);
	assert(!pf->compute_boost);
	assert(!pf->boost_active);
	assert(pf->boost_req.val == 0);
	assert(pf->boost_target_khz == 0U);
	assert(pf->boost_active_khz == 0U);
	assert(!pf->boost_release_work.pending);

	fake_now_ns += 5ULL * NSEC_PER_MSEC;
	panfrost_devfreq_record_busy(pf, false);
	assert(pf->boost_target_khz == 0U);
	assert(!pf->boost_pending);
	assert(!pf->boost_work.pending);
	assert(pf->boost_req.val == 0);
	assert(!pf->boost_active);
	assert(!pf->compute_boost);

	fake_now_ns += 3ULL * NSEC_PER_MSEC;
	panfrost_devfreq_record_busy(pf, false);
	assert(pf->boost_target_khz == 1003000U);
	assert(!pf->boost_compute);
	assert(pf->boost_pending);
	assert(pf->boost_work.pending);
	run_boost_work(pf);
	assert(pf->boost_req.val == 1003000);
	assert(pf->boost_active);
	assert(!pf->compute_boost);
	panfrost_devfreq_record_idle(pf, false);
	panfrost_devfreq_record_idle(pf, false);
	panfrost_devfreq_record_idle(pf, false);
	panfrost_devfreq_record_idle(pf, true);
	assert(pf->busy_count == 0);
	assert(pf->compute_count == 0);

	init_fixture(&pfdev, &dev, &df, &clk, &icc);
	pf->fast_rate = 907000000UL;
	pf->busy_time = 9ULL * NSEC_PER_MSEC;
	panfrost_devfreq_record_busy(pf, false);
	assert(pf->boost_target_khz == 907000U);
	init_fixture(&pfdev, &dev, &df, &clk, &icc);
	pf->fast_rate = 1200000000UL;
	pf->busy_time = 9ULL * NSEC_PER_MSEC;
	panfrost_devfreq_record_busy(pf, false);
	assert(pf->boost_target_khz == 1003000U);
	init_fixture(&pfdev, &dev, &df, &clk, &icc);
	pf->fast_rate = 907000000UL;
	pf->busy_time = (ktime_t)PANFROST_PURE_COMPUTE_BUSY_NS;
	panfrost_devfreq_record_busy(pf, true);
	assert(pf->boost_target_khz == 907000U);
	assert(pf->boost_compute);

	init_fixture(&pfdev, &dev, &df, &clk, &icc);
	pf->last_idle_time = fake_now_ns - 15ULL * NSEC_PER_MSEC;
	pf->busy_time = 1ULL * NSEC_PER_MSEC;
	panfrost_devfreq_record_busy(pf, false);
	assert(pf->boost_target_khz == 0U);
	assert(!pf->boost_work.pending);
	assert(!pf->boost_timer.pending);

	init_fixture(&pfdev, &dev, &df, &clk, &icc);
	pf->ewma_util = 85;
	pf->empty_windows = 3;
	pf->last_util = 85;
	pf->busy_time = 6ULL * NSEC_PER_MSEC;
	pf->boost_target_khz = 1003000U;
	pf->boost_active_khz = 1003000U;
	pf->boost_active = true;
	pf->boost_compute = true;
	pf->compute_boost = true;
	pf->boost_pending = true;
	pf->boost_work.pending = true;
	pf->boost_timer.pending = true;
	pf->boost_release_work.pending = true;
	pf->cur_bw_kbps = 10200000U;
	cancel_boost_runs_release_probe = true;
	panfrost_devfreq_suspend(&pfdev);
	assert(seq_timer_cancel > 0);
	assert(seq_boost_cancel > seq_timer_cancel);
	assert(seq_release_cancel > seq_boost_cancel);
	assert(!pf->boost_timer.pending);
	assert(!pf->boost_work.pending);
	assert(!pf->boost_release_work.pending);
	assert(!pf->boost_pending);
	assert(!pf->boost_active);
	assert(!pf->boost_compute);
	assert(!pf->compute_boost);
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
	pf->boost_compute = true;
	pf->compute_boost = true;
	pf->boost_req.val = 790000;
	panfrost_devfreq_resume(&pfdev);
	assert(pf->ewma_util == 0U);
	assert(pf->empty_windows == 0U);
	assert(pf->last_util == 0U);
	assert(pf->boost_target_khz == 0U);
	assert(pf->boost_active_khz == 0U);
	assert(!pf->boost_pending);
	assert(!pf->boost_active);
	assert(!pf->boost_compute);
	assert(!pf->compute_boost);
	assert(pf->boost_req.val == 0);
	assert(!pf->boost_release_work.pending);

	init_fixture(&pfdev, &dev, &df, &clk, &icc);
	pf->boost_target_khz = 1003000U;
	pf->boost_active_khz = 1003000U;
	pf->boost_pending = true;
	pf->boost_compute = true;
	pf->compute_boost = true;
	pf->boost_work.pending = true;
	pf->boost_timer.pending = true;
	pf->boost_release_work.pending = true;
	pf->busy_count = 1;
	pf->compute_count = 1;
	pf->cur_bw_kbps = 7600000U;
	panfrost_devfreq_fini(&pfdev);
	assert(seq_devfreq_rm > 0);
	assert(seq_timer_cancel > seq_devfreq_rm);
	assert(seq_boost_cancel > seq_timer_cancel);
	assert(seq_release_cancel > seq_boost_cancel);
	assert(seq_qos_rm > seq_release_cancel);
	assert(!pf->boost_timer.pending);
	assert(!pf->boost_work.pending);
	assert(!pf->boost_release_work.pending);
	assert(!pf->boost_req_added);
	assert(!pf->boost_compute);
	assert(!pf->compute_boost);
	assert(pf->boost_target_khz == 0U);
	assert(pf->boost_active_khz == 0U);
	assert(pf->opp_suspended);
	assert(pf->cur_bw_kbps == 0U);

	init_fixture(&pfdev, &dev, &df, &clk, &icc);
	pf->current_frequency = 790000000UL;
	pf->busy_count = 1;
	pf->busy_time = 500000ULL;
	pf->ewma_util = PANFROST_GOV_UPTHRESHOLD;
	panfrost_devfreq_record_busy(pf, false);
	assert(pf->boost_target_khz == 1003000U);
	assert(!pf->boost_compute);
	assert(pf->boost_pending);
	assert(pf->boost_work.pending);
	panfrost_devfreq_record_idle(pf, false);
	panfrost_devfreq_record_idle(pf, false);

	init_fixture(&pfdev, &dev, &df, &clk, &icc);
	pf->devfreq = NULL;
	pf->boost_req_added = false;
	pf->boost_target_khz = 790000U;
	pf->boost_active_khz = 790000U;
	pf->boost_pending = true;
	pf->boost_compute = true;
	pf->compute_boost = true;
	pf->lock.locked = 1;
	panfrost_devfreq_fini(&pfdev);
	assert(seq_devfreq_rm == 0);
	assert(seq_timer_cancel == 0);
	assert(seq_boost_cancel == 0);
	assert(seq_release_cancel == 0);
	assert(seq_qos_rm == 0);
	assert(!pf->boost_pending);
	assert(!pf->boost_compute);
	assert(!pf->compute_boost);
	assert(pf->boost_target_khz == 0U);
	assert(pf->boost_active_khz == 0U);
	assert(pf->opp_suspended);

	init_fixture(&pfdev, &dev, &df, &clk, &icc);
	panfrost_devfreq_record_busy(pf, false);
	assert(pf->boost_target_khz == 790000U);
	assert(pf->boost_pending);
	assert(pf->boost_timer.pending);
	assert(pf->boost_timer.delay_ns == (ktime_t)PANFROST_BOOST_DELAY_NS);
	fake_now_ns += 1ULL * NSEC_PER_MSEC;
	panfrost_devfreq_record_idle(pf, false);
	assert(pf->busy_count == 0);
	assert(pf->compute_count == 0);
	assert(pf->boost_pending);
	assert(pf->boost_target_khz == 790000U);

	init_fixture(&pfdev, &dev, &df, &clk, &icc);
	panfrost_devfreq_record_busy(pf, false);
	assert(pf->boost_timer.pending);
	assert(pf->boost_timer.arm_count == 1);
	assert(!pf->boost_work.pending);
	panfrost_devfreq_record_busy(pf, false);
	assert(pf->boost_work.pending);
	assert(pf->boost_timer.arm_count == 1);
	panfrost_devfreq_record_idle(pf, false);
	panfrost_devfreq_record_idle(pf, false);

	init_fixture(&pfdev, &dev, &df, &clk, &icc);
	pf->boost_active = true;
	pf->boost_active_khz = 790000U;
	pf->boost_target_khz = 790000U;
	pf->boost_req.val = 790000;
	pf->current_frequency = 790000000UL;
	pf->busy_time = 9ULL * NSEC_PER_MSEC;
	panfrost_devfreq_record_busy(pf, false);
	assert(pf->boost_target_khz == 1003000U);
	assert(pf->boost_pending);
	assert(pf->boost_timer.pending);
	assert(pf->boost_timer.delay_ns == (ktime_t)PANFROST_BOOST_DELAY_NS);
	run_release_work(pf);
	assert(pf->boost_req.val == 790000);
	assert(pf->boost_release_work.pending);
	assert(pf->boost_release_work.delay == PANFROST_BOOST_HOLD_MS);
	panfrost_devfreq_record_idle(pf, false);
	assert(pf->boost_pending);
	assert(pf->boost_target_khz == 1003000U);
	assert(pf->boost_release_work.pending);
	fire_boost_timer(pf);
	run_boost_work(pf);
	assert(pf->boost_req.val == 1003000);
	assert(pf->boost_active_khz == 1003000U);
	assert(!pf->compute_boost);
	run_release_work(pf);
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
	run_release_work(pf);
	assert(pf->boost_req.val == 790000);
	assert(pf->boost_release_work.pending);
	assert(pf->boost_release_work.delay == PANFROST_BOOST_HOLD_MS);

	init_fixture(&pfdev, &dev, &df, &clk, &icc);
	pf->boost_pending = true;
	pf->boost_target_khz = 790000U;
	pf->boost_active_khz = 0U;
	pf->boost_req.val = 0;
	pf->busy_count = 0;
	run_release_work(pf);
	assert(pf->boost_req.val == 0);
	assert(!pf->boost_release_work.pending);

	init_fixture(&pfdev, &dev, &df, &clk, &icc);
	pf->gov_data.downdifferential = PANFROST_GOV_DOWNDIFFERENTIAL;
	gov_upthreshold = 0U;
	{
		struct devfreq_dev_status st;

		assert(panfrost_devfreq_get_dev_status(&dev, &st) == 0);
		assert(pf->gov_data.upthreshold == PANFROST_GOV_DOWNDIFFERENTIAL + 1U);
		assert(pf->gov_data.upthreshold > pf->gov_data.downdifferential);
		gov_upthreshold = 200U;
		assert(panfrost_devfreq_get_dev_status(&dev, &st) == 0);
		assert(pf->gov_data.upthreshold == 95U);
	}
	gov_upthreshold = PANFROST_GOV_UPTHRESHOLD;

	init_fixture(&pfdev, &dev, &df, &clk, &icc);
	pf->fast_rate = 1003000000UL;
	devfreq_boost_khz = 1100000U;
	compute_boost_khz = 1003000U;
	pf->last_idle_time = fake_now_ns - 50ULL * NSEC_PER_MSEC;
	panfrost_devfreq_record_busy(pf, false);
	assert(pf->boost_target_khz == 1003000U);
	assert(!pf->boost_compute);
	panfrost_devfreq_record_idle(pf, false);
	pf->busy_time = (ktime_t)PANFROST_PURE_COMPUTE_BUSY_NS;
	panfrost_devfreq_record_busy(pf, true);
	assert(pf->boost_target_khz == 1003000U);
	assert(pf->boost_compute);
	panfrost_devfreq_record_idle(pf, true);

	init_fixture(&pfdev, &dev, &df, &clk, &icc);
	pf->fast_rate = 1003000000UL;
	pf->current_frequency = 700000000UL;
	pf->last_idle_time = fake_now_ns;
	devfreq_boost_khz = 790000U;
	compute_boost_khz = 700000U;
	pf->busy_time = 9ULL * NSEC_PER_MSEC;
	panfrost_devfreq_record_busy(pf, false);
	assert(pf->boost_target_khz == 0U);
	assert(!pf->boost_pending);
	panfrost_devfreq_record_idle(pf, false);

	init_fixture(&pfdev, &dev, &df, &clk, &icc);
	devfreq_boost_khz = 790000U;
	compute_boost_khz = 1003000U;
	devfreq_boost_hold_ms = 0U;
	compute_boost_hold_ms = 99999U;
	pf->last_idle_time = fake_now_ns - 50ULL * NSEC_PER_MSEC;
	panfrost_devfreq_record_busy(pf, false);
	fire_boost_timer(pf);
	run_boost_work(pf);
	assert(pf->boost_release_work.delay == 10U);
	panfrost_devfreq_record_idle(pf, false);
	pf->busy_time = (ktime_t)PANFROST_PURE_COMPUTE_BUSY_NS;
	panfrost_devfreq_record_busy(pf, true);
	fire_boost_timer(pf);
	run_boost_work(pf);
	assert(pf->boost_release_work.delay == 5000U);
	panfrost_devfreq_record_idle(pf, true);

	devfreq_boost_hold_ms = PANFROST_BOOST_HOLD_MS;
	compute_boost_hold_ms = PANFROST_COMPUTE_BOOST_HOLD_MS;

	return 0;
}
