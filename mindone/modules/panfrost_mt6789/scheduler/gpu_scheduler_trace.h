/* SPDX-License-Identifier: MIT */
/*
 * Copyright 2017 Advanced Micro Devices, Inc.
 * Copyright 2026 The LineageOS Project
 */

#ifndef _GPU_SCHED_TRACE_H_
#define _GPU_SCHED_TRACE_H_

#include <linux/types.h>

struct dma_fence;
struct drm_sched_job;
struct drm_sched_entity;
struct drm_sched_fence;

static inline void trace_drm_sched_job_queue(struct drm_sched_job *sched_job,
					     struct drm_sched_entity *entity)
{
}

static inline void trace_drm_sched_job_run(struct drm_sched_job *sched_job,
					   struct drm_sched_entity *entity)
{
}

static inline void trace_drm_sched_job_done(struct drm_sched_fence *fence)
{
}

static inline bool trace_drm_sched_job_add_dep_enabled(void)
{
	return false;
}

static inline void trace_drm_sched_job_add_dep(struct drm_sched_job *sched_job,
					       struct dma_fence *fence)
{
}

static inline bool trace_drm_sched_job_unschedulable_enabled(void)
{
	return false;
}

static inline void
trace_drm_sched_job_unschedulable(struct drm_sched_job *sched_job,
				  struct dma_fence *fence)
{
}

#endif
