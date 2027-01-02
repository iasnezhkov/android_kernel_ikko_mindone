// SPDX-License-Identifier: GPL-2.0
/* Copyright (C) 2026 The LineageOS Project */
#include "cam_stubs.h"
#include "mindone_cam_v4l2.h"

struct vcm_write_ev {
	u8 reg;
	u8 d0;
	u8 d1;
	int len;
};

static struct {
	u8 regs[16];
	struct vcm_write_ev writes[128];
	int write_n;
	int fail_writes;
	struct regulator vcamio;
	struct regulator vdd;
	int sysfs_created;
} vsim;

static void vsim_reset(void)
{
	memset(&vsim, 0, sizeof(vsim));
	stub_mono_ns = 1000000000ULL;
	stub_boot_ns = 90000000000ULL;
	stub_msleep_calls = 0;
	stub_msleep_last_ms = 0;
	stub_msleep_total_ms = 0;
	vsim.vcamio.name = "vcamio";
	vsim.vdd.name = "vdd";
}

static int i2c_master_send(const struct i2c_client *client, const u8 *buf, int count)
{
	(void)client;
	if (vsim.fail_writes)
		return vsim.fail_writes;
	assert(count == 2 || count == 3);
	if (count == 2) {
		vsim.regs[buf[0] & 0x0f] = buf[1];
		if (vsim.write_n < 128)
			vsim.writes[vsim.write_n++] = (struct vcm_write_ev){ buf[0], buf[1], 0, 2 };
	} else {
		vsim.regs[buf[0] & 0x0f] = buf[1];
		vsim.regs[(buf[0] + 1) & 0x0f] = buf[2];
		if (vsim.write_n < 128)
			vsim.writes[vsim.write_n++] = (struct vcm_write_ev){ buf[0], buf[1], buf[2], 3 };
	}
	return count;
}

static int i2c_transfer(struct i2c_adapter *adap, struct i2c_msg *msgs, int num)
{
	(void)adap;
	assert(num == 2 && msgs[0].len == 1 && (msgs[1].flags & I2C_M_RD) && msgs[1].len == 1);
	msgs[1].buf[0] = vsim.regs[msgs[0].buf[0] & 0x0f];
	return 2;
}

static struct regulator *devm_regulator_get_optional(struct device *dev, const char *id)
{
	(void)dev;
	if (!strcmp(id, "vcamio"))
		return &vsim.vcamio;
	if (!strcmp(id, "vdd"))
		return &vsim.vdd;
	return ERR_PTR(-ENODEV);
}

static int regulator_enable(struct regulator *r)
{
	if (r->fail_rc)
		return r->fail_rc;
	r->enabled++;
	return 0;
}

static int regulator_disable(struct regulator *r)
{
	r->enabled--;
	return 0;
}

static int device_create_file(struct device *dev, const struct device_attribute *attr)
{
	(void)dev; (void)attr;
	vsim.sysfs_created = 1;
	return 0;
}

static void device_remove_file(struct device *dev, const struct device_attribute *attr)
{
	(void)dev; (void)attr;
	vsim.sysfs_created = 0;
}

PRODUCTION_UNIT

static struct dw9800w_vcm *setup_vcm(struct i2c_adapter *adap, struct i2c_client *client)
{
	vsim_reset();
	memset(adap, 0, sizeof(*adap));
	memset(client, 0, sizeof(*client));
	adap->nr = 4;
	client->adapter = adap;
	client->addr = 0x0c;
	assert(dw9800w_probe(client) == 0);
	return to_dw9800w(i2c_get_clientdata(client));
}

static void case_sac3_init_and_clamp(void)
{
	struct i2c_adapter adap;
	struct i2c_client client;
	struct dw9800w_vcm *vcm = setup_vcm(&adap, &client);

	vsim.regs[DW9800W_REG_VCM_MSB] = 0xfe;
	vsim.regs[DW9800W_REG_VCM_LSB] = 0x34;
	assert(dw9800w_hw_init(vcm) == 0);
	assert(vcm->initialized);
	assert(vsim.write_n == 5);
	assert(vsim.writes[0].reg == 0x02 && vsim.writes[0].d0 == 0x01);
	assert(vsim.writes[1].reg == 0x02 && vsim.writes[1].d0 == 0x00);
	assert(vsim.writes[2].reg == 0x02 && vsim.writes[2].d0 == 0x02);
	assert(vsim.writes[3].reg == 0x06 && vsim.writes[3].d0 == 0x40);
	assert(vsim.writes[4].reg == 0x07 && vsim.writes[4].d0 == 0x60);
	assert(vcm->current_pos == 0x234);

	client.dev.pm_usage = 1;
	client.dev.pm_active = 1;
	vcm->focus->val = -50;
	assert(dw9800w_set_ctrl(vcm->focus) == 0);
	assert(vcm->current_pos == 0);

	vcm->focus->val = 2048;
	assert(dw9800w_set_ctrl(vcm->focus) == 0);
	assert(vcm->current_pos == 1023);
	assert(vsim.writes[vsim.write_n - 1].len == 3);
	assert(vsim.writes[vsim.write_n - 1].reg == DW9800W_REG_VCM_MSB);
	assert(vsim.writes[vsim.write_n - 1].d0 == 0x03 && vsim.writes[vsim.write_n - 1].d1 == 0xff);

	struct mindone_vcm_state st;
	stub_boot_ns += 10000000ULL;
	assert(dw9800w_command(&vcm->sd, MINDONE_V4L2_CMD_GET_VCM_POS, &st) == 0);
	assert(st.position == 1023 && st.settled == 0);
	assert(st.last_move_boottime_ns >= 90000000000ULL);
	stub_boot_ns += 4000000ULL;
	assert(dw9800w_command(&vcm->sd, MINDONE_V4L2_CMD_GET_VCM_POS, &st) == 0);
	assert(st.settled == 1);

	int writes_before = vsim.write_n;
	vcm->focus->val = 1023;
	assert(dw9800w_set_ctrl(vcm->focus) == 0);
	assert(vsim.write_n == writes_before);
	assert(dw9800w_command(&vcm->sd, MINDONE_V4L2_CMD_GET_VCM_POS, &st) == 0);
	assert(st.settled == 1);

	vcm->focus->val = 1000;
	assert(dw9800w_set_ctrl(vcm->focus) == 0);
	assert(vsim.write_n == writes_before + 1);
	stub_boot_ns += 6000000ULL;
	assert(dw9800w_command(&vcm->sd, MINDONE_V4L2_CMD_GET_VCM_POS, &st) == 0);
	assert(st.position == 1000 && st.settled == 1);

	dw9800w_remove(&client);
	stub_free_devm();
}

static void case_soft_landing(void)
{
	struct i2c_adapter adap;
	struct i2c_client client;
	struct dw9800w_vcm *vcm = setup_vcm(&adap, &client);
	u16 prev = 1023;
	int steps = 0;

	vcm->initialized = true;
	vcm->current_pos = 1023;
	vsim.write_n = 0;
	stub_msleep_calls = 0;
	assert(dw9800w_soft_land(vcm, false));

	assert(!vcm->initialized);
	assert(vcm->current_pos == 0);
	assert(vsim.write_n == 9);
	for (int i = 0; i < 8; i++) {
		u16 p;

		assert(vsim.writes[i].len == 3 && vsim.writes[i].reg == DW9800W_REG_VCM_MSB);
		p = (u16)(((u16)vsim.writes[i].d0 << 8) | vsim.writes[i].d1);
		assert(p < prev);
		assert((prev - p) <= 128);
		prev = p;
		steps++;
	}
	assert(steps == 8 && prev == 0);
	assert(stub_msleep_calls == 8 && stub_msleep_last_ms == 5);
	assert(vsim.writes[8].len == 2 && vsim.writes[8].reg == DW9800W_REG_CONTROL && vsim.writes[8].d0 == 0x01);

	vcm->initialized = true;
	vcm->power_on = true;
	vcm->current_pos = 500;
	vcm->target_pos = 420;
	vcm->open_count = 1;
	vsim.vcamio.enabled = 1;
	vsim.vdd.enabled = 1;
	vsim.write_n = 0;
	stub_msleep_calls = 0;
	assert(dw9800w_runtime_suspend(&client.dev) == -EBUSY);
	assert(stub_msleep_calls == 0);
	assert(vcm->initialized && vcm->power_on);
	assert(vcm->current_pos == 420);
	assert(vsim.vcamio.enabled == 1 && vsim.vdd.enabled == 1);
	assert(vsim.write_n == 1 && vsim.writes[0].reg == DW9800W_REG_VCM_MSB);

	client.dev.pm_active = 1;
	vsim.write_n = 0;
	stub_msleep_calls = 0;
	assert(dw9800w_suspend(&client.dev) == 0);
	assert(!vcm->initialized && !vcm->power_on);
	assert(vcm->current_pos == 0);
	assert(stub_msleep_calls == 4);
	assert(vsim.vcamio.enabled == 0 && vsim.vdd.enabled == 0);
	assert(vsim.writes[vsim.write_n - 1].reg == DW9800W_REG_CONTROL &&
	       vsim.writes[vsim.write_n - 1].d0 == 0x01);

	vsim.fail_writes = -ENXIO;
	assert(dw9800w_resume(&client.dev) == -ENXIO);
	assert(!vcm->initialized && !vcm->power_on);
	assert(vsim.vcamio.enabled == 0 && vsim.vdd.enabled == 0);
	assert(client.dev.pm_active == 0 && client.dev.pm_enabled == 1);
	vsim.fail_writes = 0;
	assert(dw9800w_suspend(&client.dev) == 0);
	assert(vsim.vcamio.enabled == 0 && vsim.vdd.enabled == 0);

	client.dev.pm_active = 1;
	assert(dw9800w_resume(&client.dev) == 0);
	assert(vcm->initialized && vcm->power_on);
	assert(vcm->current_pos == 420);
	assert(vsim.vcamio.enabled == 1 && vsim.vdd.enabled == 1);
	vcm->open_count = 0;
	assert(dw9800w_suspend(&client.dev) == 0);
	assert(vsim.vcamio.enabled == 0 && vsim.vdd.enabled == 0);
	client.dev.pm_active = 0;

	dw9800w_remove(&client);
	stub_free_devm();
}

static void case_pm_runtime_safety(void)
{
	struct i2c_adapter adap;
	struct i2c_client client;
	struct dw9800w_vcm *vcm = setup_vcm(&adap, &client);

	assert(client.dev.pm_enabled == 1 && client.dev.pm_active == 0);
	vcm->focus->val = 420;
	assert(dw9800w_set_ctrl(vcm->focus) == 0);
	assert(vsim.write_n == 0);
	assert(vcm->target_pos == 420);

	assert(dw9800w_runtime_resume(&client.dev) == 0);
	assert(vsim.vcamio.enabled == 1 && vsim.vdd.enabled == 1);
	assert(vcm->initialized);
	assert(vcm->current_pos == 420);

	assert(dw9800w_runtime_suspend(&client.dev) == 0);
	assert(vsim.vcamio.enabled == 0 && vsim.vdd.enabled == 0);
	assert(!vcm->initialized);
	assert(vcm->current_pos == 0);

	vsim.fail_writes = -ENXIO;
	assert(dw9800w_runtime_resume(&client.dev) == -ENXIO);
	assert(vsim.vcamio.enabled == 0 && vsim.vdd.enabled == 0);
	vsim.fail_writes = 0;

	dw9800w_remove(&client);
	assert(vsim.sysfs_created == 0);
	stub_free_devm();
}

int main(int argc, char **argv)
{
	assert(argc == 2);
	if (!strcmp(argv[1], "sac3-init-and-clamp"))
		case_sac3_init_and_clamp();
	else if (!strcmp(argv[1], "soft-landing"))
		case_soft_landing();
	else if (!strcmp(argv[1], "pm-runtime-safety"))
		case_pm_runtime_safety();
	else
		return 2;
	printf("PASS dw9800w:%s\n", argv[1]);
	return 0;
}
