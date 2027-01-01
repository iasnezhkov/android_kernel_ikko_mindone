/* SPDX-License-Identifier: GPL-2.0 */
/* SPDX-FileCopyrightText: 2026 The LineageOS Project */
#include <assert.h>
#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>
#include <stdio.h>
#include <string.h>

typedef uint32_t u32;
typedef int32_t s32;
typedef uint64_t u64;
typedef int64_t ktime_t;
typedef int clockid_t;

#define NSEC_PER_MSEC 1000000ULL
#define NSEC_PER_USEC 1000ULL
#ifndef CLOCK_MONOTONIC
#define CLOCK_MONOTONIC 1
#endif
#define READ_ONCE(x) (x)
#define WRITE_ONCE(x, v) ((x) = (v))
#define min_t(type, a, b) ((type)(a) < (type)(b) ? (type)(a) : (type)(b))
#define clamp_t(type, val, lo, hi) \
	((type)(val) < (type)(lo) ? (type)(lo) : \
	 ((type)(val) > (type)(hi) ? (type)(hi) : (type)(val)))
static unsigned int devfreq_boost_hold_ms = 50U;
static unsigned int compute_boost_hold_ms = 250U;
static unsigned int devfreq_boost_khz = 790000U;
static unsigned int compute_boost_khz = 1003000U;
static unsigned int gov_upthreshold = 30U;
#define container_of(ptr, type, member) \
	((type *)((char *)(ptr) - offsetof(type, member)))
#define WARN_ON(cond) ({ bool __c = !!(cond); assert(!__c); __c; })
#define dev_dbg(dev, fmt, ...) ((void)(dev))

static inline u64 div64_u64(u64 a, u64 b) { return a / b; }
static inline ktime_t ktime_sub(ktime_t a, ktime_t b) { return a - b; }
static inline ktime_t ktime_add(ktime_t a, ktime_t b) { return a + b; }
static inline u64 ktime_to_ns(ktime_t kt) { return (u64)kt; }
static inline ktime_t ns_to_ktime(u64 ns) { return (ktime_t)ns; }
static inline unsigned long msecs_to_jiffies(unsigned int ms) { return ms; }

static ktime_t fake_now_ns;
static ktime_t ktime_get(void) { return fake_now_ns; }

struct work_struct {
	bool pending;
	unsigned int arm_count;
	unsigned int cancel_count;
};
struct delayed_work {
	struct work_struct work;
	bool pending;
	unsigned long delay;
	unsigned int arm_count;
	unsigned int cancel_count;
};

enum hrtimer_restart { HRTIMER_NORESTART, HRTIMER_RESTART };
enum hrtimer_mode { HRTIMER_MODE_ABS, HRTIMER_MODE_REL };

struct hrtimer;
typedef enum hrtimer_restart (*hrtimer_fn)(struct hrtimer *timer);

struct hrtimer {
	hrtimer_fn function;
	bool pending;
	ktime_t delay_ns;
	unsigned int arm_count;
	unsigned int cancel_count;
};

struct mutex { int locked; };
typedef struct { int locked; } spinlock_t;
struct dev_pm_qos_request { s32 val; bool active; };
struct devfreq { int suspended; };
struct devfreq_simple_ondemand_data { unsigned int upthreshold; unsigned int downdifferential; };
struct devfreq_dev_status {
	unsigned long current_frequency;
	unsigned long total_time;
	unsigned long busy_time;
};
struct thermal_cooling_device { int dummy; };
struct icc_path { u32 bw; };
struct clk { unsigned long rate; };
struct device { void *drvdata; };

static int system_highpri_wq_obj;
static void *system_highpri_wq = &system_highpri_wq_obj;

static void mutex_lock(struct mutex *m) { assert(!m->locked); m->locked = 1; }
static void mutex_unlock(struct mutex *m) { assert(m->locked); m->locked = 0; }
#define spin_lock_irqsave(l, f) do { (void)(f); assert(!(l)->locked); (l)->locked = 1; } while (0)
#define spin_unlock_irqrestore(l, f) do { (void)(f); assert((l)->locked); (l)->locked = 0; } while (0)

struct panfrost_devfreq {
	struct devfreq *devfreq;
	struct thermal_cooling_device *cooling;
	struct devfreq_simple_ondemand_data gov_data;
	struct dev_pm_qos_request boost_req;
	struct work_struct boost_work;
	struct hrtimer boost_timer;
	struct delayed_work boost_release_work;
	struct icc_path *icc_path;
	bool opp_of_table_added;
	bool opp_suspended;
	bool boost_req_added;
	bool boost_pending;
	bool boost_active;
	bool boost_compute;
	bool compute_boost;
	u32 cur_bw_kbps;
	u32 boost_target_khz;
	u32 boost_active_khz;
	struct mutex opp_lock;
	struct mutex boost_lock;
	unsigned long current_frequency;
	unsigned long min_freq;
	unsigned long fast_rate;
	ktime_t busy_time;
	ktime_t idle_time;
	u64 total_busy_ns;
	ktime_t time_last_update;
	ktime_t last_idle_time;
	u32 ewma_util;
	u32 last_util;
	u32 empty_windows;
	int busy_count;
	int compute_count;
	spinlock_t lock;
};

struct panfrost_device {
	struct device *dev;
	struct clk *clock;
	struct panfrost_devfreq pfdevfreq;
};

static void *dev_get_drvdata(struct device *dev) { return dev->drvdata; }
static unsigned long clk_get_rate(struct clk *c) { return c->rate; }

static int trace_seq;
static int seq_devfreq_rm;
static int seq_timer_cancel;
static int seq_boost_cancel;
static int seq_release_cancel;
static int seq_qos_rm;
static struct panfrost_device *g_pfdev;
static bool qos_invoke_status;
static bool cancel_boost_runs_release_probe;

static int panfrost_devfreq_get_dev_status(struct device *dev,
					   struct devfreq_dev_status *status);
static void panfrost_devfreq_boost_release_work(struct work_struct *work);

static int mod_delayed_work(void *wq, struct delayed_work *dw, unsigned long delay)
{
	(void)wq;
	dw->pending = true;
	dw->delay = delay;
	dw->arm_count++;
	return 0;
}

static bool delayed_work_pending(struct delayed_work *dw) { return dw->pending; }

static bool cancel_delayed_work(struct delayed_work *dw)
{
	bool was = dw->pending;
	dw->pending = false;
	dw->cancel_count++;
	return was;
}

static int queue_work(void *wq, struct work_struct *work)
{
	(void)wq;
	work->pending = true;
	work->arm_count++;
	return 1;
}

static void hrtimer_setup(struct hrtimer *timer, hrtimer_fn function,
			  clockid_t clock_id, enum hrtimer_mode mode)
{
	(void)clock_id;
	(void)mode;
	timer->function = function;
	timer->pending = false;
	timer->delay_ns = 0;
	timer->arm_count = 0;
	timer->cancel_count = 0;
}

static void hrtimer_start(struct hrtimer *timer, ktime_t delay,
			  enum hrtimer_mode mode)
{
	(void)mode;
	timer->pending = true;
	timer->delay_ns = delay;
	timer->arm_count++;
}

static bool hrtimer_cancel(struct hrtimer *timer)
{
	bool was = timer->pending;

	if (g_pfdev && timer == &g_pfdev->pfdevfreq.boost_timer)
		seq_timer_cancel = ++trace_seq;
	timer->pending = false;
	timer->cancel_count++;
	return was;
}

static bool cancel_work_sync(struct work_struct *work)
{
	bool was = work->pending;

	if (g_pfdev && work == &g_pfdev->pfdevfreq.boost_work) {
		seq_boost_cancel = ++trace_seq;
		if (cancel_boost_runs_release_probe && g_pfdev->pfdevfreq.devfreq) {
			struct devfreq_dev_status st = {0};

			g_pfdev->pfdevfreq.empty_windows = 4;
			fake_now_ns += 8ULL * NSEC_PER_MSEC;
			panfrost_devfreq_get_dev_status(g_pfdev->dev, &st);
		}
	}
	work->pending = false;
	work->cancel_count++;
	return was;
}

static bool cancel_delayed_work_sync(struct delayed_work *dw)
{
	bool was = dw->pending;

	if (g_pfdev && dw == &g_pfdev->pfdevfreq.boost_release_work) {
		seq_release_cancel = ++trace_seq;
		if (was) {
			dw->pending = false;
			panfrost_devfreq_boost_release_work(&dw->work);
		}
	}
	dw->pending = false;
	dw->cancel_count++;
	return was;
}

static int dev_pm_qos_update_request(struct dev_pm_qos_request *req, s32 val)
{
	assert(req->active);
	req->val = val;
	if (qos_invoke_status && g_pfdev && g_pfdev->pfdevfreq.devfreq) {
		struct devfreq_dev_status st = {0};

		panfrost_devfreq_get_dev_status(g_pfdev->dev, &st);
	}
	return 0;
}

static int dev_pm_qos_remove_request(struct dev_pm_qos_request *req)
{
	seq_qos_rm = ++trace_seq;
	assert(req->active);
	req->active = false;
	return 0;
}

static int devfreq_suspend_device(struct devfreq *df) { df->suspended++; return 0; }
static int devfreq_resume_device(struct devfreq *df) { df->suspended--; return 0; }
static void devfreq_cooling_unregister(struct thermal_cooling_device *c) { (void)c; }

static void devm_devfreq_remove_device(struct device *dev, struct devfreq *df)
{
	(void)dev;
	(void)df;
	seq_devfreq_rm = ++trace_seq;
}

static int icc_set_bw(struct icc_path *p, u32 avg, u32 peak)
{
	(void)avg;
	p->bw = peak;
	return 0;
}
