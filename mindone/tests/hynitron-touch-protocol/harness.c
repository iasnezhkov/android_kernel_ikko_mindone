// SPDX-License-Identifier: GPL-2.0
// SPDX-FileCopyrightText: 2026 The LineageOS Project
#include <assert.h>
#include <ctype.h>
#include <errno.h>
#include <limits.h>
#include <stddef.h>
#include <stdint.h>
#include <stdlib.h>
#include <string.h>
#include <sys/types.h>

#define ENABLE 1
#define DISABLE 0
#define HYN_ENTER() ((void)0)
#define HYN_INFO(...) ((void)0)

struct device {
    int dummy;
};
struct device_attribute {
    int dummy;
};
struct mutex {
    int locked;
};

static void mutex_lock(struct mutex *m)
{
    assert(m->locked == 0);
    m->locked = 1;
}

static void mutex_unlock(struct mutex *m)
{
    assert(m->locked == 1);
    m->locked = 0;
}

static int kstrtouint(const char *s, unsigned int base, unsigned int *res)
{
    char *end = NULL;
    unsigned long v;

    if (!s || !*s || !isdigit((unsigned char)*s))
        return -EINVAL;
    errno = 0;
    v = strtoul(s, &end, (int)base);
    if (errno || end == s || v > UINT_MAX)
        return -EINVAL;
    if (*end == '\n')
        end++;
    if (*end != '\0')
        return -EINVAL;
    *res = (unsigned int)v;
    return 0;
}

struct hyn_ts_data {
    struct mutex mutex_fs;
    int gesture_is_enable;
};

static struct hyn_ts_data g_ts;
static struct hyn_ts_data *gesture_data = &g_ts;

#include "hyn_gesture_store_extract.inc"

int main(void)
{
    struct device dev = {0};
    struct device_attribute attr = {0};
    const char bin_on[2] = { 1, 0 };
    const char bin_off[2] = { 0, 0 };
    const char bad_bin[3] = { 1, 1, 0 };

    g_ts.gesture_is_enable = DISABLE;
    assert(hyn_gesture_store(&dev, &attr, "1\n", 2) == 2);
    assert(g_ts.gesture_is_enable == ENABLE);
    assert(g_ts.mutex_fs.locked == 0);

    assert(hyn_gesture_store(&dev, &attr, "0\n", 2) == 2);
    assert(g_ts.gesture_is_enable == DISABLE);

    assert(hyn_gesture_store(&dev, &attr, "01\n", 3) == 3);
    assert(g_ts.gesture_is_enable == ENABLE);

    assert(hyn_gesture_store(&dev, &attr, "00\n", 3) == 3);
    assert(g_ts.gesture_is_enable == DISABLE);

    assert(hyn_gesture_store(&dev, &attr, bin_on, 1) == 1);
    assert(g_ts.gesture_is_enable == ENABLE);
    assert(hyn_gesture_store(&dev, &attr, bin_off, 1) == 1);
    assert(g_ts.gesture_is_enable == DISABLE);

    assert(hyn_gesture_store(&dev, &attr, "", 0) == -EINVAL);
    assert(hyn_gesture_store(&dev, &attr, "2\n", 2) == -EINVAL);
    assert(hyn_gesture_store(&dev, &attr, "-1\n", 3) == -EINVAL);
    assert(hyn_gesture_store(&dev, &attr, "abc\n", 4) == -EINVAL);
    assert(hyn_gesture_store(&dev, &attr, bad_bin, 2) == -EINVAL);
    assert(g_ts.gesture_is_enable == DISABLE);
    assert(g_ts.mutex_fs.locked == 0);
    return 0;
}
