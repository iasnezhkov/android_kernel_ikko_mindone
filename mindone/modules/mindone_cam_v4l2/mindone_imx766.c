// SPDX-License-Identifier: GPL-2.0
/* Copyright (C) 2026 The LineageOS Project */
#include <linux/clk.h>
#include <linux/delay.h>
#include <linux/gpio/consumer.h>
#include <linux/i2c.h>
#include <linux/ktime.h>
#include <linux/math64.h>
#include <linux/module.h>
#include <linux/mutex.h>
#include <linux/nvmem-consumer.h>
#include <linux/of.h>
#include <linux/pinctrl/consumer.h>
#include <linux/pm_runtime.h>
#include <linux/regulator/consumer.h>
#include <linux/slab.h>
#include <linux/spinlock.h>
#include <linux/sysfs.h>
#include <linux/unaligned.h>
#include <linux/workqueue.h>
#include <media/v4l2-async.h>
#include <media/v4l2-ctrls.h>
#include <media/v4l2-device.h>
#include <media/v4l2-event.h>
#include <media/v4l2-fwnode.h>
#include <media/v4l2-subdev.h>
#include <mindone/i2c-mt65xx.h>

#include "mindone_cam_v4l2.h"
#include "mindone_imx766_regs.h"

#define IMX766_CHIP_ID			0x0766
#define IMX766_REG_CHIP_ID		0x0016
#define IMX766_REG_MODE_SELECT		0x0100
#define IMX766_REG_ORIENTATION		0x0101
#define IMX766_REG_GROUP_HOLD		0x0104
#define IMX766_REG_TEMP_EN		0x0138
#define IMX766_REG_TEMP_VAL		0x013a
#define IMX766_REG_CIT			0x0202
#define IMX766_REG_ANALOG_GAIN		0x0204
#define IMX766_REG_DIGITAL_GAIN		0x020e
#define IMX766_REG_FLL			0x0340
#define IMX766_REG_AUTO_EXTEND		0x0350
#define IMX766_REG_TEST_PATTERN		0x0601
#define IMX766_REG_FAST_MODE_TRANS	0x3010
#define IMX766_REG_LSHIFT		0x3128
#define IMX766_REG_QSC_EN		0x32d2
#define IMX766_REG_QSC_CFG		0x86a9
#define IMX766_REG_QSC_BASE		0xc800

#define IMX766_NATIVE_WIDTH		8192
#define IMX766_NATIVE_HEIGHT		6144
#define IMX766_MCLK_HZ			24000000
#define IMX766_VCAMA1_UV		1800000
#define IMX766_PCLK_BINNED_HZ		2064000000ULL
#define IMX766_PCLK_FULL_HZ		1785600000ULL
#define IMX766_MIN_GAIN_64		64
#define IMX766_MAX_GAIN_BINNED_64	4096
#define IMX766_MAX_GAIN_FULL_64		1024
#define IMX766_MIN_DGAIN_256		256
#define IMX766_MAX_DGAIN_256		4095
#define IMX766_MIN_SHUTTER		30
#define IMX766_SHUTTER_MARGIN		48
#define IMX766_MAX_FLL			0xfffc
#define IMX766_MAX_CIT_LSHIFT		7
#define IMX766_QSC_SIZE			3072
#define IMX766_BURST_CHUNK		128
#define IMX766_BUS_HZ			1000000U
#define IMX766_I2C_BATCH_MAX		64U
#define IMX766_I2C_TX_BUF_SIZE		4096U
#define IMX766_BURST_MIN_LEN		4U
#define IMX766_AUTOSUSPEND_MS		1500
#define IMX766_AUTOSUSPEND_MAX_MS	5000
#define IMX766_SOF_GUARD_MIN_NS		800000ULL
#define IMX766_SOF_GUARD_MAX_NS		2500000ULL

static unsigned int autosuspend_ms = IMX766_AUTOSUSPEND_MS;
module_param(autosuspend_ms, uint, 0644);
MODULE_PARM_DESC(autosuspend_ms, "runtime PM warm standby delay in ms (0..5000)");
#define IMX766_EEPROM_I2C_ADDR		0x50
#define IMX766_EEPROM_SIZE		8192
#define IMX766_EEPROM_OTP_VALID_OFF	0x0000
#define IMX766_EEPROM_QSC_OFF		0x109b
#define IMX766_EEPROM_READ_CHUNK	255

struct imx766_mode {
	u32 width;
	u32 height;
	u32 crop_top;
	u32 crop_height;
	u32 line_length;
	u32 frame_length;
	u32 interval_num;
	u32 interval_den;
	u64 pixel_rate;
	u32 link_freq_idx;
	bool is_quad_bayer;
	bool has_pdaf;
	u32 pdaf_width_bytes;
	u32 pdaf_height_lines;
	const struct mindone_reg8 *regs;
	size_t num_regs;
};

static const s64 imx766_link_freq_menu[] = {
	640000000LL,
	928000000LL,
};

static const char *const imx766_test_pattern_menu[] = {
	"Disabled",
	"Solid Color",
	"Color Bars",
	"Fade to Grey Color Bars",
	"PN9",
};

static const u32 imx766_bayer_codes[4] = {
	MEDIA_BUS_FMT_SRGGB10_1X10,
	MEDIA_BUS_FMT_SGRBG10_1X10,
	MEDIA_BUS_FMT_SGBRG10_1X10,
	MEDIA_BUS_FMT_SBGGR10_1X10,
};

static const struct imx766_mode imx766_modes[] = {
	{
		.width = 4096,
		.height = 3072,
		.crop_top = 0,
		.crop_height = 6144,
		.line_length = 23424,
		.frame_length = 3164,
		.interval_num = 1077,
		.interval_den = 30000,
		.pixel_rate = IMX766_PCLK_BINNED_HZ,
		.link_freq_idx = 0,
		.is_quad_bayer = false,
		.has_pdaf = true,
		.pdaf_width_bytes = 2560,
		.pdaf_height_lines = 768,
		.regs = mindone_imx766_mode_12mp_regs,
		.num_regs = ARRAY_SIZE(mindone_imx766_mode_12mp_regs),
	},
	{
		.width = 4096,
		.height = 2304,
		.crop_top = 768,
		.crop_height = 4608,
		.line_length = 23424,
		.frame_length = 2937,
		.interval_num = 1,
		.interval_den = 30,
		.pixel_rate = IMX766_PCLK_BINNED_HZ,
		.link_freq_idx = 0,
		.is_quad_bayer = false,
		.has_pdaf = true,
		.pdaf_width_bytes = 2560,
		.pdaf_height_lines = 576,
		.regs = mindone_imx766_mode_video_4k_regs,
		.num_regs = ARRAY_SIZE(mindone_imx766_mode_video_4k_regs),
	},
	{
		.width = 2048,
		.height = 1152,
		.crop_top = 768,
		.crop_height = 4608,
		.line_length = 14336,
		.frame_length = 2400,
		.interval_num = 1,
		.interval_den = 60,
		.pixel_rate = IMX766_PCLK_BINNED_HZ,
		.link_freq_idx = 0,
		.is_quad_bayer = false,
		.has_pdaf = true,
		.pdaf_width_bytes = 1280,
		.pdaf_height_lines = 288,
		.regs = mindone_imx766_mode_60fps_regs,
		.num_regs = ARRAY_SIZE(mindone_imx766_mode_60fps_regs),
	},
	{
		.width = 2048,
		.height = 1152,
		.crop_top = 768,
		.crop_height = 4608,
		.line_length = 14336,
		.frame_length = 1200,
		.interval_num = 1,
		.interval_den = 120,
		.pixel_rate = IMX766_PCLK_BINNED_HZ,
		.link_freq_idx = 0,
		.is_quad_bayer = false,
		.has_pdaf = true,
		.pdaf_width_bytes = 1280,
		.pdaf_height_lines = 288,
		.regs = mindone_imx766_mode_120fps_regs,
		.num_regs = ARRAY_SIZE(mindone_imx766_mode_120fps_regs),
	},
	{
		.width = 8192,
		.height = 6144,
		.crop_top = 0,
		.crop_height = 6144,
		.line_length = 27648,
		.frame_length = 6458,
		.interval_num = 1,
		.interval_den = 10,
		.pixel_rate = IMX766_PCLK_FULL_HZ,
		.link_freq_idx = 1,
		.is_quad_bayer = true,
		.has_pdaf = false,
		.pdaf_width_bytes = 0,
		.pdaf_height_lines = 0,
		.regs = mindone_imx766_mode_50mp_regs,
		.num_regs = ARRAY_SIZE(mindone_imx766_mode_50mp_regs),
	},
	{
		.width = 2048,
		.height = 1536,
		.crop_top = 0,
		.crop_height = 6144,
		.line_length = 14336,
		.frame_length = 2400,
		.interval_num = 1,
		.interval_den = 60,
		.pixel_rate = IMX766_PCLK_BINNED_HZ,
		.link_freq_idx = 0,
		.is_quad_bayer = false,
		.has_pdaf = true,
		.pdaf_width_bytes = 1280,
		.pdaf_height_lines = 384,
		.regs = mindone_imx766_mode_4_3_binned_regs,
		.num_regs = ARRAY_SIZE(mindone_imx766_mode_4_3_binned_regs),
	},
};

struct mindone_imx766 {
	struct i2c_client *client;
	struct v4l2_subdev sd;
	struct media_pad pad;
	struct v4l2_ctrl_handler ctrl_handler;
	struct v4l2_ctrl *pixel_rate;
	struct v4l2_ctrl *link_freq;
	struct v4l2_ctrl *hblank;
	struct v4l2_ctrl *ae_cluster[4];
	struct v4l2_ctrl *vblank;
	struct v4l2_ctrl *exposure;
	struct v4l2_ctrl *analogue_gain;
	struct v4l2_ctrl *digital_gain;
	struct v4l2_ctrl *hflip;
	struct v4l2_ctrl *vflip;
	struct v4l2_ctrl *test_pattern;
	struct clk *mclk;
	struct clk *mclk_src;
	struct pinctrl *pinctrl;
	struct pinctrl_state *pins_mclk_on;
	struct pinctrl_state *pins_mclk_off;
	struct gpio_desc *reset_gpio;
	struct gpio_desc *vcama_gpio;
	struct gpio_desc *vcamd_gpio;
	struct gpio_desc *vcamio_gpio;
	struct gpio_desc *vcamaf_gpio;
	struct regulator *vcama1_reg;
	struct regulator *vcamio_reg;
	struct regulator *vcamaf_reg;
	struct i2c_client *ois_client;
	bool ois_linked;
	struct i2c_client *lens_client;
	bool lens_linked;
	struct i2c_msg i2c_msgs[IMX766_I2C_BATCH_MAX];
	u8 i2c_pkt[IMX766_I2C_BATCH_MAX][3];
	struct work_struct prewarm_work;
	struct work_struct ae_work;
	struct work_struct eeprom_work;
	spinlock_t prewarm_lock;
	spinlock_t sof_lock;
	struct mutex eeprom_lock;
	struct mutex lock;
	const struct imx766_mode *cur_mode;
	u64 last_sof_ns;
	u32 sof_fll;
	u32 next_sof_fll;
	u32 pending_vblank;
	u32 pending_exposure;
	u32 pending_gain;
	u32 pending_dgain;
	u8 sof_lshift;
	u8 next_sof_lshift;
	bool ae_pending;
	bool sof_streaming;
	u8 *eeprom_data;
	bool eeprom_attempted;
	bool eeprom_valid;
	u8 *qsc_data;
	u8 qsc_checksum;
	bool qsc_attempted;
	bool qsc_valid;
	bool qsc_uploaded;
	int lshift_reg;
	int auto_extend_reg;
	bool fast_mode_on;
	bool ois_powered;
	bool streaming;
	bool hw_initialized;
	bool removing;
	const struct imx766_mode *hw_mode;
	int hw_orientation;
	int hw_test_pattern;
	int hw_qsc_en;
	int hw_fll;
	int hw_cit;
	int hw_gain;
	int hw_dgain;
	u64 warm_reopen_count;
	u64 cold_boot_count;
};

static inline struct mindone_imx766 *to_imx766(struct v4l2_subdev *sd)
{
	return container_of(sd, struct mindone_imx766, sd);
}

static u32 imx766_code_from_flips(bool hflip, bool vflip)
{
	unsigned int idx = 0;

	if (hflip)
		idx |= BIT(0);
	if (vflip)
		idx |= BIT(1);
	return imx766_bayer_codes[idx];
}

static u32 imx766_get_format_code(struct mindone_imx766 *sensor)
{
	bool hflip = sensor->hflip && READ_ONCE(sensor->hflip->cur.val);
	bool vflip = sensor->vflip && READ_ONCE(sensor->vflip->cur.val);

	return imx766_code_from_flips(hflip, vflip);
}

static const struct imx766_mode *imx766_find_mode_by_size(u32 width, u32 height)
{
	size_t i;

	for (i = 0; i < ARRAY_SIZE(imx766_modes); i++) {
		if (imx766_modes[i].width == width && imx766_modes[i].height == height)
			return &imx766_modes[i];
	}
	return &imx766_modes[0];
}

static int imx766_write_reg8(struct mindone_imx766 *sensor, u16 reg, u8 val)
{
	u8 buf[3] = { reg >> 8, reg & 0xff, val };
	int ret;

	ret = i2c_master_send(sensor->client, buf, sizeof(buf));
	return ret == sizeof(buf) ? 0 : (ret < 0 ? ret : -EIO);
}

static int imx766_read_reg(struct mindone_imx766 *sensor, u16 reg, u8 *buf, size_t len)
{
	u8 addr[2] = { reg >> 8, reg & 0xff };
	struct i2c_msg msgs[2] = {
		{
			.addr = sensor->client->addr,
			.flags = 0,
			.len = sizeof(addr),
			.buf = addr,
		},
		{
			.addr = sensor->client->addr,
			.flags = I2C_M_RD,
			.len = len,
			.buf = buf,
		},
	};
	int ret;

	ret = i2c_transfer(sensor->client->adapter, msgs, ARRAY_SIZE(msgs));
	return ret == ARRAY_SIZE(msgs) ? 0 : (ret < 0 ? ret : -EIO);
}

static int imx766_read_eeprom_i2c(struct mindone_imx766 *sensor, u16 off, u8 *buf, size_t len)
{
	size_t done = 0;

	while (done < len) {
		size_t chunk = min_t(size_t, len - done, IMX766_EEPROM_READ_CHUNK);
		u16 cur_off = off + done;
		u8 addr[2] = { cur_off >> 8, cur_off & 0xff };
		struct i2c_msg msgs[2] = {
			{
				.addr = IMX766_EEPROM_I2C_ADDR,
				.flags = 0,
				.len = sizeof(addr),
				.buf = addr,
			},
			{
				.addr = IMX766_EEPROM_I2C_ADDR,
				.flags = I2C_M_RD,
				.len = chunk,
				.buf = buf + done,
			},
		};
		int ret;

		ret = i2c_transfer(sensor->client->adapter, msgs, ARRAY_SIZE(msgs));
		if (ret != ARRAY_SIZE(msgs))
			return ret < 0 ? ret : -EIO;
		done += chunk;
	}
	return 0;
}

static int imx766_write_burst(struct mindone_imx766 *sensor,
			      const struct mindone_reg8 *regs, size_t chunk)
{
	u8 tx[2 + IMX766_BURST_CHUNK];
	size_t k;
	int ret;

	tx[0] = regs[0].addr >> 8;
	tx[1] = regs[0].addr & 0xff;
	for (k = 0; k < chunk; k++)
		tx[2 + k] = regs[k].val;
	ret = i2c_master_send(sensor->client, tx, 2 + chunk);
	return ret == (int)(2 + chunk) ? 0 : (ret < 0 ? ret : -EIO);
}

static int imx766_write_batch(struct mindone_imx766 *sensor,
			      const struct mindone_reg8 *regs, size_t batch)
{
	struct i2c_msg *msgs = sensor->i2c_msgs;
	u8 (*pkt)[3] = sensor->i2c_pkt;
	size_t k;
	int ret;

	if (batch == 1) {
		pkt[0][0] = regs[0].addr >> 8;
		pkt[0][1] = regs[0].addr & 0xff;
		pkt[0][2] = regs[0].val;
		ret = i2c_master_send(sensor->client, pkt[0], 3);
		return ret == 3 ? 0 : (ret < 0 ? ret : -EIO);
	}
	for (k = 0; k < batch; k++) {
		pkt[k][0] = regs[k].addr >> 8;
		pkt[k][1] = regs[k].addr & 0xff;
		pkt[k][2] = regs[k].val;
		msgs[k].addr = sensor->client->addr;
		msgs[k].flags = 0;
		msgs[k].len = 3;
		msgs[k].buf = pkt[k];
	}
	ret = i2c_transfer(sensor->client->adapter, msgs, (int)batch);
	return ret == (int)batch ? 0 : (ret < 0 ? ret : -EIO);
}

static int imx766_write_table(struct mindone_imx766 *sensor,
			      const struct mindone_reg8 *regs, size_t count)
{
	u8 *tx_buf;
	size_t i = 0;
	int ret = 0;

	if (!count)
		return 0;

	tx_buf = kmalloc(IMX766_I2C_TX_BUF_SIZE, GFP_KERNEL);
	if (tx_buf) {
		size_t nmsgs = 0;
		size_t tx_used = 0;
		size_t batch_len = 0;

		while (i < count) {
			u16 start = regs[i].addr;
			size_t chunk = 1;
			size_t msg_len;
			size_t k;
			u8 *dst;
			bool bank_reg;
			bool solo;

			while (i + chunk < count && chunk < IMX766_BURST_CHUNK &&
			       regs[i + chunk].addr == start + chunk)
				chunk++;
			msg_len = 2U + chunk;
			bank_reg = (start == 0x793b || start == 0x33f2);
			solo = (msg_len > 16U || bank_reg);
			if (nmsgs > 0 &&
			    (solo || msg_len != batch_len ||
			     nmsgs >= IMX766_I2C_BATCH_MAX ||
			     tx_used + msg_len > IMX766_I2C_TX_BUF_SIZE)) {
				ret = i2c_transfer(sensor->client->adapter,
						   sensor->i2c_msgs, (int)nmsgs);
				if (ret != (int)nmsgs) {
					kfree(tx_buf);
					return ret < 0 ? ret : -EIO;
				}
				nmsgs = 0;
				tx_used = 0;
				batch_len = 0;
			}
			dst = tx_buf + tx_used;
			dst[0] = start >> 8;
			dst[1] = start & 0xff;
			for (k = 0; k < chunk; k++)
				dst[2U + k] = regs[i + k].val;
			sensor->i2c_msgs[nmsgs].addr = sensor->client->addr;
			sensor->i2c_msgs[nmsgs].flags = 0;
			sensor->i2c_msgs[nmsgs].len = (u16)msg_len;
			sensor->i2c_msgs[nmsgs].buf = dst;
			nmsgs++;
			tx_used += msg_len;
			i += chunk;
			if (solo) {
				ret = i2c_transfer(sensor->client->adapter,
						   sensor->i2c_msgs, 1);
				if (ret != 1) {
					kfree(tx_buf);
					return ret < 0 ? ret : -EIO;
				}
				nmsgs = 0;
				tx_used = 0;
				batch_len = 0;
			} else {
				batch_len = msg_len;
			}
		}
		if (nmsgs > 0) {
			ret = i2c_transfer(sensor->client->adapter,
					   sensor->i2c_msgs, (int)nmsgs);
			if (ret != (int)nmsgs) {
				kfree(tx_buf);
				return ret < 0 ? ret : -EIO;
			}
		}
		kfree(tx_buf);
		return 0;
	}

	while (i < count) {
		u16 start = regs[i].addr;
		size_t chunk = 1;

		while (i + chunk < count && chunk < IMX766_BURST_CHUNK &&
		       regs[i + chunk].addr == start + chunk)
			chunk++;
		if (chunk >= IMX766_BURST_MIN_LEN) {
			ret = imx766_write_burst(sensor, &regs[i], chunk);
			if (ret)
				return ret;
			i += chunk;
		} else {
			size_t batch = chunk;

			while (i + batch < count && batch < IMX766_I2C_BATCH_MAX) {
				u16 next_start = regs[i + batch].addr;
				size_t run = 1;

				while (i + batch + run < count && run < IMX766_BURST_MIN_LEN &&
				       regs[i + batch + run].addr == next_start + run)
					run++;
				if (run >= IMX766_BURST_MIN_LEN)
					break;
				if (batch + run > IMX766_I2C_BATCH_MAX)
					break;
				batch += run;
			}
			ret = imx766_write_batch(sensor, &regs[i], batch);
			if (ret)
				return ret;
			i += batch;
		}
	}
	return 0;
}

static bool imx766_is_dynamic_ae_reg(u16 addr)
{
	return (addr >= IMX766_REG_CIT && addr <= IMX766_REG_ANALOG_GAIN + 1U) ||
	       (addr >= IMX766_REG_DIGITAL_GAIN && addr <= IMX766_REG_DIGITAL_GAIN + 1U) ||
	       (addr >= IMX766_REG_FLL && addr <= IMX766_REG_FLL + 1U);
}

static int imx766_write_mode_delta(struct mindone_imx766 *sensor,
				   const struct imx766_mode *from,
				   const struct imx766_mode *to)
{
	struct mindone_reg8 *delta;
	size_t i, j, n = 0;
	int ret;

	if (!from || from == to)
		return imx766_write_table(sensor, to->regs, to->num_regs);

	delta = kmalloc(to->num_regs * sizeof(*delta), GFP_KERNEL);
	if (!delta)
		return imx766_write_table(sensor, to->regs, to->num_regs);

	for (i = 0; i < to->num_regs; i++) {
		u16 addr = to->regs[i].addr;
		u8 val = to->regs[i].val;
		bool same = false;

		if (!imx766_is_dynamic_ae_reg(addr)) {
			for (j = 0; j < from->num_regs; j++) {
				if (from->regs[j].addr == addr) {
					same = (from->regs[j].val == val);
					break;
				}
			}
		}
		if (!same)
			delta[n++] = to->regs[i];
	}

	ret = imx766_write_table(sensor, delta, n);
	kfree(delta);
	return ret;
}

static u16 imx766_gain_to_reg(u32 gain_64, bool is_full)
{
	u32 max_g = is_full ? IMX766_MAX_GAIN_FULL_64 : IMX766_MAX_GAIN_BINNED_64;
	u32 g = clamp(gain_64, (u32)IMX766_MIN_GAIN_64, max_g);
	u32 raw = 16384U - (16384U * 64U) / g;

	return (u16)min_t(u32, (raw + 8U) & ~0x0FU, 0x3f00U);
}

static int imx766_validate_and_store_qsc(struct mindone_imx766 *sensor,
					 const u8 *buf, size_t len)
{
	u32 sum = 0;
	size_t i;

	if (len < IMX766_QSC_SIZE + 1)
		return -EBADMSG;

	for (i = 0; i < IMX766_QSC_SIZE; i++)
		sum += buf[i];
	if (((sum % 255U) + 1U) != buf[IMX766_QSC_SIZE])
		return -EBADMSG;

	sensor->qsc_data = devm_kmemdup(&sensor->client->dev, buf,
					IMX766_QSC_SIZE, GFP_KERNEL);
	if (!sensor->qsc_data)
		return -ENOMEM;

	sensor->qsc_checksum = buf[IMX766_QSC_SIZE];
	sensor->qsc_valid = true;
	return 0;
}

static int imx766_load_eeprom_cache(struct mindone_imx766 *sensor)
{
	struct device *dev = &sensor->client->dev;
	u8 *buf;
	bool need_load;
	int ret;

	mutex_lock(&sensor->eeprom_lock);
	mutex_lock(&sensor->lock);
	if (sensor->eeprom_valid && sensor->eeprom_data) {
		mutex_unlock(&sensor->lock);
		mutex_unlock(&sensor->eeprom_lock);
		return 0;
	}
	if (sensor->eeprom_attempted) {
		mutex_unlock(&sensor->lock);
		mutex_unlock(&sensor->eeprom_lock);
		return -ENODATA;
	}
	need_load = sensor->eeprom_data != NULL;
	mutex_unlock(&sensor->lock);
	if (!need_load) {
		mutex_unlock(&sensor->eeprom_lock);
		return -ENOMEM;
	}

	buf = kmalloc(IMX766_EEPROM_SIZE, GFP_KERNEL);
	if (!buf) {
		mutex_unlock(&sensor->eeprom_lock);
		return -ENOMEM;
	}

	ret = pm_runtime_resume_and_get(dev);
	if (ret < 0) {
		kfree(buf);
		mutex_unlock(&sensor->eeprom_lock);
		return ret;
	}

	ret = imx766_read_eeprom_i2c(sensor, 0, buf, IMX766_EEPROM_SIZE);
	pm_runtime_mark_last_busy(dev);
	pm_runtime_put_autosuspend(dev);
	if (ret) {
		kfree(buf);
		mutex_unlock(&sensor->eeprom_lock);
		return ret;
	}

	mutex_lock(&sensor->lock);
	sensor->eeprom_attempted = true;
	if (buf[IMX766_EEPROM_OTP_VALID_OFF] != 0x01) {
		mutex_unlock(&sensor->lock);
		kfree(buf);
		mutex_unlock(&sensor->eeprom_lock);
		return -ENODATA;
	}
	memcpy(sensor->eeprom_data, buf, IMX766_EEPROM_SIZE);
	sensor->eeprom_valid = true;
	if (!sensor->qsc_valid && !sensor->qsc_attempted &&
	    IMX766_EEPROM_QSC_OFF + IMX766_QSC_SIZE + 1 <= IMX766_EEPROM_SIZE) {
		sensor->qsc_attempted = true;
		(void)imx766_validate_and_store_qsc(
			sensor, sensor->eeprom_data + IMX766_EEPROM_QSC_OFF,
			IMX766_QSC_SIZE + 1);
	}
	mutex_unlock(&sensor->lock);
	kfree(buf);
	mutex_unlock(&sensor->eeprom_lock);
	return 0;
}

static int imx766_load_qsc_i2c(struct mindone_imx766 *sensor)
{
	u8 valid_flag = 0;
	u8 *buf;
	int ret;

	if (sensor->eeprom_valid && sensor->eeprom_data &&
	    IMX766_EEPROM_QSC_OFF + IMX766_QSC_SIZE + 1 <= IMX766_EEPROM_SIZE) {
		sensor->qsc_attempted = true;
		return imx766_validate_and_store_qsc(
			sensor, sensor->eeprom_data + IMX766_EEPROM_QSC_OFF,
			IMX766_QSC_SIZE + 1);
	}

	ret = imx766_read_eeprom_i2c(sensor, IMX766_EEPROM_OTP_VALID_OFF, &valid_flag, 1);
	if (ret)
		return ret;
	if (valid_flag != 0x01) {
		sensor->qsc_attempted = true;
		return -ENODATA;
	}

	buf = kmalloc(IMX766_QSC_SIZE + 1, GFP_KERNEL);
	if (!buf)
		return -ENOMEM;

	ret = imx766_read_eeprom_i2c(sensor, IMX766_EEPROM_QSC_OFF, buf, IMX766_QSC_SIZE + 1);
	if (!ret) {
		sensor->qsc_attempted = true;
		ret = imx766_validate_and_store_qsc(sensor, buf, IMX766_QSC_SIZE + 1);
	}
	kfree(buf);
	return ret;
}

static int imx766_load_qsc_nvmem(struct mindone_imx766 *sensor)
{
	struct nvmem_cell *valid_cell;
	struct nvmem_cell *cell;
	size_t len = 0;
	u8 *buf;
	int ret;

	if (sensor->qsc_valid)
		return 0;

	valid_cell = nvmem_cell_get(&sensor->client->dev, "otp_valid");
	if (!IS_ERR(valid_cell)) {
		buf = nvmem_cell_read(valid_cell, &len);
		nvmem_cell_put(valid_cell);
		if (IS_ERR(buf))
			return imx766_load_qsc_i2c(sensor);
		if (len < 1 || buf[0] != 0x01) {
			kfree(buf);
			sensor->qsc_attempted = true;
			return -ENODATA;
		}
		kfree(buf);
	}

	cell = nvmem_cell_get(&sensor->client->dev, "qsc");
	if (IS_ERR(cell))
		return imx766_load_qsc_i2c(sensor);

	buf = nvmem_cell_read(cell, &len);
	nvmem_cell_put(cell);
	if (IS_ERR(buf))
		return imx766_load_qsc_i2c(sensor);

	sensor->qsc_attempted = true;
	ret = imx766_validate_and_store_qsc(sensor, buf, len);
	kfree(buf);
	return ret;
}

static int imx766_upload_qsc(struct mindone_imx766 *sensor)
{
	u8 tx[2 + IMX766_BURST_CHUNK];
	size_t off = 0;
	int ret;

	if (!sensor->qsc_valid && !sensor->qsc_attempted)
		imx766_load_qsc_nvmem(sensor);

	if (!sensor->qsc_valid || !sensor->qsc_data) {
		ret = imx766_write_reg8(sensor, IMX766_REG_QSC_EN, 0x00);
		if (ret)
			return ret;
		return imx766_write_reg8(sensor, IMX766_REG_QSC_CFG, 0x4e);
	}

	if (!sensor->qsc_uploaded) {
		const size_t full_chunks = IMX766_QSC_SIZE / IMX766_BURST_CHUNK;
		const size_t stride = 2 + IMX766_BURST_CHUNK;
		struct mindone_reg8 pre_regs[2] = {
			{ IMX766_REG_QSC_EN, 0x00 },
			{ IMX766_REG_QSC_CFG, 0x4e },
		};

		ret = imx766_write_batch(sensor, pre_regs, ARRAY_SIZE(pre_regs));
		if (ret)
			return ret;
		if (full_chunks > 1 && full_chunks <= IMX766_I2C_BATCH_MAX) {
			u8 *batch_buf = kmalloc(full_chunks * stride, GFP_KERNEL);

			if (batch_buf) {
				size_t k;

				for (k = 0; k < full_chunks; k++) {
					u16 reg = IMX766_REG_QSC_BASE + (u16)(k * IMX766_BURST_CHUNK);
					u8 *dst = batch_buf + k * stride;

					dst[0] = reg >> 8;
					dst[1] = reg & 0xff;
					memcpy(dst + 2, sensor->qsc_data + k * IMX766_BURST_CHUNK,
					       IMX766_BURST_CHUNK);
					sensor->i2c_msgs[k].addr = sensor->client->addr;
					sensor->i2c_msgs[k].flags = 0;
					sensor->i2c_msgs[k].len = (u16)stride;
					sensor->i2c_msgs[k].buf = dst;
				}
				ret = i2c_transfer(sensor->client->adapter, sensor->i2c_msgs,
						   (int)full_chunks);
				kfree(batch_buf);
				if (ret != (int)full_chunks)
					return ret < 0 ? ret : -EIO;
				off = full_chunks * IMX766_BURST_CHUNK;
			}
		}
		while (off < IMX766_QSC_SIZE) {
			size_t n = min_t(size_t, IMX766_QSC_SIZE - off, IMX766_BURST_CHUNK);
			u16 reg = IMX766_REG_QSC_BASE + off;

			tx[0] = reg >> 8;
			tx[1] = reg & 0xff;
			memcpy(tx + 2, sensor->qsc_data + off, n);
			ret = i2c_master_send(sensor->client, tx, 2 + n);
			if (ret != (int)(2 + n))
				return ret < 0 ? ret : -EIO;
			off += n;
		}
		sensor->qsc_uploaded = true;
	}
	return imx766_write_reg8(sensor, IMX766_REG_QSC_EN, 0x01);
}

static void imx766_reset_hw_cache(struct mindone_imx766 *sensor)
{
	unsigned long flags;

	sensor->qsc_uploaded = false;
	sensor->lshift_reg = -1;
	sensor->auto_extend_reg = -1;
	sensor->fast_mode_on = false;
	WRITE_ONCE(sensor->hw_initialized, false);
	sensor->hw_mode = NULL;
	sensor->hw_orientation = -1;
	sensor->hw_test_pattern = -1;
	sensor->hw_qsc_en = -1;
	sensor->hw_fll = -1;
	sensor->hw_cit = -1;
	sensor->hw_gain = -1;
	sensor->hw_dgain = -1;
	spin_lock_irqsave(&sensor->sof_lock, flags);
	sensor->last_sof_ns = 0;
	sensor->sof_fll = 0;
	sensor->next_sof_fll = 0;
	sensor->sof_lshift = 0;
	sensor->next_sof_lshift = 0;
	sensor->ae_pending = false;
	sensor->sof_streaming = false;
	spin_unlock_irqrestore(&sensor->sof_lock, flags);
}

static void imx766_resolve_consumers(struct mindone_imx766 *sensor)
{
	struct device_node *np;

	if (!sensor->client->dev.of_node)
		return;
	if (!sensor->ois_client) {
		np = of_parse_phandle(sensor->client->dev.of_node, "mindone,ois", 0);
		if (np) {
			if (of_device_is_available(np))
				sensor->ois_client = of_find_i2c_device_by_node(np);
			of_node_put(np);
		}
		if (sensor->ois_client &&
		    device_link_add(&sensor->ois_client->dev, &sensor->client->dev,
				    DL_FLAG_STATELESS))
			sensor->ois_linked = true;
	}
	if (!sensor->lens_client) {
		np = of_parse_phandle(sensor->client->dev.of_node, "lens-focus", 0);
		if (np) {
			if (of_device_is_available(np))
				sensor->lens_client = of_find_i2c_device_by_node(np);
			of_node_put(np);
		}
		if (sensor->lens_client &&
		    device_link_add(&sensor->lens_client->dev, &sensor->client->dev,
				    DL_FLAG_STATELESS))
			sensor->lens_linked = true;
	}
}

static void imx766_release_consumers(struct mindone_imx766 *sensor)
{
	if (sensor->lens_client) {
		if (sensor->lens_linked) {
			device_link_remove(&sensor->lens_client->dev, &sensor->client->dev);
			sensor->lens_linked = false;
		}
		put_device(&sensor->lens_client->dev);
		sensor->lens_client = NULL;
	}
	if (sensor->ois_client) {
		if (sensor->ois_linked) {
			device_link_remove(&sensor->ois_client->dev, &sensor->client->dev);
			sensor->ois_linked = false;
		}
		put_device(&sensor->ois_client->dev);
		sensor->ois_client = NULL;
	}
}

static void imx766_ois_power(struct mindone_imx766 *sensor, bool on)
{
	if (on) {
		if (sensor->ois_client && !sensor->ois_powered) {
			if (pm_runtime_resume_and_get(&sensor->ois_client->dev) >= 0)
				sensor->ois_powered = true;
		}
		return;
	}

	if (sensor->ois_client && sensor->ois_powered) {
		sensor->ois_powered = false;
		pm_runtime_put_sync(&sensor->ois_client->dev);
	}
}

static int imx766_power_on(struct device *dev)
{
	struct v4l2_subdev *sd = dev_get_drvdata(dev);
	struct mindone_imx766 *sensor = to_imx766(sd);
	int ret;

	gpiod_set_value_cansleep(sensor->reset_gpio, 0);
	usleep_range(500, 700);

	gpiod_set_value_cansleep(sensor->vcama_gpio, 1);
	usleep_range(1000, 1500);

	if (sensor->vcama1_reg) {
		regulator_set_voltage(sensor->vcama1_reg, IMX766_VCAMA1_UV, IMX766_VCAMA1_UV);
		ret = regulator_enable(sensor->vcama1_reg);
		if (ret)
			goto err_vcama;
	}

	if (sensor->vcamaf_reg) {
		ret = regulator_enable(sensor->vcamaf_reg);
		if (ret)
			goto err_vcama1;
	} else {
		gpiod_set_value_cansleep(sensor->vcamaf_gpio, 1);
		usleep_range(3000, 3500);
	}

	gpiod_set_value_cansleep(sensor->vcamd_gpio, 1);
	usleep_range(1500, 2000);

	if (sensor->vcamio_reg) {
		ret = regulator_enable(sensor->vcamio_reg);
		if (ret)
			goto err_vcamd;
	} else {
		gpiod_set_value_cansleep(sensor->vcamio_gpio, 1);
		usleep_range(1000, 1500);
	}

	if (sensor->pinctrl && sensor->pins_mclk_on)
		pinctrl_select_state(sensor->pinctrl, sensor->pins_mclk_on);

	if (sensor->mclk) {
		if (sensor->mclk_src)
			clk_set_parent(sensor->mclk, sensor->mclk_src);
		else
			clk_set_rate(sensor->mclk, IMX766_MCLK_HZ);
		ret = clk_prepare_enable(sensor->mclk);
		if (ret)
			goto err_mclk;
	}
	usleep_range(2000, 2500);

	gpiod_set_value_cansleep(sensor->reset_gpio, 1);
	usleep_range(5000, 5500);
	imx766_reset_hw_cache(sensor);
	imx766_ois_power(sensor, true);
	return 0;

err_mclk:
	if (sensor->pinctrl && sensor->pins_mclk_off)
		pinctrl_select_state(sensor->pinctrl, sensor->pins_mclk_off);
	if (sensor->vcamio_reg)
		regulator_disable(sensor->vcamio_reg);
	else
		gpiod_set_value_cansleep(sensor->vcamio_gpio, 0);
err_vcamd:
	gpiod_set_value_cansleep(sensor->vcamd_gpio, 0);
	if (sensor->vcamaf_reg)
		regulator_disable(sensor->vcamaf_reg);
	else
		gpiod_set_value_cansleep(sensor->vcamaf_gpio, 0);
err_vcama1:
	if (sensor->vcama1_reg)
		regulator_disable(sensor->vcama1_reg);
err_vcama:
	gpiod_set_value_cansleep(sensor->vcama_gpio, 0);
	return ret;
}

static int imx766_power_off(struct device *dev)
{
	struct v4l2_subdev *sd = dev_get_drvdata(dev);
	struct mindone_imx766 *sensor = to_imx766(sd);

	imx766_ois_power(sensor, false);
	gpiod_set_value_cansleep(sensor->reset_gpio, 0);
	usleep_range(1000, 1500);
	if (sensor->mclk)
		clk_disable_unprepare(sensor->mclk);
	if (sensor->pinctrl && sensor->pins_mclk_off)
		pinctrl_select_state(sensor->pinctrl, sensor->pins_mclk_off);
	if (sensor->vcamio_reg)
		regulator_disable(sensor->vcamio_reg);
	else
		gpiod_set_value_cansleep(sensor->vcamio_gpio, 0);
	gpiod_set_value_cansleep(sensor->vcamd_gpio, 0);
	if (sensor->vcamaf_reg)
		regulator_disable(sensor->vcamaf_reg);
	else
		gpiod_set_value_cansleep(sensor->vcamaf_gpio, 0);
	if (sensor->vcama1_reg)
		regulator_disable(sensor->vcama1_reg);
	gpiod_set_value_cansleep(sensor->vcama_gpio, 0);
	imx766_reset_hw_cache(sensor);
	return 0;
}

static int imx766_identify(struct mindone_imx766 *sensor)
{
	u8 id_buf[2];
	u16 chip_id;
	int ret;

	ret = imx766_read_reg(sensor, IMX766_REG_CHIP_ID, id_buf, sizeof(id_buf));
	if (ret)
		return ret;
	chip_id = get_unaligned_be16(id_buf);
	if (chip_id != IMX766_CHIP_ID) {
		dev_err(&sensor->client->dev, "unexpected sensor id 0x%04x\n", chip_id);
		return -ENODEV;
	}
	return 0;
}

static int imx766_apply_exposure_gain_vals(struct mindone_imx766 *sensor,
					   u32 vblank_val, u32 exposure_val,
					   u32 gain_val, u32 dgain_val)
{
	const struct imx766_mode *mode = sensor->cur_mode;
	u32 max_shutter = IMX766_MAX_FLL - IMX766_SHUTTER_MARGIN;
	u32 shutter = exposure_val;
	u32 fll = mode->height + vblank_val;
	u8 l_shift = 0;
	u16 reg_gain = imx766_gain_to_reg(gain_val, mode->is_quad_bayer);
	u16 reg_dgain = (u16)clamp_t(u32, dgain_val, IMX766_MIN_DGAIN_256,
				     IMX766_MAX_DGAIN_256);
	struct mindone_reg8 batch[14];
	size_t n = 0;
	int lshift_next = sensor->lshift_reg;
	bool need_fll;
	bool need_fast;
	bool need_lshift;
	bool need_auto_ext;
	bool need_cit;
	bool need_gain;
	bool need_dgain;
	unsigned long flags;
	int ret;

	if (mode->is_quad_bayer)
		shutter = shutter > 2U ? shutter - 2U : IMX766_MIN_SHUTTER;

	if (shutter > max_shutter) {
		for (l_shift = 1; l_shift < IMX766_MAX_CIT_LSHIFT; l_shift++) {
			if ((shutter >> l_shift) < max_shutter)
				break;
		}
		shutter = min_t(u32, round_up(shutter >> l_shift, 4U), max_shutter);
	} else {
		shutter = round_up(shutter, 4U);
	}
	if (shutter < IMX766_MIN_SHUTTER)
		shutter = IMX766_MIN_SHUTTER;

	if (fll < mode->frame_length)
		fll = mode->frame_length;
	if (shutter + IMX766_SHUTTER_MARGIN > fll)
		fll = shutter + IMX766_SHUTTER_MARGIN;
	fll = min_t(u32, round_up(fll, 4U), IMX766_MAX_FLL);

	need_fll = (sensor->hw_fll != (int)fll);
	need_fast = sensor->fast_mode_on;
	need_lshift = (sensor->lshift_reg < 0 || (sensor->lshift_reg & 0x07) != (l_shift & 0x07));
	need_auto_ext = (sensor->auto_extend_reg != 0x01);
	need_cit = (sensor->hw_cit != (int)shutter);
	need_gain = (sensor->hw_gain != (int)reg_gain);
	need_dgain = (sensor->hw_dgain != (int)reg_dgain);

	if (!need_fll && !need_fast && !need_lshift && !need_auto_ext &&
	    !need_cit && !need_gain && !need_dgain)
		return 0;

	if (need_lshift) {
		if (lshift_next < 0) {
			u8 cur = 0;

			ret = imx766_read_reg(sensor, IMX766_REG_LSHIFT, &cur, 1);
			if (ret)
				return ret;
			lshift_next = cur;
		}
		lshift_next = (lshift_next & 0xf8) | (l_shift & 0x07);
	}

	batch[n++] = (struct mindone_reg8){ IMX766_REG_GROUP_HOLD, 0x01 };
	if (need_fll) {
		batch[n++] = (struct mindone_reg8){ IMX766_REG_FLL, (u8)(fll >> 8) };
		batch[n++] = (struct mindone_reg8){ IMX766_REG_FLL + 1, (u8)(fll & 0xff) };
	}
	if (need_fast)
		batch[n++] = (struct mindone_reg8){ IMX766_REG_FAST_MODE_TRANS, 0x00 };
	if (need_lshift)
		batch[n++] = (struct mindone_reg8){ IMX766_REG_LSHIFT, (u8)lshift_next };
	if (need_auto_ext)
		batch[n++] = (struct mindone_reg8){ IMX766_REG_AUTO_EXTEND, 0x01 };
	if (need_cit) {
		batch[n++] = (struct mindone_reg8){ IMX766_REG_CIT, (u8)(shutter >> 8) };
		batch[n++] = (struct mindone_reg8){ IMX766_REG_CIT + 1, (u8)(shutter & 0xff) };
	}
	if (need_gain) {
		batch[n++] = (struct mindone_reg8){ IMX766_REG_ANALOG_GAIN, (u8)(reg_gain >> 8) };
		batch[n++] = (struct mindone_reg8){ IMX766_REG_ANALOG_GAIN + 1, (u8)(reg_gain & 0xff) };
	}
	if (need_dgain) {
		batch[n++] = (struct mindone_reg8){ IMX766_REG_DIGITAL_GAIN, (u8)(reg_dgain >> 8) };
		batch[n++] = (struct mindone_reg8){ IMX766_REG_DIGITAL_GAIN + 1, (u8)(reg_dgain & 0xff) };
	}
	batch[n++] = (struct mindone_reg8){ IMX766_REG_GROUP_HOLD, 0x00 };

	ret = imx766_write_batch(sensor, batch, n);
	if (ret) {
		imx766_write_reg8(sensor, IMX766_REG_GROUP_HOLD, 0x00);
		sensor->hw_fll = -1;
		sensor->hw_cit = -1;
		sensor->hw_gain = -1;
		sensor->hw_dgain = -1;
		sensor->lshift_reg = -1;
		sensor->auto_extend_reg = -1;
		return ret;
	}

	sensor->hw_fll = (int)fll;
	sensor->hw_cit = (int)shutter;
	sensor->hw_gain = (int)reg_gain;
	sensor->hw_dgain = (int)reg_dgain;
	if (need_fast)
		sensor->fast_mode_on = false;
	if (need_lshift)
		sensor->lshift_reg = lshift_next;
	if (need_auto_ext)
		sensor->auto_extend_reg = 0x01;
	spin_lock_irqsave(&sensor->sof_lock, flags);
	sensor->next_sof_fll = fll;
	sensor->next_sof_lshift = l_shift;
	spin_unlock_irqrestore(&sensor->sof_lock, flags);
	return 0;
}

static int imx766_apply_exposure_gain(struct mindone_imx766 *sensor)
{
	return imx766_apply_exposure_gain_vals(sensor,
					       (u32)sensor->vblank->val,
					       (u32)sensor->exposure->val,
					       (u32)sensor->analogue_gain->val,
					       sensor->digital_gain
						? (u32)sensor->digital_gain->val
						: IMX766_MIN_DGAIN_256);
}

static bool imx766_try_defer_ae(struct mindone_imx766 *sensor,
				u32 vblank_val, u32 exposure_val,
				u32 gain_val, u32 dgain_val)
{
	const struct imx766_mode *mode = sensor->cur_mode;
	unsigned long flags;
	bool defer = false;

	if (!sensor->streaming || !mode || !mode->pixel_rate)
		return false;

	spin_lock_irqsave(&sensor->sof_lock, flags);
	if (sensor->sof_streaming && sensor->last_sof_ns) {
		u32 fll = sensor->sof_fll ? sensor->sof_fll : mode->frame_length;
		u64 frame_ns = div64_u64((u64)mode->line_length * (u64)fll * 1000000000ULL,
					 mode->pixel_rate) << (sensor->sof_lshift & 0x07);
		u64 guard_ns = clamp_t(u64, frame_ns >> 6,
				       IMX766_SOF_GUARD_MIN_NS,
				       IMX766_SOF_GUARD_MAX_NS);
		u64 now_ns = ktime_get_boottime_ns();

		if (frame_ns > guard_ns && now_ns >= sensor->last_sof_ns) {
			u64 elapsed_ns = now_ns - sensor->last_sof_ns;

			if (elapsed_ns >= frame_ns - guard_ns &&
			    elapsed_ns < frame_ns + guard_ns) {
				sensor->pending_vblank = vblank_val;
				sensor->pending_exposure = exposure_val;
				sensor->pending_gain = gain_val;
				sensor->pending_dgain = dgain_val;
				sensor->ae_pending = true;
				defer = true;
			}
		}
	}
	if (!defer)
		sensor->ae_pending = false;
	spin_unlock_irqrestore(&sensor->sof_lock, flags);
	return defer;
}

static void imx766_ae_work(struct work_struct *work)
{
	struct mindone_imx766 *sensor =
		container_of(work, struct mindone_imx766, ae_work);
	u32 vblank_val = 0;
	u32 exposure_val = 0;
	u32 gain_val = 0;
	u32 dgain_val = IMX766_MIN_DGAIN_256;
	unsigned long flags;
	bool run;

	mutex_lock(&sensor->lock);
	if (READ_ONCE(sensor->removing) || !sensor->streaming) {
		mutex_unlock(&sensor->lock);
		return;
	}
	spin_lock_irqsave(&sensor->sof_lock, flags);
	run = sensor->ae_pending;
	if (run) {
		vblank_val = sensor->pending_vblank;
		exposure_val = sensor->pending_exposure;
		gain_val = sensor->pending_gain;
		dgain_val = sensor->pending_dgain;
		sensor->ae_pending = false;
	}
	spin_unlock_irqrestore(&sensor->sof_lock, flags);
	if (run && pm_runtime_get_if_in_use(&sensor->client->dev) > 0) {
		imx766_apply_exposure_gain_vals(sensor, vblank_val, exposure_val,
						gain_val, dgain_val);
		pm_runtime_mark_last_busy(&sensor->client->dev);
		pm_runtime_put_autosuspend(&sensor->client->dev);
	}
	mutex_unlock(&sensor->lock);
}

static int imx766_apply_orientation(struct mindone_imx766 *sensor, bool hflip, bool vflip)
{
	int target = (hflip ? 1 : 0) | (vflip ? 2 : 0);
	u8 val = 0;
	int ret;

	if (sensor->hw_initialized && sensor->hw_orientation == target)
		return 0;
	ret = imx766_read_reg(sensor, IMX766_REG_ORIENTATION, &val, 1);
	if (ret)
		val = 0;
	val &= ~0x03;
	if (hflip)
		val |= BIT(0);
	if (vflip)
		val |= BIT(1);
	ret = imx766_write_reg8(sensor, IMX766_REG_ORIENTATION, val);
	if (!ret)
		sensor->hw_orientation = target;
	return ret;
}

static int imx766_set_ctrl(struct v4l2_ctrl *ctrl)
{
	struct mindone_imx766 *sensor =
		container_of(ctrl->handler, struct mindone_imx766, ctrl_handler);
	bool hflip = sensor->hflip && sensor->hflip->val;
	bool vflip = sensor->vflip && sensor->vflip->val;
	int ret = 0;

	if (ctrl->id == V4L2_CID_HFLIP || ctrl->id == V4L2_CID_VFLIP) {
		if (sensor->sd.active_state) {
			struct v4l2_mbus_framefmt *active_fmt =
				v4l2_subdev_state_get_format(sensor->sd.active_state, 0);

			active_fmt->code = imx766_code_from_flips(hflip, vflip);
		}
	}

	if (pm_runtime_get_if_in_use(&sensor->client->dev) <= 0)
		return 0;

	switch (ctrl->id) {
	case V4L2_CID_VBLANK:
	case V4L2_CID_EXPOSURE:
	case V4L2_CID_ANALOGUE_GAIN:
	case V4L2_CID_DIGITAL_GAIN:
		if (!imx766_try_defer_ae(sensor, (u32)sensor->vblank->val,
					 (u32)sensor->exposure->val,
					 (u32)sensor->analogue_gain->val,
					 sensor->digital_gain
						? (u32)sensor->digital_gain->val
						: IMX766_MIN_DGAIN_256))
			ret = imx766_apply_exposure_gain(sensor);
		break;
	case V4L2_CID_HFLIP:
	case V4L2_CID_VFLIP:
		ret = imx766_apply_orientation(sensor, hflip, vflip);
		break;
	case V4L2_CID_TEST_PATTERN:
		if (sensor->hw_initialized && sensor->hw_test_pattern == ctrl->val)
			break;
		ret = imx766_write_reg8(sensor, IMX766_REG_TEST_PATTERN, (u8)ctrl->val);
		if (!ret)
			sensor->hw_test_pattern = ctrl->val;
		break;
	default:
		ret = -EINVAL;
		break;
	}

	pm_runtime_mark_last_busy(&sensor->client->dev);
	pm_runtime_put_autosuspend(&sensor->client->dev);
	return ret;
}

static const struct v4l2_ctrl_ops imx766_ctrl_ops = {
	.s_ctrl = imx766_set_ctrl,
};

static void imx766_update_mode_controls(struct mindone_imx766 *sensor,
					const struct imx766_mode *mode)
{
	u32 hblank = mode->line_length - mode->width;
	u32 vblank_min = mode->frame_length - mode->height;
	u32 vblank_max = IMX766_MAX_FLL - mode->height;
	u32 exp_max = (IMX766_MAX_FLL - IMX766_SHUTTER_MARGIN) << IMX766_MAX_CIT_LSHIFT;
	u32 exp_def = min_t(u32, 976U, mode->frame_length - IMX766_SHUTTER_MARGIN);

	__v4l2_ctrl_s_ctrl_int64(sensor->pixel_rate, mode->pixel_rate);
	__v4l2_ctrl_s_ctrl(sensor->link_freq, mode->link_freq_idx);
	__v4l2_ctrl_modify_range(sensor->hblank, hblank, hblank, 1, hblank);
	__v4l2_ctrl_modify_range(sensor->vblank, vblank_min, vblank_max, 1, vblank_min);
	__v4l2_ctrl_modify_range(sensor->exposure, IMX766_MIN_SHUTTER, exp_max, 1, exp_def);
	__v4l2_ctrl_modify_range(sensor->analogue_gain,
				 IMX766_MIN_GAIN_64,
				 mode->is_quad_bayer ? IMX766_MAX_GAIN_FULL_64
						     : IMX766_MAX_GAIN_BINNED_64,
				 1, IMX766_MIN_GAIN_64);
}

static int imx766_prepare_mode_locked(struct mindone_imx766 *sensor)
{
	bool was_initialized = READ_ONCE(sensor->hw_initialized);
	int ret;

	if (!was_initialized) {
		ret = imx766_write_table(sensor, mindone_imx766_init_regs,
					 ARRAY_SIZE(mindone_imx766_init_regs));
		if (ret)
			return ret;
		ret = imx766_write_reg8(sensor, IMX766_REG_TEMP_EN, 0x01);
		if (ret)
			return ret;
		WRITE_ONCE(sensor->hw_initialized, true);
		sensor->hw_mode = NULL;
		sensor->hw_orientation = -1;
		if (sensor->hw_test_pattern < 0)
			sensor->hw_test_pattern = 0;
		sensor->hw_qsc_en = -1;
	}
	if (sensor->hw_mode != sensor->cur_mode) {
		ret = imx766_write_mode_delta(sensor, sensor->hw_mode,
					      sensor->cur_mode);
		if (ret)
			return ret;
		sensor->hw_mode = sensor->cur_mode;
		sensor->hw_qsc_en = -1;
		sensor->hw_fll = -1;
		sensor->hw_cit = -1;
		sensor->hw_gain = -1;
		sensor->hw_dgain = IMX766_MIN_DGAIN_256;
	}
	if (sensor->cur_mode->is_quad_bayer) {
		ret = imx766_upload_qsc(sensor);
		if (ret)
			return ret;
		sensor->hw_qsc_en = sensor->qsc_valid ? 1 : 0;
	} else if (sensor->hw_qsc_en != 0) {
		ret = imx766_write_reg8(sensor, IMX766_REG_QSC_EN, 0x00);
		if (ret)
			return ret;
		sensor->hw_qsc_en = 0;
	}
	ret = imx766_apply_orientation(sensor,
				       sensor->hflip && sensor->hflip->cur.val,
				       sensor->vflip && sensor->vflip->cur.val);
	if (ret)
		return ret;
	if (!was_initialized)
		sensor->cold_boot_count++;
	return 0;
}

static int imx766_s_stream(struct v4l2_subdev *sd, int enable)
{
	struct mindone_imx766 *sensor = to_imx766(sd);
	unsigned long flags;
	int ret = 0;

	mutex_lock(&sensor->lock);
	if (sensor->streaming == (bool)enable) {
		mutex_unlock(&sensor->lock);
		return 0;
	}

	if (enable) {
		u8 temp_en = 0;
		bool was_warm;

		ret = pm_runtime_resume_and_get(&sensor->client->dev);
		if (ret < 0)
			goto out_unlock;
		if (READ_ONCE(sensor->hw_initialized)) {
			ret = imx766_read_reg(sensor, IMX766_REG_TEMP_EN, &temp_en, 1);
			if (ret || temp_en != 0x01)
				imx766_reset_hw_cache(sensor);
		}
		was_warm = READ_ONCE(sensor->hw_initialized);
		ret = imx766_prepare_mode_locked(sensor);
		if (ret)
			goto err_pm;
		if (was_warm)
			sensor->warm_reopen_count++;
		ret = __v4l2_ctrl_handler_setup(&sensor->ctrl_handler);
		if (ret)
			goto err_pm;
		ret = imx766_write_reg8(sensor, IMX766_REG_MODE_SELECT, 0x01);
		if (ret)
			goto err_pm;
		spin_lock_irqsave(&sensor->sof_lock, flags);
		sensor->sof_fll = sensor->next_sof_fll ? sensor->next_sof_fll
						       : sensor->cur_mode->frame_length;
		sensor->sof_lshift = sensor->next_sof_lshift;
		sensor->last_sof_ns = 0;
		sensor->ae_pending = false;
		sensor->sof_streaming = true;
		spin_unlock_irqrestore(&sensor->sof_lock, flags);
		sensor->streaming = true;
		__v4l2_ctrl_grab(sensor->hflip, true);
		__v4l2_ctrl_grab(sensor->vflip, true);
		mutex_unlock(&sensor->lock);
		return 0;
	} else {
		unsigned int delay_ms = min_t(unsigned int, READ_ONCE(autosuspend_ms),
					      IMX766_AUTOSUSPEND_MAX_MS);

		spin_lock_irqsave(&sensor->sof_lock, flags);
		sensor->sof_streaming = false;
		sensor->ae_pending = false;
		sensor->last_sof_ns = 0;
		spin_unlock_irqrestore(&sensor->sof_lock, flags);
		ret = imx766_write_reg8(sensor, IMX766_REG_MODE_SELECT, 0x00);
		if (ret) {
			imx766_reset_hw_cache(sensor);
			delay_ms = 0;
		}
		sensor->streaming = false;
		__v4l2_ctrl_grab(sensor->hflip, false);
		__v4l2_ctrl_grab(sensor->vflip, false);
		pm_runtime_set_autosuspend_delay(&sensor->client->dev, delay_ms);
		mutex_unlock(&sensor->lock);
		cancel_work_sync(&sensor->ae_work);
		pm_runtime_mark_last_busy(&sensor->client->dev);
		pm_runtime_put_autosuspend(&sensor->client->dev);
		return ret;
	}

err_pm:
	imx766_reset_hw_cache(sensor);
	pm_runtime_set_autosuspend_delay(&sensor->client->dev, 0);
	pm_runtime_mark_last_busy(&sensor->client->dev);
	pm_runtime_put_autosuspend(&sensor->client->dev);
out_unlock:
	mutex_unlock(&sensor->lock);
	return ret;
}

static int imx766_enum_mbus_code(struct v4l2_subdev *sd,
				 struct v4l2_subdev_state *sd_state,
				 struct v4l2_subdev_mbus_code_enum *code)
{
	struct mindone_imx766 *sensor = to_imx766(sd);

	if (code->index > 0)
		return -EINVAL;
	code->code = imx766_get_format_code(sensor);
	return 0;
}

static int imx766_enum_frame_size(struct v4l2_subdev *sd,
				  struct v4l2_subdev_state *sd_state,
				  struct v4l2_subdev_frame_size_enum *fse)
{
	struct mindone_imx766 *sensor = to_imx766(sd);

	if (fse->index >= ARRAY_SIZE(imx766_modes) ||
	    fse->code != imx766_get_format_code(sensor))
		return -EINVAL;
	fse->min_width = imx766_modes[fse->index].width;
	fse->max_width = fse->min_width;
	fse->min_height = imx766_modes[fse->index].height;
	fse->max_height = fse->min_height;
	return 0;
}

static int imx766_enum_frame_interval(struct v4l2_subdev *sd,
				      struct v4l2_subdev_state *sd_state,
				      struct v4l2_subdev_frame_interval_enum *fie)
{
	struct mindone_imx766 *sensor = to_imx766(sd);
	unsigned int matched = 0;
	size_t i;

	if (fie->code != imx766_get_format_code(sensor))
		return -EINVAL;

	for (i = 0; i < ARRAY_SIZE(imx766_modes); i++) {
		if (imx766_modes[i].width != fie->width ||
		    imx766_modes[i].height != fie->height)
			continue;
		if (matched == fie->index) {
			fie->interval.numerator = imx766_modes[i].interval_num;
			fie->interval.denominator = imx766_modes[i].interval_den;
			return 0;
		}
		matched++;
	}
	return -EINVAL;
}

static void imx766_fill_format(struct mindone_imx766 *sensor,
			       const struct imx766_mode *mode,
			       struct v4l2_mbus_framefmt *fmt)
{
	fmt->width = mode->width;
	fmt->height = mode->height;
	fmt->code = imx766_get_format_code(sensor);
	fmt->field = V4L2_FIELD_NONE;
	fmt->colorspace = V4L2_COLORSPACE_RAW;
	fmt->ycbcr_enc = V4L2_YCBCR_ENC_DEFAULT;
	fmt->quantization = V4L2_QUANTIZATION_FULL_RANGE;
	fmt->xfer_func = V4L2_XFER_FUNC_NONE;
}

static int imx766_set_pad_format(struct v4l2_subdev *sd,
				 struct v4l2_subdev_state *sd_state,
				 struct v4l2_subdev_format *fmt)
{
	struct mindone_imx766 *sensor = to_imx766(sd);
	const struct imx766_mode *mode;
	struct v4l2_mbus_framefmt *framefmt;

	if (fmt->which == V4L2_SUBDEV_FORMAT_ACTIVE && sensor->streaming)
		return -EBUSY;

	if (fmt->which == V4L2_SUBDEV_FORMAT_ACTIVE &&
	    sensor->cur_mode->width == fmt->format.width &&
	    sensor->cur_mode->height == fmt->format.height)
		mode = sensor->cur_mode;
	else
		mode = imx766_find_mode_by_size(fmt->format.width, fmt->format.height);

	imx766_fill_format(sensor, mode, &fmt->format);
	framefmt = v4l2_subdev_state_get_format(sd_state, fmt->pad);
	*framefmt = fmt->format;

	if (fmt->which == V4L2_SUBDEV_FORMAT_ACTIVE) {
		sensor->cur_mode = mode;
		imx766_update_mode_controls(sensor, mode);
	}
	return 0;
}

static int imx766_get_frame_interval(struct v4l2_subdev *sd,
				     struct v4l2_subdev_state *sd_state,
				     struct v4l2_subdev_frame_interval *fi)
{
	struct mindone_imx766 *sensor = to_imx766(sd);
	const struct imx766_mode *mode;

	if (fi->which == V4L2_SUBDEV_FORMAT_TRY) {
		struct v4l2_mbus_framefmt *fmt = v4l2_subdev_state_get_format(sd_state, 0);

		mode = imx766_find_mode_by_size(fmt->width, fmt->height);
	} else {
		mode = sensor->cur_mode;
	}

	fi->interval.numerator = mode->interval_num;
	fi->interval.denominator = mode->interval_den;
	return 0;
}

static u32 imx766_mode_fps_x100(const struct imx766_mode *mode)
{
	return (u32)div_u64((u64)mode->interval_den * 100ULL, mode->interval_num);
}

static int imx766_set_frame_interval(struct v4l2_subdev *sd,
				     struct v4l2_subdev_state *sd_state,
				     struct v4l2_subdev_frame_interval *fi)
{
	struct mindone_imx766 *sensor = to_imx766(sd);
	const struct imx766_mode *base_mode;
	const struct imx766_mode *best;
	u32 target_fps_x100;
	size_t i;

	if (fi->which == V4L2_SUBDEV_FORMAT_ACTIVE && sensor->streaming)
		return -EBUSY;

	if (fi->which == V4L2_SUBDEV_FORMAT_TRY) {
		struct v4l2_mbus_framefmt *fmt = v4l2_subdev_state_get_format(sd_state, 0);

		base_mode = imx766_find_mode_by_size(fmt->width, fmt->height);
	} else {
		base_mode = sensor->cur_mode;
	}

	best = base_mode;
	target_fps_x100 = fi->interval.numerator
			  ? (u32)div_u64((u64)fi->interval.denominator * 100ULL,
					 fi->interval.numerator)
			  : imx766_mode_fps_x100(best);
	for (i = 0; i < ARRAY_SIZE(imx766_modes); i++) {
		if (imx766_modes[i].width != base_mode->width ||
		    imx766_modes[i].height != base_mode->height)
			continue;
		if (abs((int)imx766_mode_fps_x100(&imx766_modes[i]) - (int)target_fps_x100) <
		    abs((int)imx766_mode_fps_x100(best) - (int)target_fps_x100))
			best = &imx766_modes[i];
	}

	if (fi->which == V4L2_SUBDEV_FORMAT_ACTIVE) {
		sensor->cur_mode = best;
		imx766_update_mode_controls(sensor, best);
	}
	fi->interval.numerator = best->interval_num;
	fi->interval.denominator = best->interval_den;
	return 0;
}

static int imx766_get_selection(struct v4l2_subdev *sd,
				struct v4l2_subdev_state *sd_state,
				struct v4l2_subdev_selection *sel)
{
	struct mindone_imx766 *sensor = to_imx766(sd);
	const struct imx766_mode *mode;

	switch (sel->target) {
	case V4L2_SEL_TGT_NATIVE_SIZE:
	case V4L2_SEL_TGT_CROP_BOUNDS:
	case V4L2_SEL_TGT_CROP_DEFAULT:
		sel->r.left = 0;
		sel->r.top = 0;
		sel->r.width = IMX766_NATIVE_WIDTH;
		sel->r.height = IMX766_NATIVE_HEIGHT;
		return 0;
	case V4L2_SEL_TGT_CROP:
		if (sel->which == V4L2_SUBDEV_FORMAT_TRY) {
			struct v4l2_mbus_framefmt *fmt =
				v4l2_subdev_state_get_format(sd_state, 0);

			mode = imx766_find_mode_by_size(fmt->width, fmt->height);
		} else {
			mode = sensor->cur_mode;
		}
		sel->r.left = 0;
		sel->r.top = mode->crop_top;
		sel->r.width = IMX766_NATIVE_WIDTH;
		sel->r.height = mode->crop_height;
		return 0;
	default:
		return -EINVAL;
	}
}

static int imx766_get_frame_desc(struct v4l2_subdev *sd, unsigned int pad,
				 struct v4l2_mbus_frame_desc *fd)
{
	struct mindone_imx766 *sensor = to_imx766(sd);

	if (pad != 0)
		return -EINVAL;

	mutex_lock(&sensor->lock);
	fd->type = V4L2_MBUS_FRAME_DESC_TYPE_CSI2;
	fd->num_entries = 1;
	fd->entry[0].flags = 0;
	fd->entry[0].pixelcode = imx766_get_format_code(sensor);
	fd->entry[0].bus.csi2.vc = 0;
	fd->entry[0].bus.csi2.dt = MINDONE_CSI2_DT_RAW10;
	fd->entry[0].length = (sensor->cur_mode->width * 10U / 8U) * sensor->cur_mode->height;

	if (sensor->cur_mode->has_pdaf) {
		fd->num_entries = 2;
		fd->entry[1].flags = V4L2_MBUS_FRAME_DESC_FL_LEN_MAX;
		fd->entry[1].pixelcode = MEDIA_BUS_FMT_FIXED;
		fd->entry[1].bus.csi2.vc = 0;
		fd->entry[1].bus.csi2.dt = MINDONE_CSI2_DT_PDAF;
		fd->entry[1].length =
			sensor->cur_mode->pdaf_width_bytes * sensor->cur_mode->pdaf_height_lines;
	}
	mutex_unlock(&sensor->lock);
	return 0;
}

static void imx766_prewarm_work(struct work_struct *work)
{
	struct mindone_imx766 *sensor =
		container_of(work, struct mindone_imx766, prewarm_work);
	unsigned int delay_ms = 0;
	int ret;

	if (READ_ONCE(sensor->removing) || READ_ONCE(sensor->hw_initialized))
		return;

	ret = pm_runtime_resume_and_get(&sensor->client->dev);
	if (ret < 0)
		return;

	mutex_lock(&sensor->lock);
	if (!READ_ONCE(sensor->removing) && !sensor->streaming &&
	    !READ_ONCE(sensor->hw_initialized)) {
		ret = imx766_prepare_mode_locked(sensor);
		if (ret)
			imx766_reset_hw_cache(sensor);
	}
	if (!READ_ONCE(sensor->removing) && READ_ONCE(sensor->hw_initialized))
		delay_ms = min_t(unsigned int, READ_ONCE(autosuspend_ms),
				 IMX766_AUTOSUSPEND_MAX_MS);
	pm_runtime_set_autosuspend_delay(&sensor->client->dev, delay_ms);
	mutex_unlock(&sensor->lock);

	pm_runtime_mark_last_busy(&sensor->client->dev);
	pm_runtime_put_autosuspend(&sensor->client->dev);
}

static int imx766_subdev_open(struct v4l2_subdev *sd, struct v4l2_subdev_fh *fh)
{
	struct mindone_imx766 *sensor = to_imx766(sd);
	unsigned long flags;

	spin_lock_irqsave(&sensor->prewarm_lock, flags);
	if (!sensor->removing && !READ_ONCE(sensor->hw_initialized) &&
	    READ_ONCE(autosuspend_ms) > 0)
		schedule_work(&sensor->prewarm_work);
	spin_unlock_irqrestore(&sensor->prewarm_lock, flags);
	return 0;
}

static int imx766_init_state(struct v4l2_subdev *sd, struct v4l2_subdev_state *sd_state)
{
	struct mindone_imx766 *sensor = to_imx766(sd);
	struct v4l2_mbus_framefmt *fmt = v4l2_subdev_state_get_format(sd_state, 0);

	imx766_fill_format(sensor, &imx766_modes[0], fmt);
	return 0;
}

static ssize_t temp_c_show(struct device *dev, struct device_attribute *attr, char *buf)
{
	struct v4l2_subdev *sd = dev_get_drvdata(dev);
	struct mindone_imx766 *sensor = to_imx766(sd);
	u8 raw_temp = 0;
	int temp_c;
	int ret;

	if (pm_runtime_get_if_in_use(dev) <= 0)
		return -EAGAIN;
	mutex_lock(&sensor->lock);
	ret = imx766_read_reg(sensor, IMX766_REG_TEMP_VAL, &raw_temp, 1);
	mutex_unlock(&sensor->lock);
	pm_runtime_mark_last_busy(dev);
	pm_runtime_put_autosuspend(dev);
	if (ret)
		return ret;
	if (raw_temp <= 0x60)
		temp_c = raw_temp;
	else if (raw_temp <= 0x7f)
		temp_c = 97;
	else if (raw_temp <= 0xe2)
		temp_c = -30;
	else
		temp_c = (s8)raw_temp;
	return sysfs_emit(buf, "%d\n", temp_c);
}
static DEVICE_ATTR_RO(temp_c);

static ssize_t qsc_status_show(struct device *dev, struct device_attribute *attr, char *buf)
{
	struct v4l2_subdev *sd = dev_get_drvdata(dev);
	struct mindone_imx766 *sensor = to_imx766(sd);
	bool valid;
	bool uploaded;
	u8 checksum;

	mutex_lock(&sensor->lock);
	valid = sensor->qsc_valid;
	uploaded = sensor->qsc_uploaded;
	checksum = sensor->qsc_checksum;
	mutex_unlock(&sensor->lock);

	return sysfs_emit(buf, "valid=%u uploaded=%u checksum=0x%02x\n",
			  valid ? 1U : 0U, uploaded ? 1U : 0U, checksum);
}
static DEVICE_ATTR_RO(qsc_status);

static ssize_t warm_stats_show(struct device *dev,
			       struct device_attribute *attr, char *buf)
{
	struct v4l2_subdev *sd = dev_get_drvdata(dev);
	struct mindone_imx766 *sensor = to_imx766(sd);
	u64 cold;
	u64 warm;
	bool hw_init;

	mutex_lock(&sensor->lock);
	cold = sensor->cold_boot_count;
	warm = sensor->warm_reopen_count;
	hw_init = READ_ONCE(sensor->hw_initialized);
	mutex_unlock(&sensor->lock);

	return sysfs_emit(buf, "cold=%llu warm=%llu hw_init=%u\n",
			  cold, warm, hw_init ? 1U : 0U);
}
static DEVICE_ATTR_RO(warm_stats);

static void imx766_eeprom_work(struct work_struct *work)
{
	struct mindone_imx766 *sensor =
		container_of(work, struct mindone_imx766, eeprom_work);

	if (READ_ONCE(sensor->removing))
		return;
	(void)imx766_load_eeprom_cache(sensor);
}

static ssize_t eeprom_read(struct file *filp, struct kobject *kobj,
			   const struct bin_attribute *attr,
			   char *buf, loff_t off, size_t count)
{
	struct device *dev = kobj_to_dev(kobj);
	struct v4l2_subdev *sd = dev_get_drvdata(dev);
	struct mindone_imx766 *sensor = to_imx766(sd);
	bool need_load;
	int ret;

	if (off < 0 || off >= IMX766_EEPROM_SIZE)
		return 0;
	if (count > IMX766_EEPROM_SIZE - (size_t)off)
		count = IMX766_EEPROM_SIZE - (size_t)off;
	if (!count)
		return 0;

	mutex_lock(&sensor->lock);
	need_load = !sensor->eeprom_valid && !sensor->eeprom_attempted;
	mutex_unlock(&sensor->lock);

	if (need_load) {
		ret = imx766_load_eeprom_cache(sensor);
		if (ret < 0)
			return ret;
	}

	mutex_lock(&sensor->lock);
	if (!sensor->eeprom_valid || !sensor->eeprom_data) {
		mutex_unlock(&sensor->lock);
		return -ENODATA;
	}
	memcpy(buf, sensor->eeprom_data + off, count);
	mutex_unlock(&sensor->lock);
	return count;
}
static const BIN_ATTR_RO(eeprom, IMX766_EEPROM_SIZE);

static struct attribute *imx766_attrs[] = {
	&dev_attr_temp_c.attr,
	&dev_attr_qsc_status.attr,
	&dev_attr_warm_stats.attr,
	NULL,
};

static const struct bin_attribute *const imx766_bin_attrs[] = {
	&bin_attr_eeprom,
	NULL,
};

static const struct attribute_group imx766_attr_group = {
	.attrs = imx766_attrs,
	.bin_attrs = imx766_bin_attrs,
};

static long imx766_command(struct v4l2_subdev *sd, unsigned int cmd, void *arg)
{
	struct mindone_imx766 *sensor = to_imx766(sd);
	const struct mindone_frame_sync *sync = arg;
	unsigned long flags;

	if (cmd != MINDONE_V4L2_CMD_SOF)
		return -ENOTTY;

	spin_lock_irqsave(&sensor->sof_lock, flags);
	if (sensor->sof_streaming) {
		sensor->last_sof_ns = (sync && sync->sof_boottime_ns)
				      ? sync->sof_boottime_ns
				      : ktime_get_boottime_ns();
		if (sensor->next_sof_fll)
			sensor->sof_fll = sensor->next_sof_fll;
		sensor->sof_lshift = sensor->next_sof_lshift;
		if (sensor->ae_pending && !READ_ONCE(sensor->removing))
			queue_work(system_highpri_wq, &sensor->ae_work);
	}
	spin_unlock_irqrestore(&sensor->sof_lock, flags);
	return 0;
}

static const struct v4l2_subdev_core_ops imx766_core_ops = {
	.command = imx766_command,
	.subscribe_event = v4l2_ctrl_subdev_subscribe_event,
	.unsubscribe_event = v4l2_event_subdev_unsubscribe,
};

static const struct v4l2_subdev_video_ops imx766_video_ops = {
	.s_stream = imx766_s_stream,
};

static const struct v4l2_subdev_pad_ops imx766_pad_ops = {
	.enum_mbus_code = imx766_enum_mbus_code,
	.enum_frame_size = imx766_enum_frame_size,
	.enum_frame_interval = imx766_enum_frame_interval,
	.get_fmt = v4l2_subdev_get_fmt,
	.set_fmt = imx766_set_pad_format,
	.get_selection = imx766_get_selection,
	.get_frame_interval = imx766_get_frame_interval,
	.set_frame_interval = imx766_set_frame_interval,
	.get_frame_desc = imx766_get_frame_desc,
};

static const struct v4l2_subdev_ops imx766_subdev_ops = {
	.core = &imx766_core_ops,
	.video = &imx766_video_ops,
	.pad = &imx766_pad_ops,
};

static const struct v4l2_subdev_internal_ops imx766_internal_ops = {
	.open = imx766_subdev_open,
	.init_state = imx766_init_state,
};

static int imx766_init_controls(struct mindone_imx766 *sensor)
{
	struct v4l2_ctrl_handler *hdl = &sensor->ctrl_handler;
	struct v4l2_fwnode_device_properties props;
	const struct imx766_mode *m = sensor->cur_mode;
	u32 exp_max = (IMX766_MAX_FLL - IMX766_SHUTTER_MARGIN) << IMX766_MAX_CIT_LSHIFT;
	int ret;

	ret = v4l2_ctrl_handler_init(hdl, 13);
	if (ret)
		return ret;
	hdl->lock = &sensor->lock;

	sensor->pixel_rate = v4l2_ctrl_new_std(hdl, NULL,
					       V4L2_CID_PIXEL_RATE,
					       IMX766_PCLK_FULL_HZ,
					       IMX766_PCLK_BINNED_HZ, 1,
					       m->pixel_rate);
	sensor->link_freq = v4l2_ctrl_new_int_menu(hdl, NULL,
						   V4L2_CID_LINK_FREQ,
						   ARRAY_SIZE(imx766_link_freq_menu) - 1,
						   m->link_freq_idx,
						   imx766_link_freq_menu);
	if (sensor->link_freq)
		sensor->link_freq->flags |= V4L2_CTRL_FLAG_READ_ONLY;

	sensor->hblank = v4l2_ctrl_new_std(hdl, NULL,
					   V4L2_CID_HBLANK,
					   m->line_length - m->width,
					   m->line_length - m->width, 1,
					   m->line_length - m->width);
	if (sensor->hblank)
		sensor->hblank->flags |= V4L2_CTRL_FLAG_READ_ONLY;

	sensor->vblank = v4l2_ctrl_new_std(hdl, &imx766_ctrl_ops,
					   V4L2_CID_VBLANK,
					   m->frame_length - m->height,
					   IMX766_MAX_FLL - m->height, 1,
					   m->frame_length - m->height);
	sensor->exposure = v4l2_ctrl_new_std(hdl, &imx766_ctrl_ops,
					     V4L2_CID_EXPOSURE,
					     IMX766_MIN_SHUTTER, exp_max,
					     1, 976);
	sensor->analogue_gain = v4l2_ctrl_new_std(hdl, &imx766_ctrl_ops,
						  V4L2_CID_ANALOGUE_GAIN,
						  IMX766_MIN_GAIN_64,
						  IMX766_MAX_GAIN_BINNED_64,
						  1, IMX766_MIN_GAIN_64);
	sensor->digital_gain = v4l2_ctrl_new_std(hdl, &imx766_ctrl_ops,
						 V4L2_CID_DIGITAL_GAIN,
						 IMX766_MIN_DGAIN_256,
						 IMX766_MAX_DGAIN_256,
						 1, IMX766_MIN_DGAIN_256);
	sensor->hflip = v4l2_ctrl_new_std(hdl, &imx766_ctrl_ops,
					  V4L2_CID_HFLIP, 0, 1, 1, 0);
	sensor->vflip = v4l2_ctrl_new_std(hdl, &imx766_ctrl_ops,
					  V4L2_CID_VFLIP, 0, 1, 1, 0);
	sensor->test_pattern = v4l2_ctrl_new_std_menu_items(hdl, &imx766_ctrl_ops,
							    V4L2_CID_TEST_PATTERN,
							    ARRAY_SIZE(imx766_test_pattern_menu) - 1,
							    0, 0,
							    imx766_test_pattern_menu);
	if (v4l2_fwnode_device_parse(&sensor->client->dev, &props) == 0)
		v4l2_ctrl_new_fwnode_properties(hdl, NULL, &props);

	if (hdl->error) {
		ret = hdl->error;
		v4l2_ctrl_handler_free(hdl);
		return ret;
	}
	sensor->ae_cluster[0] = sensor->vblank;
	sensor->ae_cluster[1] = sensor->exposure;
	sensor->ae_cluster[2] = sensor->analogue_gain;
	sensor->ae_cluster[3] = sensor->digital_gain;
	v4l2_ctrl_cluster(4, sensor->ae_cluster);
	sensor->sd.ctrl_handler = hdl;
	return 0;
}

static int imx766_probe(struct i2c_client *client)
{
	struct mindone_imx766 *sensor;
	int ret;

	sensor = devm_kzalloc(&client->dev, sizeof(*sensor), GFP_KERNEL);
	if (!sensor)
		return -ENOMEM;

	sensor->eeprom_data = devm_kzalloc(&client->dev, IMX766_EEPROM_SIZE, GFP_KERNEL);
	if (!sensor->eeprom_data)
		return -ENOMEM;

	sensor->client = client;
	sensor->cur_mode = &imx766_modes[0];
	sensor->lshift_reg = -1;
	sensor->auto_extend_reg = -1;
	sensor->hw_test_pattern = -1;
	sensor->hw_dgain = -1;
	mutex_init(&sensor->eeprom_lock);
	mutex_init(&sensor->lock);
	INIT_WORK(&sensor->prewarm_work, imx766_prewarm_work);
	INIT_WORK(&sensor->ae_work, imx766_ae_work);
	INIT_WORK(&sensor->eeprom_work, imx766_eeprom_work);
	spin_lock_init(&sensor->prewarm_lock);
	spin_lock_init(&sensor->sof_lock);

	sensor->mclk = devm_clk_get_optional(&client->dev, "mclk");
	if (IS_ERR(sensor->mclk))
		return PTR_ERR(sensor->mclk);
	sensor->mclk_src = devm_clk_get_optional(&client->dev, "mclk_src");
	if (IS_ERR(sensor->mclk_src))
		return PTR_ERR(sensor->mclk_src);

	sensor->pinctrl = devm_pinctrl_get(&client->dev);
	if (IS_ERR(sensor->pinctrl)) {
		ret = PTR_ERR(sensor->pinctrl);
		if (ret == -EPROBE_DEFER)
			return ret;
		sensor->pinctrl = NULL;
	} else {
		sensor->pins_mclk_on = pinctrl_lookup_state(sensor->pinctrl, "mclk_on");
		if (IS_ERR(sensor->pins_mclk_on))
			sensor->pins_mclk_on = NULL;
		sensor->pins_mclk_off = pinctrl_lookup_state(sensor->pinctrl, "mclk_off");
		if (IS_ERR(sensor->pins_mclk_off))
			sensor->pins_mclk_off = NULL;
	}

	sensor->reset_gpio = devm_gpiod_get_optional(&client->dev, "reset", GPIOD_OUT_LOW);
	if (IS_ERR(sensor->reset_gpio))
		return PTR_ERR(sensor->reset_gpio);
	sensor->vcama_gpio = devm_gpiod_get_optional(&client->dev, "vcama", GPIOD_OUT_LOW);
	if (IS_ERR(sensor->vcama_gpio))
		return PTR_ERR(sensor->vcama_gpio);
	sensor->vcamd_gpio = devm_gpiod_get_optional(&client->dev, "vcamd", GPIOD_OUT_LOW);
	if (IS_ERR(sensor->vcamd_gpio))
		return PTR_ERR(sensor->vcamd_gpio);
	sensor->vcamio_gpio = devm_gpiod_get_optional(&client->dev, "vcamio", GPIOD_OUT_LOW);
	if (IS_ERR(sensor->vcamio_gpio))
		return PTR_ERR(sensor->vcamio_gpio);
	sensor->vcamaf_gpio = devm_gpiod_get_optional(&client->dev, "vcamaf", GPIOD_OUT_LOW);
	if (IS_ERR(sensor->vcamaf_gpio))
		return PTR_ERR(sensor->vcamaf_gpio);

	sensor->vcama1_reg = devm_regulator_get_optional(&client->dev, "vcama1");
	if (IS_ERR(sensor->vcama1_reg)) {
		ret = PTR_ERR(sensor->vcama1_reg);
		if (ret == -EPROBE_DEFER)
			return ret;
		sensor->vcama1_reg = NULL;
	}
	sensor->vcamio_reg = devm_regulator_get_optional(&client->dev, "vcamio");
	if (IS_ERR(sensor->vcamio_reg)) {
		ret = PTR_ERR(sensor->vcamio_reg);
		if (ret == -EPROBE_DEFER)
			return ret;
		sensor->vcamio_reg = NULL;
	}
	sensor->vcamaf_reg = devm_regulator_get_optional(&client->dev, "vcamaf");
	if (IS_ERR(sensor->vcamaf_reg)) {
		ret = PTR_ERR(sensor->vcamaf_reg);
		if (ret == -EPROBE_DEFER)
			return ret;
		sensor->vcamaf_reg = NULL;
	}

	v4l2_i2c_subdev_init(&sensor->sd, client, &imx766_subdev_ops);
	sensor->sd.internal_ops = &imx766_internal_ops;
	sensor->sd.flags |= V4L2_SUBDEV_FL_HAS_DEVNODE | V4L2_SUBDEV_FL_HAS_EVENTS;
	sensor->sd.entity.function = MEDIA_ENT_F_CAM_SENSOR;
	sensor->pad.flags = MEDIA_PAD_FL_SOURCE;

	ret = imx766_init_controls(sensor);
	if (ret)
		return ret;
	sensor->sd.state_lock = &sensor->lock;

	ret = media_entity_pads_init(&sensor->sd.entity, 1, &sensor->pad);
	if (ret)
		goto err_ctrl;

	ret = v4l2_subdev_init_finalize(&sensor->sd);
	if (ret)
		goto err_entity;

	imx766_resolve_consumers(sensor);
	(void)mtk_i2c_set_slow_target(client->adapter->nr, client->addr,
				      IMX766_BUS_HZ);

	ret = imx766_power_on(&client->dev);
	if (ret)
		goto err_subdev;

	ret = imx766_identify(sensor);
	if (ret) {
		imx766_power_off(&client->dev);
		goto err_subdev;
	}

	ret = sysfs_create_group(&client->dev.kobj, &imx766_attr_group);
	if (ret) {
		imx766_power_off(&client->dev);
		goto err_subdev;
	}

	pm_runtime_set_active(&client->dev);
	pm_runtime_get_noresume(&client->dev);
	pm_runtime_set_autosuspend_delay(&client->dev,
					 min_t(unsigned int, READ_ONCE(autosuspend_ms),
					       IMX766_AUTOSUSPEND_MAX_MS));
	pm_runtime_use_autosuspend(&client->dev);
	pm_runtime_enable(&client->dev);

	ret = v4l2_async_register_subdev(&sensor->sd);
	if (ret)
		goto err_pm;

	pm_runtime_mark_last_busy(&client->dev);
	pm_runtime_put_autosuspend(&client->dev);
	schedule_work(&sensor->eeprom_work);
	return 0;

err_pm:
	{
		unsigned long flags;

		spin_lock_irqsave(&sensor->prewarm_lock, flags);
		WRITE_ONCE(sensor->removing, true);
		spin_unlock_irqrestore(&sensor->prewarm_lock, flags);
		spin_lock_irqsave(&sensor->sof_lock, flags);
		sensor->sof_streaming = false;
		sensor->ae_pending = false;
		spin_unlock_irqrestore(&sensor->sof_lock, flags);
	}
	disable_work_sync(&sensor->eeprom_work);
	disable_work_sync(&sensor->ae_work);
	disable_work_sync(&sensor->prewarm_work);
	sysfs_remove_group(&client->dev.kobj, &imx766_attr_group);
	pm_runtime_disable(&client->dev);
	pm_runtime_put_noidle(&client->dev);
	pm_runtime_dont_use_autosuspend(&client->dev);
	if (!pm_runtime_status_suspended(&client->dev))
		imx766_power_off(&client->dev);
	pm_runtime_set_suspended(&client->dev);
err_subdev:
	mtk_i2c_set_slow_target(client->adapter->nr, client->addr, 0);
	imx766_release_consumers(sensor);
	v4l2_subdev_cleanup(&sensor->sd);
err_entity:
	media_entity_cleanup(&sensor->sd.entity);
err_ctrl:
	v4l2_ctrl_handler_free(&sensor->ctrl_handler);
	return ret;
}

static void imx766_remove(struct i2c_client *client)
{
	struct v4l2_subdev *sd = i2c_get_clientdata(client);
	struct mindone_imx766 *sensor = to_imx766(sd);
	unsigned long flags;

	spin_lock_irqsave(&sensor->prewarm_lock, flags);
	WRITE_ONCE(sensor->removing, true);
	spin_unlock_irqrestore(&sensor->prewarm_lock, flags);
	spin_lock_irqsave(&sensor->sof_lock, flags);
	sensor->sof_streaming = false;
	sensor->ae_pending = false;
	spin_unlock_irqrestore(&sensor->sof_lock, flags);
	v4l2_async_unregister_subdev(&sensor->sd);
	disable_work_sync(&sensor->eeprom_work);
	disable_work_sync(&sensor->ae_work);
	disable_work_sync(&sensor->prewarm_work);
	sysfs_remove_group(&client->dev.kobj, &imx766_attr_group);
	pm_runtime_disable(&client->dev);
	pm_runtime_dont_use_autosuspend(&client->dev);
	if (!pm_runtime_status_suspended(&client->dev))
		imx766_power_off(&client->dev);
	pm_runtime_set_suspended(&client->dev);
	mtk_i2c_set_slow_target(client->adapter->nr, client->addr, 0);
	imx766_release_consumers(sensor);
	v4l2_subdev_cleanup(&sensor->sd);
	media_entity_cleanup(&sensor->sd.entity);
	v4l2_ctrl_handler_free(&sensor->ctrl_handler);
}

static int imx766_suspend(struct device *dev)
{
	struct v4l2_subdev *sd = dev_get_drvdata(dev);
	struct mindone_imx766 *sensor = to_imx766(sd);
	int ret;

	disable_work_sync(&sensor->eeprom_work);
	disable_work_sync(&sensor->prewarm_work);
	disable_work_sync(&sensor->ae_work);
	mutex_lock(&sensor->lock);
	if (sensor->streaming) {
		mutex_unlock(&sensor->lock);
		enable_work(&sensor->ae_work);
		enable_work(&sensor->prewarm_work);
		enable_work(&sensor->eeprom_work);
		return -EBUSY;
	}
	mutex_unlock(&sensor->lock);
	ret = pm_runtime_force_suspend(dev);
	if (ret) {
		enable_work(&sensor->ae_work);
		enable_work(&sensor->prewarm_work);
		enable_work(&sensor->eeprom_work);
	}
	return ret;
}

static int imx766_resume(struct device *dev)
{
	struct v4l2_subdev *sd = dev_get_drvdata(dev);
	struct mindone_imx766 *sensor = to_imx766(sd);
	int ret;

	ret = pm_runtime_force_resume(dev);
	enable_work(&sensor->ae_work);
	enable_work(&sensor->prewarm_work);
	enable_work(&sensor->eeprom_work);
	return ret;
}

static const struct dev_pm_ops imx766_pm_ops = {
	SET_SYSTEM_SLEEP_PM_OPS(imx766_suspend, imx766_resume)
	SET_RUNTIME_PM_OPS(imx766_power_off, imx766_power_on, NULL)
};

static const struct of_device_id imx766_of_match[] = {
	{ .compatible = "sony,imx766-mindone" },
	{ }
};
MODULE_DEVICE_TABLE(of, imx766_of_match);

static struct i2c_driver mindone_imx766_driver = {
	.driver = {
		.name = "mindone-imx766",
		.of_match_table = imx766_of_match,
		.pm = &imx766_pm_ops,
		.probe_type = PROBE_PREFER_ASYNCHRONOUS,
	},
	.probe = imx766_probe,
	.remove = imx766_remove,
};
module_i2c_driver(mindone_imx766_driver);

MODULE_DESCRIPTION("Sony IMX766 V4L2 camera sensor driver for iKKO MindOne");
MODULE_LICENSE("GPL");
