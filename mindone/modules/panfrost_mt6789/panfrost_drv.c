// SPDX-License-Identifier: GPL-2.0
/*
 * Copyright 2018 Marty E. Plummer <hanetzer@startmail.com>
 * Copyright 2019 Linaro, Ltd., Rob Herring <robh@kernel.org>
 * Copyright 2019 Collabora ltd.
 */

#ifdef CONFIG_ARM_ARCH_TIMER
#include <asm/arch_timer.h>
#endif

#include <linux/cache.h>
#include <linux/capability.h>
#include <linux/dma-mapping.h>
#include <linux/module.h>
#include <linux/of.h>
#include <linux/overflow.h>
#include <linux/pagemap.h>
#include <linux/pid.h>
#include <linux/platform_device.h>
#include <linux/pm_runtime.h>
#include <linux/rcupdate.h>
#include <linux/sched.h>
#include <drm/drm_auth.h>
#include <drm/panfrost_drm.h>
#include <drm/drm_debugfs.h>
#include <drm/drm_drv.h>
#include <drm/drm_ioctl.h>
#include <drm/drm_syncobj.h>
#include <drm/drm_utils.h>

#include "panfrost_device.h"
#include "panfrost_features.h"
#include "panfrost_gem.h"
#include "panfrost_gki_compat.h"
#include "panfrost_mmu.h"
#include "panfrost_job.h"
#include "panfrost_mt6789.h"
#include "panfrost_gpu.h"
#include "panfrost_perfcnt.h"
#include "panfrost_uapi_ext.h"

#define JOB_REQUIREMENTS (PANFROST_JD_REQ_FS | PANFROST_JD_REQ_CYCLE_COUNT | \
			  PANFROST_JD_REQ_RW_SPLIT | \
			  PANFROST_JD_REQ_END_NO_FLUSH | \
			  PANFROST_JD_REQ_START_NO_INV)

static bool unstable_ioctls;
module_param_unsafe(unstable_ioctls, bool, 0600);

static unsigned int sync_range_flush_max_kb = 0;
module_param(sync_range_flush_max_kb, uint, 0644);

static bool allow_gpu_uncached;
module_param(allow_gpu_uncached, bool, 0644);

static int panfrost_ioctl_query_timestamp(struct panfrost_device *pfdev,
					  u64 *arg)
{
	int ret;

	ret = pm_runtime_resume_and_get(pfdev->dev);
	if (ret)
		return ret;

	panfrost_cycle_counter_get(pfdev);
	*arg = panfrost_timestamp_read(pfdev);
	panfrost_cycle_counter_put(pfdev);

	pm_runtime_mark_last_busy(pfdev->dev);
	pm_runtime_put_autosuspend(pfdev->dev);
	return 0;
}

static bool panfrost_supports_gpu_uncached(struct panfrost_device *pfdev)
{
	return READ_ONCE(allow_gpu_uncached) &&
	       !!(pfdev->comp->gpu_quirks & BIT(GPU_QUIRK_FORCE_AARCH64_PGTABLE));
}

static int panfrost_ioctl_get_param(struct drm_device *ddev, void *data, struct drm_file *file)
{
	struct drm_panfrost_get_param *param = data;
	struct panfrost_device *pfdev = ddev->dev_private;
	int ret;

	if (param->pad != 0)
		return -EINVAL;

#define PANFROST_FEATURE(name, member)			\
	case DRM_PANFROST_PARAM_ ## name:		\
		param->value = pfdev->features.member;	\
		break
#define PANFROST_FEATURE_ARRAY(name, member, max)			\
	case DRM_PANFROST_PARAM_ ## name ## 0 ...			\
		DRM_PANFROST_PARAM_ ## name ## max:			\
		param->value = pfdev->features.member[param->param -	\
			DRM_PANFROST_PARAM_ ## name ## 0];		\
		break

	switch (param->param) {
		PANFROST_FEATURE(GPU_PROD_ID, id);
		PANFROST_FEATURE(GPU_REVISION, revision);
		PANFROST_FEATURE(SHADER_PRESENT, shader_present);
		PANFROST_FEATURE(TILER_PRESENT, tiler_present);
		PANFROST_FEATURE(L2_PRESENT, l2_present);
		PANFROST_FEATURE(STACK_PRESENT, stack_present);
		PANFROST_FEATURE(AS_PRESENT, as_present);
		PANFROST_FEATURE(JS_PRESENT, js_present);
		PANFROST_FEATURE(L2_FEATURES, l2_features);
		PANFROST_FEATURE(CORE_FEATURES, core_features);
		PANFROST_FEATURE(TILER_FEATURES, tiler_features);
		PANFROST_FEATURE(MEM_FEATURES, mem_features);
		PANFROST_FEATURE(MMU_FEATURES, mmu_features);
		PANFROST_FEATURE(THREAD_FEATURES, thread_features);
		PANFROST_FEATURE(MAX_THREADS, max_threads);
		PANFROST_FEATURE(THREAD_MAX_WORKGROUP_SZ,
				thread_max_workgroup_sz);
		PANFROST_FEATURE(THREAD_MAX_BARRIER_SZ,
				thread_max_barrier_sz);
		PANFROST_FEATURE(COHERENCY_FEATURES, coherency_features);
		PANFROST_FEATURE(AFBC_FEATURES, afbc_features);
		PANFROST_FEATURE_ARRAY(TEXTURE_FEATURES, texture_features, 3);
		PANFROST_FEATURE_ARRAY(JS_FEATURES, js_features, 15);
		PANFROST_FEATURE(NR_CORE_GROUPS, nr_core_groups);
		PANFROST_FEATURE(THREAD_TLS_ALLOC, thread_tls_alloc);

	case DRM_PANFROST_PARAM_SYSTEM_TIMESTAMP:
		ret = panfrost_ioctl_query_timestamp(pfdev, &param->value);
		if (ret)
			return ret;
		break;

	case DRM_PANFROST_PARAM_SYSTEM_TIMESTAMP_FREQUENCY:
#ifdef CONFIG_ARM_ARCH_TIMER
		param->value = arch_timer_get_cntfrq();
#else
		param->value = 0;
#endif
		break;

	case DRM_PANFROST_PARAM_ALLOWED_JM_CTX_PRIORITIES_EXT:
		param->value = BIT(PANFROST_JM_CTX_PRIORITY_LOW) |
			       BIT(PANFROST_JM_CTX_PRIORITY_MEDIUM);
		if (panfrost_high_prio_allowed(file))
			param->value |= BIT(PANFROST_JM_CTX_PRIORITY_HIGH);
		break;

	case DRM_PANFROST_PARAM_SELECTED_COHERENCY_EXT:
		param->value = pfdev->features.selected_coherency;
		break;

	case DRM_PANFROST_PARAM_SUBMIT_CAPS_EXT:
		param->value = PANFROST_SUBMIT_CAP_RW_SPLIT;
		if (panfrost_supports_gpu_uncached(pfdev))
			param->value |= PANFROST_SUBMIT_CAP_GPU_UNCACHED;
		if (panfrost_has_hw_feature(pfdev, HW_FEATURE_CLEAN_ONLY_SAFE) &&
		    panfrost_has_hw_feature(pfdev, HW_FEATURE_FLUSH_INV_SHADER_OTHER))
			param->value |= PANFROST_SUBMIT_CAP_L2_HINT |
					PANFROST_SUBMIT_CAP_L2_CLEAN_OP |
					PANFROST_SUBMIT_CAP_L2_RANGE_INV;
		break;

	default:
		return -EINVAL;
	}

	return 0;
}

static int panfrost_ioctl_create_bo(struct drm_device *dev, void *data,
		struct drm_file *file)
{
	struct panfrost_device *pfdev = dev->dev_private;
	struct panfrost_file_priv *priv = file->driver_priv;
	struct panfrost_gem_object *bo;
	struct drm_panfrost_create_bo *args = data;
	struct panfrost_gem_mapping *mapping;
	u32 valid_flags = PANFROST_BO_NOEXEC | PANFROST_BO_HEAP |
			  PANFROST_BO_WB_MMAP;
	int ret;

	if (panfrost_supports_gpu_uncached(pfdev))
		valid_flags |= PANFROST_BO_GPU_UNCACHED;

	if (!args->size || args->pad || (args->flags & ~valid_flags))
		return -EINVAL;

	if ((args->flags & PANFROST_BO_HEAP) &&
	    (!(args->flags & PANFROST_BO_NOEXEC) ||
	     (args->flags & (PANFROST_BO_WB_MMAP | PANFROST_BO_GPU_UNCACHED))))
		return -EINVAL;

	bo = panfrost_gem_create(dev, args->size, args->flags);
	if (IS_ERR(bo))
		return PTR_ERR(bo);

	ret = drm_gem_handle_create(file, &bo->base.base, &args->handle);
	if (ret)
		goto out;

	mapping = panfrost_gem_mapping_get(bo, priv);
	if (mapping) {
		args->offset = mapping->mmnode.start << PAGE_SHIFT;
		panfrost_gem_mapping_put(mapping);
	} else {

		ret = -EINVAL;
	}

out:
	drm_gem_object_put(&bo->base.base);
	return ret;
}

#define PANFROST_MAX_SUBMIT_BOS		65536U
#define PANFROST_MAX_SUBMIT_IN_SYNCS	4096U

static int
panfrost_lookup_bos(struct drm_device *dev,
		  struct drm_file *file_priv,
		  struct drm_panfrost_submit_v15 *args,
		  struct panfrost_job *job)
{
	struct panfrost_file_priv *priv = file_priv->driver_priv;
	struct panfrost_gem_object *bo;
	unsigned int i;
	int ret;

	job->bo_count = args->bo_handle_count;

	if (!job->bo_count)
		return 0;

	if (job->bo_count <= PANFROST_JOB_INLINE_BOS) {
		job->bos = job->inline_bos;
		ret = panfrost_compat_gem_objects_lookup_into(
			file_priv, (void __user *)(uintptr_t)args->bo_handles,
			job->bo_count, job->bos);
	} else {
		ret = drm_gem_objects_lookup(
			file_priv, (void __user *)(uintptr_t)args->bo_handles,
			job->bo_count, &job->bos);
	}
	if (ret)
		return ret;

	if (job->bo_count <= PANFROST_JOB_INLINE_BOS) {
		job->mappings = job->inline_mappings;
	} else {
		job->mappings = kvmalloc_array(job->bo_count,
					       sizeof(struct panfrost_gem_mapping *),
					       GFP_KERNEL | __GFP_ZERO | __GFP_NOWARN);
		if (!job->mappings)
			return -ENOMEM;
	}

	for (i = 0; i < job->bo_count; i++) {
		struct panfrost_gem_mapping *mapping;

		bo = to_panfrost_bo(job->bos[i]);
		mapping = panfrost_gem_mapping_get(bo, priv);
		if (!mapping) {
			ret = -EINVAL;
			break;
		}

		atomic_inc(&bo->gpu_usecount);
		job->mappings[i] = mapping;
	}

	return ret;
}

static int
panfrost_copy_in_sync(struct drm_device *dev,
		  struct drm_file *file_priv,
		  struct drm_panfrost_submit_v15 *args,
		  struct panfrost_job *job)
{
	u32 stack_handles[8];
	u32 *handles = NULL;
	int ret = 0;
	u32 i, in_fence_count;

	in_fence_count = args->in_sync_count;

	if (!in_fence_count)
		return 0;

	if (in_fence_count <= ARRAY_SIZE(stack_handles)) {
		handles = stack_handles;
	} else {
		handles = kvmalloc_array(in_fence_count, sizeof(u32),
					 GFP_KERNEL | __GFP_NOWARN);
		if (!handles) {
			ret = -ENOMEM;
			DRM_DEBUG("Failed to allocate incoming syncobj handles\n");
			goto fail;
		}
	}

	if (copy_from_user(handles,
			   (void __user *)(uintptr_t)args->in_syncs,
			   in_fence_count * sizeof(u32))) {
		ret = -EFAULT;
		DRM_DEBUG("Failed to copy in syncobj handles\n");
		goto fail;
	}

	for (i = 0; i < in_fence_count; i++) {
		ret = drm_sched_job_add_syncobj_dependency(&job->base, file_priv,
							   handles[i], 0);
		if (ret)
			goto fail;
	}

fail:
	if (handles != stack_handles)
		kvfree(handles);
	return ret;
}

static int panfrost_ioctl_submit(struct drm_device *dev, void *data,
		struct drm_file *file)
{
	struct panfrost_device *pfdev = dev->dev_private;
	struct panfrost_file_priv *file_priv = file->driver_priv;
	struct drm_panfrost_submit_v15 *args = data;
	struct drm_syncobj *sync_out = NULL;
	struct panfrost_jm_ctx *jm_ctx;
	struct panfrost_job *job;
	int ret = 0, slot;

	BUILD_BUG_ON(sizeof(*args) != 48);
	BUILD_BUG_ON(offsetof(struct drm_panfrost_submit_v15, jm_ctx_handle) != 40);

	if (!args->jc)
		return -EINVAL;

	if (args->requirements & ~JOB_REQUIREMENTS)
		return -EINVAL;

	if (args->bo_handle_count > PANFROST_MAX_SUBMIT_BOS ||
	    args->in_sync_count > PANFROST_MAX_SUBMIT_IN_SYNCS)
		return -EINVAL;

	if (args->requirements & PANFROST_JD_REQ_RW_SPLIT) {
		if (args->pad > args->bo_handle_count)
			return -EINVAL;
	} else if (args->pad) {
		return -EINVAL;
	}

	jm_ctx = panfrost_jm_ctx_from_handle(file, args->jm_ctx_handle);
	if (!jm_ctx)
		return -EINVAL;

	if (args->out_sync > 0) {
		sync_out = drm_syncobj_find(file, args->out_sync);
		if (!sync_out) {
			panfrost_jm_ctx_put(jm_ctx);
			return -ENODEV;
		}
	}

	job = kzalloc(sizeof(*job), GFP_KERNEL);
	if (!job) {
		panfrost_jm_ctx_put(jm_ctx);
		ret = -ENOMEM;
		goto out_put_syncout;
	}

	kref_init(&job->refcount);

	job->pfdev = pfdev;
	job->jc = args->jc;
	job->requirements = args->requirements;
	job->write_bo_count = (args->requirements & PANFROST_JD_REQ_RW_SPLIT) ?
			      args->pad : U32_MAX;
	if (!panfrost_has_hw_feature(pfdev, HW_FEATURE_CLEAN_ONLY_SAFE))
		job->flush_id = panfrost_gpu_get_latest_flush_id(pfdev);
	job->mmu = panfrost_mmu_ctx_get(file_priv->mmu);
	job->jm_ctx = jm_ctx;
	job->engine_usage = &file_priv->engine_usage;

	slot = panfrost_job_get_slot(job);

	ret = drm_sched_job_init(&job->base,
				 &jm_ctx->sched_entity[slot],
				 1, NULL, file->client_id);
	if (ret)
		goto out_put_job;

	ret = panfrost_copy_in_sync(dev, file, args, job);
	if (ret)
		goto out_cleanup_job;

	ret = panfrost_lookup_bos(dev, file, args, job);
	if (ret)
		goto out_cleanup_job;

	ret = panfrost_job_push(job);
	if (ret)
		goto out_cleanup_job;

	if (sync_out)
		drm_syncobj_replace_fence(sync_out, job->render_done_fence);

out_cleanup_job:
	if (ret)
		drm_sched_job_cleanup(&job->base);
out_put_job:
	panfrost_job_put(job);
out_put_syncout:
	if (sync_out)
		drm_syncobj_put(sync_out);

	return ret;
}

static int
panfrost_ioctl_wait_bo(struct drm_device *dev, void *data,
		       struct drm_file *file_priv)
{
	long ret;
	struct drm_panfrost_wait_bo *args = data;
	struct drm_gem_object *gem_obj;
	unsigned long timeout = drm_timeout_abs_to_jiffies(args->timeout_ns);

	if (args->pad)
		return -EINVAL;

	gem_obj = drm_gem_object_lookup(file_priv, args->handle);
	if (!gem_obj)
		return -ENOENT;

	ret = dma_resv_wait_timeout(gem_obj->resv, DMA_RESV_USAGE_READ,
				    true, timeout);
	if (!ret) {
		ret = timeout ? -ETIMEDOUT : -EBUSY;
	} else if (ret > 0 && !to_panfrost_bo(gem_obj)->gpu_uncached) {
		int clean_ret = panfrost_gpu_clean_l2(dev->dev_private, false);

		if (clean_ret < 0)
			ret = clean_ret;
	}

	drm_gem_object_put(gem_obj);

	return ret;
}

static int panfrost_ioctl_mmap_bo(struct drm_device *dev, void *data,
		      struct drm_file *file_priv)
{
	struct drm_panfrost_mmap_bo *args = data;
	struct drm_gem_object *gem_obj;
	int ret;

	if (args->flags != 0) {
		DRM_INFO("unknown mmap_bo flags: %d\n", args->flags);
		return -EINVAL;
	}

	gem_obj = drm_gem_object_lookup(file_priv, args->handle);
	if (!gem_obj) {
		DRM_DEBUG("Failed to look up GEM BO %d\n", args->handle);
		return -ENOENT;
	}

	if (to_panfrost_bo(gem_obj)->is_heap) {
		ret = -EINVAL;
		goto out;
	}

	ret = drm_gem_create_mmap_offset(gem_obj);
	if (ret == 0)
		args->offset = drm_vma_node_offset_addr(&gem_obj->vma_node);

out:
	drm_gem_object_put(gem_obj);
	return ret;
}

static int panfrost_ioctl_get_bo_offset(struct drm_device *dev, void *data,
			    struct drm_file *file_priv)
{
	struct panfrost_file_priv *priv = file_priv->driver_priv;
	struct drm_panfrost_get_bo_offset *args = data;
	struct panfrost_gem_mapping *mapping;
	struct drm_gem_object *gem_obj;
	struct panfrost_gem_object *bo;

	gem_obj = drm_gem_object_lookup(file_priv, args->handle);
	if (!gem_obj) {
		DRM_DEBUG("Failed to look up GEM BO %d\n", args->handle);
		return -ENOENT;
	}
	bo = to_panfrost_bo(gem_obj);

	mapping = panfrost_gem_mapping_get(bo, priv);
	drm_gem_object_put(gem_obj);

	if (!mapping)
		return -EINVAL;

	args->offset = mapping->mmnode.start << PAGE_SHIFT;
	panfrost_gem_mapping_put(mapping);
	return 0;
}

static int panfrost_ioctl_madvise(struct drm_device *dev, void *data,
				  struct drm_file *file_priv)
{
	struct panfrost_file_priv *priv = file_priv->driver_priv;
	struct drm_panfrost_madvise *args = data;
	struct panfrost_device *pfdev = dev->dev_private;
	struct drm_gem_object *gem_obj;
	struct panfrost_gem_object *bo;
	int ret = 0;

	if (args->madv != PANFROST_MADV_WILLNEED &&
	    args->madv != PANFROST_MADV_DONTNEED)
		return -EINVAL;

	gem_obj = drm_gem_object_lookup(file_priv, args->handle);
	if (!gem_obj) {
		DRM_DEBUG("Failed to look up GEM BO %d\n", args->handle);
		return -ENOENT;
	}

	bo = to_panfrost_bo(gem_obj);
	if (bo->is_heap) {
		ret = -EINVAL;
		goto out_put_object;
	}

	ret = dma_resv_lock_interruptible(bo->base.base.resv, NULL);
	if (ret)
		goto out_put_object;

	mutex_lock(&pfdev->shrinker_lock);
	mutex_lock(&bo->mappings.lock);
	if (args->madv == PANFROST_MADV_DONTNEED) {
		struct panfrost_gem_mapping *first;

		first = list_first_entry(&bo->mappings.list,
					 struct panfrost_gem_mapping,
					 node);

		if (!list_is_singular(&bo->mappings.list) ||
		    WARN_ON_ONCE(first->mmu != priv->mmu)) {
			ret = -EINVAL;
			goto out_unlock_mappings;
		}
	}

	args->retained = drm_gem_shmem_madvise_locked(&bo->base, args->madv);

	if (args->retained) {
		if (args->madv == PANFROST_MADV_DONTNEED)
			list_move_tail(&bo->base.madv_list,
				       &pfdev->shrinker_list);
		else if (args->madv == PANFROST_MADV_WILLNEED)
			list_del_init(&bo->base.madv_list);
	}

out_unlock_mappings:
	mutex_unlock(&bo->mappings.lock);
	mutex_unlock(&pfdev->shrinker_lock);
	dma_resv_unlock(bo->base.base.resv);
out_put_object:
	drm_gem_object_put(gem_obj);
	return ret;
}

static int panfrost_ioctl_set_label_bo(struct drm_device *ddev, void *data,
				       struct drm_file *file)
{
	struct drm_panfrost_set_label_bo *args = data;
	struct drm_gem_object *obj;
	const char *label = NULL;
	int ret = 0;

	if (args->pad)
		return -EINVAL;

	obj = drm_gem_object_lookup(file, args->handle);
	if (!obj)
		return -ENOENT;

	if (args->label) {
		label = strndup_user(u64_to_user_ptr(args->label),
				     PANFROST_BO_LABEL_MAXLEN);
		if (IS_ERR(label)) {
			ret = PTR_ERR(label);
			if (ret == -EINVAL)
				ret = -E2BIG;
			goto err_put_obj;
		}
	}

	panfrost_gem_set_label(obj, label);

err_put_obj:
	drm_gem_object_put(obj);

	return ret;
}

static int panfrost_ioctl_jm_ctx_create(struct drm_device *ddev, void *data,
					struct drm_file *file)
{
	struct drm_panfrost_jm_ctx_create *args = data;

	return panfrost_jm_ctx_create(file, args);
}

static int panfrost_ioctl_jm_ctx_destroy(struct drm_device *ddev, void *data,
					 struct drm_file *file)
{
	struct drm_panfrost_jm_ctx_destroy *args = data;

	if (args->pad)
		return -EINVAL;

	return panfrost_jm_ctx_destroy(file, args->handle);
}

static bool panfrost_try_range_flush_bo(struct panfrost_device *pfdev,
					struct drm_file *file_priv,
					struct drm_gem_object *obj,
					struct panfrost_gem_object *bo,
					size_t start, size_t end,
					bool *pm_held)
{
	struct panfrost_file_priv *priv = file_priv->driver_priv;
	struct panfrost_gem_mapping *first;
	unsigned int max_kb = READ_ONCE(sync_range_flush_max_kb);
	size_t len = end - start;
	bool flushed = false;

	if (!max_kb || !len || len > (size_t)max_kb * SZ_1K)
		return false;

	if (drm_gem_is_imported(obj) || READ_ONCE(obj->dma_buf) ||
	    READ_ONCE(bo->is_exported) || READ_ONCE(obj->handle_count) != 1)
		return false;

	mutex_lock(&bo->mappings.lock);
	if (list_is_singular(&bo->mappings.list)) {
		first = list_first_entry(&bo->mappings.list,
					 struct panfrost_gem_mapping, node);
		if (first->mmu == priv->mmu && first->active) {
			u64 iova = ((u64)first->mmnode.start << PAGE_SHIFT) +
				   start;

			if (pm_held) {
				if (!*pm_held &&
				    READ_ONCE(priv->mmu->as) >= 0 &&
				    pm_runtime_get_if_active(pfdev->dev) > 0)
					*pm_held = true;
				if (*pm_held)
					flushed = panfrost_mmu_flush_mem_range_active(
						pfdev, priv->mmu, iova, len);
			} else {
				flushed = panfrost_mmu_flush_mem_range(
					pfdev, priv->mmu, iova, len);
			}
		}
	}
	mutex_unlock(&bo->mappings.lock);

	if (flushed)
		atomic64_inc(&pfdev->l2_range_inv_count);

	return flushed;
}

static int panfrost_sync_bo_op(struct panfrost_device *pfdev,
			       struct drm_file *file_priv,
			       const struct drm_panfrost_bo_sync_op *op,
			       bool *range_flushed, bool *pm_held)
{
	struct drm_gem_object *obj;
	struct panfrost_gem_object *bo;
	struct sg_table *sgt;
	struct scatterlist *sgl;
	unsigned int si;
	size_t start, end, pos = 0;
	int ret = 0;

	*range_flushed = false;

	if (op->type == PANFROST_BO_SYNC_GPU_L2_CLEAN) {
		if (op->handle || op->offset || op->size)
			return -EINVAL;
		ret = panfrost_gpu_clean_l2(pfdev, false);
		if (!ret)
			*range_flushed = true;
		return ret;
	}

	if (op->type != PANFROST_BO_SYNC_CPU_CACHE_FLUSH &&
	    op->type != PANFROST_BO_SYNC_CPU_CACHE_FLUSH_AND_INVALIDATE &&
	    op->type != PANFROST_BO_SYNC_GPU_L2_RANGE_INV)
		return -EINVAL;

	obj = drm_gem_object_lookup(file_priv, op->handle);
	if (!obj)
		return -ENOENT;

	bo = to_panfrost_bo(obj);
	if (bo->is_heap || drm_gem_is_imported(obj)) {
		ret = -EINVAL;
		goto out_put;
	}

	if (check_add_overflow((size_t)op->offset, (size_t)op->size, &end) ||
	    end > obj->size) {
		ret = -EINVAL;
		goto out_put;
	}

	if (!op->size || pfdev->coherent) {
		*range_flushed = true;
		goto out_put;
	}

	start = round_down((size_t)op->offset, cache_line_size());
	end = min(obj->size, round_up(end, cache_line_size()));

	if (op->type == PANFROST_BO_SYNC_GPU_L2_RANGE_INV) {
		if (bo->base.map_wc)
			wmb();
		if (bo->gpu_uncached ||
		    panfrost_try_range_flush_bo(pfdev, file_priv, obj, bo,
						start, end, pm_held)) {
			*range_flushed = true;
		} else {
			panfrost_job_bump_cpu_write_epoch(pfdev);
		}
		goto out_put;
	}

	if (op->type == PANFROST_BO_SYNC_CPU_CACHE_FLUSH_AND_INVALIDATE &&
	    !bo->gpu_uncached) {
		ret = panfrost_gpu_clean_l2(pfdev, false);
		if (ret)
			goto out_put;
	}

	if (bo->base.map_wc) {
		wmb();
		if (bo->gpu_uncached) {
			*range_flushed = true;
		} else if (op->type == PANFROST_BO_SYNC_CPU_CACHE_FLUSH &&
			   panfrost_try_range_flush_bo(pfdev, file_priv, obj,
						       bo, start, end,
						       pm_held)) {
			*range_flushed = true;
		} else {
			panfrost_job_bump_cpu_write_epoch(pfdev);
		}
		goto out_put;
	}

	ret = dma_resv_lock_interruptible(obj->resv, NULL);
	if (ret)
		goto out_put;

	if (bo->base.madv < 0) {
		ret = -EINVAL;
		goto out_unlock;
	}

	sgt = bo->base.sgt;
	if (!sgt) {
		dma_resv_unlock(obj->resv);
		sgt = drm_gem_shmem_get_pages_sgt(&bo->base);
		if (IS_ERR(sgt)) {
			ret = PTR_ERR(sgt);
			goto out_put;
		}
		ret = dma_resv_lock_interruptible(obj->resv, NULL);
		if (ret)
			goto out_put;
		if (bo->base.madv < 0) {
			ret = -EINVAL;
			goto out_unlock;
		}
		sgt = bo->base.sgt;
		if (!sgt)
			goto out_unlock;
	}

	if (start == 0 && end == obj->size) {
		dma_sync_sgtable_for_device(pfdev->dev, sgt, DMA_TO_DEVICE);
		if (op->type == PANFROST_BO_SYNC_CPU_CACHE_FLUSH_AND_INVALIDATE)
			dma_sync_sgtable_for_cpu(pfdev->dev, sgt,
						 DMA_FROM_DEVICE);
		goto out_synced;
	}

	for_each_sgtable_dma_sg(sgt, sgl, si) {
		size_t sg_len = sg_dma_len(sgl);
		size_t seg_end;

		if (!sg_len)
			continue;

		seg_end = pos + sg_len;
		if (seg_end > start && pos < end) {
			size_t sync_start = max(pos, start);
			size_t sync_end = min(seg_end, end);
			dma_addr_t addr = sg_dma_address(sgl) + (sync_start - pos);
			size_t len = sync_end - sync_start;

			if (len) {
				dma_sync_single_for_device(pfdev->dev, addr, len,
							   DMA_TO_DEVICE);
				if (op->type == PANFROST_BO_SYNC_CPU_CACHE_FLUSH_AND_INVALIDATE)
					dma_sync_single_for_cpu(pfdev->dev, addr, len,
								DMA_FROM_DEVICE);
			}
		}

		pos = seg_end;
		if (pos >= end)
			break;
	}

out_synced:
	dma_resv_unlock(obj->resv);
	if (bo->gpu_uncached) {
		*range_flushed = true;
	} else if (op->type == PANFROST_BO_SYNC_CPU_CACHE_FLUSH &&
		   panfrost_try_range_flush_bo(pfdev, file_priv, obj, bo,
					       start, end, pm_held)) {
		*range_flushed = true;
	} else {
		panfrost_job_bump_cpu_write_epoch(pfdev);
	}
	goto out_put;

out_unlock:
	dma_resv_unlock(obj->resv);
out_put:
	drm_gem_object_put(obj);
	return ret;
}

static int panfrost_ioctl_sync_bo(struct drm_device *ddev, void *data,
				  struct drm_file *file)
{
	struct panfrost_device *pfdev = ddev->dev_private;
	struct drm_panfrost_sync_bo *args = data;
	struct drm_panfrost_bo_sync_op stack_ops[8];
	struct drm_panfrost_bo_sync_op *ops;
	bool all_range_flushed = true;
	bool had_range_inv_op = false;
	bool pm_held = false;
	u32 i;
	int ret = 0;

	if (args->pad)
		return -EINVAL;

	if (!args->op_count)
		return 0;

	if (args->op_count > (SZ_1M / sizeof(*ops)))
		return -EINVAL;

	if (args->op_count <= ARRAY_SIZE(stack_ops)) {
		ops = stack_ops;
	} else {
		ops = kvmalloc_array(args->op_count, sizeof(*ops), GFP_KERNEL);
		if (!ops)
			return -ENOMEM;
	}

	if (copy_from_user(ops, u64_to_user_ptr(args->ops),
			   args->op_count * sizeof(*ops))) {
		ret = -EFAULT;
		goto out_free;
	}

	for (i = 0; i < args->op_count; i++) {
		bool op_flushed = false;

		if (ops[i].type == PANFROST_BO_SYNC_GPU_L2_RANGE_INV)
			had_range_inv_op = true;

		ret = panfrost_sync_bo_op(pfdev, file, &ops[i], &op_flushed,
					  &pm_held);
		if (ret)
			break;
		if (!op_flushed)
			all_range_flushed = false;
	}

	if (pm_held) {
		pm_runtime_mark_last_busy(pfdev->dev);
		pm_runtime_put_autosuspend(pfdev->dev);
	}

	if (!ret && had_range_inv_op && all_range_flushed)
		args->pad = PANFROST_SYNC_BO_OUT_GPU_RANGE_FLUSHED;

out_free:
	if (ops != stack_ops)
		kvfree(ops);
	return ret;
}

static int panfrost_ioctl_query_bo_info(struct drm_device *ddev, void *data,
					struct drm_file *file)
{
	struct drm_panfrost_query_bo_info *args = data;
	struct drm_gem_object *obj;
	struct panfrost_gem_object *bo;

	obj = drm_gem_object_lookup(file, args->handle);
	if (!obj)
		return -ENOENT;

	bo = to_panfrost_bo(obj);
	args->create_flags = bo->create_flags;
	args->extra_flags = drm_gem_is_imported(obj) ?
			    DRM_PANFROST_BO_IS_IMPORTED : 0;
	args->pad = 0;

	drm_gem_object_put(obj);
	return 0;
}

int panfrost_unstable_ioctl_check(void)
{
	if (!unstable_ioctls)
		return -ENOSYS;

	return 0;
}

static int
panfrost_open(struct drm_device *dev, struct drm_file *file)
{
	int ret;
	struct panfrost_device *pfdev = dev->dev_private;
	struct panfrost_file_priv *panfrost_priv;

	panfrost_priv = kzalloc(sizeof(*panfrost_priv), GFP_KERNEL);
	if (!panfrost_priv)
		return -ENOMEM;

	panfrost_priv->pfdev = pfdev;
	file->driver_priv = panfrost_priv;

	panfrost_priv->mmu = panfrost_mmu_ctx_create(pfdev);
	if (IS_ERR(panfrost_priv->mmu)) {
		ret = PTR_ERR(panfrost_priv->mmu);
		goto err_free;
	}

	ret = panfrost_job_open(panfrost_priv);
	if (ret)
		goto err_job;

	return 0;

err_job:
	panfrost_mmu_ctx_put(panfrost_priv->mmu);
err_free:
	kfree(panfrost_priv);
	return ret;
}

static void
panfrost_postclose(struct drm_device *dev, struct drm_file *file)
{
	struct panfrost_file_priv *panfrost_priv = file->driver_priv;

	panfrost_perfcnt_close(file);
	panfrost_job_close(panfrost_priv);

	panfrost_mmu_ctx_put(panfrost_priv->mmu);
	kfree(panfrost_priv);
}

static const struct drm_ioctl_desc panfrost_drm_driver_ioctls[] = {
#define PANFROST_IOCTL(n, func, flags) \
	DRM_IOCTL_DEF_DRV(PANFROST_##n, panfrost_ioctl_##func, flags)

	PANFROST_IOCTL(SUBMIT_V15,	submit,		DRM_RENDER_ALLOW),
	PANFROST_IOCTL(WAIT_BO,		wait_bo,	DRM_RENDER_ALLOW),
	PANFROST_IOCTL(CREATE_BO,	create_bo,	DRM_RENDER_ALLOW),
	PANFROST_IOCTL(MMAP_BO,		mmap_bo,	DRM_RENDER_ALLOW),
	PANFROST_IOCTL(GET_PARAM,	get_param,	DRM_RENDER_ALLOW),
	PANFROST_IOCTL(GET_BO_OFFSET,	get_bo_offset,	DRM_RENDER_ALLOW),
	PANFROST_IOCTL(PERFCNT_ENABLE,	perfcnt_enable,	DRM_RENDER_ALLOW),
	PANFROST_IOCTL(PERFCNT_DUMP,	perfcnt_dump,	DRM_RENDER_ALLOW),
	PANFROST_IOCTL(MADVISE,		madvise,	DRM_RENDER_ALLOW),
	PANFROST_IOCTL(SET_LABEL_BO,	set_label_bo,	DRM_RENDER_ALLOW),
	PANFROST_IOCTL(JM_CTX_CREATE,	jm_ctx_create,	DRM_RENDER_ALLOW),
	PANFROST_IOCTL(JM_CTX_DESTROY,	jm_ctx_destroy,	DRM_RENDER_ALLOW),
	PANFROST_IOCTL(SYNC_BO,		sync_bo,	DRM_RENDER_ALLOW),
	PANFROST_IOCTL(QUERY_BO_INFO,	query_bo_info,	DRM_RENDER_ALLOW),
};

static void panfrost_gpu_show_fdinfo(struct panfrost_device *pfdev,
				     struct panfrost_file_priv *panfrost_priv,
				     struct drm_printer *p)
{
	int i;

	static const char * const engine_names[] = {
		"fragment", "vertex-tiler", "compute-only"
	};

	BUILD_BUG_ON(ARRAY_SIZE(engine_names) != NUM_JOB_SLOTS);

	for (i = 0; i < NUM_JOB_SLOTS - 1; i++) {
		if (pfdev->profile_mode) {
			drm_printf(p, "drm-engine-%s:\t%llu ns\n",
				   engine_names[i], panfrost_priv->engine_usage.elapsed_ns[i]);
			drm_printf(p, "drm-cycles-%s:\t%llu\n",
				   engine_names[i], panfrost_priv->engine_usage.cycles[i]);
		}
		drm_printf(p, "drm-maxfreq-%s:\t%lu Hz\n",
			   engine_names[i], pfdev->pfdevfreq.fast_rate);
		drm_printf(p, "drm-curfreq-%s:\t%lu Hz\n",
			   engine_names[i], pfdev->pfdevfreq.current_frequency);
	}
}

static void panfrost_show_fdinfo(struct drm_printer *p, struct drm_file *file)
{
	struct drm_device *dev = file->minor->dev;
	struct panfrost_device *pfdev = dev->dev_private;

	panfrost_gpu_show_fdinfo(pfdev, file->driver_priv, p);

	drm_show_memory_stats(p, file);
}

static const struct file_operations panfrost_drm_driver_fops = {
	.owner = THIS_MODULE,
	DRM_GEM_FOPS,
	.show_fdinfo = drm_show_fdinfo,
};

#ifdef CONFIG_DEBUG_FS
static int panthor_gems_show(struct seq_file *m, void *data)
{
	struct drm_info_node *node = m->private;
	struct drm_device *dev = node->minor->dev;
	struct panfrost_device *pfdev = dev->dev_private;

	panfrost_gem_debugfs_print_bos(pfdev, m);

	return 0;
}

static struct drm_info_list panthor_debugfs_list[] = {
	{"gems", panthor_gems_show, 0, NULL},
};

static int panthor_gems_debugfs_init(struct drm_minor *minor)
{
	drm_debugfs_create_files(panthor_debugfs_list,
				 ARRAY_SIZE(panthor_debugfs_list),
				 minor->debugfs_root, minor);

	return 0;
}

static void show_panfrost_jm_ctx(struct panfrost_jm_ctx *jm_ctx, u32 handle,
				 struct seq_file *m)
{
	struct drm_device *ddev = jm_ctx->pfdev->ddev;
	const char *prio = "INVALID";
	static const char * const prios[] = {
		[DRM_SCHED_PRIORITY_HIGH] = "HIGH",
		[DRM_SCHED_PRIORITY_NORMAL] = "NORMAL",
		[DRM_SCHED_PRIORITY_LOW] = "LOW",
	};

	if (jm_ctx->sched_entity[0].priority !=
	    jm_ctx->sched_entity[1].priority)
		drm_warn(ddev, "Slot priorities should be the same in a single context");

	if (jm_ctx->sched_entity[0].priority < ARRAY_SIZE(prios))
		prio = prios[jm_ctx->sched_entity[0].priority];

	seq_printf(m, " JM context %u: priority %s\n", handle, prio);
}

static int show_file_jm_ctxs(struct panfrost_file_priv *pfile,
			     struct seq_file *m)
{
	struct panfrost_jm_ctx *jm_ctx;
	unsigned long i;

	if (pfile->default_jm_ctx) {
		jm_ctx = panfrost_jm_ctx_get(pfile->default_jm_ctx);
		if (jm_ctx) {
			show_panfrost_jm_ctx(jm_ctx, 0, m);
			panfrost_jm_ctx_put(jm_ctx);
		}
	}

	xa_lock(&pfile->jm_ctxs);
	xa_for_each(&pfile->jm_ctxs, i, jm_ctx) {
		jm_ctx = panfrost_jm_ctx_get(jm_ctx);
		xa_unlock(&pfile->jm_ctxs);
		if (jm_ctx) {
			show_panfrost_jm_ctx(jm_ctx, i, m);
			panfrost_jm_ctx_put(jm_ctx);
		}
		xa_lock(&pfile->jm_ctxs);
	}
	xa_unlock(&pfile->jm_ctxs);

	return 0;
}

static int show_each_file(struct seq_file *m, void *arg)
{
	struct drm_info_node *node = m->private;
	struct drm_device *ddev = node->minor->dev;
	int (*show)(struct panfrost_file_priv *, struct seq_file *) =
		node->info_ent->data;
	struct drm_file *file;
	int ret;

	ret = mutex_lock_interruptible(&ddev->filelist_mutex);
	if (ret)
		return ret;

	list_for_each_entry(file, &ddev->filelist, lhead) {
		struct task_struct *task;
		struct panfrost_file_priv *pfile = file->driver_priv;
		struct pid *pid;

		rcu_read_lock();
		pid = rcu_dereference(file->pid);
		task = pid_task(pid, PIDTYPE_TGID);
		seq_printf(m, "client_id %8llu pid %8d command %s:\n",
			   file->client_id, pid_nr(pid),
			   task ? task->comm : "<unknown>");
		rcu_read_unlock();

		ret = show(pfile, m);
		if (ret < 0)
			break;

		seq_puts(m, "\n");
	}

	mutex_unlock(&ddev->filelist_mutex);
	return ret;
}

static struct drm_info_list panfrost_sched_debugfs_list[] = {
	{ "sched_ctxs", show_each_file, 0, show_file_jm_ctxs },
};

static void panfrost_sched_debugfs_init(struct drm_minor *minor)
{
	drm_debugfs_create_files(panfrost_sched_debugfs_list,
				 ARRAY_SIZE(panfrost_sched_debugfs_list),
				 minor->debugfs_root, minor);
}

static void panfrost_debugfs_init(struct drm_minor *minor)
{
	panthor_gems_debugfs_init(minor);
	panfrost_sched_debugfs_init(minor);
}
#endif

static const struct drm_driver panfrost_drm_driver = {
	.driver_features	= DRIVER_RENDER | DRIVER_GEM | DRIVER_SYNCOBJ |
				  DRIVER_SYNCOBJ_TIMELINE,
	.open			= panfrost_open,
	.postclose		= panfrost_postclose,
	.show_fdinfo		= panfrost_show_fdinfo,
	.ioctls			= panfrost_drm_driver_ioctls,
	.num_ioctls		= ARRAY_SIZE(panfrost_drm_driver_ioctls),
	.fops			= &panfrost_drm_driver_fops,
	.name			= "panfrost",
	.desc			= "panfrost DRM",
	.major			= 1,
	.minor			= 6,

	.gem_create_object	= panfrost_gem_create_object,
	.gem_prime_import	= panfrost_gem_prime_import,
	.gem_prime_import_sg_table = panfrost_gem_prime_import_sg_table,
#ifdef CONFIG_DEBUG_FS
	.debugfs_init = panfrost_debugfs_init,
#endif
};

static int panfrost_probe(struct platform_device *pdev)
{
	struct panfrost_device *pfdev;
	struct drm_device *ddev;
	int err;

	pfdev = devm_kzalloc(&pdev->dev, sizeof(*pfdev), GFP_KERNEL);
	if (!pfdev)
		return -ENOMEM;

	pfdev->pdev = pdev;
	pfdev->dev = &pdev->dev;

	platform_set_drvdata(pdev, pfdev);

	pfdev->comp = of_device_get_match_data(&pdev->dev);
	if (!pfdev->comp)
		return -ENODEV;

	pfdev->coherent = device_get_dma_attr(&pdev->dev) == DEV_DMA_COHERENT;

	ddev = drm_dev_alloc(&panfrost_drm_driver, &pdev->dev);
	if (IS_ERR(ddev))
		return PTR_ERR(ddev);

	ddev->dev_private = pfdev;
	pfdev->ddev = ddev;

	mutex_init(&pfdev->shrinker_lock);
	INIT_LIST_HEAD(&pfdev->shrinker_list);

	err = panfrost_device_init(pfdev);
	if (err) {
		if (err != -EPROBE_DEFER)
			dev_err(&pdev->dev, "Fatal error during GPU init\n");
		goto err_out0;
	}

	pm_runtime_set_active(pfdev->dev);
	pm_runtime_mark_last_busy(pfdev->dev);
	pm_runtime_enable(pfdev->dev);
	pm_runtime_set_autosuspend_delay(pfdev->dev, 250);
	pm_runtime_use_autosuspend(pfdev->dev);

	err = drm_dev_register(ddev, 0);
	if (err < 0)
		goto err_out1;

	err = panfrost_gem_shrinker_init(ddev);
	if (err)
		goto err_out2;

	return 0;

err_out2:
	drm_dev_unregister(ddev);
err_out1:
	pm_runtime_disable(pfdev->dev);
	panfrost_device_fini(pfdev);
	pm_runtime_set_suspended(pfdev->dev);
err_out0:
	drm_dev_put(ddev);
	return err;
}

static void panfrost_remove(struct platform_device *pdev)
{
	struct panfrost_device *pfdev = platform_get_drvdata(pdev);
	struct drm_device *ddev = pfdev->ddev;

	drm_dev_unregister(ddev);
	panfrost_gem_shrinker_cleanup(ddev);

	pm_runtime_get_sync(pfdev->dev);
	pm_runtime_disable(pfdev->dev);
	panfrost_device_fini(pfdev);
	pm_runtime_set_suspended(pfdev->dev);

	drm_dev_put(ddev);
}

static ssize_t profiling_show(struct device *dev,
			      struct device_attribute *attr, char *buf)
{
	struct panfrost_device *pfdev = dev_get_drvdata(dev);

	return sysfs_emit(buf, "%d\n", pfdev->profile_mode);
}

static ssize_t profiling_store(struct device *dev,
			       struct device_attribute *attr,
			       const char *buf, size_t len)
{
	struct panfrost_device *pfdev = dev_get_drvdata(dev);
	bool value;
	int err;

	err = kstrtobool(buf, &value);
	if (err)
		return err;

	pfdev->profile_mode = value;

	return len;
}

static ssize_t busy_time_ns_show(struct device *dev,
				 struct device_attribute *attr, char *buf)
{
	struct panfrost_device *pfdev = dev_get_drvdata(dev);

	return sysfs_emit(buf, "%llu\n", panfrost_devfreq_get_busy_time_ns(pfdev));
}

static ssize_t gpu_utilization_show(struct device *dev,
				    struct device_attribute *attr, char *buf)
{
	struct panfrost_device *pfdev = dev_get_drvdata(dev);

	return sysfs_emit(buf, "%u\n", READ_ONCE(pfdev->pfdevfreq.last_util));
}

static ssize_t l2_retention_show(struct device *dev,
				 struct device_attribute *attr, char *buf)
{
	struct panfrost_device *pfdev = dev_get_drvdata(dev);

	return sysfs_emit(buf, "%d\n", READ_ONCE(pfdev->l2_retention));
}

static ssize_t l2_retention_store(struct device *dev,
				  struct device_attribute *attr,
				  const char *buf, size_t len)
{
	struct panfrost_device *pfdev = dev_get_drvdata(dev);
	bool value;
	int err;

	err = kstrtobool(buf, &value);
	if (err)
		return err;

	WRITE_ONCE(pfdev->l2_retention, value);
	if (!value && !pfdev->coherent) {
		panfrost_job_bump_cpu_write_epoch(pfdev);
		err = panfrost_gpu_clean_l2(pfdev, false);
		if (err)
			return err;
	}

	return len;
}

static ssize_t l2_clean_count_show(struct device *dev,
				   struct device_attribute *attr, char *buf)
{
	struct panfrost_device *pfdev = dev_get_drvdata(dev);

	return sysfs_emit(buf, "%lld\n", atomic64_read(&pfdev->l2_clean_count));
}

static ssize_t l2_start_no_inv_count_show(struct device *dev,
					  struct device_attribute *attr,
					  char *buf)
{
	struct panfrost_device *pfdev = dev_get_drvdata(dev);

	return sysfs_emit(buf, "%lld\n",
			  atomic64_read(&pfdev->l2_start_no_inv_count));
}

static ssize_t l2_end_no_flush_count_show(struct device *dev,
					  struct device_attribute *attr,
					  char *buf)
{
	struct panfrost_device *pfdev = dev_get_drvdata(dev);

	return sysfs_emit(buf, "%lld\n",
			  atomic64_read(&pfdev->l2_end_no_flush_count));
}

static ssize_t l2_range_inv_count_show(struct device *dev,
				       struct device_attribute *attr,
				       char *buf)
{
	struct panfrost_device *pfdev = dev_get_drvdata(dev);

	return sysfs_emit(buf, "%lld\n",
			  atomic64_read(&pfdev->l2_range_inv_count));
}

static DEVICE_ATTR_RW(profiling);
static DEVICE_ATTR_RO(busy_time_ns);
static DEVICE_ATTR_RO(gpu_utilization);
static DEVICE_ATTR_RW(l2_retention);
static DEVICE_ATTR_RO(l2_clean_count);
static DEVICE_ATTR_RO(l2_start_no_inv_count);
static DEVICE_ATTR_RO(l2_end_no_flush_count);
static DEVICE_ATTR_RO(l2_range_inv_count);

static struct attribute *panfrost_attrs[] = {
	&dev_attr_profiling.attr,
	&dev_attr_busy_time_ns.attr,
	&dev_attr_gpu_utilization.attr,
	&dev_attr_l2_retention.attr,
	&dev_attr_l2_clean_count.attr,
	&dev_attr_l2_start_no_inv_count.attr,
	&dev_attr_l2_end_no_flush_count.attr,
	&dev_attr_l2_range_inv_count.attr,
	NULL,
};

ATTRIBUTE_GROUPS(panfrost);

static const char * const default_supplies[] = { "mali", NULL };
static const struct panfrost_compatible default_data = {
	.num_supplies = ARRAY_SIZE(default_supplies) - 1,
	.supply_names = default_supplies,
	.num_pm_domains = 1,
	.pm_domain_names = NULL,
};

static const struct panfrost_compatible allwinner_h616_data = {
	.num_supplies = ARRAY_SIZE(default_supplies) - 1,
	.supply_names = default_supplies,
	.num_pm_domains = 1,
	.pm_features = BIT(GPU_PM_RT),
};

static const struct panfrost_compatible amlogic_data = {
	.num_supplies = ARRAY_SIZE(default_supplies) - 1,
	.supply_names = default_supplies,
	.vendor_quirk = panfrost_gpu_amlogic_quirk,
};

static const char * const mediatek_pm_domains[] = { "core0", "core1", "core2",
						    "core3", "core4" };

static const char * const legacy_supplies[] = { "mali", "sram", NULL };
static const struct panfrost_compatible mediatek_mt8183_data = {
	.num_supplies = ARRAY_SIZE(legacy_supplies) - 1,
	.supply_names = legacy_supplies,
	.num_pm_domains = 3,
	.pm_domain_names = mediatek_pm_domains,
};

static const struct panfrost_compatible mediatek_mt8183_b_data = {
	.num_supplies = ARRAY_SIZE(default_supplies) - 1,
	.supply_names = default_supplies,
	.num_pm_domains = 3,
	.pm_domain_names = mediatek_pm_domains,
	.pm_features = BIT(GPU_PM_CLK_DIS) | BIT(GPU_PM_VREG_OFF),
};

static const struct panfrost_compatible mediatek_mt8186_data = {
	.num_supplies = ARRAY_SIZE(default_supplies) - 1,
	.supply_names = default_supplies,
	.num_pm_domains = 2,
	.pm_domain_names = mediatek_pm_domains,
	.pm_features = BIT(GPU_PM_CLK_DIS) | BIT(GPU_PM_VREG_OFF),
};

static const struct panfrost_compatible mediatek_mt8188_data = {
	.num_supplies = ARRAY_SIZE(default_supplies) - 1,
	.supply_names = default_supplies,
	.num_pm_domains = 3,
	.pm_domain_names = mediatek_pm_domains,
	.pm_features = BIT(GPU_PM_CLK_DIS) | BIT(GPU_PM_VREG_OFF),
	.gpu_quirks = BIT(GPU_QUIRK_FORCE_AARCH64_PGTABLE),
};

static const struct panfrost_compatible mediatek_mt8192_data = {
	.num_supplies = ARRAY_SIZE(default_supplies) - 1,
	.supply_names = default_supplies,
	.num_pm_domains = 5,
	.pm_domain_names = mediatek_pm_domains,
	.pm_features = BIT(GPU_PM_CLK_DIS) | BIT(GPU_PM_VREG_OFF),
	.gpu_quirks = BIT(GPU_QUIRK_FORCE_AARCH64_PGTABLE),
};

static const struct panfrost_compatible mediatek_mt6789_data = {
	.num_supplies = ARRAY_SIZE(default_supplies) - 1,
	.supply_names = default_supplies,
	.num_pm_domains = 2,
	.pm_domain_names = mediatek_pm_domains,
	.pm_features = BIT(GPU_PM_RT_OPP_OFF),
	.gpu_quirks = BIT(GPU_QUIRK_FORCE_AARCH64_PGTABLE),
	.vendor_init = panfrost_mt6789_init,
	.pre_reset_quirk = panfrost_mt6789_quirk,
	.vendor_rails_init = panfrost_mt6789_rails_init,
};

static const struct panfrost_compatible mediatek_mt8370_data = {
	.num_supplies = ARRAY_SIZE(default_supplies) - 1,
	.supply_names = default_supplies,
	.num_pm_domains = 2,
	.pm_domain_names = mediatek_pm_domains,
	.pm_features = BIT(GPU_PM_CLK_DIS) | BIT(GPU_PM_VREG_OFF),
	.gpu_quirks = BIT(GPU_QUIRK_FORCE_AARCH64_PGTABLE),
};

static const struct of_device_id dt_match[] = {

	{ .compatible = "amlogic,meson-gxm-mali",
	  .data = &amlogic_data, },
	{ .compatible = "amlogic,meson-g12a-mali",
	  .data = &amlogic_data, },
	{ .compatible = "arm,mali-t604", .data = &default_data, },
	{ .compatible = "arm,mali-t624", .data = &default_data, },
	{ .compatible = "arm,mali-t628", .data = &default_data, },
	{ .compatible = "arm,mali-t720", .data = &default_data, },
	{ .compatible = "arm,mali-t760", .data = &default_data, },
	{ .compatible = "arm,mali-t820", .data = &default_data, },
	{ .compatible = "arm,mali-t830", .data = &default_data, },
	{ .compatible = "arm,mali-t860", .data = &default_data, },
	{ .compatible = "arm,mali-t880", .data = &default_data, },
	{ .compatible = "arm,mali-bifrost", .data = &default_data, },
	{ .compatible = "arm,mali-valhall-jm", .data = &default_data, },
	{ .compatible = "mediatek,mt6789-mali", .data = &mediatek_mt6789_data },
	{ .compatible = "mediatek,mt8183-mali", .data = &mediatek_mt8183_data },
	{ .compatible = "mediatek,mt8183b-mali", .data = &mediatek_mt8183_b_data },
	{ .compatible = "mediatek,mt8186-mali", .data = &mediatek_mt8186_data },
	{ .compatible = "mediatek,mt8188-mali", .data = &mediatek_mt8188_data },
	{ .compatible = "mediatek,mt8192-mali", .data = &mediatek_mt8192_data },
	{ .compatible = "mediatek,mt8370-mali", .data = &mediatek_mt8370_data },
	{ .compatible = "allwinner,sun50i-h616-mali", .data = &allwinner_h616_data },
	{}
};
MODULE_DEVICE_TABLE(of, dt_match);

static struct platform_driver panfrost_driver = {
	.probe		= panfrost_probe,
	.remove		= panfrost_remove,
	.driver		= {
		.name	= "panfrost",
		.pm	= pm_ptr(&panfrost_pm_ops),
		.of_match_table = dt_match,
		.dev_groups = panfrost_groups,
	},
};
module_platform_driver(panfrost_driver);

MODULE_AUTHOR("Panfrost Project Developers");
MODULE_DESCRIPTION("Panfrost DRM Driver");
MODULE_LICENSE("GPL v2");
MODULE_SOFTDEP("pre: governor_simpleondemand");
