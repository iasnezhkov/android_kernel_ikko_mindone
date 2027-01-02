// SPDX-License-Identifier: GPL-2.0
/* Copyright (C) 2026 The LineageOS Project */
#ifndef _MINDONE_CAM_V4L2_STUBS_H
#define _MINDONE_CAM_V4L2_STUBS_H

#include <assert.h>
#include <errno.h>
#include <limits.h>
#include <stdarg.h>
#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

typedef uint8_t u8;
typedef uint16_t u16;
typedef uint32_t u32;
typedef uint64_t u64;
typedef int8_t s8;
typedef int16_t s16;
typedef int32_t s32;
typedef int64_t s64;
typedef uint64_t dma_addr_t;
typedef s64 ktime_t;

#define __iomem
#define __user
#define THIS_MODULE NULL
#define module_param(name, type, perm)
#define MODULE_PARM_DESC(name, desc)
#define GFP_KERNEL 0
#define BIT(nr) (1UL << (nr))
#define ARRAY_SIZE(a) (sizeof(a) / sizeof((a)[0]))
#define READ_ONCE(x) (x)
#define WRITE_ONCE(x, v) ((x) = (v))
#define smp_wmb() do { } while (0)
#define container_of(ptr, type, member) \
	((type *)((char *)(ptr) - offsetof(type, member)))
#define ALIGN(x, a) (((x) + ((a) - 1)) & ~((a) - 1))
#define DIV_ROUND_UP(n, d) (((n) + (d) - 1) / (d))
#define round_up(x, y) ((((x) - 1U) | ((y) - 1U)) + 1U)
#define min_t(t, a, b) ((t)(a) < (t)(b) ? (t)(a) : (t)(b))
#define max_t(t, a, b) ((t)(a) > (t)(b) ? (t)(a) : (t)(b))
#define clamp(v, lo, hi) ((v) < (lo) ? (lo) : ((v) > (hi) ? (hi) : (v)))
#define clamp_t(t, v, lo, hi) clamp((t)(v), (t)(lo), (t)(hi))
#define lower_32_bits(n) ((u32)((n) & 0xffffffffULL))
#define DMA_BIT_MASK(n) (((n) == 64) ? ~0ULL : ((1ULL << (n)) - 1ULL))
#define v4l2_fourcc(a, b, c, d) \
	((u32)(a) | ((u32)(b) << 8) | ((u32)(c) << 16) | ((u32)(d) << 24))

static inline u64 div_u64(u64 dividend, u32 divisor)
{
	assert(divisor != 0);
	return dividend / divisor;
}

static inline u64 div64_u64(u64 dividend, u64 divisor)
{
	assert(divisor != 0);
	return dividend / divisor;
}

static inline void *ERR_PTR(long error) { return (void *)(intptr_t)error; }
static inline long PTR_ERR(const void *ptr) { return (long)(intptr_t)ptr; }
static inline bool IS_ERR(const void *ptr) { return (uintptr_t)ptr >= (uintptr_t)-4095L; }
static inline bool IS_ERR_OR_NULL(const void *ptr) { return !ptr || IS_ERR(ptr); }

static inline size_t strscpy(char *dst, const char *src, size_t size)
{
	size_t n;

	if (!size)
		return 0;
	n = strlen(src);
	if (n >= size)
		n = size - 1;
	memcpy(dst, src, n);
	dst[n] = '\0';
	return n;
}

static inline u16 get_unaligned_be16(const void *p)
{
	const u8 *b = (const u8 *)p;

	return ((u16)b[0] << 8) | b[1];
}

static inline void put_unaligned_be16(u16 val, void *p)
{
	u8 *b = (u8 *)p;

	b[0] = (u8)(val >> 8);
	b[1] = (u8)(val & 0xff);
}

#ifndef ENOTTY
#define ENOTTY 25
#endif
#ifndef EPROBE_DEFER
#define EPROBE_DEFER 517
#endif
#ifndef ENODATA
#define ENODATA 61
#endif
#ifndef EBADMSG
#define EBADMSG 74
#endif

struct list_head {
	struct list_head *next, *prev;
};

static inline void INIT_LIST_HEAD(struct list_head *list)
{
	list->next = list;
	list->prev = list;
}

static inline int list_empty(const struct list_head *head)
{
	return head->next == head;
}

static inline void list_add(struct list_head *n, struct list_head *head)
{
	head->next->prev = n;
	n->next = head->next;
	n->prev = head;
	head->next = n;
}

static inline void list_add_tail(struct list_head *n, struct list_head *head)
{
	head->prev->next = n;
	n->next = head;
	n->prev = head->prev;
	head->prev = n;
}

static inline void list_del(struct list_head *entry)
{
	entry->prev->next = entry->next;
	entry->next->prev = entry->prev;
	entry->next = NULL;
	entry->prev = NULL;
}

#define list_first_entry(ptr, type, member) \
	container_of((ptr)->next, type, member)
#define list_entry(ptr, type, member) \
	container_of(ptr, type, member)
#define list_for_each_entry_safe(pos, n, head, member) \
	for (pos = list_entry((head)->next, __typeof__(*pos), member), \
	     n = list_entry(pos->member.next, __typeof__(*pos), member); \
	     &pos->member != (head); \
	     pos = n, n = list_entry(n->member.next, __typeof__(*n), member))

struct mutex {
	int locked;
};

static inline void mutex_init(struct mutex *m) { m->locked = 0; }
static inline void mutex_lock(struct mutex *m) { assert(!m->locked); m->locked = 1; }
static inline void mutex_unlock(struct mutex *m) { assert(m->locked); m->locked = 0; }

typedef struct {
	int locked;
} spinlock_t;

static inline void spin_lock_init(spinlock_t *s) { s->locked = 0; }
#define spin_lock_irqsave(s, f) do { (void)(f); assert(!(s)->locked); (s)->locked = 1; } while (0)
#define spin_unlock_irqrestore(s, f) do { (void)(f); assert((s)->locked); (s)->locked = 0; } while (0)

static u64 stub_mono_ns = 1000000000ULL;
static u64 stub_boot_ns = 90000000000ULL;

static inline u64 ktime_get_ns(void) { return stub_mono_ns; }
static inline u64 ktime_get_boottime_ns(void) { return stub_boot_ns; }
static inline ktime_t ktime_get(void) { return (ktime_t)stub_mono_ns; }
static inline ktime_t ns_to_ktime(u64 ns) { return (ktime_t)ns; }
static inline ktime_t ktime_add_ns(ktime_t kt, u64 ns) { return kt + (ktime_t)ns; }
static inline bool ktime_before(ktime_t cmp1, ktime_t cmp2) { return cmp1 < cmp2; }

static int stub_msleep_calls;
static unsigned int stub_msleep_last_ms;
static unsigned int stub_msleep_total_ms;
static int stub_usleep_calls;
static unsigned long stub_usleep_total_us;
static unsigned long stub_usleep_last_us;

static inline void usleep_range(unsigned long min_us, unsigned long max_us)
{
	(void)max_us;
	stub_usleep_calls++;
	stub_usleep_last_us = min_us;
	stub_usleep_total_us += min_us;
	stub_mono_ns += (u64)min_us * 1000ULL;
	stub_boot_ns += (u64)min_us * 1000ULL;
}

static inline void msleep(unsigned int msecs)
{
	stub_msleep_calls++;
	stub_msleep_last_ms = msecs;
	stub_msleep_total_ms += msecs;
	stub_mono_ns += (u64)msecs * 1000000ULL;
	stub_boot_ns += (u64)msecs * 1000000ULL;
}

struct kobject { int unused; };
struct device_node { const char *name; int available; void *target; };
struct fwnode_handle { struct device_node *np; };
struct device {
	const char *init_name;
	void *drvdata;
	struct device_node *of_node;
	struct kobject kobj;
	int pm_enabled;
	int pm_usage;
	int pm_active;
	int pm_autosuspend_ms;
	int pm_fail_rc;
	int (*pm_runtime_suspend_cb)(struct device *dev);
	int refcount;
};
struct file;
#if !defined(__linux__)
typedef long long loff_t;
#endif
struct attribute { const char *name; };
struct device_attribute { struct attribute attr; };
struct bin_attribute {
	struct attribute attr;
	size_t size;
	ssize_t (*read)(struct file *, struct kobject *, const struct bin_attribute *,
			char *, loff_t, size_t);
};
struct attribute_group {
	struct attribute **attrs;
	const struct bin_attribute *const *bin_attrs;
};

#define kobj_to_dev(k) container_of((k), struct device, kobj)
#define DEVICE_ATTR_RO(n) struct device_attribute dev_attr_##n = { .attr = { .name = #n } }
#define DEVICE_ATTR_RW(n) struct device_attribute dev_attr_##n = { .attr = { .name = #n } }
#define BIN_ATTR_RO(n, s) struct bin_attribute bin_attr_##n = { .attr = { .name = #n }, .size = (s), .read = n##_read }

struct dev_pm_ops {
	int (*suspend)(struct device *dev);
	int (*resume)(struct device *dev);
	int (*runtime_suspend)(struct device *dev);
	int (*runtime_resume)(struct device *dev);
	int (*runtime_idle)(struct device *dev);
};
#define SET_SYSTEM_SLEEP_PM_OPS(s, r) .suspend = s, .resume = r,
#define SET_RUNTIME_PM_OPS(s, r, i) .runtime_suspend = s, .runtime_resume = r, .runtime_idle = i,
struct device_link { struct device *consumer; struct device *supplier; };
#define DL_FLAG_STATELESS BIT(0)
static inline struct device_link *device_link_add(struct device *consumer,
						  struct device *supplier,
						  u32 flags)
{
	(void)consumer; (void)supplier; (void)flags;
	return (struct device_link *)0x1;
}
static inline void device_link_remove(struct device *consumer,
				      struct device *supplier)
{
	(void)consumer; (void)supplier;
}

static inline const char *dev_name(const struct device *dev)
{
	return dev->init_name ? dev->init_name : "stub-dev";
}

static inline void *dev_get_drvdata(const struct device *dev) { return dev->drvdata; }
static inline void dev_set_drvdata(struct device *dev, void *d) { dev->drvdata = d; }
static inline struct fwnode_handle *dev_fwnode(struct device *dev) { (void)dev; return NULL; }
static inline struct fwnode_handle *of_fwnode_handle(struct device_node *np) { (void)np; return NULL; }
static inline void of_node_put(struct device_node *np) { (void)np; }
static inline void fwnode_handle_put(struct fwnode_handle *f) { (void)f; }
static inline bool of_device_is_available(const struct device_node *np) { return np && np->available; }
static inline void put_device(struct device *dev) { if (dev) dev->refcount--; }

static ssize_t sysfs_emit(char *buf, const char *fmt, ...)
{
	va_list ap;
	int n;

	va_start(ap, fmt);
	n = vsnprintf(buf, 4096, fmt, ap);
	va_end(ap);
	return n;
}

#define dev_err(d, fmt, ...) do { (void)(d); } while (0)
#define dev_warn(d, fmt, ...) do { (void)(d); } while (0)
#define dev_warn_ratelimited(d, fmt, ...) do { (void)(d); if (0) printf(fmt, ##__VA_ARGS__); } while (0)
#define dev_info(d, fmt, ...) do { (void)(d); } while (0)
#define dev_dbg(d, fmt, ...) do { (void)(d); } while (0)

static void *stub_allocs[256];
static int stub_alloc_n;

static inline void *kmalloc(size_t size, int gfp)
{
	(void)gfp;
	return malloc(size);
}

static inline void kfree(const void *p)
{
	free((void *)p);
}

static inline void *devm_kzalloc(struct device *dev, size_t size, int gfp)
{
	void *p;

	(void)dev;
	(void)gfp;
	p = calloc(1, size);
	assert(p && stub_alloc_n < 256);
	stub_allocs[stub_alloc_n++] = p;
	return p;
}

static inline void *devm_kcalloc(struct device *dev, size_t n, size_t size, int gfp)
{
	return devm_kzalloc(dev, n * size, gfp);
}

static inline void *devm_kmemdup(struct device *dev, const void *src, size_t len, int gfp)
{
	void *p = devm_kzalloc(dev, len, gfp);

	memcpy(p, src, len);
	return p;
}

static inline void stub_free_devm(void)
{
	int i;

	for (i = 0; i < stub_alloc_n; i++)
		free(stub_allocs[i]);
	stub_alloc_n = 0;
}

struct work_struct;
typedef void (*work_func_t)(struct work_struct *work);
struct work_struct {
	work_func_t func;
	int scheduled;
	int cancelled;
	int disabled;
};

#define INIT_WORK(w, fn) do { (w)->func = (fn); (w)->scheduled = 0; (w)->cancelled = 0; (w)->disabled = 0; } while (0)

static inline bool schedule_work(struct work_struct *w)
{
	bool was;

	if (w->disabled)
		return false;
	was = w->scheduled != 0;
	w->scheduled = 1;
	return !was;
}

struct workqueue_struct { int dummy; };
static struct workqueue_struct stub_highpri_wq;
#define system_highpri_wq (&stub_highpri_wq)

static inline bool queue_work(struct workqueue_struct *wq, struct work_struct *w)
{
	(void)wq;
	return schedule_work(w);
}

static inline bool cancel_work(struct work_struct *w)
{
	bool was = w->scheduled != 0;

	w->scheduled = 0;
	w->cancelled++;
	return was;
}

static inline bool cancel_work_sync(struct work_struct *w)
{
	return cancel_work(w);
}

static inline bool disable_work_sync(struct work_struct *w)
{
	w->disabled++;
	return cancel_work(w);
}

static inline bool enable_work(struct work_struct *w)
{
	assert(w->disabled > 0);
	w->disabled--;
	return w->disabled == 0;
}

enum hrtimer_restart {
	HRTIMER_NORESTART = 0,
	HRTIMER_RESTART = 1,
};

enum hrtimer_mode {
	HRTIMER_MODE_ABS = 0,
	HRTIMER_MODE_REL = 1,
};

#define CLOCK_MONOTONIC 1

struct hrtimer {
	enum hrtimer_restart (*function)(struct hrtimer *);
	ktime_t expires;
	int active;
	int cancelled;
};

static inline void mindone_hrtimer_setup(struct hrtimer *t,
					 enum hrtimer_restart (*fn)(struct hrtimer *),
					 int clock_id, enum hrtimer_mode mode)
{
	(void)clock_id;
	(void)mode;
	t->function = fn;
	t->expires = 0;
	t->active = 0;
	t->cancelled = 0;
}

static inline void hrtimer_start(struct hrtimer *t, ktime_t tim, enum hrtimer_mode mode)
{
	(void)mode;
	t->expires = ktime_get() + tim;
	t->active = 1;
}

static inline int hrtimer_try_to_cancel(struct hrtimer *t)
{
	int was = t->active;

	t->active = 0;
	t->cancelled++;
	return was;
}

static inline int hrtimer_cancel(struct hrtimer *t)
{
	return hrtimer_try_to_cancel(t);
}

struct i2c_adapter { int nr; };
struct i2c_client {
	u16 addr;
	struct i2c_adapter *adapter;
	struct device dev;
};
struct i2c_msg {
	u16 addr;
	u16 flags;
	u16 len;
	u8 *buf;
};
#define I2C_M_RD 0x0001

static inline void *i2c_get_clientdata(const struct i2c_client *c) { return c->dev.drvdata; }
static inline void i2c_set_clientdata(struct i2c_client *c, void *p) { c->dev.drvdata = p; }

struct platform_device {
	struct device dev;
};
static inline void *platform_get_drvdata(const struct platform_device *p) { return p->dev.drvdata; }
static inline void platform_set_drvdata(struct platform_device *p, void *d) { p->dev.drvdata = d; }
#define IORESOURCE_MEM 0x00000200
struct resource { int dummy; };

struct clk { const char *name; int enabled; unsigned long rate; struct clk *parent; int fail_rc; };
struct clk_bulk_data { const char *id; struct clk *clk; };
struct regulator { const char *name; int enabled; int uv; int fail_rc; };
struct gpio_desc { const char *name; int val; int cansleep; };
struct pinctrl { int active; };
struct pinctrl_state { const char *name; int selected; };
struct nvmem_cell { const char *name; const u8 *data; size_t len; int fail_rc; };
struct dev_pm_opp { unsigned long uv; };

#define GPIOD_OUT_LOW 0

static inline int pm_runtime_resume_and_get(struct device *dev)
{
	if (!dev->pm_enabled)
		return -EACCES;
	if (dev->pm_fail_rc)
		return dev->pm_fail_rc;
	dev->pm_usage++;
	dev->pm_active = 1;
	return 0;
}

static inline int pm_runtime_get_if_in_use(struct device *dev)
{
	if (!dev->pm_enabled || !dev->pm_active)
		return 0;
	dev->pm_usage++;
	return 1;
}

static inline void pm_runtime_get_noresume(struct device *dev) { dev->pm_usage++; }
static inline void pm_runtime_put_noidle(struct device *dev) { if (dev->pm_usage > 0) dev->pm_usage--; }
static inline void pm_runtime_mark_last_busy(struct device *dev) { (void)dev; }

static inline int pm_runtime_put(struct device *dev)
{
	if (dev->pm_usage > 0)
		dev->pm_usage--;
	if (dev->pm_usage == 0)
		dev->pm_active = 0;
	return 0;
}

static inline int pm_runtime_put_sync(struct device *dev)
{
	return pm_runtime_put(dev);
}

static inline int pm_runtime_put_autosuspend(struct device *dev)
{
	return pm_runtime_put(dev);
}

static inline void pm_runtime_set_active(struct device *dev) { dev->pm_active = 1; }
static inline void pm_runtime_set_suspended(struct device *dev) { dev->pm_active = 0; }
static inline bool pm_runtime_status_suspended(struct device *dev) { return !dev->pm_active; }
static inline void pm_runtime_enable(struct device *dev) { dev->pm_enabled = 1; }
static inline void pm_runtime_disable(struct device *dev) { dev->pm_enabled = 0; }
static inline void pm_runtime_set_autosuspend_delay(struct device *dev, int ms) { dev->pm_autosuspend_ms = ms; }
static inline void pm_runtime_use_autosuspend(struct device *dev) { (void)dev; }
static inline void pm_runtime_dont_use_autosuspend(struct device *dev) { (void)dev; }
static inline int pm_runtime_force_suspend(struct device *dev)
{
	int ret = 0;

	if (dev->pm_active && dev->pm_runtime_suspend_cb)
		ret = dev->pm_runtime_suspend_cb(dev);
	if (!ret)
		dev->pm_active = 0;
	return ret;
}
static inline int pm_runtime_force_resume(struct device *dev)
{
	return 0;
}

#define MEDIA_ENT_F_CAM_SENSOR 1
#define MEDIA_ENT_F_LENS 2
#define MEDIA_ENT_F_VID_IF_BRIDGE 3
#define MEDIA_ENT_F_FLASH 4
#define MEDIA_PAD_FL_SINK BIT(0)
#define MEDIA_PAD_FL_SOURCE BIT(1)
#define MEDIA_LNK_FL_ENABLED BIT(0)
#define MEDIA_LNK_FL_IMMUTABLE BIT(1)

struct media_entity {
	u32 function;
	int cleaned;
	int num_pads;
	void *owner_sd;
};

struct media_pad {
	u32 flags;
	struct media_entity *entity;
	struct media_pad *remote;
};

struct media_device {
	char model[32];
	struct device *dev;
	int registered;
	int cleaned;
};

#define MEDIA_BUS_FMT_SRGGB10_1X10 0x300f
#define MEDIA_BUS_FMT_SGRBG10_1X10 0x300a
#define MEDIA_BUS_FMT_SGBRG10_1X10 0x300e
#define MEDIA_BUS_FMT_SBGGR10_1X10 0x3007
#define MEDIA_BUS_FMT_FIXED 0x0001

#define V4L2_PIX_FMT_SRGGB10P v4l2_fourcc('p', 'R', 'A', 'A')
#define V4L2_PIX_FMT_SGRBG10P v4l2_fourcc('p', 'g', 'A', 'A')
#define V4L2_PIX_FMT_SGBRG10P v4l2_fourcc('p', 'G', 'A', 'A')
#define V4L2_PIX_FMT_SBGGR10P v4l2_fourcc('p', 'B', 'A', 'A')
#define V4L2_FIELD_NONE 1
#define V4L2_COLORSPACE_RAW 10
#define V4L2_YCBCR_ENC_DEFAULT 0
#define V4L2_QUANTIZATION_FULL_RANGE 1
#define V4L2_XFER_FUNC_NONE 5

#define V4L2_SUBDEV_FL_HAS_DEVNODE BIT(1)
#define V4L2_SUBDEV_FL_HAS_EVENTS BIT(2)
#define V4L2_SUBDEV_FORMAT_TRY 0
#define V4L2_SUBDEV_FORMAT_ACTIVE 1

#define V4L2_SEL_TGT_CROP 0x0000
#define V4L2_SEL_TGT_CROP_DEFAULT 0x0001
#define V4L2_SEL_TGT_CROP_BOUNDS 0x0002
#define V4L2_SEL_TGT_NATIVE_SIZE 0x0003

#define V4L2_MBUS_FRAME_DESC_TYPE_CSI2 2
#define V4L2_MBUS_FRAME_DESC_FL_LEN_MAX BIT(0)

#define V4L2_CTRL_FLAG_READ_ONLY BIT(2)
#define V4L2_CTRL_FLAG_VOLATILE BIT(7)
#define V4L2_CTRL_FLAG_EXECUTE_ON_WRITE BIT(9)

#define V4L2_CID_HFLIP 1
#define V4L2_CID_VFLIP 2
#define V4L2_CID_EXPOSURE 3
#define V4L2_CID_ANALOGUE_GAIN 4
#define V4L2_CID_DIGITAL_GAIN 20
#define V4L2_CID_HBLANK 5
#define V4L2_CID_VBLANK 6
#define V4L2_CID_PIXEL_RATE 7
#define V4L2_CID_LINK_FREQ 8
#define V4L2_CID_TEST_PATTERN 9
#define V4L2_CID_FOCUS_ABSOLUTE 10
#define V4L2_CID_FLASH_LED_MODE 11
#define V4L2_CID_FLASH_STROBE_SOURCE 12
#define V4L2_CID_FLASH_STROBE 13
#define V4L2_CID_FLASH_STROBE_STOP 14
#define V4L2_CID_FLASH_STROBE_STATUS 15
#define V4L2_CID_FLASH_TIMEOUT 16
#define V4L2_CID_FLASH_INTENSITY 17
#define V4L2_CID_FLASH_TORCH_INTENSITY 18
#define V4L2_CID_FLASH_FAULT 19

#define V4L2_FLASH_LED_MODE_NONE 0
#define V4L2_FLASH_LED_MODE_FLASH 1
#define V4L2_FLASH_LED_MODE_TORCH 2
#define V4L2_FLASH_STROBE_SOURCE_SOFTWARE 0
#define V4L2_FLASH_STROBE_SOURCE_EXTERNAL 1
#define V4L2_FLASH_FAULT_TIMEOUT BIT(2)
#define LED_FAULT_TIMEOUT BIT(2)
#define LED_DEV_CAP_FLASH BIT(1)

enum led_brightness {
	LED_OFF = 0,
	LED_ON = 1,
};

struct v4l2_fract { u32 numerator; u32 denominator; };
struct v4l2_rect { s32 left; s32 top; u32 width; u32 height; };
struct v4l2_mbus_framefmt {
	u32 width;
	u32 height;
	u32 code;
	u32 field;
	u32 colorspace;
	u32 ycbcr_enc;
	u32 quantization;
	u32 xfer_func;
};

struct v4l2_subdev_state {
	struct v4l2_mbus_framefmt formats[8];
};

struct v4l2_subdev_mbus_code_enum { u32 pad; u32 index; u32 code; u32 which; };
struct v4l2_subdev_frame_size_enum {
	u32 index; u32 pad; u32 code;
	u32 min_width; u32 max_width; u32 min_height; u32 max_height;
};
struct v4l2_subdev_frame_interval_enum {
	u32 index; u32 pad; u32 code; u32 width; u32 height;
	struct v4l2_fract interval;
};
struct v4l2_subdev_format {
	u32 which; u32 pad; struct v4l2_mbus_framefmt format;
};
struct v4l2_subdev_frame_interval {
	u32 pad; u32 which; struct v4l2_fract interval;
};
struct v4l2_subdev_selection {
	u32 which; u32 pad; u32 target; struct v4l2_rect r;
};
struct v4l2_mbus_frame_desc_entry {
	u16 flags; u32 pixelcode; u32 length;
	struct { struct { u8 vc; u8 dt; } csi2; } bus;
};
struct v4l2_mbus_frame_desc {
	u32 type;
	u16 num_entries;
	struct v4l2_mbus_frame_desc_entry entry[4];
};

struct v4l2_ctrl_handler;
struct v4l2_ctrl;
struct v4l2_ctrl_ops {
	int (*g_volatile_ctrl)(struct v4l2_ctrl *ctrl);
	int (*s_ctrl)(struct v4l2_ctrl *ctrl);
};

struct v4l2_ctrl {
	struct v4l2_ctrl_handler *handler;
	const struct v4l2_ctrl_ops *ops;
	u32 id;
	u32 flags;
	s64 minimum;
	s64 maximum;
	s64 step;
	s64 default_value;
	s32 val;
	s64 val64;
	struct { s32 val; s64 val64; } cur;
	int grabbed;
};

struct v4l2_ctrl_handler {
	struct mutex *lock;
	int error;
	struct v4l2_ctrl ctrls[24];
	int num_ctrls;
	int freed;
};

struct v4l2_subdev;
struct v4l2_subdev_fh { int unused; };

struct v4l2_subdev_core_ops {
	long (*command)(struct v4l2_subdev *sd, unsigned int cmd, void *arg);
	int (*subscribe_event)(struct v4l2_subdev *sd, void *fh, void *sub);
	int (*unsubscribe_event)(struct v4l2_subdev *sd, void *fh, void *sub);
};

struct v4l2_subdev_video_ops {
	int (*s_stream)(struct v4l2_subdev *sd, int enable);
};

struct v4l2_subdev_pad_ops {
	int (*enum_mbus_code)(struct v4l2_subdev *, struct v4l2_subdev_state *, struct v4l2_subdev_mbus_code_enum *);
	int (*enum_frame_size)(struct v4l2_subdev *, struct v4l2_subdev_state *, struct v4l2_subdev_frame_size_enum *);
	int (*enum_frame_interval)(struct v4l2_subdev *, struct v4l2_subdev_state *, struct v4l2_subdev_frame_interval_enum *);
	int (*get_fmt)(struct v4l2_subdev *, struct v4l2_subdev_state *, struct v4l2_subdev_format *);
	int (*set_fmt)(struct v4l2_subdev *, struct v4l2_subdev_state *, struct v4l2_subdev_format *);
	int (*get_selection)(struct v4l2_subdev *, struct v4l2_subdev_state *, struct v4l2_subdev_selection *);
	int (*get_frame_interval)(struct v4l2_subdev *, struct v4l2_subdev_state *, struct v4l2_subdev_frame_interval *);
	int (*set_frame_interval)(struct v4l2_subdev *, struct v4l2_subdev_state *, struct v4l2_subdev_frame_interval *);
	int (*get_frame_desc)(struct v4l2_subdev *, unsigned int, struct v4l2_mbus_frame_desc *);
};

struct v4l2_subdev_ops {
	const struct v4l2_subdev_core_ops *core;
	const struct v4l2_subdev_video_ops *video;
	const struct v4l2_subdev_pad_ops *pad;
};

struct v4l2_subdev_internal_ops {
	int (*open)(struct v4l2_subdev *, struct v4l2_subdev_fh *);
	int (*close)(struct v4l2_subdev *, struct v4l2_subdev_fh *);
	int (*init_state)(struct v4l2_subdev *, struct v4l2_subdev_state *);
};

struct v4l2_subdev {
	void *owner;
	struct device *dev;
	struct fwnode_handle *fwnode;
	char name[64];
	u32 flags;
	const struct v4l2_subdev_ops *ops;
	const struct v4l2_subdev_internal_ops *internal_ops;
	struct v4l2_ctrl_handler *ctrl_handler;
	struct media_entity entity;
	struct mutex *state_lock;
	struct v4l2_subdev_state *active_state;
	struct v4l2_subdev_state state_storage;
	int registered;
	int cleaned;
};

struct v4l2_device {
	struct media_device *mdev;
	int registered;
};

struct v4l2_async_connection { int unused; };
struct v4l2_async_notifier;
struct v4l2_async_notifier_operations {
	int (*bound)(struct v4l2_async_notifier *, struct v4l2_subdev *, struct v4l2_async_connection *);
	void (*unbind)(struct v4l2_async_notifier *, struct v4l2_subdev *, struct v4l2_async_connection *);
	int (*complete)(struct v4l2_async_notifier *);
};
struct v4l2_async_notifier {
	const struct v4l2_async_notifier_operations *ops;
	int registered;
	int cleaned;
};

struct v4l2_fwnode_device_properties { int dummy; };

#define v4l2_subdev_call(sd, o, f, args...) \
	((!(sd)) ? -ENODEV : (((sd)->ops && (sd)->ops->o && (sd)->ops->o->f) ? \
			      (sd)->ops->o->f((sd), ##args) : -ENOIOCTLCMD))
#define ENOIOCTLCMD 515

static inline struct v4l2_mbus_framefmt *
v4l2_subdev_state_get_format(struct v4l2_subdev_state *st, unsigned int pad)
{
	assert(st && pad < 8);
	return &st->formats[pad];
}

static inline int v4l2_subdev_get_fmt(struct v4l2_subdev *sd,
				      struct v4l2_subdev_state *st,
				      struct v4l2_subdev_format *fmt)
{
	(void)sd;
	fmt->format = *v4l2_subdev_state_get_format(st, fmt->pad);
	return 0;
}

static inline int v4l2_ctrl_subdev_subscribe_event(struct v4l2_subdev *sd, void *fh, void *sub)
{
	(void)sd; (void)fh; (void)sub;
	return 0;
}

static inline int v4l2_event_subdev_unsubscribe(struct v4l2_subdev *sd, void *fh, void *sub)
{
	(void)sd; (void)fh; (void)sub;
	return 0;
}

static inline void v4l2_subdev_init(struct v4l2_subdev *sd, const struct v4l2_subdev_ops *ops)
{
	memset(sd, 0, sizeof(*sd));
	sd->ops = ops;
	sd->entity.owner_sd = sd;
}

static inline void v4l2_i2c_subdev_init(struct v4l2_subdev *sd, struct i2c_client *c,
					const struct v4l2_subdev_ops *ops)
{
	v4l2_subdev_init(sd, ops);
	sd->dev = &c->dev;
	i2c_set_clientdata(c, sd);
}

static inline int v4l2_subdev_init_finalize(struct v4l2_subdev *sd)
{
	sd->active_state = &sd->state_storage;
	if (sd->internal_ops && sd->internal_ops->init_state)
		return sd->internal_ops->init_state(sd, sd->active_state);
	return 0;
}

static inline void v4l2_subdev_cleanup(struct v4l2_subdev *sd)
{
	sd->cleaned = 1;
	sd->active_state = NULL;
}

static inline int v4l2_ctrl_handler_init(struct v4l2_ctrl_handler *hdl, unsigned int nr)
{
	(void)nr;
	memset(hdl, 0, sizeof(*hdl));
	return 0;
}

static inline void v4l2_ctrl_handler_free(struct v4l2_ctrl_handler *hdl)
{
	hdl->freed = 1;
}

static inline struct v4l2_ctrl *v4l2_ctrl_new_std(struct v4l2_ctrl_handler *hdl,
						  const struct v4l2_ctrl_ops *ops,
						  u32 id, s64 min, s64 max, u64 step, s64 def)
{
	struct v4l2_ctrl *c;

	assert(hdl->num_ctrls < 24);
	c = &hdl->ctrls[hdl->num_ctrls++];
	c->handler = hdl;
	c->ops = ops;
	c->id = id;
	c->minimum = min;
	c->maximum = max;
	c->step = (s64)step;
	c->default_value = def;
	c->val = (s32)def;
	c->val64 = def;
	c->cur.val = (s32)def;
	c->cur.val64 = def;
	return c;
}

static inline struct v4l2_ctrl *v4l2_ctrl_new_int_menu(struct v4l2_ctrl_handler *hdl,
						       const struct v4l2_ctrl_ops *ops,
						       u32 id, u8 max, u8 def, const s64 *qmenu)
{
	(void)qmenu;
	return v4l2_ctrl_new_std(hdl, ops, id, 0, max, 1, def);
}

static inline struct v4l2_ctrl *v4l2_ctrl_new_std_menu(struct v4l2_ctrl_handler *hdl,
						       const struct v4l2_ctrl_ops *ops,
						       u32 id, u8 max, u64 mask, u8 def)
{
	(void)mask;
	return v4l2_ctrl_new_std(hdl, ops, id, 0, max, 1, def);
}

static inline struct v4l2_ctrl *v4l2_ctrl_new_std_menu_items(struct v4l2_ctrl_handler *hdl,
							     const struct v4l2_ctrl_ops *ops,
							     u32 id, u8 max, u64 mask, u8 def,
							     const char *const *qmenu)
{
	(void)mask;
	(void)qmenu;
	return v4l2_ctrl_new_std(hdl, ops, id, 0, max, 1, def);
}

static inline void v4l2_ctrl_cluster(unsigned int n, struct v4l2_ctrl **cluster)
{
	(void)n;
	(void)cluster;
}

static inline int __v4l2_ctrl_s_ctrl(struct v4l2_ctrl *ctrl, s32 val)
{
	ctrl->val = val;
	ctrl->cur.val = val;
	return 0;
}

static inline int __v4l2_ctrl_s_ctrl_int64(struct v4l2_ctrl *ctrl, s64 val)
{
	ctrl->val64 = val;
	ctrl->cur.val64 = val;
	return 0;
}

static inline int __v4l2_ctrl_modify_range(struct v4l2_ctrl *ctrl, s64 min, s64 max, u64 step, s64 def)
{
	ctrl->minimum = min;
	ctrl->maximum = max;
	ctrl->step = (s64)step;
	ctrl->default_value = def;
	ctrl->val = (s32)clamp(ctrl->val, (s32)min, (s32)max);
	ctrl->cur.val = ctrl->val;
	return 0;
}

static inline void __v4l2_ctrl_grab(struct v4l2_ctrl *ctrl, bool grabbed)
{
	if (ctrl)
		ctrl->grabbed = grabbed ? 1 : 0;
}

static inline int __v4l2_ctrl_handler_setup(struct v4l2_ctrl_handler *hdl)
{
	int i;

	for (i = 0; i < hdl->num_ctrls; i++) {
		struct v4l2_ctrl *c = &hdl->ctrls[i];

		if (c->ops && c->ops->s_ctrl) {
			int ret = c->ops->s_ctrl(c);

			if (ret)
				return ret;
		}
	}
	return 0;
}

static inline int v4l2_ctrl_handler_setup(struct v4l2_ctrl_handler *hdl)
{
	int ret;

	if (hdl->lock)
		mutex_lock(hdl->lock);
	ret = __v4l2_ctrl_handler_setup(hdl);
	if (hdl->lock)
		mutex_unlock(hdl->lock);
	return ret;
}

static inline int v4l2_fwnode_device_parse(struct device *dev, struct v4l2_fwnode_device_properties *props)
{
	(void)dev;
	(void)props;
	return -ENOENT;
}

static inline int v4l2_ctrl_new_fwnode_properties(struct v4l2_ctrl_handler *hdl,
						  const struct v4l2_ctrl_ops *ops,
						  const struct v4l2_fwnode_device_properties *props)
{
	(void)hdl; (void)ops; (void)props;
	return 0;
}

static inline int media_entity_pads_init(struct media_entity *e, u16 n, struct media_pad *pads)
{
	u16 i;

	e->num_pads = n;
	for (i = 0; i < n; i++)
		pads[i].entity = e;
	return 0;
}

static inline void media_entity_cleanup(struct media_entity *e) { e->cleaned = 1; }
static inline void media_device_init(struct media_device *m) { (void)m; }
static inline int media_device_register(struct media_device *m) { m->registered = 1; return 0; }
static inline void media_device_unregister(struct media_device *m) { m->registered = 0; }
static inline void media_device_cleanup(struct media_device *m) { m->cleaned = 1; }

static inline struct media_pad *media_pad_remote_pad_first(const struct media_pad *pad)
{
	return pad->remote;
}

static inline struct v4l2_subdev *media_entity_to_v4l2_subdev(struct media_entity *e)
{
	return (struct v4l2_subdev *)e->owner_sd;
}

static inline int media_entity_get_fwnode_pad(struct media_entity *e, struct fwnode_handle *f, unsigned long fl)
{
	(void)e; (void)f; (void)fl;
	return 0;
}

static inline int v4l2_device_register(struct device *dev, struct v4l2_device *v4l2_dev)
{
	(void)dev;
	v4l2_dev->registered = 1;
	return 0;
}

static inline void v4l2_device_unregister(struct v4l2_device *v4l2_dev)
{
	v4l2_dev->registered = 0;
}

static inline int v4l2_device_register_subdev_nodes(struct v4l2_device *v4l2_dev)
{
	(void)v4l2_dev;
	return 0;
}

static inline void v4l2_async_nf_init(struct v4l2_async_notifier *nf, struct v4l2_device *vdev)
{
	(void)vdev;
	memset(nf, 0, sizeof(*nf));
}

static inline void v4l2_async_subdev_nf_init(struct v4l2_async_notifier *nf, struct v4l2_subdev *sd)
{
	(void)sd;
	memset(nf, 0, sizeof(*nf));
}

static inline int v4l2_async_nf_register(struct v4l2_async_notifier *nf) { nf->registered = 1; return 0; }
static inline void v4l2_async_nf_unregister(struct v4l2_async_notifier *nf) { nf->registered = 0; }
static inline void v4l2_async_nf_cleanup(struct v4l2_async_notifier *nf) { nf->cleaned = 1; }
#define v4l2_async_nf_add_fwnode_remote(nf, ep, type) ((type *)NULL)
#define v4l2_async_nf_add_fwnode(nf, fwnode, type) ((type *)NULL)

static inline int v4l2_async_register_subdev(struct v4l2_subdev *sd) { sd->registered = 1; return 0; }
static inline void v4l2_async_unregister_subdev(struct v4l2_subdev *sd) { sd->registered = 0; }

struct icc_path { u32 avg; u32 peak; };
#define kBps_to_icc(x) (x)
static struct icc_path stub_icc_paths[4];
static inline struct icc_path *of_mtk_icc_get(struct device *dev, const char *name)
{
	(void)dev;
	if (name && !strcmp(name, "camsv-imgo-bw"))
		return &stub_icc_paths[0];
	if (name && !strcmp(name, "camsv-pdaf-bw"))
		return &stub_icc_paths[1];
	if (name && !strcmp(name, "cama-imgo-bw"))
		return &stub_icc_paths[2];
	return &stub_icc_paths[3];
}
static inline int mtk_icc_set_bw(struct icc_path *path, u32 avg_bw, u32 peak_bw)
{
	if (path) {
		path->avg = avg_bw;
		path->peak = peak_bw;
	}
	return 0;
}
static inline void mtk_icc_put(struct icc_path *path) { (void)path; }
static int stub_slow_target_nr;
static u16 stub_slow_target_addr;
static unsigned int stub_slow_target_hz;
static int stub_slow_target_calls;
static inline int mtk_i2c_set_slow_target(int nr, u16 addr, unsigned int hz)
{
	stub_slow_target_nr = nr;
	stub_slow_target_addr = addr;
	stub_slow_target_hz = hz;
	stub_slow_target_calls++;
	return 0;
}

#endif
