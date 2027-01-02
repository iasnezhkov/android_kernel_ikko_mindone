/* SPDX-License-Identifier: GPL-2.0 */
/* SPDX-FileCopyrightText: 2026 The LineageOS Project */
static void reset_counters(void)
{
	g_wmb_calls = 0;
	g_epoch_bumps = 0;
	g_l2_clean_calls = 0;
	g_mmu_op_calls = 0;
	g_mmu_op_rc = 0;
	g_mmu_last_as = -1;
	g_mmu_last_iova = 0;
	g_mmu_last_size = 0;
	g_mmu_last_op = 0;
	g_dma_dev_syncs = 0;
	g_dma_cpu_syncs = 0;
}

int main(void)
{
	struct device dev = { .rpm_active = 1 };
	struct panfrost_compatible comp = { .gpu_quirks = BIT(GPU_QUIRK_FORCE_AARCH64_PGTABLE) };
	struct panfrost_device pfdev = { .dev = &dev, .comp = &comp };
	struct drm_device ddev = { .dev_private = &pfdev };
	struct panfrost_mmu mmu = { .as = 2 };
	struct panfrost_mmu other_mmu = { .as = 3 };
	struct panfrost_file_priv priv = { .mmu = &mmu };
	struct drm_file file = { .driver_priv = &priv };
	struct dma_resv resv = { 0 };
	struct sg_table sgt = { .sgl = { { .addr = 0x80000000ULL, .len = 131072 } }, .nents = 1 };
	struct panfrost_gem_object bo = {
		.base = {
			.base = {
				.size = 131072,
				.resv = &resv,
				.handle_count = 1,
				.refcnt = 1,
			},
			.map_wc = false,
			.madv = 0,
			.sgt = &sgt,
		},
	};
	struct panfrost_gem_mapping map1 = { .mmu = &mmu, .mmnode = { .start = 0x100 }, .active = true };
	struct panfrost_gem_mapping map2 = { .mmu = &other_mmu, .mmnode = { .start = 0x200 }, .active = true };

	INIT_LIST_HEAD(&bo.mappings.list);
	list_add_tail(&map1.node, &bo.mappings.list);
	g_lookup_table[1] = &bo.base.base;

	assert(!panfrost_supports_gpu_uncached(&pfdev));
	allow_gpu_uncached = true;
	assert(panfrost_supports_gpu_uncached(&pfdev));
	comp.gpu_quirks = 0;
	assert(!panfrost_supports_gpu_uncached(&pfdev));
	comp.gpu_quirks = BIT(GPU_QUIRK_FORCE_AARCH64_PGTABLE);
	allow_gpu_uncached = false;

	reset_counters();
	assert(panfrost_mmu_flush_mem_range(&pfdev, &mmu, 0x100000, 0));
	assert(g_mmu_op_calls == 0 && dev.rpm_usage == 0);

	mmu.as = -1;
	assert(!panfrost_mmu_flush_mem_range(&pfdev, &mmu, 0x100000, 4096));
	assert(g_mmu_op_calls == 0 && dev.rpm_usage == 0);
	mmu.as = 2;

	dev.rpm_active = 0;
	assert(!panfrost_mmu_flush_mem_range(&pfdev, &mmu, 0x100000, 4096));
	assert(g_mmu_op_calls == 0 && dev.rpm_usage == 0);
	dev.rpm_active = 1;

	pfdev.reset.pending.v = 1;
	assert(!panfrost_mmu_flush_mem_range(&pfdev, &mmu, 0x100000, 4096));
	assert(g_mmu_op_calls == 0 && dev.rpm_usage == 0 && dev.rpm_mark_busy_calls == 1);
	pfdev.reset.pending.v = 0;

	pfdev.as_fault_busy_mask = BIT(mmu.as);
	assert(!panfrost_mmu_flush_mem_range(&pfdev, &mmu, 0x100000, 4096));
	assert(g_mmu_op_calls == 0 && dev.rpm_usage == 0);
	pfdev.as_fault_busy_mask = BIT(other_mmu.as);
	assert(panfrost_mmu_flush_mem_range(&pfdev, &mmu, 0x100000, 4096));
	assert(g_mmu_op_calls == 1 && dev.rpm_usage == 0);
	pfdev.as_fault_busy_mask = 0;
	reset_counters();

	g_mmu_op_rc = -ETIMEDOUT;
	assert(!panfrost_mmu_flush_mem_range(&pfdev, &mmu, 0x100000, 4096));
	assert(g_mmu_op_calls == 1 && dev.rpm_usage == 0);
	g_mmu_op_rc = 0;

	reset_counters();
	struct drm_panfrost_bo_sync_op op_range = {
		.handle = 1,
		.type = PANFROST_BO_SYNC_GPU_L2_RANGE_INV,
		.offset = 100,
		.size = 100,
	};
	struct drm_panfrost_sync_bo args = {
		.ops = (uintptr_t)&op_range,
		.op_count = 1,
		.pad = 0,
	};
	assert(panfrost_ioctl_sync_bo(&ddev, &args, &file) == 0);
	assert(args.pad == PANFROST_SYNC_BO_OUT_GPU_RANGE_FLUSHED);
	assert(g_mmu_op_calls == 1 && g_mmu_last_op == AS_COMMAND_FLUSH_MEM);
	assert(g_mmu_last_as == 2 && g_mmu_last_iova == (0x100ULL << 12) + 64 && g_mmu_last_size == 192);
	assert(g_epoch_bumps == 0 && g_wmb_calls == 0 && atomic64_read(&pfdev.l2_range_inv_count) == 1);
	assert(bo.base.base.refcnt == 1 && dev.rpm_usage == 0 && !pfdev.as_lock.locked && !bo.mappings.lock.locked);

	assert(panfrost_ioctl_sync_bo(&ddev, &args, &file) == -EINVAL);

	reset_counters();
	bo.base.map_wc = true;
	args.pad = 0;
	assert(panfrost_ioctl_sync_bo(&ddev, &args, &file) == 0);
	assert(args.pad == PANFROST_SYNC_BO_OUT_GPU_RANGE_FLUSHED);
	assert(g_wmb_calls == 1 && g_mmu_op_calls == 1 && g_epoch_bumps == 0);

	reset_counters();
	sync_range_flush_max_kb = 0;
	args.pad = 0;
	assert(panfrost_ioctl_sync_bo(&ddev, &args, &file) == 0);
	assert(args.pad == 0 && g_wmb_calls == 1 && g_mmu_op_calls == 0 && g_epoch_bumps == 1);
	sync_range_flush_max_kb = 64;
	bo.base.map_wc = false;

	reset_counters();
	op_range.offset = 0;
	op_range.size = 65537;
	args.pad = 0;
	assert(panfrost_ioctl_sync_bo(&ddev, &args, &file) == 0);
	assert(args.pad == 0 && g_mmu_op_calls == 0 && g_epoch_bumps == 1);
	op_range.size = 100;

	reset_counters();
	bo.is_exported = true;
	args.pad = 0;
	assert(panfrost_ioctl_sync_bo(&ddev, &args, &file) == 0);
	assert(args.pad == 0 && g_mmu_op_calls == 0 && g_epoch_bumps == 1);
	bo.is_exported = false;

	reset_counters();
	bo.base.base.dma_buf = (void *)0x1;
	args.pad = 0;
	assert(panfrost_ioctl_sync_bo(&ddev, &args, &file) == 0);
	assert(args.pad == 0 && g_mmu_op_calls == 0 && g_epoch_bumps == 1);
	bo.base.base.dma_buf = NULL;

	reset_counters();
	bo.base.base.handle_count = 2;
	args.pad = 0;
	assert(panfrost_ioctl_sync_bo(&ddev, &args, &file) == 0);
	assert(args.pad == 0 && g_mmu_op_calls == 0 && g_epoch_bumps == 1);
	bo.base.base.handle_count = 1;

	reset_counters();
	list_add_tail(&map2.node, &bo.mappings.list);
	args.pad = 0;
	assert(panfrost_ioctl_sync_bo(&ddev, &args, &file) == 0);
	assert(args.pad == 0 && g_mmu_op_calls == 0 && g_epoch_bumps == 1);
	INIT_LIST_HEAD(&bo.mappings.list);
	list_add_tail(&map1.node, &bo.mappings.list);

	reset_counters();
	map1.active = false;
	args.pad = 0;
	assert(panfrost_ioctl_sync_bo(&ddev, &args, &file) == 0);
	assert(args.pad == 0 && g_mmu_op_calls == 0 && g_epoch_bumps == 1);
	map1.active = true;

	reset_counters();
	struct drm_panfrost_bo_sync_op op_legacy = {
		.handle = 1,
		.type = PANFROST_BO_SYNC_CPU_CACHE_FLUSH,
		.offset = 0,
		.size = 4096,
	};
	args.ops = (uintptr_t)&op_legacy;
	args.op_count = 1;
	args.pad = 0;
	assert(panfrost_ioctl_sync_bo(&ddev, &args, &file) == 0);
	assert(args.pad == 0 && g_dma_dev_syncs == 1 && g_mmu_op_calls == 1 && g_epoch_bumps == 0);
	assert(panfrost_ioctl_sync_bo(&ddev, &args, &file) == 0);
	assert(args.pad == 0 && g_mmu_op_calls == 2 && g_epoch_bumps == 0);

	reset_counters();
	struct drm_panfrost_bo_sync_op mixed[2] = {
		{ .handle = 1, .type = PANFROST_BO_SYNC_GPU_L2_RANGE_INV, .offset = 0, .size = 64 },
		{ .handle = 1, .type = PANFROST_BO_SYNC_CPU_CACHE_FLUSH_AND_INVALIDATE, .offset = 0, .size = 64 },
	};
	args.ops = (uintptr_t)mixed;
	args.op_count = 2;
	args.pad = 0;
	assert(panfrost_ioctl_sync_bo(&ddev, &args, &file) == 0);
	assert(args.pad == 0 && g_mmu_op_calls == 1 && g_l2_clean_calls == 1 && g_epoch_bumps == 1);

	reset_counters();
	dev.rpm_mark_busy_calls = 0;
	struct drm_panfrost_bo_sync_op batch4[4] = {
		{ .handle = 1, .type = PANFROST_BO_SYNC_GPU_L2_RANGE_INV, .offset = 0, .size = 64 },
		{ .handle = 1, .type = PANFROST_BO_SYNC_GPU_L2_RANGE_INV, .offset = 128, .size = 64 },
		{ .handle = 1, .type = PANFROST_BO_SYNC_GPU_L2_RANGE_INV, .offset = 256, .size = 64 },
		{ .handle = 1, .type = PANFROST_BO_SYNC_GPU_L2_RANGE_INV, .offset = 384, .size = 64 },
	};
	args.ops = (uintptr_t)batch4;
	args.op_count = 4;
	args.pad = 0;
	assert(panfrost_ioctl_sync_bo(&ddev, &args, &file) == 0);
	assert(args.pad == PANFROST_SYNC_BO_OUT_GPU_RANGE_FLUSHED && g_mmu_op_calls == 4 &&
	       dev.rpm_mark_busy_calls == 1 && dev.rpm_usage == 0 && g_epoch_bumps == 0);

	reset_counters();
	dev.rpm_mark_busy_calls = 0;
	mmu.as = -1;
	args.ops = (uintptr_t)batch4;
	args.op_count = 2;
	args.pad = 0;
	assert(panfrost_ioctl_sync_bo(&ddev, &args, &file) == 0);
	assert(args.pad == 0 && g_mmu_op_calls == 0 && dev.rpm_mark_busy_calls == 0 &&
	       dev.rpm_usage == 0 && g_epoch_bumps == 2);
	mmu.as = 2;

	reset_counters();
	dev.rpm_mark_busy_calls = 0;
	struct drm_panfrost_bo_sync_op err_handle[2] = {
		{ .handle = 1, .type = PANFROST_BO_SYNC_GPU_L2_RANGE_INV, .offset = 0, .size = 64 },
		{ .handle = 7, .type = PANFROST_BO_SYNC_GPU_L2_RANGE_INV, .offset = 0, .size = 64 },
	};
	args.ops = (uintptr_t)err_handle;
	args.op_count = 2;
	args.pad = 0;
	assert(panfrost_ioctl_sync_bo(&ddev, &args, &file) == -ENOENT);
	assert(g_mmu_op_calls == 1 && dev.rpm_mark_busy_calls == 1 && dev.rpm_usage == 0);

	reset_counters();
	dev.rpm_mark_busy_calls = 0;
	struct drm_panfrost_bo_sync_op err_bounds[2] = {
		{ .handle = 1, .type = PANFROST_BO_SYNC_GPU_L2_RANGE_INV, .offset = 0, .size = 64 },
		{ .handle = 1, .type = PANFROST_BO_SYNC_GPU_L2_RANGE_INV, .offset = 131000, .size = 1000 },
	};
	args.ops = (uintptr_t)err_bounds;
	args.op_count = 2;
	args.pad = 0;
	assert(panfrost_ioctl_sync_bo(&ddev, &args, &file) == -EINVAL);
	assert(g_mmu_op_calls == 1 && dev.rpm_mark_busy_calls == 1 && dev.rpm_usage == 0);

	op_range.offset = 131000;
	op_range.size = 1000;
	args.ops = (uintptr_t)&op_range;
	args.op_count = 1;
	args.pad = 0;
	assert(panfrost_ioctl_sync_bo(&ddev, &args, &file) == -EINVAL);

	op_range.offset = 0;
	op_range.size = 64;
	op_range.type = 99;
	assert(panfrost_ioctl_sync_bo(&ddev, &args, &file) == -EINVAL);

	return 0;
}
