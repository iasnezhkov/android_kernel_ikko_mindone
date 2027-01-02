# SPDX-License-Identifier: GPL-2.0
# SPDX-FileCopyrightText: 2026 The LineageOS Project
import argparse
from pathlib import Path
import re
import sys


DRIVER = "mtk_drm_drv.c"
PLANE = "mtk_drm_plane.c"
CRTC = "mtk_drm_crtc.c"
LAYERING = "mtk_layering_rule_base.c"
LAYERING_RULE = "mtk_layering_rule.c"
FB = "mtk_drm_fb.c"
GEM = "mtk_drm_gem.c"
OVL = "mtk_disp_ovl.c"
LOWPOWER = "mtk_drm_lowpower.c"
DSI = "mtk_dsi.c"
RDMA = "mtk_disp_rdma.c"
DDP = "mtk_drm_ddp.c"
PMQOS = "mtk_disp_pmqos.c"
RECOVERY = "mtk_disp_recovery.c"
DEBUG = "mtk_debug.c"
CRTC_H = "mtk_drm_crtc.h"
DRIVER_H = "mtk_drm_drv.h"
LOWPOWER_H = "mtk_drm_lowpower.h"
DDP_H = "mtk_drm_ddp.h"
SOURCES = (DRIVER, PLANE, CRTC, LAYERING, LAYERING_RULE, FB, GEM, OVL, LOWPOWER, DSI, RDMA, DDP, PMQOS, RECOVERY, DEBUG)
HEADERS = (CRTC_H, DRIVER_H, LOWPOWER_H, DDP_H)

LYE_GATE = "prop_val[CRTC_PROP_LYE_IDX] == 0"
STD_KMS_GATES = ("mtk_crtc_is_standard_kms", "mtk_crtc_state_is_standard_kms",
                 "mtk_crtc_state_has_hwc_metadata", LYE_GATE, "standard_kms",
                 "seamless_vrefresh")

HWC_METADATA_PROPS = ("CRTC_PROP_OVERLAP_LAYER_NUM", "CRTC_PROP_LYE_IDX",
                      "CRTC_PROP_PRES_FENCE_IDX", "CRTC_PROP_SF_PRES_FENCE_IDX",
                      "CRTC_PROP_DOZE_ACTIVE", "CRTC_PROP_OUTPUT_ENABLE",
                      "CRTC_PROP_OUTPUT_FENCE_IDX", "CRTC_PROP_OUTPUT_FB_ID",
                      "CRTC_PROP_INTF_FENCE_IDX", "CRTC_PROP_USER_SCEN",
                      "CRTC_PROP_MSYNC2_0_ENABLE", "CRTC_PROP_SKIP_CONFIG",
                      "CRTC_PROP_OVL_DSI_SEQ", "CRTC_PROP_PARTIAL_UPDATE_ENABLE")

KMI = ("drm_atomic_helper_wait_for_fences", "drm_atomic_helper_unprepare_planes",
       "drm_atomic_helper_prepare_planes", "drm_atomic_helper_swap_state",
       "drm_atomic_add_affected_planes",
       "__drm_atomic_state_free", "drm_mode_object_get",
       "drm_crtc_enable_color_mgmt",
       "drm_plane_create_zpos_immutable_property",
       "drm_plane_create_alpha_property", "drm_plane_create_blend_mode_property",
       "drm_plane_create_color_properties", "drm_plane_create_rotation_property",
       "__drm_atomic_helper_plane_reset", "drm_crtc_send_vblank_event",
       "drm_crtc_vblank_put", "drm_crtc_vblank_get", "drm_crtc_vblank_count",
       "drm_mode_vrefresh",
       "drm_is_current_master",
       "alloc_workqueue_noprof", "destroy_workqueue", "queue_work_on",
       "__flush_workqueue", "__init_waitqueue_head", "__wake_up",
       "prepare_to_wait_event", "finish_wait", "schedule_timeout",
       "kthread_create_worker_on_node", "kthread_queue_work",
       "kthread_flush_worker", "kthread_destroy_worker",
       "sched_set_fifo_low", "wake_up_process",
       "cpus_read_lock", "cpus_read_unlock", "irq_set_affinity")

HEADER_FIELDS = (
    (DRIVER_H, "struct mtk_drm_private", "struct drm_file *mtk_hwc_file;"),
    (CRTC_H, "struct mtk_crtc_state", "bool mode_idx_set;"),
    (CRTC_H, "struct mtk_drm_crtc", "bool event_has_vblank_ref;"),
    (CRTC_H, "struct mtk_drm_crtc", "wait_queue_head_t event_wq;"),
    (CRTC_H, "struct mtk_drm_crtc", "bool std_kms_vblank_defer;"),
    (CRTC_H, "struct mtk_drm_crtc", "ktime_t std_kms_vblank_handled_time;"),
    (CRTC_H, "struct mtk_drm_crtc", "atomic_t pending_bl_level;"),
    (DRIVER_H, "struct mtk_drm_private", "struct kthread_worker *nonblock_worker;"),
    (DRIVER_H, "struct mtk_drm_private", "atomic_t nonblock_inflight;"),
    (DRIVER_H, "struct mtk_drm_private", "struct workqueue_struct *nonblock_cleanup_wq;"),
    (LOWPOWER_H, "struct mtk_drm_idlemgr_context", "bool vfp_idle_applied;"),
    (DDP_H, "struct mtk_ddp", "int irq;"),
)

HEADER_TAILS = (
    (CRTC_H, "struct mtk_drm_crtc",
     "\tbool resume_frame;\n"
     "\tunsigned int hwvsync_en;\n"
     "\tstruct drm_file *hwvsync_owner;\n"
     "\tbool event_has_vblank_ref;\n"
     "\twait_queue_head_t event_wq;\n"
     "\tbool std_kms_vblank_defer;\n"
     "\tktime_t std_kms_vblank_handled_time;\n"
     "\tatomic_t pending_bl_level;\n}"),
    (CRTC_H, "struct mtk_crtc_state",
     "\tbool doze_changed;\n\tbool mode_idx_set;\n}"),
    (DRIVER_H, "struct mtk_drm_private",
     "\tunsigned int seg_id;\n\n"
     "\tstruct kthread_worker *nonblock_worker;\n"
     "\tatomic_t nonblock_inflight;\n"
     "\tstruct drm_file *mtk_hwc_file;\n"
     "\tstruct workqueue_struct *nonblock_cleanup_wq;\n}"),
    (LOWPOWER_H, "struct mtk_drm_idlemgr_context",
     "\tint cur_lp_cust_mode;\n"
     "\tbool vfp_idle_applied;\n}"),
    (DDP_H, "struct mtk_ddp",
     "\tstruct cmdq_base *cmdq_base;\n"
     "\tint irq;\n}"),
)

HEADER_COPIES = (
    "mediatek_drm_v2",
    "include/drivers/gpu/drm/mediatek/mediatek_v2",
    "mtk_disp_sec",
    "mtk_panel_ext",
    "mtk_sync",
    "mtk_disp_notify",
)

HEADER_EXCEPTIONS = {
    ("mtk_disp_sec", CRTC_H): (
        "#else\n#include <linux/soc/mediatek/mtk-cmdq-ext.h>\n#endif\n",
        "#else\n#include \"mtk-cmdq-ext.h\"\n#endif\n"),
    ("mtk_disp_sec", LOWPOWER_H): (
        "#else\n#include <linux/soc/mediatek/mtk-cmdq-ext.h>\n#endif\n",
        "#else\n#include \"mtk-cmdq-ext.h\"\n#endif\n"),
    ("mtk_disp_sec", DDP_H): (
        "#else\n#include <linux/soc/mediatek/mtk-cmdq-ext.h>\n#endif\n",
        "#else\n#include \"mtk-cmdq-ext.h\"\n#endif\n"),
}

HEADER_SYNC_MUTATIONS = (
    ("drift-shared-include-copy", "include/drivers/gpu/drm/mediatek/mediatek_v2", DRIVER_H,
     "\tstruct workqueue_struct *nonblock_cleanup_wq;\n};", "};"),
    ("drift-disp-sec-copy", "mtk_disp_sec", CRTC_H,
     "\tatomic_t pending_bl_level;\n};", "};"),
    ("drift-disp-sec-lowpower-copy", "mtk_disp_sec", LOWPOWER_H,
     "\tbool vfp_idle_applied;\n};", "};"),
    ("drift-panel-ext-copy", "mtk_panel_ext", CRTC_H,
     "\tbool mode_idx_set;\n};", "\tbool mode_idx_set;\n\tbool panel_ext_only;\n};"),
    ("drift-sync-copy", "mtk_sync", CRTC_H,
     "\tbool event_has_vblank_ref;\n", ""),
    ("drift-notify-copy", "mtk_disp_notify", DRIVER_H,
     "\tstruct kthread_worker *nonblock_worker;\n", ""),
    ("drift-hwc-session-owner", "mtk_panel_ext", DRIVER_H,
     "\tstruct drm_file *mtk_hwc_file;\n", ""),
)

REQUIRED = (
    (DRIVER, "mtk_atomic_wait_for_fences", (
        "if (pre_lock)",
        "return drm_atomic_helper_wait_for_fences(drm, state, true);",
        "mtk_fb_wait(plane->state->fb);")),
    (DRIVER, "mtk_atomic_is_standard_kms", (
        "for_each_new_crtc_in_state(state, crtc, crtc_state, i)",
        "if (mtk_crtc_state_has_hwc_metadata(crtc, crtc_state))",
        "return false;")),
    (DRIVER, "mtk_drm_mark_hwc_session_locked", (
        "if (IS_ERR_OR_NULL(dev) || IS_ERR_OR_NULL(file_priv))",
        "\tif (!drm_is_primary_client(file_priv))\n\t\treturn;",
        "private = dev->dev_private;",
        "return;",
        "\tlockdep_assert_held(&private->lyeblob_list_mutex);",
        "\tif (file_priv && (private->mtk_hwc_file == NULL ||\n"
        "\t\t\t  private->mtk_hwc_file == file_priv ||\n"
        "\t\t\t  is_master)) {\n"
        "\t\tclaimed = private->mtk_hwc_file != file_priv;\n"
        "\t\tsmp_store_release(&private->mtk_hwc_file, file_priv);\n"
        "\t}")),
    (DRIVER, "mtk_drm_postclose", (
        "if (!IS_ERR_OR_NULL(private)) {",
        "\t\tmutex_lock(&private->lyeblob_list_mutex);\n"
        "\t\tif (private->mtk_hwc_file == file_priv) {\n"
        "\t\t\tmtk_crtc_drop_hwc_lyeblobs_locked(private->crtc[0]);\n"
        "\t\t\tsmp_store_release(&private->mtk_hwc_file, NULL);\n"
        "\t\t\treleased = true;\n"
        "\t\t}\n"
        "\t\tmutex_unlock(&private->lyeblob_list_mutex);")),
    (DRIVER, "mtk_drm_kms_init", (
        "INIT_LIST_HEAD(&private->lyeblob_head);",
        "WRITE_ONCE(private->mtk_hwc_file, NULL);")),
    (LAYERING, "mtk_layering_rule_ioctl", (
        "\tif (!drm_is_primary_client(file_priv))\n\t\treturn -EACCES;",
        "ret = layering_rule_start(disp_info_user, 0, dev, file_priv);",
        "\tif (ret < 0)\n"
        "\t\tDDPPR_ERR(\"layering_rule_start error:%d\\n\", ret);")),
    (LAYERING, "layering_rule_start", (
        "\tlye_add_blob_ids(&layering_info, lyeblob_ids, dev, crtc_num, crtc_mask,\n"
        "\t\t\t file_priv);",)),
    (LAYERING, "lye_add_blob_ids", (
        "\tbool primary = !IS_ERR_OR_NULL(file_priv) &&\n"
        "\t\t       drm_is_primary_client(file_priv);\n"
        "\tbool master = primary && drm_is_current_master(file_priv);",
        "\tmutex_lock(&mtk_drm->lyeblob_list_mutex);\n"
        "\tlist_add_tail(&lyeblob_ids->list, &mtk_drm->lyeblob_head);\n"
        "\tif (primary)\n"
        "\t\tmtk_drm_mark_hwc_session_locked(drm_dev, file_priv, master);",
        "\tmutex_unlock(&mtk_drm->lyeblob_list_mutex);")),
    (DRIVER, "mtk_atomic_wait_for_events", (
        "for_each_new_crtc_in_state(state, crtc, crtc_state, i)",
        "mtk_drm_crtc_wait_event_drain(crtc);")),
    (DRIVER, "mtk_atomic_nonblock_ready", (
        "for_each_oldnew_crtc_in_state(state, crtc, old_crtc_state, crtc_state, i) {",
        "if (drm_crtc_index(crtc) != 0)",
        "if (to_mtk_crtc(crtc)->is_dual_pipe)",
        "if (!mtk_crtc_state_is_standard_kms(crtc, crtc_state))",
        "if (crtc_state->mode_changed || crtc_state->active_changed ||",
        "crtc_state->connectors_changed)",
        "if (to_mtk_crtc_state(old_crtc_state)->prop_val[CRTC_PROP_DISP_MODE_IDX] !=",
        "to_mtk_crtc_state(crtc_state)->prop_val[CRTC_PROP_DISP_MODE_IDX])",
        "if (to_mtk_crtc_state(old_crtc_state)->lye_state.scn[0] !=",
        "to_mtk_crtc_state(crtc_state)->lye_state.scn[0])",
        "return count == 1;")),
    (DRIVER, "mtk_atomic_nonblock_wake_only", (
        "for_each_new_plane_in_state(state, plane, plane_state, i)",
        "return false;",
        "for_each_oldnew_crtc_in_state(state, crtc, old_crtc_state, crtc_state, i) {",
        "if (drm_crtc_index(crtc) != 0 || to_mtk_crtc(crtc)->is_dual_pipe)",
        "if (!mtk_crtc_state_is_standard_kms(crtc, crtc_state))",
        "if (!crtc_state->active_changed || !crtc_state->active ||",
        "old_crtc_state->active)",
        "if (crtc_state->mode_changed || crtc_state->connectors_changed ||",
        "crtc_state->color_mgmt_changed)",
        "old_m->prop_val[CRTC_PROP_DOZE_ACTIVE] !=",
        "new_m->prop_val[CRTC_PROP_DOZE_ACTIVE])",
        "return n_crtc == 1;")),
    (DRIVER, "mtk_atomic_event_pending", (
        "for_each_new_crtc_in_state(state, crtc, crtc_state, i)",
        "if (READ_ONCE(to_mtk_crtc(crtc)->event))",
        "return true;",
        "return false;")),
    (DRIVER, "mtk_atomic_nonblock_cleanup_work", (
        "if (!(job->vblank_mask & BIT(i)))",
        "wait_event_timeout(drm->vblank[i].queue,",
        "drm_crtc_vblank_count(crtc),",
        "drm_crtc_vblank_put(crtc);",
        "drm_atomic_helper_cleanup_planes(drm, state);",
        "drm_atomic_state_put(state);",
        "kfree(job);")),
    (DRIVER, "mtk_atomic_nonblock_work", (
        "ret = drm_atomic_helper_wait_for_fences(drm, state, false);",
        "mtk_atomic_wait_for_events(state);",
        "mutex_lock(&private->commit.lock);",
        "DDP_MUTEX_LOCK_NESTED(&mtk_crtc->lock, i, __func__, __LINE__);",
        "if (job->wake_only && private->crtc[0]) {",
        "wake_event = new_cs->event;",
        "new_cs->event = NULL;",
        "need_vblank_wait = mtk_atomic_commit_hw_locked(private, state, false,",
        "defer_cleanup = !skip_cleanup && need_vblank_wait &&",
        "if (drm_crtc_vblank_get(crtc) != 0)",
        "job->vblank_count[i] = drm_crtc_vblank_count(crtc);",
        "DDP_MUTEX_UNLOCK_NESTED(&mtk_crtc->lock, i, __func__, __LINE__);",
        "mutex_unlock(&private->commit.lock);",
        "mutex_unlock(&private->commit.lock);\n\n"
        "\tatomic_set_release(&private->nonblock_inflight, 0);",
        "if (wake_event) {",
        "drm_crtc_send_vblank_event(wake_crtc, wake_event);",
        "wake_up_all(&to_mtk_crtc(wake_crtc)->event_wq);",
        "queue_work(private->nonblock_cleanup_wq, &job->cleanup_work);",
        "drm_atomic_state_put(state);",
        "kfree(job);")),
    (DRIVER, "mtk_atomic_commit_nonblock", (
        "if (mtk_atomic_event_pending(state) ||",
        "atomic_cmpxchg(&private->nonblock_inflight, 0, 1) != 0) {",
        "\t\tdrm_atomic_helper_unprepare_planes(drm, state);\n\t\treturn -EBUSY;",
        "\t\tatomic_set_release(&private->nonblock_inflight, 0);\n"
        "\t\tdrm_atomic_helper_unprepare_planes(drm, state);\n\t\treturn -ENOMEM;",
        "ret = drm_atomic_helper_swap_state(state, true);",
        "\t\tkfree(job);\n\t\tatomic_set_release(&private->nonblock_inflight, 0);\n"
        "\t\tdrm_atomic_helper_unprepare_planes(drm, state);\n\t\treturn ret;",
        "if (wake_only && private->crtc[0]) {",
        "__pm_stay_awake(mtk_crtc->wk_lock);",
        "job->wake_only = wake_only;",
        "kthread_init_work(&job->work, mtk_atomic_nonblock_work);",
        "drm_atomic_state_get(state);",
        "if (wake_only)\n\t\tatomic_set_release(&private->nonblock_inflight, 2);",
        "kthread_queue_work(private->nonblock_worker, &job->work);")),
    (DRIVER, "mtk_atomic_commit", (
        "standard_kms = mtk_atomic_is_standard_kms(state);",
        "if (async && standard_kms && private->nonblock_worker) {",
        "wake_only = mtk_atomic_nonblock_wake_only(state);",
        "if (wake_only || mtk_atomic_nonblock_ready(state)) {",
        "return mtk_atomic_commit_nonblock(drm, state, wake_only);",
        "\tif (standard_kms) {\n\t\tret = mtk_atomic_wait_for_fences(drm, state, true);",
        "\tif (standard_kms)\n\t\tmtk_atomic_wait_for_events(state);",
        "drm_atomic_helper_unprepare_planes(drm, state);",
        "kthread_flush_worker(private->nonblock_worker);",
        "if (drm_atomic_crtc_needs_modeset(new_cs) ||",
        "to_mtk_crtc_state(new_cs)->doze_changed)",
        "flush_workqueue(private->nonblock_cleanup_wq);",
        "mtk_atomic_wait_for_events(state);")),
    (DRIVER, "mtk_drm_sys_suspend", (
        "if (private->nonblock_worker)",
        "kthread_flush_worker(private->nonblock_worker);",
        "if (private->nonblock_cleanup_wq)",
        "flush_workqueue(private->nonblock_cleanup_wq);",
        "wake_state |= mtk_crtc->wk_lock->active;")),
    (DRIVER, "mtk_drm_shutdown", (
        "if (private->nonblock_worker)",
        "kthread_flush_worker(private->nonblock_worker);",
        "if (private->nonblock_cleanup_wq)",
        "flush_workqueue(private->nonblock_cleanup_wq);")),
    (DRIVER, "mtk_drm_unbind", (
        "if (private->nonblock_worker)",
        "kthread_flush_worker(private->nonblock_worker);",
        "if (private->nonblock_cleanup_wq)",
        "flush_workqueue(private->nonblock_cleanup_wq);")),
    (DEBUG, "mtk_drm_set_conn_backlight_level", (
        "mtk_crtc = READ_ONCE(mtk_dsi->ddp_comp.mtk_crtc);",
        "if (mtk_drm_try_defer_backlight(priv, mtk_crtc, level)) {",
        "drm_connector_put(conn);",
        "mutex_lock(&priv->commit.lock);",
        "ret = mtk_drm_setbacklight_commit_locked(crtc, level);")),
    (CRTC, "mtk_drm_try_defer_backlight", (
        "mtk_crtc != to_mtk_crtc(private->crtc[0])",
        "atomic_read(&private->nonblock_inflight) != 2",
        "atomic_set(&mtk_crtc->pending_bl_level, encoded);",
        "smp_mb();",
        "if (atomic_read(&private->nonblock_inflight) == 2)",
        "return atomic_cmpxchg(&mtk_crtc->pending_bl_level, encoded, 0) != encoded;")),
    (CRTC, "mtk_drm_flush_pending_backlight_locked", (
        "smp_mb();",
        "pending = atomic_xchg(&mtk_crtc->pending_bl_level, 0);",
        "if (pending > 0)",
        "__mtk_drm_setbacklight_locked(crtc, (unsigned int)(pending - 1));")),
    (CRTC, "mtk_drm_setbacklight", (
        "if (mtk_drm_try_defer_backlight(private, mtk_crtc, level))",
        "return mtk_drm_setbacklight_commit_locked(crtc, level);")),
    (CRTC, "mtk_drm_setbacklight_commit_locked", (
        "atomic_set(&mtk_crtc->pending_bl_level, 0);",
        "ret = __mtk_drm_setbacklight_locked(crtc, level);")),
    (CRTC, "mtk_crtc_set_status", (
        "WRITE_ONCE(mtk_crtc->enabled, status);")),
    (DRIVER, "mtk_atomic_commit_hw_locked", (
        "if (wait_fences)\n\t\tmtk_atomic_wait_for_fences(drm, state, false);",
        "if (!std_kms_wake_only &&",
        "need_vblank_wait = true;")),
    (DRIVER, "mtk_atomic_complete_locked", (
        "need_vblank_wait = mtk_atomic_commit_hw_locked(private, state,",
        "drm_atomic_helper_wait_for_vblanks(drm, state);")),
    (DRIVER, "mtk_atomic_complete", (
        "mtk_atomic_complete_locked(private, state, true);",)),
    (DRIVER, "mtk_drm_probe", (
        "kthread_create_worker(0, \"mtk_drm_commit\");",
        "sched_set_fifo_low(worker->task);",
        "wake_up_process(worker->task);",
        "private->nonblock_worker = worker;",
        "atomic_set(&private->nonblock_inflight, 0);",
        "alloc_workqueue(\"mtk_drm_cleanup\", WQ_UNBOUND, 1);",
        "err_wq:\n\tif (private->nonblock_worker) {\n"
        "\t\tkthread_destroy_worker(private->nonblock_worker);\n"
        "\t\tprivate->nonblock_worker = NULL;\n\t}\n"
        "\tif (private->nonblock_cleanup_wq) {\n"
        "\t\tdestroy_workqueue(private->nonblock_cleanup_wq);\n"
        "\t\tprivate->nonblock_cleanup_wq = NULL;\n\t}\n\treturn ret;")),
    (DRIVER, "mtk_drm_remove", (
        "kthread_destroy_worker(private->nonblock_worker);",
        "private->nonblock_worker = NULL;",
        "destroy_workqueue(private->nonblock_cleanup_wq);",
        "private->nonblock_cleanup_wq = NULL;")),
    (PLANE, "mtk_plane_init", (
        "modifiers = mtk_plane_modifiers_afbc;",
        "drm_universal_plane_init(dev, &plane->base, possible_crtcs,",
        "mtk_plane_attach_property(plane);",
        "drm_plane_create_zpos_immutable_property(&plane->base, zpos);",
        "drm_plane_create_alpha_property(&plane->base);",
        "drm_plane_create_blend_mode_property(&plane->base,",
        "MTK_DRM_STD_KMS_BLEND_MODES);",
        "drm_plane_create_color_properties(",
        "drm_plane_create_rotation_property(")),
    (PLANE, "mtk_plane_afbc_format_supported", (
        "case DRM_FORMAT_ABGR8888:",
        "case DRM_FORMAT_XBGR8888:",
        "case DRM_FORMAT_ABGR2101010:",
        "return false;")),
    (PLANE, "mtk_plane_format_mod_supported", (
        "if (format == DRM_FORMAT_YVYU || format == DRM_FORMAT_VYUY)",
        "if (((modifier >> 56) == DRM_FORMAT_MOD_VENDOR_NONE ||",
        "(modifier >> 56) == 0x0aULL) &&",
        "if (modifier == MTK_AFBC_32X8_MOD)",
        "mtk_plane_supports_afbc(plane)",
        "mtk_plane_afbc_format_supported(format);")),
    (PLANE, "mtk_plane_reset", (
        "__drm_atomic_helper_plane_reset(plane, &state->base);",)),
    (PLANE, "mtk_plane_duplicate_state", (
        "memcpy(state->prop_val, old_state->prop_val, sizeof(state->prop_val));",
        "state->pending = old_state->pending;",
        "if (old_state->base.crtc &&",
        "mtk_crtc_is_standard_kms(old_state->base.crtc))",
        "memset(&state->comp_state, 0, sizeof(state->comp_state));",
        "state->comp_state = old_state->comp_state;")),
    (PLANE, "mtk_plane_modifier_is_afbc", (
        "if (modifier == DRM_FORMAT_MOD_LINEAR ||",
        "modifier == DRM_FORMAT_MOD_INVALID)",
        "return false;",
        "return fourcc_mod_is_vendor(modifier, ARM) &&",
        "((modifier >> 52) & 0xfULL) == DRM_FORMAT_MOD_ARM_TYPE_AFBC;")),
    (PLANE, "mtk_plane_opaque_format", (
        "case DRM_FORMAT_ARGB8888:", "return DRM_FORMAT_XRGB8888;",
        "case DRM_FORMAT_ABGR8888:", "return DRM_FORMAT_XBGR8888;",
        "case DRM_FORMAT_RGBA8888:", "return DRM_FORMAT_RGBX8888;",
        "case DRM_FORMAT_BGRA8888:", "return DRM_FORMAT_BGRX8888;")),
    (PLANE, "mtk_plane_apply_standard_blending", (
        "state->pending.modifier = MTK_FMT_NONE;",
        "state->pending.prop_val[PLANE_PROP_PLANE_ALPHA] = base->alpha >> 8;",
        "state->pending.prop_val[PLANE_PROP_ALPHA_CON] = 0x1;",
        "if (base->pixel_blend_mode == DRM_MODE_BLEND_PREMULTI &&",
        "(!base->fb || !base->fb->format || base->fb->format->has_alpha))",
        "state->pending.modifier |= (uint64_t)MTK_FMT_PREMULTIPLIED;",
        "state->pending.modifier &= ~(uint64_t)MTK_FMT_PREMULTIPLIED;",
        "if (base->pixel_blend_mode == DRM_MODE_BLEND_PIXEL_NONE) {",
        "mtk_plane_opaque_format(state->pending.format);",
        "state->pending.prop_val[PLANE_PROP_ALPHA_CON] = 0x0;")),
    (PLANE, "mtk_plane_atomic_update", (
        "standard_kms = mtk_crtc_is_standard_kms(crtc);",
        "if (!(state->pending.mml_mode == MML_MODE_RACING && mtk_crtc->is_mml)) {\n\t\tmtk_plane_apply_standard_blending(plane->state, state);",
        "state->pending.addr += fb->offsets[0];",
        "if (standard_kms || fb->modifier == MTK_AFBC_32X8_MOD) {",
        "state->pending.prop_val[PLANE_PROP_COMPRESS] = 1;",
        "ALIGN(fb->height, 16);",
        "state->pending.prop_val[PLANE_PROP_COMPRESS] = 0;",
        "state->pending.prop_val[PLANE_PROP_VPITCH] = 0;",
        "mtk_plane_std_dataspace(plane->state->color_encoding,")),
    (PLANE, "mtk_plane_atomic_check", (
        "if (mtk_plane_modifier_is_afbc(fb->modifier)) {",
        "unsigned int bpp = mtk_drm_format_plane_cpp(fb->format->format, 0);",
        "if (!bpp || !fb->pitches[0] ||\n\t\t    (fb->pitches[0] % (32U * bpp)) != 0U) {",
        "plane->base.id, fb->pitches[0], 32U * bpp,",
        "return -EINVAL;",
        "if (mtk_crtc_state_is_standard_kms(new_state->crtc, crtc_state)) {",
        "if (to_crtc_plane_index(plane->index) >=\n\t\t    PRIMARY_OVL_PHY_LAYER_NR) {",
        "DDPDBG(\"plane %u: index %u exceeds %ld hardware OVL layers in standard KMS mode\\n\",",
        "\t\t\t       PRIMARY_OVL_PHY_LAYER_NR);\n\t\t\treturn -EINVAL;",
        "if (fb->modifier == MTK_AFBC_32X8_MOD) {",
        "mtk_plane_afbc_min_size(fb->width, fb->height,",
        "MTK_DRM_STD_KMS_RSZ_MIN_SCALE,",
        "return drm_atomic_helper_check_plane_state(\n\t\t\tnew_state, crtc_state, DRM_PLANE_NO_SCALING,")),
    (OVL, "mtk_ovl_layer_config", (
        "unsigned int const_bld = 0;",
        "state->base.pixel_blend_mode == DRM_MODE_BLEND_PIXEL_NONE ||",
        "!state->base.fb->format->has_alpha",
        "const_bld = OVL_CONST_BLEND;",
        "comp->regs_pa + DISP_REG_OVL_EL_PITCH(id),\n\t\t\t       const_bld, OVL_CONST_BLEND);",
        "comp->regs_pa + DISP_REG_OVL_PITCH(lye_idx),\n\t\t\t       const_bld, OVL_CONST_BLEND);")),
    (GEM, "mtk_drm_dmabuf_is_secure", (
        "\"mtk_svp_page-uncached\"",
        "\"mtk_prot_region\"",
        "if (!dmabuf || !dmabuf->exp_name)",
        "if (!strcmp(dmabuf->exp_name, sec_heaps[i]))")),
    (GEM, "mtk_gem_prime_import_sg_table", (
        "mtk_gem->sec = mtk_drm_dmabuf_is_secure(attach->dmabuf);",)),
    (LAYERING_RULE, "calc_clip_x", (
        "unsigned int tile_w = 32;",)),
    (LAYERING_RULE, "calc_clip_y", (
        "unsigned int tile_h = 8;",)),
    (FB, "mtk_drm_fb_afbc_size", (
        "tiles_y = (u64)ALIGN(height, 16U) / 8ULL;",
        "hdr_bytes = ALIGN(tiles * 16ULL, 1024ULL);",
        "body_bytes = tiles * 32ULL * 8ULL * (u64)bpp;")),
    (FB, "mtk_drm_mode_fb_create", (
        "if (((cmd->modifier[0] >> 56) == DRM_FORMAT_MOD_VENDOR_NONE ||",
        "(cmd->modifier[0] >> 56) == 0x0aULL) &&",
        "(cmd->modifier[0] & MTK_FMT_SECURE))",
        "if (cmd->modifier[0] == MTK_AFBC_32X8_MOD) {",
        "cmd->offsets[0] != 0 ||",
        "mtk_drm_fb_afbc_size(width, height, cmd->pitches[0],")),
    (OVL, "_ovl_common_config", (
        "!pending->prop_val[PLANE_PROP_COMPRESS] &&",
        "dst_w > 0 && dst_h > 0 &&",
        "state->base.rotation != DRM_MODE_ROTATE_0) {")),
    (OVL, "compr_l_config_AFBC_V1_2", (
        "unsigned int lx_2nd_subbuf = 0;",
        "if (!src_w || !src_h) {",
        "pending->enable = false;",
        "return 0;",
        "src_y_align = (src_y / tile_h) * tile_h;",
        "src_y_end_align = (1 + (src_y + src_h - 1) / tile_h) * tile_h - 1;",
        "src_h_align = src_y_end_align - src_y_align + 1;",
        "REG_FLD_VAL((L_PITCH_MSB_FLD_2ND_SUBBUF), (lx_2nd_subbuf))",
        "lx_src_size = (src_h_align << 16) | src_w_align;",
        "REG_FLD_VAL(OVL_L_CLIP_FLD_TOP,",
        "REG_FLD_VAL(OVL_L_CLIP_FLD_BOTTOM,")),
    (OVL, "mtk_disp_ovl_set_irq_affinity", (
        "static const unsigned int cpus[] = { 4, 3, 1 };",
        "cpus_read_lock();",
        "if (cpu < nr_cpu_ids && cpu_online(cpu) &&",
        "irq_set_affinity(irq, cpumask_of(cpu)) == 0)",
        "cpus_read_unlock();")),
    (OVL, "mtk_disp_ovl_resume", (
        "if (priv && priv->irq_pinned)",
        "mtk_disp_ovl_set_irq_affinity(priv->irq);")),
    (OVL, "mtk_disp_ovl_probe", (
        "priv->irq = irq;",
        "priv->irq_pinned = comp_id == DDP_COMPONENT_OVL0 ||",
        "comp_id == DDP_COMPONENT_OVL0_2L;",
        "if (priv->irq_pinned)",
        "mtk_disp_ovl_set_irq_affinity(priv->irq);")),
    (RDMA, "mtk_disp_rdma_set_irq_affinity", (
        "static const unsigned int cpus[] = { 4, 3, 1 };",
        "cpus_read_lock();",
        "if (cpu < nr_cpu_ids && cpu_online(cpu) &&",
        "irq_set_affinity(irq, cpumask_of(cpu)) == 0)",
        "cpus_read_unlock();")),
    (RDMA, "mtk_disp_rdma_resume", (
        "mtk_disp_rdma_set_irq_affinity(priv->irq);",)),
    (RDMA, "mtk_disp_rdma_probe", (
        "priv->irq = irq;",
        "mtk_disp_rdma_set_irq_affinity(priv->irq);")),
    (DDP, "mtk_ddp_set_irq_affinity", (
        "static const unsigned int cpus[] = { 4, 3, 1 };",
        "cpus_read_lock();",
        "if (cpu < nr_cpu_ids && cpu_online(cpu) &&",
        "irq_set_affinity(irq, cpumask_of(cpu)) == 0)",
        "cpus_read_unlock();")),
    (DDP, "mtk_ddp_resume", (
        "mtk_ddp_set_irq_affinity(ddp->irq);",)),
    (DDP, "mtk_ddp_probe", (
        "ddp->irq = irq;",
        "mtk_ddp_set_irq_affinity(ddp->irq);")),
    (DSI, "mtk_dsi_set_irq_affinity", (
        "static const unsigned int cpus[] = { 4, 3, 1 };",
        "cpus_read_lock();",
        "if (cpu < nr_cpu_ids && cpu_online(cpu) &&",
        "irq_set_affinity(irq, cpumask_of(cpu)) == 0)",
        "cpus_read_unlock();")),
    (DSI, "mtk_dsi_resume", (
        "mtk_dsi_set_irq_affinity(dsi->irq_num);",)),
    (DSI, "mtk_dsi_probe", (
        "dsi->irq_num = irq_num;",
        "mtk_dsi_set_irq_affinity(dsi->irq_num);")),
    (OVL, "mtk_ovl_layer_config", (
        "con |= CON_HORI_FLIP;",
        "con |= CON_VERTICAL_FLIP;")),
    (LOWPOWER, "mtk_drm_vdo_mode_enter_idle", (
        "bool standard_kms = mtk_crtc_is_standard_kms(crtc);",
        "if (!standard_kms &&",
        "bool vfp_applied = false;",
        "if (!standard_kms)\n\t\t\tmtk_ddp_comp_io_cmd(comp, handle, DSI_VFP_IDLE_MODE,\n\t\t\t\t\t    &vfp_applied);",
        "mtk_crtc->idlemgr->idlemgr_ctx->vfp_idle_applied =",
        "vfp_applied;")),
    (LOWPOWER, "mtk_drm_vdo_mode_leave_idle", (
        "mtk_crtc->idlemgr->idlemgr_ctx->vfp_idle_applied)",
        "DSI_VFP_DEFAULT_MODE,",
        "mtk_crtc->idlemgr->idlemgr_ctx->vfp_idle_applied =",
        "false;",
        "cmdq_pkt_flush_threaded(vfp_handle,")),
    (DSI, "mtk_dsi_mode_change_index", (
        "if (!mtk_crtc->avail_modes ||",
        "src_mode_idx >= mtk_crtc->avail_modes_num ||",
        "dst_mode_idx >= mtk_crtc->avail_modes_num)")),
    (DSI, "mtk_dsi_dy_fps_cmdq_cb", (
        "if (mtk_crtc->enabled && comp &&",)),
    (DSI, "mtk_dsi_vdo_timing_change", (
        "if (IS_ERR_OR_NULL(handle)) {",
        "cmdq_pkt_destroy(handle);",
        "\t\tdsi->vfp = t_vfp;",
        "\t\t\tdsi->slave_dsi->vfp = t_vfp;")),
    (DSI, "mtk_dsi_io_cmd", (
        "bool *applied = (bool *)params;",
        "vfp_lp_dyn > cur_vfp)",
        "if (applied)\n\t\t\t\t*applied = true;",
        "if (!mod_vfront_porch)\n\t\t\tbreak;")),
    (PMQOS, "mtk_disp_hrt_cond_change_cb", (
        "if (!mtk_crtc_is_standard_kms(dev_crtc)) {",)),
    (DRIVER, "mtk_atomic_disp_rsz_roi", (
        "if (mtk_crtc_is_standard_kms(crtc) &&",
        "state->lye_state.scn[0] == ONE_SCALING &&")),
    (PLANE, "mtk_plane_atomic_disable", (
        "if (old_plane_state && old_plane_state->crtc) {",
        "DDPINFO(\"%s, empty crtc state\\n\", __func__);",
        "mtk_drm_crtc_plane_disable(old_plane_state->crtc, plane, state);")),
    (CRTC, "mtk_crtc_is_standard_kms", (
        "if (IS_ERR_OR_NULL(crtc))",
        "return false;",
        "return mtk_crtc_state_is_standard_kms(crtc, crtc->state);")),
    (CRTC, "mtk_crtc_state_is_standard_kms", (
        "if (IS_ERR_OR_NULL(crtc))",
        "if (drm_crtc_index(crtc) != 0 || mtk_crtc->is_dual_pipe)",
        "return false;",
        "return !mtk_crtc_state_has_hwc_metadata(crtc, crtc_state);")),
    (CRTC, "mtk_crtc_state_has_hwc_metadata", (
        "\tif (IS_ERR_OR_NULL(crtc) || IS_ERR_OR_NULL(crtc->dev))\n\t\treturn true;",
        "\tpriv = crtc->dev->dev_private;\n\tif (IS_ERR_OR_NULL(priv))\n\t\treturn true;",
        "\tif (mtk_drm_hwc_session_active(priv))\n\t\treturn true;",
        "\tif (IS_ERR_OR_NULL(crtc_state))\n\t\treturn true;",
        "return mtk_crtc_state_hwc_props(to_mtk_crtc_state(crtc_state));")),
    (CRTC, "mtk_drm_hwc_session_active", (
        "\treturn priv && (smp_load_acquire(&priv->mtk_hwc_file) != NULL ||\n"
        "\t\t\t!list_empty(&priv->lyeblob_head));",)),
    (CRTC, "mtk_crtc_state_hwc_props", (
        "for (i = 0; i < ARRAY_SIZE(mtk_crtc_hwc_props); i++)",
        "if (state->prop_val[mtk_crtc_hwc_props[i]])",
        "return true;",
        "return false;")),
    (CRTC, "mtk_crtc_drop_hwc_lyeblobs_locked", (
        "if (IS_ERR_OR_NULL(crtc) || IS_ERR_OR_NULL(crtc->dev))",
        "mtk_drm = crtc->dev->dev_private;",
        "lockdep_assert_held(&mtk_drm->lyeblob_list_mutex);",
        "list_for_each_entry_safe(lyeblob_ids, next, &mtk_drm->lyeblob_head,",
        "bool unlinked = lyeblob_ids->ddp_blob_id != 0;",
        "lyeblob_ids->ref_cnt = 0;",
        "mtk_crtc_free_lyeblob_ids(crtc, lyeblob_ids);",
        "mtk_crtc_free_ddpblob_ids(crtc, lyeblob_ids);",
        "\t\tif (!unlinked) {\n\t\t\tlist_del(&lyeblob_ids->list);\n\t\t\tkfree(lyeblob_ids);\n\t\t}")),
    (CRTC, "mtk_crtc_arm_std_kms_vblank", (
        "spin_lock_irqsave(&crtc->dev->event_lock, flags);",
        "\tif (mtk_crtc->event)\n\t\tmtk_crtc->pending_needs_vblank = true;",
        "spin_unlock_irqrestore(&crtc->dev->event_lock, flags);")),
    (CRTC, "mtk_crtc_std_kms_ovl", (
        "BUILD_BUG_ON(PRIMARY_OVL_PHY_LAYER_NR > OVL_LAYER_NR);",
        "comp = mtk_crtc_get_comp(crtc, 0, 0);",
        "comp = mtk_crtc_get_comp(crtc, 0, 1);",
        "\tcomp = mtk_crtc_get_comp(crtc, 0, 0);\n\tif (!comp || mtk_ddp_comp_get_type(comp->id) != MTK_DISP_OVL)\n\t\treturn NULL;",
        "\t\tcomp = mtk_crtc_get_comp(crtc, 0, 1);\n\t\tif (!comp || mtk_ddp_comp_get_type(comp->id) != MTK_DISP_OVL)\n\t\t\treturn NULL;",
        "if (crtc_state && crtc_state->lye_state.scn[0] == ONE_SCALING)",
        "layer_num = 1;",
        "if (plane_index >= (unsigned int)layer_num) {",
        "plane_index -= (unsigned int)layer_num;",
        "if (layer_num <= 0)\n\t\treturn NULL;",
        "if (layer_num <= 0 || plane_index >= (unsigned int)layer_num)",
        "*ovl_idx = plane_index;")),
    (CRTC, "mtk_crtc_std_kms_check_rsz", (
        "if (!crtc_state->active)",
        "if (src_w < 5 || src_h < 5 ||",
        "src_w > (int)private->rsz_in_max[0] ||",
        "if (has_plane5)",
        "next_scn = ONE_SCALING;",
        "drm_atomic_add_affected_planes(state, crtc);")),
    (CRTC, "mtk_drm_crtc_atomic_check", (
        "if (mtk_crtc_state_is_standard_kms(crtc, crtc_state)) {",
        "crtc_state->ctm->length != sizeof(struct drm_color_ctm)",
        "ret = mtk_crtc_std_kms_check_rsz(crtc, state, crtc_state);")),
    (CRTC, "mtk_drm_crtc_create", (
        "if (pipe == 0 && priv->data->mmsys_id == MMSYS_MT6789)",
        "drm_crtc_enable_color_mgmt(&mtk_crtc->base, 0, true, 0);")),
    (CRTC, "mtk_crtc_gce_flush", (
        "if (mtk_crtc_is_standard_kms(crtc)) {",
        "if (!is_from_dal && crtc->state &&",
        "std_ctm.color_matrix[c * 4 + r] = (int32_t)v;",
        "mtk_crtc_dl_config_color_matrix(crtc, &std_ctm,")),
    (CRTC, "mtk_crtc_restore_plane_setting", (
        "if (mtk_crtc_is_standard_kms(crtc)) {",
        "comp = mtk_crtc_std_kms_ovl(crtc, i, &ovl_idx);",
        "mtk_ddp_comp_layer_off(comp, ovl_idx, 0,",
        "continue;")),
    (CRTC, "mtk_crtc_disable_plane_setting", (
        "mtk_crtc_is_standard_kms(&mtk_crtc->base) &&",
        "i < PRIMARY_OVL_PHY_LAYER_NR)) {",
        "plane_state->pending.prop_val[PLANE_PROP_COMPRESS] = 0;")),
    (CRTC, "mtk_drm_crtc_enable", (
        "if (!mtk_crtc_is_standard_kms(crtc))",
        "mtk_crtc_connect_addon_module(crtc);")),
    (CRTC, "mtk_crtc_std_kms_drop_comp_state", (
        "if (!plane_state->comp_state.comp_id)",
        "if (!mtk_crtc_is_standard_kms(crtc))",
        "plane_state->comp_state.comp_id = 0;",
        "plane_state->comp_state.lye_id = 0;",
        "plane_state->comp_state.ext_lye_id = 0;",
        "plane_state->comp_state.layer_caps = 0;")),
    (CRTC, "mtk_drm_crtc_plane_update", (
        "mtk_crtc_std_kms_drop_comp_state(crtc, plane_state);",
        "} else if (plane_state->comp_state.comp_id == 0 &&",
        "mtk_crtc_is_standard_kms(crtc)) {",
        "comp = mtk_crtc_std_kms_ovl(crtc, plane_index, &ovl_idx);",
        "mtk_ddp_comp_layer_config(comp, ovl_idx, plane_state,",
        "} else if (!plane_state->pending.enable && !need_skip &&",
        "   plane_state->comp_state.comp_id == 0 &&",
        "   mtk_crtc_is_standard_kms(crtc)) {",
        "mtk_ddp_comp_layer_off(comp, ovl_idx, 0, cmdq_handle);")),
    (CRTC, "mtk_drm_crtc_plane_disable", (
        "mtk_crtc_std_kms_drop_comp_state(crtc, plane_state);",
        "} else if (mtk_crtc_is_standard_kms(crtc)) {",
        "mtk_crtc_std_kms_ovl(crtc, plane_index, &ovl_idx);",
        "mtk_ddp_comp_layer_off(ovl, ovl_idx, 0,")),
    (CRTC, "mtk_mode_timing_equal", (
        "a->clock == b->clock &&",
        "a->hdisplay == b->hdisplay &&",
        "a->hsync_start == b->hsync_start &&",
        "a->hsync_end == b->hsync_end &&",
        "a->htotal == b->htotal &&",
        "a->vdisplay == b->vdisplay &&",
        "a->vsync_start == b->vsync_start &&",
        "a->vsync_end == b->vsync_end &&",
        "a->vtotal == b->vtotal &&",
        "a->flags == b->flags &&",
        "a->hskew == b->hskew;")),
    (CRTC, "mtk_crtc_can_seamless_vfp", (
        "if (mtk_crtc_is_frame_trigger_mode(crtc))",
        "panel_params = mtk_drm_get_lcm_ext_params(crtc);",
        "!panel_params || !panel_params->dyn_fps.switch_en ||",
        "panel_params->change_fps_by_vfp_send_cmd)",
        "old_mode->clock != new_mode->clock ||",
        "old_vfp > 0 && new_vfp > 0 && old_vfp != new_vfp &&")),
    (CRTC, "mtk_drm_crtc_avail_disp_mode", (
        "if (!mtk_crtc->avail_modes || !mtk_crtc->avail_modes_num)",
        "return NULL;")),
    (CRTC, "mtk_crtc_find_disp_mode_idx", (
        "if (!mtk_crtc->avail_modes)",
        "for (i = 0; i < mtk_crtc->avail_modes_num; i++) {",
        "if (mtk_mode_timing_equal(avail, mode))",
        "return UINT_MAX;")),
    (CRTC, "mtk_drm_crtc_duplicate_state", (
        "state->mode_idx_set = false;",
        "\t\tstruct mtk_drm_private *priv = NULL;\n\t\tbool hwc_active;",
        "\t\tif (!IS_ERR_OR_NULL(crtc->dev))\n\t\t\tpriv = crtc->dev->dev_private;",
        "\t\thwc_active = IS_ERR_OR_NULL(priv) ||\n"
        "\t\t\tmtk_drm_hwc_session_active(priv);",
        "\t\tif (hwc_active) {\n"
        "\t\t\tstate->prop_val[CRTC_PROP_DOZE_ACTIVE] =\n"
        "\t\t\t\told_state->prop_val[CRTC_PROP_DOZE_ACTIVE];\n"
        "\t\t\tstate->prop_val[CRTC_PROP_PRES_FENCE_IDX] =\n"
        "\t\t\t\told_state->prop_val[CRTC_PROP_PRES_FENCE_IDX];\n"
        "\t\t\tstate->prop_val[CRTC_PROP_PARTIAL_UPDATE_ENABLE] =\n"
        "\t\t\t\told_state->prop_val[CRTC_PROP_PARTIAL_UPDATE_ENABLE];\n"
        "\t\t}",
        "if (mtk_crtc->res_switch || mtk_crtc->skip_unnecessary_switch ||",
        "\t\t    !hwc_active)\n"
        "\t\t\tstate->prop_val[CRTC_PROP_DISP_MODE_IDX] =\n"
        "\t\t\t\told_state->prop_val[CRTC_PROP_DISP_MODE_IDX];")),
    (CRTC, "mtk_drm_crtc_set_property", (
        "if (i == CRTC_PROP_DISP_MODE_IDX)",
        "crtc_state->mode_idx_set = true;")),
    (CRTC, "mtk_drm_crtc_mode_check", (
        "standard_kms = mtk_crtc_state_is_standard_kms(crtc, new_state);",
        "seamless_vrefresh = standard_kms &&",
        "new_state->mode_changed && old_state->active &&",
        "new_state->active && !new_state->connectors_changed &&",
        "!new_state->active_changed &&",
        "old_state->mode.hdisplay == new_state->mode.hdisplay &&",
        "old_state->mode.vdisplay == new_state->mode.vdisplay &&",
        "drm_mode_vrefresh(&old_state->mode) !=",
        "drm_mode_vrefresh(&new_state->mode);",
        "if (new_state->mode_changed && standard_kms &&",
        "!new_mtk_state->mode_idx_set) {",
        "mtk_crtc_find_disp_mode_idx(crtc,",
        "new_mtk_state->prop_val[CRTC_PROP_DISP_MODE_IDX] = idx;",
        "if (!standard_kms) {",
        "if (seamless_vrefresh &&",
        "mtk_crtc_can_seamless_vfp(crtc, &old_state->mode, mode)) {",
        "new_state->mode_changed = false;")),
    (CRTC, "mtk_drm_crtc_atomic_begin", (
        "bool standard_kms = mtk_crtc_is_standard_kms(crtc);",
        "vblank_ret = drm_crtc_vblank_get(crtc);",
        "if (vblank_ret != 0 && !standard_kms)",
        "spin_lock_irqsave(&crtc->dev->event_lock, event_flags);",
        "if (vblank_ret != 0 && standard_kms) {",
        "drm_crtc_send_vblank_event(crtc, state->base.event);",
        "\t\t\tif (!mtk_crtc->event)\n\t\t\t\tmtk_crtc->event_has_vblank_ref = false;",
        "mtk_crtc->event_has_vblank_ref = vblank_ret == 0;",
        "spin_unlock_irqrestore(&crtc->dev->event_lock, event_flags);")),
    (CRTC, "mtk_crtc_retire_event_locked", (
        "WRITE_ONCE(mtk_crtc->event, NULL);",
        "drm_crtc_send_vblank_event(crtc, ev);",
        "if (mtk_crtc->event_has_vblank_ref) {",
        "drm_crtc_vblank_put(crtc);",
        "mtk_crtc->event_has_vblank_ref = false;")),
    (CRTC, "mtk_drm_crtc_on_vblank_handled", (
        "spin_lock_irqsave(&crtc->dev->event_lock, flags);",
        "mtk_crtc->std_kms_vblank_handled_time = vblank_ktime;",
        "if (mtk_crtc->std_kms_vblank_defer) {",
        "mtk_crtc->std_kms_vblank_defer = false;",
        "sent = mtk_crtc_retire_event_locked(mtk_crtc);",
        "wake_up_all(&mtk_crtc->event_wq);")),
    (CRTC, "mtk_crtc_clear_std_kms_vblank", (
        "spin_lock_irqsave(&crtc->dev->event_lock, flags);",
        "mtk_crtc->std_kms_vblank_handled_time = 0;",
        "if (mtk_crtc->std_kms_vblank_defer) {",
        "mtk_crtc->std_kms_vblank_defer = false;",
        "sent = mtk_crtc_retire_event_locked(mtk_crtc);",
        "wake_up_all(&mtk_crtc->event_wq);")),
    (CRTC, "mtk_drm_crtc_finish_cmdq_page_flip", (
        "if (!standard_kms || frame_trigger) {",
        "mtk_drm_crtc_finish_page_flip(mtk_crtc);",
        "READ_ONCE(mtk_crtc->enabled)",
        "READ_ONCE(crtc->dev->vblank[pipe].framedur_ns)",
        "mtk_crtc->std_kms_vblank_defer = true;",
        "sent = mtk_crtc_retire_event_locked(mtk_crtc);",
        "wake_up_all(&mtk_crtc->event_wq);")),
    (CRTC, "mtk_drm_crtc_disable", (
        "drm_crtc_vblank_off(crtc);",
        "mtk_crtc_clear_std_kms_vblank(crtc);")),
    (CRTC, "mtk_crtc_vblank_irq", (
        "if (drm_crtc_handle_vblank(&mtk_crtc->base))",
        "mtk_drm_crtc_on_vblank_handled(mtk_crtc, ktime);")),
    (CRTC, "mtk_drm_finish_page_flip", (
        "if (drm_crtc_handle_vblank(&mtk_crtc->base))",
        "mtk_drm_crtc_on_vblank_handled(mtk_crtc, ktime_get());")),
    (CRTC, "mtk_drm_crtc_finish_page_flip", (
        "spin_lock_irqsave(&crtc->dev->event_lock, flags);",
        "if (mtk_crtc->pending_needs_vblank) {",
        "mtk_crtc->pending_needs_vblank = false;",
        "ev = mtk_crtc->event;",
        "if (ev) {",
        "WRITE_ONCE(mtk_crtc->event, NULL);",
        "drm_crtc_send_vblank_event(crtc, ev);",
        "if (mtk_crtc->event_has_vblank_ref) {",
        "drm_crtc_vblank_put(crtc);",
        "mtk_crtc->event_has_vblank_ref = false;",
        "spin_unlock_irqrestore(&crtc->dev->event_lock, flags);",
        "wake_up_all(&mtk_crtc->event_wq);")),
    (CRTC, "mtk_crtc_flush_pending_event", (
        "spin_lock_irqsave(&crtc->dev->event_lock, flags);",
        "if (crtc_state && crtc_state->event) {",
        "ev = crtc_state->event;",
        "crtc_state->event = NULL;",
        "drm_crtc_send_vblank_event(crtc, ev);",
        "WRITE_ONCE(mtk_crtc->event, NULL);",
        "if (mtk_crtc->event_has_vblank_ref) {",
        "drm_crtc_vblank_put(crtc);",
        "mtk_crtc->pending_needs_vblank = false;",
        "spin_unlock_irqrestore(&crtc->dev->event_lock, flags);",
        "wake_up_all(&mtk_crtc->event_wq);")),
    (CRTC, "mtk_drm_crtc_wait_event_drain", (
        "if (!READ_ONCE(mtk_crtc->event))",
        "if (wait_event_timeout(mtk_crtc->event_wq,",
        "!READ_ONCE(mtk_crtc->event),",
        "msecs_to_jiffies(MTK_CRTC_EVENT_DRAIN_MS)) > 0)",
        "mtk_crtc_flush_pending_event(crtc, NULL);")),
    (CRTC, "mtk_drm_crtc_suspend", (
        "if (crtc->state && !crtc->state->active)",
        "mtk_crtc_flush_pending_event(crtc, crtc->state);")),
    (CRTC, "mtk_drm_crtc_atomic_flush", (
        "\tconst bool standard_kms = mtk_crtc_is_standard_kms(crtc);",
        "if (!standard_kms) {",
        "spin_lock_irqsave(&crtc->dev->event_lock, flush_flags);",
        "\t\tif (mtk_crtc->event)\n\t\t\tmtk_crtc->pending_needs_vblank = true;",
        "spin_unlock_irqrestore(&crtc->dev->event_lock, flush_flags);",
        "\t\tmtk_crtc_flush_pending_event(crtc, crtc_state);\n\t\treturn;",
        "if (crtc->state->color_mgmt_changed && crtc->state->gamma_lut)",
        "bool armed = false;",
        "\tarmed = true;\n\tif (standard_kms)\n\t\tmtk_crtc_arm_std_kms_vblank(crtc);",
        "if (!armed && standard_kms)",
        "mtk_crtc_flush_pending_event(crtc, crtc_state);")),
    (CRTC, "mtk_crtc_std_kms_frame_weight", (
        "i < mtk_crtc->layer_nr && i < PRIMARY_OVL_PHY_LAYER_NR;",
        "if (plane->state && plane->state->visible)",
        "return active * 100;")),
    (CRTC, "mtk_crtc_update_ddp_state", (
        "\tbool standard_kms;",
        "\tmutex_lock(&mtk_drm->lyeblob_list_mutex);\n"
        "\tstandard_kms = mtk_crtc_is_standard_kms(crtc);\n"
        "\tprop_lye_idx = crtc_state->prop_val[CRTC_PROP_LYE_IDX];",
        "\t\tif (standard_kms)\n\t\t\tbreak;",
        "pan_disp_frame_weight =",
        "mtk_crtc_std_kms_frame_weight(crtc);",
        "if (!standard_kms &&",
        "WARN_ON(invalid_commit_count);",
        "bool resumed = old_crtc_state &&",
        "resumed ? NONE",
        "_mtk_crtc_lye_addon_module_disconnect(",
        "_mtk_crtc_lye_addon_module_connect(",
        "mtk_ddp_comp_layer_off(comp0, 1, 0, cmdq_handle);")),
)

ORDERED = (
    (DRIVER, "mtk_atomic_commit",
     ("drm_atomic_helper_prepare_planes(drm, state)",
      "return mtk_atomic_commit_nonblock(drm, state, wake_only);",
      "mtk_atomic_wait_for_fences(drm, state, true)",
      "kthread_flush_worker(private->nonblock_worker)",
      "flush_workqueue(private->nonblock_cleanup_wq)",
      "mtk_atomic_wait_for_events(state)",
      "mutex_lock(&private->commit.lock)",
      "DDP_MUTEX_LOCK_NESTED(&mtk_crtc->lock")),
    (DRIVER, "mtk_atomic_nonblock_cleanup_work",
     ("wait_event_timeout(drm->vblank[i].queue,",
      "drm_crtc_vblank_put(crtc);",
      "drm_atomic_helper_cleanup_planes(drm, state);",
      "drm_atomic_state_put(state);",
      "kfree(job);")),
    (DRIVER, "mtk_atomic_nonblock_work",
     ("drm_atomic_helper_wait_for_fences(drm, state, false)",
      "mtk_atomic_wait_for_events(state)",
      "mutex_lock(&private->commit.lock)",
      "DDP_MUTEX_LOCK_NESTED(&mtk_crtc->lock",
      "mtk_atomic_commit_hw_locked(private, state, false,",
      "job->vblank_count[i] = drm_crtc_vblank_count(crtc);",
      "mutex_unlock(&private->commit.lock)",
      "atomic_set_release(&private->nonblock_inflight, 0);",
      "queue_work(private->nonblock_cleanup_wq, &job->cleanup_work);",
      "drm_atomic_state_put(state)")),
    (DRIVER, "mtk_atomic_commit_nonblock",
     ("if (mtk_atomic_event_pending(state) ||",
      "atomic_cmpxchg(&private->nonblock_inflight, 0, 1) != 0) {",
      "return -EBUSY;",
      "job = kzalloc(sizeof(*job), GFP_KERNEL);",
      "return -ENOMEM;",
      "drm_atomic_helper_swap_state(state, true)",
      "drm_atomic_state_get(state);",
      "kthread_queue_work(private->nonblock_worker, &job->work)")),
    (DRIVER, "mtk_drm_probe",
     ("kthread_create_worker(0, \"mtk_drm_commit\");",
      "sched_set_fifo_low(worker->task);",
      "wake_up_process(worker->task);",
      "private->nonblock_worker = worker;")),
    (OVL, "compr_l_config_AFBC_V1_2",
     ("if (!src_w || !src_h) {",
      "pending->enable = false;",
      "(src_x + src_w - 1) / tile_w",
      "(src_y + src_h - 1) / tile_h")),
    (DRIVER, "mtk_drm_remove",
     ("drm_dev_unregister(drm);",
      "kthread_destroy_worker(private->nonblock_worker);",
      "destroy_workqueue(private->nonblock_cleanup_wq);",
      "mtk_drm_kms_deinit(drm);",
      "drm_dev_put(drm);")),
    (DRIVER, "mtk_drm_unbind",
     ("drm_dev_unregister(private->drm);",
      "kthread_flush_worker(private->nonblock_worker);",
      "flush_workqueue(private->nonblock_cleanup_wq);",
      "drm_dev_put(private->drm);")),
    (DRIVER, "mtk_drm_shutdown",
     ("drm_atomic_helper_shutdown(drm);",
      "kthread_flush_worker(private->nonblock_worker);",
      "flush_workqueue(private->nonblock_cleanup_wq);")),
    (PLANE, "mtk_plane_init",
     ("drm_universal_plane_init(dev, &plane->base, possible_crtcs,",
      "mtk_plane_attach_property(plane);",
      "drm_plane_create_zpos_immutable_property(&plane->base, zpos);",
      "drm_plane_create_alpha_property(&plane->base);",
      "drm_plane_create_blend_mode_property(&plane->base,")),
    (PLANE, "mtk_plane_atomic_update",
     ("for (i = 0; i < PLANE_PROP_MAX; i++)\n\t\tstate->pending.prop_val[i] = state->prop_val[i];",
      "mtk_plane_apply_standard_blending(plane->state, state);",
      "if (fb->modifier != MTK_AFBC_32X8_MOD && state->pending.addr)",
      "mtk_plane_std_dataspace(plane->state->color_encoding,")),
    (CRTC, "mtk_drm_crtc_atomic_begin",
     ("vblank_ret = drm_crtc_vblank_get(crtc);",
      "spin_lock_irqsave(&crtc->dev->event_lock, event_flags);",
      "mtk_crtc->event = state->base.event;",
      "state->base.event = NULL;",
      "spin_unlock_irqrestore(&crtc->dev->event_lock, event_flags);")),
    (CRTC, "mtk_drm_crtc_atomic_flush",
     ("const bool standard_kms = mtk_crtc_is_standard_kms(crtc);",
      "bool armed = false;",
      "if (!standard_kms) {",
      "mtk_crtc_gce_flush(crtc, ddp_cmdq_cb, cb_data, cmdq_handle)",
      "armed = true;",
      "mtk_crtc_arm_std_kms_vblank(crtc);",
      "if (!armed && standard_kms)\n\t\tmtk_crtc_flush_pending_event(crtc, crtc_state);")),
    (CRTC, "mtk_drm_crtc_duplicate_state",
     ("hwc_active = IS_ERR_OR_NULL(priv) ||",
      "if (hwc_active) {",
      "state->prop_val[CRTC_PROP_PARTIAL_UPDATE_ENABLE] =",
      "    !hwc_active)",
      "state->prop_val[CRTC_PROP_DISP_MODE_IDX] =")),
    (CRTC, "mtk_crtc_update_ddp_state",
     ("mutex_lock(&mtk_drm->lyeblob_list_mutex);",
      "standard_kms = mtk_crtc_is_standard_kms(crtc);",
      "prop_lye_idx = crtc_state->prop_val[CRTC_PROP_LYE_IDX];",
      "list_for_each_entry_safe(lyeblob_ids, next, &mtk_drm->lyeblob_head,",
      "mutex_unlock(&mtk_drm->lyeblob_list_mutex);")),
    (DRIVER, "mtk_drm_mark_hwc_session_locked",
     ("if (!drm_is_primary_client(file_priv))",
      "private = dev->dev_private;",
      "lockdep_assert_held(&private->lyeblob_list_mutex);",
      "smp_store_release(&private->mtk_hwc_file, file_priv);",
      "if (claimed)")),
    (DRIVER, "mtk_drm_postclose",
     ("mutex_lock(&private->lyeblob_list_mutex);",
      "if (private->mtk_hwc_file == file_priv) {",
      "mtk_crtc_drop_hwc_lyeblobs_locked(private->crtc[0]);",
      "smp_store_release(&private->mtk_hwc_file, NULL);",
      "mutex_unlock(&private->lyeblob_list_mutex);",
      "if (released)",
      "drm_for_each_crtc(crtc, dev) {")),
    (LAYERING, "mtk_layering_rule_ioctl",
     ("if (!drm_is_primary_client(file_priv))",
      "return -EACCES;",
      "memset(disp_info_user->disp_caps, 0,",
      "ret = layering_rule_start(disp_info_user, 0, dev, file_priv);")),
    (LAYERING, "lye_add_blob_ids",
     ("bool primary = !IS_ERR_OR_NULL(file_priv) &&",
      "bool master = primary && drm_is_current_master(file_priv);",
      "mutex_lock(&mtk_drm->lyeblob_list_mutex);",
      "list_add_tail(&lyeblob_ids->list, &mtk_drm->lyeblob_head);",
      "mtk_drm_mark_hwc_session_locked(drm_dev, file_priv, master);",
      "mutex_unlock(&mtk_drm->lyeblob_list_mutex);")),
    (CRTC, "mtk_drm_crtc_mode_check",
     ("standard_kms = mtk_crtc_state_is_standard_kms(crtc, new_state);",
      "seamless_vrefresh = standard_kms &&",
      "mtk_crtc_find_disp_mode_idx(crtc,",
      "new_mtk_state->prop_val[CRTC_PROP_DISP_MODE_IDX] = idx;",
      "mtk_drm_crtc_avail_disp_mode(crtc,",
      "copy_drm_disp_mode(mode, &new_state->adjusted_mode);",
      "if (seamless_vrefresh &&",
      "mtk_crtc_can_seamless_vfp(crtc, &old_state->mode, mode)) {",
      "new_state->mode_changed = false;")),
    (LOWPOWER, "mtk_drm_vdo_mode_leave_idle",
     ("mtk_disp_mutex_inten_enable_cmdq(mtk_crtc->mutex[0], handle);",
      "IRQ_LEVEL_NORMAL",
      "cmdq_pkt_flush_threaded(vfp_handle,",
      "cmdq_pkt_destroy(vfp_handle);\n\t\t\telse\n\t\t\t\tmtk_crtc->idlemgr->idlemgr_ctx->vfp_idle_applied =")),
    (CRTC, "_ddp_cmdq_cb",
     ("early_flip = (id == 0) && cb_data->standard_kms &&",
      "if (early_flip)",
      "DDP_MUTEX_LOCK(&mtk_crtc->lock, __func__, __LINE__);",
      "if (priv->power_state && cb_data->misc == mtk_crtc->ddp_mode)",
      "if (cb_data->wb_enable && mtk_crtc->wb_enable == true) {",
      "DDP_MUTEX_UNLOCK(&mtk_crtc->lock, __func__, __LINE__);",
      "if (!early_flip)")),
    (DRIVER, "mtk_atomic_commit_hw_locked",
     ("bool std_kms_wake_only = false;",
      "mtk_drm_crtc_flush_pending_event(crtc, new_crtc_state);")),
    (DRIVER, "mtk_atomic_commit_nonblock",
     ("ret = drm_atomic_helper_swap_state(state, true);",
      "if (wake_only && private->crtc[0]) {",
      "__pm_stay_awake(mtk_crtc->wk_lock);",
      "job->wake_only = wake_only;",
      "kthread_queue_work(private->nonblock_worker, &job->work);")),
    (DRIVER, "mtk_atomic_nonblock_work",
     ("wake_event = new_cs->event;",
      "new_cs->event = NULL;",
      "mtk_atomic_commit_hw_locked(private, state, false,",
      "if (job->wake_only && private->crtc[0] && (crtc_mask & 0x1)) {",
      "atomic_set_release(&private->nonblock_inflight, 3);",
      "mtk_drm_flush_pending_backlight_locked(private->crtc[0]);",
      "mutex_unlock(&private->commit.lock);",
      "atomic_set_release(&private->nonblock_inflight, 0);",
      "drm_crtc_send_vblank_event(wake_crtc, wake_event);",
      "drm_atomic_state_put(state);")),
    (DRIVER, "mtk_drm_sys_suspend",
     ("if (private->nonblock_worker)",
      "kthread_flush_worker(private->nonblock_worker);",
      "if (private->nonblock_cleanup_wq)",
      "flush_workqueue(private->nonblock_cleanup_wq);",
      "wake_state |= mtk_crtc->wk_lock->active;")),
    (DEBUG, "mtk_drm_set_conn_backlight_level",
     ("mtk_crtc = READ_ONCE(mtk_dsi->ddp_comp.mtk_crtc);",
      "if (mtk_drm_try_defer_backlight(priv, mtk_crtc, level)) {",
      "drm_connector_put(conn);",
      "mutex_lock(&priv->commit.lock);",
      "ret = mtk_drm_setbacklight_commit_locked(crtc, level);")),
    (RECOVERY, "mtk_drm_esd_check_worker_kthread",
     ("READ_ONCE(esd_ctx->resume_jiffies)",
      "while (READ_ONCE(esd_ctx->chk_active) && defer_ms < 30000 &&",
      "atomic_read(&private->nonblock_inflight) ||",
      "(!mtk_drm_is_idle(crtc) &&",
      "if (kthread_should_stop())",
      "if (!READ_ONCE(esd_ctx->chk_active))",
      "mutex_lock(&private->commit.lock);",
      "DDP_MUTEX_LOCK(&mtk_crtc->lock, __func__, __LINE__);",
      "if (!check_te && !te_timeout && READ_ONCE(esd_ctx->chk_active) &&",
      "DDP_MUTEX_UNLOCK(&mtk_crtc->lock, __func__, __LINE__);",
      "mutex_unlock(&private->commit.lock);",
      "defer_ms += ESD_CHECK_PERIOD;",
      "if (!mtk_drm_is_idle(crtc))\n\t\t\tatomic_set(&esd_ctx->target_time, 0);")),
    (RECOVERY, "mtk_disp_esd_check_switch",
     ("WRITE_ONCE(esd_ctx->chk_active, enable);",
      "WRITE_ONCE(esd_ctx->resume_jiffies, jiffies);")),
    (CRTC, "mtk_drm_crtc_finish_page_flip",
     ("if (mtk_crtc->pending_needs_vblank) {",
      "mtk_crtc->pending_needs_vblank = false;",
      "ev = mtk_crtc->event;",
      "if (ev) {",
      "WRITE_ONCE(mtk_crtc->event, NULL);",
      "drm_crtc_send_vblank_event(crtc, ev);",
      "spin_unlock_irqrestore(&crtc->dev->event_lock, flags);",
      "wake_up_all(&mtk_crtc->event_wq);")),
    (CRTC, "mtk_drm_crtc_wait_event_drain",
     ("wait_event_timeout(mtk_crtc->event_wq,",
      "mtk_crtc_flush_pending_event(crtc, NULL);")),
    (CRTC, "mtk_drm_crtc_suspend",
     ("mtk_crtc_flush_pending_event(crtc, crtc->state);",
      "mtk_drm_crtc_disable(crtc, true, false);")),
)

SINGLE = (
    (CRTC, "mtk_drm_crtc_atomic_begin", "pending_needs_vblank", 0),
    (CRTC, "mtk_drm_crtc_atomic_begin", "event_has_vblank_ref = false", 1),
    (CRTC, "mtk_drm_crtc_atomic_flush", "mtk_crtc_arm_std_kms_vblank(crtc)", 1),
    (CRTC, "mtk_drm_crtc_atomic_flush", "mtk_crtc_is_standard_kms", 1),
    (CRTC, "mtk_crtc_arm_std_kms_vblank", "pending_needs_vblank = true", 1),
    (CRTC, "mtk_crtc_arm_std_kms_vblank", "spin_lock_irqsave(&crtc->dev->event_lock, flags)", 1),
    (CRTC, "mtk_crtc_arm_std_kms_vblank", "mtk_crtc_is_standard_kms", 0),
    (CRTC, "mtk_crtc_update_ddp_state", "mtk_crtc_is_standard_kms", 1),
    (CRTC, "mtk_crtc_update_ddp_state", "mutex_lock(&mtk_drm->lyeblob_list_mutex)", 1),
    (CRTC, "mtk_drm_hwc_session_active", "smp_load_acquire(&priv->mtk_hwc_file)", 1),
    (CRTC, "mtk_drm_hwc_session_active", "list_empty(&priv->lyeblob_head)", 1),
    (CRTC, "mtk_drm_hwc_session_active", "READ_ONCE", 0),
    (CRTC, "mtk_crtc_state_has_hwc_metadata", "mtk_drm_hwc_session_active(priv)", 1),
    (CRTC, "mtk_crtc_state_has_hwc_metadata", "READ_ONCE", 0),
    (CRTC, "mtk_drm_crtc_duplicate_state", "hwc_active", 4),
    (CRTC, "mtk_drm_crtc_duplicate_state", "CRTC_PROP_LYE_IDX", 0),
    (CRTC, "mtk_drm_crtc_duplicate_state", "mtk_drm_hwc_session_active(priv)", 1),
    (DRIVER, "mtk_drm_mark_hwc_session_locked", "drm_is_primary_client(file_priv)", 1),
    (DRIVER, "mtk_drm_mark_hwc_session_locked", "lockdep_assert_held(&private->lyeblob_list_mutex)", 1),
    (DRIVER, "mtk_drm_mark_hwc_session_locked", "mutex_lock(&private->lyeblob_list_mutex)", 0),
    (DRIVER, "mtk_drm_mark_hwc_session_locked", "mutex_unlock(&private->lyeblob_list_mutex)", 0),
    (RECOVERY, "mtk_drm_esd_check_worker_kthread", "atomic_set(&esd_ctx->target_time, 0);", 2),
    (RECOVERY, "mtk_drm_esd_check_worker_kthread", "atomic_read(&private->nonblock_inflight)", 2),
    (RECOVERY, "mtk_drm_esd_check_worker_kthread", "!mtk_drm_is_idle(crtc)", 3),
    (DRIVER, "mtk_drm_mark_hwc_session_locked", "drm_is_current_master", 0),
    (DRIVER, "mtk_drm_mark_hwc_session_locked", "smp_store_release(&private->mtk_hwc_file, file_priv)", 1),
    (DRIVER, "mtk_drm_mark_hwc_session_locked", "WRITE_ONCE", 0),
    (DRIVER, "mtk_drm_mark_hwc_session_locked", "READ_ONCE", 0),
    (DRIVER, "mtk_drm_postclose", "smp_store_release(&private->mtk_hwc_file, NULL)", 1),
    (DRIVER, "mtk_drm_postclose", "WRITE_ONCE(private->mtk_hwc_file", 0),
    (DRIVER, "mtk_drm_postclose", "mtk_crtc_drop_hwc_lyeblobs_locked(private->crtc[0])", 1),
    (DRIVER, "mtk_drm_postclose", "mutex_lock(&private->lyeblob_list_mutex)", 1),
    (DRIVER, "mtk_drm_postclose", "mutex_unlock(&private->lyeblob_list_mutex)", 1),
    (CRTC, "mtk_crtc_drop_hwc_lyeblobs_locked", "lockdep_assert_held(&mtk_drm->lyeblob_list_mutex)", 1),
    (CRTC, "mtk_crtc_drop_hwc_lyeblobs_locked", "mutex_lock(&mtk_drm->lyeblob_list_mutex)", 0),
    (CRTC, "mtk_crtc_drop_hwc_lyeblobs_locked", "mutex_unlock(&mtk_drm->lyeblob_list_mutex)", 0),
    (LAYERING, "mtk_layering_rule_ioctl", "drm_is_primary_client(file_priv)", 1),
    (LAYERING, "mtk_layering_rule_ioctl", "return -EACCES;", 1),
    (LAYERING, "mtk_layering_rule_ioctl", "mtk_drm_mark_hwc_session_locked", 0),
    (LAYERING, "lye_add_blob_ids", "mutex_lock(&mtk_drm->lyeblob_list_mutex)", 1),
    (LAYERING, "lye_add_blob_ids", "mutex_unlock(&mtk_drm->lyeblob_list_mutex)", 1),
    (LAYERING, "lye_add_blob_ids", "list_add_tail(&lyeblob_ids->list, &mtk_drm->lyeblob_head)", 1),
    (LAYERING, "lye_add_blob_ids", "mtk_drm_mark_hwc_session_locked(drm_dev, file_priv, master)", 1),
    (LAYERING, "lye_add_blob_ids", "drm_is_primary_client(file_priv)", 1),
    (LAYERING, "lye_add_blob_ids", "drm_is_current_master(file_priv)", 1),
    (LAYERING, "layering_rule_start", "lye_add_blob_ids", 1),
    (CRTC, "mtk_drm_crtc_atomic_begin", "drm_crtc_vblank_get(crtc)", 1),
    (CRTC, "mtk_drm_crtc_atomic_begin", "drm_crtc_vblank_put(crtc)", 0),
    (CRTC, "mtk_drm_crtc_atomic_begin", "mtk_crtc_flush_pending_event", 0),
    (CRTC, "mtk_drm_crtc_atomic_begin", "drm_crtc_send_vblank_event(crtc, mtk_crtc->event)", 0),
    (CRTC, "mtk_drm_finish_page_flip", "pending_needs_vblank", 0),
    (CRTC, "ddp_cmdq_cb", "pending_needs_vblank", 0),
    (CRTC, "ddp_cmdq_cb_blocking", "pending_needs_vblank", 0),
    (CRTC, "mtk_drm_crtc_atomic_flush", "mtk_crtc_flush_pending_event", 2),
    (DRIVER, "mtk_atomic_commit_nonblock", "drm_atomic_state_get", 1),
    (DRIVER, "mtk_atomic_nonblock_work", "drm_atomic_state_get", 0),
    (DRIVER, "mtk_atomic_nonblock_work", "drm_atomic_state_put", 1),
    (DRIVER, "mtk_atomic_nonblock_cleanup_work", "drm_atomic_helper_wait_for_vblanks", 0),
    (DRIVER, "mtk_atomic_nonblock_cleanup_work", "new_crtc_state", 0),
    (DRIVER, "mtk_atomic_nonblock_cleanup_work", "drm_crtc_vblank_put", 1),
    (DRIVER, "mtk_atomic_nonblock_cleanup_work", "drm_atomic_state_put", 1),
    (DRIVER, "mtk_atomic_commit_nonblock", "atomic_cmpxchg(&private->nonblock_inflight, 0, 1)", 1),
    (DRIVER, "mtk_atomic_commit_nonblock", "atomic_set_release(&private->nonblock_inflight, 0)", 2),
    (DRIVER, "mtk_atomic_commit_nonblock", "drm_atomic_helper_unprepare_planes(drm, state)", 3),
    (DRIVER, "mtk_atomic_nonblock_work", "atomic_set_release(&private->nonblock_inflight, 0)", 1),
    (DRIVER, "mtk_drm_remove", "kthread_destroy_worker(private->nonblock_worker)", 1),
    (DRIVER, "mtk_drm_probe", "kthread_destroy_worker(private->nonblock_worker)", 1),
    (CRTC, "mtk_drm_crtc_atomic_flush", "pending_needs_vblank = true", 1),
    (PLANE, "mtk_plane_atomic_update", "mtk_crtc_is_standard_kms", 1),
    (PLANE, "mtk_plane_afbc_format_supported", "DRM_FORMAT_ARGB8888", 0),
    (PLANE, "mtk_plane_afbc_format_supported", "DRM_FORMAT_BGR888", 0),
    (PLANE, "mtk_plane_atomic_update", "PLANE_PROP_COMPRESS", 2),
    (PLANE, "mtk_plane_atomic_update", "PLANE_PROP_VPITCH", 2),
    (CRTC, "mtk_drm_crtc_create", "drm_crtc_enable_color_mgmt(&mtk_crtc->base, 0, true, 0)", 1),
    (DSI, "mtk_dsi_vdo_timing_change", "cmdq_pkt_destroy(handle);", 2),
    (OVL, "compr_l_config_AFBC_V1_2", "lx_2nd_subbuf = 1", 0),
    (OVL, "compr_l_config_AFBC_V1_2", "src_h_half_align", 0),
    (OVL, "compr_l_config_AFBC_V1_2", "src_y_half_align", 0),
)

MUTATIONS = (
    ("blocking-in-fence-wait", DRIVER,
     "		return drm_atomic_helper_wait_for_fences(drm, state, true);\n",
     "		return drm_atomic_helper_wait_for_fences(drm, state, false);\n"),
    ("wait-fences-after-crtc-lock", DRIVER,
     "	if (standard_kms) {\n		ret = mtk_atomic_wait_for_fences(drm, state, true);",
     "	mutex_lock(&private->commit.lock);\n	if (standard_kms) {\n		ret = mtk_atomic_wait_for_fences(drm, state, true);"),
    ("ungate-in-fence-wait", DRIVER,
     "	if (standard_kms) {\n		ret = mtk_atomic_wait_for_fences",
     "	if (true) {\n		ret = mtk_atomic_wait_for_fences"),
    ("leak-planes-on-fence-error", DRIVER,
     "			drm_atomic_helper_unprepare_planes(drm, state);\n", ""),
    ("lye-idx-agnostic-commit", DRIVER,
     "		if (mtk_crtc_state_has_hwc_metadata(crtc, crtc_state))\n			return false;\n\n	return true;\n",
     "		if (false)\n			return false;\n\n	return true;\n"),
    ("commit-ignores-hwc-session", DRIVER,
     "		if (mtk_crtc_state_has_hwc_metadata(crtc, crtc_state))\n			return false;\n\n	return true;\n",
     "		if (to_mtk_crtc_state(crtc_state)->prop_val[CRTC_PROP_LYE_IDX])\n			return false;\n\n	return true;\n"),
    ("nonblock-for-legacy-hwc", DRIVER,
     "		if (!mtk_crtc_state_is_standard_kms(crtc, crtc_state))\n			return false;\n		if (crtc_state->mode_changed",
     "		if (false)\n			return false;\n		if (crtc_state->mode_changed"),
    ("nonblock-ignores-hwc-session", DRIVER,
     "		if (!mtk_crtc_state_is_standard_kms(crtc, crtc_state))\n			return false;\n		if (crtc_state->mode_changed",
     "		if (to_mtk_crtc_state(crtc_state)->prop_val[CRTC_PROP_LYE_IDX])\n			return false;\n		if (crtc_state->mode_changed"),
    ("never-mark-hwc-session", LAYERING,
     "	if (primary)\n		mtk_drm_mark_hwc_session_locked(drm_dev, file_priv, master);\n", ""),
    ("mark-hwc-session-outside-list-mutex", LAYERING,
     "	list_add_tail(&lyeblob_ids->list, &mtk_drm->lyeblob_head);\n"
     "	if (primary)\n		mtk_drm_mark_hwc_session_locked(drm_dev, file_priv, master);\n"
     "	DRM_MMP_MARK(layering_blob, lyeblob_ids->lye_idx, lyeblob_ids->frame_weight);\n"
     "	mutex_unlock(&mtk_drm->lyeblob_list_mutex);\n",
     "	list_add_tail(&lyeblob_ids->list, &mtk_drm->lyeblob_head);\n"
     "	DRM_MMP_MARK(layering_blob, lyeblob_ids->lye_idx, lyeblob_ids->frame_weight);\n"
     "	mutex_unlock(&mtk_drm->lyeblob_list_mutex);\n"
     "	if (primary)\n		mtk_drm_mark_hwc_session_locked(drm_dev, file_priv, master);\n"),
    ("claim-hwc-session-before-blob-link", LAYERING,
     "	list_add_tail(&lyeblob_ids->list, &mtk_drm->lyeblob_head);\n"
     "	if (primary)\n		mtk_drm_mark_hwc_session_locked(drm_dev, file_priv, master);\n",
     "	if (primary)\n		mtk_drm_mark_hwc_session_locked(drm_dev, file_priv, master);\n"
     "	list_add_tail(&lyeblob_ids->list, &mtk_drm->lyeblob_head);\n"),
    ("claim-hwc-session-unconditionally", LAYERING,
     "	if (primary)\n		mtk_drm_mark_hwc_session_locked(drm_dev, file_priv, master);\n",
     "	mtk_drm_mark_hwc_session_locked(drm_dev, file_priv, master);\n"),
    ("claim-hwc-session-from-render-node", LAYERING,
     "	bool primary = !IS_ERR_OR_NULL(file_priv) &&\n"
     "		       drm_is_primary_client(file_priv);\n",
     "	bool primary = !IS_ERR_OR_NULL(file_priv);\n"),
    ("drop-hwc-master-check", LAYERING,
     "	bool master = primary && drm_is_current_master(file_priv);\n",
     "	bool master = primary;\n"),
    ("evaluate-hwc-master-under-list-mutex", LAYERING,
     "	mutex_lock(&mtk_drm->lyeblob_list_mutex);\n"
     "	list_add_tail(&lyeblob_ids->list, &mtk_drm->lyeblob_head);\n"
     "	if (primary)\n		mtk_drm_mark_hwc_session_locked(drm_dev, file_priv, master);\n",
     "	mutex_lock(&mtk_drm->lyeblob_list_mutex);\n"
     "	list_add_tail(&lyeblob_ids->list, &mtk_drm->lyeblob_head);\n"
     "	if (primary)\n		mtk_drm_mark_hwc_session_locked(drm_dev, file_priv,\n"
     "						drm_is_current_master(file_priv));\n"),
    ("blob-append-drops-session-owner", LAYERING,
     "	lye_add_blob_ids(&layering_info, lyeblob_ids, dev, crtc_num, crtc_mask,\n"
     "			 file_priv);\n",
     "	lye_add_blob_ids(&layering_info, lyeblob_ids, dev, crtc_num, crtc_mask,\n"
     "			 NULL);\n"),
    ("layering-ioctl-drops-session-owner", LAYERING,
     "	ret = layering_rule_start(disp_info_user, 0, dev, file_priv);\n",
     "	ret = layering_rule_start(disp_info_user, 0, dev, NULL);\n"),
    ("layering-ioctl-accepts-render-node", LAYERING,
     "	if (!drm_is_primary_client(file_priv))\n		return -EACCES;\n\n", ""),
    ("layering-ioctl-warns-on-render-node", LAYERING,
     "	if (!drm_is_primary_client(file_priv))\n		return -EACCES;\n",
     "	if (!drm_is_primary_client(file_priv))\n"
     "		DDPPR_ERR(\"%s: render node client\\n\", __func__);\n"),
    ("reject-render-node-after-blob-append", LAYERING,
     "	if (!drm_is_primary_client(file_priv))\n		return -EACCES;\n\n"
     "	memset(disp_info_user->disp_caps, 0, sizeof(disp_info_user->disp_caps));\n"
     "	ret = layering_rule_start(disp_info_user, 0, dev, file_priv);\n",
     "	memset(disp_info_user->disp_caps, 0, sizeof(disp_info_user->disp_caps));\n"
     "	ret = layering_rule_start(disp_info_user, 0, dev, file_priv);\n"
     "	if (!drm_is_primary_client(file_priv))\n		return -EACCES;\n"),
    ("mark-hwc-session-from-render-node", DRIVER,
     "	if (!drm_is_primary_client(file_priv))\n		return;\n\n", ""),
    ("mark-hwc-session-without-lock-assert", DRIVER,
     "	lockdep_assert_held(&private->lyeblob_list_mutex);\n\n", ""),
    ("mark-hwc-session-takes-list-mutex", DRIVER,
     "	lockdep_assert_held(&private->lyeblob_list_mutex);\n",
     "	mutex_lock(&private->lyeblob_list_mutex);\n"),
    ("hijack-hwc-session-from-any-client", DRIVER,
     "	if (file_priv && (private->mtk_hwc_file == NULL ||\n"
     "			  private->mtk_hwc_file == file_priv ||\n"
     "			  is_master)) {\n",
     "	if (file_priv) {\n"),
    ("mark-hwc-session-without-release-barrier", DRIVER,
     "		smp_store_release(&private->mtk_hwc_file, file_priv);\n",
     "		WRITE_ONCE(private->mtk_hwc_file, file_priv);\n"),
    ("wedge-lyeblobs-after-hwc-exit", DRIVER,
     "			mtk_crtc_drop_hwc_lyeblobs_locked(private->crtc[0]);\n", ""),
    ("clear-hwc-session-before-draining-lyeblobs", DRIVER,
     "			mtk_crtc_drop_hwc_lyeblobs_locked(private->crtc[0]);\n"
     "			smp_store_release(&private->mtk_hwc_file, NULL);\n",
     "			smp_store_release(&private->mtk_hwc_file, NULL);\n"
     "			mtk_crtc_drop_hwc_lyeblobs_locked(private->crtc[0]);\n"),
    ("drain-lyeblobs-outside-list-mutex", DRIVER,
     "			mtk_crtc_drop_hwc_lyeblobs_locked(private->crtc[0]);\n"
     "			smp_store_release(&private->mtk_hwc_file, NULL);\n"
     "			released = true;\n		}\n"
     "		mutex_unlock(&private->lyeblob_list_mutex);\n",
     "			smp_store_release(&private->mtk_hwc_file, NULL);\n"
     "			released = true;\n		}\n"
     "		mutex_unlock(&private->lyeblob_list_mutex);\n"
     "		mtk_crtc_drop_hwc_lyeblobs_locked(private->crtc[0]);\n"),
    ("clear-hwc-session-without-list-mutex", DRIVER,
     "		mutex_lock(&private->lyeblob_list_mutex);\n"
     "		if (private->mtk_hwc_file == file_priv) {\n",
     "		if (private->mtk_hwc_file == file_priv) {\n"
     "			mutex_lock(&private->lyeblob_list_mutex);\n"),
    ("clear-hwc-session-without-release-barrier", DRIVER,
     "			smp_store_release(&private->mtk_hwc_file, NULL);\n",
     "			WRITE_ONCE(private->mtk_hwc_file, NULL);\n"),
    ("drop-lyeblob-drain-lock-assert", CRTC,
     "	lockdep_assert_held(&mtk_drm->lyeblob_list_mutex);\n\n", ""),
    ("leak-unlinked-lyeblob-entry", CRTC,
     "\t\tif (!unlinked) {\n\t\t\tlist_del(&lyeblob_ids->list);\n\t\t\tkfree(lyeblob_ids);\n\t\t}\n", ""),
    ("drop-lyeblobs-without-refcount-reset", CRTC,
     "\t\tlyeblob_ids->ref_cnt = 0;\n", ""),
    ("never-release-hwc-session", DRIVER,
     "		if (private->mtk_hwc_file == file_priv) {\n", "		if (false) {\n"),
    ("release-hwc-session-on-foreign-close", DRIVER,
     "		if (private->mtk_hwc_file == file_priv) {\n", "		if (true) {\n"),
    ("never-reset-hwc-session-on-init", DRIVER,
     "	WRITE_ONCE(private->mtk_hwc_file, NULL);\n	spin_lock_init(&private->unreference.lock);\n",
     "	spin_lock_init(&private->unreference.lock);\n"),
    ("nonblock-across-modeset", DRIVER,
     "		if (crtc_state->mode_changed || crtc_state->active_changed ||\n		    crtc_state->connectors_changed)\n			return false;\n",
     ""),
    ("nonblock-on-second-crtc", DRIVER,
     "		if (drm_crtc_index(crtc) != 0)\n			return false;\n", ""),
    ("nonblock-on-dual-pipe", DRIVER,
     "		if (to_mtk_crtc(crtc)->is_dual_pipe)\n			return false;\n", ""),
    ("nonblock-many-crtcs", DRIVER,
     "	return count == 1;\n", "	return count >= 1;\n"),
    ("nonblock-without-state-ref", DRIVER,
     "	drm_atomic_state_get(state);\n	if (wake_only)\n		atomic_set_release(&private->nonblock_inflight, 2);\n	kthread_queue_work(private->nonblock_worker, &job->work);\n",
     "	if (wake_only)\n		atomic_set_release(&private->nonblock_inflight, 2);\n	kthread_queue_work(private->nonblock_worker, &job->work);\n"),
    ("wake-only-missing-inflight-mark", DRIVER,
     "	if (wake_only)\n		atomic_set_release(&private->nonblock_inflight, 2);\n",
     ""),
    ("nonblock-leaks-state", DRIVER,
     "\tdrm_atomic_helper_cleanup_planes(drm, state);\n\tdrm_atomic_state_put(state);\n\tkfree(job);\n",
     "\tdrm_atomic_helper_cleanup_planes(drm, state);\n\tkfree(job);\n"),
    ("cleanup-work-calls-wait-for-vblanks", DRIVER,
     "\tfor (i = 0; i < MAX_CRTC; i++) {\n\t\tstruct drm_crtc *crtc;\n\t\tlong ret;\n\n\t\tif (!(job->vblank_mask & BIT(i)))\n",
     "\tdrm_atomic_helper_wait_for_vblanks(drm, state);\n\tfor (i = 0; i < MAX_CRTC; i++) {\n\t\tstruct drm_crtc *crtc;\n\t\tlong ret;\n\n\t\tif (!(job->vblank_mask & BIT(i)))\n"),
    ("drop-cleanup-vblank-put", DRIVER,
     "\t\tdrm_crtc_vblank_put(crtc);\n", ""),
    ("nonblock-fences-under-lock", DRIVER,
     "	ret = drm_atomic_helper_wait_for_fences(drm, state, false);\n	if (ret)\n		DDPPR_ERR(\"%s out-fence wait failed %d\\n\", __func__, ret);\n\n	mtk_atomic_wait_for_events(state);\n\n	mutex_lock(&private->commit.lock);\n",
     "	mutex_lock(&private->commit.lock);\n	ret = drm_atomic_helper_wait_for_fences(drm, state, false);\n	if (ret)\n		DDPPR_ERR(\"%s out-fence wait failed %d\\n\", __func__, ret);\n\n	mtk_atomic_wait_for_events(state);\n"),
    ("nonblock-skips-swap", DRIVER,
     "	ret = drm_atomic_helper_swap_state(state, true);\n", "	ret = 0;\n"),
    ("wake-only-allows-planes", DRIVER,
     "	for_each_new_plane_in_state(state, plane, plane_state, i)\n		return false;\n",
     ""),
    ("wake-only-allows-power-off", DRIVER,
     "		if (!crtc_state->active_changed || !crtc_state->active ||\n		    old_crtc_state->active)\n			return false;\n",
     "		if (!crtc_state->active_changed)\n			return false;\n"),
    ("wake-only-allows-modeset", DRIVER,
     "		if (crtc_state->mode_changed || crtc_state->connectors_changed ||\n		    crtc_state->color_mgmt_changed)\n			return false;\n",
     ""),
    ("wake-only-wakelock-before-swap", DRIVER,
     "	ret = drm_atomic_helper_swap_state(state, true);\n"
     "	if (ret) {\n"
     "		DDPPR_ERR(\"%s swap state failed %d\\n\", __func__, ret);\n"
     "		kfree(job);\n"
     "		atomic_set_release(&private->nonblock_inflight, 0);\n"
     "		drm_atomic_helper_unprepare_planes(drm, state);\n"
     "		return ret;\n"
     "	}\n\n"
     "	if (wake_only && private->crtc[0]) {\n"
     "		struct mtk_drm_crtc *mtk_crtc = to_mtk_crtc(private->crtc[0]);\n\n"
     "		if (mtk_crtc && mtk_crtc->wk_lock)\n"
     "			__pm_stay_awake(mtk_crtc->wk_lock);\n"
     "	}\n",
     "	if (wake_only && private->crtc[0]) {\n"
     "		struct mtk_drm_crtc *mtk_crtc = to_mtk_crtc(private->crtc[0]);\n\n"
     "		if (mtk_crtc && mtk_crtc->wk_lock)\n"
     "			__pm_stay_awake(mtk_crtc->wk_lock);\n"
     "	}\n\n"
     "	ret = drm_atomic_helper_swap_state(state, true);\n"
     "	if (ret) {\n"
     "		DDPPR_ERR(\"%s swap state failed %d\\n\", __func__, ret);\n"
     "		kfree(job);\n"
     "		atomic_set_release(&private->nonblock_inflight, 0);\n"
     "		drm_atomic_helper_unprepare_planes(drm, state);\n"
     "		return ret;\n"
     "	}\n"),
    ("wake-only-event-before-inflight-clear", DRIVER,
     "	atomic_set_release(&private->nonblock_inflight, 0);\n\n"
     "	if (wake_event) {\n"
     "		unsigned long ev_flags;\n\n"
     "		spin_lock_irqsave(&drm->event_lock, ev_flags);\n"
     "		drm_crtc_send_vblank_event(wake_crtc, wake_event);\n"
     "		spin_unlock_irqrestore(&drm->event_lock, ev_flags);\n"
     "		wake_up_all(&to_mtk_crtc(wake_crtc)->event_wq);\n"
     "	}\n",
     "	if (wake_event) {\n"
     "		unsigned long ev_flags;\n\n"
     "		spin_lock_irqsave(&drm->event_lock, ev_flags);\n"
     "		drm_crtc_send_vblank_event(wake_crtc, wake_event);\n"
     "		spin_unlock_irqrestore(&drm->event_lock, ev_flags);\n"
     "		wake_up_all(&to_mtk_crtc(wake_crtc)->event_wq);\n"
     "	}\n\n"
     "	atomic_set_release(&private->nonblock_inflight, 0);\n"),
    ("sys-suspend-skips-nonblock-flush", DRIVER,
     "	bool wake_state = false;\n\n	if (private->nonblock_worker)\n		kthread_flush_worker(private->nonblock_worker);\n",
     "	bool wake_state = false;\n"),
    ("conn-backlight-defers-under-commit-lock", DEBUG,
     "	if (mtk_drm_try_defer_backlight(priv, mtk_crtc, level)) {\n"
     "		drm_connector_put(conn);\n"
     "		return 0;\n"
     "	}\n\n"
     "	mutex_lock(&priv->commit.lock);\n",
     "	mutex_lock(&priv->commit.lock);\n"
     "	if (mtk_drm_try_defer_backlight(priv, mtk_crtc, level)) {\n"
     "		drm_connector_put(conn);\n"
     "		return 0;\n"
     "	}\n"),
    ("conn-backlight-calls-flushing-setbacklight", DEBUG,
     "	ret = mtk_drm_setbacklight_commit_locked(crtc, level);\n",
     "	ret = mtk_drm_setbacklight(crtc, level);\n"),
    ("wake-nonblock-drops-pending-bl-flush", DRIVER,
     "	if (job->wake_only && private->crtc[0] && (crtc_mask & 0x1)) {\n"
     "		atomic_set_release(&private->nonblock_inflight, 3);\n"
     "		mtk_drm_flush_pending_backlight_locked(private->crtc[0]);\n"
     "	}\n",
     ""),
    ("wake-nonblock-drops-bl-defer-cutoff", DRIVER,
     "		atomic_set_release(&private->nonblock_inflight, 3);\n"
     "		mtk_drm_flush_pending_backlight_locked(private->crtc[0]);\n",
     "		mtk_drm_flush_pending_backlight_locked(private->crtc[0]);\n"),
    ("wake-only-waits-vblanks", DRIVER,
     "		if (!std_kms_wake_only &&\n"
     "		    !mtk_drm_helper_get_opt(private->helper_opt,\n"
     "					    MTK_DRM_OPT_COMMIT_NO_WAIT_VBLANK)) {\n",
     "		if (!mtk_drm_helper_get_opt(private->helper_opt,\n"
     "					    MTK_DRM_OPT_COMMIT_NO_WAIT_VBLANK)) {\n"),
    ("drop-nonblock-workqueue", DRIVER,
     "		struct kthread_worker *worker =\n			kthread_create_worker(0, \"mtk_drm_commit\");\n",
     "		struct kthread_worker *worker = ERR_PTR(-ENOMEM);\n"),
    ("drop-nonblock-rt-prio", DRIVER,
     "			sched_set_fifo_low(worker->task);\n",
     ""),
    ("leak-nonblock-workqueue", DRIVER,
     "	drm_dev_unregister(drm);\n\n	if (private->nonblock_worker) {\n		kthread_destroy_worker(private->nonblock_worker);\n		private->nonblock_worker = NULL;\n	}\n	if (private->nonblock_cleanup_wq) {\n		destroy_workqueue(private->nonblock_cleanup_wq);\n		private->nonblock_cleanup_wq = NULL;\n	}\n\n",
     "	drm_dev_unregister(drm);\n"),
    ("drop-pending-commit-drain", DRIVER,
     "	if (standard_kms)\n		mtk_atomic_wait_for_events(state);\n\n	mutex_lock(&private->commit.lock);\n",
     "	mutex_lock(&private->commit.lock);\n"),
    ("drop-nonblock-flush", DRIVER,
     "	if (private->nonblock_worker)\n		kthread_flush_worker(private->nonblock_worker);\n\n	if (private->nonblock_cleanup_wq) {",
     "	if (private->nonblock_cleanup_wq) {"),
    ("drop-cleanup-wq-flush-on-modeset", DRIVER,
     "		if (flush_cleanup)\n			flush_workqueue(private->nonblock_cleanup_wq);\n", ""),
    ("drop-zpos-property", PLANE,
     "	err = drm_plane_create_zpos_immutable_property(&plane->base, zpos);\n", "	err = 0;\n"),
    ("drop-alpha-property", PLANE,
     "	err = drm_plane_create_alpha_property(&plane->base);\n", "	err = 0;\n"),
    ("drop-blend-property", PLANE,
     "	err = drm_plane_create_blend_mode_property(&plane->base,\n						   MTK_DRM_STD_KMS_BLEND_MODES);\n",
     "	err = 0;\n"),
    ("attach-properties-after-standard-ones", PLANE,
     "	mtk_plane_attach_property(plane);\n\n	err = drm_plane_create_zpos_immutable_property(&plane->base, zpos);",
     "	err = drm_plane_create_zpos_immutable_property(&plane->base, zpos);"),
    ("drop-plane-reset-defaults", PLANE,
     "	__drm_atomic_helper_plane_reset(plane, &state->base);\n", "	state->base.plane = plane;\n"),
    ("drop-premultiplied-mapping", PLANE,
     "		state->pending.modifier |= (uint64_t)MTK_FMT_PREMULTIPLIED;\n", "		state->pending.modifier |= 0;\n"),
    ("drop-plane-alpha-mapping", PLANE,
     "	state->pending.prop_val[PLANE_PROP_PLANE_ALPHA] = base->alpha >> 8;\n", ""),
    ("gate-standard-blending-on-std-kms", PLANE,
     "	if (!(state->pending.mml_mode == MML_MODE_RACING && mtk_crtc->is_mml)) {\n		mtk_plane_apply_standard_blending(plane->state, state);",
     "	if (standard_kms) {\n		mtk_plane_apply_standard_blending(plane->state, state);"),
    ("drop-ovl-const-blend-phy", OVL,
     "		cmdq_pkt_write(handle, comp->cmdq_base,\n			       comp->regs_pa + DISP_REG_OVL_PITCH(lye_idx),\n			       const_bld, OVL_CONST_BLEND);\n",
     ""),
    ("drop-ovl-const-blend-ext", OVL,
     "		cmdq_pkt_write(handle, comp->cmdq_base,\n			       comp->regs_pa + DISP_REG_OVL_EL_PITCH(id),\n			       const_bld, OVL_CONST_BLEND);\n",
     ""),
    ("drop-sec-dmabuf-detection", GEM,
     "	mtk_gem->sec = mtk_drm_dmabuf_is_secure(attach->dmabuf);\n",
     "	mtk_gem->sec = false;\n"),
    ("afbc-layering-clip-x-16", LAYERING_RULE,
     "	unsigned int tile_w = 32;\n",
     "	unsigned int tile_w = 16;\n"),
    ("afbc-layering-clip-y-4", LAYERING_RULE,
     "	unsigned int tile_h = 8;\n",
     "	unsigned int tile_h = 4;\n"),
    ("afbc-reintroduce-2nd-subbuf", OVL,
     "	} else {\n"
     "		tile_offset = src_x_align / tile_w +\n"
     "			(pitch / tile_w / Bpp) * src_y_align / tile_h;\n"
     "	}\n",
     "	} else {\n"
     "		tile_offset = src_x_align / tile_w +\n"
     "			(pitch / tile_w / Bpp) * src_y_align / tile_h;\n"
     "		if (src_y & 4)\n"
     "			lx_2nd_subbuf = 1;\n"
     "	}\n"),
    ("afbc-drop-full-superblock-height", OVL,
     "	lx_hdr_pitch = pitch / tile_w / Bpp *\n"
     "	    AFBC_V1_2_HEADER_SIZE_PER_TILE_BYTES;\n\n"
     "	lx_src_size = (src_h_align << 16) | src_w_align;\n",
     "	lx_hdr_pitch = pitch / tile_w / Bpp *\n"
     "	    AFBC_V1_2_HEADER_SIZE_PER_TILE_BYTES;\n\n"
     "	lx_src_size = (src_h << 16) | src_w_align;\n"),
    ("ungate-standard-kms-plane-update", PLANE,
     "	standard_kms = mtk_crtc_is_standard_kms(crtc);\n",
     "	standard_kms = true;\n"),
    ("blend-ignores-hwc-session", PLANE,
     "	standard_kms = mtk_crtc_is_standard_kms(crtc);\n",
     "	standard_kms = crtc_state->prop_val[CRTC_PROP_LYE_IDX] == 0;\n"),
    ("accept-seventh-plane", PLANE,
     "		if (to_crtc_plane_index(plane->index) >=\n		    PRIMARY_OVL_PHY_LAYER_NR) {",
     "		if (to_crtc_plane_index(plane->index) >=\n		    OVL_LAYER_NR) {"),
    ("warn-instead-of-rejecting-plane", PLANE,
     "			       PRIMARY_OVL_PHY_LAYER_NR);\n			return -EINVAL;\n",
     "			       PRIMARY_OVL_PHY_LAYER_NR);\n"),
    ("premulti-on-opaque-format", PLANE,
     "	if (base->pixel_blend_mode == DRM_MODE_BLEND_PREMULTI &&\n	    (!base->fb || !base->fb->format || base->fb->format->has_alpha))\n",
     "	if (base->pixel_blend_mode == DRM_MODE_BLEND_PREMULTI)\n"),
    ("afbc-secure-bit-collision", FB,
     "	if (((cmd->modifier[0] >> 56) == DRM_FORMAT_MOD_VENDOR_NONE ||\n	     (cmd->modifier[0] >> 56) == 0x0aULL) &&\n	    (cmd->modifier[0] & MTK_FMT_SECURE))\n",
     "	if (cmd->modifier[0] & MTK_FMT_SECURE)\n"),
    ("afbc-drop-legacy-mtk-vendor-byte", FB,
     "	if (((cmd->modifier[0] >> 56) == DRM_FORMAT_MOD_VENDOR_NONE ||\n	     (cmd->modifier[0] >> 56) == 0x0aULL) &&\n",
     "	if ((cmd->modifier[0] >> 56) == DRM_FORMAT_MOD_VENDOR_NONE &&\n"),
    ("afbc-8px-vpitch-corruption", FB,
     "	tiles_y = (u64)ALIGN(height, 16U) / 8ULL;\n",
     "	tiles_y = (u64)ALIGN(height, 8U) / 8ULL;\n"),
    ("afbc-allow-non-ytr-argb8888", PLANE,
     "	case DRM_FORMAT_ABGR2101010:\n		return true;\n",
     "	case DRM_FORMAT_ABGR2101010:\n	case DRM_FORMAT_ARGB8888:\n		return true;\n"),
    ("afbc-allow-untested-bgr888", PLANE,
     "	case DRM_FORMAT_ABGR2101010:\n		return true;\n",
     "	case DRM_FORMAT_BGR888:\n	case DRM_FORMAT_ABGR2101010:\n		return true;\n"),
    ("compress-stale-across-kms-transition", PLANE,
     "	if (standard_kms || fb->modifier == MTK_AFBC_32X8_MOD) {\n",
     "	if (standard_kms) {\n"),
    ("plane-accept-unimplemented-yvyu", PLANE,
     "	if (format == DRM_FORMAT_YVYU || format == DRM_FORMAT_VYUY)\n		return false;\n",
     ""),
    ("ctm-corrupts-mt6789-gamma", CRTC,
     "		if (crtc->state->color_mgmt_changed && crtc->state->gamma_lut)\n",
     "		if (crtc->state->color_mgmt_changed)\n"),
    ("idle-repaint-slab-leak", LOWPOWER,
     "	if (!standard_kms &&\n	    mtk_drm_helper_get_opt(priv->helper_opt,\n",
     "	if (mtk_drm_helper_get_opt(priv->helper_opt,\n"),
    ("idle-vfp-irq-before-restore", LOWPOWER,
     "	if (restore_vfp && output_comp) {\n"
     "		struct cmdq_pkt *vfp_handle = NULL;\n\n"
     "		mtk_crtc_pkt_create(&vfp_handle, crtc, dsi_client);\n"
     "		if (!IS_ERR_OR_NULL(vfp_handle)) {\n"
     "			mtk_ddp_comp_io_cmd(output_comp, vfp_handle,\n"
     "					    DSI_VFP_DEFAULT_MODE, NULL);\n"
     "			if (cmdq_pkt_flush_threaded(vfp_handle,\n"
     "						    mtk_drm_vfp_leave_idle_cb,\n"
     "						    vfp_handle) < 0)\n"
     "				cmdq_pkt_destroy(vfp_handle);\n"
     "			else\n"
     "				mtk_crtc->idlemgr->idlemgr_ctx->vfp_idle_applied =\n"
     "					false;\n"
     "		}\n"
     "	}\n",
     ""),
    ("idle-vfp-write-when-already-60hz", DSI,
     "		if (vfp_low_power && vfp_lp_dyn && cur_vfp &&\n		    vfp_lp_dyn > cur_vfp) {\n",
     "		if (vfp_low_power && vfp_lp_dyn) {\n"),
    ("idle-vfp-write-zero-on-handoff", DSI,
     "		if (!mod_vfront_porch)\n			break;\n", ""),
    ("pmqos-cam-repaint-in-standard-kms", PMQOS,
     "		if (!mtk_crtc_is_standard_kms(dev_crtc)) {\n",
     "		if (true) {\n"),
    ("dsi-mode-idx-oob", DSI,
     "	if (!mtk_crtc->avail_modes ||\n"
     "	    src_mode_idx >= mtk_crtc->avail_modes_num ||\n"
     "	    dst_mode_idx >= mtk_crtc->avail_modes_num) {\n",
     "	if (!mtk_crtc->avail_modes) {\n"),
    ("dsi-dy-fps-cb-while-disabled", DSI,
     "		if (mtk_crtc->enabled && comp &&\n",
     "		if (comp &&\n"),
    ("dsi-vdo-timing-stale-vfp", DSI,
     "		dsi->vm.vfront_porch = vfp;\n		dsi->vfp = t_vfp;\n",
     "		dsi->vm.vfront_porch = vfp;\n"),
    ("dsi-vdo-timing-leak-cmdq-on-null-comp", DSI,
     "			cmdq_pkt_destroy(handle);\n			kfree(cb_data);\n			return;\n",
     "			kfree(cb_data);\n			return;\n"),
    ("dsi-vdo-timing-leak-cmdq-on-flush-err", DSI,
     "		DDPPR_ERR(\"failed to flush dsi_dy_fps\\n\");\n		cmdq_pkt_destroy(handle);\n		kfree(cb_data);\n		return;\n",
     "		DDPPR_ERR(\"failed to flush dsi_dy_fps\\n\");\n"),
    ("rsz-allow-plane5-in-one-scaling", CRTC,
     "			if (has_plane5)\n				return -EINVAL;\n",
     ""),
    ("rsz-skip-affected-planes", CRTC,
     "		int ret = drm_atomic_add_affected_planes(state, crtc);\n",
     "		int ret = 0;\n"),
    ("rsz-skip-lk-boot-connect", CRTC,
     "				enum addon_scenario old_scn =\n					resumed ? NONE\n						: old_mtk_state->lye_state.scn[0];\n",
     "				enum addon_scenario old_scn =\n					resumed ? crtc_state->lye_state.scn[0]\n						: old_mtk_state->lye_state.scn[0];\n"),
    ("resume-scans-out-stale-planes", CRTC,
     "			if (comp)\n				mtk_ddp_comp_layer_off(comp, ovl_idx, 0,\n						       cmdq_handle);\n			continue;\n",
     ""),
    ("suspend-leaks-plane45-enable", CRTC,
     "		if (i < OVL_PHY_LAYER_NR || plane_state->comp_state.comp_id ||\n		    (mtk_crtc_is_standard_kms(&mtk_crtc->base) &&\n		     i < PRIMARY_OVL_PHY_LAYER_NR)) {\n",
     "		if (i < OVL_PHY_LAYER_NR || plane_state->comp_state.comp_id) {\n"),
    ("nonblock-across-rsz-topology-switch", DRIVER,
     "		if (to_mtk_crtc_state(old_crtc_state)->lye_state.scn[0] !=\n		    to_mtk_crtc_state(crtc_state)->lye_state.scn[0])\n			return false;\n",
     ""),
    ("keep-stale-comp-state-on-duplicate", PLANE,
     "	if (old_state->base.crtc &&\n	    mtk_crtc_is_standard_kms(old_state->base.crtc))\n		memset(&state->comp_state, 0, sizeof(state->comp_state));\n	else\n		state->comp_state = old_state->comp_state;\n",
     "	state->comp_state = old_state->comp_state;\n"),
    ("spam-on-empty-crtc-state", PLANE,
     "			DDPINFO(\"%s, empty crtc state\\n\", __func__);\n",
     "			DDPPR_ERR(\"%s, empty crtc state\\n\", __func__);\n"),
    ("spam-on-plane-index-reject", PLANE,
     "			DDPDBG(\"plane %u: index %u exceeds %ld hardware OVL layers in standard KMS mode\\n\",",
     "			DDPPR_ERR(\"plane %u: index %u exceeds %ld hardware OVL layers in standard KMS mode\\n\","),
    ("lye-idx-agnostic-crtc", CRTC,
     "	return !mtk_crtc_state_has_hwc_metadata(crtc, crtc_state);\n", "	return true;\n"),
    ("lye-idx-only-standard-kms", CRTC,
     "	if (mtk_drm_hwc_session_active(priv))\n		return true;\n\n"
     "	if (IS_ERR_OR_NULL(crtc_state))\n		return true;\n\n"
     "	return mtk_crtc_state_hwc_props(to_mtk_crtc_state(crtc_state));\n",
     "	if (IS_ERR_OR_NULL(crtc_state))\n		return true;\n\n"
     "	return to_mtk_crtc_state(crtc_state)->prop_val[CRTC_PROP_LYE_IDX] != 0;\n"),
    ("ignore-hwc-session-entirely", CRTC,
     "	if (mtk_drm_hwc_session_active(priv))\n		return true;\n\n", ""),
    ("ignore-hwc-session-owner", CRTC,
     "	return priv && (smp_load_acquire(&priv->mtk_hwc_file) != NULL ||\n"
     "			!list_empty(&priv->lyeblob_head));\n",
     "	return priv && !list_empty(&priv->lyeblob_head);\n"),
    ("ignore-queued-lyeblobs", CRTC,
     "	return priv && (smp_load_acquire(&priv->mtk_hwc_file) != NULL ||\n"
     "			!list_empty(&priv->lyeblob_head));\n",
     "	return priv && smp_load_acquire(&priv->mtk_hwc_file) != NULL;\n"),
    ("read-hwc-session-without-acquire-barrier", CRTC,
     "	return priv && (smp_load_acquire(&priv->mtk_hwc_file) != NULL ||\n"
     "			!list_empty(&priv->lyeblob_head));\n",
     "	return priv && (READ_ONCE(priv->mtk_hwc_file) != NULL ||\n"
     "			!list_empty(&priv->lyeblob_head));\n"),
    ("trust-null-private-in-session-check", CRTC,
     "	return priv && (smp_load_acquire(&priv->mtk_hwc_file) != NULL ||\n"
     "			!list_empty(&priv->lyeblob_head));\n",
     "	return smp_load_acquire(&priv->mtk_hwc_file) != NULL ||\n"
     "			!list_empty(&priv->lyeblob_head);\n"),
    ("trust-null-private-as-standard-kms", CRTC,
     "	priv = crtc->dev->dev_private;\n	if (IS_ERR_OR_NULL(priv))\n		return true;\n",
     "	priv = crtc->dev->dev_private;\n	if (IS_ERR_OR_NULL(priv))\n		return false;\n"),
    ("trust-missing-state-as-standard-kms", CRTC,
     "	if (IS_ERR_OR_NULL(crtc_state))\n		return true;\n\n"
     "	return mtk_crtc_state_hwc_props(to_mtk_crtc_state(crtc_state));\n",
     "	return mtk_crtc_state_hwc_props(to_mtk_crtc_state(crtc_state));\n"),
    ("ignore-present-fence-metadata", CRTC,
     "	CRTC_PROP_PRES_FENCE_IDX,\n", ""),
    ("ignore-sf-present-fence-metadata", CRTC,
     "	CRTC_PROP_SF_PRES_FENCE_IDX,\n", ""),
    ("ignore-user-scen-metadata", CRTC,
     "	CRTC_PROP_USER_SCEN,\n", ""),
    ("ignore-doze-active-metadata", CRTC,
     "	CRTC_PROP_DOZE_ACTIVE,\n", ""),
    ("ignore-output-enable-metadata", CRTC,
     "	CRTC_PROP_OUTPUT_ENABLE,\n", ""),
    ("ignore-output-fb-metadata", CRTC,
     "	CRTC_PROP_OUTPUT_FB_ID,\n", ""),
    ("ignore-overlap-layer-metadata", CRTC,
     "	CRTC_PROP_OVERLAP_LAYER_NUM,\n", ""),
    ("misread-mode-idx-as-hwc-metadata", CRTC,
     "	CRTC_PROP_LYE_IDX,\n	CRTC_PROP_PRES_FENCE_IDX,\n",
     "	CRTC_PROP_LYE_IDX,\n	CRTC_PROP_DISP_MODE_IDX,\n	CRTC_PROP_PRES_FENCE_IDX,\n"),
    ("misread-aosp-ccorr-as-hwc-metadata", CRTC,
     "	CRTC_PROP_PARTIAL_UPDATE_ENABLE,\n};",
     "	CRTC_PROP_PARTIAL_UPDATE_ENABLE,\n	CRTC_PROP_AOSP_CCORR_LINEAR,\n};"),
    ("short-circuit-metadata-prop-scan", CRTC,
     "		if (state->prop_val[mtk_crtc_hwc_props[i]])\n			return true;\n",
     "		if (false)\n			return true;\n"),
    ("state-classifier-ignores-crtc-index", CRTC,
     "	mtk_crtc = to_mtk_crtc(crtc);\n	if (drm_crtc_index(crtc) != 0 || mtk_crtc->is_dual_pipe)\n		return false;\n",
     "	mtk_crtc = to_mtk_crtc(crtc);\n	if (mtk_crtc->is_dual_pipe)\n		return false;\n"),
    ("allow-dual-pipe-standard-kms", CRTC,
     "	if (drm_crtc_index(crtc) != 0 || mtk_crtc->is_dual_pipe)\n", "	if (drm_crtc_index(crtc) != 0)\n"),
    ("crtc-classifier-reads-stale-state", CRTC,
     "	return mtk_crtc_state_is_standard_kms(crtc, crtc->state);\n", "	return true;\n"),
    ("drop-ovl-upper-bound", CRTC,
     "		if (layer_num <= 0 || plane_index >= (unsigned int)layer_num)\n			return NULL;\n",
     "		if (layer_num <= 0)\n			return NULL;\n"),
    ("drop-first-ovl-type-check", CRTC,
     "	comp = mtk_crtc_get_comp(crtc, 0, 0);\n	if (!comp || mtk_ddp_comp_get_type(comp->id) != MTK_DISP_OVL)\n		return NULL;",
     "	comp = mtk_crtc_get_comp(crtc, 0, 0);\n	if (!comp)\n		return NULL;"),
    ("drop-second-ovl-type-check", CRTC,
     "		comp = mtk_crtc_get_comp(crtc, 0, 1);\n		if (!comp || mtk_ddp_comp_get_type(comp->id) != MTK_DISP_OVL)\n			return NULL;",
     "		comp = mtk_crtc_get_comp(crtc, 0, 1);\n		if (!comp)\n			return NULL;"),
    ("drop-ovl-layer-bound-assert", CRTC,
     "	BUILD_BUG_ON(PRIMARY_OVL_PHY_LAYER_NR > OVL_LAYER_NR);\n", ""),
    ("raw-plane-index-on-update", CRTC,
     "				mtk_ddp_comp_layer_config(comp, ovl_idx, plane_state,\n",
     "				mtk_ddp_comp_layer_config(comp, plane_index, plane_state,\n"),
    ("conditional-layer-off", CRTC,
     "		} else if (mtk_crtc_is_standard_kms(crtc)) {",
     "		} else if (!plane_state->crtc && mtk_crtc_is_standard_kms(crtc)) {"),
    ("raw-plane-index-on-disable", CRTC,
     "				mtk_ddp_comp_layer_off(ovl, ovl_idx, 0,\n",
     "				mtk_ddp_comp_layer_off(ovl, plane_index, 0,\n"),
    ("leave-clipped-plane-on-screen", CRTC,
     "	} else if (!plane_state->pending.enable && !need_skip &&\n		   plane_state->comp_state.comp_id == 0 &&\n		   mtk_crtc_is_standard_kms(crtc)) {\n		unsigned int ovl_idx = 0;\n\n		comp = mtk_crtc_std_kms_ovl(crtc, plane_index, &ovl_idx);\n		if (comp)\n			mtk_ddp_comp_layer_off(comp, ovl_idx, 0, cmdq_handle);\n		else if (plane_index != PRIMARY_OVL_PHY_LAYER_NR - 1 ||\n			 state->lye_state.scn[0] != ONE_SCALING)\n			DDPPR_ERR(\"%s: no OVL window for plane %u\\n\",\n				__func__, plane_index);\n",
     ""),
    ("keep-stale-comp-state-on-update", CRTC,
     "	mtk_crtc_std_kms_drop_comp_state(crtc, plane_state);\n\n	if (comp && !need_skip)\n", "	if (comp && !need_skip)\n"),
    ("keep-stale-comp-state-on-disable", CRTC,
     "	mtk_crtc_std_kms_drop_comp_state(crtc, plane_state);\n	DDPINFO(\"%s+ plane_id:%d, comp_id:%d, comp_id:%d\\n\", __func__,\n",
     "	DDPINFO(\"%s+ plane_id:%d, comp_id:%d, comp_id:%d\\n\", __func__,\n"),
    ("drop-comp-state-for-legacy-hwc", CRTC,
     "	if (!mtk_crtc_is_standard_kms(crtc))\n		return;\n\n	DDPDBG(", "	DDPDBG("),
    ("replay-stale-lyeblob", CRTC,
     "		if (standard_kms)\n			break;\n", ""),
    ("drop-mode-idx-derivation", CRTC,
     "			new_mtk_state->prop_val[CRTC_PROP_DISP_MODE_IDX] = idx;\n", ""),
    ("derive-mode-idx-over-userspace", CRTC,
     "	    !new_mtk_state->mode_idx_set) {\n", "	    true) {\n"),
    ("skip-derivation-when-idx-matches", CRTC,
     "	    !new_mtk_state->mode_idx_set) {\n",
     "	    old_mtk_state->prop_val[CRTC_PROP_DISP_MODE_IDX] ==\n	    new_mtk_state->prop_val[CRTC_PROP_DISP_MODE_IDX]) {\n"),
    ("never-mark-mode-idx-written", CRTC,
     "			if (i == CRTC_PROP_DISP_MODE_IDX)\n				crtc_state->mode_idx_set = true;\n", ""),
    ("carry-mode-idx-written-across-frames", CRTC,
     "		state->mode_idx_set = false;\n", ""),
    ("drop-mode-idx-preservation", CRTC,
     "		if (mtk_crtc->res_switch || mtk_crtc->skip_unnecessary_switch ||\n		    !hwc_active)\n",
     "		if (mtk_crtc->res_switch || mtk_crtc->skip_unnecessary_switch)\n"),
    ("mode-idx-carried-by-lye-idx-only", CRTC,
     "		    !hwc_active)\n",
     "		    old_state->prop_val[CRTC_PROP_LYE_IDX] == 0)\n"),
    ("carry-hwc-metadata-after-hwc-exit", CRTC,
     "		if (hwc_active) {\n", "		if (true) {\n"),
    ("wedge-doze-active-after-hwc-exit", CRTC,
     "		if (hwc_active) {\n"
     "			state->prop_val[CRTC_PROP_DOZE_ACTIVE] =\n"
     "				old_state->prop_val[CRTC_PROP_DOZE_ACTIVE];\n"
     "			state->prop_val[CRTC_PROP_PRES_FENCE_IDX] =\n"
     "				old_state->prop_val[CRTC_PROP_PRES_FENCE_IDX];\n"
     "			state->prop_val[CRTC_PROP_PARTIAL_UPDATE_ENABLE] =\n"
     "				old_state->prop_val[CRTC_PROP_PARTIAL_UPDATE_ENABLE];\n"
     "		}\n",
     "		state->prop_val[CRTC_PROP_DOZE_ACTIVE] =\n"
     "			old_state->prop_val[CRTC_PROP_DOZE_ACTIVE];\n"
     "		if (hwc_active) {\n"
     "			state->prop_val[CRTC_PROP_PRES_FENCE_IDX] =\n"
     "				old_state->prop_val[CRTC_PROP_PRES_FENCE_IDX];\n"
     "			state->prop_val[CRTC_PROP_PARTIAL_UPDATE_ENABLE] =\n"
     "				old_state->prop_val[CRTC_PROP_PARTIAL_UPDATE_ENABLE];\n"
     "		}\n"),
    ("wedge-present-fence-after-hwc-exit", CRTC,
     "		if (hwc_active) {\n"
     "			state->prop_val[CRTC_PROP_DOZE_ACTIVE] =\n"
     "				old_state->prop_val[CRTC_PROP_DOZE_ACTIVE];\n"
     "			state->prop_val[CRTC_PROP_PRES_FENCE_IDX] =\n"
     "				old_state->prop_val[CRTC_PROP_PRES_FENCE_IDX];\n"
     "			state->prop_val[CRTC_PROP_PARTIAL_UPDATE_ENABLE] =\n"
     "				old_state->prop_val[CRTC_PROP_PARTIAL_UPDATE_ENABLE];\n"
     "		}\n",
     "		state->prop_val[CRTC_PROP_PRES_FENCE_IDX] =\n"
     "			old_state->prop_val[CRTC_PROP_PRES_FENCE_IDX];\n"
     "		if (hwc_active) {\n"
     "			state->prop_val[CRTC_PROP_DOZE_ACTIVE] =\n"
     "				old_state->prop_val[CRTC_PROP_DOZE_ACTIVE];\n"
     "			state->prop_val[CRTC_PROP_PARTIAL_UPDATE_ENABLE] =\n"
     "				old_state->prop_val[CRTC_PROP_PARTIAL_UPDATE_ENABLE];\n"
     "		}\n"),
    ("wedge-partial-update-after-hwc-exit", CRTC,
     "		if (hwc_active) {\n"
     "			state->prop_val[CRTC_PROP_DOZE_ACTIVE] =\n"
     "				old_state->prop_val[CRTC_PROP_DOZE_ACTIVE];\n"
     "			state->prop_val[CRTC_PROP_PRES_FENCE_IDX] =\n"
     "				old_state->prop_val[CRTC_PROP_PRES_FENCE_IDX];\n"
     "			state->prop_val[CRTC_PROP_PARTIAL_UPDATE_ENABLE] =\n"
     "				old_state->prop_val[CRTC_PROP_PARTIAL_UPDATE_ENABLE];\n"
     "		}\n",
     "		state->prop_val[CRTC_PROP_PARTIAL_UPDATE_ENABLE] =\n"
     "			old_state->prop_val[CRTC_PROP_PARTIAL_UPDATE_ENABLE];\n"
     "		if (hwc_active) {\n"
     "			state->prop_val[CRTC_PROP_DOZE_ACTIVE] =\n"
     "				old_state->prop_val[CRTC_PROP_DOZE_ACTIVE];\n"
     "			state->prop_val[CRTC_PROP_PRES_FENCE_IDX] =\n"
     "				old_state->prop_val[CRTC_PROP_PRES_FENCE_IDX];\n"
     "		}\n"),
    ("trust-null-private-in-duplicate-state", CRTC,
     "		hwc_active = IS_ERR_OR_NULL(priv) ||\n"
     "			mtk_drm_hwc_session_active(priv);\n",
     "		hwc_active = mtk_drm_hwc_session_active(priv);\n"),
    ("blank-panel-on-vrefresh-switch", CRTC,
     "	if (seamless_vrefresh &&\n	    mtk_crtc_can_seamless_vfp(crtc, &old_state->mode, mode)) {\n",
     "	if (false) {\n"),
    ("seamless-without-vfp-timing-check", CRTC,
     "	if (seamless_vrefresh &&\n	    mtk_crtc_can_seamless_vfp(crtc, &old_state->mode, mode)) {\n",
     "	if (seamless_vrefresh) {\n"),
    ("seamless-on-cmd-panel", CRTC,
     "	if (mtk_crtc_is_frame_trigger_mode(crtc))\n		return false;\n", ""),
    ("seamless-ignores-clock-change", CRTC,
     "	if (old_mode->clock != new_mode->clock ||\n",
     "	if (false ||\n"),
    ("mode-idx-fuzzy-match", CRTC,
     "		if (mtk_mode_timing_equal(avail, mode))\n",
     "		if (avail->hdisplay == mode->hdisplay)\n"),
    ("hwc-skip-switch-clobbers-standard-kms", CRTC,
     "	if (!standard_kms) {\n		if (mtk_crtc->res_switch || mtk_crtc->skip_unnecessary_switch) {\n",
     "	if (true) {\n		if (mtk_crtc->res_switch || mtk_crtc->skip_unnecessary_switch) {\n"),
    ("seamless-across-resolution-change", CRTC,
     "		old_state->mode.hdisplay == new_state->mode.hdisplay &&\n		old_state->mode.vdisplay == new_state->mode.vdisplay &&\n", ""),
    ("seamless-while-inactive", CRTC,
     "		new_state->mode_changed && old_state->active &&\n		new_state->active && !new_state->connectors_changed &&\n		!new_state->active_changed &&\n",
     "		new_state->mode_changed &&\n"),
    ("seamless-for-legacy-hwc", CRTC,
     "	seamless_vrefresh = standard_kms &&\n",
     "	seamless_vrefresh = true &&\n"),
    ("mode-check-ignores-hwc-session", CRTC,
     "	standard_kms = mtk_crtc_state_is_standard_kms(crtc, new_state);\n",
     "	standard_kms = new_mtk_state->prop_val[CRTC_PROP_LYE_IDX] == 0;\n"),
    ("derive-mode-idx-for-legacy-hwc", CRTC,
     "	if (new_state->mode_changed && standard_kms &&\n",
     "	if (new_state->mode_changed &&\n"),
    ("ignore-mode-changed", CRTC,
     "	if (new_state->mode_changed && standard_kms &&\n", "	if (false &&\n"),
    ("unbounded-mode-search", CRTC,
     "	if (!mtk_crtc->avail_modes)\n		return UINT_MAX;\n\n	for (i = 0; i < mtk_crtc->avail_modes_num; i++) {\n",
     "	for (i = 0; i < UINT_MAX; i++) {\n"),
    ("flush-in-flight-event-in-begin", CRTC,
     "		spin_lock_irqsave(&crtc->dev->event_lock, event_flags);\n		if (vblank_ret != 0 && standard_kms) {",
     "		if (mtk_crtc->event)\n			mtk_crtc_flush_pending_event(crtc, NULL);\n		spin_lock_irqsave(&crtc->dev->event_lock, event_flags);\n		if (vblank_ret != 0 && standard_kms) {"),
    ("install-event-without-lock", CRTC,
     "		spin_lock_irqsave(&crtc->dev->event_lock, event_flags);\n", ""),
    ("double-vblank-get", CRTC,
     "		vblank_ret = drm_crtc_vblank_get(crtc);\n",
     "		vblank_ret = drm_crtc_vblank_get(crtc);\n		drm_crtc_vblank_get(crtc);\n"),
    ("unconditional-vblank-put", CRTC,
     "			if (mtk_crtc->event_has_vblank_ref) {\n				drm_crtc_vblank_put(crtc);\n				mtk_crtc->event_has_vblank_ref = false;\n			}\n",
     "			drm_crtc_vblank_put(crtc);\n"),
    ("clear-event-after-send", CRTC,
     "			WRITE_ONCE(mtk_crtc->event, NULL);\n			drm_crtc_send_vblank_event(crtc, ev);\n",
     "			drm_crtc_send_vblank_event(crtc, ev);\n			WRITE_ONCE(mtk_crtc->event, NULL);\n"),
    ("check-pending-vblank-outside-lock", CRTC,
     "	spin_lock_irqsave(&crtc->dev->event_lock, flags);\n	if (mtk_crtc->pending_needs_vblank) {\n		mtk_crtc->pending_needs_vblank = false;\n",
     "	if (!mtk_crtc->pending_needs_vblank)\n		return;\n	mtk_crtc->pending_needs_vblank = false;\n	spin_lock_irqsave(&crtc->dev->event_lock, flags);\n	if (true) {\n"),
    ("never-wake-event-waiters", CRTC,
     "	if (sent)\n		wake_up_all(&mtk_crtc->event_wq);\n}\n\nstatic void mtk_crtc_flush_pending_event",
     "}\n\nstatic void mtk_crtc_flush_pending_event"),
    ("unbounded-event-drain", CRTC,
     "	if (wait_event_timeout(mtk_crtc->event_wq,\n			       !READ_ONCE(mtk_crtc->event),\n			       msecs_to_jiffies(MTK_CRTC_EVENT_DRAIN_MS)) > 0)\n		return;\n",
     "	wait_event(mtk_crtc->event_wq, !READ_ONCE(mtk_crtc->event));\n	return;\n"),
    ("never-flush-wedged-event", CRTC,
     "	mtk_crtc_flush_pending_event(crtc, NULL);\n}\n\nstatic void mtk_drm_finish_page_flip",
     "}\n\nstatic void mtk_drm_finish_page_flip"),
    ("strand-event-on-screen-off", CRTC,
     "	if (crtc->state && !crtc->state->active)\n		mtk_crtc_flush_pending_event(crtc, crtc->state);\n\n", ""),
    ("strand-event-on-skipped-frame", CRTC,
     "\t\tmtk_crtc_flush_pending_event(crtc, crtc_state);\n\t\treturn;\n",
     "\t\treturn;\n"),
    ("strand-event-on-flush-error", CRTC,
     "	if (!armed && standard_kms)\n		mtk_crtc_flush_pending_event(crtc, crtc_state);\n", ""),
    ("arm-event-before-gce-flush", CRTC,
     "	bool armed = false;\n", "	bool armed = true;\n"),
    ("arm-standard-kms-vblank-in-begin", CRTC,
     "			mtk_crtc->event_has_vblank_ref = vblank_ret == 0;\n",
     "			mtk_crtc->event_has_vblank_ref = vblank_ret == 0;\n"
     "			if (standard_kms)\n				mtk_crtc->pending_needs_vblank = true;\n"),
    ("never-arm-standard-kms-vblank", CRTC,
     "	armed = true;\n	if (standard_kms)\n		mtk_crtc_arm_std_kms_vblank(crtc);\n",
     "	armed = true;\n"),
    ("arm-vblank-for-legacy-hwc", CRTC,
     "	armed = true;\n	if (standard_kms)\n		mtk_crtc_arm_std_kms_vblank(crtc);\n",
     "	armed = true;\n	mtk_crtc_arm_std_kms_vblank(crtc);\n"),
    ("reevaluate-standard-kms-before-arming", CRTC,
     "	armed = true;\n	if (standard_kms)\n		mtk_crtc_arm_std_kms_vblank(crtc);\n",
     "	armed = true;\n	if (mtk_crtc_is_standard_kms(crtc))\n		mtk_crtc_arm_std_kms_vblank(crtc);\n"),
    ("reevaluate-standard-kms-mid-flush", CRTC,
     "	if (!standard_kms) {\n		unsigned long flush_flags;\n",
     "	if (!mtk_crtc_is_standard_kms(crtc)) {\n		unsigned long flush_flags;\n"),
    ("reevaluate-standard-kms-on-flush-error", CRTC,
     "	if (!armed && standard_kms)\n", "	if (!armed && mtk_crtc_is_standard_kms(crtc))\n"),
    ("classify-standard-kms-after-skipped-frame", CRTC,
     "	struct cmdq_pkt *cmdq_handle = state->cmdq_handle;\n"
     "	const bool standard_kms = mtk_crtc_is_standard_kms(crtc);\n",
     "	struct cmdq_pkt *cmdq_handle = state->cmdq_handle;\n"),
    ("classify-before-lyeblob-list-mutex", CRTC,
     "	mutex_lock(&mtk_drm->lyeblob_list_mutex);\n"
     "	standard_kms = mtk_crtc_is_standard_kms(crtc);\n",
     "	standard_kms = mtk_crtc_is_standard_kms(crtc);\n"
     "	mutex_lock(&mtk_drm->lyeblob_list_mutex);\n"),
    ("clear-vblank-ref-with-live-event", CRTC,
     "			if (!mtk_crtc->event)\n				mtk_crtc->event_has_vblank_ref = false;\n",
     "			mtk_crtc->event_has_vblank_ref = false;\n"),
    ("arm-standard-kms-vblank-before-cmdq-submit", CRTC,
     "#ifndef DRM_CMDQ_DISABLE\n#ifdef MTK_DRM_CMDQ_ASYNC\n"
     "	ret = mtk_crtc_gce_flush(crtc, ddp_cmdq_cb, cb_data, cmdq_handle);\n",
     "	if (standard_kms)\n		mtk_crtc_arm_std_kms_vblank(crtc);\n"
     "#ifndef DRM_CMDQ_DISABLE\n#ifdef MTK_DRM_CMDQ_ASYNC\n"
     "	ret = mtk_crtc_gce_flush(crtc, ddp_cmdq_cb, cb_data, cmdq_handle);\n"),
    ("arm-standard-kms-vblank-without-event-lock", CRTC,
     "	spin_lock_irqsave(&crtc->dev->event_lock, flags);\n"
     "	if (mtk_crtc->event)\n		mtk_crtc->pending_needs_vblank = true;\n"
     "	spin_unlock_irqrestore(&crtc->dev->event_lock, flags);\n",
     "	if (mtk_crtc->event)\n		mtk_crtc->pending_needs_vblank = true;\n"),
    ("arm-standard-kms-vblank-without-event", CRTC,
     "	if (mtk_crtc->event)\n		mtk_crtc->pending_needs_vblank = true;\n"
     "	spin_unlock_irqrestore(&crtc->dev->event_lock, flags);\n",
     "	mtk_crtc->pending_needs_vblank = true;\n"
     "	spin_unlock_irqrestore(&crtc->dev->event_lock, flags);\n"),
    ("warn-on-standard-kms", CRTC,
     "		if (!standard_kms &&\n		    mtk_crtc_check_valid_commit(crtc, crtc_state) == false) {",
     "		if (mtk_crtc_check_valid_commit(crtc, crtc_state) == false) {"),
    ("hardcode-hrt-weight", CRTC,
     "		if (standard_kms)\n			pan_disp_frame_weight =\n				mtk_crtc_std_kms_frame_weight(crtc);\n", ""),
    ("unbounded-hrt-layer-count", CRTC,
     "	for (i = 0; i < mtk_crtc->layer_nr && i < PRIMARY_OVL_PHY_LAYER_NR; i++) {\n",
     "	for (i = 0; i < mtk_crtc->layer_nr; i++) {\n"),
    ("zero-hrt-bandwidth", CRTC,
     "	return active * 100;\n", "	return 4;\n"),
    ("nonblock-without-inflight-guard", DRIVER,
     "	if (mtk_atomic_event_pending(state) ||\n	    atomic_cmpxchg(&private->nonblock_inflight, 0, 1) != 0) {\n		drm_atomic_helper_unprepare_planes(drm, state);\n		return -EBUSY;\n	}\n\n",
     ""),
    ("nonblock-ignores-live-event", DRIVER,
     "	if (mtk_atomic_event_pending(state) ||\n", "	if (false ||\n"),
    ("nonblock-event-scan-skips-crtcs", DRIVER,
     "		if (READ_ONCE(to_mtk_crtc(crtc)->event))\n			return true;\n", ""),
    ("leak-planes-on-nonblock-busy", DRIVER,
     "		drm_atomic_helper_unprepare_planes(drm, state);\n		return -EBUSY;\n",
     "		return -EBUSY;\n"),
    ("leak-inflight-on-alloc-failure", DRIVER,
     "	if (!job) {\n		atomic_set_release(&private->nonblock_inflight, 0);\n		drm_atomic_helper_unprepare_planes(drm, state);\n		return -ENOMEM;\n	}\n",
     "	if (!job)\n		return -ENOMEM;\n"),
    ("leak-inflight-on-swap-failure", DRIVER,
     "		kfree(job);\n		atomic_set_release(&private->nonblock_inflight, 0);\n		drm_atomic_helper_unprepare_planes(drm, state);\n		return ret;\n",
     "		kfree(job);\n		return ret;\n"),
    ("release-inflight-before-commit-completes", DRIVER,
     "	mutex_unlock(&private->commit.lock);\n\n	atomic_set_release(&private->nonblock_inflight, 0);\n",
     "	atomic_set_release(&private->nonblock_inflight, 0);\n	mutex_unlock(&private->commit.lock);\n"),
    ("never-release-inflight", DRIVER,
     "	mutex_unlock(&private->commit.lock);\n\n	atomic_set_release(&private->nonblock_inflight, 0);\n",
     "	mutex_unlock(&private->commit.lock);\n"),
    ("drop-nonblock-inflight-init", DRIVER,
     "	atomic_set(&private->nonblock_inflight, 0);\n", ""),
    ("nonblock-across-mode-idx-change", DRIVER,
     "		if (to_mtk_crtc_state(old_crtc_state)->prop_val[CRTC_PROP_DISP_MODE_IDX] !=\n		    to_mtk_crtc_state(crtc_state)->prop_val[CRTC_PROP_DISP_MODE_IDX])\n			return false;\n",
     ""),
    ("leak-workqueue-on-probe-failure", DRIVER,
     "err_wq:\n	if (private->nonblock_worker) {\n		kthread_destroy_worker(private->nonblock_worker);\n		private->nonblock_worker = NULL;\n	}\n	if (private->nonblock_cleanup_wq) {\n		destroy_workqueue(private->nonblock_cleanup_wq);\n		private->nonblock_cleanup_wq = NULL;\n	}\n	return ret;\n",
     "	return ret;\n"),
    ("destroy-workqueue-after-kms-deinit", DRIVER,
     "	drm_dev_unregister(drm);\n\n	if (private->nonblock_worker) {\n		kthread_destroy_worker(private->nonblock_worker);\n		private->nonblock_worker = NULL;\n	}\n	if (private->nonblock_cleanup_wq) {\n		destroy_workqueue(private->nonblock_cleanup_wq);\n		private->nonblock_cleanup_wq = NULL;\n	}\n\n	mtk_drm_kms_deinit(drm);\n	drm_dev_put(drm);\n",
     "	drm_dev_unregister(drm);\n	mtk_drm_kms_deinit(drm);\n	drm_dev_put(drm);\n\n	if (private->nonblock_worker) {\n		kthread_destroy_worker(private->nonblock_worker);\n		private->nonblock_worker = NULL;\n	}\n	if (private->nonblock_cleanup_wq) {\n		destroy_workqueue(private->nonblock_cleanup_wq);\n		private->nonblock_cleanup_wq = NULL;\n	}\n"),
    ("plane-check-ignores-hwc-session", PLANE,
     "	if (mtk_crtc_state_is_standard_kms(new_state->crtc, crtc_state)) {\n",
     "	if (to_mtk_crtc_state(crtc_state)->prop_val[CRTC_PROP_LYE_IDX] == 0) {\n"),
    ("ungate-plane-check", PLANE,
     "	if (mtk_crtc_state_is_standard_kms(new_state->crtc, crtc_state)) {\n",
     "	if (true) {\n"),
    ("pending-vblank-without-event-lock", CRTC,
     "	if (!standard_kms) {\n		unsigned long flush_flags;\n\n		spin_lock_irqsave(&crtc->dev->event_lock, flush_flags);\n		if (mtk_crtc->event)\n			mtk_crtc->pending_needs_vblank = true;\n		spin_unlock_irqrestore(&crtc->dev->event_lock, flush_flags);\n	}\n",
     "	if (mtk_crtc->event)\n		mtk_crtc->pending_needs_vblank = true;\n"),
    ("arm-standard-kms-vblank-twice", CRTC,
     "	if (!standard_kms) {\n		unsigned long flush_flags;\n",
     "	if (true) {\n		unsigned long flush_flags;\n"),
    ("nonblock-fields-mid-private-struct", DRIVER_H,
     "	unsigned int seg_id;\n\n	struct kthread_worker *nonblock_worker;\n	atomic_t nonblock_inflight;\n	struct drm_file *mtk_hwc_file;\n	struct workqueue_struct *nonblock_cleanup_wq;\n};",
     "	struct kthread_worker *nonblock_worker;\n	atomic_t nonblock_inflight;\n	struct drm_file *mtk_hwc_file;\n	struct workqueue_struct *nonblock_cleanup_wq;\n	unsigned int seg_id;\n};"),
    ("hwc-session-owner-mid-private-struct", DRIVER_H,
     "	atomic_t nonblock_inflight;\n	struct drm_file *mtk_hwc_file;\n	struct workqueue_struct *nonblock_cleanup_wq;\n};",
     "	struct drm_file *mtk_hwc_file;\n	atomic_t nonblock_inflight;\n	struct workqueue_struct *nonblock_cleanup_wq;\n};"),
    ("cleanup-wq-mid-private-struct", DRIVER_H,
     "	struct drm_file *mtk_hwc_file;\n	struct workqueue_struct *nonblock_cleanup_wq;\n};",
     "	struct workqueue_struct *nonblock_cleanup_wq;\n	struct drm_file *mtk_hwc_file;\n};"),
    ("event-fields-mid-crtc-struct", CRTC_H,
     "	bool resume_frame;\n	unsigned int hwvsync_en;\n	struct drm_file *hwvsync_owner;\n	bool event_has_vblank_ref;\n	wait_queue_head_t event_wq;\n	bool std_kms_vblank_defer;\n	ktime_t std_kms_vblank_handled_time;\n	atomic_t pending_bl_level;\n};",
     "	bool event_has_vblank_ref;\n	wait_queue_head_t event_wq;\n	bool std_kms_vblank_defer;\n	ktime_t std_kms_vblank_handled_time;\n	atomic_t pending_bl_level;\n	bool resume_frame;\n	unsigned int hwvsync_en;\n	struct drm_file *hwvsync_owner;\n};"),
    ("vblank-irq-ignores-handle-return", CRTC,
     "	if (drm_crtc_handle_vblank(&mtk_crtc->base))\n		mtk_drm_crtc_on_vblank_handled(mtk_crtc, ktime);",
     "	drm_crtc_handle_vblank(&mtk_crtc->base);\n	mtk_drm_crtc_on_vblank_handled(mtk_crtc, ktime);"),
    ("disable-drops-std-kms-vblank-clear", CRTC,
     "	drm_crtc_vblank_off(crtc);\n	mtk_crtc_clear_std_kms_vblank(crtc);",
     "	drm_crtc_vblank_off(crtc);"),
    ("mode-idx-mid-crtc-state-struct", CRTC_H,
     "	bool doze_changed;\n	bool mode_idx_set;\n};",
     "	bool mode_idx_set;\n	bool doze_changed;\n};"),
    ("vfp-idle-applied-mid-idlemgr-struct", LOWPOWER_H,
     "	int cur_lp_cust_mode;\n	bool vfp_idle_applied;\n};",
     "	bool vfp_idle_applied;\n	int cur_lp_cust_mode;\n};"),
    ("drop-nonblock-worker-wakeup", DRIVER,
     "\t\t\tsched_set_fifo_low(worker->task);\n\t\t\twake_up_process(worker->task);\n",
     "\t\t\tsched_set_fifo_low(worker->task);\n"),
    ("drop-standard-kms-vfp-idle-guard", LOWPOWER,
     "\t\tif (!standard_kms)\n\t\t\tmtk_ddp_comp_io_cmd(comp, handle, DSI_VFP_IDLE_MODE,\n\t\t\t\t\t    &vfp_applied);\n",
     "\t\tmtk_ddp_comp_io_cmd(comp, handle, DSI_VFP_IDLE_MODE,\n\t\t\t\t    &vfp_applied);\n"),
    ("drop-esd-toctou-defer", RECOVERY,
     "\t\tif (!check_te && !te_timeout && READ_ONCE(esd_ctx->chk_active) &&\n"
     "\t\t    defer_ms < 30000 &&\n"
     "\t\t    (atomic_read(&private->nonblock_inflight) ||\n"
     "\t\t     (!mtk_drm_is_idle(crtc) &&\n"
     "\t\t      time_before(jiffies,\n"
     "\t\t\t\t  READ_ONCE(esd_ctx->last_commit_jiffies) +\n"
     "\t\t\t\t  msecs_to_jiffies(150))))) {\n"
     "\t\t\tDDP_MUTEX_UNLOCK(&mtk_crtc->lock, __func__, __LINE__);\n"
     "\t\t\tmutex_unlock(&private->commit.lock);\n"
     "\t\t\tif (kthread_should_stop())\n"
     "\t\t\t\tbreak;\n"
     "\t\t\tdefer_ms += ESD_CHECK_PERIOD;\n"
     "\t\t\tcontinue;\n"
     "\t\t}\n",
     ""),
    ("esd-defer-clears-target-time-idle", RECOVERY,
     "\t\t\t\tmsleep(500);\n\t\t\t\tdefer_ms += 500;\n",
     "\t\t\t\tatomic_set(&esd_ctx->target_time, 0);\n\t\t\t\tmsleep(500);\n\t\t\t\tdefer_ms += 500;\n"),
    ("esd-defer-skips-idle-gate", RECOVERY,
     "\t\t\t       (atomic_read(&private->nonblock_inflight) ||\n"
     "\t\t\t\t(!mtk_drm_is_idle(crtc) &&\n",
     "\t\t\t       (atomic_read(&private->nonblock_inflight) ||\n"
     "\t\t\t\t(\n"),
)


PRESERVED = (
    (DRIVER, "mtk_atomic_commit_hw_locked", (
        "if (mtk_atomic_skip_config(state)) {",
        "drm_atomic_helper_commit_modeset_disables(drm, state);",
        "drm_atomic_helper_commit_modeset_enables(drm, state);")),
    (DRIVER, "mtk_atomic_commit", (
        "flush_work(&private->commit.work);",
        "ret = drm_atomic_helper_swap_state(state, 0);",
        "mtk_atomic_complete(private, state);")),
    (PLANE, "mtk_plane_atomic_update", (
        "for (i = 0; i < PLANE_PROP_MAX; i++)\n\t\tstate->pending.prop_val[i] = state->prop_val[i];",
        "wmb(); /* Make sure the above parameters are set before update */",
        "state->pending.dirty = true;")),
    (PLANE, "mtk_plane_atomic_check", (
        "if (mtk_crtc->res_switch && (drm_crtc_index(new_state->crtc) == 0)) {",
        "return drm_atomic_helper_check_plane_state(")),
    (CRTC, "mtk_drm_crtc_plane_update", (
        "comp = mtk_crtc_get_plane_comp(crtc, plane_state);\n\t\t\tif (comp)\n\t\t\t\tmtk_ddp_comp_layer_config(comp, plane_index, plane_state,",
        "if (mtk_crtc->is_dual_pipe) {")),
    (CRTC, "mtk_drm_crtc_plane_disable", (
        "if (comp_state->comp_id) {",
        "if (!state->crtc && comp) {",
        "mtk_ddp_comp_layer_off(comp, plane->index, 0, cmdq_handle);")),
    (CRTC, "mtk_drm_crtc_atomic_begin", (
        "mtk_crtc->event = state->base.event;",
        "state->base.event = NULL;",
        "DRM_ERROR(\"new event while there is still a pending event\\n\");")),
    (CRTC, "mtk_crtc_update_ddp_state", (
        "mtk_crtc_update_hrt_state(crtc, lyeblob_ids->frame_weight,",
        "mtk_crtc_update_hrt_state(crtc, pan_disp_frame_weight, NULL,")),
    (CRTC, "mtk_drm_crtc_mode_check", (
        "if (mtk_crtc->res_switch || mtk_crtc->skip_unnecessary_switch) {",
        "copy_drm_disp_mode(mode, &new_state->mode);")),
)


def definition(source, name):
    pattern = r"^(?:[A-Za-z_][\w \t\*]*?\b)?" + re.escape(name) + r"\s*\("
    for match in re.finditer(pattern, source, re.M):
        cursor = source.index("(", match.start())
        depth = 1
        cursor += 1
        while depth:
            depth += (source[cursor] == "(") - (source[cursor] == ")")
            cursor += 1
        while source[cursor] in " \t\n":
            cursor += 1
        if source[cursor] == "{":
            return match.start(), cursor
    raise ValueError("missing function: " + name)


def function(source, name):
    start, opening = definition(source, name)
    depth = 1
    end = opening + 1
    while depth:
        depth += (source[end] == "{") - (source[end] == "}")
        end += 1
    return source[start:end]


def structure(source, name):
    match = re.search(r"^" + re.escape(name) + r" \{", source, re.M)
    if not match:
        raise ValueError("missing structure: " + name)
    opening = source.index("{", match.start())
    depth = 1
    end = opening + 1
    while depth:
        depth += (source[end] == "{") - (source[end] == "}")
        end += 1
    return source[match.start():end]


def strip_comments(text):
    return re.sub(r"//[^\n]*", " ", re.sub(r"/\*.*?\*/", " ", text, flags=re.S))


def check_invariants(sources):
    for name, target, snippets in REQUIRED:
        body = function(sources[name], target)
        for snippet in snippets:
            if snippet not in body:
                raise ValueError(f"{name}:{target} lost invariant: {snippet.strip()}")
    for name, target, field in HEADER_FIELDS:
        if field not in structure(sources[name], target):
            raise ValueError(f"{name}:{target} lost field: {field}")
    for name, target, tail in HEADER_TAILS:
        if not structure(sources[name], target).endswith(tail):
            raise ValueError(f"{name}:{target} does not keep the mindone fields at its end")
    for name, target, sequence in ORDERED:
        if target == "_ddp_cmdq_cb":
            src = sources[name]
            start = src.index("static void _ddp_cmdq_cb")
            body = src[start:src.index("static void ddp_cmdq_cb_blocking", start)]
        else:
            body = function(sources[name], target)
        position = -1
        for snippet in sequence:
            if snippet not in body:
                raise ValueError(f"{name}:{target} lost ordered step: {snippet.strip()}")
            found = body.index(snippet)
            if found <= position:
                raise ValueError(f"{name}:{target} out of order at: {snippet.strip()}")
            position = found
    for name, target, snippet, expected in SINGLE:
        body = strip_comments(function(sources[name], target))
        if body.count(snippet) != expected:
            raise ValueError(f"{name}:{target} expects {expected} x {snippet}, found {body.count(snippet)}")
    blend = re.search(r"#define MTK_DRM_STD_KMS_BLEND_MODES(.*?)\n\n", sources[PLANE], re.S)
    if not blend:
        raise ValueError("missing MTK_DRM_STD_KMS_BLEND_MODES")
    for mode in ("DRM_MODE_BLEND_PIXEL_NONE", "DRM_MODE_BLEND_PREMULTI", "DRM_MODE_BLEND_COVERAGE"):
        if "BIT(" + mode + ")" not in blend.group(1):
            raise ValueError("blend mode mask lost " + mode)
    if not re.search(r"^#define MTK_CRTC_EVENT_DRAIN_MS \d+U$", sources[CRTC], re.M):
        raise ValueError("missing bounded MTK_CRTC_EVENT_DRAIN_MS")
    table = re.search(r"mtk_crtc_hwc_props\[\] = \{(.*?)\n\};", sources[CRTC], re.S)
    if not table:
        raise ValueError("missing mtk_crtc_hwc_props table")
    classified = re.findall(r"\n\t(CRTC_PROP_\w+),", table.group(1))
    for prop in HWC_METADATA_PROPS:
        if prop not in classified:
            raise ValueError("MTK HWC metadata property not classified: " + prop)
    for prop in ("CRTC_PROP_DISP_MODE_IDX", "CRTC_PROP_COLOR_TRANSFORM",
                 "CRTC_PROP_HBM_ENABLE", "CRTC_PROP_HDR_ENABLE",
                 "CRTC_PROP_DYNAMIC_WCG_OFF", "CRTC_PROP_WCG_BY_COLOR_MODE",
                 "CRTC_PROP_AOSP_CCORR_LINEAR"):
        if prop in classified:
            raise ValueError("standard-KMS property misread as MTK HWC: " + prop)
    legacy = (
        (PLANE, "mtk_plane_atomic_update", "mtk_plane_std_dataspace"),
        (PLANE, "mtk_plane_atomic_check", "PRIMARY_OVL_PHY_LAYER_NR"),
        (PLANE, "mtk_plane_duplicate_state", "memset(&state->comp_state"),
        (CRTC, "mtk_drm_crtc_plane_update", "mtk_crtc_std_kms_ovl"),
        (CRTC, "mtk_drm_crtc_plane_disable", "mtk_crtc_std_kms_ovl"),
        (CRTC, "mtk_crtc_std_kms_drop_comp_state", "plane_state->comp_state.comp_id = 0;"),
        (CRTC, "mtk_crtc_update_ddp_state", "mtk_crtc_std_kms_frame_weight"),
        (CRTC, "mtk_drm_crtc_atomic_flush",
         "mtk_crtc_flush_pending_event(crtc, crtc_state);\n#ifdef DRM_CMDQ_DISABLE"),
        (CRTC, "mtk_drm_crtc_atomic_flush", "mtk_crtc_arm_std_kms_vblank"),
        (CRTC, "mtk_drm_crtc_mode_check", "new_state->mode_changed = false;"),
        (DRIVER, "mtk_atomic_commit", "mtk_atomic_wait_for_fences(drm, state, true)"),
        (DRIVER, "mtk_atomic_commit", "mtk_atomic_commit_nonblock(drm, state, wake_only)"),
    )
    for name, target, marker in legacy:
        body = function(sources[name], target)
        head = body[:body.index(marker)]
        if max(head.rfind(gate) for gate in STD_KMS_GATES) < 0:
            raise ValueError(f"{name}:{target} applies {marker} without a standard-KMS gate")
    for name, target, snippets in PRESERVED:
        body = function(sources[name], target)
        for snippet in snippets:
            if snippet not in body:
                raise ValueError(f"{name}:{target} changed the proprietary-HWC path: {snippet.strip()}")
    for name, pm_decl, pm_wire in (
        (OVL, "DEFINE_SIMPLE_DEV_PM_OPS(mtk_disp_ovl_pm_ops, NULL,",
         ".pm = pm_sleep_ptr(&mtk_disp_ovl_pm_ops),"),
        (RDMA, "DEFINE_SIMPLE_DEV_PM_OPS(mtk_disp_rdma_pm_ops, NULL,",
         ".pm = pm_sleep_ptr(&mtk_disp_rdma_pm_ops),"),
        (DDP, "DEFINE_SIMPLE_DEV_PM_OPS(mtk_ddp_pm_ops, NULL, mtk_ddp_resume);",
         ".pm = pm_sleep_ptr(&mtk_ddp_pm_ops),"),
        (DSI, "DEFINE_SIMPLE_DEV_PM_OPS(mtk_dsi_pm_ops, NULL, mtk_dsi_resume);",
         ".pm = pm_sleep_ptr(&mtk_dsi_pm_ops),"),
    ):
        if pm_decl not in sources[name] or pm_wire not in sources[name]:
            raise ValueError(f"{name} missing resume PM ops wiring")
    check_afbc_clip_math(sources[OVL])


def check_afbc_clip_math(ovl_source):
    for field, msb, lsb in (
        ("OVL_L_CLIP_FLD_LEFT", 7, 0),
        ("OVL_L_CLIP_FLD_RIGHT", 15, 8),
        ("OVL_L_CLIP_FLD_TOP", 23, 16),
        ("OVL_L_CLIP_FLD_BOTTOM", 31, 24),
    ):
        decl = f"#define {field} REG_FLD_MSB_LSB({msb}, {lsb})"
        if decl not in ovl_source:
            raise ValueError(f"{OVL} lost 8-bit clip field definition: {decl}")
    tile_h = 8
    for fb_h in (1, 4, 5, 7, 8, 9, 15, 16, 17, 1079, 1080, 1085, 1240):
        vpitch = (fb_h + 15) & ~15
        y_samples = sorted(set(list(range(min(fb_h, 16))) + list(range(max(0, fb_h - 16), fb_h))))
        for src_y in y_samples:
            max_h = fb_h - src_y
            h_samples = sorted(set(list(range(1, min(max_h, 17) + 1)) + [max_h]))
            for src_h in h_samples:
                src_y_align = (src_y // tile_h) * tile_h
                src_y_end_align = (1 + (src_y + src_h - 1) // tile_h) * tile_h - 1
                src_h_align = src_y_end_align - src_y_align + 1
                if src_h_align % tile_h != 0 or src_h_align < tile_h:
                    raise ValueError(f"AFBC src_h_align invalid for fb_h={fb_h} y={src_y} h={src_h}")
                if src_y_align + src_h_align > vpitch:
                    raise ValueError(f"AFBC src_y_align+src_h_align exceeds vpitch for fb_h={fb_h} y={src_y} h={src_h}")
                for rotate in (0, 1):
                    if rotate:
                        clip_bottom = src_y - src_y_align
                        clip_top = src_y_align + src_h_align - src_y - src_h
                    else:
                        clip_top = src_y - src_y_align
                        clip_bottom = src_y_align + src_h_align - src_y - src_h
                    if not (0 <= clip_top <= 7 and 0 <= clip_bottom <= 7):
                        raise ValueError(f"AFBC clip out of 0..7 for y={src_y} h={src_h} rot={rotate}")
                    if src_h_align - clip_top - clip_bottom != src_h:
                        raise ValueError(f"AFBC visible height mismatch for y={src_y} h={src_h} rot={rotate}")


def canonical_header(directory, header, text):
    allowed = HEADER_EXCEPTIONS.get((directory, header))
    if allowed and allowed[0] in text:
        return text.replace(allowed[0], allowed[1], 1)
    return text


def read_header_copies(modules):
    copies = {}
    for directory in HEADER_COPIES:
        for header in HEADERS:
            path = modules / directory / header
            if not path.is_file():
                raise ValueError(f"missing header copy: {directory}/{header}")
            copies[(directory, header)] = path.read_text()
    return copies


def check_header_sync(copies):
    reference = HEADER_COPIES[0]
    for header in HEADERS:
        base = canonical_header(reference, header, copies[(reference, header)])
        for directory in HEADER_COPIES[1:]:
            if canonical_header(directory, header, copies[(directory, header)]) != base:
                raise ValueError(
                    f"header drift: {directory}/{header} differs from {reference}/{header}")
    for header, target, tail in HEADER_TAILS:
        for directory in HEADER_COPIES:
            if not structure(copies[(directory, header)], target).endswith(tail):
                raise ValueError(
                    f"{directory}/{header}:{target} does not keep the mindone fields at its end")


def check_dsi_header_sync(modules):
    inc = (modules / "include/drivers/gpu/drm/mediatek/mediatek_v2/mtk_dsi.h").read_text()
    sec = (modules / "mtk_disp_sec/mtk_dsi.h").read_text().replace(
        "#else\n#include <linux/soc/mediatek/mtk-cmdq-ext.h>\n#endif\n",
        "#else\n#include \"mtk-cmdq-ext.h\"\n#endif\n", 1)
    if inc != sec:
        raise ValueError("header drift: mtk_disp_sec/mtk_dsi.h differs from include/.../mtk_dsi.h")
    if not structure(inc, "struct mtk_dsi").endswith("\tbool pending_switch;\n\tint irq_num;\n}"):
        raise ValueError("mtk_dsi.h:struct mtk_dsi does not keep irq_num at its end")


def check_symbols(symvers, sources, headers):
    exported = set()
    for line in symvers.read_text(errors="replace").split("\n"):
        fields = line.split("\t")
        if len(fields) >= 2:
            exported.add(fields[1])
    for name in KMI:
        if name not in exported:
            raise ValueError("GKI symbol missing from vmlinux.symvers: " + name)
    print("PASS %d required KMI symbols present in %s" % (len(KMI), symvers.parent.name))
    if headers is None:
        print("SKIP module-wide KMI scan: no include/drm in any known kernel tree")
        return
    text = "\n".join(path.read_text(errors="replace") for path in headers)
    inline = set(re.findall(r"static\s+(?:__always_)?inline\b[^;{()]*?\b([a-z_]\w*)\s*\(", text, re.S))
    macro = set(re.findall(r"^#\s*define\s+([A-Za-z_]\w*)", text, re.M))
    used, defined = set(), set()
    for path in sources:
        body = path.read_text(errors="replace")
        defined |= set(re.findall(r"^(?:static\s+)?[A-Za-z_][\w \t\*]*?\b((?:__)?(?:drm|dma_fence)_[a-z0-9_]+)\s*\(", body, re.M))
        used |= set(re.findall(r"\b((?:__)?(?:drm|dma_fence)_[a-z0-9_]+)\s*\(", strip_comments(body)))
    unresolved = sorted(name for name in used
                        if name not in exported and name not in defined
                        and name not in inline and name not in macro)
    if unresolved:
        raise ValueError("unresolved GKI symbols: " + ", ".join(unresolved))
    print("PASS %d DRM/fence symbols used by mediatek_drm_v2 resolve against the prebuilt GKI" % len(used))


def find_symvers(tree):
    for root in (tree / "gki-prebuilt", tree.parent / "gki-prebuilt"):
        if root.is_dir():
            found = sorted(root.glob("android17-6.18-*/*/vmlinux.symvers"))
            if found:
                return found[-1]
    return None


def find_kernel(tree):
    for root in (tree, tree / "ack-6.18", tree.parent / "ack-6.18"):
        if (root / "include/drm").is_dir():
            return root
    return None


def main():
    parser = argparse.ArgumentParser(description="Require standard DRM atomic KMS compliance in mediatek_drm_v2 without changing proprietary-HWC behaviour")
    parser.add_argument("kernel_tree", type=Path)
    parser.add_argument("--symvers", type=Path)
    args = parser.parse_args()
    modules = args.kernel_tree / "mindone/modules"
    base = modules / "mediatek_drm_v2"
    sources = {name: (base / name).read_text() for name in SOURCES + HEADERS}
    check_invariants(sources)
    copies = read_header_copies(modules)
    check_header_sync(copies)
    check_dsi_header_sync(modules)
    print("PASS %d shared DRM headers identical across %d module copies" % (
        len(HEADERS), len(HEADER_COPIES)))
    drifted = 0
    for name, directory, header, before, after in HEADER_SYNC_MUTATIONS:
        if copies[(directory, header)].count(before) != 1:
            raise ValueError("ambiguous header drift: " + name)
        mutated = dict(copies)
        mutated[(directory, header)] = copies[(directory, header)].replace(before, after, 1)
        try:
            check_header_sync(mutated)
        except ValueError as error:
            print("PASS rejected %s: %s" % (name, error))
            drifted += 1
            continue
        raise RuntimeError("header drift accepted: " + name)
    print("PASS rejected all %d shared-header drifts" % drifted)
    print("PASS %d standard-KMS invariants, %d ordering constraints and %d occurrence counts" % (
        sum(len(entry[2]) for entry in REQUIRED) + len(HEADER_FIELDS),
        sum(len(entry[2]) for entry in ORDERED), len(SINGLE)))
    rejected = 0
    for name, target, before, after in MUTATIONS:
        if sources[target].count(before) != 1:
            raise ValueError("ambiguous mutation: " + name)
        mutated = dict(sources)
        mutated[target] = sources[target].replace(before, after, 1)
        try:
            check_invariants(mutated)
        except ValueError as error:
            print("PASS rejected %s: %s" % (name, error))
            rejected += 1
            continue
        raise RuntimeError("mutation accepted: " + name)
    print("PASS rejected all %d standard-KMS mutations" % rejected)
    symvers = args.symvers or find_symvers(args.kernel_tree.resolve())
    if symvers is None:
        print("SKIP GKI symbol scan: no prebuilt GKI vmlinux.symvers alongside tree")
        return 0
    if not symvers.exists():
        raise ValueError("symvers not found: " + str(symvers))
    headers = None
    kernel = find_kernel(args.kernel_tree.resolve())
    if kernel is not None:
        headers = sorted(path for directory in ("include/drm", "include/linux", "include/uapi/drm")
                         for path in (kernel / directory).rglob("*.h"))
    check_symbols(symvers, sorted(base.rglob("*.c")), headers)
    return 0


if __name__ == "__main__":
    sys.exit(main())
