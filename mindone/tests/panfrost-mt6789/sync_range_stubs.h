/* SPDX-License-Identifier: GPL-2.0 */
/* SPDX-FileCopyrightText: 2026 The LineageOS Project */
#include <assert.h>
#include <errno.h>
#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

typedef uint32_t u32;
typedef int32_t s32;
typedef uint64_t u64;
typedef int64_t s64;
typedef uint32_t __u32;
typedef uint64_t __u64;
typedef uint64_t dma_addr_t;

#define BIT(nr) (1UL << (nr))
#define PAGE_SHIFT 12
#define SZ_1K 1024U
#define SZ_1M (1024U * 1024U)
#define ARRAY_SIZE(a) (sizeof(a) / sizeof((a)[0]))
#define READ_ONCE(x) (x)
#define GFP_KERNEL 0
#define AS_COMMAND_FLUSH_MEM 5U
#define GPU_QUIRK_FORCE_AARCH64_PGTABLE 0

#define check_add_overflow(a, b, d) __builtin_add_overflow(a, b, d)
#define round_down(x, y) ((x) & ~((size_t)(y) - 1))
#define round_up(x, y) (((x) + ((size_t)(y) - 1)) & ~((size_t)(y) - 1))
#define min(a, b) ((a) < (b) ? (a) : (b))
#define max(a, b) ((a) > (b) ? (a) : (b))

static inline size_t cache_line_size(void) { return 64; }

typedef struct { int v; } atomic_t;
typedef struct { s64 v; } atomic64_t;
static inline int atomic_read(const atomic_t *a) { return a->v; }
static inline void atomic64_inc(atomic64_t *a) { ++a->v; }
static inline s64 atomic64_read(const atomic64_t *a) { return a->v; }

typedef struct { int locked; } spinlock_t;
typedef struct { int locked; } mutex_t;
#define spin_lock(l) do { assert(!(l)->locked); (l)->locked = 1; } while (0)
#define spin_unlock(l) do { assert((l)->locked); (l)->locked = 0; } while (0)
#define mutex_lock(l) do { assert(!(l)->locked); (l)->locked = 1; } while (0)
#define mutex_unlock(l) do { assert((l)->locked); (l)->locked = 0; } while (0)

struct list_head {
	struct list_head *next, *prev;
};

static inline void INIT_LIST_HEAD(struct list_head *h) { h->next = h; h->prev = h; }
static inline void list_add_tail(struct list_head *n, struct list_head *h)
{
	n->next = h;
	n->prev = h->prev;
	h->prev->next = n;
	h->prev = n;
}
static inline bool list_is_singular(const struct list_head *h)
{
	return h->next != h && h->next == h->prev;
}
#define list_first_entry(ptr, type, member) \
	((type *)((char *)((ptr)->next) - offsetof(type, member)))

struct device {
	int rpm_active;
	int rpm_usage;
	int rpm_mark_busy_calls;
};

static int g_wmb_calls;
static int g_epoch_bumps;
static int g_l2_clean_calls;
static int g_mmu_op_calls;
static int g_mmu_op_rc;
static int g_mmu_last_as;
static u64 g_mmu_last_iova;
static u64 g_mmu_last_size;
static u32 g_mmu_last_op;
static int g_dma_dev_syncs;
static int g_dma_cpu_syncs;

static inline void smp_mb(void) {}
static inline void wmb(void) { g_wmb_calls++; }

static inline int pm_runtime_get_if_active(struct device *dev)
{
	if (!dev->rpm_active)
		return 0;
	dev->rpm_usage++;
	return 1;
}

static inline void pm_runtime_mark_last_busy(struct device *dev)
{
	dev->rpm_mark_busy_calls++;
}

static inline void pm_runtime_put_autosuspend(struct device *dev)
{
	assert(dev->rpm_usage > 0);
	dev->rpm_usage--;
}

struct panfrost_compatible {
	unsigned long gpu_quirks;
};

struct panfrost_device {
	struct device *dev;
	const struct panfrost_compatible *comp;
	bool coherent;
	spinlock_t as_lock;
	unsigned long as_fault_busy_mask;
	atomic64_t l2_range_inv_count;
	struct {
		atomic_t pending;
	} reset;
};

struct panfrost_mmu {
	int as;
};

struct panfrost_file_priv {
	struct panfrost_mmu *mmu;
};

struct drm_device {
	void *dev_private;
};

struct drm_file {
	void *driver_priv;
};

struct dma_resv {
	int locked;
};

static inline int dma_resv_lock_interruptible(struct dma_resv *r, void *ctx)
{
	(void)ctx;
	assert(!r->locked);
	r->locked = 1;
	return 0;
}

static inline void dma_resv_unlock(struct dma_resv *r)
{
	assert(r->locked);
	r->locked = 0;
}

struct scatterlist {
	dma_addr_t addr;
	size_t len;
};

struct sg_table {
	struct scatterlist sgl[2];
	unsigned int nents;
};

#define for_each_sgtable_dma_sg(sgt, sg, i) \
	for ((i) = 0, (sg) = &(sgt)->sgl[0]; (i) < (sgt)->nents; (i)++, (sg) = &(sgt)->sgl[i])
#define sg_dma_len(sg) ((sg)->len)
#define sg_dma_address(sg) ((sg)->addr)

enum dma_data_direction { DMA_TO_DEVICE = 1, DMA_FROM_DEVICE = 2 };

static inline void dma_sync_sgtable_for_device(struct device *d, struct sg_table *s, enum dma_data_direction dir)
{
	(void)d; (void)s; (void)dir;
	g_dma_dev_syncs++;
}
static inline void dma_sync_sgtable_for_cpu(struct device *d, struct sg_table *s, enum dma_data_direction dir)
{
	(void)d; (void)s; (void)dir;
	g_dma_cpu_syncs++;
}
static inline void dma_sync_single_for_device(struct device *d, dma_addr_t a, size_t l, enum dma_data_direction dir)
{
	(void)d; (void)a; (void)l; (void)dir;
	g_dma_dev_syncs++;
}
static inline void dma_sync_single_for_cpu(struct device *d, dma_addr_t a, size_t l, enum dma_data_direction dir)
{
	(void)d; (void)a; (void)l; (void)dir;
	g_dma_cpu_syncs++;
}

struct drm_gem_object {
	size_t size;
	struct dma_resv *resv;
	void *dma_buf;
	void *import_attach;
	unsigned int handle_count;
	int refcnt;
};

struct drm_gem_shmem_object {
	struct drm_gem_object base;
	bool map_wc;
	int madv;
	struct sg_table *sgt;
};

struct drm_mm_node {
	u64 start;
};

struct panfrost_gem_mapping {
	struct list_head node;
	struct panfrost_mmu *mmu;
	struct drm_mm_node mmnode;
	bool active;
};

struct panfrost_gem_object {
	struct drm_gem_shmem_object base;
	bool is_heap;
	bool gpu_uncached;
	bool is_exported;
	struct {
		mutex_t lock;
		struct list_head list;
	} mappings;
};

static inline struct panfrost_gem_object *to_panfrost_bo(struct drm_gem_object *obj)
{
	return (struct panfrost_gem_object *)obj;
}

static inline bool drm_gem_is_imported(const struct drm_gem_object *obj)
{
	return obj->import_attach != NULL;
}

static inline void drm_gem_object_put(struct drm_gem_object *obj)
{
	assert(obj->refcnt > 0);
	obj->refcnt--;
}

static inline struct sg_table *drm_gem_shmem_get_pages_sgt(struct drm_gem_shmem_object *shmem)
{
	return shmem->sgt;
}

static inline bool IS_ERR(const void *p) { return p == NULL; }
static inline long PTR_ERR(const void *p) { (void)p; return -ENOMEM; }

static inline void *u64_to_user_ptr(u64 p) { return (void *)(uintptr_t)p; }
static inline unsigned long copy_from_user(void *dst, const void *src, unsigned long n)
{
	if (!src)
		return n;
	memcpy(dst, src, n);
	return 0;
}
static inline void *kvmalloc_array(size_t n, size_t sz, int gfp) { (void)gfp; return calloc(n, sz); }
static inline void kvfree(void *p) { free(p); }

static struct drm_gem_object *g_lookup_table[8];
static struct drm_gem_object *drm_gem_object_lookup(struct drm_file *f, u32 handle)
{
	(void)f;
	if (handle == 0 || handle >= ARRAY_SIZE(g_lookup_table) || !g_lookup_table[handle])
		return NULL;
	g_lookup_table[handle]->refcnt++;
	return g_lookup_table[handle];
}

static int mmu_hw_do_operation_locked(struct panfrost_device *pfdev, int as_nr,
				      u64 iova, u64 size, u32 op)
{
	assert(pfdev->as_lock.locked);
	g_mmu_op_calls++;
	g_mmu_last_as = as_nr;
	g_mmu_last_iova = iova;
	g_mmu_last_size = size;
	g_mmu_last_op = op;
	return g_mmu_op_rc;
}

static void panfrost_job_bump_cpu_write_epoch(struct panfrost_device *pfdev)
{
	(void)pfdev;
	g_epoch_bumps++;
}

static int panfrost_gpu_clean_l2(struct panfrost_device *pfdev, bool force)
{
	(void)pfdev; (void)force;
	g_l2_clean_calls++;
	return 0;
}

static unsigned int sync_range_flush_max_kb = 64;
static bool allow_gpu_uncached;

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
