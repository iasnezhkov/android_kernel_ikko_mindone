// SPDX-License-Identifier: GPL-2.0

#include <linux/backlight.h>
#include <linux/delay.h>
#include <linux/gpio/consumer.h>
#include <linux/module.h>
#include <linux/mutex.h>
#include <linux/of_graph.h>
#include <linux/of_platform.h>
#include <linux/platform_device.h>
#include <linux/suspend.h>

#include <drm/drm_connector.h>
#include <drm/drm_device.h>
#include <drm/drm_mipi_dsi.h>
#include <drm/drm_modes.h>
#include <drm/drm_panel.h>

#include <video/mipi_display.h>
#include <mindone/dsi-panel-select.h>
#include "adapter.h"

#define CONFIG_MTK_PANEL_EXT
#if defined(CONFIG_MTK_PANEL_EXT)
#include <drivers/gpu/drm/mediatek/mediatek_v2/mtk_panel_ext.h>
#include <drivers/gpu/drm/mediatek/mediatek_v2/mtk_drm_graphics_base.h>
#endif

static u8 bl_tb0[] = { 0x51, 0x80 };

struct lcm {
	struct device *dev;
	struct drm_panel panel;
	struct backlight_device *backlight;
	struct gpio_desc *reset_gpio;
	struct gpio_desc *avdd_en_gpio;
	struct gpio_desc *disp_pwm_gpio;

	bool prepared;
	bool enabled;

	int error;
	struct mutex operation_lock;
	struct notifier_block pm_notifier;
	bool pm_registered;
};

static inline struct lcm *panel_to_lcm(struct drm_panel *panel)
{
	return container_of(panel, struct lcm, panel);
}

static DEFINE_MUTEX(mindone_panel_cmdq_mutex);

void mindone_panel_operation_lock(void *context)
{
	struct lcm *ctx = context;

	mutex_lock(&ctx->operation_lock);
}

void mindone_panel_operation_unlock(void *context)
{
	struct lcm *ctx = context;

	mutex_unlock(&ctx->operation_lock);
}

void mindone_panel_command_lock(void)
{
	mutex_lock(&mindone_panel_cmdq_mutex);
}

void mindone_panel_command_unlock(void)
{
	mutex_unlock(&mindone_panel_cmdq_mutex);
}

int mindone_panel_state(void *context, u32 field)
{
	struct lcm *ctx = context;

	switch (field) {
	case 0:
		return READ_ONCE(ctx->prepared);
	case 1:
		return READ_ONCE(ctx->enabled);
	case 2:
		return READ_ONCE(ctx->error);
	default:
		return -EINVAL;
	}
}

void mindone_panel_set_state(void *context, u32 field, int value)
{
	struct lcm *ctx = context;

	switch (field) {
	case 0:
		WRITE_ONCE(ctx->prepared, value != 0);
		break;
	case 1:
		WRITE_ONCE(ctx->enabled, value != 0);
		break;
	case 2:
		WRITE_ONCE(ctx->error, value);
		break;
	default:
		break;
	}
}

static struct gpio_desc *mindone_panel_gpio_descriptor(struct lcm *ctx, u32 pin)
{
	switch (pin) {
	case 0:
		return ctx->reset_gpio;
	case 1:
		return ctx->avdd_en_gpio;
	case 2:
		return ctx->disp_pwm_gpio;
	default:
		return NULL;
	}
}

void mindone_panel_gpio(void *context, u32 pin, int value)
{
	gpiod_set_value(mindone_panel_gpio_descriptor(context, pin), value);
}

u8 mindone_panel_has_gpio(void *context, u32 pin)
{
	return mindone_panel_gpio_descriptor(context, pin) != NULL;
}

void mindone_panel_sleep(void *context, u32 milliseconds)
{
	msleep(milliseconds);
}

long mindone_panel_write(void *context, u8 generic, const u8 *data, size_t length)
{
	struct lcm *ctx = context;
	struct mipi_dsi_device *dsi = to_mipi_dsi_device(ctx->dev);
	ssize_t ret;

	ret = generic ? mipi_dsi_generic_write(dsi, data, length) :
		mipi_dsi_dcs_write_buffer(dsi, data, length);
	if (ret < 0)
		dev_err(ctx->dev, "error %zd writing seq: %ph\n", ret, data);
	return ret;
}

u8 mindone_panel_level(void)
{
	return READ_ONCE(bl_tb0[1]);
}

int mindone_panel_backlight(void *context, u8 enabled)
{
	struct lcm *ctx = context;

	if (!ctx->backlight)
		return 0;
	ctx->backlight->props.power = enabled ? FB_BLANK_UNBLANK : FB_BLANK_POWERDOWN;
	return backlight_update_status(ctx->backlight);
}

void mindone_panel_touch_reset(void *context)
{
	struct lcm *ctx = context;

#if defined(CONFIG_MTK_PANEL_EXT)
	mtk_panel_tch_rst(&ctx->panel);
#endif
}

void mindone_panel_log_pm_state(void *context, u8 prepared, u8 enabled)
{
	struct lcm *ctx = context;

	dev_err(ctx->dev,
		"MINDONE-PANEL-PM: prepared=%d enabled=%d observed at suspend entry\n",
		prepared, enabled);
}

void mindone_panel_log_cleanup(void *context, int error)
{
	struct lcm *ctx = context;

	dev_err(ctx->dev,
		"MINDONE-PANEL-UNPREPARE: DSI error %d after rail-off cleanup\n", error);
}

struct mindone_panel_cmdq {
	void *dsi;
	dcs_write_gce callback;
	void *handle;
};

void mindone_panel_cmdq_set_level(u8 level)
{
	WRITE_ONCE(bl_tb0[1], level);
}

u8 mindone_panel_cmdq_available(void *context)
{
	struct mindone_panel_cmdq *command = context;

	return command->callback != NULL;
}

void mindone_panel_cmdq_emit(void *context)
{
	struct mindone_panel_cmdq *command = context;

	command->callback(command->dsi, command->handle, bl_tb0, ARRAY_SIZE(bl_tb0));
}

static int lcm_disable(struct drm_panel *panel)
{
	return mindone_panel_call(panel_to_lcm(panel), PANEL_OP_DISABLE, 0);
}

static int lcm_unprepare(struct drm_panel *panel)
{
	return mindone_panel_call(panel_to_lcm(panel), PANEL_OP_UNPREPARE, 0);
}

static int lcm_prepare(struct drm_panel *panel)
{
	return mindone_panel_call(panel_to_lcm(panel), PANEL_OP_PREPARE, 0);
}

static int lcm_enable(struct drm_panel *panel)
{
	return mindone_panel_call(panel_to_lcm(panel), PANEL_OP_ENABLE, 0);
}

#define HFP 12
#define HSA 4
#define HBP 12
#define VFP 12
#define VSA 4
#define VBP 12
#define HAC 1080
#define VAC 1240
#define PCLK_KHZ 126444
#define PHYSICAL_WIDTH_UM 67060
#define PHYSICAL_HEIGHT_UM 77000

static const struct drm_display_mode default_mode = {
	.clock = PCLK_KHZ,
	.hdisplay = HAC,
	.hsync_start = HAC + HFP,
	.hsync_end = HAC + HFP + HSA,
	.htotal = HAC + HFP + HSA + HBP,
	.vdisplay = VAC,
	.vsync_start = VAC + VFP,
	.vsync_end = VAC + VFP + VSA,
	.vtotal = VAC + VFP + VSA + VBP,
	.width_mm = PHYSICAL_WIDTH_UM / 1000,
	.height_mm = PHYSICAL_HEIGHT_UM / 1000,
};

static int lcm_get_modes(struct drm_panel *panel, struct drm_connector *connector)
{
	struct drm_display_mode *mode;

	mode = drm_mode_duplicate(connector->dev, &default_mode);
	if (!mode) {
		dev_err(connector->dev->dev, "failed to add mode %ux%u@%u\n",
			default_mode.hdisplay, default_mode.vdisplay,
			drm_mode_vrefresh(&default_mode));
		return -ENOMEM;
	}

	drm_mode_set_name(mode);
	mode->type = DRM_MODE_TYPE_DRIVER | DRM_MODE_TYPE_PREFERRED;
	drm_mode_probed_add(connector, mode);

	connector->display_info.width_mm = mode->width_mm;
	connector->display_info.height_mm = mode->height_mm;

	return 1;
}

static const struct drm_panel_funcs lcm_drm_funcs = {
	.disable = lcm_disable,
	.unprepare = lcm_unprepare,
	.prepare = lcm_prepare,
	.enable = lcm_enable,
	.get_modes = lcm_get_modes,
};

#if defined(CONFIG_MTK_PANEL_EXT)
static struct mtk_panel_params ext_params = {
	.pll_clk = 379,
	.physical_width_um = PHYSICAL_WIDTH_UM,
	.physical_height_um = PHYSICAL_HEIGHT_UM,
	.cust_esd_check = 1,
	.esd_check_enable = 1,
	.lcm_esd_check_table[0] = {
		.cmd = 0x0A,
		.count = 1,
		.para_list[0] = 0x9C,
	},
};

static int panel_ext_reset(struct drm_panel *panel, int on)
{
	return mindone_panel_call(panel_to_lcm(panel), PANEL_OP_RESET, on);
}

static int panel_ata_check(struct drm_panel *panel)
{
	return mindone_panel_call(panel_to_lcm(panel), PANEL_OP_ATA_CHECK, 0);
}

static int lcm_setbacklight_cmdq(void *dsi, dcs_write_gce cb, void *handle,
				 unsigned int level)
{
	struct mindone_panel_cmdq command = { dsi, cb, handle };

	return mindone_panel_brightness(&command, level);
}

static int lcm_ext_param_set(struct drm_panel *panel,
			     struct drm_connector *connector,
			     unsigned int mode)
{
	return 0;
}

static struct mtk_panel_funcs ext_funcs = {
	.reset = panel_ext_reset,
	.ext_param_set = lcm_ext_param_set,
	.ata_check = panel_ata_check,
	.set_backlight_cmdq = lcm_setbacklight_cmdq,
};
#endif

static int mindone_panel_pm_event(struct notifier_block *nb,
				  unsigned long event, void *unused)
{
	struct lcm *ctx = container_of(nb, struct lcm, pm_notifier);

	if (event != PM_SUSPEND_PREPARE)
		return NOTIFY_DONE;

	mindone_panel_call(ctx, PANEL_OP_SUSPEND_OBSERVE, 0);
	return NOTIFY_DONE;
}

static void mindone_panel_pm_release(void *data)
{
	struct lcm *ctx = data;

	if (ctx->pm_registered) {
		unregister_pm_notifier(&ctx->pm_notifier);
		ctx->pm_registered = false;
	}
}

static int lcm_probe(struct mipi_dsi_device *dsi)
{
	struct device *dev = &dsi->dev;
	struct device_node *dsi_node, *remote_node = NULL;
	struct device_node *backlight;
	struct lcm *ctx;
	int ret;
	bool attached = false;

	dsi_node = of_get_parent(dev->of_node);
	if (dsi_node) {
		remote_node = mindone_dsi_get_active_panel(dsi_node);
		of_node_put(dsi_node);
		if (!remote_node) {
			dev_info(dev, "No panel connected,skip probe lcm\n");
			return -ENODEV;
		}
	}
	if (remote_node != dev->of_node) {
		of_node_put(remote_node);
		dev_info(dev, "%s:ch13726a + skip probe due to not current lcm\n", __func__);
		return -ENODEV;
	}
	of_node_put(remote_node);

	ctx = devm_kzalloc(dev, sizeof(*ctx), GFP_KERNEL);
	if (!ctx)
		return -ENOMEM;

	mutex_init(&ctx->operation_lock);
	mipi_dsi_set_drvdata(dsi, ctx);
	ctx->dev = dev;

	dsi->lanes = 4;
	dsi->format = MIPI_DSI_FMT_RGB888;
	dsi->mode_flags = MIPI_DSI_MODE_VIDEO | MIPI_DSI_MODE_VIDEO_SYNC_PULSE |
			  MIPI_DSI_MODE_LPM | MIPI_DSI_MODE_NO_EOT_PACKET |
			  MIPI_DSI_CLOCK_NON_CONTINUOUS;

	backlight = of_parse_phandle(dev->of_node, "backlight", 0);
	if (backlight) {
		ctx->backlight = of_find_backlight_by_node(backlight);
		of_node_put(backlight);
		if (!ctx->backlight)
			return -EPROBE_DEFER;
	}

	ctx->reset_gpio = devm_gpiod_get(dev, "reset", GPIOD_OUT_HIGH);
	if (IS_ERR(ctx->reset_gpio)) {
		ret = PTR_ERR(ctx->reset_gpio);
		dev_err(dev, "cannot get reset-gpios %ld\n", (long)ret);
		return ret;
	}

	ctx->avdd_en_gpio = devm_gpiod_get(dev, "avdd-en", GPIOD_OUT_HIGH);
	if (IS_ERR(ctx->avdd_en_gpio)) {
		ret = PTR_ERR(ctx->avdd_en_gpio);
		dev_err(dev, "cannot get avdd-en-gpios %ld\n", (long)ret);
		return ret;
	}

	ctx->disp_pwm_gpio = devm_gpiod_get(dev, "disp-pwm", GPIOD_OUT_HIGH);
	if (IS_ERR(ctx->disp_pwm_gpio)) {
		ret = PTR_ERR(ctx->disp_pwm_gpio);
		dev_err(dev, "cannot get disp-pwm-gpios %ld\n", (long)ret);
		return ret;
	}

	mindone_panel_call(ctx, PANEL_OP_BOOT_STATE, 0);

	drm_panel_init(&ctx->panel, dev, &lcm_drm_funcs, DRM_MODE_CONNECTOR_DSI);
	drm_panel_add(&ctx->panel);

	ctx->pm_notifier.notifier_call = mindone_panel_pm_event;
	ret = register_pm_notifier(&ctx->pm_notifier);
	if (ret)
		goto remove_panel;
	ctx->pm_registered = true;
	ret = devm_add_action_or_reset(dev, mindone_panel_pm_release, ctx);
	if (ret)
		goto remove_panel;

	ret = mipi_dsi_attach(dsi);
	if (ret < 0)
		goto release_pm;
	attached = true;

#if defined(CONFIG_MTK_PANEL_EXT)
	ret = mtk_panel_ext_create(dev, &ext_params, &ext_funcs, &ctx->panel);
	if (ret < 0)
		goto release_pm;
	mtk_panel_tch_handle_reg(&ctx->panel);
#endif

	return ret;
release_pm:
	mindone_panel_pm_release(ctx);
	if (attached)
		mipi_dsi_detach(dsi);
remove_panel:
	drm_panel_remove(&ctx->panel);
	return ret;
}

static void lcm_remove(struct mipi_dsi_device *dsi)
{
	struct lcm *ctx = mipi_dsi_get_drvdata(dsi);
#if defined(CONFIG_MTK_PANEL_EXT)
	struct mtk_panel_ctx *ext_ctx = find_panel_ctx(&ctx->panel);
#endif

	mindone_panel_pm_release(ctx);
	mutex_lock(&ctx->operation_lock);
	mipi_dsi_detach(dsi);
	drm_panel_remove(&ctx->panel);
#if defined(CONFIG_MTK_PANEL_EXT)
	if (ext_ctx) {
		mtk_panel_detach(ext_ctx);
		mtk_panel_remove(ext_ctx);
	}
#endif
	mutex_unlock(&ctx->operation_lock);
}

static const struct of_device_id lcm_of_match[] = {
	{ .compatible = "ch13726a,boe,mipi4,hdp,vdo", },
	{ }
};
MODULE_DEVICE_TABLE(of, lcm_of_match);

static struct mipi_dsi_driver lcm_driver = {
	.probe = lcm_probe,
	.remove = lcm_remove,
	.driver = {
		.name = "panel-alpha-ch13726a-vdo-120hz-hfp",
		.owner = THIS_MODULE,
		.of_match_table = lcm_of_match,
	},
};

int mindone_panel_driver_register(void)
{
	return mipi_dsi_driver_register(&lcm_driver);
}

void mindone_panel_driver_unregister(void)
{
	mipi_dsi_driver_unregister(&lcm_driver);
}
