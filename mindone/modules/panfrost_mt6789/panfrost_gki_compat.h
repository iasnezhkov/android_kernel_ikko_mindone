/* SPDX-License-Identifier: GPL-2.0 */
/*
 * Copyright 2026 The LineageOS Project
 */

#ifndef __PANFROST_GKI_COMPAT_H__
#define __PANFROST_GKI_COMPAT_H__

#include <linux/types.h>

struct drm_file;
struct drm_gem_object;
struct drm_gem_shmem_object;

int panfrost_compat_gem_objects_lookup(struct drm_file *filp,
				       void __user *bo_handles, int count,
				       struct drm_gem_object ***objs_out);
int panfrost_compat_gem_objects_lookup_into(struct drm_file *filp,
					    void __user *bo_handles, int count,
					    struct drm_gem_object **objs);
signed long panfrost_compat_timeout_abs_to_jiffies(int64_t timeout_nsec);
int panfrost_compat_gem_shmem_madvise_locked(struct drm_gem_shmem_object *shmem,
					     int madv);
void panfrost_compat_gem_shmem_purge_locked(struct drm_gem_shmem_object *shmem);

#define drm_gem_objects_lookup		panfrost_compat_gem_objects_lookup
#define drm_timeout_abs_to_jiffies	panfrost_compat_timeout_abs_to_jiffies
#define drm_gem_shmem_madvise_locked	panfrost_compat_gem_shmem_madvise_locked
#define drm_gem_shmem_purge_locked	panfrost_compat_gem_shmem_purge_locked

#endif
