// SPDX-License-Identifier: GPL-2.0
/*
 * Copyright (c) 2021 MediaTek Inc.
 */

#include <drm/drm_framebuffer.h>

#include <drm/drm_atomic.h>
#include <drm/drm_atomic_helper.h>
#include <drm/drm_blend.h>
#include <drm/drm_color_mgmt.h>
#include <drm/drm_gem_atomic_helper.h>
#include <drm/drm_plane_helper.h>
#include <drm/drm_fourcc.h>
#include <linux/mailbox_controller.h>

#include "mtk_drm_crtc.h"
#include "mtk_drm_ddp_comp.h"
#include "mtk_drm_drv.h"
#include <drivers/gpu/drm/mediatek/mediatek_v2/mtk_drm_fb.h>
#include <drivers/gpu/drm/mediatek/mediatek_v2/mtk_drm_gem.h>
#include <drivers/gpu/drm/mediatek/mediatek_v2/mtk_drm_graphics_base.h>
#include "mtk_drm_plane.h"

#include "slbc_ops.h"
#include "../mml/mtk-mml.h"

#define MTK_DRM_PLANE_SCALING_MIN 16
#define MTK_DRM_PLANE_SCALING_MAX (1 << 16)
#define MTK_DRM_STD_KMS_RSZ_MIN_SCALE ((1 << 16) / 4)
#define MTK_DRM_STD_KMS_BLEND_MODES (BIT(DRM_MODE_BLEND_PIXEL_NONE) | \
				     BIT(DRM_MODE_BLEND_PREMULTI) | \
				     BIT(DRM_MODE_BLEND_COVERAGE))
#define MTK_DRM_STD_KMS_ROTATIONS (DRM_MODE_ROTATE_0 | \
				   DRM_MODE_ROTATE_180 | \
				   DRM_MODE_REFLECT_X | \
				   DRM_MODE_REFLECT_Y)
#define MTK_AFBC_32X8_MOD \
	DRM_FORMAT_MOD_ARM_AFBC(AFBC_FORMAT_MOD_BLOCK_SIZE_32x8 | \
				AFBC_FORMAT_MOD_YTR | \
				AFBC_FORMAT_MOD_SPLIT | \
				AFBC_FORMAT_MOD_SPARSE)

static const uint64_t mtk_plane_modifiers_afbc[] = {
	MTK_AFBC_32X8_MOD,
	DRM_FORMAT_MOD_LINEAR,
	DRM_FORMAT_MOD_INVALID,
};

static bool mtk_plane_modifier_is_afbc(uint64_t modifier)
{
	if (modifier == DRM_FORMAT_MOD_LINEAR ||
	    modifier == DRM_FORMAT_MOD_INVALID)
		return false;

	return fourcc_mod_is_vendor(modifier, ARM) &&
	       ((modifier >> 52) & 0xfULL) == DRM_FORMAT_MOD_ARM_TYPE_AFBC;
}

static uint32_t mtk_plane_opaque_format(uint32_t format);

static bool mtk_plane_is_yuv(uint32_t format)
{
	switch (format) {
	case DRM_FORMAT_YUYV:
	case DRM_FORMAT_UYVY:
	case DRM_FORMAT_YVYU:
	case DRM_FORMAT_VYUY:
		return true;
	default:
		return false;
	}
}

static bool mtk_plane_afbc_format_supported(uint32_t format)
{
	switch (format) {
	case DRM_FORMAT_ABGR8888:
	case DRM_FORMAT_XBGR8888:
	case DRM_FORMAT_ABGR2101010:
		return true;
	default:
		return false;
	}
}

static bool mtk_plane_supports_afbc(struct drm_plane *plane)
{
	struct mtk_drm_private *private;

	if (!plane || !plane->dev || !plane->dev->dev_private)
		return false;
	private = plane->dev->dev_private;
	return private->data->mmsys_id == MMSYS_MT6789 &&
	       plane->possible_crtcs == BIT(0) &&
	       to_crtc_plane_index(plane->index) < PRIMARY_OVL_PHY_LAYER_NR;
}

static bool mtk_plane_afbc_min_size(unsigned int width, unsigned int height,
				    unsigned int pitch, unsigned int bpp,
				    u64 *out_size)
{
	u64 tiles_x, tiles_y, tiles, hdr_bytes, body_bytes;

	if (!bpp || !width || !height || !pitch || pitch > 0xffffU)
		return false;
	if ((pitch % (32U * bpp)) != 0U)
		return false;
	if (pitch < ALIGN(width, 32U) * bpp)
		return false;

	tiles_x = (u64)(pitch / bpp) / 32ULL;
	tiles_y = (u64)ALIGN(height, 16U) / 8ULL;
	tiles = tiles_x * tiles_y;
	if (!tiles)
		return false;

	hdr_bytes = ALIGN(tiles * 16ULL, 1024ULL);
	body_bytes = tiles * 32ULL * 8ULL * (u64)bpp;
	*out_size = hdr_bytes + body_bytes;
	return true;
}

static unsigned int mtk_plane_std_dataspace(enum drm_color_encoding encoding,
					    enum drm_color_range range)
{
	unsigned int ds = (encoding == DRM_COLOR_YCBCR_BT709)
				  ? MTK_DRM_DATASPACE_STANDARD_BT709
				  : MTK_DRM_DATASPACE_STANDARD_BT601_625;

	if (range == DRM_COLOR_YCBCR_FULL_RANGE)
		ds |= MTK_DRM_DATASPACE_RANGE_FULL;
	else
		ds |= MTK_DRM_DATASPACE_RANGE_LIMITED;
	return ds;
}

static bool mtk_plane_format_padded_alpha(uint32_t format)
{
	switch (format) {
	case DRM_FORMAT_XRGB8888:
	case DRM_FORMAT_XBGR8888:
	case DRM_FORMAT_RGBX8888:
	case DRM_FORMAT_BGRX8888:
		return true;
	default:
		return false;
	}
}

static const u32 formats[] = {
	DRM_FORMAT_C8,       DRM_FORMAT_XRGB8888, DRM_FORMAT_XBGR8888,
	DRM_FORMAT_ARGB8888, DRM_FORMAT_ABGR8888, DRM_FORMAT_BGRX8888,
	DRM_FORMAT_RGBX8888, DRM_FORMAT_BGRA8888, DRM_FORMAT_RGBA8888,
	DRM_FORMAT_BGR888,   DRM_FORMAT_RGB888,   DRM_FORMAT_BGR565,
	DRM_FORMAT_RGB565,   DRM_FORMAT_YUYV,     DRM_FORMAT_YVYU,
	DRM_FORMAT_UYVY,     DRM_FORMAT_VYUY,     DRM_FORMAT_ABGR2101010,
	DRM_FORMAT_ABGR16161616F,
	DRM_FORMAT_RGB332, // for skip_update
};

unsigned int to_crtc_plane_index(unsigned int plane_index)
{
	if (plane_index < OVL_LAYER_NR)
		return plane_index;
	else if (plane_index < (OVL_LAYER_NR + EXTERNAL_INPUT_LAYER_NR))
		return plane_index - OVL_LAYER_NR;
	else if (plane_index < (OVL_LAYER_NR + EXTERNAL_INPUT_LAYER_NR + MEMORY_INPUT_LAYER_NR))
		return plane_index - OVL_LAYER_NR - EXTERNAL_INPUT_LAYER_NR;
	else if (plane_index < MAX_PLANE_NR)
		return plane_index - OVL_LAYER_NR - EXTERNAL_INPUT_LAYER_NR - MEMORY_INPUT_LAYER_NR;
	else
		return 0;
}

int mtk_get_format_bpp(uint32_t format)
{
	switch (format) {
	case MTK_DRM_FORMAT_DIM:
	case DRM_FORMAT_C8:
		return 0;
	case DRM_FORMAT_RGB565:
	case DRM_FORMAT_BGR565:
	case DRM_FORMAT_YUYV:
	case DRM_FORMAT_YVYU:
	case DRM_FORMAT_UYVY:
	case DRM_FORMAT_VYUY:
		return 2;
	case DRM_FORMAT_RGB888:
	case DRM_FORMAT_BGR888:
		return 3;
	case DRM_FORMAT_XRGB8888:
	case DRM_FORMAT_XBGR8888:
	case DRM_FORMAT_RGBX8888:
	case DRM_FORMAT_BGRX8888:
	case DRM_FORMAT_ARGB8888:
	case DRM_FORMAT_ABGR8888:
	case DRM_FORMAT_RGBA8888:
	case DRM_FORMAT_BGRA8888:
	case DRM_FORMAT_XRGB2101010:
	case DRM_FORMAT_XBGR2101010:
	case DRM_FORMAT_RGBX1010102:
	case DRM_FORMAT_BGRX1010102:
	case DRM_FORMAT_ARGB2101010:
	case DRM_FORMAT_ABGR2101010:
	case DRM_FORMAT_RGBA1010102:
	case DRM_FORMAT_BGRA1010102:
		return 4;
	case DRM_FORMAT_YUV422:
	case DRM_FORMAT_YVU422:
		return 2;
	case DRM_FORMAT_YUV444:
	case DRM_FORMAT_YVU444:
		return 3;
	case DRM_FORMAT_ABGR16161616F:
		return 8;
	default:
		return 4;
	}
}

char *mtk_get_format_name(uint32_t format)
{
	switch (format) {
	case DRM_FORMAT_C8:
		return "C8";
	case DRM_FORMAT_XRGB8888:
		return "XRGB8888";
	case DRM_FORMAT_XBGR8888:
		return "XBGR8888";
	case DRM_FORMAT_ARGB8888:
		return "ARGB8888";
	case DRM_FORMAT_ABGR8888:
		return "ABGR8888";
	case DRM_FORMAT_BGRX8888:
		return "BGRX8888";
	case DRM_FORMAT_RGBX8888:
		return "RGBX8888";
	case DRM_FORMAT_BGRA8888:
		return "BGRA8888";
	case DRM_FORMAT_RGBA8888:
		return "RGBA8888";
	case DRM_FORMAT_BGR888:
		return "BGR888";
	case DRM_FORMAT_RGB888:
		return "RGB888";
	case DRM_FORMAT_BGR565:
		return "BGR565";
	case DRM_FORMAT_RGB565:
		return "RGB565";
	case DRM_FORMAT_YUYV:
		return "YUYV";
	case DRM_FORMAT_YVYU:
		return "YVYU";
	case DRM_FORMAT_UYVY:
		return "UYVY";
	case DRM_FORMAT_VYUY:
		return "VYUY";
	case DRM_FORMAT_ABGR2101010:
		return "ABGR2101010";
	case DRM_FORMAT_ABGR16161616F:
		return "ABGRFP16";
	}
	return "fmt_unknown";
}

static struct mtk_drm_property mtk_plane_property[PLANE_PROP_MAX] = {
	{DRM_MODE_PROP_ATOMIC, "NEXT_BUFF_IDX", 0, UINT_MAX, 0},
	{DRM_MODE_PROP_ATOMIC, "LYE_BLOB_IDX", 0, UINT_MAX, 0},
	{DRM_MODE_PROP_ATOMIC, "PLANE_PROP_ALPHA_CON", 0, 0x1, 0x1},
	{DRM_MODE_PROP_ATOMIC, "PLANE_PROP_PLANE_ALPHA", 0, 0xFF, 0xFF},
	{DRM_MODE_PROP_ATOMIC, "DATASPACE", 0, INT_MAX, 0},
	{DRM_MODE_PROP_ATOMIC, "VPITCH", 0, UINT_MAX, 0},
	{DRM_MODE_PROP_ATOMIC, "COMPRESS", 0, UINT_MAX, 0},
	{DRM_MODE_PROP_ATOMIC, "DIM_COLOR", 0, UINT_MAX, 0},
	{DRM_MODE_PROP_ATOMIC, "IS_MML", 0, UINT_MAX, 0},
	{DRM_MODE_PROP_ATOMIC, "MML_SUBMIT", 0, ULONG_MAX, 0},
	{DRM_MODE_PROP_ATOMIC, "OVL_CSC_SET_BRIGHTNESS", 0, ULONG_MAX, 0},
	{DRM_MODE_PROP_ATOMIC, "OVL_CSC_SET_COLORTRANSFORM", 0, ULONG_MAX, 0},
	{DRM_MODE_PROP_ATOMIC, "DIRTY_ROI_NUM", 0, ULONG_MAX, 0},
};

static void mtk_plane_reset(struct drm_plane *plane)
{
	struct mtk_plane_state *state;

	if (plane->state) {
		__drm_atomic_helper_plane_destroy_state(plane->state);

		state = to_mtk_plane_state(plane->state);
		memset(state, 0, sizeof(*state));
	} else {
		state = kzalloc(sizeof(*state), GFP_KERNEL);
		if (!state) {
			return;
		}
		plane->state = &state->base;
	}
	state->prop_val[PLANE_PROP_ALPHA_CON] = 0x1;
	state->prop_val[PLANE_PROP_PLANE_ALPHA] = 0xFF;
	__drm_atomic_helper_plane_reset(plane, &state->base);
	state->pending.format = DRM_FORMAT_RGB565;
}

static struct drm_plane_state *
mtk_plane_duplicate_state(struct drm_plane *plane)
{
	struct mtk_plane_state *old_state = to_mtk_plane_state(plane->state);
	struct mtk_plane_state *state;

	state = kzalloc(sizeof(*state), GFP_KERNEL);
	if (!state) {
		return NULL;
	}

	__drm_atomic_helper_plane_duplicate_state(plane, &state->base);

	if (state->base.plane != plane)
		DDPAEE("%s:%d, invalid plane:(%p,%p)\n",
			__func__, __LINE__,
			state->base.plane, plane);

	memcpy(state->prop_val, old_state->prop_val, sizeof(state->prop_val));
	state->pending = old_state->pending;
	if (old_state->base.crtc &&
	    mtk_crtc_is_standard_kms(old_state->base.crtc))
		memset(&state->comp_state, 0, sizeof(state->comp_state));
	else
		state->comp_state = old_state->comp_state;
	state->crtc = old_state->crtc;

	return &state->base;
}

static void mtk_drm_plane_destroy_state(struct drm_plane *plane,
					struct drm_plane_state *state)
{
	struct mtk_plane_state *s;

	s = to_mtk_plane_state(state);
	__drm_atomic_helper_plane_destroy_state(state);
	kfree(s);
}

static int mtk_plane_atomic_set_property(struct drm_plane *plane,
					 struct drm_plane_state *state,
					 struct drm_property *property,
					 uint64_t val)
{
	struct mtk_drm_plane *mtk_plane = to_mtk_plane(plane);
	struct mtk_plane_state *plane_state = to_mtk_plane_state(state);
	int ret = 0;
	int i;

	if (!mtk_plane) {
		DDPPR_ERR("%s:%d mtk plane is null\n", __func__, __LINE__);
		return -EINVAL;
	}

	for (i = 0; i < PLANE_PROP_MAX; i++) {
		if (mtk_plane->plane_property[i] == property) {
			plane_state->prop_val[i] = val;
			DDPDBG("set property:%s %llu\n", property->name, val);
			return ret;
		}
	}

	DDPPR_ERR("%s:%d fail to set property:%s %d\n", property->name,
		  (unsigned int)val, __func__, __LINE__);
	return -EINVAL;
}

static int mtk_plane_atomic_get_property(struct drm_plane *plane,
					 const struct drm_plane_state *state,
					 struct drm_property *property,
					 uint64_t *val)
{
	struct mtk_drm_plane *mtk_plane = to_mtk_plane(plane);
	struct mtk_plane_state *plane_state = to_mtk_plane_state(state);
	int ret = 0;
	int i;

	if (!mtk_plane) {
		DDPPR_ERR("%s:%d mtk plane is null\n", __func__, __LINE__);
		return -EINVAL;
	}

	for (i = 0; i < PLANE_PROP_MAX; i++) {
		if (mtk_plane->plane_property[i] == property) {
			*val = plane_state->prop_val[i];
			DDPINFO("get property:%s %lld\n", property->name, *val);
			return ret;
		}
	}

	DDPPR_ERR("%s:%d fail to get property:%s %p\n", __func__, __LINE__,
			property->name, val);

	return -EINVAL;
}

static bool mtk_plane_format_mod_supported(struct drm_plane *plane,
					   uint32_t format, uint64_t modifier)
{
	uint64_t known = (uint64_t)(MTK_FMT_PREMULTIPLIED | MTK_FMT_SECURE);

	if (format == DRM_FORMAT_YVYU || format == DRM_FORMAT_VYUY)
		return false;

	if (modifier == DRM_FORMAT_MOD_LINEAR)
		return true;

	if (((modifier >> 56) == DRM_FORMAT_MOD_VENDOR_NONE ||
	     (modifier >> 56) == 0x0aULL) &&
	    (modifier & ~known & 0x00ffffffffffffffULL) == 0)
		return true;

	if (modifier == MTK_AFBC_32X8_MOD)
		return mtk_plane_supports_afbc(plane) &&
		       mtk_plane_afbc_format_supported(format);

	return false;
}

static const struct drm_plane_funcs mtk_plane_funcs = {
	.update_plane = drm_atomic_helper_update_plane,
	.disable_plane = drm_atomic_helper_disable_plane,
	.destroy = drm_plane_cleanup,
	.reset = mtk_plane_reset,
	.atomic_duplicate_state = mtk_plane_duplicate_state,
	.atomic_destroy_state = mtk_drm_plane_destroy_state,
	.atomic_set_property = mtk_plane_atomic_set_property,
	.atomic_get_property = mtk_plane_atomic_get_property,
	.format_mod_supported = mtk_plane_format_mod_supported,
};

static int mtk_plane_atomic_check(struct drm_plane *plane,
				  struct drm_atomic_state *state)
{
	struct drm_plane_state *new_state = drm_atomic_get_new_plane_state(state, plane);
	struct mtk_plane_state *mtk_state = to_mtk_plane_state(new_state);
	struct drm_framebuffer *fb = new_state->fb;
	struct drm_crtc_state *crtc_state;
	struct mtk_drm_private *private = plane->dev->dev_private;
	struct mtk_drm_crtc *mtk_crtc;

	if (mtk_state->prop_val[PLANE_PROP_OVL_CSC_SET_BRIGHTNESS] ||
	    mtk_state->prop_val[PLANE_PROP_OVL_CSC_SET_COLORTRANSFORM]) {
		DDPPR_ERR("plane %u: OVL_CSC_SET_BRIGHTNESS and OVL_CSC_SET_COLORTRANSFORM support only 0\n",
			  plane->base.id);
		return -EINVAL;
	}

	if (!fb) {
		return 0;
	}

	if (!mtk_fb_get_gem_obj(fb) && fb->format->format != DRM_FORMAT_C8) {
		DRM_DEBUG_KMS("buffer is null\n");
		return -EFAULT;
	}

	if (mtk_plane_modifier_is_afbc(fb->modifier)) {
		unsigned int bpp = mtk_drm_format_plane_cpp(fb->format->format, 0);

		if (!bpp || !fb->pitches[0] ||
		    (fb->pitches[0] % (32U * bpp)) != 0U) {
			DDPPR_ERR("plane %u: AFBC pitch %u is not a multiple of %u for %p4cc\n",
				  plane->base.id, fb->pitches[0], 32U * bpp,
				  &fb->format->format);
			return -EINVAL;
		}
	}

	if (!new_state->crtc) {
		return 0;
	}

	crtc_state = drm_atomic_get_crtc_state(state, new_state->crtc);
	if (IS_ERR_OR_NULL(crtc_state)) {
		return PTR_ERR(crtc_state);
	}

	mtk_crtc = to_mtk_crtc(new_state->crtc);
	if (mtk_crtc_state_is_standard_kms(new_state->crtc, crtc_state)) {
		unsigned int plane_idx = to_crtc_plane_index(plane->index);
		bool std_rsz_ok;
		int ret;

		if (to_crtc_plane_index(plane->index) >=
		    PRIMARY_OVL_PHY_LAYER_NR) {
			DDPDBG("plane %u: index %u exceeds %ld hardware OVL layers in standard KMS mode\n",
			       plane->base.id,
			       to_crtc_plane_index(plane->index),
			       PRIMARY_OVL_PHY_LAYER_NR);
			return -EINVAL;
		}

		if (new_state->pixel_blend_mode == DRM_MODE_BLEND_PIXEL_NONE &&
		    fb->format->has_alpha &&
		    (new_state->alpha != DRM_BLEND_ALPHA_OPAQUE ||
		     (fb->format->format != DRM_FORMAT_ABGR2101010 &&
		      mtk_plane_opaque_format(fb->format->format) ==
		      fb->format->format))) {
			DDPDBG("plane %u: pixel blend none unsupported for %p4cc alpha 0x%x\n",
			       plane->base.id, &fb->format->format,
			       new_state->alpha);
			return -EINVAL;
		}

		if (new_state->alpha != DRM_BLEND_ALPHA_OPAQUE &&
		    mtk_plane_format_padded_alpha(fb->format->format)) {
			DDPDBG("plane %u: plane alpha 0x%x needs a real alpha channel, not %p4cc\n",
			       plane->base.id, new_state->alpha,
			       &fb->format->format);
			return -EINVAL;
		}

		if (fb->modifier == MTK_AFBC_32X8_MOD) {
			unsigned int bpp = mtk_drm_format_plane_cpp(fb->format->format, 0);
			u64 afbc_size = 0;

			if (!mtk_plane_supports_afbc(plane) ||
			    !mtk_plane_afbc_format_supported(fb->format->format) ||
			    fb->offsets[0] != 0 ||
			    !mtk_plane_afbc_min_size(fb->width, fb->height,
						     fb->pitches[0], bpp,
						     &afbc_size) ||
			    (u64)mtk_fb_get_size(fb) < afbc_size)
				return -EINVAL;
			if ((new_state->src_x | new_state->src_y |
			     new_state->src_w | new_state->src_h) & 0xffff)
				return -EINVAL;
			if (new_state->rotation &&
			    new_state->rotation != DRM_MODE_ROTATE_0)
				return -EINVAL;
		}

		if (new_state->rotation &&
		    new_state->rotation != DRM_MODE_ROTATE_0) {
			struct mtk_panel_params *params =
				mtk_drm_get_lcm_ext_params(new_state->crtc);

			if (mtk_plane_is_yuv(fb->format->format) ||
			    (params && params->rotate == MTK_PANEL_ROTATE_180))
				return -EINVAL;
		}

		std_rsz_ok = plane_idx == 0 &&
			     mtk_drm_helper_get_opt(private->helper_opt,
						    MTK_DRM_OPT_RPO) &&
			     !private->need_vds_path_switch;
		if (std_rsz_ok) {
			ret = drm_atomic_helper_check_plane_state(
				new_state, crtc_state,
				MTK_DRM_STD_KMS_RSZ_MIN_SCALE,
				MTK_DRM_PLANE_SCALING_MAX, true, true);
			if (ret)
				return ret;
			if (new_state->visible &&
			    ((drm_rect_width(&new_state->src) >> 16) !=
			     drm_rect_width(&new_state->dst) ||
			     (drm_rect_height(&new_state->src) >> 16) !=
			     drm_rect_height(&new_state->dst))) {
				if ((new_state->src.x1 | new_state->src.y1 |
				     new_state->src.x2 | new_state->src.y2) & 0xffff)
					return -EINVAL;
				if (new_state->rotation &&
				    new_state->rotation != DRM_MODE_ROTATE_0)
					return -EINVAL;
			}
			return 0;
		}

		return drm_atomic_helper_check_plane_state(
			new_state, crtc_state, DRM_PLANE_NO_SCALING,
			DRM_PLANE_NO_SCALING, true, true);
	}

	if (mtk_crtc->res_switch && (drm_crtc_index(new_state->crtc) == 0)) {
		struct mtk_crtc_state *mtk_state = to_mtk_crtc_state(crtc_state);
		struct mtk_crtc_state *old_mtk_state = to_mtk_crtc_state(new_state->crtc->state);

		if (mtk_state->prop_val[CRTC_PROP_DISP_MODE_IDX]
			!= old_mtk_state->prop_val[CRTC_PROP_DISP_MODE_IDX]) {
			struct drm_display_mode *mode = mtk_drm_crtc_avail_disp_mode(new_state->crtc,
				mtk_state->prop_val[CRTC_PROP_DISP_MODE_IDX]);

			DDPDBG("%s++ from %u to %u\n", __func__,
					old_mtk_state->prop_val[CRTC_PROP_DISP_MODE_IDX],
					mtk_state->prop_val[CRTC_PROP_DISP_MODE_IDX]);

			if (crtc_state->mode.hdisplay < mode->hdisplay
				|| crtc_state->mode.vdisplay < mode->vdisplay) {
				crtc_state->mode.hdisplay = mode->hdisplay;
				crtc_state->mode.vdisplay = mode->vdisplay;

				DDPDBG("%s: state dst:%dx%d, src:%dx%d; crtc:%dx%d\n", __func__,
					new_state->crtc_w, new_state->crtc_h, new_state->src_w, new_state->src_h,
					crtc_state->mode.hdisplay, crtc_state->mode.vdisplay);
			}
		}
	}

	if (mtk_drm_helper_get_opt(private->helper_opt, MTK_DRM_OPT_RPO)) {
		return drm_atomic_helper_check_plane_state(
			new_state, crtc_state, MTK_DRM_PLANE_SCALING_MIN,
			MTK_DRM_PLANE_SCALING_MAX, true, true);
	} else {
		return drm_atomic_helper_check_plane_state(
			new_state, crtc_state, DRM_PLANE_NO_SCALING,
			DRM_PLANE_NO_SCALING, true, true);
	}
}

#ifdef MTK_DRM_ADVANCE
static void _mtk_plane_get_comp_state(struct mtk_drm_lyeblob_ids *lyeblob_ids,
				      struct mtk_plane_comp_state *comp_state,
				      struct drm_crtc *crtc,
				      unsigned int plane_index)
{
	int blob_id;
	int ref_cnt;
	struct drm_property_blob *blob;

	blob_id = lyeblob_ids->lye_plane_blob_id[crtc->index][plane_index];
	ref_cnt = lyeblob_ids->ref_cnt;
	if (blob_id && ref_cnt) {
		blob = drm_property_lookup_blob(crtc->dev, blob_id);
		if (blob) {
			memcpy(comp_state, blob->data,
			       sizeof(struct mtk_plane_comp_state));
			drm_property_blob_put(blob);
		}
	}
}

void mtk_plane_get_comp_state(struct drm_plane *plane,
			      struct mtk_plane_comp_state *comp_state,
			      struct drm_crtc *crtc, int lock)
{
	struct mtk_drm_lyeblob_ids *lyeblob_ids, *next;
	struct mtk_drm_private *mtk_drm = crtc->dev->dev_private;
	struct mtk_crtc_state *crtc_state = to_mtk_crtc_state(crtc->state);
	unsigned int crtc_lye_idx = crtc_state->prop_val[CRTC_PROP_LYE_IDX];
	unsigned int plane_index = to_crtc_plane_index(plane->index);

	memset(comp_state, 0x0, sizeof(struct mtk_plane_comp_state));

	if (lock)
		mutex_lock(&mtk_drm->lyeblob_list_mutex);
	list_for_each_entry_safe(lyeblob_ids, next, &mtk_drm->lyeblob_head,
				 list) {
		if (lyeblob_ids->lye_idx == crtc_lye_idx) {
			_mtk_plane_get_comp_state(lyeblob_ids, comp_state, crtc,
						  plane_index);
		} else if (lyeblob_ids->lye_idx > crtc_lye_idx)
			break;
	}

	if (lock)
		mutex_unlock(&mtk_drm->lyeblob_list_mutex);
}
#endif

static uint32_t mtk_plane_opaque_format(uint32_t format)
{
	switch (format) {
	case DRM_FORMAT_ARGB8888:
		return DRM_FORMAT_XRGB8888;
	case DRM_FORMAT_ABGR8888:
		return DRM_FORMAT_XBGR8888;
	case DRM_FORMAT_RGBA8888:
		return DRM_FORMAT_RGBX8888;
	case DRM_FORMAT_BGRA8888:
		return DRM_FORMAT_BGRX8888;
	default:
		return format;
	}
}

static void mtk_plane_apply_standard_blending(struct drm_plane_state *base,
					      struct mtk_plane_state *state)
{
	state->pending.modifier = MTK_FMT_NONE;
	state->pending.prop_val[PLANE_PROP_PLANE_ALPHA] = base->alpha >> 8;
	state->pending.prop_val[PLANE_PROP_ALPHA_CON] = 0x1;

	if (base->pixel_blend_mode == DRM_MODE_BLEND_PREMULTI)
		state->pending.modifier |= (uint64_t)MTK_FMT_PREMULTIPLIED;
	else
		state->pending.modifier &= ~(uint64_t)MTK_FMT_PREMULTIPLIED;

	if (base->pixel_blend_mode == DRM_MODE_BLEND_PIXEL_NONE) {
		state->pending.format =
			mtk_plane_opaque_format(state->pending.format);
		if (base->alpha == DRM_BLEND_ALPHA_OPAQUE)
			state->pending.prop_val[PLANE_PROP_ALPHA_CON] = 0x0;
	}
}

static void mtk_plane_atomic_update(struct drm_plane *plane,
				    struct drm_atomic_state *old_state)
{
	struct mtk_plane_state *state = to_mtk_plane_state(plane->state);
	struct drm_crtc *crtc = plane->state->crtc;
	struct mtk_crtc_state *crtc_state;
	struct drm_framebuffer *fb = plane->state->fb;
	int src_w, src_h, dst_x, dst_y, dst_w, dst_h, i;
	struct mtk_drm_crtc *mtk_crtc;
	unsigned int plane_index = to_crtc_plane_index(plane->index);
	bool skip_update = 0;
	bool standard_kms;
	int crtc_index = 0;

	if (!crtc) {
		return;
	}

	crtc_state = to_mtk_crtc_state(crtc->state);
	mtk_crtc = to_mtk_crtc(crtc);
	crtc_index = drm_crtc_index(crtc);
	standard_kms = mtk_crtc_is_standard_kms(crtc);

	if ((!fb) || (mtk_crtc->ddp_mode == DDP_NO_USE)) {
		return;
	}

	src_w = drm_rect_width(&plane->state->src) >> 16;
	src_h = drm_rect_height(&plane->state->src) >> 16;
	dst_x = plane->state->dst.x1;
	dst_y = plane->state->dst.y1;
	dst_w = drm_rect_width(&plane->state->dst);
	dst_h = drm_rect_height(&plane->state->dst);

	if (standard_kms) {
		if (crtc_state->lye_state.scn[0] == ONE_SCALING &&
		    plane_index == 0 && (src_w < dst_w || src_h < dst_h)) {
			dst_x = 0;
			dst_y = 0;
			dst_w = src_w;
			dst_h = src_h;
		}
	} else if (src_w < dst_w || src_h < dst_h) {
		dst_x = ((dst_x * src_w * 10) / dst_w + 5) / 10
			- crtc_state->rsz_src_roi.x;
		dst_y = ((dst_y * src_h * 10) / dst_h + 5) / 10
			- crtc_state->rsz_src_roi.y;
		dst_w = src_w;
		dst_h = src_h;
	}

	state->pending.mml_mode = state->mml_mode;
	state->pending.mml_cfg = state->mml_cfg;

	// MML setting display single pipe in here, we set dual pipe
	// in mtk_drm_layer_dispatch_to_dual_pipe()
	if (state->pending.mml_mode == MML_MODE_RACING && mtk_crtc->is_mml) {
		struct mml_submit *cfg = state->pending.mml_cfg;
		uint32_t width, height, pitch;

		width = cfg->info.src.width;
		height = cfg->info.src.height;
		pitch = cfg->info.src.y_stride;

		state->pending.enable = plane->state->visible;
		state->pending.pitch = pitch;
		state->pending.format = fb->format->format;
		state->pending.addr = (mtk_crtc->mml_ir_sram.data)
					  ? (dma_addr_t)(mtk_crtc->mml_ir_sram.data->paddr)
					  : (dma_addr_t)(0);
		state->pending.modifier = MTK_FMT_NONE;
		state->pending.size = pitch  * height;
		state->pending.src_x = 0;
		state->pending.src_y = 0;
		state->pending.dst_x = (mtk_crtc->is_force_mml_scen) ?
			0 : dst_x;
		state->pending.dst_y = (mtk_crtc->is_force_mml_scen) ?
			0 : dst_y;
		state->pending.width = width;
		state->pending.height = height;
	} else {
		state->pending.enable = plane->state->visible;
		state->pending.pitch = fb->pitches[0];
		state->pending.format = fb->format->format;
		state->pending.addr = mtk_fb_get_dma(fb);
		state->pending.size = mtk_fb_get_size(fb);
		state->pending.src_x = (plane->state->src.x1 >> 16);
		state->pending.src_y = (plane->state->src.y1 >> 16);
		state->pending.dst_x = dst_x;
		state->pending.dst_y = dst_y;
		state->pending.width = dst_w;
		state->pending.height = dst_h;
	}

	if (mtk_drm_fb_is_secure(fb))
		state->pending.is_sec = true;
	else
		state->pending.is_sec = false;
	for (i = 0; i < PLANE_PROP_MAX; i++)
		state->pending.prop_val[i] = state->prop_val[i];

	if (!(state->pending.mml_mode == MML_MODE_RACING && mtk_crtc->is_mml)) {
		mtk_plane_apply_standard_blending(plane->state, state);
	} else {
		state->pending.prop_val[PLANE_PROP_PLANE_ALPHA] =
			plane->state->alpha >> 8;
		state->pending.prop_val[PLANE_PROP_ALPHA_CON] =
			(plane->state->pixel_blend_mode == DRM_MODE_BLEND_PIXEL_NONE &&
			 plane->state->alpha == DRM_BLEND_ALPHA_OPAQUE) ? 0x0 : 0x1;
	}

	if (standard_kms) {
		if (fb->modifier != MTK_AFBC_32X8_MOD && state->pending.addr)
			state->pending.addr += fb->offsets[0];
	}

	if (standard_kms || fb->modifier == MTK_AFBC_32X8_MOD) {
		if (fb->modifier == MTK_AFBC_32X8_MOD) {
			state->pending.prop_val[PLANE_PROP_COMPRESS] = 1;
			state->pending.prop_val[PLANE_PROP_VPITCH] =
				ALIGN(fb->height, 16);
		} else {
			state->pending.prop_val[PLANE_PROP_COMPRESS] = 0;
			state->pending.prop_val[PLANE_PROP_VPITCH] = 0;
		}
	}

	if (standard_kms) {
		if (mtk_plane_is_yuv(fb->format->format))
			state->pending.prop_val[PLANE_PROP_DATASPACE] =
				mtk_plane_std_dataspace(plane->state->color_encoding,
							plane->state->color_range);
		else
			state->pending.prop_val[PLANE_PROP_DATASPACE] = 0;
	}

	wmb(); /* Make sure the above parameters are set before update */
	state->pending.dirty = true;

	DDPINFO("%s:%d en%d,pitch%d,fmt:%p4cc\n",
		__func__, __LINE__, (unsigned int)state->pending.enable,
		state->pending.pitch, &state->pending.format);
	DDPINFO("addr:0x%llx,x%d,y%d,width%d,height%d\n",
		state->pending.addr, state->pending.dst_x,
		state->pending.dst_y, state->pending.width,
		state->pending.height);

	for (i = 0; i < PLANE_PROP_MAX; i++) {
		DDPINFO("prop_val[%d]:%d ", i,
			(unsigned int)state->pending.prop_val[i]);
	}
	DDPINFO("\n");

	DDPFENCE("S+/%sL%d/e%d/id%d/mva0x%08llx/size0x%08lx/S%d\n",
		mtk_crtc_index_spy(crtc_index),
		plane_index,
		state->pending.enable,
		(unsigned int)state->pending.prop_val[PLANE_PROP_NEXT_BUFF_IDX],
		state->pending.addr,
		state->pending.size,
		state->pending.is_sec);

	if (!mtk_crtc->sec_on && state->pending.is_sec) {
		DDPMSG("receive sec buffer in non-sec mode\n");
		return;
	}

	if (state->pending.enable)
		atomic_set(&mtk_crtc->already_config, 1);

	if (state->pending.format == DRM_FORMAT_RGB332)
		skip_update = 1;
	/* workaround for skip plane update when hwc set crtc */
	if (skip_update == 0) {
		mtk_drm_crtc_plane_update(crtc, plane, state);
	}

}

static void mtk_plane_atomic_disable(struct drm_plane *plane,
				     struct drm_atomic_state *old_state)
{
	struct mtk_plane_state *state = to_mtk_plane_state(plane->state);

	state->pending.enable = false;
	wmb(); /* Make sure the above parameter is set before update */
	state->pending.dirty = true;

#ifdef MTK_DRM_ADVANCE
	if (!state->crtc) {
		/* old_state is now the whole atomic_state (real API change,
		 * same as atomic_check/atomic_update); recover the actual old
		 * per-plane state via drm_atomic_get_old_plane_state(). */
		struct drm_plane_state *old_plane_state =
			old_state ? drm_atomic_get_old_plane_state(old_state, plane) : NULL;
		if (old_plane_state && old_plane_state->crtc) {
			DDPINFO("%s, empty crtc state\n", __func__);
			mtk_drm_crtc_plane_disable(old_plane_state->crtc, plane, state);
		} else {
			DDPPR_ERR("%s, empty crtc state\n", __func__);
		}
	} else
		mtk_drm_crtc_plane_disable(state->crtc, plane, state);
#endif
}

static int mtk_plane_prepare_fb(struct drm_plane *plane,
				struct drm_plane_state *new_state)
{
	struct drm_crtc_state *crtc_state;

	if (!new_state->fb || !new_state->fb->obj[0] || !new_state->crtc)
		return 0;

	crtc_state = drm_atomic_get_new_crtc_state(new_state->state,
						   new_state->crtc);
	if (!crtc_state ||
	    !mtk_crtc_state_is_standard_kms(new_state->crtc, crtc_state))
		return 0;

	return drm_gem_plane_helper_prepare_fb(plane, new_state);
}

static const struct drm_plane_helper_funcs mtk_plane_helper_funcs = {
	.atomic_check = mtk_plane_atomic_check,
	.prepare_fb = mtk_plane_prepare_fb,
	.atomic_update = mtk_plane_atomic_update,
	.atomic_disable = mtk_plane_atomic_disable,
};

static void mtk_plane_attach_property(struct mtk_drm_plane *plane)
{
	struct drm_device *dev = plane->base.dev;
	struct mtk_drm_private *private = dev->dev_private;
	struct drm_property *prop;
	static struct drm_property *mtk_prop[PLANE_PROP_MAX];
	struct mtk_drm_property *plane_prop;
	int i;
	static int num;

	if (num == 0) {
		for (i = 0; i < PLANE_PROP_MAX; i++) {
			plane_prop = &(mtk_plane_property[i]);
			mtk_prop[i] = drm_property_create_range(
				dev, plane_prop->flags, plane_prop->name,
				plane_prop->min, plane_prop->max);
			if (!mtk_prop[i]) {
				DDPPR_ERR("fail to create property:%s\n",
					  plane_prop->name);
				return;
			}
			DDPINFO("create property:%s, flags:0x%x\n",
				plane_prop->name, mtk_prop[i]->flags);
		}
		num++;
	}

	for (i = 0; i < PLANE_PROP_MAX; i++) {
		if (i >= PLANE_PROP_OVL_CSC_SET_BRIGHTNESS &&
		    private->data->mmsys_id != MMSYS_MT6789)
			continue;
		prop = plane->plane_property[i];
		plane_prop = &(mtk_plane_property[i]);
		if (!prop) {
			prop = mtk_prop[i];
			plane->plane_property[i] = prop;
			drm_object_attach_property(&plane->base.base, prop,
						   plane_prop->val);
		}
	}
}

int mtk_plane_init(struct drm_device *dev, struct mtk_drm_plane *plane,
		   unsigned int zpos, unsigned long possible_crtcs,
		   enum drm_plane_type type)
{
	struct mtk_drm_private *private = dev->dev_private;
	const uint64_t *modifiers = NULL;
	bool primary_ovl_mt6789 = private->data->mmsys_id == MMSYS_MT6789 &&
				  possible_crtcs == BIT(0) &&
				  zpos < PRIMARY_OVL_PHY_LAYER_NR;
	int err;

	if (primary_ovl_mt6789)
		modifiers = mtk_plane_modifiers_afbc;

	err = drm_universal_plane_init(dev, &plane->base, possible_crtcs,
				       &mtk_plane_funcs, formats,
				       ARRAY_SIZE(formats), modifiers,
				       type, NULL);
	if (err) {
		DRM_ERROR("%s:%d failed to initialize plane\n", __func__,
			  __LINE__);
		return err;
	}

	drm_plane_helper_add(&plane->base, &mtk_plane_helper_funcs);

	mtk_plane_attach_property(plane);

	err = drm_plane_create_zpos_immutable_property(&plane->base, zpos);
	if (err)
		DDPPR_ERR("%s:%d failed to create zpos property\n", __func__,
			  __LINE__);

	err = drm_plane_create_alpha_property(&plane->base);
	if (err)
		DDPPR_ERR("%s:%d failed to create alpha property\n", __func__,
			  __LINE__);

	err = drm_plane_create_blend_mode_property(&plane->base,
						   MTK_DRM_STD_KMS_BLEND_MODES);
	if (err)
		DDPPR_ERR("%s:%d failed to create blend mode property\n",
			  __func__, __LINE__);

	err = drm_plane_create_color_properties(
		&plane->base,
		BIT(DRM_COLOR_YCBCR_BT601) | BIT(DRM_COLOR_YCBCR_BT709),
		BIT(DRM_COLOR_YCBCR_LIMITED_RANGE) |
			BIT(DRM_COLOR_YCBCR_FULL_RANGE),
		DRM_COLOR_YCBCR_BT601, DRM_COLOR_YCBCR_LIMITED_RANGE);
	if (err)
		DDPPR_ERR("%s:%d failed to create color properties\n",
			  __func__, __LINE__);

	if (primary_ovl_mt6789) {
		err = drm_plane_create_rotation_property(
			&plane->base, DRM_MODE_ROTATE_0,
			MTK_DRM_STD_KMS_ROTATIONS);
		if (err)
			DDPPR_ERR("%s:%d failed to create rotation property\n",
				  __func__, __LINE__);
	}

	return 0;
}
