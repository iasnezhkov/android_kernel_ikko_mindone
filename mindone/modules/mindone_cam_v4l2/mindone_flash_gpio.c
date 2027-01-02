// SPDX-License-Identifier: GPL-2.0
/* Copyright (C) 2026 The LineageOS Project */
#include <linux/gpio/consumer.h>
#include <linux/hrtimer.h>
#include <linux/ktime.h>
#include <linux/led-class-flash.h>
#include <linux/leds.h>
#include <linux/module.h>
#include <linux/of.h>
#include <linux/platform_device.h>
#include <linux/property.h>
#include <linux/spinlock.h>
#include <linux/workqueue.h>
#include <media/v4l2-async.h>
#include <media/v4l2-ctrls.h>
#include <media/v4l2-device.h>
#include <media/v4l2-event.h>
#include <media/v4l2-subdev.h>
#include <mindone/compat-hrtimer.h>

#include "mindone_cam_v4l2.h"

#define MINDONE_FLASH_MIN_TIMEOUT_US	50000U
#define MINDONE_FLASH_DEF_TIMEOUT_US	500000U
#define MINDONE_FLASH_MAX_TIMEOUT_US	1500000U
#define MINDONE_FLASH_STEP_TIMEOUT_US	50000U
#define MINDONE_FLASH_TORCH_UA		200000U
#define MINDONE_FLASH_STROBE_UA		1000000U

enum mindone_flash_hw_state {
	MINDONE_FLASH_HW_OFF = 0,
	MINDONE_FLASH_HW_TORCH,
	MINDONE_FLASH_HW_STROBE,
};

struct mindone_flash_gpio {
	struct device *dev;
	struct gpio_desc *led_gpio;
	struct gpio_desc *strobe_gpio;
	bool gpio_cansleep;
	struct led_classdev_flash fled_cdev;
	struct v4l2_subdev sd;
	struct v4l2_ctrl_handler ctrl_handler;
	struct v4l2_ctrl *led_mode;
	struct v4l2_ctrl *strobe_source;
	struct v4l2_ctrl *strobe;
	struct v4l2_ctrl *strobe_stop;
	struct v4l2_ctrl *strobe_status;
	struct v4l2_ctrl *timeout;
	struct v4l2_ctrl *flash_intensity;
	struct v4l2_ctrl *torch_intensity;
	struct v4l2_ctrl *fault_ctrl;
	struct hrtimer timeout_timer;
	struct work_struct gpio_work;
	spinlock_t lock;
	enum mindone_flash_hw_state hw_state;
	enum mindone_flash_hw_state pending_hw_state;
	ktime_t strobe_deadline;
	u32 mode;
	u32 source;
	u32 timeout_us;
	u32 max_timeout_us;
	u32 fault;
	bool strobe_active;
	bool sof_armed;
	bool stop_on_expdon;
	u64 last_strobe_on_ns;
	u64 last_strobe_off_ns;
	u32 last_sof_seq;
};

static inline struct mindone_flash_gpio *to_flash_from_sd(struct v4l2_subdev *sd)
{
	return container_of(sd, struct mindone_flash_gpio, sd);
}

static inline struct mindone_flash_gpio *to_flash_from_fled(struct led_classdev_flash *fled)
{
	return container_of(fled, struct mindone_flash_gpio, fled_cdev);
}

static void mindone_flash_apply_gpios(struct mindone_flash_gpio *flash,
				      enum mindone_flash_hw_state state,
				      bool cansleep)
{
	if (cansleep) {
		switch (state) {
		case MINDONE_FLASH_HW_TORCH:
			gpiod_set_value_cansleep(flash->strobe_gpio, 0);
			gpiod_set_value_cansleep(flash->led_gpio, 1);
			break;
		case MINDONE_FLASH_HW_STROBE:
			gpiod_set_value_cansleep(flash->strobe_gpio, 1);
			gpiod_set_value_cansleep(flash->led_gpio, 1);
			break;
		default:
			gpiod_set_value_cansleep(flash->led_gpio, 0);
			gpiod_set_value_cansleep(flash->strobe_gpio, 0);
			break;
		}
		return;
	}

	switch (state) {
	case MINDONE_FLASH_HW_TORCH:
		gpiod_set_value(flash->strobe_gpio, 0);
		gpiod_set_value(flash->led_gpio, 1);
		break;
	case MINDONE_FLASH_HW_STROBE:
		gpiod_set_value(flash->strobe_gpio, 1);
		gpiod_set_value(flash->led_gpio, 1);
		break;
	default:
		gpiod_set_value(flash->led_gpio, 0);
		gpiod_set_value(flash->strobe_gpio, 0);
		break;
	}
}

static void mindone_flash_set_hw_locked(struct mindone_flash_gpio *flash,
					enum mindone_flash_hw_state state)
{
	flash->hw_state = state;
	flash->pending_hw_state = state;
	if (flash->gpio_cansleep)
		schedule_work(&flash->gpio_work);
	else
		mindone_flash_apply_gpios(flash, state, false);
}

static void mindone_flash_gpio_work(struct work_struct *work)
{
	struct mindone_flash_gpio *flash =
		container_of(work, struct mindone_flash_gpio, gpio_work);
	enum mindone_flash_hw_state state;
	unsigned long flags;

	spin_lock_irqsave(&flash->lock, flags);
	state = flash->pending_hw_state;
	spin_unlock_irqrestore(&flash->lock, flags);

	mindone_flash_apply_gpios(flash, state, true);
}

static void mindone_flash_start_strobe_locked(struct mindone_flash_gpio *flash, u32 seq)
{
	u32 timeout_us = clamp_t(u32, flash->timeout_us,
				 MINDONE_FLASH_MIN_TIMEOUT_US,
				 flash->max_timeout_us);
	u64 dur_ns = (u64)timeout_us * 1000ULL;

	flash->fault = 0;
	flash->sof_armed = false;
	flash->strobe_active = true;
	flash->strobe_deadline = ktime_add_ns(ktime_get(), dur_ns);
	flash->last_strobe_on_ns = ktime_get_boottime_ns();
	flash->last_sof_seq = seq;
	mindone_flash_set_hw_locked(flash, MINDONE_FLASH_HW_STROBE);
	hrtimer_start(&flash->timeout_timer, ns_to_ktime(dur_ns), HRTIMER_MODE_REL);
}

static void mindone_flash_stop_strobe_locked(struct mindone_flash_gpio *flash, bool timed_out)
{
	if (flash->strobe_active) {
		flash->strobe_active = false;
		flash->last_strobe_off_ns = ktime_get_boottime_ns();
	}
	flash->sof_armed = false;
	flash->strobe_deadline = 0;
	if (timed_out)
		flash->fault |= V4L2_FLASH_FAULT_TIMEOUT;
	else
		hrtimer_try_to_cancel(&flash->timeout_timer);

	if (flash->mode == V4L2_FLASH_LED_MODE_TORCH)
		mindone_flash_set_hw_locked(flash, MINDONE_FLASH_HW_TORCH);
	else
		mindone_flash_set_hw_locked(flash, MINDONE_FLASH_HW_OFF);
}

static enum hrtimer_restart mindone_flash_timeout_cb(struct hrtimer *timer)
{
	struct mindone_flash_gpio *flash =
		container_of(timer, struct mindone_flash_gpio, timeout_timer);
	unsigned long flags;

	spin_lock_irqsave(&flash->lock, flags);
	if (flash->strobe_active && !ktime_before(ktime_get(), flash->strobe_deadline))
		mindone_flash_stop_strobe_locked(flash, true);
	spin_unlock_irqrestore(&flash->lock, flags);
	return HRTIMER_NORESTART;
}

static int mindone_flash_led_brightness_set(struct led_classdev *lcdev,
					    enum led_brightness brightness)
{
	struct led_classdev_flash *fled = lcdev_to_flcdev(lcdev);
	struct mindone_flash_gpio *flash = to_flash_from_fled(fled);
	unsigned long flags;

	spin_lock_irqsave(&flash->lock, flags);
	flash->sof_armed = false;
	if (flash->strobe_active) {
		flash->strobe_active = false;
		flash->strobe_deadline = 0;
		flash->last_strobe_off_ns = ktime_get_boottime_ns();
		hrtimer_try_to_cancel(&flash->timeout_timer);
	}
	if (brightness == LED_OFF) {
		flash->mode = V4L2_FLASH_LED_MODE_NONE;
		mindone_flash_set_hw_locked(flash, MINDONE_FLASH_HW_OFF);
	} else {
		flash->fault = 0;
		flash->mode = V4L2_FLASH_LED_MODE_TORCH;
		mindone_flash_set_hw_locked(flash, MINDONE_FLASH_HW_TORCH);
	}
	spin_unlock_irqrestore(&flash->lock, flags);
	return 0;
}

static int mindone_flash_ops_brightness_set(struct led_classdev_flash *fled, u32 brightness)
{
	fled->brightness.val = MINDONE_FLASH_STROBE_UA;
	return 0;
}

static int mindone_flash_ops_strobe_set(struct led_classdev_flash *fled, bool state)
{
	struct mindone_flash_gpio *flash = to_flash_from_fled(fled);
	unsigned long flags;

	spin_lock_irqsave(&flash->lock, flags);
	if (state) {
		flash->mode = V4L2_FLASH_LED_MODE_FLASH;
		flash->stop_on_expdon = false;
		mindone_flash_start_strobe_locked(flash, 0);
	} else {
		mindone_flash_stop_strobe_locked(flash, false);
	}
	spin_unlock_irqrestore(&flash->lock, flags);
	return 0;
}

static int mindone_flash_ops_strobe_get(struct led_classdev_flash *fled, bool *state)
{
	struct mindone_flash_gpio *flash = to_flash_from_fled(fled);
	unsigned long flags;

	spin_lock_irqsave(&flash->lock, flags);
	*state = flash->strobe_active;
	spin_unlock_irqrestore(&flash->lock, flags);
	return 0;
}

static int mindone_flash_ops_timeout_set(struct led_classdev_flash *fled, u32 timeout)
{
	struct mindone_flash_gpio *flash = to_flash_from_fled(fled);
	unsigned long flags;
	u32 clamped;

	clamped = clamp_t(u32, timeout, MINDONE_FLASH_MIN_TIMEOUT_US, flash->max_timeout_us);
	spin_lock_irqsave(&flash->lock, flags);
	flash->timeout_us = clamped;
	fled->timeout.val = clamped;
	spin_unlock_irqrestore(&flash->lock, flags);
	return 0;
}

static int mindone_flash_ops_fault_get(struct led_classdev_flash *fled, u32 *fault)
{
	struct mindone_flash_gpio *flash = to_flash_from_fled(fled);
	unsigned long flags;

	spin_lock_irqsave(&flash->lock, flags);
	*fault = (flash->fault & V4L2_FLASH_FAULT_TIMEOUT) ? LED_FAULT_TIMEOUT : 0;
	spin_unlock_irqrestore(&flash->lock, flags);
	return 0;
}

static const struct led_flash_ops mindone_led_flash_ops = {
	.flash_brightness_set = mindone_flash_ops_brightness_set,
	.strobe_set = mindone_flash_ops_strobe_set,
	.strobe_get = mindone_flash_ops_strobe_get,
	.timeout_set = mindone_flash_ops_timeout_set,
	.fault_get = mindone_flash_ops_fault_get,
};

static int mindone_flash_g_volatile_ctrl(struct v4l2_ctrl *ctrl)
{
	struct mindone_flash_gpio *flash =
		container_of(ctrl->handler, struct mindone_flash_gpio, ctrl_handler);
	unsigned long flags;

	spin_lock_irqsave(&flash->lock, flags);
	switch (ctrl->id) {
	case V4L2_CID_FLASH_LED_MODE:
		ctrl->val = (s32)flash->mode;
		break;
	case V4L2_CID_FLASH_TIMEOUT:
		ctrl->val = (s32)flash->timeout_us;
		break;
	case V4L2_CID_FLASH_STROBE_STATUS:
		ctrl->val = flash->strobe_active ? 1 : 0;
		break;
	case V4L2_CID_FLASH_FAULT:
		ctrl->val = (s32)flash->fault;
		break;
	default:
		spin_unlock_irqrestore(&flash->lock, flags);
		return -EINVAL;
	}
	spin_unlock_irqrestore(&flash->lock, flags);
	return 0;
}

static int mindone_flash_s_ctrl(struct v4l2_ctrl *ctrl)
{
	struct mindone_flash_gpio *flash =
		container_of(ctrl->handler, struct mindone_flash_gpio, ctrl_handler);
	unsigned long flags;
	int ret = 0;

	spin_lock_irqsave(&flash->lock, flags);
	switch (ctrl->id) {
	case V4L2_CID_FLASH_LED_MODE:
		flash->mode = (u32)ctrl->val;
		if (flash->mode == V4L2_FLASH_LED_MODE_NONE) {
			mindone_flash_stop_strobe_locked(flash, false);
		} else if (flash->mode == V4L2_FLASH_LED_MODE_TORCH) {
			flash->fault = 0;
			flash->sof_armed = false;
			if (flash->strobe_active) {
				flash->strobe_active = false;
				flash->strobe_deadline = 0;
				flash->last_strobe_off_ns = ktime_get_boottime_ns();
				hrtimer_try_to_cancel(&flash->timeout_timer);
			}
			mindone_flash_set_hw_locked(flash, MINDONE_FLASH_HW_TORCH);
		} else if (flash->mode == V4L2_FLASH_LED_MODE_FLASH) {
			if (!flash->strobe_active)
				mindone_flash_set_hw_locked(flash, MINDONE_FLASH_HW_OFF);
		}
		break;
	case V4L2_CID_FLASH_STROBE_SOURCE:
		flash->source = (u32)ctrl->val;
		flash->stop_on_expdon = (flash->source == V4L2_FLASH_STROBE_SOURCE_EXTERNAL);
		if (flash->source != V4L2_FLASH_STROBE_SOURCE_EXTERNAL)
			flash->sof_armed = false;
		break;
	case V4L2_CID_FLASH_STROBE:
		if (flash->mode != V4L2_FLASH_LED_MODE_FLASH) {
			ret = -EBUSY;
			break;
		}
		if (flash->source == V4L2_FLASH_STROBE_SOURCE_EXTERNAL) {
			flash->fault = 0;
			flash->sof_armed = true;
			flash->stop_on_expdon = true;
		} else {
			flash->stop_on_expdon = false;
			mindone_flash_start_strobe_locked(flash, 0);
		}
		break;
	case V4L2_CID_FLASH_STROBE_STOP:
		mindone_flash_stop_strobe_locked(flash, false);
		break;
	case V4L2_CID_FLASH_TIMEOUT:
		flash->timeout_us = clamp_t(u32, (u32)ctrl->val,
					    MINDONE_FLASH_MIN_TIMEOUT_US,
					    flash->max_timeout_us);
		flash->fled_cdev.timeout.val = flash->timeout_us;
		break;
	default:
		ret = -EINVAL;
		break;
	}
	spin_unlock_irqrestore(&flash->lock, flags);
	return ret;
}

static const struct v4l2_ctrl_ops mindone_flash_ctrl_ops = {
	.g_volatile_ctrl = mindone_flash_g_volatile_ctrl,
	.s_ctrl = mindone_flash_s_ctrl,
};

static long mindone_flash_command(struct v4l2_subdev *sd, unsigned int cmd, void *arg)
{
	struct mindone_flash_gpio *flash = to_flash_from_sd(sd);
	const struct mindone_frame_sync *sync = arg;
	unsigned long flags;

	switch (cmd) {
	case MINDONE_V4L2_CMD_SOF:
		spin_lock_irqsave(&flash->lock, flags);
		if (flash->sof_armed && flash->mode == V4L2_FLASH_LED_MODE_FLASH)
			mindone_flash_start_strobe_locked(flash, sync ? sync->sequence : 0);
		spin_unlock_irqrestore(&flash->lock, flags);
		return 0;
	case MINDONE_V4L2_CMD_EXPDON:
		spin_lock_irqsave(&flash->lock, flags);
		if (flash->strobe_active && flash->stop_on_expdon)
			mindone_flash_stop_strobe_locked(flash, false);
		spin_unlock_irqrestore(&flash->lock, flags);
		return 0;
	default:
		return -ENOTTY;
	}
}

static const struct v4l2_subdev_core_ops mindone_flash_core_ops = {
	.command = mindone_flash_command,
	.subscribe_event = v4l2_ctrl_subdev_subscribe_event,
	.unsubscribe_event = v4l2_event_subdev_unsubscribe,
};

static const struct v4l2_subdev_ops mindone_flash_subdev_ops = {
	.core = &mindone_flash_core_ops,
};

static ssize_t strobe_timing_show(struct device *dev, struct device_attribute *attr, char *buf)
{
	struct mindone_flash_gpio *flash = dev_get_drvdata(dev);
	unsigned long flags;
	bool active;
	bool armed;
	u32 fault;
	u64 on_ns;
	u64 off_ns;
	u32 seq;

	spin_lock_irqsave(&flash->lock, flags);
	active = flash->strobe_active;
	armed = flash->sof_armed;
	fault = flash->fault;
	on_ns = flash->last_strobe_on_ns;
	off_ns = flash->last_strobe_off_ns;
	seq = flash->last_sof_seq;
	spin_unlock_irqrestore(&flash->lock, flags);

	return sysfs_emit(buf, "active=%u armed=%u fault=0x%x on_ns=%llu off_ns=%llu seq=%u\n",
			  active ? 1U : 0U, armed ? 1U : 0U, fault, on_ns, off_ns, seq);
}
static DEVICE_ATTR_RO(strobe_timing);

static int mindone_flash_init_controls(struct mindone_flash_gpio *flash)
{
	struct v4l2_ctrl_handler *hdl = &flash->ctrl_handler;
	int ret;

	ret = v4l2_ctrl_handler_init(hdl, 9);
	if (ret)
		return ret;

	flash->led_mode = v4l2_ctrl_new_std_menu(hdl, &mindone_flash_ctrl_ops,
						 V4L2_CID_FLASH_LED_MODE,
						 V4L2_FLASH_LED_MODE_TORCH,
						 0, V4L2_FLASH_LED_MODE_NONE);
	if (flash->led_mode)
		flash->led_mode->flags |= V4L2_CTRL_FLAG_EXECUTE_ON_WRITE |
					  V4L2_CTRL_FLAG_VOLATILE;

	flash->strobe_source = v4l2_ctrl_new_std_menu(hdl, &mindone_flash_ctrl_ops,
						      V4L2_CID_FLASH_STROBE_SOURCE,
						      V4L2_FLASH_STROBE_SOURCE_EXTERNAL,
						      0, V4L2_FLASH_STROBE_SOURCE_SOFTWARE);
	flash->strobe = v4l2_ctrl_new_std(hdl, &mindone_flash_ctrl_ops,
					  V4L2_CID_FLASH_STROBE, 0, 0, 0, 0);
	flash->strobe_stop = v4l2_ctrl_new_std(hdl, &mindone_flash_ctrl_ops,
					       V4L2_CID_FLASH_STROBE_STOP, 0, 0, 0, 0);
	flash->strobe_status = v4l2_ctrl_new_std(hdl, &mindone_flash_ctrl_ops,
						 V4L2_CID_FLASH_STROBE_STATUS,
						 0, 1, 1, 0);
	if (flash->strobe_status)
		flash->strobe_status->flags |= V4L2_CTRL_FLAG_READ_ONLY | V4L2_CTRL_FLAG_VOLATILE;

	flash->timeout = v4l2_ctrl_new_std(hdl, &mindone_flash_ctrl_ops,
					   V4L2_CID_FLASH_TIMEOUT,
					   MINDONE_FLASH_MIN_TIMEOUT_US,
					   flash->max_timeout_us,
					   MINDONE_FLASH_STEP_TIMEOUT_US,
					   flash->timeout_us);
	if (flash->timeout)
		flash->timeout->flags |= V4L2_CTRL_FLAG_EXECUTE_ON_WRITE |
					 V4L2_CTRL_FLAG_VOLATILE;

	flash->flash_intensity = v4l2_ctrl_new_std(hdl, NULL,
						   V4L2_CID_FLASH_INTENSITY,
						   MINDONE_FLASH_STROBE_UA,
						   MINDONE_FLASH_STROBE_UA,
						   1, MINDONE_FLASH_STROBE_UA);
	if (flash->flash_intensity)
		flash->flash_intensity->flags |= V4L2_CTRL_FLAG_READ_ONLY;

	flash->torch_intensity = v4l2_ctrl_new_std(hdl, NULL,
						   V4L2_CID_FLASH_TORCH_INTENSITY,
						   MINDONE_FLASH_TORCH_UA,
						   MINDONE_FLASH_TORCH_UA,
						   1, MINDONE_FLASH_TORCH_UA);
	if (flash->torch_intensity)
		flash->torch_intensity->flags |= V4L2_CTRL_FLAG_READ_ONLY;

	flash->fault_ctrl = v4l2_ctrl_new_std(hdl, &mindone_flash_ctrl_ops,
					      V4L2_CID_FLASH_FAULT, 0,
					      V4L2_FLASH_FAULT_TIMEOUT, 0, 0);
	if (flash->fault_ctrl)
		flash->fault_ctrl->flags |= V4L2_CTRL_FLAG_READ_ONLY | V4L2_CTRL_FLAG_VOLATILE;

	if (hdl->error) {
		ret = hdl->error;
		v4l2_ctrl_handler_free(hdl);
		return ret;
	}
	flash->sd.ctrl_handler = hdl;
	return 0;
}

static void mindone_flash_force_off(struct mindone_flash_gpio *flash)
{
	unsigned long flags;

	hrtimer_cancel(&flash->timeout_timer);
	spin_lock_irqsave(&flash->lock, flags);
	flash->strobe_active = false;
	flash->strobe_deadline = 0;
	flash->sof_armed = false;
	flash->mode = V4L2_FLASH_LED_MODE_NONE;
	flash->hw_state = MINDONE_FLASH_HW_OFF;
	flash->pending_hw_state = MINDONE_FLASH_HW_OFF;
	spin_unlock_irqrestore(&flash->lock, flags);
	cancel_work_sync(&flash->gpio_work);
	mindone_flash_apply_gpios(flash, MINDONE_FLASH_HW_OFF, true);
}

static int mindone_flash_gpio_probe(struct platform_device *pdev)
{
	struct mindone_flash_gpio *flash;
	struct led_classdev *lcdev;
	struct led_init_data init_data = {};
	struct fwnode_handle *child;
	u32 max_to = MINDONE_FLASH_MAX_TIMEOUT_US;
	int ret;

	flash = devm_kzalloc(&pdev->dev, sizeof(*flash), GFP_KERNEL);
	if (!flash)
		return -ENOMEM;

	flash->dev = &pdev->dev;
	spin_lock_init(&flash->lock);
	INIT_WORK(&flash->gpio_work, mindone_flash_gpio_work);
	mindone_hrtimer_setup(&flash->timeout_timer, mindone_flash_timeout_cb,
			      CLOCK_MONOTONIC, HRTIMER_MODE_REL);

	flash->led_gpio = devm_gpiod_get(&pdev->dev, "led", GPIOD_OUT_LOW);
	if (IS_ERR(flash->led_gpio))
		return PTR_ERR(flash->led_gpio);
	flash->strobe_gpio = devm_gpiod_get(&pdev->dev, "strobe", GPIOD_OUT_LOW);
	if (IS_ERR(flash->strobe_gpio))
		return PTR_ERR(flash->strobe_gpio);
	flash->gpio_cansleep = gpiod_cansleep(flash->led_gpio) ||
			       gpiod_cansleep(flash->strobe_gpio);

	child = device_get_next_child_node(&pdev->dev, NULL);
	if (child)
		fwnode_property_read_u32(child, "flash-max-timeout-us", &max_to);
	else
		of_property_read_u32(pdev->dev.of_node, "flash-max-timeout-us", &max_to);

	flash->max_timeout_us = clamp_t(u32, max_to,
					MINDONE_FLASH_MIN_TIMEOUT_US,
					MINDONE_FLASH_MAX_TIMEOUT_US);
	flash->timeout_us = min_t(u32, MINDONE_FLASH_DEF_TIMEOUT_US, flash->max_timeout_us);

	flash->fled_cdev.ops = &mindone_led_flash_ops;
	flash->fled_cdev.brightness.min = MINDONE_FLASH_STROBE_UA;
	flash->fled_cdev.brightness.max = MINDONE_FLASH_STROBE_UA;
	flash->fled_cdev.brightness.step = 1;
	flash->fled_cdev.brightness.val = MINDONE_FLASH_STROBE_UA;
	flash->fled_cdev.timeout.min = MINDONE_FLASH_MIN_TIMEOUT_US;
	flash->fled_cdev.timeout.max = flash->max_timeout_us;
	flash->fled_cdev.timeout.step = MINDONE_FLASH_STEP_TIMEOUT_US;
	flash->fled_cdev.timeout.val = flash->timeout_us;

	lcdev = &flash->fled_cdev.led_cdev;
	lcdev->name = "white:flash";
	lcdev->max_brightness = LED_ON;
	lcdev->brightness_set_blocking = mindone_flash_led_brightness_set;
	lcdev->flags |= LED_DEV_CAP_FLASH;

	platform_set_drvdata(pdev, flash);

	init_data.fwnode = child ? child : dev_fwnode(&pdev->dev);
	ret = led_classdev_flash_register_ext(&pdev->dev, &flash->fled_cdev, &init_data);
	if (child)
		fwnode_handle_put(child);
	if (ret)
		return ret;

	v4l2_subdev_init(&flash->sd, &mindone_flash_subdev_ops);
	flash->sd.owner = THIS_MODULE;
	flash->sd.dev = &pdev->dev;
	flash->sd.flags |= V4L2_SUBDEV_FL_HAS_DEVNODE | V4L2_SUBDEV_FL_HAS_EVENTS;
	flash->sd.entity.function = MEDIA_ENT_F_FLASH;
	strscpy(flash->sd.name, "mindone-flash-gpio", sizeof(flash->sd.name));

	ret = mindone_flash_init_controls(flash);
	if (ret)
		goto err_led;

	ret = media_entity_pads_init(&flash->sd.entity, 0, NULL);
	if (ret)
		goto err_ctrl;

	ret = device_create_file(&pdev->dev, &dev_attr_strobe_timing);
	if (ret)
		goto err_entity;

	ret = v4l2_async_register_subdev(&flash->sd);
	if (ret)
		goto err_sysfs;

	return 0;

err_sysfs:
	device_remove_file(&pdev->dev, &dev_attr_strobe_timing);
err_entity:
	media_entity_cleanup(&flash->sd.entity);
err_ctrl:
	v4l2_ctrl_handler_free(&flash->ctrl_handler);
err_led:
	led_classdev_flash_unregister(&flash->fled_cdev);
	mindone_flash_force_off(flash);
	return ret;
}

static void mindone_flash_gpio_remove(struct platform_device *pdev)
{
	struct mindone_flash_gpio *flash = platform_get_drvdata(pdev);

	v4l2_async_unregister_subdev(&flash->sd);
	device_remove_file(&pdev->dev, &dev_attr_strobe_timing);
	led_classdev_flash_unregister(&flash->fled_cdev);
	mindone_flash_force_off(flash);
	media_entity_cleanup(&flash->sd.entity);
	v4l2_ctrl_handler_free(&flash->ctrl_handler);
}

static void mindone_flash_gpio_shutdown(struct platform_device *pdev)
{
	struct mindone_flash_gpio *flash = platform_get_drvdata(pdev);

	if (flash)
		mindone_flash_force_off(flash);
}

static int mindone_flash_gpio_suspend(struct device *dev)
{
	struct mindone_flash_gpio *flash = dev_get_drvdata(dev);

	if (flash)
		mindone_flash_force_off(flash);
	return 0;
}

static const struct dev_pm_ops mindone_flash_gpio_pm_ops = {
	SET_SYSTEM_SLEEP_PM_OPS(mindone_flash_gpio_suspend, NULL)
};

static const struct of_device_id mindone_flash_gpio_of_match[] = {
	{ .compatible = "ikko,mindone-flash-gpio" },
	{ }
};
MODULE_DEVICE_TABLE(of, mindone_flash_gpio_of_match);

static struct platform_driver mindone_flash_gpio_driver = {
	.driver = {
		.name = "mindone-flash-gpio",
		.of_match_table = mindone_flash_gpio_of_match,
		.pm = &mindone_flash_gpio_pm_ops,
	},
	.probe = mindone_flash_gpio_probe,
	.remove = mindone_flash_gpio_remove,
	.shutdown = mindone_flash_gpio_shutdown,
};
module_platform_driver(mindone_flash_gpio_driver);

MODULE_DESCRIPTION("iKKO MindOne dual-GPIO LED flash and V4L2 subdevice driver");
MODULE_LICENSE("GPL");
