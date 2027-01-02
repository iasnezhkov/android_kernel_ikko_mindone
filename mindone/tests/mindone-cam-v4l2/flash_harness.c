// SPDX-License-Identifier: GPL-2.0
/* Copyright (C) 2026 The LineageOS Project */
#include "cam_stubs.h"
#include "mindone_cam_v4l2.h"

struct led_flash_setting { u32 min, max, step, val; };
struct led_classdev {
	const char *name;
	enum led_brightness max_brightness;
	int (*brightness_set_blocking)(struct led_classdev *, enum led_brightness);
	u32 flags;
};
struct led_classdev_flash;
struct led_flash_ops {
	int (*flash_brightness_set)(struct led_classdev_flash *, u32);
	int (*strobe_set)(struct led_classdev_flash *, bool);
	int (*strobe_get)(struct led_classdev_flash *, bool *);
	int (*timeout_set)(struct led_classdev_flash *, u32);
	int (*fault_get)(struct led_classdev_flash *, u32 *);
};
struct led_classdev_flash {
	struct led_classdev led_cdev;
	const struct led_flash_ops *ops;
	struct led_flash_setting brightness;
	struct led_flash_setting timeout;
};
struct led_init_data { struct fwnode_handle *fwnode; };

static inline struct led_classdev_flash *lcdev_to_flcdev(struct led_classdev *lcdev)
{
	return container_of(lcdev, struct led_classdev_flash, led_cdev);
}

static struct {
	struct gpio_desc led_gpio;
	struct gpio_desc strobe_gpio;
	u32 dt_max_timeout;
	int led_registered;
	int sysfs_created;
	char events[32][32];
	int event_n;
} fsim;

static void fsim_rec(const char *ev)
{
	if (fsim.event_n < 32) {
		strscpy(fsim.events[fsim.event_n], ev, 32);
		fsim.event_n++;
	}
}

static void fsim_reset(void)
{
	memset(&fsim, 0, sizeof(fsim));
	stub_mono_ns = 1000000000ULL;
	stub_boot_ns = 90000000000ULL;
	fsim.led_gpio.name = "led";
	fsim.strobe_gpio.name = "strobe";
	fsim.dt_max_timeout = 1500000U;
}

static struct gpio_desc *devm_gpiod_get(struct device *dev, const char *con_id, int flags)
{
	(void)dev; (void)flags;
	if (!strcmp(con_id, "led"))
		return &fsim.led_gpio;
	if (!strcmp(con_id, "strobe"))
		return &fsim.strobe_gpio;
	return ERR_PTR(-ENOENT);
}

static int gpiod_cansleep(const struct gpio_desc *desc) { return desc->cansleep; }
static void gpiod_set_value(struct gpio_desc *desc, int value) { assert(!desc->cansleep); desc->val = value; }
static void gpiod_set_value_cansleep(struct gpio_desc *desc, int value) { desc->val = value; }

static struct fwnode_handle *device_get_next_child_node(struct device *dev, struct fwnode_handle *child)
{
	(void)dev; (void)child;
	return NULL;
}

static int fwnode_property_read_u32(struct fwnode_handle *fwnode, const char *prop, u32 *val)
{
	(void)fwnode; (void)prop;
	*val = fsim.dt_max_timeout;
	return 0;
}

static int of_property_read_u32(const struct device_node *np, const char *prop, u32 *val)
{
	(void)np; (void)prop;
	*val = fsim.dt_max_timeout;
	return 0;
}

static int led_classdev_flash_register_ext(struct device *dev, struct led_classdev_flash *fled,
					   struct led_init_data *init)
{
	(void)dev; (void)fled; (void)init;
	fsim.led_registered = 1;
	fsim_rec("led_reg");
	return 0;
}

static void led_classdev_flash_unregister(struct led_classdev_flash *fled)
{
	(void)fled;
	fsim.led_registered = 0;
	fsim_rec("led_unreg");
}

static int device_create_file(struct device *dev, const struct device_attribute *attr)
{
	(void)dev; (void)attr;
	fsim.sysfs_created = 1;
	fsim_rec("sysfs_add");
	return 0;
}

static void device_remove_file(struct device *dev, const struct device_attribute *attr)
{
	(void)dev; (void)attr;
	fsim.sysfs_created = 0;
	fsim_rec("sysfs_del");
}

static void flash_rec_v4l2_unreg(struct v4l2_subdev *sd)
{
	fsim_rec("v4l2_unreg");
	v4l2_async_unregister_subdev(sd);
}

static int flash_rec_hrtimer_cancel(struct hrtimer *t)
{
	fsim_rec("hrtimer_cancel");
	return hrtimer_cancel(t);
}

static bool flash_rec_work_cancel(struct work_struct *w)
{
	fsim_rec("work_cancel");
	return cancel_work_sync(w);
}

#define v4l2_async_unregister_subdev(sd) flash_rec_v4l2_unreg(sd)
#define hrtimer_cancel(t) flash_rec_hrtimer_cancel(t)
#define cancel_work_sync(w) flash_rec_work_cancel(w)

PRODUCTION_UNIT

#undef v4l2_async_unregister_subdev
#undef hrtimer_cancel
#undef cancel_work_sync

static struct mindone_flash_gpio *setup_flash(struct platform_device *pdev, int cansleep)
{
	fsim_reset();
	fsim.led_gpio.cansleep = cansleep;
	fsim.strobe_gpio.cansleep = cansleep;
	memset(pdev, 0, sizeof(*pdev));
	assert(mindone_flash_gpio_probe(pdev) == 0);
	return platform_get_drvdata(pdev);
}

static void case_timeout_clamp_and_guard(void)
{
	struct platform_device pdev;
	struct mindone_flash_gpio *flash = setup_flash(&pdev, 0);
	bool st = false;
	u32 fault = 0;

	assert(mindone_flash_ops_timeout_set(&flash->fled_cdev, 1000) == 0);
	assert(flash->timeout_us == MINDONE_FLASH_MIN_TIMEOUT_US);
	assert(mindone_flash_ops_timeout_set(&flash->fled_cdev, 9000000) == 0);
	assert(flash->timeout_us == MINDONE_FLASH_MAX_TIMEOUT_US);

	flash->timeout->val = 200000;
	assert(mindone_flash_s_ctrl(flash->timeout) == 0);
	assert(flash->timeout_us == 200000);

	assert(mindone_flash_s_ctrl(flash->strobe) == -EBUSY);
	assert(!flash->strobe_active && fsim.strobe_gpio.val == 0 && fsim.led_gpio.val == 0);

	flash->led_mode->val = V4L2_FLASH_LED_MODE_TORCH;
	assert(mindone_flash_s_ctrl(flash->led_mode) == 0);
	assert(fsim.led_gpio.val == 1 && fsim.strobe_gpio.val == 0);
	assert(mindone_flash_s_ctrl(flash->strobe) == -EBUSY);
	assert(!flash->strobe_active && fsim.strobe_gpio.val == 0 && fsim.led_gpio.val == 1);

	flash->led_mode->val = V4L2_FLASH_LED_MODE_FLASH;
	assert(mindone_flash_s_ctrl(flash->led_mode) == 0);
	assert(fsim.led_gpio.val == 0 && fsim.strobe_gpio.val == 0);
	assert(mindone_flash_s_ctrl(flash->strobe) == 0);
	assert(flash->strobe_active && fsim.led_gpio.val == 1 && fsim.strobe_gpio.val == 1);
	assert(flash->last_strobe_on_ns == 90000000000ULL);
	assert(mindone_flash_ops_strobe_get(&flash->fled_cdev, &st) == 0 && st);

	stub_mono_ns += 100000000ULL;
	assert(mindone_flash_timeout_cb(&flash->timeout_timer) == HRTIMER_NORESTART);
	assert(flash->strobe_active);

	stub_mono_ns += 100000000ULL;
	assert(mindone_flash_timeout_cb(&flash->timeout_timer) == HRTIMER_NORESTART);
	assert(!flash->strobe_active && fsim.led_gpio.val == 0 && fsim.strobe_gpio.val == 0);
	assert((flash->fault & V4L2_FLASH_FAULT_TIMEOUT) != 0);
	assert(mindone_flash_ops_fault_get(&flash->fled_cdev, &fault) == 0 && fault == LED_FAULT_TIMEOUT);

	flash->strobe_source->val = V4L2_FLASH_STROBE_SOURCE_EXTERNAL;
	assert(mindone_flash_s_ctrl(flash->strobe_source) == 0);
	assert(mindone_flash_s_ctrl(flash->strobe) == 0);
	assert(flash->sof_armed && !flash->strobe_active);
	struct mindone_frame_sync sync = { .sequence = 42, .sof_boottime_ns = stub_boot_ns };
	assert(mindone_flash_command(&flash->sd, MINDONE_V4L2_CMD_SOF, &sync) == 0);
	assert(flash->strobe_active && flash->last_sof_seq == 42 && fsim.strobe_gpio.val == 1);
	assert(mindone_flash_command(&flash->sd, MINDONE_V4L2_CMD_EXPDON, &sync) == 0);
	assert(!flash->strobe_active && fsim.strobe_gpio.val == 0 && fsim.led_gpio.val == 0);

	flash->led_mode->val = V4L2_FLASH_LED_MODE_TORCH;
	assert(mindone_flash_s_ctrl(flash->led_mode) == 0);
	assert(fsim.led_gpio.val == 1);
	assert(mindone_flash_gpio_suspend(&pdev.dev) == 0);
	assert(fsim.led_gpio.val == 0 && fsim.strobe_gpio.val == 0 && !flash->strobe_active);

	mindone_flash_gpio_remove(&pdev);
	stub_free_devm();

	flash = setup_flash(&pdev, 1);
	assert(mindone_flash_ops_strobe_set(&flash->fled_cdev, true) == 0);
	assert(flash->gpio_work.scheduled == 1);
	mindone_flash_gpio_work(&flash->gpio_work);
	assert(fsim.led_gpio.val == 1 && fsim.strobe_gpio.val == 1);
	mindone_flash_gpio_remove(&pdev);
	assert(fsim.led_gpio.val == 0 && fsim.strobe_gpio.val == 0);
	stub_free_devm();
}

static void case_non_devm_unregister_safety(void)
{
	struct platform_device pdev;
	struct mindone_flash_gpio *flash = setup_flash(&pdev, 0);

	assert(fsim.led_registered == 1 && fsim.sysfs_created == 1);
	assert(mindone_flash_ops_strobe_set(&flash->fled_cdev, true) == 0);
	assert(flash->strobe_active && fsim.strobe_gpio.val == 1);

	fsim.event_n = 0;
	mindone_flash_gpio_remove(&pdev);
	assert(!flash->strobe_active && fsim.led_gpio.val == 0 && fsim.strobe_gpio.val == 0);
	assert(fsim.led_registered == 0 && fsim.sysfs_created == 0);
	assert(fsim.event_n == 5);
	assert(strcmp(fsim.events[0], "v4l2_unreg") == 0);
	assert(strcmp(fsim.events[1], "sysfs_del") == 0);
	assert(strcmp(fsim.events[2], "led_unreg") == 0);
	assert(strcmp(fsim.events[3], "hrtimer_cancel") == 0);
	assert(strcmp(fsim.events[4], "work_cancel") == 0);
	assert(flash->sd.entity.cleaned == 1 && flash->ctrl_handler.freed == 1);
	stub_free_devm();
}

int main(int argc, char **argv)
{
	assert(argc == 2);
	if (!strcmp(argv[1], "timeout-clamp-and-guard"))
		case_timeout_clamp_and_guard();
	else if (!strcmp(argv[1], "non-devm-unregister-safety"))
		case_non_devm_unregister_safety();
	else
		return 2;
	printf("PASS flash:%s\n", argv[1]);
	return 0;
}
