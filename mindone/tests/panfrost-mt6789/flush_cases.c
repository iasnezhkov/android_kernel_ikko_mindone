/* SPDX-License-Identifier: GPL-2.0 */
/* SPDX-FileCopyrightText: 2026 The LineageOS Project */

static struct drm_device g_ddev = { .id = 1 };
static struct drm_device g_other_ddev = { .id = 2 };

static void init_gpu(struct panfrost_device *pfdev, struct panfrost_job_slot *js,
		     u64 feats)
{
	memset(pfdev, 0, sizeof(*pfdev));
	memset(js, 0, sizeof(*js));
	pfdev->ddev = &g_ddev;
	pfdev->js = js;
	pfdev->features.hw_features_mask = feats;
	pfdev->l2_retention = true;
	js->need_l2_inv = true;
	for (int i = 0; i < NUM_JOB_SLOTS; i++)
		js->queue[i].sched.id = i;
}

static void init_job(struct panfrost_job *job, struct panfrost_device *pfdev,
		     struct dma_fence *done, u64 jc)
{
	memset(job, 0, sizeof(*job));
	memset(done, 0, sizeof(*done));
	done->ops = &panfrost_fence_ops;
	job->pfdev = pfdev;
	job->done_fence = done;
	job->jc = jc;
}

static void add_dep(struct panfrost_job *job, struct dma_fence *f)
{
	assert(job->base.dependencies.count < MAX_DEPS);
	job->base.dependencies.entries[job->base.dependencies.count++] = f;
}

int main(void)
{
	const u64 g57_feats = BIT_ULL(HW_FEATURE_FLUSH_REDUCTION) |
			      BIT_ULL(HW_FEATURE_CLEAN_ONLY_SAFE) |
			      BIT_ULL(HW_FEATURE_FLUSH_INV_SHADER_OTHER);
	struct panfrost_device pfdev;
	struct panfrost_job_slot js;
	struct panfrost_job j1, j2, j3, j4;
	struct dma_fence d1, d2, d3, d4;
	struct drm_sched_fence sf_local, sf_foreign;
	struct drm_gpu_scheduler foreign_sched = { .id = 99 };
	struct dma_fence ext_unsig = { .ops = &external_fence_ops, .signaled = false };
	struct dma_fence ext_sig = { .ops = &external_fence_ops, .signaled = true };
	u32 cfg;

	init_gpu(&pfdev, &js, g57_feats);

	init_job(&j1, &pfdev, &d1, 0x1000);
	panfrost_job_record_submit(&pfdev, &j1);
	assert(!j1.has_ext_dep);
	assert(j1.submit_seq == 1);
	cfg = panfrost_job_select_flush_cfg(&pfdev, &j1);
	assert(cfg == (JS_CONFIG_START_FLUSH_CLEAN_INVALIDATE | JS_CONFIG_END_FLUSH_CLEAN));
	assert(!(cfg & JS_CONFIG_ENABLE_FLUSH_REDUCTION));
	assert(j1.inv_capture_seq == 1);
	assert(j1.did_clean_inv);
	assert(js.need_l2_inv);
	panfrost_job_complete_flush(&pfdev, &j1);
	assert(!js.need_l2_inv);
	assert(js.clean_inv_done_upto == 1);

	init_job(&j2, &pfdev, &d2, 0x2000);
	panfrost_job_record_submit(&pfdev, &j2);
	assert(j2.submit_seq == 2);
	cfg = panfrost_job_select_flush_cfg(&pfdev, &j2);
	assert(cfg == (JS_CONFIG_START_FLUSH_CLEAN_INVALIDATE |
		       JS_CONFIG_END_FLUSH_CLEAN));
	assert(!(cfg & JS_CONFIG_ENABLE_FLUSH_REDUCTION));
	assert(j2.inv_capture_seq == 2);
	panfrost_job_complete_flush(&pfdev, &j2);
	assert(js.clean_inv_done_upto == 2);

	memset(&sf_local, 0, sizeof(sf_local));
	sf_local.finished.ops = &sched_fence_ops;
	sf_local.finished.signaled = false;
	sf_local.sched = &js.queue[1].sched;

	init_job(&j1, &pfdev, &d1, 0x3000);
	init_job(&j2, &pfdev, &d2, 0x3100);
	panfrost_job_record_submit(&pfdev, &j1);
	add_dep(&j2, &sf_local.finished);
	panfrost_job_record_submit(&pfdev, &j2);
	assert(j1.submit_seq == 3);
	assert(j2.submit_seq == 4);
	assert(!j2.has_ext_dep);

	cfg = panfrost_job_select_flush_cfg(&pfdev, &j1);
	assert(cfg == (JS_CONFIG_START_FLUSH_CLEAN_INVALIDATE |
		       JS_CONFIG_END_FLUSH_CLEAN));
	assert(!(cfg & JS_CONFIG_ENABLE_FLUSH_REDUCTION));
	assert(j1.inv_capture_seq == 4);
	panfrost_job_complete_flush(&pfdev, &j1);
	assert(js.clean_inv_done_upto == 4);

	cfg = panfrost_job_select_flush_cfg(&pfdev, &j2);
	assert(cfg == (JS_CONFIG_START_FLUSH_INV_SHADER_OTHER | JS_CONFIG_END_FLUSH_CLEAN));
	assert(!(cfg & JS_CONFIG_ENABLE_FLUSH_REDUCTION));
	assert(j2.inv_capture_seq == 0);
	panfrost_job_complete_flush(&pfdev, &j2);
	assert(js.clean_inv_done_upto == 4);

	init_job(&j1, &pfdev, &d1, 0x4000);
	panfrost_job_record_submit(&pfdev, &j1);
	assert(j1.submit_seq == 5);
	cfg = panfrost_job_select_flush_cfg(&pfdev, &j1);
	assert(cfg == (JS_CONFIG_START_FLUSH_CLEAN_INVALIDATE |
		       JS_CONFIG_END_FLUSH_CLEAN));
	assert(!(cfg & JS_CONFIG_ENABLE_FLUSH_REDUCTION));
	assert(j1.inv_capture_seq == 5);
	panfrost_job_complete_flush(&pfdev, &j1);
	assert(js.clean_inv_done_upto == 5);

	init_job(&j2, &pfdev, &d2, 0x4100);
	add_dep(&j2, &sf_local.finished);
	panfrost_job_record_submit(&pfdev, &j2);
	assert(j2.submit_seq == 6);
	cfg = panfrost_job_select_flush_cfg(&pfdev, &j2);
	assert(cfg == (JS_CONFIG_START_FLUSH_CLEAN_INVALIDATE |
		       JS_CONFIG_END_FLUSH_CLEAN));
	assert(!(cfg & JS_CONFIG_ENABLE_FLUSH_REDUCTION));
	assert(j2.inv_capture_seq == 6);
	panfrost_job_complete_flush(&pfdev, &j2);
	assert(js.clean_inv_done_upto == 6);

	init_job(&j1, &pfdev, &d1, 0x5000);
	init_job(&j2, &pfdev, &d2, 0x5100);
	init_job(&j3, &pfdev, &d3, 0x5200);
	init_job(&j4, &pfdev, &d4, 0x5300);
	panfrost_job_record_submit(&pfdev, &j1);
	add_dep(&j2, &ext_unsig);
	panfrost_job_record_submit(&pfdev, &j2);
	assert(j2.has_ext_dep);
	memset(&sf_foreign, 0, sizeof(sf_foreign));
	sf_foreign.finished.ops = &sched_fence_ops;
	sf_foreign.finished.signaled = false;
	sf_foreign.sched = &foreign_sched;
	add_dep(&j3, &sf_foreign.finished);
	panfrost_job_record_submit(&pfdev, &j3);
	assert(j3.has_ext_dep);
	add_dep(&j4, &ext_sig);
	panfrost_job_record_submit(&pfdev, &j4);
	assert(j4.has_ext_dep);

	cfg = panfrost_job_select_flush_cfg(&pfdev, &j1);
	assert(j1.inv_capture_seq == j4.submit_seq);
	panfrost_job_complete_flush(&pfdev, &j1);
	assert(js.clean_inv_done_upto == j4.submit_seq);

	cfg = panfrost_job_select_flush_cfg(&pfdev, &j2);
	assert(cfg == (JS_CONFIG_START_FLUSH_CLEAN_INVALIDATE | JS_CONFIG_END_FLUSH_CLEAN));
	cfg = panfrost_job_select_flush_cfg(&pfdev, &j3);
	assert(cfg == (JS_CONFIG_START_FLUSH_CLEAN_INVALIDATE | JS_CONFIG_END_FLUSH_CLEAN));
	cfg = panfrost_job_select_flush_cfg(&pfdev, &j4);
	assert(cfg == (JS_CONFIG_START_FLUSH_CLEAN_INVALIDATE | JS_CONFIG_END_FLUSH_CLEAN));

	init_gpu(&pfdev, &js, g57_feats);
	init_job(&j1, &pfdev, &d1, 0x6000);
	init_job(&j2, &pfdev, &d2, 0x6100);
	panfrost_job_record_submit(&pfdev, &j1);
	panfrost_job_record_submit(&pfdev, &j2);
	cfg = panfrost_job_select_flush_cfg(&pfdev, &j1);
	assert(j1.inv_capture_seq == 2);
	assert(js.need_l2_inv);
	cfg = panfrost_job_select_flush_cfg(&pfdev, &j2);
	assert(cfg == (JS_CONFIG_START_FLUSH_CLEAN_INVALIDATE | JS_CONFIG_END_FLUSH_CLEAN));
	assert(js.need_l2_inv);
	j1.jc = 0;
	panfrost_job_complete_flush(&pfdev, &j1);
	assert(js.clean_inv_done_upto == 0);
	assert(js.need_l2_inv);

	j1.jc = 0x6000;
	d1.error = -ECANCELED;
	panfrost_job_complete_flush(&pfdev, &j1);
	assert(js.clean_inv_done_upto == 0);
	assert(js.need_l2_inv);

	panfrost_job_complete_flush(&pfdev, &j2);
	assert(js.need_l2_inv);

	init_job(&j3, &pfdev, &d3, 0x6200);
	panfrost_job_record_submit(&pfdev, &j3);
	cfg = panfrost_job_select_flush_cfg(&pfdev, &j3);
	assert(cfg == (JS_CONFIG_START_FLUSH_CLEAN_INVALIDATE | JS_CONFIG_END_FLUSH_CLEAN));
	assert(js.need_l2_inv);
	panfrost_job_complete_flush(&pfdev, &j3);
	assert(!js.need_l2_inv);

	init_gpu(&pfdev, &js, BIT_ULL(HW_FEATURE_CLEAN_ONLY_SAFE) | BIT_ULL(HW_FEATURE_FLUSH_REDUCTION));
	init_job(&j1, &pfdev, &d1, 0x7000);
	init_job(&j2, &pfdev, &d2, 0x7100);
	panfrost_job_record_submit(&pfdev, &j1);
	panfrost_job_record_submit(&pfdev, &j2);
	cfg = panfrost_job_select_flush_cfg(&pfdev, &j1);
	assert(cfg == (JS_CONFIG_START_FLUSH_CLEAN_INVALIDATE | JS_CONFIG_END_FLUSH_CLEAN));
	panfrost_job_complete_flush(&pfdev, &j1);
	cfg = panfrost_job_select_flush_cfg(&pfdev, &j2);
	assert(cfg == (JS_CONFIG_START_FLUSH_CLEAN_INVALIDATE | JS_CONFIG_END_FLUSH_CLEAN));
	assert(!(cfg & JS_CONFIG_ENABLE_FLUSH_REDUCTION));

	init_gpu(&pfdev, &js, BIT_ULL(HW_FEATURE_FLUSH_REDUCTION));
	init_job(&j1, &pfdev, &d1, 0x8000);
	panfrost_job_record_submit(&pfdev, &j1);
	cfg = panfrost_job_select_flush_cfg(&pfdev, &j1);
	assert(cfg == (JS_CONFIG_START_FLUSH_CLEAN_INVALIDATE |
		       JS_CONFIG_END_FLUSH_CLEAN_INVALIDATE));
	assert(j1.inv_capture_seq == 0);
	panfrost_job_complete_flush(&pfdev, &j1);
	assert(!js.need_l2_inv);
	init_job(&j2, &pfdev, &d2, 0x8100);
	panfrost_job_record_submit(&pfdev, &j2);
	cfg = panfrost_job_select_flush_cfg(&pfdev, &j2);
	assert(cfg == (JS_CONFIG_START_FLUSH_CLEAN_INVALIDATE |
		       JS_CONFIG_END_FLUSH_CLEAN_INVALIDATE |
		       JS_CONFIG_ENABLE_FLUSH_REDUCTION));

	init_gpu(&pfdev, &js, g57_feats);
	memset(&sf_local, 0, sizeof(sf_local));
	sf_local.finished.ops = &sched_fence_ops;
	sf_local.finished.signaled = false;
	sf_local.sched = &js.queue[1].sched;

	init_job(&j1, &pfdev, &d1, 0x9000);
	init_job(&j2, &pfdev, &d2, 0x9100);
	init_job(&j3, &pfdev, &d3, 0x9200);
	panfrost_job_record_submit(&pfdev, &j1);
	add_dep(&j2, &sf_local.finished);
	panfrost_job_record_submit(&pfdev, &j2);
	assert(!j2.has_ext_dep);
	add_dep(&j3, &sf_local.finished);
	panfrost_job_record_submit(&pfdev, &j3);
	assert(!j3.has_ext_dep);
	cfg = panfrost_job_select_flush_cfg(&pfdev, &j1);
	assert(j1.inv_capture_seq == j3.submit_seq);
	panfrost_job_complete_flush(&pfdev, &j1);
	assert(js.clean_inv_done_upto == j3.submit_seq);

	sf_local.finished.signaled = true;
	sf_local.finished.error = -ECANCELED;
	cfg = panfrost_job_select_flush_cfg(&pfdev, &j2);
	assert(cfg == (JS_CONFIG_START_FLUSH_CLEAN_INVALIDATE | JS_CONFIG_END_FLUSH_CLEAN));
	assert(j2.inv_capture_seq == j3.submit_seq);

	sf_local.finished.error = -ESRCH;
	cfg = panfrost_job_select_flush_cfg(&pfdev, &j3);
	assert(cfg == (JS_CONFIG_START_FLUSH_CLEAN_INVALIDATE | JS_CONFIG_END_FLUSH_CLEAN));

	{
		struct panfrost_fence pf_local = {
			.base = { .ops = &panfrost_fence_ops, .signaled = false },
			.dev = &g_ddev,
		};
		struct panfrost_fence pf_foreign = {
			.base = { .ops = &panfrost_fence_ops, .signaled = false },
			.dev = &g_other_ddev,
		};

		init_gpu(&pfdev, &js, g57_feats);
		init_job(&j1, &pfdev, &d1, 0xa000);
		init_job(&j2, &pfdev, &d2, 0xa100);
		add_dep(&j1, &pf_local.base);
		panfrost_job_record_submit(&pfdev, &j1);
		assert(!j1.has_ext_dep);
		add_dep(&j2, &pf_foreign.base);
		panfrost_job_record_submit(&pfdev, &j2);
		assert(j2.has_ext_dep);
	}

	init_gpu(&pfdev, &js, g57_feats);
	init_job(&j1, &pfdev, &d1, 0xb000);
	j1.requirements = PANFROST_JD_REQ_FS | PANFROST_JD_REQ_END_NO_FLUSH;
	panfrost_job_record_submit(&pfdev, &j1);
	cfg = panfrost_job_select_flush_cfg(&pfdev, &j1);
	assert(cfg == (JS_CONFIG_START_FLUSH_CLEAN_INVALIDATE | JS_CONFIG_END_FLUSH_CLEAN));
	assert(j1.inv_capture_seq == 1);
	assert(js.need_l2_inv);
	panfrost_job_complete_flush(&pfdev, &j1);
	assert(!js.need_l2_inv);

	init_gpu(&pfdev, &js, g57_feats);
	init_job(&j1, &pfdev, &d1, 0xb100);
	j1.requirements = PANFROST_JD_REQ_END_NO_FLUSH;
	add_dep(&j1, &ext_unsig);
	panfrost_job_record_submit(&pfdev, &j1);
	assert(j1.has_ext_dep);
	cfg = panfrost_job_select_flush_cfg(&pfdev, &j1);
	assert(cfg == (JS_CONFIG_START_FLUSH_CLEAN_INVALIDATE | JS_CONFIG_END_FLUSH_CLEAN));

	init_gpu(&pfdev, &js, BIT_ULL(HW_FEATURE_CLEAN_ONLY_SAFE) |
			      BIT_ULL(HW_FEATURE_FLUSH_REDUCTION));
	init_job(&j1, &pfdev, &d1, 0xb200);
	j1.requirements = PANFROST_JD_REQ_FS | PANFROST_JD_REQ_END_NO_FLUSH;
	panfrost_job_record_submit(&pfdev, &j1);
	cfg = panfrost_job_select_flush_cfg(&pfdev, &j1);
	assert(cfg == (JS_CONFIG_START_FLUSH_CLEAN_INVALIDATE | JS_CONFIG_END_FLUSH_CLEAN));
	assert((cfg & JS_CONFIG_END_FLUSH_CLEAN_INVALIDATE) != JS_CONFIG_END_FLUSH_NO_ACTION);
	assert(j1.inv_capture_seq == 1);
	panfrost_job_complete_flush(&pfdev, &j1);
	assert(js.clean_inv_done_upto == 1);

	init_gpu(&pfdev, &js, BIT_ULL(HW_FEATURE_CLEAN_ONLY_SAFE));
	init_job(&j1, &pfdev, &d1, 0xb300);
	init_job(&j2, &pfdev, &d2, 0xb400);
	j1.requirements = PANFROST_JD_REQ_END_NO_FLUSH;
	panfrost_job_record_submit(&pfdev, &j1);
	cfg = panfrost_job_select_flush_cfg(&pfdev, &j1);
	assert(cfg == (JS_CONFIG_START_FLUSH_CLEAN_INVALIDATE | JS_CONFIG_END_FLUSH_CLEAN));
	panfrost_job_complete_flush(&pfdev, &j1);
	assert(js.clean_inv_done_upto == 1);
	panfrost_job_record_submit(&pfdev, &j2);
	j2.requirements = PANFROST_JD_REQ_END_NO_FLUSH | PANFROST_JD_REQ_START_NO_INV;
	cfg = panfrost_job_select_flush_cfg(&pfdev, &j2);
	assert(cfg == (JS_CONFIG_START_FLUSH_CLEAN_INVALIDATE | JS_CONFIG_END_FLUSH_CLEAN));
	assert(j2.inv_capture_seq == 2);

	init_gpu(&pfdev, &js, g57_feats);
	init_job(&j1, &pfdev, &d1, 0xc000);
	init_job(&j2, &pfdev, &d2, 0xc100);
	panfrost_job_record_submit(&pfdev, &j1);
	cfg = panfrost_job_select_flush_cfg(&pfdev, &j1);
	assert(cfg == (JS_CONFIG_START_FLUSH_CLEAN_INVALIDATE | JS_CONFIG_END_FLUSH_CLEAN));
	panfrost_job_complete_flush(&pfdev, &j1);
	assert(js.clean_inv_done_upto == 1);
	panfrost_job_record_submit(&pfdev, &j2);
	assert(j2.submit_seq == 2);
	cfg = panfrost_job_select_flush_cfg(&pfdev, &j2);
	assert(cfg == (JS_CONFIG_START_FLUSH_CLEAN_INVALIDATE |
		       JS_CONFIG_END_FLUSH_CLEAN));
	assert(!(cfg & JS_CONFIG_ENABLE_FLUSH_REDUCTION));
	assert(j2.inv_capture_seq == 2);

	init_gpu(&pfdev, &js, g57_feats);
	init_job(&j1, &pfdev, &d1, 0xc200);
	init_job(&j2, &pfdev, &d2, 0xc300);
	panfrost_job_record_submit(&pfdev, &j1);
	cfg = panfrost_job_select_flush_cfg(&pfdev, &j1);
	panfrost_job_complete_flush(&pfdev, &j1);
	assert(js.clean_inv_done_upto == 1);
	panfrost_job_record_submit(&pfdev, &j2);
	j2.requirements = PANFROST_JD_REQ_START_NO_INV;
	cfg = panfrost_job_select_flush_cfg(&pfdev, &j2);
	assert(cfg == (JS_CONFIG_START_FLUSH_INV_SHADER_OTHER |
		       JS_CONFIG_END_FLUSH_CLEAN));
	assert(!(cfg & JS_CONFIG_ENABLE_FLUSH_REDUCTION));
	assert(j2.inv_capture_seq == 0);
	assert(js.clean_inv_done_upto == 1);

	panfrost_job_bump_cpu_write_epoch(&pfdev);
	init_job(&j3, &pfdev, &d3, 0xc380);
	panfrost_job_record_submit(&pfdev, &j3);
	j3.requirements = PANFROST_JD_REQ_START_NO_INV | PANFROST_JD_REQ_END_NO_FLUSH;
	cfg = panfrost_job_select_flush_cfg(&pfdev, &j3);
	assert(cfg == (JS_CONFIG_START_FLUSH_CLEAN_INVALIDATE |
		       JS_CONFIG_END_FLUSH_NO_ACTION));
	assert(j3.inv_epoch_capture == 1);
	assert(!j3.did_end_clean);
	panfrost_job_complete_flush(&pfdev, &j3);
	assert(js.l2_inv_done_epoch == 1);
	{
		u64 target = 0;

		assert(panfrost_job_l2_needs_clean(&pfdev, &target));
		assert(target == 1);
	}

	init_job(&j4, &pfdev, &d4, 0xc3c0);
	panfrost_job_record_submit(&pfdev, &j4);
	j4.requirements = PANFROST_JD_REQ_START_NO_INV | PANFROST_JD_REQ_END_NO_FLUSH;
	cfg = panfrost_job_select_flush_cfg(&pfdev, &j4);
	assert(cfg == (JS_CONFIG_START_FLUSH_INV_SHADER_OTHER |
		       JS_CONFIG_END_FLUSH_NO_ACTION));
	panfrost_job_complete_flush(&pfdev, &j4);
	{
		u64 target = 0;

		assert(panfrost_job_l2_needs_clean(&pfdev, &target));
		assert(target == 2);
		panfrost_job_mark_l2_clean(&pfdev, target);
		assert(!panfrost_job_l2_needs_clean(&pfdev, &target));
	}

	init_job(&j1, &pfdev, &d1, 0xc3e0);
	j1.has_dmabuf_bo = true;
	j1.requirements = PANFROST_JD_REQ_START_NO_INV | PANFROST_JD_REQ_END_NO_FLUSH;
	panfrost_job_record_submit(&pfdev, &j1);
	cfg = panfrost_job_select_flush_cfg(&pfdev, &j1);
	assert(cfg == (JS_CONFIG_START_FLUSH_CLEAN_INVALIDATE |
		       JS_CONFIG_END_FLUSH_CLEAN));
	assert(j1.did_clean_inv);
	assert(j1.did_end_clean);
	panfrost_job_complete_flush(&pfdev, &j1);

	init_job(&j2, &pfdev, &d2, 0xc3f0);
	j2.requirements = PANFROST_JD_REQ_END_NO_FLUSH;
	panfrost_job_record_submit(&pfdev, &j2);
	cfg = panfrost_job_select_flush_cfg(&pfdev, &j2);
	assert(cfg == (JS_CONFIG_START_FLUSH_CLEAN_INVALIDATE |
		       JS_CONFIG_END_FLUSH_NO_ACTION));
	panfrost_job_complete_flush(&pfdev, &j2);
	assert(panfrost_job_l2_needs_clean(&pfdev, NULL));

	init_job(&j3, &pfdev, &d3, 0xc3f8);
	panfrost_job_record_submit(&pfdev, &j3);
	cfg = panfrost_job_select_flush_cfg(&pfdev, &j3);
	assert(cfg == (JS_CONFIG_START_FLUSH_CLEAN_INVALIDATE |
		       JS_CONFIG_END_FLUSH_CLEAN));
	assert(j3.l2_clean_capture_seq == 3);
	panfrost_job_complete_flush(&pfdev, &j3);
	assert(!panfrost_job_l2_needs_clean(&pfdev, NULL));

	init_gpu(&pfdev, &js, BIT_ULL(HW_FEATURE_CLEAN_ONLY_SAFE));
	init_job(&j1, &pfdev, &d1, 0xc400);
	init_job(&j2, &pfdev, &d2, 0xc500);
	panfrost_job_record_submit(&pfdev, &j1);
	cfg = panfrost_job_select_flush_cfg(&pfdev, &j1);
	panfrost_job_complete_flush(&pfdev, &j1);
	panfrost_job_record_submit(&pfdev, &j2);
	j2.requirements = PANFROST_JD_REQ_START_NO_INV;
	cfg = panfrost_job_select_flush_cfg(&pfdev, &j2);
	assert(cfg == (JS_CONFIG_START_FLUSH_CLEAN_INVALIDATE | JS_CONFIG_END_FLUSH_CLEAN));
	assert(j2.inv_capture_seq == 2);

	init_gpu(&pfdev, &js, g57_feats);
	init_job(&j1, &pfdev, &d1, 0xd000);
	init_job(&j2, &pfdev, &d2, 0xd100);
	panfrost_job_record_submit(&pfdev, &j1);
	cfg = panfrost_job_select_flush_cfg(&pfdev, &j1);
	assert(cfg == (JS_CONFIG_START_FLUSH_CLEAN_INVALIDATE | JS_CONFIG_END_FLUSH_CLEAN));
	assert(j1.inv_capture_seq == 1);
	assert(js.need_l2_inv);
	d1.error = -ETIMEDOUT;
	panfrost_job_complete_flush(&pfdev, &j1);
	assert(js.need_l2_inv);
	assert(js.clean_inv_done_upto == 0);
	panfrost_job_record_submit(&pfdev, &j2);
	j2.requirements = PANFROST_JD_REQ_START_NO_INV | PANFROST_JD_REQ_END_NO_FLUSH;
	cfg = panfrost_job_select_flush_cfg(&pfdev, &j2);
	assert(cfg == (JS_CONFIG_START_FLUSH_CLEAN_INVALIDATE | JS_CONFIG_END_FLUSH_NO_ACTION));
	assert(j2.inv_capture_seq == 2);
	assert(js.need_l2_inv);
	panfrost_job_complete_flush(&pfdev, &j2);
	assert(!js.need_l2_inv);
	assert(panfrost_job_l2_needs_clean(&pfdev, NULL));

	init_gpu(&pfdev, &js, g57_feats);
	init_job(&j1, &pfdev, &d1, 0xd200);
	panfrost_job_record_submit(&pfdev, &j1);
	cfg = panfrost_job_select_flush_cfg(&pfdev, &j1);
	assert(js.need_l2_inv);
	j1.jc = 0;
	d1.error = -ECANCELED;
	panfrost_job_complete_flush(&pfdev, &j1);
	assert(js.need_l2_inv);
	assert(js.clean_inv_done_upto == 0);

	init_gpu(&pfdev, &js, g57_feats);
	init_job(&j1, &pfdev, &d1, 0xe000);
	init_job(&j2, &pfdev, &d2, 0xe100);
	panfrost_job_record_submit(&pfdev, &j1);
	cfg = panfrost_job_select_flush_cfg(&pfdev, &j1);
	panfrost_job_complete_flush(&pfdev, &j1);
	assert(js.clean_inv_done_upto == 1);
	assert(!js.need_l2_inv);
	panfrost_job_force_l2_inv(&pfdev);
	assert(js.need_l2_inv);
	assert(js.clean_inv_done_upto == 0);
	assert(!js.job_lock.locked);
	panfrost_job_record_submit(&pfdev, &j2);
	j2.requirements = PANFROST_JD_REQ_START_NO_INV;
	cfg = panfrost_job_select_flush_cfg(&pfdev, &j2);
	assert(cfg == (JS_CONFIG_START_FLUSH_CLEAN_INVALIDATE | JS_CONFIG_END_FLUSH_CLEAN));
	assert(j2.inv_capture_seq == 2);
	assert(js.need_l2_inv);
	panfrost_job_complete_flush(&pfdev, &j2);
	assert(!js.need_l2_inv);

	{
		struct panfrost_device bare;

		memset(&bare, 0, sizeof(bare));
		panfrost_job_force_l2_inv(&bare);
		assert(bare.js == NULL);
	}

	init_gpu(&pfdev, &js, g57_feats);
	init_job(&j1, &pfdev, &d1, 0xf000);
	init_job(&j2, &pfdev, &d2, 0xf100);
	init_job(&j3, &pfdev, &d3, 0xf200);
	j1.requirements = PANFROST_JD_REQ_END_NO_FLUSH;
	panfrost_job_record_submit(&pfdev, &j1);
	cfg = panfrost_job_select_flush_cfg(&pfdev, &j1);
	assert(cfg == (JS_CONFIG_START_FLUSH_CLEAN_INVALIDATE |
		       JS_CONFIG_END_FLUSH_NO_ACTION));
	panfrost_job_complete_flush(&pfdev, &j1);
	assert(panfrost_job_l2_needs_clean(&pfdev, NULL));

	j2.requirements = PANFROST_JD_REQ_START_NO_INV | PANFROST_JD_REQ_END_NO_FLUSH;
	panfrost_job_record_submit(&pfdev, &j2);
	cfg = panfrost_job_select_flush_cfg(&pfdev, &j2);
	assert(cfg == (JS_CONFIG_START_FLUSH_INV_SHADER_OTHER |
		       JS_CONFIG_END_FLUSH_NO_ACTION));

	j3.requirements = PANFROST_JD_REQ_FS;
	panfrost_job_record_submit(&pfdev, &j3);
	cfg = panfrost_job_select_flush_cfg(&pfdev, &j3);
	assert(cfg == (JS_CONFIG_START_FLUSH_CLEAN_INVALIDATE |
		       JS_CONFIG_END_FLUSH_CLEAN));
	assert(j3.l2_clean_capture_seq == 1);

	panfrost_job_complete_flush(&pfdev, &j2);
	panfrost_job_complete_flush(&pfdev, &j3);
	{
		u64 target = 0;

		assert(panfrost_job_l2_needs_clean(&pfdev, &target));
		assert(target == 2);
	}

	init_gpu(&pfdev, &js, g57_feats);
	init_job(&j1, &pfdev, &d1, 0xf300);
	init_job(&j2, &pfdev, &d2, 0xf400);
	panfrost_job_record_submit(&pfdev, &j1);
	cfg = panfrost_job_select_flush_cfg(&pfdev, &j1);
	panfrost_job_complete_flush(&pfdev, &j1);
	j2.requirements = PANFROST_JD_REQ_START_NO_INV | PANFROST_JD_REQ_END_NO_FLUSH;
	panfrost_job_record_submit(&pfdev, &j2);
	cfg = panfrost_job_select_flush_cfg(&pfdev, &j2);
	assert(cfg == (JS_CONFIG_START_FLUSH_INV_SHADER_OTHER |
		       JS_CONFIG_END_FLUSH_NO_ACTION));
	js.need_l2_inv_gen++;
	js.need_l2_inv = true;
	js.clean_inv_done_upto = 0;
	js.l2_inv_done_epoch = 0;
	cfg = panfrost_job_select_flush_cfg(&pfdev, &j2);
	assert(cfg == (JS_CONFIG_START_FLUSH_CLEAN_INVALIDATE |
		       JS_CONFIG_END_FLUSH_NO_ACTION));
	assert(j2.did_clean_inv);

	init_gpu(&pfdev, &js, g57_feats);
	init_job(&j1, &pfdev, &d1, 0xf500);
	init_job(&j2, &pfdev, &d2, 0xf600);
	panfrost_job_record_submit(&pfdev, &j1);
	cfg = panfrost_job_select_flush_cfg(&pfdev, &j1);
	panfrost_job_complete_flush(&pfdev, &j1);
	assert(atomic64_read(&pfdev.l2_start_no_inv_count) == 0);
	assert(atomic64_read(&pfdev.l2_end_no_flush_count) == 0);
	j2.requirements = PANFROST_JD_REQ_START_NO_INV | PANFROST_JD_REQ_END_NO_FLUSH;
	panfrost_job_record_submit(&pfdev, &j2);
	cfg = panfrost_job_select_flush_cfg(&pfdev, &j2);
	assert(cfg == (JS_CONFIG_START_FLUSH_INV_SHADER_OTHER |
		       JS_CONFIG_END_FLUSH_NO_ACTION));
	assert(atomic64_read(&pfdev.l2_start_no_inv_count) == 1);
	assert(atomic64_read(&pfdev.l2_end_no_flush_count) == 1);
	pfdev.l2_retention = false;
	cfg = panfrost_job_select_flush_cfg(&pfdev, &j2);
	assert(cfg == (JS_CONFIG_START_FLUSH_CLEAN_INVALIDATE |
		       JS_CONFIG_END_FLUSH_CLEAN));
	assert(atomic64_read(&pfdev.l2_start_no_inv_count) == 1);
	assert(atomic64_read(&pfdev.l2_end_no_flush_count) == 1);

	return 0;
}
