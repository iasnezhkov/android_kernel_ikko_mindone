/* SPDX-License-Identifier: GPL-2.0 */
/*
 * Copyright 2019 Collabora ltd.
 */

#ifndef __PANFROST_JOB_H__
#define __PANFROST_JOB_H__

#include <uapi/drm/panfrost_drm.h>
#include <drm/gpu_scheduler.h>
#include "panfrost_uapi_ext.h"

struct drm_file;
struct panfrost_device;
struct panfrost_gem_object;
struct panfrost_file_priv;
struct panfrost_jm_ctx;

#define PANFROST_JOB_INLINE_BOS 32

struct panfrost_job {
	struct drm_sched_job base;

	struct kref refcount;

	struct panfrost_device *pfdev;
	struct panfrost_mmu *mmu;
	struct panfrost_jm_ctx *jm_ctx;

	struct dma_fence *done_fence;

	__u64 jc;
	__u32 requirements;
	__u32 flush_id;
	u32 js_cfg_base;
	u64 submit_seq;
	u64 cpu_write_epoch;
	u64 inv_capture_seq;
	u64 inv_epoch_capture;
	u64 inv_gen;
	u64 l2_clean_capture_seq;
	bool has_ext_dep;
	bool has_dmabuf_bo;
	bool did_clean_inv;
	bool did_end_clean;
	bool hw_submitted;
	bool pm_batched;

	struct panfrost_gem_mapping **mappings;
	struct drm_gem_object **bos;
	u32 bo_count;
	u32 write_bo_count;
	struct panfrost_gem_mapping *inline_mappings[PANFROST_JOB_INLINE_BOS];
	struct drm_gem_object *inline_bos[PANFROST_JOB_INLINE_BOS];

	struct dma_fence *render_done_fence;

	struct panfrost_engine_usage *engine_usage;
	bool is_profiled;
	ktime_t start_time;
	u64 start_cycles;
};

int panfrost_job_init(struct panfrost_device *pfdev);
void panfrost_job_fini(struct panfrost_device *pfdev);
int panfrost_job_open(struct panfrost_file_priv *panfrost_priv);
void panfrost_job_close(struct panfrost_file_priv *panfrost_priv);
int panfrost_jm_ctx_create(struct drm_file *file,
			   struct drm_panfrost_jm_ctx_create *args);
int panfrost_jm_ctx_destroy(struct drm_file *file, u32 handle);
struct panfrost_jm_ctx *panfrost_jm_ctx_from_handle(struct drm_file *file,
						    u32 handle);
struct panfrost_jm_ctx *panfrost_jm_ctx_get(struct panfrost_jm_ctx *jm_ctx);
void panfrost_jm_ctx_put(struct panfrost_jm_ctx *jm_ctx);
int panfrost_job_get_slot(struct panfrost_job *job);
int panfrost_job_push(struct panfrost_job *job);
void panfrost_job_put(struct panfrost_job *job);
void panfrost_job_enable_interrupts(struct panfrost_device *pfdev);
void panfrost_job_set_irq_affinity(struct panfrost_device *pfdev);
void panfrost_job_force_l2_inv(struct panfrost_device *pfdev);
void panfrost_job_bump_cpu_write_epoch(struct panfrost_device *pfdev);
bool panfrost_job_l2_needs_clean(struct panfrost_device *pfdev, u64 *target_seq);
void panfrost_job_mark_l2_clean(struct panfrost_device *pfdev, u64 clean_seq);
void panfrost_job_suspend_irq(struct panfrost_device *pfdev);
int panfrost_job_is_idle(struct panfrost_device *pfdev);

#endif
