// SPDX-License-Identifier: GPL-2.0

#include <linux/cdev.h>
#include <linux/delay.h>
#include <linux/device.h>
#include <linux/fs.h>
#include <linux/gpio.h>
#include <linux/gpio/consumer.h>
#include <linux/input.h>
#include <linux/interrupt.h>
#include <linux/kernel.h>
#include <linux/ktime.h>
#include <linux/list.h>
#include <linux/math64.h>
#include <linux/module.h>
#include <linux/mutex.h>
#include <linux/of.h>
#include <linux/of_gpio.h>
#include <linux/of_irq.h>
#include <linux/of_platform.h>
#include <linux/pinctrl/consumer.h>
#include <linux/platform_device.h>
#include <linux/pm_wakeup.h>
#include <linux/poll.h>
#include <linux/proc_fs.h>
#include <linux/sched.h>
#include <linux/sched/signal.h>
#include <linux/seq_file.h>
#include <linux/slab.h>
#include <linux/spinlock.h>
#include <linux/uaccess.h>
#include <linux/wait.h>
#include <linux/workqueue.h>

#include <linux/suspend.h>
#include "mtk_disp_notify.h"
#include "tee_fp.h"

#define SILFP_DEV_NAME		"sil"
#define SILFP_CLASS_NAME	"silead_fp"
#define SILFP_INPUT_NAME	"fp-keys"
#define SILFP_WQ_NAME		"silfp_wq"
#define SILFP_DRV_VERSION	"v0.3.8"

#define SILFP_CHIP_ID_MASK	0x6193U

#define SILFP_IOC_MAGIC		's'
#define SILFP_IOC_INIT		_IO(SILFP_IOC_MAGIC, 0)

#define SILFP_IOC_GET_VERSION	_IOR(SILFP_IOC_MAGIC, 21, char[10])
#define SILFP_IOC_GET_CONFIG	_IOR(SILFP_IOC_MAGIC, 16, char[48])

#define SILFP_IOC_HW_RESET	_IOW(SILFP_IOC_MAGIC, 10, char)
#define SILFP_IOC_SET_MODE	_IOWR(SILFP_IOC_MAGIC, 26, char)

static unsigned char silfp_mode;

static const char silfp_version[7] = "v0.3.8";

static const unsigned char silfp_config[48] = {
	0x00, 0x08, 0x64, 0x00,
	0x80, 0x84, 0x1e, 0x00,
	'/', 'd', 'e', 'v', '/', 's', 'p', 'i', 'd', 'e', 'v', '1', '.', '0', 0x00, 0x00,
	0x00, 0x00, 0x01, 0x00,
	0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00,
	0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00,
	0x00, 0x00, 0x00, 0x00,
};
#define SILFP_IOC_EXIT		_IO(SILFP_IOC_MAGIC, 1)
#define SILFP_IOC_RESET		_IO(SILFP_IOC_MAGIC, 2)
#define SILFP_IOC_ENABLE_IRQ	_IO(SILFP_IOC_MAGIC, 3)
#define SILFP_IOC_DISABLE_IRQ	_IO(SILFP_IOC_MAGIC, 4)
#define SILFP_IOC_PINCTRL	_IOW(SILFP_IOC_MAGIC, 5, int)
#define SILFP_IOC_WAIT_IRQ	_IO(SILFP_IOC_MAGIC, 6)
#define SILFP_IOC_KEYEVENT	_IOW(SILFP_IOC_MAGIC, 7, int)

#define SILFP_IOC_ENABLE_IRQ_HAL	_IO(SILFP_IOC_MAGIC, 11)
#define SILFP_IOC_DISABLE_IRQ_HAL	_IO(SILFP_IOC_MAGIC, 12)
#define SILFP_IOC_GET_SCREEN_STATUS	_IOR(SILFP_IOC_MAGIC, 20, char)
#define SILFP_IOC_POLL_A		_IO(SILFP_IOC_MAGIC, 23)
#define SILFP_IOC_POLL_B		_IO(SILFP_IOC_MAGIC, 24)
#define SILFP_IOC_WAKE_HOLD	_IOW(SILFP_IOC_MAGIC, 27, char)

#define SILFP_NETLINK_IRQ		1
#define SILFP_NETLINK_SCR_OFF		2
#define SILFP_NETLINK_SCR_ON		3

#define SILFP_RESET_LOW_MS_DEFAULT	5
#define SILFP_RESET_HIGH_MS_DEFAULT	3
#define SILFP_WAKE_HOLD_MS		2500
#define SILFP_POCKET_WINDOW_NS		(5ULL * NSEC_PER_SEC)
#define SILFP_POCKET_BURST_MAX		3U
#define SILFP_POCKET_COOLDOWN_BASE_MS	15000U
#define SILFP_POCKET_BACKOFF_MAX	2U
#define SILFP_POCKET_BACKOFF_RESET_NS	(60ULL * NSEC_PER_SEC)
#define SILFP_POWEROFF_GRACE_MS		600U
#define SILFP_EVENT_QUEUE_MAX		64U

struct silfp_event {
	struct list_head list;
	u8 data;
};

struct silead_fp_dev {
	struct cdev cdev;
	dev_t devt;
	struct device *device;
	struct platform_device *pdev;
	struct list_head device_entry;

	struct mutex ops_lock;
	int users;

	struct pinctrl *pinctrl;
	struct pinctrl_state *pins_default;
	struct pinctrl_state *pins_rst_high;
	struct pinctrl_state *pins_rst_low;
	struct pinctrl_state *pins_irq_rst_high;
	struct pinctrl_state *pins_irq_rst_low;

	int irq;
	struct mutex irq_ops_lock;
	bool irq_requested;
	bool hal_irq_enabled;
	bool hw_irq_enabled;
	bool hw_wake_enabled;
	bool irq_rst_on_reset;
	bool scr_off;
	bool pocket_throttled;
	u64 burst_window_start_ns;
	u64 throttle_until_ns;
	u64 throttle_events;
	u32 burst_count;
	u32 backoff_level;

	int rst_gpio;

	struct input_dev *input;

	struct work_struct work;
	struct delayed_work rearm_work;
	struct completion irq_completion;
	wait_queue_head_t read_queue;
	spinlock_t event_lock;
	struct list_head event_list;
	unsigned int event_count;
	bool event_readable;

	struct notifier_block disp_notif;
	struct notifier_block pm_notif;

	struct wakeup_source *ws_irq;
	struct wakeup_source *ws_hal;

	u32 bootmode;
	u8 lasttouchmode;
};

static struct silead_fp_dev *g_fp_dev;
static struct class *silfp_class;
static struct workqueue_struct *silfp_wq;
static LIST_HEAD(device_list);
static DEFINE_MUTEX(device_list_lock);
static struct proc_dir_entry *silfp_proc_entry;

static int sil_debug_level = 3;
module_param(sil_debug_level, int, 0644);

static int rst_gpio = -1;
module_param(rst_gpio, int, 0644);

static char __maybe_unused vendor_name[32];

#define SIL_LOG(fmt, ...) \
	do { \
		if (sil_debug_level < 2) \
			pr_notice("4[+silead_fp-] " fmt, ##__VA_ARGS__); \
	} while (0)

static const u8 smt_conf[80] = {
	0x0f, 0x00, 0x00, 0x00, 0x0f, 0x00, 0x00, 0x00,
	0x1e, 0x00, 0x00, 0x00, 0x1e, 0x00, 0x00, 0x00,
	0x14, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00,
	0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00,
	0x00, 0x00, 0x00, 0x00, 0x01, 0x00, 0x00, 0x00,
	0x01, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00,
	0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00,
	0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x01,
	0x00, 0x00, 0x00, 0x01, 0x00, 0x00, 0x00, 0x00,
	0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00,
};

static const u8 TANAME[16] = {
	0x51, 0x1e, 0xad, 0x0d, 0x00, 0x00, 0x00, 0x00,
	0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00,
};

static u32 keymap[7][2] = {
	{ 1, 0 }, { 2, 0 }, { 3, 0 }, { 4, 0 }, { 5, 0 }, { 6, 0 }, { 7, 0 },
};

int st_tee_spi_transfer(void *inbuf, void *outbuf, u32 size)
{
	return tee_spi_transfer((void *)smt_conf, sizeof(smt_conf),
				 inbuf, outbuf, size);
}

u32 silfp_spi_read_id(void)
{
	struct {
		struct list_head list;
		u8 tx[6];
		u8 rx[6];
	} xfer = { 0 };
	u32 id = 0;

	INIT_LIST_HEAD(&xfer.list);
	xfer.tx[0] = 0xfc;

	tee_spi_transfer((void *)smt_conf, sizeof(smt_conf),
			  &xfer.tx, &xfer.rx, 6);

	id = (u32)xfer.rx[2] | ((u32)xfer.rx[3] << 8) |
	     ((u32)xfer.rx[4] << 16) | ((u32)xfer.rx[5] << 24);

	SIL_LOG("[%s] chip id raw: %#x\n", __func__, id);

	return id;
}

int silfp_check_chip(void)
{
	u32 id = silfp_spi_read_id();

	if ((id >> 16) != SILFP_CHIP_ID_MASK) {
		SIL_LOG("[%s] unsupported chipid: %#x\n", __func__, id);
		return -1;
	}

	SIL_LOG("[%s] support chipid: %#x\n", __func__, id);
	return 0;
}

static void silfp_pin_select(struct silead_fp_dev *fp_dev,
			     struct pinctrl_state *st, const char *name)
{
	if (IS_ERR_OR_NULL(fp_dev->pinctrl) || IS_ERR_OR_NULL(st)) {
		pr_debug("[+silead_fp-] pinctrl state %s unavailable, skipping\n",
			name);
		return;
	}
	pinctrl_select_state(fp_dev->pinctrl, st);
}

void silfp_hw_reset(struct silead_fp_dev *fp_dev, u32 ms)
{
	u32 low_ms = ms & 0xff;
	u32 high_ms;

	if (sil_debug_level >= 2) {
		SIL_LOG("[%s] pinctrl error\n", __func__);
		goto do_reset;
	}

do_reset:
	silfp_pin_select(fp_dev, fp_dev->pins_rst_low, "rst-low");

	if (fp_dev->irq_rst_on_reset)
		silfp_pin_select(fp_dev, fp_dev->pins_irq_rst_low, "irq-rst-low");

	if (!low_ms)
		low_ms = SILFP_RESET_LOW_MS_DEFAULT;
	mdelay(low_ms);

	silfp_pin_select(fp_dev, fp_dev->pins_rst_high, "rst-high");

	if (fp_dev->irq_rst_on_reset)
		silfp_pin_select(fp_dev, fp_dev->pins_irq_rst_high, "irq-rst-high");

	high_ms = (ms & 0xff) ? (ms & 0xff) : SILFP_RESET_HIGH_MS_DEFAULT;
	mdelay(high_ms);
}

void silfp_netlink_send(struct silead_fp_dev *fp_dev, u8 event)
{
	struct silfp_event *node;
	struct silfp_event *dropped = NULL;
	unsigned long flags;

	if (!fp_dev)
		return;

	node = kmalloc(sizeof(*node), GFP_ATOMIC);
	if (!node)
		return;

	node->data = event;

	spin_lock_irqsave(&fp_dev->event_lock, flags);
	if (fp_dev->event_count >= SILFP_EVENT_QUEUE_MAX &&
	    !list_empty(&fp_dev->event_list)) {
		dropped = list_first_entry(&fp_dev->event_list,
					   struct silfp_event, list);
		list_del(&dropped->list);
		fp_dev->event_count--;
	}
	list_add_tail(&node->list, &fp_dev->event_list);
	fp_dev->event_count++;
	spin_unlock_irqrestore(&fp_dev->event_lock, flags);

	kfree(dropped);
	wake_up_interruptible(&fp_dev->read_queue);
}

int silfp_touch_event_handler(u8 *touchdata)
{
	struct silead_fp_dev *fp_dev;
	u8 mode;
	u8 event;

	if (!touchdata)
		return 0;

	fp_dev = g_fp_dev;
	if (!fp_dev)
		return 0;

	mode = touchdata[0];
	if (mode == fp_dev->lasttouchmode)
		return 0;

	event = (mode & 1) ? 6 : 7;

	silfp_netlink_send(g_fp_dev, event);

	fp_dev->lasttouchmode = mode;
	if (fp_dev->ws_hal)
		pm_wakeup_ws_event(fp_dev->ws_hal, SILFP_WAKE_HOLD_MS, false);

	return 0;
}
EXPORT_SYMBOL(silfp_touch_event_handler);

static void silfp_hw_irq_apply_locked(struct silead_fp_dev *fp_dev)
{
	bool want = fp_dev->hal_irq_enabled && !fp_dev->pocket_throttled;

	if (fp_dev->irq <= 0 || !fp_dev->irq_requested)
		return;

	if (want) {
		if (!fp_dev->hw_irq_enabled) {
			enable_irq(fp_dev->irq);
			fp_dev->hw_irq_enabled = true;
		}
		if (!fp_dev->hw_wake_enabled &&
		    !irq_set_irq_wake(fp_dev->irq, 1))
			fp_dev->hw_wake_enabled = true;
	} else {
		if (fp_dev->hw_wake_enabled) {
			irq_set_irq_wake(fp_dev->irq, 0);
			fp_dev->hw_wake_enabled = false;
		}
		if (fp_dev->hw_irq_enabled) {
			disable_irq_nosync(fp_dev->irq);
			fp_dev->hw_irq_enabled = false;
		}
	}
}

static void silfp_rearm_work_func(struct work_struct *work)
{
	struct silead_fp_dev *fp_dev =
		container_of(to_delayed_work(work), struct silead_fp_dev,
			     rearm_work);
	u64 now_ns;
	u64 rem_ms;

	mutex_lock(&fp_dev->irq_ops_lock);
	if (!fp_dev->pocket_throttled) {
		mutex_unlock(&fp_dev->irq_ops_lock);
		return;
	}

	now_ns = ktime_get_boottime_ns();
	if (!fp_dev->scr_off || now_ns >= fp_dev->throttle_until_ns) {
		fp_dev->pocket_throttled = false;
		fp_dev->burst_count = 0;
		silfp_hw_irq_apply_locked(fp_dev);
	} else {
		rem_ms = div_u64(fp_dev->throttle_until_ns - now_ns,
				 NSEC_PER_MSEC) + 1;
		mod_delayed_work(silfp_wq, &fp_dev->rearm_work,
				 msecs_to_jiffies((unsigned int)rem_ms));
	}
	mutex_unlock(&fp_dev->irq_ops_lock);
}

static irqreturn_t silfp_irq_handler(int irq, void *data)
{
	struct silead_fp_dev *fp_dev = data;
	u64 now_ns;
	u32 cooldown_ms = 0;

	if (fp_dev->ws_irq)
		pm_wakeup_ws_event(fp_dev->ws_irq, SILFP_WAKE_HOLD_MS, false);

	queue_work_on(WORK_CPU_UNBOUND, silfp_wq, &fp_dev->work);
	complete(&fp_dev->irq_completion);

	mutex_lock(&fp_dev->irq_ops_lock);
	if (fp_dev->scr_off && !fp_dev->pocket_throttled) {
		now_ns = ktime_get_boottime_ns();
		if (fp_dev->burst_count == 0 ||
		    now_ns - fp_dev->burst_window_start_ns > SILFP_POCKET_WINDOW_NS) {
			fp_dev->burst_window_start_ns = now_ns;
			fp_dev->burst_count = 1;
			if (fp_dev->throttle_until_ns &&
			    now_ns > fp_dev->throttle_until_ns + SILFP_POCKET_BACKOFF_RESET_NS)
				fp_dev->backoff_level = 0;
		} else {
			fp_dev->burst_count++;
		}

		if (fp_dev->burst_count >= SILFP_POCKET_BURST_MAX) {
			u32 shift = min(fp_dev->backoff_level, SILFP_POCKET_BACKOFF_MAX);

			cooldown_ms = SILFP_POCKET_COOLDOWN_BASE_MS << shift;
			if (fp_dev->backoff_level < SILFP_POCKET_BACKOFF_MAX)
				fp_dev->backoff_level++;
			fp_dev->pocket_throttled = true;
			fp_dev->burst_count = 0;
			fp_dev->throttle_until_ns =
				now_ns + (u64)cooldown_ms * NSEC_PER_MSEC;
			fp_dev->throttle_events++;
			silfp_hw_irq_apply_locked(fp_dev);
			mod_delayed_work(silfp_wq, &fp_dev->rearm_work,
					 msecs_to_jiffies(cooldown_ms));
		}
	}
	mutex_unlock(&fp_dev->irq_ops_lock);

	if (cooldown_ms)
		pr_info("silead_fp: screen-off pocket burst throttled for %u ms\n",
			cooldown_ms);

	return IRQ_HANDLED;
}

static void silfp_work_func(struct work_struct *work)
{
	struct silead_fp_dev *fp_dev =
		container_of(work, struct silead_fp_dev, work);

	SIL_LOG("[%s]\n", __func__);
	silfp_netlink_send(fp_dev, SILFP_NETLINK_IRQ);
}

static int silfp_fb_callback(struct notifier_block *nb, unsigned long event,
			      void *data)
{
	struct silead_fp_dev *fp_dev =
		container_of(nb, struct silead_fp_dev, disp_notif);
	int blank;

	if (!g_fp_dev || !data) {
		SIL_LOG("[+silead_fp-] silfp_data/disp_status is null\n");
		return NOTIFY_DONE;
	}

	if (event != MTK_DISP_EVENT_BLANK)
		return NOTIFY_DONE;

	blank = *(int *)data;
	if (blank == MTK_DISP_BLANK_POWERDOWN) {
		u64 now_ns = ktime_get_boottime_ns();

		mutex_lock(&fp_dev->irq_ops_lock);
		fp_dev->scr_off = true;
		fp_dev->burst_count = 0;
		fp_dev->backoff_level = 0;
		fp_dev->pocket_throttled = true;
		fp_dev->throttle_until_ns =
			now_ns + (u64)SILFP_POWEROFF_GRACE_MS * NSEC_PER_MSEC;
		silfp_hw_irq_apply_locked(fp_dev);
		if (silfp_wq) {
			if (fp_dev->ws_irq)
				pm_wakeup_ws_event(fp_dev->ws_irq,
						   SILFP_POWEROFF_GRACE_MS + 150U,
						   false);
			mod_delayed_work(silfp_wq, &fp_dev->rearm_work,
					 msecs_to_jiffies(SILFP_POWEROFF_GRACE_MS));
		} else {
			fp_dev->pocket_throttled = false;
			fp_dev->throttle_until_ns = 0;
			silfp_hw_irq_apply_locked(fp_dev);
		}
		mutex_unlock(&fp_dev->irq_ops_lock);
		silfp_netlink_send(fp_dev, SILFP_NETLINK_SCR_OFF);
	} else if (blank == MTK_DISP_BLANK_UNBLANK) {
		mutex_lock(&fp_dev->irq_ops_lock);
		fp_dev->scr_off = false;
		fp_dev->burst_count = 0;
		fp_dev->backoff_level = 0;
		fp_dev->throttle_until_ns = 0;
		if (fp_dev->pocket_throttled) {
			fp_dev->pocket_throttled = false;
			silfp_hw_irq_apply_locked(fp_dev);
		}
		cancel_delayed_work(&fp_dev->rearm_work);
		mutex_unlock(&fp_dev->irq_ops_lock);
		silfp_netlink_send(fp_dev, SILFP_NETLINK_SCR_ON);
	}

	return NOTIFY_OK;
}

static int silfp_pm_event(struct notifier_block *nb,
			  unsigned long event, void *unused)
{
	struct silead_fp_dev *fp_dev =
		container_of(nb, struct silead_fp_dev, pm_notif);
	u64 now_ns;

	if (event != PM_POST_SUSPEND)
		return NOTIFY_DONE;

	mutex_lock(&fp_dev->irq_ops_lock);
	if (fp_dev->pocket_throttled) {
		now_ns = ktime_get_boottime_ns();
		if (now_ns >= fp_dev->throttle_until_ns) {
			fp_dev->pocket_throttled = false;
			fp_dev->burst_count = 0;
			silfp_hw_irq_apply_locked(fp_dev);
			cancel_delayed_work(&fp_dev->rearm_work);
		} else {
			u64 rem_ms = div_u64(fp_dev->throttle_until_ns - now_ns,
					     NSEC_PER_MSEC) + 1;

			mod_delayed_work(silfp_wq, &fp_dev->rearm_work,
					 msecs_to_jiffies((unsigned int)rem_ms));
		}
	}
	mutex_unlock(&fp_dev->irq_ops_lock);

	return NOTIFY_DONE;
}

static ssize_t silfp_read(struct file *filp, char __user *buf, size_t count,
			   loff_t *pos)
{
	struct silead_fp_dev *fp_dev = filp->private_data;
	struct silfp_event *node = NULL;
	unsigned long flags;
	DEFINE_WAIT(wait);
	int ret;

	if (count < 1)
		return -EINVAL;

	for (;;) {
		spin_lock_irqsave(&fp_dev->event_lock, flags);
		if (!list_empty(&fp_dev->event_list)) {
			node = list_first_entry(&fp_dev->event_list,
						 struct silfp_event, list);
			list_del(&node->list);
			if (fp_dev->event_count > 0)
				fp_dev->event_count--;
		}
		spin_unlock_irqrestore(&fp_dev->event_lock, flags);

		if (node)
			break;

		if (filp->f_flags & O_NONBLOCK)
			return -EAGAIN;

		prepare_to_wait_event(&fp_dev->read_queue, &wait,
				       TASK_INTERRUPTIBLE);
		if (list_empty(&fp_dev->event_list))
			schedule();
		finish_wait(&fp_dev->read_queue, &wait);

		if (signal_pending(current))
			return -ERESTARTSYS;
	}

	ret = copy_to_user(buf, &node->data, 1);
	kfree(node);
	if (ret)
		return -EFAULT;

	return 1;
}

static __poll_t silfp_poll(struct file *filp, struct poll_table_struct *wait)
{
	struct silead_fp_dev *fp_dev = filp->private_data;
	__poll_t mask = 0;

	poll_wait(filp, &fp_dev->read_queue, wait);

	if (!list_empty(&fp_dev->event_list))
		mask |= EPOLLIN | EPOLLRDNORM;

	return mask;
}

static int silfp_open(struct inode *inode, struct file *filp)
{
	struct silead_fp_dev *fp_dev;
	int ret = -ENXIO;

	mutex_lock(&device_list_lock);
	list_for_each_entry(fp_dev, &device_list, device_entry) {
		if (fp_dev->devt == inode->i_rdev) {
			ret = 0;
			break;
		}
	}

	if (!ret) {
		SIL_LOG("[%s]\n", __func__);
		filp->private_data = fp_dev;
		nonseekable_open(inode, filp);
		fp_dev->users++;
	}
	mutex_unlock(&device_list_lock);

	return ret;
}

static int silfp_release(struct inode *inode, struct file *filp)
{
	struct silead_fp_dev *fp_dev = filp->private_data;

	mutex_lock(&device_list_lock);
	if (fp_dev->users > 0)
		fp_dev->users--;
	mutex_unlock(&device_list_lock);

	return 0;
}

static long silfp_ioctl(struct file *filp, unsigned int cmd,
			 unsigned long arg)
{
	struct silead_fp_dev *fp_dev = filp->private_data;
	int ret = 0;
	int val;

	if (_IOC_TYPE(cmd) != SILFP_IOC_MAGIC)
		return -ENOTTY;

	switch (cmd) {
	case SILFP_IOC_INIT:
		SIL_LOG("[%s] INIT\n", __func__);
		break;

	case SILFP_IOC_EXIT:
		SIL_LOG("[%s] EXIT\n", __func__);
		break;

	case SILFP_IOC_RESET:
		silfp_hw_reset(fp_dev, 0);
		break;

	case SILFP_IOC_ENABLE_IRQ:
	case SILFP_IOC_ENABLE_IRQ_HAL:
		mutex_lock(&fp_dev->irq_ops_lock);
		fp_dev->hal_irq_enabled = true;
		silfp_hw_irq_apply_locked(fp_dev);
		mutex_unlock(&fp_dev->irq_ops_lock);
		break;

	case SILFP_IOC_DISABLE_IRQ:
	case SILFP_IOC_DISABLE_IRQ_HAL:
		mutex_lock(&fp_dev->irq_ops_lock);
		fp_dev->hal_irq_enabled = false;
		silfp_hw_irq_apply_locked(fp_dev);
		mutex_unlock(&fp_dev->irq_ops_lock);
		break;

	case SILFP_IOC_GET_SCREEN_STATUS: {
		char status;

		if (!(void __user *)arg)
			return -EINVAL;
		mutex_lock(&fp_dev->irq_ops_lock);
		status = fp_dev->scr_off ? 0 : 1;
		mutex_unlock(&fp_dev->irq_ops_lock);
		if (copy_to_user((void __user *)arg, &status, 1))
			return -EFAULT;
		ret = 0;
		break;
	}

	case SILFP_IOC_PINCTRL:
		if (get_user(val, (int __user *)arg))
			return -EFAULT;
		if (val)
			silfp_pin_select(fp_dev, fp_dev->pins_rst_high, "rst-high");
		else
			silfp_pin_select(fp_dev, fp_dev->pins_rst_low, "rst-low");
		break;

	case SILFP_IOC_WAIT_IRQ:
		reinit_completion(&fp_dev->irq_completion);
		ret = wait_for_completion_interruptible(&fp_dev->irq_completion);
		break;

	case SILFP_IOC_KEYEVENT:
		if (get_user(val, (int __user *)arg))
			return -EFAULT;
		if (fp_dev->input && val >= 0 && val < 7) {
			input_report_key(fp_dev->input, keymap[val][1], 1);
			input_sync(fp_dev->input);
			input_report_key(fp_dev->input, keymap[val][1], 0);
			input_sync(fp_dev->input);
		}
		break;

	case SILFP_IOC_POLL_A:
	case SILFP_IOC_POLL_B:
		ret = -ENOENT;
		break;

	case SILFP_IOC_WAKE_HOLD: {
		char hold = 0;

		if (!(void __user *)arg)
			return -EINVAL;
		if (copy_from_user(&hold, (void __user *)arg, 1))
			return -EFAULT;
		if (fp_dev->ws_irq) {
			if (hold)
				pm_wakeup_ws_event(fp_dev->ws_irq,
						   SILFP_WAKE_HOLD_MS, false);
			else
				__pm_relax(fp_dev->ws_irq);
		}
		ret = 0;
		break;
	}

	case SILFP_IOC_HW_RESET: {
		unsigned char ms = 2;

		if ((void __user *)arg &&
		    copy_from_user(&ms, (void __user *)arg, 1))
			return -EFAULT;
		silfp_hw_reset(fp_dev, ms);
		ret = 0;
		break;
	}

	case SILFP_IOC_SET_MODE: {
		unsigned char mode = 0;

		if (!(void __user *)arg)
			return -EINVAL;
		if (copy_from_user(&mode, (void __user *)arg, 1))
			return -EFAULT;
		if (mode > 3)
			return -EINVAL;
		silfp_mode = mode;
		SIL_LOG("[%s] SET_MODE %u\n", __func__, mode);
		ret = 0;
		break;
	}

	case SILFP_IOC_GET_VERSION:
		if (!(void __user *)arg)
			return -EINVAL;
		if (copy_to_user((void __user *)arg, silfp_version,
				 sizeof(silfp_version)))
			return -EFAULT;
		SIL_LOG("[%s] GET_VERSION\n", __func__);
		ret = 0;
		break;

	case SILFP_IOC_GET_CONFIG:
		if (!(void __user *)arg)
			return -EINVAL;
		if (copy_to_user((void __user *)arg, silfp_config,
				 sizeof(silfp_config)))
			return -EFAULT;
		SIL_LOG("[%s] GET_CONFIG\n", __func__);
		ret = 0;
		break;

	default:
		pr_debug("[+silead_fp-] unknown ioctl cmd=0x%x nr=%u dir=%u size=%u\n",
			cmd, _IOC_NR(cmd), _IOC_DIR(cmd), _IOC_SIZE(cmd));
		return -EINVAL;
	}

	return ret;
}

#ifdef CONFIG_COMPAT
static long silfp_compat_ioctl(struct file *filp, unsigned int cmd,
				unsigned long arg)
{
	return silfp_ioctl(filp, cmd, (unsigned long)(u32)arg);
}
#endif

static int silfp_proc_show(struct seq_file *m, void *v)
{
	struct silead_fp_dev *fp_dev = g_fp_dev;

	seq_printf(m, "sil_debug_level: %d\n", sil_debug_level);
	if (fp_dev) {
		mutex_lock(&fp_dev->irq_ops_lock);
		seq_printf(m,
			   "scr_off: %d hal_irq: %d hw_irq: %d hw_wake: %d throttled: %d throttle_events: %llu\n",
			   fp_dev->scr_off, fp_dev->hal_irq_enabled,
			   fp_dev->hw_irq_enabled, fp_dev->hw_wake_enabled,
			   fp_dev->pocket_throttled, fp_dev->throttle_events);
		mutex_unlock(&fp_dev->irq_ops_lock);
	}
	return 0;
}

static int silfp_proc_open(struct inode *inode, struct file *filp)
{
	return single_open(filp, silfp_proc_show, NULL);
}

static const struct proc_ops silfp_proc_fops = {
	.proc_open = silfp_proc_open,
	.proc_read = seq_read,
	.proc_release = single_release,
};

static const struct file_operations silfp_dev_fops = {
	.owner = THIS_MODULE,
	.read = silfp_read,
	.poll = silfp_poll,
	.open = silfp_open,
	.release = silfp_release,
	.unlocked_ioctl = silfp_ioctl,
#ifdef CONFIG_COMPAT
	.compat_ioctl = silfp_compat_ioctl,
#endif
	.llseek = noop_llseek,
};

static int silfp_resource_init(struct silead_fp_dev *fp_dev,
				struct platform_device *pdev)
{
	struct device_node *pins_np;
	struct platform_device *pins_pdev;
	int i, ret;

	pins_np = of_find_compatible_node(NULL, NULL, "sil,silead_fp-pins");
	if (!pins_np) {
		dev_err(&pdev->dev, "%s: failed to find pins node\n",
			__func__);
		return -ENODEV;
	}

	fp_dev->irq = irq_of_parse_and_map(pins_np, 0);

	pins_pdev = of_find_device_by_node(pins_np);
	if (!pins_pdev)
		return -ENODEV;

	fp_dev->pinctrl = devm_pinctrl_get(&pins_pdev->dev);
	if (IS_ERR(fp_dev->pinctrl))
		return PTR_ERR(fp_dev->pinctrl);

	fp_dev->pins_default = pinctrl_lookup_state(fp_dev->pinctrl,
						     "irq-init");
	fp_dev->pins_rst_high = pinctrl_lookup_state(fp_dev->pinctrl,
						      "rst-high");
	fp_dev->pins_rst_low = pinctrl_lookup_state(fp_dev->pinctrl,
						     "rst-low");
	fp_dev->pins_irq_rst_high = pinctrl_lookup_state(fp_dev->pinctrl,
							  "irq_rst-high");
	fp_dev->pins_irq_rst_low = pinctrl_lookup_state(fp_dev->pinctrl,
							 "irq_rst-low");

	if (!IS_ERR_OR_NULL(fp_dev->pins_default))
		pinctrl_select_state(fp_dev->pinctrl, fp_dev->pins_default);

	fp_dev->rst_gpio = rst_gpio;
	if (gpio_is_valid(fp_dev->rst_gpio)) {
		ret = gpio_request(fp_dev->rst_gpio, "SILFP_RST_PIN");
		if (!ret)
			gpiod_direction_output_raw(
				gpio_to_desc(fp_dev->rst_gpio), 1);
	}

	ret = request_threaded_irq(fp_dev->irq, NULL, silfp_irq_handler,
				    IRQF_TRIGGER_RISING | IRQF_ONESHOT |
				    IRQF_NO_AUTOEN,
				    "silead_fp", fp_dev);
	if (ret < 0) {
		dev_err(&pdev->dev, "%s: request_irq failed, ret=%d\n",
			__func__, ret);
		return ret;
	}

	fp_dev->irq_rst_on_reset = true;

	mutex_lock(&fp_dev->irq_ops_lock);
	fp_dev->irq_requested = true;
	fp_dev->hal_irq_enabled = false;
	fp_dev->hw_irq_enabled = false;
	fp_dev->hw_wake_enabled = false;
	mutex_unlock(&fp_dev->irq_ops_lock);

	fp_dev->input = input_allocate_device();
	if (fp_dev->input) {
		fp_dev->input->name = SILFP_INPUT_NAME;
		for (i = 0; i < 7; i++)
			if (keymap[i][1])
				set_bit(keymap[i][1], fp_dev->input->keybit);
		set_bit(EV_KEY, fp_dev->input->evbit);

		ret = input_register_device(fp_dev->input);
		if (ret) {
			input_free_device(fp_dev->input);
			fp_dev->input = NULL;
		}
	}

	return 0;
}

static void silfp_resource_deinit(struct silead_fp_dev *fp_dev)
{
	mutex_lock(&fp_dev->irq_ops_lock);
	fp_dev->hal_irq_enabled = false;
	fp_dev->pocket_throttled = false;
	silfp_hw_irq_apply_locked(fp_dev);
	mutex_unlock(&fp_dev->irq_ops_lock);

	if (fp_dev->irq_requested) {
		free_irq(fp_dev->irq, fp_dev);
		fp_dev->irq_requested = false;
	}

	cancel_work_sync(&fp_dev->work);
	cancel_delayed_work_sync(&fp_dev->rearm_work);

	if (gpio_is_valid(fp_dev->rst_gpio))
		gpiod_direction_input(gpio_to_desc(fp_dev->rst_gpio));

	if (fp_dev->input)
		input_unregister_device(fp_dev->input);

	if (silfp_proc_entry)
		remove_proc_entry("silfp", NULL);

	silfp_netlink_send(fp_dev, 0);
}

static int silfp_probe(struct platform_device *pdev)
{
	struct silead_fp_dev *fp_dev;
	int ret;

	fp_dev = kzalloc(sizeof(*fp_dev), GFP_KERNEL);
	if (!fp_dev)
		return -ENOMEM;

	fp_dev->pdev = pdev;
	fp_dev->users = 0;
	mutex_init(&fp_dev->ops_lock);
	mutex_init(&fp_dev->irq_ops_lock);
	spin_lock_init(&fp_dev->event_lock);
	INIT_LIST_HEAD(&fp_dev->event_list);
	INIT_LIST_HEAD(&fp_dev->device_entry);
	init_waitqueue_head(&fp_dev->read_queue);
	init_completion(&fp_dev->irq_completion);
	INIT_WORK(&fp_dev->work, silfp_work_func);
	INIT_DELAYED_WORK(&fp_dev->rearm_work, silfp_rearm_work_func);

	fp_dev->ws_irq = wakeup_source_register(NULL, "silfp_wakelock");
	fp_dev->ws_hal = wakeup_source_register(NULL, "silfp_wakelock_hal");

	mutex_lock(&device_list_lock);
	fp_dev->devt = MKDEV(0, 0);
	ret = alloc_chrdev_region(&fp_dev->devt, 0, 1, SILFP_CLASS_NAME);
	if (ret < 0) {
		mutex_unlock(&device_list_lock);
		goto err_free;
	}

	fp_dev->device = device_create(silfp_class, &pdev->dev, fp_dev->devt,
					fp_dev, SILFP_CLASS_NAME);
	if (IS_ERR(fp_dev->device)) {
		ret = PTR_ERR(fp_dev->device);
		unregister_chrdev_region(fp_dev->devt, 1);
		mutex_unlock(&device_list_lock);
		goto err_free;
	}

	list_add(&fp_dev->device_entry, &device_list);
	mutex_unlock(&device_list_lock);

	cdev_init(&fp_dev->cdev, &silfp_dev_fops);
	fp_dev->cdev.owner = THIS_MODULE;
	ret = cdev_add(&fp_dev->cdev, fp_dev->devt, 1);
	if (ret) {
		dev_err(&pdev->dev, "%s: cdev_add failed, ret=%d\n",
			__func__, ret);
		goto err_device;
	}

	ret = silfp_resource_init(fp_dev, pdev);
	if (ret)
		SIL_LOG("[%s] resource init incomplete, ret=%d\n",
			__func__, ret);

	platform_set_drvdata(pdev, fp_dev);
	g_fp_dev = fp_dev;

	fp_dev->disp_notif.notifier_call = silfp_fb_callback;
	ret = mtk_disp_notifier_register("silead_fp", &fp_dev->disp_notif);
	if (ret)
		SIL_LOG("[+silead_fp-] Failed to register disp notifier client\n");

	fp_dev->pm_notif.notifier_call = silfp_pm_event;
	register_pm_notifier(&fp_dev->pm_notif);

	silfp_proc_entry = proc_create("silfp", 0, NULL, &silfp_proc_fops);

	return 0;

err_device:
	mutex_lock(&device_list_lock);
	list_del(&fp_dev->device_entry);
	device_destroy(silfp_class, fp_dev->devt);
	unregister_chrdev_region(fp_dev->devt, 1);
	mutex_unlock(&device_list_lock);
err_free:
	if (fp_dev->ws_irq)
		wakeup_source_unregister(fp_dev->ws_irq);
	if (fp_dev->ws_hal)
		wakeup_source_unregister(fp_dev->ws_hal);
	kfree(fp_dev);
	return ret;
}

static void silfp_remove(struct platform_device *pdev)
{
	struct silead_fp_dev *fp_dev = platform_get_drvdata(pdev);

	if (!fp_dev)
		return;

	unregister_pm_notifier(&fp_dev->pm_notif);
	mtk_disp_notifier_unregister(&fp_dev->disp_notif);

	silfp_resource_deinit(fp_dev);

	if (fp_dev->ws_irq)
		wakeup_source_unregister(fp_dev->ws_irq);
	if (fp_dev->ws_hal)
		wakeup_source_unregister(fp_dev->ws_hal);

	mutex_lock(&device_list_lock);
	cdev_del(&fp_dev->cdev);
	list_del(&fp_dev->device_entry);
	device_destroy(silfp_class, fp_dev->devt);
	unregister_chrdev_region(fp_dev->devt, 1);
	mutex_unlock(&device_list_lock);

	{
		struct silfp_event *ev, *tmp;
		unsigned long flags;

		spin_lock_irqsave(&fp_dev->event_lock, flags);
		list_for_each_entry_safe(ev, tmp, &fp_dev->event_list, list) {
			list_del(&ev->list);
			kfree(ev);
		}
		fp_dev->event_count = 0;
		spin_unlock_irqrestore(&fp_dev->event_lock, flags);
	}

	g_fp_dev = NULL;
	kfree(fp_dev);

}

static const struct of_device_id sildev_dt_ids[] = {
	{ .compatible = "sil,silead_fp", },
	{ .compatible = "sil,silead-fp", },
	{ .compatible = "sil,fingerprint", },
	{ .compatible = "sil,silead_fp-pins", },
	{},
};
MODULE_DEVICE_TABLE(of, sildev_dt_ids);

static struct platform_driver silfp_driver = {
	.probe = silfp_probe,
	.remove = silfp_remove,
	.driver = {
		.name = SILFP_CLASS_NAME,
		.of_match_table = sildev_dt_ids,
	},
};

static int silfp_dev_init(void)
{
	int ret;
	dev_t devt;

	pr_notice("silead_fp: %s\n", SILFP_DRV_VERSION);

	silfp_wq = alloc_workqueue("%s", WQ_UNBOUND | WQ_HIGHPRI, 1,
				    SILFP_WQ_NAME);
	if (!silfp_wq)
		return -ENOMEM;

	ret = __register_chrdev(0, 0, 256, SILFP_DEV_NAME, &silfp_dev_fops);
	if (ret < 0) {
		destroy_workqueue(silfp_wq);
		silfp_wq = NULL;
		return ret;
	}

	silfp_class = class_create(SILFP_CLASS_NAME);
	if (IS_ERR(silfp_class)) {
		devt = MKDEV(ret, 0);
		__unregister_chrdev(MAJOR(devt), 0, 256, SILFP_DEV_NAME);
		destroy_workqueue(silfp_wq);
		silfp_wq = NULL;
		return PTR_ERR(silfp_class);
	}

	ret = platform_driver_register(&silfp_driver);
	if (ret) {
		class_destroy(silfp_class);
		__unregister_chrdev(0, 0, 256, SILFP_DEV_NAME);
		destroy_workqueue(silfp_wq);
		silfp_wq = NULL;
		return ret;
	}

	return 0;
}

static void silfp_dev_exit(void)
{
	platform_driver_unregister(&silfp_driver);
	class_destroy(silfp_class);
	__unregister_chrdev(0, 0, 256, SILFP_DEV_NAME);
	if (silfp_wq) {
		destroy_workqueue(silfp_wq);
		silfp_wq = NULL;
	}
}

module_init(silfp_dev_init);
module_exit(silfp_dev_exit);

MODULE_AUTHOR("Bill Yu <billyu@silead.com>");
MODULE_DESCRIPTION("Gigadevice/Silead Fingerprint driver for GSL6xxx/GSL7xxx/GSL8xxx series.");
MODULE_LICENSE("GPL");
MODULE_ALIAS("sil:silead_fp");
