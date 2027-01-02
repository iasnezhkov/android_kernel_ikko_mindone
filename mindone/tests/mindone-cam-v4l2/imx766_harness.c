// SPDX-License-Identifier: GPL-2.0
/* Copyright (C) 2026 The LineageOS Project */
#include "cam_stubs.h"
#include "mindone_cam_v4l2.h"
#include "mindone_imx766_regs.h"

struct imx_i2c_op {
	int is_read;
	u16 addr;
	u16 reg;
	u8 val;
	size_t len;
};

struct imx_pwr_ev {
	char tag[24];
	int val;
};

static struct {
	u8 sensor_regs[65536];
	u8 eeprom_mem[8192];
	struct imx_i2c_op i2c_log[8192];
	int i2c_log_n;
	int i2c_batch_transfers;
	int i2c_max_batch;
	int i2c_fail_addr;
	int i2c_fail_rc;
	struct imx_pwr_ev pwr_log[64];
	int pwr_log_n;
	int nvmem_has_valid;
	int nvmem_has_qsc;
	u8 nvmem_valid_byte;
	u8 nvmem_qsc_buf[3073];
	size_t nvmem_qsc_len;
	int nvmem_read_err;
	struct clk mclk;
	struct clk mclk_src;
	struct pinctrl pinctrl;
	struct pinctrl_state pins_on;
	struct pinctrl_state pins_off;
	struct gpio_desc reset_gpio;
	struct gpio_desc vcama_gpio;
	struct gpio_desc vcamd_gpio;
	struct gpio_desc vcamio_gpio;
	struct gpio_desc vcamaf_gpio;
	struct regulator vcama1_reg;
	struct regulator vcamio_reg;
	struct regulator vcamaf_reg;
	struct device_node sensor_np;
	struct device_node ois_np;
	struct i2c_client ois_client;
	int ois_has_phandle;
	int sysfs_created;
} isim;

static void isim_record_pwr(const char *tag, int val)
{
	if (isim.pwr_log_n < 64) {
		strscpy(isim.pwr_log[isim.pwr_log_n].tag, tag, 24);
		isim.pwr_log[isim.pwr_log_n].val = val;
		isim.pwr_log_n++;
	}
}

static void isim_reset(void)
{
	memset(&isim, 0, sizeof(isim));
	stub_mono_ns = 1000000000ULL;
	stub_boot_ns = 90000000000ULL;
	stub_slow_target_nr = -1;
	stub_slow_target_addr = 0;
	stub_slow_target_hz = 0;
	stub_slow_target_calls = 0;
	isim.sensor_regs[0x0016] = 0x07;
	isim.sensor_regs[0x0017] = 0x66;
	isim.sensor_regs[0x013a] = 0x2a;
	isim.sensor_regs[0x3128] = 0x40;
	isim.mclk.name = "mclk";
	isim.mclk_src.name = "mclk_src";
	isim.pins_on.name = "mclk_on";
	isim.pins_off.name = "mclk_off";
	isim.reset_gpio.name = "reset";
	isim.vcama_gpio.name = "vcama";
	isim.vcamd_gpio.name = "vcamd";
	isim.vcamio_gpio.name = "vcamio";
	isim.vcamaf_gpio.name = "vcamaf";
	isim.vcama1_reg.name = "vcama1";
	isim.vcamio_reg.name = "vcamio";
	isim.vcamaf_reg.name = "vcamaf";
	isim.sensor_np.name = "sensor@10";
	isim.sensor_np.available = 1;
	isim.ois_np.name = "camera_main_ois@69";
	isim.ois_np.available = 1;
	isim.ois_client.addr = 0x69;
	isim.ois_client.dev.init_name = "4-0069";
	isim.ois_client.dev.pm_enabled = 1;
	isim.ois_client.dev.refcount = 1;
	isim.ois_has_phandle = 1;
}

static int i2c_master_send(const struct i2c_client *client, const u8 *buf, int count)
{
	u16 reg;
	int i;

	if (isim.i2c_fail_rc && (isim.i2c_fail_addr == 0 || isim.i2c_fail_addr == client->addr))
		return isim.i2c_fail_rc;
	assert(count >= 3);
	reg = ((u16)buf[0] << 8) | buf[1];
	for (i = 0; i < count - 2; i++) {
		u16 r = (u16)(reg + i);

		isim.sensor_regs[r] = buf[2 + i];
		if (isim.i2c_log_n < 8192)
			isim.i2c_log[isim.i2c_log_n++] = (struct imx_i2c_op){ 0, client->addr, r, buf[2 + i], (size_t)(count - 2) };
	}
	return count;
}

static int i2c_transfer(struct i2c_adapter *adap, struct i2c_msg *msgs, int num)
{
	u16 addr;
	u16 off;
	size_t i;

	(void)adap;
	assert(num >= 1);
	if (!(msgs[0].flags & I2C_M_RD) && (num == 1 || !(msgs[1].flags & I2C_M_RD))) {
		int m;

		if (num > 1) {
			isim.i2c_batch_transfers++;
			if (num > isim.i2c_max_batch)
				isim.i2c_max_batch = num;
		}
		for (m = 0; m < num; m++) {
			assert(!(msgs[m].flags & I2C_M_RD));
			assert(msgs[m].len >= 3);
			if (num > 1) {
				u16 reg0 = ((u16)msgs[m].buf[0] << 8) | msgs[m].buf[1];

				assert(msgs[m].addr == msgs[0].addr);
				assert(msgs[m].len == msgs[0].len);
				assert(reg0 != 0x793b && reg0 != 0x33f2);
			}
			if (isim.i2c_fail_rc && (isim.i2c_fail_addr == 0 || isim.i2c_fail_addr == msgs[m].addr))
				return isim.i2c_fail_rc;
			off = ((u16)msgs[m].buf[0] << 8) | msgs[m].buf[1];
			for (i = 0; i < (size_t)(msgs[m].len - 2); i++) {
				u16 r = (u16)(off + i);

				isim.sensor_regs[r] = msgs[m].buf[2 + i];
				if (isim.i2c_log_n < 8192)
					isim.i2c_log[isim.i2c_log_n++] = (struct imx_i2c_op){ 0, msgs[m].addr, r, msgs[m].buf[2 + i], (size_t)(msgs[m].len - 2) };
			}
		}
		return num;
	}
	assert(num == 2 && msgs[0].len == 2 && (msgs[1].flags & I2C_M_RD));
	addr = msgs[0].addr;
	if (isim.i2c_fail_rc && (isim.i2c_fail_addr == 0 || isim.i2c_fail_addr == addr))
		return isim.i2c_fail_rc;
	off = ((u16)msgs[0].buf[0] << 8) | msgs[0].buf[1];
	if (addr == 0x50) {
		assert((size_t)off + msgs[1].len <= sizeof(isim.eeprom_mem));
		memcpy(msgs[1].buf, &isim.eeprom_mem[off], msgs[1].len);
	} else {
		for (i = 0; i < msgs[1].len; i++)
			msgs[1].buf[i] = isim.sensor_regs[(u16)(off + i)];
	}
	if (isim.i2c_log_n < 8192)
		isim.i2c_log[isim.i2c_log_n++] = (struct imx_i2c_op){ 1, addr, off, msgs[1].buf[0], msgs[1].len };
	return 2;
}

static struct nvmem_cell *nvmem_cell_get(struct device *dev, const char *id)
{
	struct nvmem_cell *cell;

	(void)dev;
	if (!strcmp(id, "otp_valid")) {
		if (!isim.nvmem_has_valid)
			return ERR_PTR(-ENOENT);
		cell = calloc(1, sizeof(*cell));
		cell->name = "otp_valid";
		cell->data = &isim.nvmem_valid_byte;
		cell->len = 1;
		cell->fail_rc = isim.nvmem_read_err;
		return cell;
	}
	if (!strcmp(id, "qsc")) {
		if (!isim.nvmem_has_qsc)
			return ERR_PTR(-ENOENT);
		cell = calloc(1, sizeof(*cell));
		cell->name = "qsc";
		cell->data = isim.nvmem_qsc_buf;
		cell->len = isim.nvmem_qsc_len;
		cell->fail_rc = isim.nvmem_read_err;
		return cell;
	}
	return ERR_PTR(-ENOENT);
}

static void *nvmem_cell_read(struct nvmem_cell *cell, size_t *len)
{
	u8 *buf;

	if (cell->fail_rc)
		return ERR_PTR(cell->fail_rc);
	buf = malloc(cell->len);
	memcpy(buf, cell->data, cell->len);
	*len = cell->len;
	return buf;
}

static void nvmem_cell_put(struct nvmem_cell *cell)
{
	free(cell);
}

static void gpiod_set_value_cansleep(struct gpio_desc *desc, int value)
{
	if (!desc)
		return;
	desc->val = value;
	isim_record_pwr(desc->name, value);
}

static int regulator_set_voltage(struct regulator *r, int min_uv, int max_uv)
{
	(void)max_uv;
	if (r)
		r->uv = min_uv;
	return 0;
}

static int regulator_enable(struct regulator *r)
{
	if (!r)
		return 0;
	if (r->fail_rc)
		return r->fail_rc;
	r->enabled++;
	isim_record_pwr(r->name, 1);
	return 0;
}

static int regulator_disable(struct regulator *r)
{
	if (!r)
		return 0;
	r->enabled--;
	isim_record_pwr(r->name, 0);
	return 0;
}

static int pinctrl_select_state(struct pinctrl *p, struct pinctrl_state *st)
{
	(void)p;
	if (st) {
		st->selected++;
		isim_record_pwr(st->name, 1);
	}
	return 0;
}

static int clk_set_parent(struct clk *c, struct clk *p)
{
	if (c)
		c->parent = p;
	return 0;
}

static int clk_set_rate(struct clk *c, unsigned long rate)
{
	if (c)
		c->rate = rate;
	return 0;
}

static int clk_prepare_enable(struct clk *c)
{
	if (!c)
		return 0;
	if (c->fail_rc)
		return c->fail_rc;
	c->enabled++;
	isim_record_pwr("mclk", 1);
	return 0;
}

static void clk_disable_unprepare(struct clk *c)
{
	if (!c)
		return;
	c->enabled--;
	isim_record_pwr("mclk", 0);
}

static struct clk *devm_clk_get_optional(struct device *dev, const char *id)
{
	(void)dev;
	if (!strcmp(id, "mclk"))
		return &isim.mclk;
	if (!strcmp(id, "mclk_src"))
		return &isim.mclk_src;
	return NULL;
}

static struct pinctrl *devm_pinctrl_get(struct device *dev)
{
	(void)dev;
	return &isim.pinctrl;
}

static struct pinctrl_state *pinctrl_lookup_state(struct pinctrl *p, const char *name)
{
	(void)p;
	if (!strcmp(name, "mclk_on"))
		return &isim.pins_on;
	if (!strcmp(name, "mclk_off"))
		return &isim.pins_off;
	return ERR_PTR(-ENOENT);
}

static struct gpio_desc *devm_gpiod_get_optional(struct device *dev, const char *con_id, int flags)
{
	(void)dev; (void)flags;
	if (!strcmp(con_id, "reset"))
		return &isim.reset_gpio;
	if (!strcmp(con_id, "vcama"))
		return &isim.vcama_gpio;
	if (!strcmp(con_id, "vcamd"))
		return &isim.vcamd_gpio;
	if (!strcmp(con_id, "vcamio"))
		return &isim.vcamio_gpio;
	if (!strcmp(con_id, "vcamaf"))
		return &isim.vcamaf_gpio;
	return NULL;
}

static struct regulator *devm_regulator_get_optional(struct device *dev, const char *id)
{
	(void)dev;
	if (!strcmp(id, "vcama1"))
		return &isim.vcama1_reg;
	if (!strcmp(id, "vcamio"))
		return &isim.vcamio_reg;
	if (!strcmp(id, "vcamaf"))
		return &isim.vcamaf_reg;
	return ERR_PTR(-ENODEV);
}

static struct device_node *of_parse_phandle(const struct device_node *np, const char *phandle_name, int index)
{
	(void)np;
	if (!strcmp(phandle_name, "mindone,ois") && index == 0 && isim.ois_has_phandle)
		return &isim.ois_np;
	return NULL;
}

static struct i2c_client *of_find_i2c_device_by_node(struct device_node *np)
{
	if (np == &isim.ois_np) {
		isim.ois_client.dev.refcount++;
		return &isim.ois_client;
	}
	return NULL;
}

static int sysfs_create_group(struct kobject *kobj, const struct attribute_group *grp)
{
	(void)kobj; (void)grp;
	isim.sysfs_created = 1;
	return 0;
}

static void sysfs_remove_group(struct kobject *kobj, const struct attribute_group *grp)
{
	(void)kobj; (void)grp;
	isim.sysfs_created = 0;
}

static int imx_pm_resume_and_get(struct device *dev)
{
	int rc = pm_runtime_resume_and_get(dev);

	if (dev == &isim.ois_client.dev && rc >= 0)
		isim_record_pwr("ois", 1);
	return rc;
}

static int imx_pm_put_sync(struct device *dev)
{
	if (dev == &isim.ois_client.dev)
		isim_record_pwr("ois", 0);
	return pm_runtime_put_sync(dev);
}

#define pm_runtime_resume_and_get(d) imx_pm_resume_and_get(d)
#define pm_runtime_put_sync(d) imx_pm_put_sync(d)

PRODUCTION_UNIT

#undef pm_runtime_resume_and_get
#undef pm_runtime_put_sync

static u16 find_reg16(const struct mindone_reg8 *regs, size_t n, u16 hi_addr)
{
	int hi = -1;
	int lo = -1;
	size_t i;

	for (i = 0; i < n; i++) {
		if (regs[i].addr == hi_addr)
			hi = regs[i].val;
		if (regs[i].addr == (u16)(hi_addr + 1U))
			lo = regs[i].val;
	}
	assert(hi >= 0 && lo >= 0);
	return (u16)(((u16)hi << 8) | (u16)lo);
}

static int find_reg8(const struct mindone_reg8 *regs, size_t n, u16 addr)
{
	size_t i;

	for (i = 0; i < n; i++) {
		if (regs[i].addr == addr)
			return regs[i].val;
	}
	return -1;
}

static struct mindone_imx766 *setup_sensor(struct i2c_adapter *adap, struct i2c_client *client)
{
	isim_reset();
	memset(adap, 0, sizeof(*adap));
	memset(client, 0, sizeof(*client));
	adap->nr = 4;
	client->adapter = adap;
	client->addr = 0x10;
	client->dev.of_node = &isim.sensor_np;
	client->dev.pm_runtime_suspend_cb = imx766_power_off;
	assert(imx766_probe(client) == 0);
	return to_imx766(i2c_get_clientdata(client));
}

static void build_valid_qsc(u8 *buf)
{
	u32 sum = 0;
	size_t i;

	for (i = 0; i < IMX766_QSC_SIZE; i++) {
		buf[i] = (u8)((i * 37U + 13U) & 0xffU);
		sum += buf[i];
	}
	buf[IMX766_QSC_SIZE] = (u8)((sum % 255U) + 1U);
}

static void case_modes_and_regs(void)
{
	struct i2c_adapter adap;
	struct i2c_client client;
	struct mindone_imx766 *sensor = setup_sensor(&adap, &client);
	size_t i;

	assert(ARRAY_SIZE(imx766_modes) == 6);
	for (i = 0; i < ARRAY_SIZE(imx766_modes); i++) {
		const struct imx766_mode *m = &imx766_modes[i];
		u16 fll = find_reg16(m->regs, m->num_regs, 0x0340);
		u16 y_sta = find_reg16(m->regs, m->num_regs, 0x0346);
		u16 y_end = find_reg16(m->regs, m->num_regs, 0x034a);
		u16 x_out = find_reg16(m->regs, m->num_regs, 0x034c);
		u16 y_out = find_reg16(m->regs, m->num_regs, 0x034e);
		u16 dig_w = find_reg16(m->regs, m->num_regs, 0x040c);
		u16 dig_h = find_reg16(m->regs, m->num_regs, 0x040e);
		u8 pdaf_en = find_reg8(m->regs, m->num_regs, 0x30b4);
		u16 cit = find_reg16(m->regs, m->num_regs, 0x0202);
		u64 denom = (u64)m->line_length * (u64)m->frame_length;
		u64 actual_fps_x100 = (m->pixel_rate * 100ULL) / denom;
		u64 expected_fps_x100 = ((u64)m->interval_den * 100ULL) / m->interval_num;
		s64 diff = (s64)actual_fps_x100 - (s64)expected_fps_x100;

		assert(fll == m->frame_length);
		assert(y_sta == m->crop_top);
		assert(y_end == m->crop_top + m->crop_height - 1U);
		assert(x_out == m->width);
		assert(y_out == m->height);
		assert(dig_w == m->width);
		assert(dig_h == m->height);
		assert(pdaf_en == (m->has_pdaf ? 1U : 0U));
		assert(cit <= m->frame_length - IMX766_SHUTTER_MARGIN);
		assert(find_reg8(m->regs, m->num_regs, 0x0112) == 0x0a);
		assert(find_reg8(m->regs, m->num_regs, 0x0113) == 0x0a);
		assert(find_reg8(m->regs, m->num_regs, 0x0114) == 0x03);
		assert(m->line_length > m->width);
		assert(m->frame_length > m->height);
		assert(m->link_freq_idx < ARRAY_SIZE(imx766_link_freq_menu));
		assert(diff >= -30 && diff <= 30);
		if (m->is_quad_bayer) {
			assert(m->pixel_rate == IMX766_PCLK_FULL_HZ);
			assert(!m->has_pdaf && m->pdaf_width_bytes == 0);
		} else {
			assert(m->pixel_rate == IMX766_PCLK_BINNED_HZ);
			assert(m->has_pdaf && m->pdaf_width_bytes > 0 && m->pdaf_height_lines > 0);
		}
	}

	assert(imx766_code_from_flips(false, false) == MEDIA_BUS_FMT_SRGGB10_1X10);
	assert(imx766_code_from_flips(true, false) == MEDIA_BUS_FMT_SGRBG10_1X10);
	assert(imx766_code_from_flips(false, true) == MEDIA_BUS_FMT_SGBRG10_1X10);
	assert(imx766_code_from_flips(true, true) == MEDIA_BUS_FMT_SBGGR10_1X10);

	struct v4l2_subdev_format fmt;
	memset(&fmt, 0, sizeof(fmt));
	fmt.which = V4L2_SUBDEV_FORMAT_ACTIVE;
	fmt.format.width = 2048;
	fmt.format.height = 1152;
	assert(imx766_set_pad_format(&sensor->sd, sensor->sd.active_state, &fmt) == 0);
	assert(sensor->cur_mode == &imx766_modes[2]);

	struct v4l2_subdev_frame_interval fi;
	memset(&fi, 0, sizeof(fi));
	fi.which = V4L2_SUBDEV_FORMAT_ACTIVE;
	fi.interval.numerator = 1;
	fi.interval.denominator = 120;
	assert(imx766_set_frame_interval(&sensor->sd, sensor->sd.active_state, &fi) == 0);
	assert(sensor->cur_mode == &imx766_modes[3]);
	assert(fi.interval.denominator == 120);

	struct v4l2_mbus_frame_desc fd;
	memset(&fd, 0, sizeof(fd));
	assert(imx766_get_frame_desc(&sensor->sd, 0, &fd) == 0);
	assert(fd.num_entries == 2);
	assert(fd.entry[0].bus.csi2.dt == MINDONE_CSI2_DT_RAW10);
	assert(fd.entry[1].bus.csi2.dt == MINDONE_CSI2_DT_PDAF);

	fmt.format.width = 2048;
	fmt.format.height = 1536;
	assert(imx766_set_pad_format(&sensor->sd, sensor->sd.active_state, &fmt) == 0);
	assert(sensor->cur_mode == &imx766_modes[5]);
	assert(sensor->cur_mode->crop_top == 0 && sensor->cur_mode->crop_height == 6144);
	assert(sensor->cur_mode->pdaf_width_bytes == 1280 &&
	       sensor->cur_mode->pdaf_height_lines == 384);

	memset(&fi, 0, sizeof(fi));
	fi.which = V4L2_SUBDEV_FORMAT_ACTIVE;
	fi.interval.numerator = 1;
	fi.interval.denominator = 120;
	assert(imx766_set_frame_interval(&sensor->sd, sensor->sd.active_state, &fi) == 0);
	assert(sensor->cur_mode == &imx766_modes[5]);
	assert(fi.interval.denominator == 60);

	struct v4l2_subdev_selection sel;
	memset(&sel, 0, sizeof(sel));
	sel.which = V4L2_SUBDEV_FORMAT_ACTIVE;
	sel.target = V4L2_SEL_TGT_CROP;
	assert(imx766_get_selection(&sensor->sd, sensor->sd.active_state, &sel) == 0);
	assert(sel.r.top == 0 && sel.r.height == 6144 && sel.r.width == 8192);

	memset(&fd, 0, sizeof(fd));
	assert(imx766_get_frame_desc(&sensor->sd, 0, &fd) == 0);
	assert(fd.num_entries == 2);
	assert(fd.entry[1].bus.csi2.dt == MINDONE_CSI2_DT_PDAF);
	assert(fd.entry[1].length == 1280U * 384U);

	fmt.format.width = 8192;
	fmt.format.height = 6144;
	assert(imx766_set_pad_format(&sensor->sd, sensor->sd.active_state, &fmt) == 0);
	assert(sensor->cur_mode == &imx766_modes[4]);
	assert(sensor->pixel_rate->val64 == (s64)IMX766_PCLK_FULL_HZ);
	assert(sensor->analogue_gain->maximum == IMX766_MAX_GAIN_FULL_64);
	memset(&fd, 0, sizeof(fd));
	assert(imx766_get_frame_desc(&sensor->sd, 0, &fd) == 0);
	assert(fd.num_entries == 1);

	imx766_remove(&client);
	stub_free_devm();
}

static void case_ae_gain_calc(void)
{
	struct i2c_adapter adap;
	struct i2c_client client;
	struct mindone_imx766 *sensor = setup_sensor(&adap, &client);

	assert(imx766_gain_to_reg(32, false) == 0);
	assert(imx766_gain_to_reg(64, false) == 0);
	assert(imx766_gain_to_reg(128, false) == 8192);
	assert(imx766_gain_to_reg(1024, false) == 15360);
	assert(imx766_gain_to_reg(4096, false) == 16128);
	assert(imx766_gain_to_reg(8192, false) == 16128);
	assert(imx766_gain_to_reg(4096, true) == 15360);
	assert((imx766_gain_to_reg(97, false) & 0x0fU) == 0);
	assert((imx766_gain_to_reg(333, false) & 0x0fU) == 0);
	assert((imx766_gain_to_reg(3999, false) & 0x0fU) == 0);

	assert(sensor->ctrl_handler.lock == &sensor->lock);

	sensor->cur_mode = &imx766_modes[0];
	sensor->vblank->val = (s32)(imx766_modes[0].frame_length - imx766_modes[0].height);
	sensor->exposure->val = 101;
	sensor->analogue_gain->val = 128;
	assert(imx766_apply_exposure_gain(sensor) == 0);
	assert((((u16)isim.sensor_regs[0x0202] << 8) | isim.sensor_regs[0x0203]) == 104U);
	assert((((u16)isim.sensor_regs[0x0204] << 8) | isim.sensor_regs[0x0205]) == 8192U);
	assert((((u16)isim.sensor_regs[0x0340] << 8) | isim.sensor_regs[0x0341]) == imx766_modes[0].frame_length);
	assert((isim.sensor_regs[0x3128] & 0x07) == 0);
	assert(isim.sensor_regs[0x0104] == 0x00);

	sensor->exposure->val = 10;
	assert(imx766_apply_exposure_gain(sensor) == 0);
	assert((((u16)isim.sensor_regs[0x0202] << 8) | isim.sensor_regs[0x0203]) == IMX766_MIN_SHUTTER);

	sensor->exposure->val = 70002;
	assert(imx766_apply_exposure_gain(sensor) == 0);
	assert((isim.sensor_regs[0x3128] & 0x07) == 1);
	assert((((u16)isim.sensor_regs[0x0202] << 8) | isim.sensor_regs[0x0203]) == 35004U);
	assert((((u16)isim.sensor_regs[0x0340] << 8) | isim.sensor_regs[0x0341]) >= 35004U + IMX766_SHUTTER_MARGIN);

	sensor->cur_mode = &imx766_modes[4];
	sensor->exposure->val = 102;
	sensor->analogue_gain->val = 4096;
	assert(imx766_apply_exposure_gain(sensor) == 0);
	assert((((u16)isim.sensor_regs[0x0202] << 8) | isim.sensor_regs[0x0203]) == 100U);
	assert((((u16)isim.sensor_regs[0x0204] << 8) | isim.sensor_regs[0x0205]) == 15360U);

	sensor->cur_mode = &imx766_modes[0];
	client.dev.pm_active = 0;
	assert(imx766_s_stream(&sensor->sd, 1) == 0);
	assert(sensor->streaming);
	assert(isim.sensor_regs[IMX766_REG_TEMP_EN] == 0x01);
	assert(isim.sensor_regs[IMX766_REG_MODE_SELECT] == 0x01);
	assert(sensor->hflip->grabbed == 1 && sensor->vflip->grabbed == 1);

	assert(imx766_s_stream(&sensor->sd, 0) == 0);
	assert(!sensor->streaming);
	assert(isim.sensor_regs[IMX766_REG_MODE_SELECT] == 0x00);
	assert(sensor->hflip->grabbed == 0 && sensor->vflip->grabbed == 0);

	sensor->cur_mode = &imx766_modes[0];
	assert(imx766_s_stream(&sensor->sd, 1) == 0);
	sensor->digital_gain->val = 0x0280;
	mutex_lock(&sensor->lock);
	assert(imx766_set_ctrl(sensor->digital_gain) == 0);
	mutex_unlock(&sensor->lock);
	assert((((u16)isim.sensor_regs[0x020e] << 8) | isim.sensor_regs[0x020f]) == 0x0280U);
	int tp_log_before = isim.i2c_log_n;
	sensor->test_pattern->val = 0;
	mutex_lock(&sensor->lock);
	assert(imx766_set_ctrl(sensor->test_pattern) == 0);
	mutex_unlock(&sensor->lock);
	assert(isim.i2c_log_n == tp_log_before);
	assert(imx766_s_stream(&sensor->sd, 0) == 0);

	sensor->cur_mode = &imx766_modes[1];
	isim.i2c_log_n = 0;
	assert(imx766_s_stream(&sensor->sd, 1) == 0);
	assert(isim.i2c_log_n < 35);
	for (size_t k = 0; k < imx766_modes[1].num_regs; k++) {
		u16 a = imx766_modes[1].regs[k].addr;

		if (!imx766_is_dynamic_ae_reg(a))
			assert(isim.sensor_regs[a] == imx766_modes[1].regs[k].val);
	}
	assert(imx766_s_stream(&sensor->sd, 0) == 0);

	client.dev.pm_active = 1;
	client.dev.pm_usage = 1;
	sensor->hw_initialized = false;
	sensor->hw_test_pattern = -1;
	sensor->test_pattern->val = 2;
	mutex_lock(&sensor->lock);
	assert(imx766_set_ctrl(sensor->test_pattern) == 0);
	mutex_unlock(&sensor->lock);
	assert(isim.sensor_regs[IMX766_REG_TEST_PATTERN] == 2);
	assert(sensor->hw_test_pattern == 2);
	mutex_lock(&sensor->lock);
	assert(imx766_prepare_mode_locked(sensor) == 0);
	mutex_unlock(&sensor->lock);
	assert(sensor->hw_test_pattern == 2);
	sensor->test_pattern->val = 0;
	mutex_lock(&sensor->lock);
	assert(imx766_set_ctrl(sensor->test_pattern) == 0);
	mutex_unlock(&sensor->lock);
	assert(isim.sensor_regs[IMX766_REG_TEST_PATTERN] == 0);
	assert(sensor->hw_test_pattern == 0);
	client.dev.pm_usage = 0;
	client.dev.pm_active = 0;

	imx766_remove(&client);
	stub_free_devm();
}

static void case_qsc_and_thermal(void)
{
	struct i2c_adapter adap;
	struct i2c_client client;
	struct mindone_imx766 *sensor;
	char buf[128];

	sensor = setup_sensor(&adap, &client);
	isim.nvmem_has_valid = 1;
	isim.nvmem_has_qsc = 1;
	isim.nvmem_valid_byte = 0x01;
	isim.nvmem_qsc_len = IMX766_QSC_SIZE + 1;
	build_valid_qsc(isim.nvmem_qsc_buf);
	sensor->qsc_attempted = false;
	sensor->qsc_valid = false;
	sensor->qsc_uploaded = false;
	assert(imx766_load_qsc_nvmem(sensor) == 0);
	assert(sensor->qsc_valid);
	assert(imx766_upload_qsc(sensor) == 0);
	assert(sensor->qsc_uploaded);
	assert(isim.sensor_regs[IMX766_REG_QSC_EN] == 0x01);
	assert(isim.sensor_regs[IMX766_REG_QSC_BASE] == isim.nvmem_qsc_buf[0]);
	assert(isim.sensor_regs[IMX766_REG_QSC_BASE + IMX766_QSC_SIZE - 1] == isim.nvmem_qsc_buf[IMX766_QSC_SIZE - 1]);

	isim.nvmem_qsc_buf[IMX766_QSC_SIZE] ^= 0xff;
	sensor->qsc_valid = false;
	sensor->qsc_attempted = false;
	sensor->qsc_uploaded = false;
	sensor->qsc_data = NULL;
	assert(imx766_load_qsc_nvmem(sensor) == -EBADMSG);
	assert(!sensor->qsc_valid);
	assert(imx766_upload_qsc(sensor) == 0);
	assert(isim.sensor_regs[IMX766_REG_QSC_EN] == 0x00);
	assert(isim.sensor_regs[IMX766_REG_QSC_CFG] == 0x4e);

	isim.nvmem_has_valid = 0;
	isim.nvmem_has_qsc = 0;
	isim.eeprom_mem[IMX766_EEPROM_OTP_VALID_OFF] = 0x01;
	isim.eeprom_mem[0x000b] = 0x5a;
	isim.eeprom_mem[8191] = 0xa5;
	build_valid_qsc(&isim.eeprom_mem[IMX766_EEPROM_QSC_OFF]);
	sensor->eeprom_valid = false;
	sensor->eeprom_attempted = false;
	char eebuf[256];
	int pm_before = client.dev.pm_usage;
	assert(eeprom_read(NULL, &client.dev.kobj, &bin_attr_eeprom, eebuf, -1, 16) == 0);
	assert(eeprom_read(NULL, &client.dev.kobj, &bin_attr_eeprom, eebuf, 0, 0) == 0);
	assert(client.dev.pm_usage == pm_before);

	isim.i2c_fail_addr = IMX766_EEPROM_I2C_ADDR;
	isim.i2c_fail_rc = -EIO;
	assert(eeprom_read(NULL, &client.dev.kobj, &bin_attr_eeprom, eebuf, 0, 64) == -EIO);
	assert(!sensor->eeprom_valid && !sensor->eeprom_attempted);
	assert(client.dev.pm_usage == pm_before);
	isim.i2c_fail_addr = 0;
	isim.i2c_fail_rc = 0;

	isim.eeprom_mem[IMX766_EEPROM_OTP_VALID_OFF] = 0x00;
	assert(eeprom_read(NULL, &client.dev.kobj, &bin_attr_eeprom, eebuf, 0, 64) == -ENODATA);
	assert(!sensor->eeprom_valid && sensor->eeprom_attempted);
	assert(client.dev.pm_usage == pm_before);

	isim.eeprom_mem[IMX766_EEPROM_OTP_VALID_OFF] = 0x01;
	sensor->eeprom_valid = false;
	sensor->eeprom_attempted = false;
	assert(eeprom_read(NULL, &client.dev.kobj, &bin_attr_eeprom, eebuf, 0, 64) == 64);
	assert((u8)eebuf[0] == 0x01 && (u8)eebuf[0x000b] == 0x5a);
	assert(sensor->eeprom_valid && client.dev.pm_usage == pm_before);
	int i2c_after_load = isim.i2c_log_n;
	assert(eeprom_read(NULL, &client.dev.kobj, &bin_attr_eeprom, eebuf, 8190, 16) == 2);
	assert((u8)eebuf[1] == 0xa5);
	assert(eeprom_read(NULL, &client.dev.kobj, &bin_attr_eeprom, eebuf, 8192, 16) == 0);
	assert(isim.i2c_log_n == i2c_after_load);
	sensor->qsc_valid = false;
	sensor->qsc_attempted = false;
	sensor->qsc_data = NULL;
	assert(imx766_load_qsc_nvmem(sensor) == 0);
	assert(sensor->qsc_valid);
	assert(isim.i2c_log_n == i2c_after_load);
	assert(sensor->qsc_checksum == isim.eeprom_mem[IMX766_EEPROM_QSC_OFF + IMX766_QSC_SIZE]);

	sensor->eeprom_valid = false;
	sensor->eeprom_attempted = false;
	sensor->qsc_valid = false;
	sensor->qsc_attempted = false;
	sensor->qsc_data = NULL;
	assert(sensor->eeprom_work.scheduled == 1);
	sensor->eeprom_work.scheduled = 0;
	sensor->eeprom_work.func(&sensor->eeprom_work);
	assert(sensor->eeprom_valid && sensor->qsc_valid);
	assert(client.dev.pm_usage == pm_before);

	client.dev.pm_active = 0;
	assert(temp_c_show(&client.dev, NULL, buf) == -EAGAIN);

	client.dev.pm_usage = 1;
	client.dev.pm_active = 1;
	static const struct { u8 raw; const char *expect; } temps[] = {
		{ 0x00, "0\n" },
		{ 0x2a, "42\n" },
		{ 0x60, "96\n" },
		{ 0x61, "97\n" },
		{ 0x7f, "97\n" },
		{ 0x80, "-30\n" },
		{ 0xe2, "-30\n" },
		{ 0xe3, "-29\n" },
		{ 0xff, "-1\n" },
	};
	for (size_t i = 0; i < ARRAY_SIZE(temps); i++) {
		isim.sensor_regs[IMX766_REG_TEMP_VAL] = temps[i].raw;
		assert(temp_c_show(&client.dev, NULL, buf) > 0);
		assert(strcmp(buf, temps[i].expect) == 0);
	}
	assert(client.dev.pm_usage == 1);

	imx766_remove(&client);
	stub_free_devm();
}

static void case_power_symmetry_and_ois(void)
{
	struct i2c_adapter adap;
	struct i2c_client client;
	struct mindone_imx766 *sensor = setup_sensor(&adap, &client);

	assert(isim.ois_client.dev.refcount == 2);
	assert(isim.ois_client.dev.pm_usage == 1);
	assert(sensor->ois_powered);

	isim.pwr_log_n = 0;
	assert(imx766_power_off(&client.dev) == 0);
	assert(!sensor->ois_powered);
	assert(isim.ois_client.dev.pm_usage == 0);
	assert(isim.pwr_log_n >= 8);
	assert(strcmp(isim.pwr_log[0].tag, "ois") == 0 && isim.pwr_log[0].val == 0);
	assert(strcmp(isim.pwr_log[1].tag, "reset") == 0 && isim.pwr_log[1].val == 0);
	assert(isim.mclk.enabled == 0);
	assert(isim.vcama1_reg.enabled == 0);
	assert(isim.vcamaf_reg.enabled == 0);
	assert(isim.vcamio_reg.enabled == 0);
	assert(isim.vcama_gpio.val == 0 && isim.vcamd_gpio.val == 0);

	isim.pwr_log_n = 0;
	stub_usleep_calls = 0;
	stub_usleep_total_us = 0;
	stub_usleep_last_us = 0;
	assert(imx766_power_on(&client.dev) == 0);
	assert(stub_usleep_total_us <= 12000UL);
	assert(stub_usleep_last_us >= 5000UL);
	assert(sensor->ois_powered);
	assert(isim.ois_client.dev.pm_usage == 1);
	assert(strcmp(isim.pwr_log[isim.pwr_log_n - 1].tag, "ois") == 0 &&
	       isim.pwr_log[isim.pwr_log_n - 1].val == 1);
	assert(strcmp(isim.pwr_log[isim.pwr_log_n - 2].tag, "reset") == 0 &&
	       isim.pwr_log[isim.pwr_log_n - 2].val == 1);
	assert(imx766_power_off(&client.dev) == 0);

	isim.mclk.fail_rc = -EIO;
	assert(imx766_power_on(&client.dev) == -EIO);
	assert(!sensor->ois_powered);
	assert(isim.vcama1_reg.enabled == 0 && isim.vcamaf_reg.enabled == 0 && isim.vcamio_reg.enabled == 0);
	assert(isim.vcama_gpio.val == 0 && isim.vcamd_gpio.val == 0);
	isim.mclk.fail_rc = 0;

	isim.vcamio_reg.fail_rc = -EIO;
	assert(imx766_power_on(&client.dev) == -EIO);
	assert(isim.vcama1_reg.enabled == 0 && isim.vcamaf_reg.enabled == 0 && isim.vcamd_gpio.val == 0);
	isim.vcamio_reg.fail_rc = 0;

	isim.ois_client.dev.pm_enabled = 0;
	assert(imx766_power_on(&client.dev) == 0);
	assert(!sensor->ois_powered);
	assert(isim.ois_client.dev.pm_usage == 0);
	assert(imx766_power_off(&client.dev) == 0);

	client.dev.pm_active = 0;
	imx766_remove(&client);
	assert(isim.ois_client.dev.refcount == 1);
	stub_free_devm();

	sensor = setup_sensor(&adap, &client);
	assert(stub_slow_target_calls == 1);
	assert(stub_slow_target_addr == client.addr);
	assert(stub_slow_target_hz == 1000000);
	assert(!sensor->eeprom_attempted);
	assert(!sensor->qsc_attempted);
	isim.i2c_log_n = 0;
	isim.i2c_batch_transfers = 0;
	isim.i2c_max_batch = 0;
	assert(imx766_s_stream(&sensor->sd, 1) == 0);
	assert(isim.i2c_batch_transfers > 0);
	assert(isim.i2c_max_batch <= IMX766_I2C_BATCH_MAX);
	assert(sensor->cold_boot_count == 1 && sensor->warm_reopen_count == 0);
	assert(sensor->hw_initialized);
	assert(imx766_suspend(&client.dev) == -EBUSY);
	assert(sensor->prewarm_work.disabled == 0);
	assert(sensor->ae_work.disabled == 0);
	size_t cold_writes = isim.i2c_log_n;
	assert(cold_writes > 50);
	assert(imx766_s_stream(&sensor->sd, 0) == 0);
	assert(client.dev.pm_autosuspend_ms == 1500);

	isim.i2c_log_n = 0;
	assert(imx766_s_stream(&sensor->sd, 1) == 0);
	assert(sensor->cold_boot_count == 1 && sensor->warm_reopen_count == 1);
	assert(isim.i2c_log_n < cold_writes / 2);
	char wbuf[128] = {};
	assert(warm_stats_show(&client.dev, NULL, wbuf) > 0);
	assert(strstr(wbuf, "cold=1 warm=1 hw_init=1") != NULL);
	assert(imx766_s_stream(&sensor->sd, 0) == 0);
	client.dev.pm_active = 1;
	assert(imx766_suspend(&client.dev) == 0);
	assert(!sensor->hw_initialized && !sensor->ois_powered);
	assert(isim.ois_client.dev.pm_usage == 0 && isim.vcama1_reg.enabled == 0);
	assert(sensor->prewarm_work.disabled == 1);
	assert(imx766_resume(&client.dev) == 0);
	assert(sensor->prewarm_work.disabled == 0);

	assert(imx766_s_stream(&sensor->sd, 1) == 0);
	assert(sensor->cold_boot_count == 2 && sensor->warm_reopen_count == 1);
	assert(imx766_s_stream(&sensor->sd, 0) == 0);
	assert(sensor->hw_initialized);

	isim.sensor_regs[IMX766_REG_TEMP_EN] = 0x00;
	assert(imx766_s_stream(&sensor->sd, 1) == 0);
	assert(sensor->cold_boot_count == 3 && sensor->warm_reopen_count == 1);
	assert(imx766_s_stream(&sensor->sd, 0) == 0);

	client.dev.pm_active = 1;
	assert(imx766_suspend(&client.dev) == 0);
	assert(!sensor->hw_initialized);
	assert(sensor->prewarm_work.disabled == 1);
	assert(sensor->sd.internal_ops && sensor->sd.internal_ops->open);
	assert(sensor->sd.internal_ops->open(&sensor->sd, NULL) == 0);
	assert(sensor->prewarm_work.scheduled == 0);
	assert(imx766_resume(&client.dev) == 0);
	assert(sensor->prewarm_work.disabled == 0);
	assert(sensor->sd.internal_ops->open(&sensor->sd, NULL) == 0);
	assert(sensor->prewarm_work.scheduled == 1);
	sensor->prewarm_work.scheduled = 0;
	sensor->prewarm_work.func(&sensor->prewarm_work);
	assert(sensor->hw_initialized);
	assert(sensor->hw_mode == &imx766_modes[0]);
	assert(sensor->hw_qsc_en == 0);
	assert(sensor->hw_orientation == 0);
	assert(!sensor->eeprom_attempted && !sensor->qsc_attempted);
	assert(sensor->cold_boot_count == 4);
	assert(client.dev.pm_usage == 0);
	assert(client.dev.pm_autosuspend_ms == 1500);

	isim.i2c_log_n = 0;
	assert(imx766_s_stream(&sensor->sd, 1) == 0);
	assert(sensor->cold_boot_count == 4 && sensor->warm_reopen_count == 2);
	assert(isim.i2c_log_n < 20);
	assert(imx766_s_stream(&sensor->sd, 0) == 0);

	client.dev.pm_active = 1;
	assert(imx766_suspend(&client.dev) == 0);
	assert(imx766_resume(&client.dev) == 0);
	isim.i2c_fail_addr = client.addr;
	isim.i2c_fail_rc = -EIO;
	assert(sensor->sd.internal_ops->open(&sensor->sd, NULL) == 0);
	assert(sensor->prewarm_work.scheduled == 1);
	sensor->prewarm_work.scheduled = 0;
	sensor->prewarm_work.func(&sensor->prewarm_work);
	isim.i2c_fail_addr = 0;
	isim.i2c_fail_rc = 0;
	assert(!sensor->hw_initialized && sensor->hw_mode == NULL);
	assert(client.dev.pm_usage == 0 && client.dev.pm_autosuspend_ms == 0);
	assert(sensor->cold_boot_count == 4);

	client.dev.pm_active = 1;
	assert(imx766_suspend(&client.dev) == 0);
	assert(imx766_resume(&client.dev) == 0);
	assert(sensor->sd.internal_ops->open(&sensor->sd, NULL) == 0);
	assert(sensor->prewarm_work.scheduled == 1);
	assert(imx766_suspend(&client.dev) == 0);
	assert(sensor->prewarm_work.scheduled == 0);
	assert(sensor->prewarm_work.disabled == 1);
	assert(imx766_resume(&client.dev) == 0);
	assert(sensor->prewarm_work.disabled == 0);

	client.dev.pm_active = 0;
	imx766_remove(&client);
	assert(sensor->removing);
	assert(sensor->prewarm_work.disabled == 1);
	assert(sensor->prewarm_work.scheduled == 0);
	assert(sensor->ae_work.disabled == 1);
	assert(sensor->ae_work.scheduled == 0);
	assert(sensor->sd.internal_ops->open(&sensor->sd, NULL) == 0);
	assert(sensor->prewarm_work.scheduled == 0);
	assert(!schedule_work(&sensor->prewarm_work));
	assert(sensor->prewarm_work.scheduled == 0);
	assert(stub_slow_target_hz == 0);
	stub_free_devm();
}

static void case_sof_ae_sync(void)
{
	struct i2c_adapter adap;
	struct i2c_client client;
	struct mindone_imx766 *sensor = setup_sensor(&adap, &client);
	struct mindone_frame_sync sync;
	int log_before;

	assert(imx766_command(&sensor->sd, 0xdeadbeefU, NULL) == -ENOTTY);
	sensor->cur_mode = &imx766_modes[0];
	client.dev.pm_active = 0;
	assert(imx766_s_stream(&sensor->sd, 1) == 0);
	assert(sensor->streaming && sensor->sof_streaming);
	assert(sensor->sof_fll == imx766_modes[0].frame_length);

	stub_boot_ns = 100000000000ULL;
	memset(&sync, 0, sizeof(sync));
	sync.sof_boottime_ns = stub_boot_ns;
	sync.sequence = 1;
	assert(imx766_command(&sensor->sd, MINDONE_V4L2_CMD_SOF, &sync) == 0);
	assert(sensor->last_sof_ns == 100000000000ULL);
	assert(sensor->ae_work.scheduled == 0);

	stub_boot_ns = 100005000000ULL;
	log_before = isim.i2c_log_n;
	sensor->vblank->val = (s32)(imx766_modes[0].frame_length - imx766_modes[0].height);
	sensor->exposure->val = 800;
	sensor->analogue_gain->val = 128;
	mutex_lock(&sensor->lock);
	assert(imx766_set_ctrl(sensor->vblank) == 0);
	mutex_unlock(&sensor->lock);
	assert(!sensor->ae_pending && sensor->ae_work.scheduled == 0);
	assert(isim.i2c_log_n > log_before);
	assert((((u16)isim.sensor_regs[0x0202] << 8) | isim.sensor_regs[0x0203]) == 800U);
	assert((((u16)isim.sensor_regs[0x0204] << 8) | isim.sensor_regs[0x0205]) == 8192U);

	stub_boot_ns = 100034860000ULL;
	log_before = isim.i2c_log_n;
	sensor->exposure->val = 900;
	mutex_lock(&sensor->lock);
	assert(imx766_set_ctrl(sensor->vblank) == 0);
	mutex_unlock(&sensor->lock);
	assert(!sensor->ae_pending && isim.i2c_log_n > log_before);
	assert((((u16)isim.sensor_regs[0x0202] << 8) | isim.sensor_regs[0x0203]) == 900U);

	stub_boot_ns = 100035200000ULL;
	log_before = isim.i2c_log_n;
	sensor->exposure->val = 1200;
	sensor->analogue_gain->val = 256;
	mutex_lock(&sensor->lock);
	assert(imx766_set_ctrl(sensor->vblank) == 0);
	mutex_unlock(&sensor->lock);
	assert(sensor->ae_pending && sensor->ae_work.scheduled == 0);
	assert(isim.i2c_log_n == log_before);
	assert((((u16)isim.sensor_regs[0x0202] << 8) | isim.sensor_regs[0x0203]) == 900U);

	sensor->exposure->val = 1400;
	sensor->analogue_gain->val = 512;
	mutex_lock(&sensor->lock);
	assert(imx766_set_ctrl(sensor->vblank) == 0);
	mutex_unlock(&sensor->lock);
	assert(sensor->ae_pending && sensor->pending_exposure == 1400U && sensor->pending_gain == 512U);
	assert(isim.i2c_log_n == log_before);

	stub_boot_ns = 100035907736ULL;
	sync.sof_boottime_ns = stub_boot_ns;
	sync.sequence = 2;
	assert(imx766_command(&sensor->sd, MINDONE_V4L2_CMD_SOF, &sync) == 0);
	assert(sensor->ae_work.scheduled == 1);
	sensor->ae_work.scheduled = 0;
	sensor->ae_work.func(&sensor->ae_work);
	assert(!sensor->ae_pending);
	assert((((u16)isim.sensor_regs[0x0202] << 8) | isim.sensor_regs[0x0203]) == 1400U);
	assert((((u16)isim.sensor_regs[0x0204] << 8) | isim.sensor_regs[0x0205]) == imx766_gain_to_reg(512, false));

	stub_boot_ns = 100040000000ULL;
	sensor->vblank->val = (s32)(4408U - imx766_modes[0].height);
	sensor->exposure->val = 2000;
	sensor->analogue_gain->val = 256;
	mutex_lock(&sensor->lock);
	assert(imx766_set_ctrl(sensor->vblank) == 0);
	mutex_unlock(&sensor->lock);
	assert(!sensor->ae_pending);
	assert(sensor->next_sof_fll == 4408U);
	assert(sensor->sof_fll == imx766_modes[0].frame_length);

	stub_boot_ns = 100071815472ULL;
	sync.sof_boottime_ns = stub_boot_ns;
	sync.sequence = 3;
	assert(imx766_command(&sensor->sd, MINDONE_V4L2_CMD_SOF, &sync) == 0);
	assert(sensor->sof_fll == 4408U);

	stub_boot_ns = 100107000000ULL;
	log_before = isim.i2c_log_n;
	sensor->exposure->val = 2100;
	mutex_lock(&sensor->lock);
	assert(imx766_set_ctrl(sensor->vblank) == 0);
	mutex_unlock(&sensor->lock);
	assert(!sensor->ae_pending && isim.i2c_log_n > log_before);

	stub_boot_ns = 100121400000ULL;
	log_before = isim.i2c_log_n;
	sensor->exposure->val = 2200;
	mutex_lock(&sensor->lock);
	assert(imx766_set_ctrl(sensor->vblank) == 0);
	mutex_unlock(&sensor->lock);
	assert(sensor->ae_pending && isim.i2c_log_n == log_before);

	stub_boot_ns = 100250000000ULL;
	log_before = isim.i2c_log_n;
	sensor->exposure->val = 2300;
	mutex_lock(&sensor->lock);
	assert(imx766_set_ctrl(sensor->vblank) == 0);
	mutex_unlock(&sensor->lock);
	assert(!sensor->ae_pending && isim.i2c_log_n > log_before);
	assert((((u16)isim.sensor_regs[0x0202] << 8) | isim.sensor_regs[0x0203]) == 2300U);

	stub_boot_ns = 100250000000ULL;
	sync.sof_boottime_ns = stub_boot_ns;
	sync.sequence = 4;
	assert(imx766_command(&sensor->sd, MINDONE_V4L2_CMD_SOF, &sync) == 0);
	stub_boot_ns = 100255000000ULL;
	sensor->vblank->val = (s32)(imx766_modes[0].frame_length - imx766_modes[0].height);
	sensor->exposure->val = 80000;
	sensor->analogue_gain->val = 256;
	mutex_lock(&sensor->lock);
	assert(imx766_set_ctrl(sensor->vblank) == 0);
	mutex_unlock(&sensor->lock);
	assert(!sensor->ae_pending);
	assert(sensor->next_sof_lshift == 1);
	assert(sensor->next_sof_fll == 40048U);

	stub_boot_ns = 100300000000ULL;
	sync.sof_boottime_ns = stub_boot_ns;
	sync.sequence = 5;
	assert(imx766_command(&sensor->sd, MINDONE_V4L2_CMD_SOF, &sync) == 0);
	assert(sensor->sof_lshift == 1 && sensor->sof_fll == 40048U);

	stub_boot_ns = 100300000000ULL + 454000000ULL;
	log_before = isim.i2c_log_n;
	sensor->exposure->val = 80100;
	mutex_lock(&sensor->lock);
	assert(imx766_set_ctrl(sensor->vblank) == 0);
	mutex_unlock(&sensor->lock);
	assert(!sensor->ae_pending && isim.i2c_log_n > log_before);

	stub_boot_ns = 100300000000ULL + 907000000ULL;
	log_before = isim.i2c_log_n;
	sensor->exposure->val = 80200;
	sensor->analogue_gain->val = 512;
	mutex_lock(&sensor->lock);
	assert(imx766_set_ctrl(sensor->vblank) == 0);
	mutex_unlock(&sensor->lock);
	assert(sensor->ae_pending && isim.i2c_log_n == log_before);

	stub_boot_ns = 100300000000ULL + 909000000ULL;
	sync.sof_boottime_ns = stub_boot_ns;
	sync.sequence = 6;
	assert(imx766_command(&sensor->sd, MINDONE_V4L2_CMD_SOF, &sync) == 0);
	assert(sensor->ae_work.scheduled == 1);
	sensor->ae_work.scheduled = 0;
	sensor->ae_work.func(&sensor->ae_work);
	assert(!sensor->ae_pending);
	assert((((u16)isim.sensor_regs[0x0202] << 8) | isim.sensor_regs[0x0203]) == 40100U);

	stub_boot_ns = 100300000000ULL + 909000000ULL + 908500000ULL;
	sensor->exposure->val = 2400;
	mutex_lock(&sensor->lock);
	assert(imx766_set_ctrl(sensor->vblank) == 0);
	mutex_unlock(&sensor->lock);
	assert(sensor->ae_pending);
	assert(imx766_s_stream(&sensor->sd, 0) == 0);
	assert(!sensor->streaming && !sensor->sof_streaming && !sensor->ae_pending);
	assert(sensor->ae_work.cancelled > 0);
	log_before = isim.i2c_log_n;
	sensor->ae_work.func(&sensor->ae_work);
	assert(isim.i2c_log_n == log_before);

	client.dev.pm_active = 1;
	assert(imx766_suspend(&client.dev) == 0);
	assert(sensor->ae_work.disabled == 1 && sensor->prewarm_work.disabled == 1 &&
	       sensor->eeprom_work.disabled == 1);
	assert(imx766_resume(&client.dev) == 0);
	assert(sensor->ae_work.disabled == 0 && sensor->prewarm_work.disabled == 0 &&
	       sensor->eeprom_work.disabled == 0);

	client.dev.pm_active = 0;
	imx766_remove(&client);
	stub_free_devm();
}

int main(int argc, char **argv)
{
	assert(argc == 2);
	if (!strcmp(argv[1], "modes-and-regs"))
		case_modes_and_regs();
	else if (!strcmp(argv[1], "ae-gain-calc"))
		case_ae_gain_calc();
	else if (!strcmp(argv[1], "qsc-and-thermal"))
		case_qsc_and_thermal();
	else if (!strcmp(argv[1], "power-symmetry-and-ois"))
		case_power_symmetry_and_ois();
	else if (!strcmp(argv[1], "sof-ae-sync"))
		case_sof_ae_sync();
	else
		return 2;
	printf("PASS imx766:%s\n", argv[1]);
	return 0;
}
