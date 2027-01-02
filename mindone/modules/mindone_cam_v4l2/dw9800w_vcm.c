// SPDX-License-Identifier: GPL-2.0
/* Copyright (C) 2026 The LineageOS Project */
#include <linux/delay.h>
#include <linux/i2c.h>
#include <linux/ktime.h>
#include <linux/module.h>
#include <linux/mutex.h>
#include <linux/of.h>
#include <linux/pm_runtime.h>
#include <linux/regulator/consumer.h>
#include <linux/spinlock.h>
#include <media/v4l2-async.h>
#include <media/v4l2-ctrls.h>
#include <media/v4l2-device.h>
#include <media/v4l2-event.h>
#include <media/v4l2-subdev.h>

#include "mindone_cam_v4l2.h"

#define DW9800W_MAX_FOCUS_POS		1023
#define DW9800W_REG_CONTROL		0x02
#define DW9800W_REG_VCM_MSB		0x03
#define DW9800W_REG_VCM_LSB		0x04
#define DW9800W_REG_MODE		0x06
#define DW9800W_REG_RESONANCE		0x07
#define DW9800W_SOFT_LAND_STEP		128
#define DW9800W_SOFT_LAND_DELAY_MS	5
#define DW9800W_SAC3_SETTLE_NS		14000000ULL
#define DW9800W_SAC3_MID_SETTLE_NS	10000000ULL
#define DW9800W_SAC3_SMALL_SETTLE_NS	6000000ULL
#define DW9800W_SAC3_SMALL_STEP		40U
#define DW9800W_SAC3_MID_STEP		128U
#define DW9800W_AUTOSUSPEND_MS		4000

struct dw9800w_vcm {
	struct i2c_client *client;
	struct regulator *vcamio;
	struct regulator *vdd;
	struct v4l2_subdev sd;
	struct v4l2_ctrl_handler ctrl_handler;
	struct v4l2_ctrl *focus;
	struct mutex lock;
	spinlock_t state_lock;
	u16 current_pos;
	u16 target_pos;
	u16 last_step;
	int open_count;
	u64 last_move_boottime_ns;
	bool initialized;
	bool power_on;
};

static inline struct dw9800w_vcm *to_dw9800w(struct v4l2_subdev *sd)
{
	return container_of(sd, struct dw9800w_vcm, sd);
}

static u64 dw9800w_settle_ns(u16 step)
{
	if (!step)
		return 0ULL;
	if (step <= DW9800W_SAC3_SMALL_STEP)
		return DW9800W_SAC3_SMALL_SETTLE_NS;
	if (step <= DW9800W_SAC3_MID_STEP)
		return DW9800W_SAC3_MID_SETTLE_NS;
	return DW9800W_SAC3_SETTLE_NS;
}

static void dw9800w_update_cached(struct dw9800w_vcm *vcm, u16 pos, u16 step, u64 ts_ns)
{
	unsigned long flags;

	spin_lock_irqsave(&vcm->state_lock, flags);
	vcm->current_pos = pos;
	vcm->last_step = step;
	vcm->last_move_boottime_ns = ts_ns;
	spin_unlock_irqrestore(&vcm->state_lock, flags);
}

static int dw9800w_write_byte(struct dw9800w_vcm *vcm, u8 reg, u8 val)
{
	u8 buf[2] = { reg, val };
	int ret;

	ret = i2c_master_send(vcm->client, buf, sizeof(buf));
	return ret == sizeof(buf) ? 0 : (ret < 0 ? ret : -EIO);
}

static int dw9800w_read_byte(struct dw9800w_vcm *vcm, u8 reg, u8 *val)
{
	struct i2c_msg msgs[2] = {
		{
			.addr = vcm->client->addr,
			.flags = 0,
			.len = 1,
			.buf = &reg,
		},
		{
			.addr = vcm->client->addr,
			.flags = I2C_M_RD,
			.len = 1,
			.buf = val,
		},
	};
	int ret;

	ret = i2c_transfer(vcm->client->adapter, msgs, ARRAY_SIZE(msgs));
	return ret == ARRAY_SIZE(msgs) ? 0 : (ret < 0 ? ret : -EIO);
}

static int dw9800w_write_pos(struct dw9800w_vcm *vcm, u16 pos)
{
	u8 buf[3] = {
		DW9800W_REG_VCM_MSB,
		(u8)((pos >> 8) & 0x03),
		(u8)(pos & 0xff),
	};
	u16 prev = vcm->current_pos;
	u16 step = pos > prev ? pos - prev : prev - pos;
	int ret;

	ret = i2c_master_send(vcm->client, buf, sizeof(buf));
	if (ret != sizeof(buf))
		return ret < 0 ? ret : -EIO;
	dw9800w_update_cached(vcm, pos, step, ktime_get_boottime_ns());
	return 0;
}

static int dw9800w_read_pos(struct dw9800w_vcm *vcm, u16 *pos)
{
	u8 msb = 0;
	u8 lsb = 0;
	int ret;

	ret = dw9800w_read_byte(vcm, DW9800W_REG_VCM_MSB, &msb);
	if (ret)
		return ret;
	ret = dw9800w_read_byte(vcm, DW9800W_REG_VCM_LSB, &lsb);
	if (ret)
		return ret;
	*pos = ((u16)(msb & 0x03) << 8) | lsb;
	return 0;
}

static int dw9800w_hw_init(struct dw9800w_vcm *vcm)
{
	u16 pos = 0;
	int ret;

	ret = dw9800w_write_byte(vcm, DW9800W_REG_CONTROL, 0x01);
	if (ret)
		return ret;
	usleep_range(100, 150);

	ret = dw9800w_write_byte(vcm, DW9800W_REG_CONTROL, 0x00);
	if (ret)
		return ret;
	usleep_range(100, 150);

	ret = dw9800w_write_byte(vcm, DW9800W_REG_CONTROL, 0x02);
	if (ret)
		return ret;
	ret = dw9800w_write_byte(vcm, DW9800W_REG_MODE, 0x40);
	if (ret)
		return ret;
	ret = dw9800w_write_byte(vcm, DW9800W_REG_RESONANCE, 0x60);
	if (ret)
		return ret;
	usleep_range(100, 150);

	if (dw9800w_read_pos(vcm, &pos) == 0)
		dw9800w_update_cached(vcm, pos, 0, ktime_get_boottime_ns());
	else
		dw9800w_update_cached(vcm, 0, 0, ktime_get_boottime_ns());
	vcm->initialized = true;

	if (vcm->target_pos && vcm->target_pos != vcm->current_pos)
		dw9800w_write_pos(vcm, vcm->target_pos);
	return 0;
}

static bool dw9800w_soft_land(struct dw9800w_vcm *vcm, bool abort_on_open)
{
	u16 pos = vcm->current_pos;

	while (pos > 0) {
		if (abort_on_open) {
			unsigned long flags;
			bool reopened;

			spin_lock_irqsave(&vcm->state_lock, flags);
			reopened = vcm->open_count > 0;
			spin_unlock_irqrestore(&vcm->state_lock, flags);
			if (reopened) {
				if (vcm->target_pos != vcm->current_pos)
					dw9800w_write_pos(vcm, vcm->target_pos);
				return false;
			}
		}
		pos = pos > DW9800W_SOFT_LAND_STEP ? pos - DW9800W_SOFT_LAND_STEP : 0;
		if (dw9800w_write_pos(vcm, pos) < 0)
			break;
		msleep(DW9800W_SOFT_LAND_DELAY_MS);
	}
	if (abort_on_open) {
		unsigned long flags;
		bool reopened;

		spin_lock_irqsave(&vcm->state_lock, flags);
		reopened = vcm->open_count > 0;
		spin_unlock_irqrestore(&vcm->state_lock, flags);
		if (reopened) {
			if (vcm->target_pos != vcm->current_pos)
				dw9800w_write_pos(vcm, vcm->target_pos);
			return false;
		}
	}
	dw9800w_write_byte(vcm, DW9800W_REG_CONTROL, 0x01);
	dw9800w_update_cached(vcm, 0, 0, ktime_get_boottime_ns());
	vcm->initialized = false;
	return true;
}

static int dw9800w_set_ctrl(struct v4l2_ctrl *ctrl)
{
	struct dw9800w_vcm *vcm =
		container_of(ctrl->handler, struct dw9800w_vcm, ctrl_handler);
	u16 pos;
	int ret = 0;

	if (ctrl->id != V4L2_CID_FOCUS_ABSOLUTE)
		return -EINVAL;

	pos = (u16)clamp_t(int, ctrl->val, 0, DW9800W_MAX_FOCUS_POS);
	mutex_lock(&vcm->lock);
	vcm->target_pos = pos;
	if (vcm->initialized && vcm->current_pos == pos) {
		mutex_unlock(&vcm->lock);
		return 0;
	}
	mutex_unlock(&vcm->lock);

	if (pm_runtime_get_if_in_use(&vcm->client->dev) <= 0)
		return 0;

	mutex_lock(&vcm->lock);
	if (!vcm->initialized) {
		ret = dw9800w_hw_init(vcm);
		if (ret)
			goto out_unlock;
	}
	pos = vcm->target_pos;
	if (vcm->current_pos != pos)
		ret = dw9800w_write_pos(vcm, pos);
out_unlock:
	mutex_unlock(&vcm->lock);
	pm_runtime_mark_last_busy(&vcm->client->dev);
	pm_runtime_put_autosuspend(&vcm->client->dev);
	return ret;
}

static const struct v4l2_ctrl_ops dw9800w_ctrl_ops = {
	.s_ctrl = dw9800w_set_ctrl,
};

static long dw9800w_command(struct v4l2_subdev *sd, unsigned int cmd, void *arg)
{
	struct dw9800w_vcm *vcm = to_dw9800w(sd);
	struct mindone_vcm_state *st = arg;
	unsigned long flags;
	u64 now_ns;
	u16 step;

	if (cmd != MINDONE_V4L2_CMD_GET_VCM_POS || !st)
		return -ENOTTY;

	now_ns = ktime_get_boottime_ns();
	spin_lock_irqsave(&vcm->state_lock, flags);
	st->position = vcm->current_pos;
	st->last_move_boottime_ns = vcm->last_move_boottime_ns;
	step = vcm->last_step;
	spin_unlock_irqrestore(&vcm->state_lock, flags);
	st->settled = (now_ns >= st->last_move_boottime_ns + dw9800w_settle_ns(step)) ? 1U : 0U;
	return 0;
}

static int dw9800w_open(struct v4l2_subdev *sd, struct v4l2_subdev_fh *fh)
{
	struct dw9800w_vcm *vcm = to_dw9800w(sd);
	unsigned long flags;
	int ret;

	spin_lock_irqsave(&vcm->state_lock, flags);
	vcm->open_count++;
	spin_unlock_irqrestore(&vcm->state_lock, flags);

	ret = pm_runtime_resume_and_get(&vcm->client->dev);
	if (ret < 0) {
		spin_lock_irqsave(&vcm->state_lock, flags);
		if (vcm->open_count > 0)
			vcm->open_count--;
		spin_unlock_irqrestore(&vcm->state_lock, flags);
	}
	return ret;
}

static int dw9800w_close(struct v4l2_subdev *sd, struct v4l2_subdev_fh *fh)
{
	struct dw9800w_vcm *vcm = to_dw9800w(sd);
	unsigned long flags;

	spin_lock_irqsave(&vcm->state_lock, flags);
	if (vcm->open_count > 0)
		vcm->open_count--;
	spin_unlock_irqrestore(&vcm->state_lock, flags);

	pm_runtime_mark_last_busy(&vcm->client->dev);
	pm_runtime_put_autosuspend(&vcm->client->dev);
	return 0;
}

static const struct v4l2_subdev_internal_ops dw9800w_internal_ops = {
	.open = dw9800w_open,
	.close = dw9800w_close,
};

static const struct v4l2_subdev_core_ops dw9800w_core_ops = {
	.command = dw9800w_command,
	.subscribe_event = v4l2_ctrl_subdev_subscribe_event,
	.unsubscribe_event = v4l2_event_subdev_unsubscribe,
};

static const struct v4l2_subdev_ops dw9800w_subdev_ops = {
	.core = &dw9800w_core_ops,
};

static int dw9800w_power_on_locked(struct dw9800w_vcm *vcm)
{
	int ret;

	if (vcm->power_on)
		return 0;
	if (vcm->vcamio) {
		ret = regulator_enable(vcm->vcamio);
		if (ret)
			return ret;
	}
	if (vcm->vdd) {
		ret = regulator_enable(vcm->vdd);
		if (ret) {
			if (vcm->vcamio)
				regulator_disable(vcm->vcamio);
			return ret;
		}
	}
	vcm->power_on = true;
	return 0;
}

static void dw9800w_power_off_locked(struct dw9800w_vcm *vcm)
{
	if (!vcm->power_on)
		return;
	if (vcm->vdd)
		regulator_disable(vcm->vdd);
	if (vcm->vcamio)
		regulator_disable(vcm->vcamio);
	vcm->power_on = false;
}

static int dw9800w_runtime_resume(struct device *dev)
{
	struct v4l2_subdev *sd = dev_get_drvdata(dev);
	struct dw9800w_vcm *vcm = to_dw9800w(sd);
	int ret;

	mutex_lock(&vcm->lock);
	ret = dw9800w_power_on_locked(vcm);
	if (ret) {
		mutex_unlock(&vcm->lock);
		return ret;
	}
	ret = dw9800w_hw_init(vcm);
	if (ret)
		dw9800w_power_off_locked(vcm);
	mutex_unlock(&vcm->lock);
	return ret;
}

static int dw9800w_runtime_suspend(struct device *dev)
{
	struct v4l2_subdev *sd = dev_get_drvdata(dev);
	struct dw9800w_vcm *vcm = to_dw9800w(sd);
	bool landed = true;

	mutex_lock(&vcm->lock);
	if (vcm->initialized)
		landed = dw9800w_soft_land(vcm, true);
	if (landed)
		dw9800w_power_off_locked(vcm);
	mutex_unlock(&vcm->lock);

	return landed ? 0 : -EBUSY;
}

static int dw9800w_suspend(struct device *dev)
{
	struct v4l2_subdev *sd = dev_get_drvdata(dev);
	struct dw9800w_vcm *vcm = to_dw9800w(sd);

	if (pm_runtime_status_suspended(dev))
		return 0;

	mutex_lock(&vcm->lock);
	if (vcm->initialized)
		dw9800w_soft_land(vcm, false);
	dw9800w_power_off_locked(vcm);
	mutex_unlock(&vcm->lock);
	return 0;
}

static int dw9800w_resume(struct device *dev)
{
	int ret;

	if (pm_runtime_status_suspended(dev))
		return 0;

	ret = dw9800w_runtime_resume(dev);
	if (ret) {
		pm_runtime_disable(dev);
		pm_runtime_set_suspended(dev);
		pm_runtime_enable(dev);
	}
	return ret;
}

static ssize_t position_show(struct device *dev, struct device_attribute *attr, char *buf)
{
	struct v4l2_subdev *sd = dev_get_drvdata(dev);
	struct dw9800w_vcm *vcm = to_dw9800w(sd);
	unsigned long flags;
	u16 pos;
	u16 step;
	u64 ts;
	u64 now_ns = ktime_get_boottime_ns();
	unsigned int settled;

	spin_lock_irqsave(&vcm->state_lock, flags);
	pos = vcm->current_pos;
	step = vcm->last_step;
	ts = vcm->last_move_boottime_ns;
	spin_unlock_irqrestore(&vcm->state_lock, flags);
	settled = (now_ns >= ts + dw9800w_settle_ns(step)) ? 1U : 0U;
	return sysfs_emit(buf, "%u %llu %u\n", pos, ts, settled);
}
static DEVICE_ATTR_RO(position);

static int dw9800w_probe(struct i2c_client *client)
{
	struct dw9800w_vcm *vcm;
	int ret;

	vcm = devm_kzalloc(&client->dev, sizeof(*vcm), GFP_KERNEL);
	if (!vcm)
		return -ENOMEM;

	vcm->client = client;
	mutex_init(&vcm->lock);
	spin_lock_init(&vcm->state_lock);

	vcm->vcamio = devm_regulator_get_optional(&client->dev, "vcamio");
	if (IS_ERR(vcm->vcamio)) {
		ret = PTR_ERR(vcm->vcamio);
		if (ret == -EPROBE_DEFER)
			return ret;
		vcm->vcamio = NULL;
	}

	vcm->vdd = devm_regulator_get_optional(&client->dev, "vdd");
	if (IS_ERR(vcm->vdd)) {
		ret = PTR_ERR(vcm->vdd);
		if (ret == -EPROBE_DEFER)
			return ret;
		vcm->vdd = NULL;
	}

	v4l2_i2c_subdev_init(&vcm->sd, client, &dw9800w_subdev_ops);
	vcm->sd.internal_ops = &dw9800w_internal_ops;
	vcm->sd.flags |= V4L2_SUBDEV_FL_HAS_DEVNODE | V4L2_SUBDEV_FL_HAS_EVENTS;
	vcm->sd.entity.function = MEDIA_ENT_F_LENS;

	ret = v4l2_ctrl_handler_init(&vcm->ctrl_handler, 1);
	if (ret)
		return ret;
	vcm->focus = v4l2_ctrl_new_std(&vcm->ctrl_handler, &dw9800w_ctrl_ops,
				       V4L2_CID_FOCUS_ABSOLUTE, 0,
				       DW9800W_MAX_FOCUS_POS, 1, 0);
	if (vcm->ctrl_handler.error) {
		ret = vcm->ctrl_handler.error;
		goto err_ctrl;
	}
	vcm->sd.ctrl_handler = &vcm->ctrl_handler;

	ret = media_entity_pads_init(&vcm->sd.entity, 0, NULL);
	if (ret)
		goto err_ctrl;

	ret = device_create_file(&client->dev, &dev_attr_position);
	if (ret)
		goto err_entity;

	pm_runtime_set_suspended(&client->dev);
	pm_runtime_set_autosuspend_delay(&client->dev, DW9800W_AUTOSUSPEND_MS);
	pm_runtime_use_autosuspend(&client->dev);
	pm_runtime_enable(&client->dev);

	ret = v4l2_async_register_subdev(&vcm->sd);
	if (ret)
		goto err_pm;

	return 0;

err_pm:
	device_remove_file(&client->dev, &dev_attr_position);
	pm_runtime_disable(&client->dev);
	pm_runtime_dont_use_autosuspend(&client->dev);
err_entity:
	media_entity_cleanup(&vcm->sd.entity);
err_ctrl:
	v4l2_ctrl_handler_free(&vcm->ctrl_handler);
	return ret;
}

static void dw9800w_remove(struct i2c_client *client)
{
	struct v4l2_subdev *sd = i2c_get_clientdata(client);
	struct dw9800w_vcm *vcm = to_dw9800w(sd);

	v4l2_async_unregister_subdev(&vcm->sd);
	device_remove_file(&client->dev, &dev_attr_position);
	pm_runtime_disable(&client->dev);
	pm_runtime_dont_use_autosuspend(&client->dev);
	if (!pm_runtime_status_suspended(&client->dev))
		dw9800w_suspend(&client->dev);
	pm_runtime_set_suspended(&client->dev);
	media_entity_cleanup(&vcm->sd.entity);
	v4l2_ctrl_handler_free(&vcm->ctrl_handler);
}

static const struct dev_pm_ops dw9800w_pm_ops = {
	SET_SYSTEM_SLEEP_PM_OPS(dw9800w_suspend, dw9800w_resume)
	SET_RUNTIME_PM_OPS(dw9800w_runtime_suspend, dw9800w_runtime_resume, NULL)
};

static const struct of_device_id dw9800w_of_match[] = {
	{ .compatible = "dongwoon,dw9800w-mindone" },
	{ }
};
MODULE_DEVICE_TABLE(of, dw9800w_of_match);

static struct i2c_driver dw9800w_vcm_driver = {
	.driver = {
		.name = "dw9800w-vcm",
		.of_match_table = dw9800w_of_match,
		.pm = &dw9800w_pm_ops,
	},
	.probe = dw9800w_probe,
	.remove = dw9800w_remove,
};
module_i2c_driver(dw9800w_vcm_driver);

MODULE_DESCRIPTION("Dongwoon DW9800WAF V4L2 VCM lens actuator driver for iKKO MindOne");
MODULE_LICENSE("GPL");
