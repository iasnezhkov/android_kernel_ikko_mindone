/* SPDX-License-Identifier: GPL-2.0 */
/* SPDX-FileCopyrightText: 2026 The LineageOS Project */
#include <assert.h>
#include <errno.h>
#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>
#include <stdio.h>
#include <string.h>

typedef uint32_t u32;
typedef int32_t s32;
typedef uint64_t u64;
typedef int64_t s64;

#define BIT(nr) (1UL << (nr))
#define BIT_ULL(nr) (1ULL << (nr))
#define READ_ONCE(x) (x)
#define NUM_JOB_SLOTS 3
#define MAX_DEPS 8

typedef struct { s64 v; } atomic64_t;
static inline void atomic64_inc(atomic64_t *a) { ++a->v; }
static inline s64 atomic64_inc_return(atomic64_t *a) { return ++a->v; }
static inline s64 atomic64_read(const atomic64_t *a) { return a->v; }
static inline s64 atomic64_read_acquire(const atomic64_t *a) { return a->v; }
static inline void atomic64_set_release(atomic64_t *a, s64 v) { a->v = v; }

typedef struct { int locked; } spinlock_t;
#define spin_lock_irqsave(l, f) do { (void)(f); assert(!(l)->locked); (l)->locked = 1; } while (0)
#define spin_unlock_irqrestore(l, f) do { (void)(f); assert((l)->locked); (l)->locked = 0; } while (0)

struct drm_device { int id; };
struct dma_fence_ops { int dummy; };
struct dma_fence {
	const struct dma_fence_ops *ops;
	int error;
	bool signaled;
};

struct panfrost_fence {
	struct dma_fence base;
	struct drm_device *dev;
};

static inline struct panfrost_fence *to_panfrost_fence(struct dma_fence *fence)
{
	return (struct panfrost_fence *)fence;
}

static const struct dma_fence_ops panfrost_fence_ops = { 1 };
static const struct dma_fence_ops sched_fence_ops = { 2 };
static const struct dma_fence_ops external_fence_ops = { 3 };

struct drm_gpu_scheduler { int id; };
struct drm_sched_fence {
	struct dma_fence finished;
	struct drm_gpu_scheduler *sched;
};

static bool dma_fence_is_signaled(struct dma_fence *f) { return f->signaled; }

static struct drm_sched_fence *to_drm_sched_fence(struct dma_fence *f)
{
	if (f->ops == &sched_fence_ops)
		return (struct drm_sched_fence *)((char *)f -
			offsetof(struct drm_sched_fence, finished));
	return NULL;
}

struct xarray {
	struct dma_fence *entries[MAX_DEPS];
	unsigned long count;
};

#define xa_for_each(xa, idx, entry) \
	for ((idx) = 0; (idx) < (xa)->count && (((entry) = (xa)->entries[(idx)]), 1); (idx)++)

struct drm_sched_job {
	struct xarray dependencies;
};

struct panfrost_queue_state {
	struct drm_gpu_scheduler sched;
};

struct panfrost_job_slot {
	struct panfrost_queue_state queue[NUM_JOB_SLOTS];
	spinlock_t job_lock;
	atomic64_t submit_seq;
	atomic64_t cpu_write_epoch;
	atomic64_t l2_dirty_seq;
	atomic64_t l2_clean_seq;
	u64 clean_inv_done_upto;
	u64 l2_inv_done_epoch;
	u64 need_l2_inv_gen;
	bool need_l2_inv;
};

struct panfrost_features {
	u64 hw_features_mask;
};

struct panfrost_device {
	struct drm_device *ddev;
	struct panfrost_features features;
	struct panfrost_job_slot *js;
	bool l2_retention;
	atomic64_t l2_clean_count;
	atomic64_t l2_start_no_inv_count;
	atomic64_t l2_end_no_flush_count;
};

struct panfrost_job {
	struct drm_sched_job base;
	struct panfrost_device *pfdev;
	struct dma_fence *done_fence;
	u32 requirements;
	u64 jc;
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
};

enum panfrost_hw_feature {
	HW_FEATURE_FLUSH_REDUCTION,
	HW_FEATURE_CLEAN_ONLY_SAFE,
	HW_FEATURE_FLUSH_INV_SHADER_OTHER,
};

static inline bool panfrost_has_hw_feature(struct panfrost_device *pfdev,
					   enum panfrost_hw_feature feat)
{
	return !!(pfdev->features.hw_features_mask & BIT_ULL(feat));
}
