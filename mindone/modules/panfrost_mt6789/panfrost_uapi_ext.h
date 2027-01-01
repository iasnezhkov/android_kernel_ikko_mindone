/* SPDX-License-Identifier: GPL-2.0 */
/*
 * Copyright 2026 Collabora Ltd.
 */

#ifndef __PANFROST_UAPI_EXT_H__
#define __PANFROST_UAPI_EXT_H__

#include <linux/build_bug.h>
#include <drm/panfrost_drm.h>

#ifndef PANFROST_BO_WB_MMAP
#define PANFROST_BO_WB_MMAP			4
#endif

#ifndef PANFROST_BO_GPU_UNCACHED
#define PANFROST_BO_GPU_UNCACHED		8
#endif

#ifndef DRM_PANFROST_JM_CTX_CREATE
#define DRM_PANFROST_JM_CTX_CREATE		0x0a
#define DRM_PANFROST_JM_CTX_DESTROY		0x0b

enum drm_panfrost_jm_ctx_priority {
	PANFROST_JM_CTX_PRIORITY_LOW = 0,
	PANFROST_JM_CTX_PRIORITY_MEDIUM = 1,
	PANFROST_JM_CTX_PRIORITY_HIGH = 2,
};

struct drm_panfrost_jm_ctx_create {
	__u32 handle;
	__u32 priority;
};

struct drm_panfrost_jm_ctx_destroy {
	__u32 handle;
	__u32 pad;
};
#endif

#ifndef DRM_PANFROST_SYNC_BO
#define DRM_PANFROST_SYNC_BO			0x0c
#define DRM_PANFROST_QUERY_BO_INFO		0x0d

enum drm_panfrost_gpu_coherency {
	DRM_PANFROST_GPU_COHERENCY_ACE_LITE = 0,
	DRM_PANFROST_GPU_COHERENCY_ACE = 1,
	DRM_PANFROST_GPU_COHERENCY_NONE = 31,
};
#endif

#define DRM_PANFROST_PARAM_ALLOWED_JM_CTX_PRIORITIES_EXT \
	(DRM_PANFROST_PARAM_SYSTEM_TIMESTAMP_FREQUENCY + 1)
#define DRM_PANFROST_PARAM_SELECTED_COHERENCY_EXT \
	(DRM_PANFROST_PARAM_SYSTEM_TIMESTAMP_FREQUENCY + 2)
#define DRM_PANFROST_PARAM_SUBMIT_CAPS_EXT \
	(DRM_PANFROST_PARAM_SYSTEM_TIMESTAMP_FREQUENCY + 3)

#define PANFROST_SUBMIT_CAP_RW_SPLIT		(1ULL << 0)
#define PANFROST_SUBMIT_CAP_L2_HINT		(1ULL << 1)
#define PANFROST_SUBMIT_CAP_GPU_UNCACHED	(1ULL << 2)
#define PANFROST_SUBMIT_CAP_L2_CLEAN_OP		(1ULL << 3)
#define PANFROST_SUBMIT_CAP_L2_RANGE_INV	(1ULL << 4)

#ifndef PANFROST_JD_REQ_RW_SPLIT
#define PANFROST_JD_REQ_RW_SPLIT		(1 << 2)
#endif

#ifndef PANFROST_JD_REQ_END_NO_FLUSH
#define PANFROST_JD_REQ_END_NO_FLUSH		(1 << 3)
#endif

#ifndef PANFROST_JD_REQ_START_NO_INV
#define PANFROST_JD_REQ_START_NO_INV		(1 << 4)
#endif

static_assert(PANFROST_JD_REQ_RW_SPLIT == (1 << 2));
static_assert(PANFROST_JD_REQ_END_NO_FLUSH == (1 << 3));
static_assert(PANFROST_JD_REQ_START_NO_INV == (1 << 4));
static_assert(PANFROST_SUBMIT_CAP_RW_SPLIT == (1ULL << 0));
static_assert(PANFROST_SUBMIT_CAP_L2_HINT == (1ULL << 1));
static_assert(PANFROST_SUBMIT_CAP_GPU_UNCACHED == (1ULL << 2));
static_assert(PANFROST_SUBMIT_CAP_L2_CLEAN_OP == (1ULL << 3));
static_assert(PANFROST_SUBMIT_CAP_L2_RANGE_INV == (1ULL << 4));
static_assert(PANFROST_BO_GPU_UNCACHED == (1 << 3));

#ifndef PANFROST_BO_SYNC_CPU_CACHE_FLUSH
#define PANFROST_BO_SYNC_CPU_CACHE_FLUSH			0
#define PANFROST_BO_SYNC_CPU_CACHE_FLUSH_AND_INVALIDATE		1

struct drm_panfrost_bo_sync_op {
	__u32 handle;
	__u32 type;
	__u32 offset;
	__u32 size;
};

struct drm_panfrost_sync_bo {
	__u64 ops;
	__u32 op_count;
	__u32 pad;
};
#endif

#ifndef PANFROST_BO_SYNC_GPU_L2_CLEAN
#define PANFROST_BO_SYNC_GPU_L2_CLEAN				2
#endif
static_assert(PANFROST_BO_SYNC_GPU_L2_CLEAN == 2);

#ifndef PANFROST_BO_SYNC_GPU_L2_RANGE_INV
#define PANFROST_BO_SYNC_GPU_L2_RANGE_INV			3
#endif
static_assert(PANFROST_BO_SYNC_GPU_L2_RANGE_INV == 3);

#ifndef PANFROST_SYNC_BO_OUT_GPU_RANGE_FLUSHED
#define PANFROST_SYNC_BO_OUT_GPU_RANGE_FLUSHED			(1U << 0)
#endif
static_assert(PANFROST_SYNC_BO_OUT_GPU_RANGE_FLUSHED == (1U << 0));

#ifndef DRM_PANFROST_BO_IS_IMPORTED
#define DRM_PANFROST_BO_IS_IMPORTED		(1 << 0)

struct drm_panfrost_query_bo_info {
	__u32 handle;
	__u32 extra_flags;
	__u32 create_flags;
	__u32 pad;
};
#endif

struct drm_panfrost_submit_v15 {
	__u64 jc;
	__u64 in_syncs;
	__u32 in_sync_count;
	__u32 out_sync;
	__u64 bo_handles;
	__u32 bo_handle_count;
	__u32 requirements;
	__u32 jm_ctx_handle;
	__u32 pad;
};

#define DRM_IOCTL_PANFROST_SUBMIT_V15 \
	DRM_IOW(DRM_COMMAND_BASE + DRM_PANFROST_SUBMIT, struct drm_panfrost_submit_v15)

#ifndef DRM_IOCTL_PANFROST_JM_CTX_CREATE
#define DRM_IOCTL_PANFROST_JM_CTX_CREATE \
	DRM_IOWR(DRM_COMMAND_BASE + DRM_PANFROST_JM_CTX_CREATE, struct drm_panfrost_jm_ctx_create)
#define DRM_IOCTL_PANFROST_JM_CTX_DESTROY \
	DRM_IOWR(DRM_COMMAND_BASE + DRM_PANFROST_JM_CTX_DESTROY, struct drm_panfrost_jm_ctx_destroy)
#endif

#ifndef DRM_IOCTL_PANFROST_SYNC_BO
#define DRM_IOCTL_PANFROST_SYNC_BO \
	DRM_IOWR(DRM_COMMAND_BASE + DRM_PANFROST_SYNC_BO, struct drm_panfrost_sync_bo)
#define DRM_IOCTL_PANFROST_QUERY_BO_INFO \
	DRM_IOWR(DRM_COMMAND_BASE + DRM_PANFROST_QUERY_BO_INFO, struct drm_panfrost_query_bo_info)
#endif

#endif
