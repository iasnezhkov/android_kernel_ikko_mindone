// SPDX-License-Identifier: GPL-2.0
/*
 * Copyright 2026 The LineageOS Project
 */

#include <linux/dma-mapping.h>
#include <linux/dma-resv.h>
#include <linux/fs.h>
#include <linux/idr.h>
#include <linux/jiffies.h>
#include <linux/ktime.h>
#include <linux/mm.h>
#include <linux/pagemap.h>
#include <linux/scatterlist.h>
#include <linux/shmem_fs.h>
#include <linux/slab.h>
#include <linux/spinlock.h>
#include <linux/uaccess.h>

#include <drm/drm_device.h>
#include <drm/drm_drv.h>
#include <drm/drm_file.h>
#include <drm/drm_gem.h>
#include <drm/drm_gem_shmem_helper.h>
#include <drm/drm_print.h>
#include <drm/drm_vma_manager.h>

#include "panfrost_gki_compat.h"

#undef drm_gem_objects_lookup
#undef drm_timeout_abs_to_jiffies
#undef drm_gem_shmem_madvise_locked
#undef drm_gem_shmem_purge_locked

static int panfrost_compat_objects_lookup(struct drm_file *filp, u32 *handle,
					  u32 count,
					  struct drm_gem_object **objs)
{
	struct drm_gem_object *obj;
	u32 i;
	int ret = 0;

	spin_lock(&filp->table_lock);

	for (i = 0; i < count; i++) {
		obj = idr_find(&filp->object_idr, handle[i]);
		if (!obj) {
			ret = -ENOENT;
			break;
		}
		drm_gem_object_get(obj);
		objs[i] = obj;
	}
	spin_unlock(&filp->table_lock);

	return ret;
}

int panfrost_compat_gem_objects_lookup_into(struct drm_file *filp,
					    void __user *bo_handles, u32 count,
					    struct drm_gem_object **objs)
{
	u32 stack_handles[32];
	u32 *handles;
	int ret;

	if (!count)
		return 0;

	if (count <= ARRAY_SIZE(stack_handles)) {
		handles = stack_handles;
	} else {
		handles = kvmalloc_array(count, sizeof(u32),
					 GFP_KERNEL | __GFP_NOWARN);
		if (!handles)
			return -ENOMEM;
	}

	if (copy_from_user(handles, bo_handles, (size_t)count * sizeof(u32))) {
		ret = -EFAULT;
		goto out;
	}

	ret = panfrost_compat_objects_lookup(filp, handles, count, objs);
out:
	if (handles != stack_handles)
		kvfree(handles);
	return ret;
}

int panfrost_compat_gem_objects_lookup(struct drm_file *filp,
				       void __user *bo_handles, u32 count,
				       struct drm_gem_object ***objs_out)
{
	struct drm_gem_object **objs;

	if (!count)
		return 0;

	objs = kvmalloc_array(count, sizeof(struct drm_gem_object *),
			      GFP_KERNEL | __GFP_ZERO | __GFP_NOWARN);
	if (!objs)
		return -ENOMEM;

	*objs_out = objs;

	return panfrost_compat_gem_objects_lookup_into(filp, bo_handles,
						       count, objs);
}

signed long panfrost_compat_timeout_abs_to_jiffies(int64_t timeout_nsec)
{
	ktime_t abs_timeout, now;
	u64 timeout_ns, timeout_jiffies64;

	if (timeout_nsec == 0)
		return 0;

	abs_timeout = ns_to_ktime(timeout_nsec);
	now = ktime_get();

	if (!ktime_after(abs_timeout, now))
		return 0;

	timeout_ns = ktime_to_ns(ktime_sub(abs_timeout, now));

	timeout_jiffies64 = nsecs_to_jiffies64(timeout_ns);
	if (timeout_jiffies64 >= MAX_SCHEDULE_TIMEOUT - 1)
		return MAX_SCHEDULE_TIMEOUT - 1;

	return timeout_jiffies64 + 1;
}

int panfrost_compat_gem_shmem_madvise_locked(struct drm_gem_shmem_object *shmem,
					     int madv)
{
	dma_resv_assert_held(shmem->base.resv);

	if (shmem->madv >= 0)
		shmem->madv = madv;

	madv = shmem->madv;

	return (madv >= 0);
}

static void panfrost_compat_shmem_put_pages_locked(struct drm_gem_shmem_object *shmem)
{
	struct drm_gem_object *obj = &shmem->base;

	dma_resv_assert_held(shmem->base.resv);

	if (refcount_dec_and_test(&shmem->pages_use_count)) {
		drm_gem_put_pages(obj, shmem->pages,
				  shmem->pages_mark_dirty_on_put,
				  shmem->pages_mark_accessed_on_put);
		shmem->pages = NULL;
	}
}

void panfrost_compat_gem_shmem_purge_locked(struct drm_gem_shmem_object *shmem)
{
	struct drm_gem_object *obj = &shmem->base;
	struct drm_device *dev = obj->dev;

	dma_resv_assert_held(shmem->base.resv);

	if (drm_WARN_ON(dev, !drm_gem_shmem_is_purgeable(shmem)))
		return;

	dma_unmap_sgtable(dev->dev, shmem->sgt, DMA_BIDIRECTIONAL, 0);
	sg_free_table(shmem->sgt);
	kfree(shmem->sgt);
	shmem->sgt = NULL;

	panfrost_compat_shmem_put_pages_locked(shmem);

	shmem->madv = -1;

	drm_vma_node_unmap(&obj->vma_node, dev->anon_inode->i_mapping);
	drm_gem_free_mmap_offset(obj);

	shmem_truncate_range(file_inode(obj->filp), 0, (loff_t)-1);

	invalidate_mapping_pages(file_inode(obj->filp)->i_mapping, 0,
				 (loff_t)-1);
}
