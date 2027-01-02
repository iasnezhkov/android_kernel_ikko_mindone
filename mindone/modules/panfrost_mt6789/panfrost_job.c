// SPDX-License-Identifier: GPL-2.0
/*
 * Copyright 2019 Linaro, Ltd, Rob Herring <robh@kernel.org>
 * Copyright 2019 Collabora ltd.
 */

#include <linux/capability.h>
#include <linux/cpu.h>
#include <linux/cpumask.h>
#include <linux/delay.h>
#include <linux/interrupt.h>
#include <linux/io.h>
#include <linux/iopoll.h>
#include <linux/moduleparam.h>
#include <linux/platform_device.h>
#include <linux/pm_runtime.h>
#include <linux/sched/mm.h>
#include <linux/sched/prio.h>
#include <linux/workqueue.h>
#include <linux/dma-resv.h>
#include <drm/drm_auth.h>
#include <drm/gpu_scheduler.h>
#include <drm/panfrost_drm.h>

#include "panfrost_device.h"
#include "panfrost_devfreq.h"
#include "panfrost_job.h"
#include "panfrost_features.h"
#include "panfrost_issues.h"
#include "panfrost_gem.h"
#include "panfrost_regs.h"
#include "panfrost_gpu.h"
#include "panfrost_mmu.h"
#include "panfrost_dump.h"

#define JOB_TIMEOUT_MS 2500
#define COMPUTE_JOB_TIMEOUT_MS 10000

static unsigned int job_timeout_ms = JOB_TIMEOUT_MS;
module_param(job_timeout_ms, uint, 0444);

static unsigned int compute_job_timeout_ms = COMPUTE_JOB_TIMEOUT_MS;
module_param(compute_job_timeout_ms, uint, 0444);

#define job_write(dev, reg, data) writel(data, dev->iomem + (reg))
#define job_read(dev, reg) readl(dev->iomem + (reg))

struct panfrost_queue_state {
	struct drm_gpu_scheduler sched;
	u64 fence_context;
	u64 emit_seqno;
};

static bool batch_job_pm_runtime = true;
module_param(batch_job_pm_runtime, bool, 0644);
MODULE_PARM_DESC(batch_job_pm_runtime,
		 "Hold a single pm_runtime reference across concurrently active GPU jobs");

struct panfrost_job_slot {
	struct panfrost_queue_state queue[NUM_JOB_SLOTS];
	struct workqueue_struct *submit_wq;
	spinlock_t job_lock;
	atomic_t pm_active_jobs;
	atomic64_t submit_seq;
	atomic64_t cpu_write_epoch;
	atomic64_t l2_dirty_seq;
	atomic64_t l2_clean_seq;
	u64 clean_inv_done_upto;
	u64 l2_inv_done_epoch;
	u64 need_l2_inv_gen;
	bool need_l2_inv;
	int irq;
};

static struct panfrost_job *
to_panfrost_job(struct drm_sched_job *sched_job)
{
	return container_of(sched_job, struct panfrost_job, base);
}

struct panfrost_fence {
	struct dma_fence base;
	struct drm_device *dev;

	u64 seqno;
	int queue;
};

static inline struct panfrost_fence *
to_panfrost_fence(struct dma_fence *fence)
{
	return (struct panfrost_fence *)fence;
}

static const char *panfrost_fence_get_driver_name(struct dma_fence *fence)
{
	return "panfrost";
}

static const char *panfrost_fence_get_timeline_name(struct dma_fence *fence)
{
	struct panfrost_fence *f = to_panfrost_fence(fence);

	switch (f->queue) {
	case 0:
		return "panfrost-js-0";
	case 1:
		return "panfrost-js-1";
	case 2:
		return "panfrost-js-2";
	default:
		return NULL;
	}
}

static const struct dma_fence_ops panfrost_fence_ops = {
	.get_driver_name = panfrost_fence_get_driver_name,
	.get_timeline_name = panfrost_fence_get_timeline_name,
};

static struct dma_fence *panfrost_fence_create(struct panfrost_device *pfdev, int js_num)
{
	struct panfrost_fence *fence;
	struct panfrost_job_slot *js = pfdev->js;

	fence = kzalloc(sizeof(*fence), GFP_KERNEL);
	if (!fence)
		return ERR_PTR(-ENOMEM);

	fence->dev = pfdev->ddev;
	fence->queue = js_num;
	fence->seqno = ++js->queue[js_num].emit_seqno;
	dma_fence_init(&fence->base, &panfrost_fence_ops, &js->job_lock,
		       js->queue[js_num].fence_context, fence->seqno);

	return &fence->base;
}

int panfrost_job_get_slot(struct panfrost_job *job)
{

	if (job->requirements & PANFROST_JD_REQ_FS)
		return 0;

#if 0
	if (job->requirements & PANFROST_JD_REQ_ONLY_COMPUTE) {
		if ((job->requirements & PANFROST_JD_REQ_CORE_GRP_MASK) &&
		    (job->pfdev->features.nr_core_groups == 2))
			return 2;
		if (panfrost_has_hw_issue(job->pfdev, HW_ISSUE_8987))
			return 2;
	}
#endif
	return 1;
}

static void panfrost_job_write_affinity(struct panfrost_device *pfdev,
					u32 requirements,
					int js)
{
	u64 affinity;

	affinity = pfdev->features.shader_present;

	job_write(pfdev, JS_AFFINITY_NEXT_LO(js), lower_32_bits(affinity));
	job_write(pfdev, JS_AFFINITY_NEXT_HI(js), upper_32_bits(affinity));
}

static u32
panfrost_get_job_chain_flag(const struct panfrost_job *job)
{
	struct panfrost_fence *f = to_panfrost_fence(job->done_fence);

	if (!panfrost_has_hw_feature(job->pfdev, HW_FEATURE_JOBCHAIN_DISAMBIGUATION))
		return 0;

	return (f->seqno & 1) ? JS_CONFIG_JOB_CHAIN_FLAG : 0;
}

static struct panfrost_job *
panfrost_dequeue_job(struct panfrost_device *pfdev, int slot)
{
	struct panfrost_job *job = pfdev->jobs[slot][0];

	WARN_ON(!job);

	if (job->is_profiled && job->engine_usage) {
		job->engine_usage->elapsed_ns[slot] +=
			ktime_to_ns(ktime_sub(ktime_get(), job->start_time));
		job->engine_usage->cycles[slot] +=
			panfrost_cycle_counter_read(pfdev) - job->start_cycles;
	}

	if (job->requirements & PANFROST_JD_REQ_CYCLE_COUNT || job->is_profiled)
		panfrost_cycle_counter_put(pfdev);

	pfdev->jobs[slot][0] = pfdev->jobs[slot][1];
	pfdev->jobs[slot][1] = NULL;

	return job;
}

static unsigned int
panfrost_enqueue_job(struct panfrost_device *pfdev, int slot,
		     struct panfrost_job *job)
{
	if (WARN_ON(!job))
		return 0;

	if (!pfdev->jobs[slot][0]) {
		pfdev->jobs[slot][0] = job;
		return 0;
	}

	WARN_ON(pfdev->jobs[slot][1]);
	pfdev->jobs[slot][1] = job;
	WARN_ON(panfrost_get_job_chain_flag(job) ==
		panfrost_get_job_chain_flag(pfdev->jobs[slot][0]));
	return 1;
}

static bool panfrost_fence_is_local(struct panfrost_device *pfdev,
				    struct dma_fence *fence)
{
	struct drm_sched_fence *sf;
	unsigned int i;

	if (fence->ops == &panfrost_fence_ops)
		return to_panfrost_fence(fence)->dev == pfdev->ddev;

	sf = to_drm_sched_fence(fence);
	if (!sf)
		return false;

	for (i = 0; i < NUM_JOB_SLOTS; i++) {
		if (sf->sched == &pfdev->js->queue[i].sched)
			return true;
	}

	return false;
}

static bool panfrost_job_has_ext_dep(struct panfrost_device *pfdev,
				     struct panfrost_job *job)
{
	struct dma_fence *fence;
	unsigned long index;

	xa_for_each(&job->base.dependencies, index, fence) {
		if (!panfrost_fence_is_local(pfdev, fence))
			return true;
	}

	return false;
}

static bool panfrost_job_has_failed_dep(struct panfrost_job *job)
{
	struct dma_fence *fence;
	unsigned long index;

	xa_for_each(&job->base.dependencies, index, fence) {
		if (READ_ONCE(fence->error))
			return true;
	}

	return false;
}

static void panfrost_job_record_submit(struct panfrost_device *pfdev,
				       struct panfrost_job *job)
{
	job->has_ext_dep = panfrost_job_has_ext_dep(pfdev, job);
	job->cpu_write_epoch = (u64)atomic64_read_acquire(&pfdev->js->cpu_write_epoch);
	job->submit_seq = (u64)atomic64_inc_return(&pfdev->js->submit_seq);
}

static u32 panfrost_job_select_flush_cfg(struct panfrost_device *pfdev,
					 struct panfrost_job *job)
{
	bool inv_shader_other =
		panfrost_has_hw_feature(pfdev, HW_FEATURE_FLUSH_INV_SHADER_OTHER);
	bool failed_dep = panfrost_job_has_failed_dep(job);
	bool force_inv = pfdev->js->need_l2_inv || job->has_ext_dep ||
			 job->has_dmabuf_bo || failed_dep;
	u32 flush_cfg;

	if (panfrost_has_hw_feature(pfdev, HW_FEATURE_CLEAN_ONLY_SAFE)) {
		bool l2_ret = READ_ONCE(pfdev->l2_retention);
		bool want_start_no_inv =
			l2_ret && !!(job->requirements & PANFROST_JD_REQ_START_NO_INV);
		bool want_end_no_flush =
			l2_ret && !!(job->requirements & PANFROST_JD_REQ_END_NO_FLUSH);
		bool allow_end_no_flush = want_end_no_flush &&
					  inv_shader_other &&
					  !(job->requirements & PANFROST_JD_REQ_FS) &&
					  !job->has_ext_dep &&
					  !job->has_dmabuf_bo &&
					  !failed_dep;
		bool start_no_inv_ok = want_start_no_inv &&
				       inv_shader_other &&
				       !force_inv &&
				       job->cpu_write_epoch <=
				       pfdev->js->l2_inv_done_epoch;
		bool need_inv = force_inv ||
				(!start_no_inv_ok &&
				 job->submit_seq > pfdev->js->clean_inv_done_upto);
		u32 start_cfg;
		u32 end_cfg;

		if (need_inv) {
			job->inv_capture_seq =
				(u64)atomic64_read_acquire(&pfdev->js->submit_seq);
			job->inv_epoch_capture =
				(u64)atomic64_read_acquire(&pfdev->js->cpu_write_epoch);
			job->inv_gen = pfdev->js->need_l2_inv_gen;
			job->did_clean_inv = true;
			start_cfg = JS_CONFIG_START_FLUSH_CLEAN_INVALIDATE;
		} else {
			job->inv_capture_seq = 0;
			job->inv_epoch_capture = 0;
			job->did_clean_inv = false;
			if (start_no_inv_ok)
				atomic64_inc(&pfdev->l2_start_no_inv_count);
			start_cfg = inv_shader_other ?
				    JS_CONFIG_START_FLUSH_INV_SHADER_OTHER :
				    JS_CONFIG_START_FLUSH_CLEAN_INVALIDATE;
		}

		if (allow_end_no_flush) {
			job->did_end_clean = false;
			job->l2_clean_capture_seq = 0;
			atomic64_inc(&pfdev->l2_end_no_flush_count);
			end_cfg = JS_CONFIG_END_FLUSH_NO_ACTION;
		} else {
			job->did_end_clean = true;
			job->l2_clean_capture_seq =
				(u64)atomic64_read_acquire(&pfdev->js->l2_dirty_seq);
			end_cfg = JS_CONFIG_END_FLUSH_CLEAN;
		}

		return start_cfg | end_cfg;
	}

	job->inv_capture_seq = 0;
	job->inv_epoch_capture = 0;
	job->inv_gen = pfdev->js->need_l2_inv_gen;
	job->did_clean_inv = true;
	job->did_end_clean = true;
	job->l2_clean_capture_seq =
		(u64)atomic64_read_acquire(&pfdev->js->l2_dirty_seq);
	flush_cfg = JS_CONFIG_START_FLUSH_CLEAN_INVALIDATE |
		    JS_CONFIG_END_FLUSH_CLEAN_INVALIDATE;
	if (!force_inv &&
	    panfrost_has_hw_feature(pfdev, HW_FEATURE_FLUSH_REDUCTION))
		flush_cfg |= JS_CONFIG_ENABLE_FLUSH_REDUCTION;
	return flush_cfg;
}

void panfrost_job_bump_cpu_write_epoch(struct panfrost_device *pfdev)
{
	if (!pfdev->js)
		return;

	atomic64_inc_return(&pfdev->js->cpu_write_epoch);
}

bool panfrost_job_l2_needs_clean(struct panfrost_device *pfdev, u64 *target_seq)
{
	u64 dirty, clean;

	if (!pfdev->js)
		return false;

	dirty = (u64)atomic64_read_acquire(&pfdev->js->l2_dirty_seq);
	clean = (u64)atomic64_read_acquire(&pfdev->js->l2_clean_seq);
	if (dirty <= clean)
		return false;

	if (target_seq)
		*target_seq = dirty;
	return true;
}

void panfrost_job_mark_l2_clean(struct panfrost_device *pfdev, u64 clean_seq)
{
	unsigned long flags;
	u64 cur;

	if (!pfdev->js)
		return;

	spin_lock_irqsave(&pfdev->js->job_lock, flags);
	cur = (u64)atomic64_read(&pfdev->js->l2_clean_seq);
	if (clean_seq > cur)
		atomic64_set_release(&pfdev->js->l2_clean_seq, (s64)clean_seq);
	spin_unlock_irqrestore(&pfdev->js->job_lock, flags);
}

void panfrost_job_force_l2_inv(struct panfrost_device *pfdev)
{
	unsigned long flags;

	if (!pfdev->js)
		return;

	spin_lock_irqsave(&pfdev->js->job_lock, flags);
	pfdev->js->need_l2_inv_gen++;
	pfdev->js->need_l2_inv = true;
	pfdev->js->clean_inv_done_upto = 0;
	pfdev->js->l2_inv_done_epoch = 0;
	atomic64_inc_return(&pfdev->js->cpu_write_epoch);
	spin_unlock_irqrestore(&pfdev->js->job_lock, flags);
}

static void panfrost_job_complete_flush(struct panfrost_device *pfdev,
					struct panfrost_job *job)
{
	if (job->done_fence->error) {
		pfdev->js->need_l2_inv_gen++;
		pfdev->js->need_l2_inv = true;
		pfdev->js->clean_inv_done_upto = 0;
		pfdev->js->l2_inv_done_epoch = 0;
		atomic64_inc_return(&pfdev->js->l2_dirty_seq);
		return;
	}

	if (!job->jc)
		return;

	if (job->did_clean_inv &&
	    job->inv_gen == pfdev->js->need_l2_inv_gen) {
		pfdev->js->need_l2_inv = false;
		if (job->inv_capture_seq > pfdev->js->clean_inv_done_upto)
			pfdev->js->clean_inv_done_upto = job->inv_capture_seq;
		if (job->inv_epoch_capture > pfdev->js->l2_inv_done_epoch)
			pfdev->js->l2_inv_done_epoch = job->inv_epoch_capture;
	}

	if (!job->did_end_clean) {
		atomic64_inc_return(&pfdev->js->l2_dirty_seq);
	} else {
		u64 cur = (u64)atomic64_read(&pfdev->js->l2_clean_seq);

		if (job->l2_clean_capture_seq > cur)
			atomic64_set_release(&pfdev->js->l2_clean_seq,
					     (s64)job->l2_clean_capture_seq);
	}
}

static int panfrost_job_pm_get(struct panfrost_device *pfdev,
			       struct panfrost_job *job)
{
	int ret;

	if (!READ_ONCE(batch_job_pm_runtime)) {
		job->pm_batched = false;
		ret = pm_runtime_get_sync(pfdev->dev);
		if (ret < 0)
			pm_runtime_put_noidle(pfdev->dev);
		return ret;
	}

	job->pm_batched = true;
	if (atomic_inc_not_zero(&pfdev->js->pm_active_jobs))
		return 0;

	ret = pm_runtime_get_sync(pfdev->dev);
	if (ret < 0) {
		pm_runtime_put_noidle(pfdev->dev);
		return ret;
	}

	if (atomic_inc_return(&pfdev->js->pm_active_jobs) > 1)
		pm_runtime_put_noidle(pfdev->dev);

	return 0;
}

static void panfrost_job_pm_put(struct panfrost_device *pfdev,
				struct panfrost_job *job, bool autosuspend)
{
	if (!job->pm_batched) {
		if (autosuspend) {
			pm_runtime_mark_last_busy(pfdev->dev);
			pm_runtime_put_autosuspend(pfdev->dev);
		} else {
			pm_runtime_put_noidle(pfdev->dev);
		}
		return;
	}

	if (atomic_dec_and_test(&pfdev->js->pm_active_jobs)) {
		if (autosuspend) {
			pm_runtime_mark_last_busy(pfdev->dev);
			pm_runtime_put_autosuspend(pfdev->dev);
		} else {
			pm_runtime_put_noidle(pfdev->dev);
		}
	}
}

static int panfrost_job_hw_submit(struct panfrost_job *job, int js)
{
	struct panfrost_device *pfdev = job->pfdev;
	unsigned int subslot;
	u32 cfg;
	u64 jc_head = job->jc;
	int ret;

	ret = panfrost_job_pm_get(pfdev, job);
	if (ret < 0)
		return ret;

	if (WARN_ON(job_read(pfdev, JS_COMMAND_NEXT(js)))) {
		panfrost_job_pm_put(pfdev, job, true);
		return -EINVAL;
	}

	ret = panfrost_mmu_as_get(pfdev, job->mmu);
	if (ret < 0) {
		panfrost_job_pm_put(pfdev, job, true);
		return ret;
	}

	cfg = ret;
	panfrost_devfreq_record_busy(&pfdev->pfdevfreq,
				     !(job->requirements & PANFROST_JD_REQ_FS));

	job_write(pfdev, JS_HEAD_NEXT_LO(js), lower_32_bits(jc_head));
	job_write(pfdev, JS_HEAD_NEXT_HI(js), upper_32_bits(jc_head));

	panfrost_job_write_affinity(pfdev, job->requirements, js);

	{
		u32 thread_pri = 8;

		if (job->jm_ctx) {
			switch (job->jm_ctx->sched_entity[js].priority) {
			case DRM_SCHED_PRIORITY_LOW:
				thread_pri = 1;
				break;
			case DRM_SCHED_PRIORITY_HIGH:
			case DRM_SCHED_PRIORITY_KERNEL:
				thread_pri = 15;
				break;
			default:
				thread_pri = 8;
				break;
			}
		}
		cfg |= JS_CONFIG_THREAD_PRI(thread_pri) |
			panfrost_get_job_chain_flag(job);
	}

	if (panfrost_has_hw_issue(pfdev, HW_ISSUE_10649))
		cfg |= JS_CONFIG_START_MMU;

	{
		unsigned long flags;

		spin_lock_irqsave(&pfdev->js->job_lock, flags);
		if (READ_ONCE(job->jm_ctx->killed)) {
			spin_unlock_irqrestore(&pfdev->js->job_lock, flags);
			panfrost_mmu_as_put(pfdev, job->mmu);
			panfrost_devfreq_record_idle(&pfdev->pfdevfreq,
						     !(job->requirements &
						       PANFROST_JD_REQ_FS));
			panfrost_job_pm_put(pfdev, job, true);
			return -ECANCELED;
		}
		subslot = panfrost_enqueue_job(pfdev, js, job);

		if (!atomic_read(&pfdev->reset.pending)) {
			job->js_cfg_base = cfg;
			cfg |= panfrost_job_select_flush_cfg(pfdev, job);
			job_write(pfdev, JS_CONFIG_NEXT(js), cfg);
			if (cfg & JS_CONFIG_ENABLE_FLUSH_REDUCTION)
				job_write(pfdev, JS_FLUSH_ID_NEXT(js), job->flush_id);

			job->is_profiled = pfdev->profile_mode &&
					   !READ_ONCE(job->jm_ctx->killed);

			if (job->requirements & PANFROST_JD_REQ_CYCLE_COUNT ||
			    job->is_profiled)
				panfrost_cycle_counter_get(pfdev);

			if (job->is_profiled) {
				job->start_time = ktime_get();
				job->start_cycles = panfrost_cycle_counter_read(pfdev);
			}

			job->hw_submitted = true;
			job_write(pfdev, JS_COMMAND_NEXT(js), JS_COMMAND_START);
			dev_dbg(pfdev->dev,
				"JS: Submitting atom %p to js[%d][%d] with head=0x%llx AS %d",
				job, js, subslot, jc_head, cfg & 0xf);
		} else {
			job->hw_submitted = false;
			job->inv_capture_seq = 0;
		}
		spin_unlock_irqrestore(&pfdev->js->job_lock, flags);
	}
	return 0;
}

static int panfrost_acquire_object_fences(struct drm_gem_object **bos,
					  u32 bo_count,
					  struct drm_sched_job *job,
					  u32 write_bo_count)
{
	u32 i;
	int ret;

	for (i = 0; i < bo_count; i++) {
		bool write = (write_bo_count != U32_MAX) ?
			     (i < write_bo_count) :
			     (to_panfrost_bo(bos[i])->noexec || bos[i]->dma_buf);

		if (to_panfrost_bo(bos[i])->base.madv < 0)
			return -ENOMEM;

		ret = dma_resv_reserve_fences(bos[i]->resv, 1);
		if (ret)
			return ret;

		ret = drm_sched_job_add_implicit_dependencies(job, bos[i],
							      write);
		if (ret)
			return ret;
	}

	return 0;
}

static void panfrost_attach_object_fences(struct drm_gem_object **bos,
					  u32 bo_count,
					  struct dma_fence *fence,
					  u32 write_bo_count)
{
	u32 i;

	if (write_bo_count != U32_MAX) {
		for (i = write_bo_count; i < bo_count; i++)
			dma_resv_add_fence(bos[i]->resv, fence,
					   DMA_RESV_USAGE_READ);
		for (i = 0; i < write_bo_count; i++)
			dma_resv_add_fence(bos[i]->resv, fence,
					   DMA_RESV_USAGE_WRITE);
		return;
	}

	for (i = 0; i < bo_count; i++) {
		bool write = to_panfrost_bo(bos[i])->noexec || bos[i]->dma_buf;
		enum dma_resv_usage usage =
			write ? DMA_RESV_USAGE_WRITE : DMA_RESV_USAGE_READ;

		dma_resv_add_fence(bos[i]->resv, fence, usage);
	}
}

int panfrost_job_push(struct panfrost_job *job)
{
	struct panfrost_device *pfdev = job->pfdev;
	struct ww_acquire_ctx acquire_ctx;
	unsigned int nofs_flags;
	u32 i;
	int ret = 0;

	ret = drm_gem_lock_reservations(job->bos, job->bo_count,
					    &acquire_ctx);
	if (ret)
		return ret;

	nofs_flags = memalloc_nofs_save();

	for (i = 0; i < job->bo_count; i++) {
		if (job->bos[i]->dma_buf || job->bos[i]->import_attach ||
		    READ_ONCE(to_panfrost_bo(job->bos[i])->is_exported)) {
			job->has_dmabuf_bo = true;
			break;
		}
	}

	ret = panfrost_acquire_object_fences(job->bos, job->bo_count,
					     &job->base, job->write_bo_count);
	if (ret)
		goto unlock;

	panfrost_job_record_submit(pfdev, job);

	mutex_lock(&pfdev->sched_lock);
	if (job->jm_ctx->killed) {
		mutex_unlock(&pfdev->sched_lock);
		ret = -ECANCELED;
		goto unlock;
	}
	drm_sched_job_arm(&job->base);

	job->render_done_fence = dma_fence_get(&job->base.s_fence->finished);

	kref_get(&job->refcount);

	drm_sched_entity_push_job(&job->base);

	mutex_unlock(&pfdev->sched_lock);

	panfrost_attach_object_fences(job->bos, job->bo_count,
				      job->render_done_fence,
				      job->write_bo_count);

unlock:
	memalloc_nofs_restore(nofs_flags);
	drm_gem_unlock_reservations(job->bos, job->bo_count, &acquire_ctx);

	return ret;
}

static void panfrost_job_cleanup(struct kref *ref)
{
	struct panfrost_job *job = container_of(ref, struct panfrost_job,
						refcount);
	unsigned int i;

	dma_fence_put(job->done_fence);
	dma_fence_put(job->render_done_fence);

	if (job->bos) {
		for (i = 0; i < job->bo_count; i++) {
			if (job->mappings && job->mappings[i]) {
				atomic_dec(&job->mappings[i]->obj->gpu_usecount);
				panfrost_gem_mapping_put(job->mappings[i]);
			}
			drm_gem_object_put(job->bos[i]);
		}
		if (job->bos != job->inline_bos)
			kvfree(job->bos);
	}

	if (job->mappings && job->mappings != job->inline_mappings)
		kvfree(job->mappings);

	if (job->jm_ctx)
		panfrost_jm_ctx_put(job->jm_ctx);

	if (job->mmu)
		panfrost_mmu_ctx_put(job->mmu);

	kfree(job);
}

void panfrost_job_put(struct panfrost_job *job)
{
	kref_put(&job->refcount, panfrost_job_cleanup);
}

static void panfrost_job_free(struct drm_sched_job *sched_job)
{
	struct panfrost_job *job = to_panfrost_job(sched_job);

	drm_sched_job_cleanup(sched_job);

	panfrost_job_put(job);
}

static struct dma_fence *panfrost_job_run(struct drm_sched_job *sched_job)
{
	struct panfrost_job *job = to_panfrost_job(sched_job);
	struct panfrost_device *pfdev = job->pfdev;
	int slot = panfrost_job_get_slot(job);
	struct dma_fence *fence = NULL;
	int ret;

	if (READ_ONCE(job->jm_ctx->killed))
		return ERR_PTR(-ECANCELED);

	if (unlikely(job->base.s_fence->finished.error))
		return NULL;

	if (!job->jc)
		return NULL;

	fence = panfrost_fence_create(pfdev, slot);
	if (IS_ERR(fence))
		return fence;

	if (job->done_fence)
		dma_fence_put(job->done_fence);
	job->done_fence = dma_fence_get(fence);

	ret = panfrost_job_hw_submit(job, slot);
	if (ret) {
		pfdev->js->queue[slot].emit_seqno--;
		dma_fence_put(job->done_fence);
		job->done_fence = NULL;
		dma_fence_put(fence);
		return ERR_PTR(ret);
	}

	return fence;
}

void panfrost_job_enable_interrupts(struct panfrost_device *pfdev)
{
	int j;
	u32 irq_mask = 0;

	clear_bit(PANFROST_COMP_BIT_JOB, pfdev->is_suspended);

	for (j = 0; j < NUM_JOB_SLOTS; j++) {
		irq_mask |= MK_JS_MASK(j);
	}

	job_write(pfdev, JOB_INT_CLEAR, irq_mask);
	job_write(pfdev, JOB_INT_MASK, irq_mask);
}

void panfrost_job_set_irq_affinity(struct panfrost_device *pfdev)
{
	static const unsigned int cpus[] = { 6, 7, 5 };
	unsigned int i;

	if (!pfdev->js || pfdev->js->irq < 0)
		return;

	cpus_read_lock();
	for (i = 0; i < ARRAY_SIZE(cpus); i++) {
		unsigned int cpu = cpus[i];

		if (cpu < nr_cpu_ids && cpu_online(cpu) &&
		    irq_set_affinity(pfdev->js->irq, cpumask_of(cpu)) == 0)
			break;
	}
	cpus_read_unlock();
}

void panfrost_job_suspend_irq(struct panfrost_device *pfdev)
{
	set_bit(PANFROST_COMP_BIT_JOB, pfdev->is_suspended);

	job_write(pfdev, JOB_INT_MASK, 0);
	synchronize_irq(pfdev->js->irq);
}

static bool panfrost_job_handle_err(struct panfrost_device *pfdev,
				    struct panfrost_job *job,
				    unsigned int js)
{
	u32 js_status = job_read(pfdev, JS_STATUS(js));
	const char *exception_name = panfrost_exception_name(js_status);
	bool signal_fence = true;

	if (!panfrost_exception_is_fault(js_status)) {
		dev_dbg(pfdev->dev, "js event, js=%d, status=%s, head=0x%x, tail=0x%x",
			js, exception_name,
			job_read(pfdev, JS_HEAD_LO(js)),
			job_read(pfdev, JS_TAIL_LO(js)));
	} else {
		dev_err(pfdev->dev, "js fault, js=%d, status=%s, head=0x%x, tail=0x%x",
			js, exception_name,
			job_read(pfdev, JS_HEAD_LO(js)),
			job_read(pfdev, JS_TAIL_LO(js)));
	}

	if (js_status == DRM_PANFROST_EXCEPTION_STOPPED) {
		job->jc = job_read(pfdev, JS_TAIL_LO(js)) |
			  ((u64)job_read(pfdev, JS_TAIL_HI(js)) << 32);
		signal_fence = false;
	} else {
		if (js_status == DRM_PANFROST_EXCEPTION_TERMINATED) {
			dma_fence_set_error(job->done_fence, -ECANCELED);
			job->jc = 0;
		} else if (panfrost_exception_is_fault(js_status)) {
			dma_fence_set_error(job->done_fence, -EINVAL);
			job->jc = 0;
		}
		pfdev->js->need_l2_inv_gen++;
		pfdev->js->need_l2_inv = true;
		pfdev->js->clean_inv_done_upto = 0;
		pfdev->js->l2_inv_done_epoch = 0;
		atomic64_inc_return(&pfdev->js->l2_dirty_seq);
	}

	panfrost_mmu_as_put(pfdev, job->mmu);
	panfrost_devfreq_record_idle(&pfdev->pfdevfreq,
				     !(job->requirements & PANFROST_JD_REQ_FS));

	if (panfrost_exception_needs_reset(pfdev, js_status))
		panfrost_device_schedule_reset(pfdev);

	return signal_fence;
}

static void panfrost_job_handle_done(struct panfrost_device *pfdev,
				     struct panfrost_job *job)
{
	panfrost_job_complete_flush(pfdev, job);
	job->jc = 0;
	panfrost_mmu_as_put(pfdev, job->mmu);
	panfrost_devfreq_record_idle(&pfdev->pfdevfreq,
				     !(job->requirements & PANFROST_JD_REQ_FS));

	dma_fence_signal_locked(job->done_fence);
	panfrost_job_pm_put(pfdev, job, true);
}

static u32 panfrost_job_handle_done_irq(struct panfrost_device *pfdev,
					u32 status)
{
	struct panfrost_job *done[NUM_JOB_SLOTS][2] = {};
	u32 js_state, next_status;
	unsigned int i, j;

	for (j = 0; j < NUM_JOB_SLOTS; j++) {
		if (status & JOB_INT_MASK_DONE(j))
			done[j][0] = panfrost_dequeue_job(pfdev, j);
	}

	job_write(pfdev, JOB_INT_CLEAR, status);
	js_state = job_read(pfdev, JOB_INT_JS_STATE);
	next_status = job_read(pfdev, JOB_INT_RAWSTAT);

	for (j = 0; j < NUM_JOB_SLOTS; j++) {
		if (!(status & MK_JS_MASK(j)))
			continue;

		if (pfdev->jobs[j][0] && pfdev->jobs[j][0]->hw_submitted &&
		    !(js_state & MK_JS_MASK(j)) &&
		    !(next_status & MK_JS_MASK(j))) {
			if (WARN_ON(!done[j][0]))
				done[j][0] = panfrost_dequeue_job(pfdev, j);
			else
				done[j][1] = panfrost_dequeue_job(pfdev, j);
		}

		for (i = 0; i < ARRAY_SIZE(done[0]) && done[j][i]; i++) {
			if (!done[j][i]->jc)
				dma_fence_set_error(done[j][i]->done_fence, -ECANCELED);
			panfrost_job_handle_done(pfdev, done[j][i]);
		}
	}

	return next_status;
}

static void panfrost_job_handle_irq(struct panfrost_device *pfdev, u32 status)
{
	struct panfrost_job *done[NUM_JOB_SLOTS][2] = {};
	struct panfrost_job *failed[NUM_JOB_SLOTS] = {};
	struct panfrost_job *canceled[NUM_JOB_SLOTS] = {};
	bool failed_signal[NUM_JOB_SLOTS] = {};
	u32 js_state = 0, js_events = 0;
	unsigned int i, j;

	while (status) {
		u32 js_state_mask = 0;

		for (j = 0; j < NUM_JOB_SLOTS; j++) {
			if (status & MK_JS_MASK(j))
				js_state_mask |= MK_JS_MASK(j);

			if (status & JOB_INT_MASK_DONE(j)) {
				if (done[j][0])
					done[j][1] = panfrost_dequeue_job(pfdev, j);
				else
					done[j][0] = panfrost_dequeue_job(pfdev, j);
			}

			if (status & JOB_INT_MASK_ERR(j)) {
				job_write(pfdev, JS_COMMAND_NEXT(j), JS_COMMAND_NOP);
				failed[j] = panfrost_dequeue_job(pfdev, j);
			}
		}

		job_write(pfdev, JOB_INT_CLEAR, status);
		js_state &= ~js_state_mask;
		js_state |= job_read(pfdev, JOB_INT_JS_STATE) & js_state_mask;
		js_events |= status;
		status = job_read(pfdev, JOB_INT_RAWSTAT);
	}

	for (j = 0; j < NUM_JOB_SLOTS; j++) {
		if (!(js_events & MK_JS_MASK(j)))
			continue;

		if (failed[j]) {
			failed_signal[j] = panfrost_job_handle_err(pfdev, failed[j], j);
		} else if (pfdev->jobs[j][0] && pfdev->jobs[j][0]->hw_submitted &&
			   !(js_state & MK_JS_MASK(j))) {
			if (WARN_ON(!done[j][0]))
				done[j][0] = panfrost_dequeue_job(pfdev, j);
			else
				done[j][1] = panfrost_dequeue_job(pfdev, j);
		}
	}

	for (j = 0; j < NUM_JOB_SLOTS; j++) {
		if (!(js_events & MK_JS_MASK(j)))
			continue;

		if (!failed[j] || !pfdev->jobs[j][0])
			continue;

		if (pfdev->jobs[j][0]->jc == 0)
			canceled[j] = panfrost_dequeue_job(pfdev, j);
		else if (!atomic_read(&pfdev->reset.pending)) {
			u32 cfg = pfdev->jobs[j][0]->js_cfg_base |
				  panfrost_job_select_flush_cfg(pfdev,
								pfdev->jobs[j][0]);

			job_write(pfdev, JS_CONFIG_NEXT(j), cfg);
			if (cfg & JS_CONFIG_ENABLE_FLUSH_REDUCTION)
				job_write(pfdev, JS_FLUSH_ID_NEXT(j),
					  pfdev->jobs[j][0]->flush_id);
			pfdev->jobs[j][0]->hw_submitted = true;
			job_write(pfdev, JS_COMMAND_NEXT(j), JS_COMMAND_START);
		}
	}

	for (j = 0; j < NUM_JOB_SLOTS; j++) {
		if (!(js_events & MK_JS_MASK(j)))
			continue;

		for (i = 0; i < ARRAY_SIZE(done[0]) && done[j][i]; i++) {
			if (!done[j][i]->jc)
				dma_fence_set_error(done[j][i]->done_fence, -ECANCELED);
			panfrost_job_handle_done(pfdev, done[j][i]);
		}

		if (failed[j]) {
			if (failed_signal[j])
				dma_fence_signal_locked(failed[j]->done_fence);
			panfrost_job_pm_put(pfdev, failed[j], true);
		}

		if (canceled[j]) {
			dma_fence_set_error(canceled[j]->done_fence, -ECANCELED);
			panfrost_job_handle_done(pfdev, canceled[j]);
		}
	}
}

static void panfrost_job_handle_irqs(struct panfrost_device *pfdev)
{
	u32 status = job_read(pfdev, JOB_INT_RAWSTAT);
	unsigned long flags;

	while (status) {
		if (!READ_ONCE(batch_job_pm_runtime))
			pm_runtime_mark_last_busy(pfdev->dev);

		spin_lock_irqsave(&pfdev->js->job_lock, flags);
		panfrost_job_handle_irq(pfdev, status);
		spin_unlock_irqrestore(&pfdev->js->job_lock, flags);
		status = job_read(pfdev, JOB_INT_RAWSTAT);
	}
}

static u32 panfrost_active_slots(struct panfrost_device *pfdev,
				 u32 *js_state_mask, u32 js_state)
{
	u32 rawstat;

	if (!(js_state & *js_state_mask))
		return 0;

	rawstat = job_read(pfdev, JOB_INT_RAWSTAT);
	if (rawstat) {
		unsigned int i;

		for (i = 0; i < NUM_JOB_SLOTS; i++) {
			if (rawstat & MK_JS_MASK(i))
				*js_state_mask &= ~MK_JS_MASK(i);
		}
	}

	return js_state & *js_state_mask;
}

static void
panfrost_reset(struct panfrost_device *pfdev,
	       struct drm_sched_job *bad)
{
	u32 js_state, js_state_mask = 0xffffffff;
	unsigned int i, j;
	bool cookie;
	int ret, pm_ret;

	if (!atomic_read(&pfdev->reset.pending))
		return;

	pm_ret = pm_runtime_resume_and_get(pfdev->dev);
	if (pm_ret < 0) {
		dev_err(pfdev->dev, "runtime resume failed during reset: %d\n", pm_ret);
		if (!bad && panfrost_job_is_idle(pfdev)) {
			atomic_set(&pfdev->reset.pending, 0);
			return;
		}
		for (i = 0; i < NUM_JOB_SLOTS; i++)
			drm_sched_stop(&pfdev->js->queue[i].sched, bad);
		cookie = dma_fence_begin_signalling();
		if (bad)
			drm_sched_increase_karma(bad);
		{
			unsigned long flags;

			spin_lock_irqsave(&pfdev->js->job_lock, flags);
			for (i = 0; i < NUM_JOB_SLOTS; i++) {
				for (j = 0; j < ARRAY_SIZE(pfdev->jobs[0]) && pfdev->jobs[i][j]; j++) {
					if (pfdev->jobs[i][j]->requirements & PANFROST_JD_REQ_CYCLE_COUNT ||
					    pfdev->jobs[i][j]->is_profiled)
						atomic_dec(&pfdev->cycle_counter.use_count);
					panfrost_job_pm_put(pfdev, pfdev->jobs[i][j], false);
					panfrost_devfreq_record_idle(&pfdev->pfdevfreq,
								     !(pfdev->jobs[i][j]->requirements &
								       PANFROST_JD_REQ_FS));
				}
			}
			memset(pfdev->jobs, 0, sizeof(pfdev->jobs));
			spin_unlock_irqrestore(&pfdev->js->job_lock, flags);
		}
		atomic_set(&pfdev->reset.pending, 0);
		for (i = 0; i < NUM_JOB_SLOTS; i++)
			drm_sched_start(&pfdev->js->queue[i].sched, pm_ret);
		dma_fence_end_signalling(cookie);
		return;
	}

	for (i = 0; i < NUM_JOB_SLOTS; i++)
		drm_sched_stop(&pfdev->js->queue[i].sched, bad);

	cookie = dma_fence_begin_signalling();

	if (bad)
		drm_sched_increase_karma(bad);

	job_write(pfdev, JOB_INT_MASK, 0);
	synchronize_irq(pfdev->js->irq);

	for (i = 0; i < NUM_JOB_SLOTS; i++) {

		job_write(pfdev, JS_COMMAND_NEXT(i), JS_COMMAND_NOP);
		job_write(pfdev, JS_COMMAND(i), JS_COMMAND_SOFT_STOP);
	}

	ret = readl_poll_timeout(pfdev->iomem + JOB_INT_JS_STATE, js_state,
				 !panfrost_active_slots(pfdev, &js_state_mask, js_state),
				 10, 10000);

	if (ret)
		dev_err(pfdev->dev, "Soft-stop failed\n");

	panfrost_job_handle_irqs(pfdev);

	{
		unsigned long flags;

		spin_lock_irqsave(&pfdev->js->job_lock, flags);
		for (i = 0; i < NUM_JOB_SLOTS; i++) {
			for (j = 0; j < ARRAY_SIZE(pfdev->jobs[0]) && pfdev->jobs[i][j]; j++) {
				if (pfdev->jobs[i][j]->requirements & PANFROST_JD_REQ_CYCLE_COUNT ||
				    pfdev->jobs[i][j]->is_profiled)
					panfrost_cycle_counter_put(pfdev->jobs[i][j]->pfdev);
				panfrost_job_pm_put(pfdev, pfdev->jobs[i][j], false);
				panfrost_devfreq_record_idle(&pfdev->pfdevfreq,
							     !(pfdev->jobs[i][j]->requirements &
							       PANFROST_JD_REQ_FS));
			}
		}
		memset(pfdev->jobs, 0, sizeof(pfdev->jobs));
		spin_unlock_irqrestore(&pfdev->js->job_lock, flags);
	}

	panfrost_gpu_clean_l2(pfdev, true);
	panfrost_device_reset(pfdev);

	job_write(pfdev, JOB_INT_MASK, 0);

	atomic_set(&pfdev->reset.pending, 0);

	dma_fence_end_signalling(cookie);
	for (i = 0; i < NUM_JOB_SLOTS; i++)
		drm_sched_resubmit_jobs(&pfdev->js->queue[i].sched);
	cookie = dma_fence_begin_signalling();

	for (i = 0; i < NUM_JOB_SLOTS; i++)
		drm_sched_start(&pfdev->js->queue[i].sched, 0);

	job_write(pfdev, JOB_INT_MASK,
		  GENMASK(16 + NUM_JOB_SLOTS - 1, 16) |
		  GENMASK(NUM_JOB_SLOTS - 1, 0));

	dma_fence_end_signalling(cookie);

	pm_runtime_mark_last_busy(pfdev->dev);
	pm_runtime_put_autosuspend(pfdev->dev);
}

static enum drm_gpu_sched_stat panfrost_job_timedout(struct drm_sched_job
						     *sched_job)
{
	struct panfrost_job *job = to_panfrost_job(sched_job);
	struct panfrost_device *pfdev = job->pfdev;
	int js = panfrost_job_get_slot(job);

	if (dma_fence_is_signaled(job->done_fence))
		return DRM_GPU_SCHED_STAT_NO_HANG;

	synchronize_irq(pfdev->js->irq);

	if (dma_fence_is_signaled(job->done_fence)) {
		dev_warn(pfdev->dev, "unexpectedly high interrupt latency\n");
		return DRM_GPU_SCHED_STAT_NO_HANG;
	}

	dev_err(pfdev->dev, "gpu sched timeout, js=%d, config=0x%x, status=0x%x, head=0x%x, tail=0x%x, sched_job=%p",
		js,
		job_read(pfdev, JS_CONFIG(js)),
		job_read(pfdev, JS_STATUS(js)),
		job_read(pfdev, JS_HEAD_LO(js)),
		job_read(pfdev, JS_TAIL_LO(js)),
		sched_job);

	panfrost_core_dump(job);

	atomic_set(&pfdev->reset.pending, 1);
	panfrost_reset(pfdev, sched_job);

	return DRM_GPU_SCHED_STAT_RESET;
}

static void panfrost_reset_work(struct work_struct *work)
{
	struct panfrost_device *pfdev;

	pfdev = container_of(work, struct panfrost_device, reset.work);
	panfrost_reset(pfdev, NULL);
}

static const struct drm_sched_backend_ops panfrost_sched_ops = {
	.run_job = panfrost_job_run,
	.timedout_job = panfrost_job_timedout,
	.free_job = panfrost_job_free
};

static irqreturn_t panfrost_job_irq_handler_thread(int irq, void *data)
{
	struct panfrost_device *pfdev = data;

	panfrost_job_handle_irqs(pfdev);

	if (!test_bit(PANFROST_COMP_BIT_JOB, pfdev->is_suspended))
		job_write(pfdev, JOB_INT_MASK,
			  GENMASK(16 + NUM_JOB_SLOTS - 1, 16) |
			  GENMASK(NUM_JOB_SLOTS - 1, 0));

	return IRQ_HANDLED;
}

static irqreturn_t panfrost_job_irq_handler(int irq, void *data)
{
	struct panfrost_device *pfdev = data;
	u32 status;

	if (test_bit(PANFROST_COMP_BIT_JOB, pfdev->is_suspended))
		return IRQ_NONE;

	status = job_read(pfdev, JOB_INT_STAT);
	if (!status)
		return IRQ_NONE;

	if (!(status & GENMASK(16 + NUM_JOB_SLOTS - 1, 16))) {
		unsigned long flags;
		bool need_thread = false;

		if (!READ_ONCE(batch_job_pm_runtime))
			pm_runtime_mark_last_busy(pfdev->dev);
		spin_lock_irqsave(&pfdev->js->job_lock, flags);
		while (status) {
			if (status & GENMASK(16 + NUM_JOB_SLOTS - 1, 16)) {
				job_write(pfdev, JOB_INT_MASK, 0);
				need_thread = true;
				break;
			}
			status = panfrost_job_handle_done_irq(pfdev, status);
		}
		spin_unlock_irqrestore(&pfdev->js->job_lock, flags);
		return need_thread ? IRQ_WAKE_THREAD : IRQ_HANDLED;
	}

	job_write(pfdev, JOB_INT_MASK, 0);
	return IRQ_WAKE_THREAD;
}

int panfrost_job_init(struct panfrost_device *pfdev)
{
	struct drm_sched_init_args args = {
		.ops = &panfrost_sched_ops,
		.num_rqs = DRM_SCHED_PRIORITY_COUNT,
		.credit_limit = 2,
		.timeout = msecs_to_jiffies(JOB_TIMEOUT_MS),
		.name = "pan_js",
		.dev = pfdev->dev,
	};
	struct panfrost_job_slot *js;
	struct workqueue_attrs *attrs;
	int ret, j;

	if (!panfrost_has_hw_feature(pfdev, HW_FEATURE_JOBCHAIN_DISAMBIGUATION))
		args.credit_limit = 1;

	pfdev->js = js = devm_kzalloc(pfdev->dev, sizeof(*js), GFP_KERNEL);
	if (!js)
		return -ENOMEM;

	INIT_WORK(&pfdev->reset.work, panfrost_reset_work);
	spin_lock_init(&js->job_lock);
	atomic_set(&js->pm_active_jobs, 0);
	atomic64_set(&js->submit_seq, 0);
	atomic64_set(&js->cpu_write_epoch, 0);
	atomic64_set(&js->l2_dirty_seq, 0);
	atomic64_set(&js->l2_clean_seq, 0);
	js->need_l2_inv = true;

	js->irq = platform_get_irq_byname(to_platform_device(pfdev->dev), "job");
	if (js->irq < 0)
		return js->irq;

	ret = devm_request_threaded_irq(pfdev->dev, js->irq,
					panfrost_job_irq_handler,
					panfrost_job_irq_handler_thread,
					IRQF_SHARED, KBUILD_MODNAME "-job",
					pfdev);
	if (ret) {
		dev_err(pfdev->dev, "failed to request job irq");
		return ret;
	}

	panfrost_job_set_irq_affinity(pfdev);

	pfdev->reset.wq = alloc_ordered_workqueue("panfrost-reset", 0);
	if (!pfdev->reset.wq)
		return -ENOMEM;
	args.timeout_wq = pfdev->reset.wq;

	js->submit_wq = alloc_workqueue("panfrost-submit",
					WQ_MEM_RECLAIM | WQ_HIGHPRI | WQ_UNBOUND,
					0);
	if (!js->submit_wq) {
		destroy_workqueue(pfdev->reset.wq);
		return -ENOMEM;
	}

	attrs = alloc_workqueue_attrs();
	if (attrs && (cpu_possible(6) || cpu_possible(7))) {
		cpumask_clear(attrs->cpumask);
		if (cpu_possible(6))
			cpumask_set_cpu(6, attrs->cpumask);
		if (cpu_possible(7))
			cpumask_set_cpu(7, attrs->cpumask);
		attrs->nice = MIN_NICE;
		ret = apply_workqueue_attrs(js->submit_wq, attrs);
		if (ret)
			dev_warn(pfdev->dev,
				 "failed to apply panfrost-submit wq attrs: %d\n",
				 ret);
	}
	free_workqueue_attrs(attrs);

	args.submit_wq = js->submit_wq;

	for (j = 0; j < NUM_JOB_SLOTS; j++) {
		unsigned int timeout_ms = j == 0 ?
			clamp_t(unsigned int, job_timeout_ms, 500U, 60000U) :
			clamp_t(unsigned int, compute_job_timeout_ms, 500U, 60000U);

		js->queue[j].fence_context = dma_fence_context_alloc(1);
		args.timeout = msecs_to_jiffies(timeout_ms);

		ret = drm_sched_init(&js->queue[j].sched, &args);
		if (ret) {
			dev_err(pfdev->dev, "Failed to create scheduler: %d.", ret);
			goto err_sched;
		}
	}

	panfrost_job_enable_interrupts(pfdev);

	return 0;

err_sched:
	for (j--; j >= 0; j--)
		drm_sched_fini(&js->queue[j].sched);

	destroy_workqueue(js->submit_wq);
	destroy_workqueue(pfdev->reset.wq);
	return ret;
}

void panfrost_job_fini(struct panfrost_device *pfdev)
{
	struct panfrost_job_slot *js = pfdev->js;
	int j;

	job_write(pfdev, JOB_INT_MASK, 0);

	for (j = 0; j < NUM_JOB_SLOTS; j++) {
		drm_sched_fini(&js->queue[j].sched);
	}

	destroy_workqueue(js->submit_wq);
	cancel_work_sync(&pfdev->reset.work);
	destroy_workqueue(pfdev->reset.wq);
}

#define MAX_JM_CTX_PER_FILE 64

static void panfrost_job_hard_stop_locked(struct panfrost_device *pfdev,
					  struct panfrost_job *job,
					  int slot, int subslot)
{
	u32 cmd;

	if (subslot == 1) {
		job_write(pfdev, JS_COMMAND_NEXT(slot), JS_COMMAND_NOP);
		job->jc = 0;
	}

	if (panfrost_has_hw_feature(pfdev, HW_FEATURE_JOBCHAIN_DISAMBIGUATION)) {
		cmd = panfrost_get_job_chain_flag(job) ?
		      JS_COMMAND_HARD_STOP_1 :
		      JS_COMMAND_HARD_STOP_0;
	} else {
		cmd = JS_COMMAND_HARD_STOP;
	}

	job_write(pfdev, JS_COMMAND(slot), cmd);
	job->engine_usage = NULL;
}

static void panfrost_jm_ctx_kill(struct panfrost_jm_ctx *jm_ctx)
{
	struct panfrost_device *pfdev = jm_ctx->pfdev;
	int i, j;

	mutex_lock(&pfdev->sched_lock);
	if (jm_ctx->killed) {
		mutex_unlock(&pfdev->sched_lock);
		return;
	}
	WRITE_ONCE(jm_ctx->killed, true);
	mutex_unlock(&pfdev->sched_lock);

	for (i = 0; i < NUM_JOB_SLOTS; i++)
		drm_sched_entity_fini(&jm_ctx->sched_entity[i]);

	{
		unsigned long flags;

		spin_lock_irqsave(&pfdev->js->job_lock, flags);
		for (i = 0; i < NUM_JOB_SLOTS; i++) {
			for (j = ARRAY_SIZE(pfdev->jobs[0]) - 1; j >= 0; j--) {
				struct panfrost_job *job = pfdev->jobs[i][j];

				if (job && job->jm_ctx == jm_ctx)
					panfrost_job_hard_stop_locked(pfdev, job, i, j);
			}
		}
		spin_unlock_irqrestore(&pfdev->js->job_lock, flags);
	}
}

static void panfrost_jm_ctx_release(struct kref *kref)
{
	struct panfrost_jm_ctx *jm_ctx =
		container_of(kref, struct panfrost_jm_ctx, refcount);

	WARN_ON(!jm_ctx->killed);
	kfree(jm_ctx);
}

struct panfrost_jm_ctx *panfrost_jm_ctx_get(struct panfrost_jm_ctx *jm_ctx)
{
	if (jm_ctx && !kref_get_unless_zero(&jm_ctx->refcount))
		return NULL;

	return jm_ctx;
}

void panfrost_jm_ctx_put(struct panfrost_jm_ctx *jm_ctx)
{
	if (jm_ctx)
		kref_put(&jm_ctx->refcount, panfrost_jm_ctx_release);
}

static struct panfrost_jm_ctx *
panfrost_jm_ctx_alloc(struct panfrost_device *pfdev,
		      enum drm_sched_priority prio)
{
	struct panfrost_job_slot *js = pfdev->js;
	struct panfrost_jm_ctx *jm_ctx;
	struct drm_gpu_scheduler *sched;
	int ret, i;

	jm_ctx = kzalloc(sizeof(*jm_ctx), GFP_KERNEL);
	if (!jm_ctx)
		return ERR_PTR(-ENOMEM);

	kref_init(&jm_ctx->refcount);
	jm_ctx->pfdev = pfdev;
	jm_ctx->killed = false;

	for (i = 0; i < NUM_JOB_SLOTS; i++) {
		sched = &js->queue[i].sched;
		ret = drm_sched_entity_init(&jm_ctx->sched_entity[i],
					    prio, &sched, 1, NULL);
		if (WARN_ON(ret)) {
			while (--i >= 0)
				drm_sched_entity_destroy(&jm_ctx->sched_entity[i]);
			kfree(jm_ctx);
			return ERR_PTR(ret);
		}
	}

	return jm_ctx;
}

static void panfrost_jm_ctx_kill_and_put(struct panfrost_jm_ctx *jm_ctx)
{
	panfrost_jm_ctx_kill(jm_ctx);
	panfrost_jm_ctx_put(jm_ctx);
}

int panfrost_jm_ctx_create(struct drm_file *file,
			   struct drm_panfrost_jm_ctx_create *args)
{
	struct panfrost_file_priv *priv = file->driver_priv;
	struct panfrost_jm_ctx *jm_ctx;
	enum drm_sched_priority prio;
	int ret;

	switch (args->priority) {
	case PANFROST_JM_CTX_PRIORITY_LOW:
		prio = DRM_SCHED_PRIORITY_LOW;
		break;
	case PANFROST_JM_CTX_PRIORITY_MEDIUM:
		prio = DRM_SCHED_PRIORITY_NORMAL;
		break;
	case PANFROST_JM_CTX_PRIORITY_HIGH:
		if (!panfrost_high_prio_allowed(file))
			return -EACCES;
		prio = DRM_SCHED_PRIORITY_HIGH;
		break;
	default:
		return -EINVAL;
	}

	jm_ctx = panfrost_jm_ctx_alloc(priv->pfdev, prio);
	if (IS_ERR(jm_ctx))
		return PTR_ERR(jm_ctx);

	ret = xa_alloc(&priv->jm_ctxs, &args->handle, jm_ctx,
		       XA_LIMIT(1, MAX_JM_CTX_PER_FILE), GFP_KERNEL);
	if (ret) {
		panfrost_jm_ctx_kill_and_put(jm_ctx);
		return ret;
	}

	return 0;
}

int panfrost_jm_ctx_destroy(struct drm_file *file, u32 handle)
{
	struct panfrost_file_priv *priv = file->driver_priv;
	struct panfrost_jm_ctx *jm_ctx;

	if (!handle)
		return -EINVAL;

	jm_ctx = xa_erase(&priv->jm_ctxs, handle);
	if (!jm_ctx)
		return -EINVAL;

	panfrost_jm_ctx_kill_and_put(jm_ctx);
	return 0;
}

struct panfrost_jm_ctx *panfrost_jm_ctx_from_handle(struct drm_file *file,
						    u32 handle)
{
	struct panfrost_file_priv *priv = file->driver_priv;
	struct panfrost_jm_ctx *jm_ctx;

	if (!handle) {
		kref_get(&priv->default_jm_ctx->refcount);
		return priv->default_jm_ctx;
	}

	xa_lock(&priv->jm_ctxs);
	jm_ctx = xa_load(&priv->jm_ctxs, handle);
	if (jm_ctx && !kref_get_unless_zero(&jm_ctx->refcount))
		jm_ctx = NULL;
	xa_unlock(&priv->jm_ctxs);

	return jm_ctx;
}

int panfrost_job_open(struct panfrost_file_priv *panfrost_priv)
{
	struct panfrost_jm_ctx *jm_ctx;

	xa_init_flags(&panfrost_priv->jm_ctxs, XA_FLAGS_ALLOC1);

	jm_ctx = panfrost_jm_ctx_alloc(panfrost_priv->pfdev,
				       DRM_SCHED_PRIORITY_NORMAL);
	if (IS_ERR(jm_ctx)) {
		xa_destroy(&panfrost_priv->jm_ctxs);
		return PTR_ERR(jm_ctx);
	}

	panfrost_priv->default_jm_ctx = jm_ctx;
	return 0;
}

void panfrost_job_close(struct panfrost_file_priv *panfrost_priv)
{
	struct panfrost_device *pfdev = panfrost_priv->pfdev;
	struct panfrost_jm_ctx *jm_ctx;
	unsigned long idx;
	int i, j;

	xa_for_each(&panfrost_priv->jm_ctxs, idx, jm_ctx) {
		xa_erase(&panfrost_priv->jm_ctxs, idx);
		panfrost_jm_ctx_kill_and_put(jm_ctx);
	}
	xa_destroy(&panfrost_priv->jm_ctxs);

	if (panfrost_priv->default_jm_ctx) {
		panfrost_jm_ctx_kill_and_put(panfrost_priv->default_jm_ctx);
		panfrost_priv->default_jm_ctx = NULL;
	}

	{
		unsigned long flags;

		spin_lock_irqsave(&pfdev->js->job_lock, flags);
		for (i = 0; i < NUM_JOB_SLOTS; i++) {
			for (j = ARRAY_SIZE(pfdev->jobs[0]) - 1; j >= 0; j--) {
				struct panfrost_job *job = pfdev->jobs[i][j];

				if (!job || (job->mmu != panfrost_priv->mmu &&
					     job->engine_usage != &panfrost_priv->engine_usage))
					continue;

				panfrost_job_hard_stop_locked(pfdev, job, i, j);
			}
		}
		spin_unlock_irqrestore(&pfdev->js->job_lock, flags);
	}
}

int panfrost_job_is_idle(struct panfrost_device *pfdev)
{
	struct panfrost_job_slot *js = pfdev->js;
	int i;

	for (i = 0; i < NUM_JOB_SLOTS; i++) {

		if (atomic_read(&js->queue[i].sched.credit_count))
			return false;
	}

	return true;
}
