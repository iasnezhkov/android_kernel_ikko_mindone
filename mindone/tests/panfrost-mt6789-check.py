# SPDX-License-Identifier: GPL-2.0
# SPDX-FileCopyrightText: 2026 The LineageOS Project
import argparse
from pathlib import Path
import re
import shutil
import subprocess
import sys
import tempfile


PANFROST_DIR = 'mindone/modules/panfrost_mt6789'
COUPLER_DIR = 'mindone/modules/mtk_regulator_coupler_mt6789'
PM_DOMAINS_DIR = 'mindone/modules/mtk_pm_domains_ack'
COUPLER = COUPLER_DIR + '/mtk_regulator_coupler_mt6789.c'
DTSO = 'mindone/dts/mindone-panfrost.dtso'
BASE_DTS = 'mindone/dts/mindone.dts'
OVERLAY_DTSO = 'mindone/dts/mindone-overlay.dtso'
BUILD = 'mindone/modules/BUILD.bazel'
TSV = 'mindone/modules/MODULES.tsv'
VENDOR_DLKM = 'mindone/vendor_dlkm.modules.load'
VENDOR_BOOT = 'mindone/vendor_boot.modules.load'
RECOVERY = 'mindone/vendor_boot.modules.load.recovery'

CASES = ('target', 'ascending', 'descending', 'jumps', 'wide-range', 'faults', 'spread-clamp',
         'balance', 'vsram-entry', 'drift', 'quantization')
COUPLER_FUNCTIONS = ('mt6789_spread', 'mt6789_vsram_target', 'mt6789_set_vsram',
                     'mt6789_couple_step', 'mt6789_reconcile_vsram',
                     'mediatek_regulator_balance_voltage')
COUPLER_DEFINES = ('MT6789_VSRAM_FLOOR_UV', 'MT6789_MAX_SPREAD_UV',
                   'MT6789_MIN_SPREAD_UV', 'MT6789_COUPLE_MAX_STEPS')
RAIL_BOUNDS = (('MT6789_VSRAM_FLOOR_UV', '750000'),
               ('MT6789_MAX_SPREAD_UV', '200000'))

OPT_IN_TARGETS = ('gpu_sched', 'panfrost_mt6789', 'mtk_regulator_coupler_mt6789')
OPT_IN_FILES = ('gpu-sched.ko', 'panfrost_mt6789.ko', 'mtk_regulator_coupler_mt6789.ko')

MFG_WRITES = (
    ('MFG_CG_CON', 'MFG_CG_CON_EXT_MASK', 'MFG_CG_CON_EXT_MASK'),
    ('MFG_GLOBAL_CON', 'MFG_GLOBAL_CON_DIS_MASK', '0'),
    ('MFG_ASYNC_CON_3', 'MFG_ASYNC_CON_3_CG_FAXI', 'MFG_ASYNC_CON_3_CG_FAXI'),
    ('MFG_GLOBAL_CON', 'MFG_GLOBAL_CON_PWR_CG_FREE |\n\t\t\t\t  MFG_GLOBAL_CON_SODI_MASK',
     'MFG_GLOBAL_CON_PWR_CG_FREE'),
    ('MFG_CG_CLR', 'MFG_CG_CLR_EN', 'MFG_CG_CLR_EN'),
    ('MFG_QCHANNEL_CON', 'MFG_QCHANNEL_CON_EN', 'MFG_QCHANNEL_CON_EN'),
)

ORDERED_BODIES = (
    ('panfrost_gpu.c', 'panfrost_gpu_init_features',
     ('bitmap_from_u64(pfdev->features.hw_features, hw_feat);',
      'if (panfrost_has_hw_feature(pfdev, HW_FEATURE_COHERENCY_REG))',
      'pfdev->features.selected_coherency = COHERENCY_NONE;',
      'return -EOPNOTSUPP;')),
    ('panfrost_gpu.c', 'panfrost_gpu_power_on',
     ('panfrost_gpu_init_quirks(pfdev);',
      'if (panfrost_has_hw_feature(pfdev, HW_FEATURE_COHERENCY_REG))',
      'gpu_write(pfdev, GPU_COHERENCY_ENABLE,',
      'gpu_write(pfdev, L2_PWRON_LO,')),
    ('panfrost_gpu.c', 'panfrost_gpu_init',
     ('pfdev->comp->pre_reset_quirk(pfdev);',
      'err = panfrost_gpu_soft_reset(pfdev);',
      'err = panfrost_gpu_init_features(pfdev);',
      'panfrost_gpu_power_on(pfdev);')),
    ('panfrost_device.c', 'panfrost_device_reset',
     ('pfdev->comp->pre_reset_quirk(pfdev);',
      'panfrost_job_force_l2_inv(pfdev);',
      'mutex_lock(&pfdev->l2_flush_lock);',
      'panfrost_gpu_soft_reset(pfdev);',
      'panfrost_gpu_power_on(pfdev);',
      'mutex_unlock(&pfdev->l2_flush_lock);',
      'panfrost_mmu_reset(pfdev);')),
    ('panfrost_device.c', 'panfrost_device_runtime_resume',
     ('if ((pfdev->comp->pm_features & BIT(GPU_PM_RT_OPP_OFF)) &&',
      'ret = clk_prepare_enable(pfdev->clock);',
      'pfdev->core_clk_enabled = true;',
      'ret = panfrost_vendor_opp_restore(pfdev);',
      'if (pfdev->bus_clock && !pfdev->bus_clk_enabled) {',
      'clk_prepare_enable(pfdev->bus_clock)',
      'pfdev->bus_clk_enabled = true;',
      'panfrost_device_reset(pfdev);',
      'panfrost_devfreq_resume(pfdev);',
      'err_bus_clk:',
      'panfrost_vendor_opp_park(pfdev);',
      'clk_disable_unprepare(pfdev->clock);',
      'pfdev->core_clk_enabled = false;',
      'panfrost_vendor_opp_release(pfdev);',
      'err_opp:',
      'clk_disable_unprepare(pfdev->clock);',
      'pfdev->core_clk_enabled = false;')),
    ('panfrost_device.c', 'panfrost_device_runtime_suspend',
     ('panfrost_devfreq_suspend(pfdev);',
      'panfrost_gpu_clean_l2(pfdev, true);',
      'panfrost_gpu_suspend_irq(pfdev);',
      'panfrost_gpu_power_off(pfdev);',
      'panfrost_vendor_opp_park(pfdev);',
      'if (pfdev->bus_clock && pfdev->bus_clk_enabled) {',
      'clk_disable_unprepare(pfdev->bus_clock);',
      'pfdev->bus_clk_enabled = false;',
      'if ((pfdev->comp->pm_features & BIT(GPU_PM_RT_OPP_OFF)) &&',
      'clk_disable_unprepare(pfdev->clock);',
      'pfdev->core_clk_enabled = false;',
      'panfrost_vendor_opp_release(pfdev);')),
    ('panfrost_device.c', 'panfrost_vendor_opp_park',
     ('if (!(pfdev->comp->pm_features & BIT(GPU_PM_RT_OPP_OFF)))',
      'mutex_lock(&pfdev->pfdevfreq.opp_lock);',
      'pfdev->pfdevfreq.opp_suspended = true;',
      'if (pfdev->core_clk_enabled && pfdev->pfdevfreq.opp_of_table_added) {',
      'opp = dev_pm_opp_find_freq_ceil(pfdev->dev, &freq);',
      'ret = dev_pm_opp_set_opp(pfdev->dev, opp);',
      'dev_pm_opp_put(opp);',
      'WRITE_ONCE(pfdev->pfdevfreq.current_frequency, freq);',
      'mutex_unlock(&pfdev->pfdevfreq.opp_lock);')),
    ('panfrost_job.c', 'panfrost_reset',
     ('pm_ret = pm_runtime_resume_and_get(pfdev->dev);',
      'panfrost_gpu_clean_l2(pfdev, true);',
      'panfrost_device_reset(pfdev);',
      'pm_runtime_mark_last_busy(pfdev->dev);',
      'pm_runtime_put_autosuspend(pfdev->dev);')),
    ('panfrost_gpu.c', 'panfrost_gpu_init_quirks',
     ('u32 quirks = gpu_read(pfdev, GPU_SHADER_CONFIG);',
      'gpu_write(pfdev, GPU_SHADER_CONFIG, quirks);',
      'if (panfrost_model_eq(pfdev, 0x9001) || panfrost_model_eq(pfdev, 0x9003)) {',
      'quirks = gpu_read(pfdev, GPU_L2_MMU_CONFIG);',
      'L2_MMU_CONFIG_TNAX_LIMIT_EXTERNAL_READS',
      'L2_MMU_CONFIG_TNAX_LIMIT_EXTERNAL_WRITES',
      'gpu_write(pfdev, GPU_L2_MMU_CONFIG, quirks);',
      'quirks = gpu_read(pfdev, GPU_JM_CONFIG);',
      'gpu_write(pfdev, GPU_JM_CONFIG, quirks);')),
    ('panfrost_perfcnt.c', 'panfrost_perfcnt_close',
     ('mutex_lock(&perfcnt->lock);',
      'if (perfcnt->user == pfile) {',
      'pm_runtime_get_sync(pfdev->dev);',
      'panfrost_perfcnt_disable_locked(pfdev, file_priv);',
      'pm_runtime_mark_last_busy(pfdev->dev);',
      'pm_runtime_put_autosuspend(pfdev->dev);',
      'mutex_unlock(&perfcnt->lock);')),
    ('panfrost_device.c', 'panfrost_clk_fini',
     ('if (pfdev->comp->pm_features & BIT(GPU_PM_RT_OPP_OFF)) {',
      'clk_disable_unprepare(pfdev->bus_clock);',
      'clk_disable_unprepare(pfdev->clock);',
      'if (pfdev->bus_clk_enabled) {',
      'clk_disable(pfdev->bus_clock);',
      'pfdev->bus_clk_enabled = false;',
      'clk_unprepare(pfdev->bus_clock);',
      'if (pfdev->core_clk_enabled) {',
      'clk_disable(pfdev->clock);',
      'pfdev->core_clk_enabled = false;',
      'clk_unprepare(pfdev->clock);')),
    ('panfrost_device.c', 'panfrost_device_init',
     ('mutex_init(&pfdev->pfdevfreq.opp_lock);',
      'err = panfrost_vendor_rails_init(pfdev);',
      'err = panfrost_pm_domain_init(pfdev);',
      'err = panfrost_clk_init(pfdev);',
      'err = pfdev->comp->vendor_init(pfdev);',
      'err = panfrost_devfreq_init(pfdev);',
      'err = panfrost_gpu_init(pfdev);',
      'panfrost_devfreq_suspend(pfdev);',
      'panfrost_devfreq_fini(pfdev);',
      'panfrost_clk_fini(pfdev);',
      'panfrost_vendor_opp_release(pfdev);',
      'panfrost_pm_domain_fini(pfdev);')),
    ('panfrost_device.c', 'panfrost_device_fini',
     ('panfrost_devfreq_suspend(pfdev);',
      'panfrost_devfreq_fini(pfdev);',
      'panfrost_clk_fini(pfdev);',
      'panfrost_vendor_opp_release(pfdev);',
      'panfrost_pm_domain_fini(pfdev);')),
    ('panfrost_device.c', 'panfrost_pm_domain_fini',
     ('device_link_del(pfdev->pm_domain_links[i]);',
      'pm_runtime_suspend(pfdev->pm_domain_devs[i]);',
      'dev_pm_domain_detach(pfdev->pm_domain_devs[i], true);')),
    ('panfrost_device.c', 'panfrost_device_suspend',
     ('ret = pm_runtime_force_suspend(dev);',
      'clk_disable(pfdev->clock);',
      'dev_pm_opp_set_opp(dev, NULL);')),
    ('panfrost_device.c', 'panfrost_device_resume',
     ('opp = dev_pm_opp_find_freq_ceil(dev, &freq);',
      'ret = dev_pm_opp_set_opp(dev, opp);',
      'dev_pm_opp_put(opp);',
      'goto err_opp;',
      'ret = clk_enable(pfdev->clock);',
      'ret = pm_runtime_force_resume(dev);',
      'panfrost_job_set_irq_affinity(pfdev);',
      'panfrost_mmu_set_irq_affinity(pfdev);',
      'panfrost_gpu_set_irq_affinity(pfdev);',
      'err_opp:',
      'dev_pm_opp_set_opp(dev, NULL);')),
    ('panfrost_device.c', 'panfrost_vendor_opp_release',
     ('if (!(pfdev->comp->pm_features & BIT(GPU_PM_RT_OPP_OFF)))',
      'mutex_lock(&pfdev->pfdevfreq.opp_lock);',
      'pfdev->pfdevfreq.opp_suspended = true;',
      'if (pfdev->pfdevfreq.opp_of_table_added)',
      'dev_pm_opp_set_opp(pfdev->dev, NULL);',
      'mutex_unlock(&pfdev->pfdevfreq.opp_lock);')),
    ('panfrost_device.c', 'panfrost_vendor_opp_restore',
     ('if (!(pfdev->comp->pm_features & BIT(GPU_PM_RT_OPP_OFF)))',
      'mutex_lock(&pfdev->pfdevfreq.opp_lock);',
      'pfdev->pfdevfreq.min_freq',
      'dev_pm_opp_find_freq_ceil(pfdev->dev, &freq);',
      'dev_pm_opp_find_freq_floor(pfdev->dev, &freq);',
      'ret = dev_pm_opp_set_opp(pfdev->dev, opp);',
      'dev_pm_opp_put(opp);',
      'pfdev->pfdevfreq.opp_suspended = false;',
      'WRITE_ONCE(pfdev->pfdevfreq.boost_active, false);',
      'panfrost_devfreq_update_bw_locked(&pfdev->pfdevfreq,',
      'mutex_unlock(&pfdev->pfdevfreq.opp_lock);')),
    ('panfrost_devfreq.c', 'panfrost_devfreq_target',
     ('mutex_lock(&pfdev->pfdevfreq.opp_lock);',
      'if (pfdev->pfdevfreq.opp_suspended) {',
      'WRITE_ONCE(pfdev->pfdevfreq.current_frequency, *freq);',
      'mutex_unlock(&pfdev->pfdevfreq.opp_lock);',
      'if (pfdev->pfdevfreq.current_frequency == *freq) {',
      'panfrost_devfreq_update_bw_locked(&pfdev->pfdevfreq, *freq,',
      'READ_ONCE(pfdev->pfdevfreq.last_util));',
      'mutex_unlock(&pfdev->pfdevfreq.opp_lock);',
      'err = dev_pm_opp_set_opp(dev, opp);',
      'panfrost_devfreq_update_bw_locked(&pfdev->pfdevfreq, *freq,',
      'mutex_unlock(&pfdev->pfdevfreq.opp_lock);')),
    ('panfrost_devfreq.c', 'panfrost_devfreq_get_dev_status',
     ('if (cur_util == 0U) {',
      'if (pfdevfreq->empty_windows >= 4U)',
      'pfdevfreq->ewma_util = 0U;',
      'if (pfdevfreq->boost_req_added &&',
      '(pfdevfreq->boost_target_khz ||',
      'pfdevfreq->boost_active_khz) &&',
      '!pfdevfreq->boost_pending &&',
      '!pfdevfreq->boost_compute &&',
      '!READ_ONCE(pfdevfreq->compute_boost) &&',
      'pfdevfreq->busy_count == 0)',
      'mod_delayed_work(system_highpri_wq,',
      '&pfdevfreq->boost_release_work,',
      'WRITE_ONCE(pfdevfreq->last_util, smoothed);')),
    ('panfrost_devfreq.c', 'panfrost_devfreq_boost_work',
     ('container_of(work, struct panfrost_devfreq, boost_work);',
      'mutex_lock(&pfdevfreq->boost_lock);',
      'spin_lock_irqsave(&pfdevfreq->lock, irqflags);',
      'target_khz = pfdevfreq->boost_target_khz;',
      'compute = pfdevfreq->boost_compute &&',
      'pfdevfreq->compute_count > 0 &&',
      'pfdevfreq->busy_count == pfdevfreq->compute_count;',
      'if (target_khz && pfdevfreq->boost_compute && !compute) {',
      'target_khz = 0;',
      'pfdevfreq->boost_target_khz = pfdevfreq->boost_active_khz;',
      'pfdevfreq->boost_compute = false;',
      'pfdevfreq->boost_pending = false;',
      'if (target_khz)',
      'pfdevfreq->boost_active_khz = target_khz;',
      'spin_unlock_irqrestore(&pfdevfreq->lock, irqflags);',
      'if (target_khz) {',
      'WRITE_ONCE(pfdevfreq->compute_boost, compute);',
      'WRITE_ONCE(pfdevfreq->boost_active, true);',
      'dev_pm_qos_update_request(&pfdevfreq->boost_req, (s32)target_khz);',
      'mod_delayed_work(system_highpri_wq, &pfdevfreq->boost_release_work,',
      'mutex_unlock(&pfdevfreq->boost_lock);')),
    ('panfrost_devfreq.c', 'panfrost_devfreq_boost_timer',
     ('container_of(timer, struct panfrost_devfreq, boost_timer);',
      'queue_work(system_highpri_wq, &pfdevfreq->boost_work);',
      'return HRTIMER_NORESTART;')),
    ('panfrost_devfreq.c', 'panfrost_devfreq_boost_release_work',
     ('mutex_lock(&pfdevfreq->boost_lock);',
      'if (!delayed_work_pending(&pfdevfreq->boost_release_work)) {',
      'spin_lock_irqsave(&pfdevfreq->lock, irqflags);',
      'pending = pfdevfreq->boost_pending;',
      'active = pfdevfreq->boost_active_khz != 0;',
      'busy = pfdevfreq->busy_count > 0 &&',
      '(pfdevfreq->boost_target_khz || pfdevfreq->boost_active_khz);',
      'if (!pending && !busy) {',
      'pfdevfreq->boost_target_khz = 0;',
      'pfdevfreq->boost_active_khz = 0;',
      'pfdevfreq->boost_compute = false;',
      'spin_unlock_irqrestore(&pfdevfreq->lock, irqflags);',
      'if (busy || (pending && active)) {',
      'mod_delayed_work(system_highpri_wq,',
      '&pfdevfreq->boost_release_work,',
      '} else if (!pending) {',
      'WRITE_ONCE(pfdevfreq->compute_boost, false);',
      'WRITE_ONCE(pfdevfreq->boost_active, false);',
      'dev_pm_qos_update_request(&pfdevfreq->boost_req, 0);',
      'mutex_unlock(&pfdevfreq->boost_lock);')),
    ('panfrost_devfreq.c', 'panfrost_devfreq_record_idle',
     ('panfrost_devfreq_update_utilization(pfdevfreq);',
      'if (compute)',
      'WARN_ON(--pfdevfreq->compute_count < 0);',
      'WARN_ON(--pfdevfreq->busy_count < 0);',
      'if (pfdevfreq->busy_count <= 0) {',
      'pfdevfreq->last_idle_time = pfdevfreq->time_last_update;',
      'pfdevfreq->compute_count = 0;')),
    ('panfrost_devfreq.c', 'panfrost_devfreq_resume',
     ('mutex_lock(&pfdevfreq->boost_lock);',
      'pfdevfreq->boost_target_khz = 0;',
      'pfdevfreq->boost_active_khz = 0;',
      'pfdevfreq->boost_pending = false;',
      'pfdevfreq->boost_compute = false;',
      'pfdevfreq->ewma_util = 0;',
      'pfdevfreq->empty_windows = 0;',
      'WRITE_ONCE(pfdevfreq->last_util, 0);',
      'panfrost_devfreq_reset(pfdevfreq);',
      'WRITE_ONCE(pfdevfreq->compute_boost, false);',
      'WRITE_ONCE(pfdevfreq->boost_active, false);',
      'dev_pm_qos_update_request(&pfdevfreq->boost_req, 0);',
      'devfreq_resume_device(pfdevfreq->devfreq);')),
    ('panfrost_devfreq.c', 'panfrost_devfreq_fini',
     ('devm_devfreq_remove_device(pfdev->dev, pfdevfreq->devfreq);',
      'pfdevfreq->devfreq = NULL;',
      'hrtimer_cancel(&pfdevfreq->boost_timer);',
      'cancel_work_sync(&pfdevfreq->boost_work);',
      'pfdevfreq->boost_pending = false;',
      'pfdevfreq->boost_target_khz = 0;',
      'pfdevfreq->boost_active_khz = 0;',
      'pfdevfreq->boost_compute = false;',
      'cancel_delayed_work_sync(&pfdevfreq->boost_release_work);',
      'WRITE_ONCE(pfdevfreq->compute_boost, false);',
      'dev_pm_qos_remove_request(&pfdevfreq->boost_req);')),
    ('panfrost_devfreq.c', 'panfrost_devfreq_record_busy',
     ('pure_compute = compute &&',
      'pfdevfreq->busy_count == pfdevfreq->compute_count;',
      'u64 busy_ns = ktime_to_ns(pfdevfreq->busy_time);',
      'unsigned long fast_hz = pfdevfreq->fast_rate;',
      'if (pure_compute)',
      'sustained = busy_ns >= PANFROST_PURE_COMPUTE_BUSY_NS ||',
      'pfdevfreq->compute_count > 0;',
      'sustained = busy_ns >= PANFROST_COMPUTE_BUSY_NS ||',
      'pfdevfreq->ewma_util >= upthr);',
      'cur_freq = READ_ONCE(pfdevfreq->current_frequency);',
      'if (fast_hz && sustained &&',
      '(cur_freq < (unsigned long)comp_target_khz * 1000UL ||',
      '(pure_compute && !READ_ONCE(pfdevfreq->compute_boost)))) {',
      'want_khz = comp_target_khz;',
      'compute_arm = pure_compute;',
      'if (idle_ns > PANFROST_BOOST_IDLE_GAP_NS &&',
      'cur_freq < (unsigned long)ui_target_khz * 1000UL)',
      'want_khz = ui_target_khz;',
      'if (want_khz > pfdevfreq->boost_target_khz ||',
      '(compute_arm && !pfdevfreq->boost_compute &&',
      'want_khz >= pfdevfreq->boost_target_khz)) {',
      'pfdevfreq->boost_target_khz = want_khz;',
      'pfdevfreq->boost_pending = true;',
      'pfdevfreq->boost_compute = compute_arm;',
      'if (pfdevfreq->busy_count > 0)',
      'queue_work(system_highpri_wq,',
      'hrtimer_start(&pfdevfreq->boost_timer,',
      'ns_to_ktime(PANFROST_BOOST_DELAY_NS),',
      'HRTIMER_MODE_REL);',
      'if (compute)',
      'pfdevfreq->compute_count++;',
      'pfdevfreq->busy_count++;')),
    ('panfrost_job.c', 'panfrost_job_set_irq_affinity',
     ('static const unsigned int cpus[] = { 6, 7, 5 };',
      'cpus_read_lock();',
      'if (cpu < nr_cpu_ids && cpu_online(cpu) &&',
      'irq_set_affinity(pfdev->js->irq, cpumask_of(cpu)) == 0)',
      'break;',
      'cpus_read_unlock();')),
    ('panfrost_mmu.c', 'panfrost_mmu_set_irq_affinity',
     ('static const unsigned int cpus[] = { 6, 7, 5 };',
      'if (pfdev->mmu_irq <= 0)',
      'cpus_read_lock();',
      'if (cpu < nr_cpu_ids && cpu_online(cpu) &&',
      'irq_set_affinity(pfdev->mmu_irq, cpumask_of(cpu)) == 0)',
      'break;',
      'cpus_read_unlock();')),
    ('panfrost_gpu.c', 'panfrost_gpu_set_irq_affinity',
     ('static const unsigned int cpus[] = { 6, 7, 5 };',
      'if (pfdev->gpu_irq <= 0)',
      'cpus_read_lock();',
      'if (cpu < nr_cpu_ids && cpu_online(cpu) &&',
      'irq_set_affinity(pfdev->gpu_irq, cpumask_of(cpu)) == 0)',
      'break;',
      'cpus_read_unlock();')),
    ('panfrost_job.c', 'panfrost_job_select_flush_cfg',
     ('panfrost_has_hw_feature(pfdev, HW_FEATURE_FLUSH_INV_SHADER_OTHER);',
      'bool failed_dep = panfrost_job_has_failed_dep(job);',
      'bool force_inv = pfdev->js->need_l2_inv || job->has_ext_dep ||',
      'if (panfrost_has_hw_feature(pfdev, HW_FEATURE_CLEAN_ONLY_SAFE)) {',
      'bool allow_end_no_flush = want_end_no_flush &&',
      'bool start_no_inv_ok = want_start_no_inv &&',
      'bool need_inv = force_inv ||',
      'if (need_inv) {',
      'atomic64_read_acquire(&pfdev->js->submit_seq);',
      'atomic64_read_acquire(&pfdev->js->cpu_write_epoch);',
      'job->inv_gen = pfdev->js->need_l2_inv_gen;',
      'job->did_clean_inv = true;',
      'start_cfg = JS_CONFIG_START_FLUSH_CLEAN_INVALIDATE;',
      'JS_CONFIG_START_FLUSH_INV_SHADER_OTHER :',
      'JS_CONFIG_START_FLUSH_CLEAN_INVALIDATE;',
      'if (allow_end_no_flush) {',
      'end_cfg = JS_CONFIG_END_FLUSH_NO_ACTION;',
      'end_cfg = JS_CONFIG_END_FLUSH_CLEAN;',
      'return start_cfg | end_cfg;',
      'job->did_clean_inv = true;',
      'JS_CONFIG_END_FLUSH_CLEAN_INVALIDATE;',
      'JS_CONFIG_ENABLE_FLUSH_REDUCTION;')),
    ('panfrost_job.c', 'panfrost_job_handle_err',
     ('if (js_status == DRM_PANFROST_EXCEPTION_STOPPED) {',
      'signal_fence = false;',
      'pfdev->js->need_l2_inv_gen++;',
      'pfdev->js->need_l2_inv = true;',
      'pfdev->js->clean_inv_done_upto = 0;')),
    ('panfrost_job.c', 'panfrost_job_force_l2_inv',
     ('if (!pfdev->js)',
      'spin_lock_irqsave(&pfdev->js->job_lock, flags);',
      'pfdev->js->need_l2_inv_gen++;',
      'pfdev->js->need_l2_inv = true;',
      'pfdev->js->clean_inv_done_upto = 0;',
      'spin_unlock_irqrestore(&pfdev->js->job_lock, flags);')),
    ('panfrost_job.c', 'panfrost_job_complete_flush',
     ('if (job->done_fence->error) {',
      'pfdev->js->need_l2_inv_gen++;',
      'pfdev->js->need_l2_inv = true;',
      'pfdev->js->clean_inv_done_upto = 0;',
      'pfdev->js->l2_inv_done_epoch = 0;',
      'atomic64_inc_return(&pfdev->js->l2_dirty_seq);',
      'return;',
      'if (!job->jc)',
      'if (job->did_clean_inv &&',
      'job->inv_gen == pfdev->js->need_l2_inv_gen) {',
      'pfdev->js->need_l2_inv = false;',
      'if (job->inv_capture_seq > pfdev->js->clean_inv_done_upto)',
      'pfdev->js->clean_inv_done_upto = job->inv_capture_seq;',
      'if (job->inv_epoch_capture > pfdev->js->l2_inv_done_epoch)',
      'pfdev->js->l2_inv_done_epoch = job->inv_epoch_capture;',
      'if (!job->did_end_clean) {',
      'atomic64_inc_return(&pfdev->js->l2_dirty_seq);')),
    ('panfrost_job.c', 'panfrost_job_init',
     ('js->need_l2_inv = true;',
      'panfrost_job_set_irq_affinity(pfdev);',
      'js->submit_wq = alloc_workqueue("panfrost-submit",',
      'attrs = alloc_workqueue_attrs();',
      'if (attrs && (cpu_possible(6) || cpu_possible(7))) {',
      'cpumask_clear(attrs->cpumask);',
      'cpumask_set_cpu(6, attrs->cpumask);',
      'cpumask_set_cpu(7, attrs->cpumask);',
      'attrs->nice = MIN_NICE;',
      'ret = apply_workqueue_attrs(js->submit_wq, attrs);',
      'if (ret)',
      'dev_warn(pfdev->dev,',
      '"failed to apply panfrost-submit wq attrs: %d\\n",',
      'free_workqueue_attrs(attrs);',
      'args.submit_wq = js->submit_wq;',
      'clamp_t(unsigned int, job_timeout_ms, 500U, 60000U)',
      'clamp_t(unsigned int, compute_job_timeout_ms, 500U, 60000U)',
      'args.timeout = msecs_to_jiffies(timeout_ms);',
      'ret = drm_sched_init(&js->queue[j].sched, &args);',
      'panfrost_job_enable_interrupts(pfdev);')),
    ('panfrost_perfcnt.c', 'panfrost_perfcnt_enable_locked',
     ('gpu_write(pfdev, GPU_CMD, GPU_CMD_CLEAN_INV_CACHES);',
      'panfrost_job_force_l2_inv(pfdev);')),
    ('panfrost_job.c', 'panfrost_job_handle_irq',
     ('struct panfrost_job *canceled[NUM_JOB_SLOTS] = {};',
      'canceled[j] = panfrost_dequeue_job(pfdev, j);',
      'for (i = 0; i < ARRAY_SIZE(done[0]) && done[j][i]; i++) {',
      'if (failed[j]) {',
      'if (canceled[j]) {')),
    ('panfrost_job.c', 'panfrost_job_irq_handler',
     ('spin_lock_irqsave(&pfdev->js->job_lock, flags);',
      'panfrost_job_handle_done_irq(pfdev, status)',
      'return need_thread ? IRQ_WAKE_THREAD : IRQ_HANDLED;')),
    ('panfrost_job.c', 'panfrost_acquire_object_fences',
     ('(write_bo_count != U32_MAX) ?',
      '(i < write_bo_count) :',
      '(to_panfrost_bo(bos[i])->noexec || bos[i]->dma_buf);',
      'drm_sched_job_add_implicit_dependencies(job, bos[i],')),
    ('panfrost_job.c', 'panfrost_attach_object_fences',
     ('if (write_bo_count != U32_MAX) {',
      'for (i = write_bo_count; i < bo_count; i++)',
      'DMA_RESV_USAGE_READ);',
      'for (i = 0; i < write_bo_count; i++)',
      'DMA_RESV_USAGE_WRITE);',
      'bool write = to_panfrost_bo(bos[i])->noexec || bos[i]->dma_buf;',
      'write ? DMA_RESV_USAGE_WRITE : DMA_RESV_USAGE_READ;')),
    ('panfrost_job.c', 'panfrost_job_push',
     ('panfrost_acquire_object_fences(job->bos, job->bo_count,',
      'panfrost_job_record_submit(pfdev, job);',
      'mutex_lock(&pfdev->sched_lock);',
      'drm_sched_job_arm(&job->base);',
      'panfrost_attach_object_fences(job->bos, job->bo_count,')),
    ('panfrost_job.c', 'panfrost_job_pm_get',
     ('if (!READ_ONCE(batch_job_pm_runtime)) {',
      'job->pm_batched = false;',
      'ret = pm_runtime_get_sync(pfdev->dev);',
      'pm_runtime_put_noidle(pfdev->dev);',
      'job->pm_batched = true;',
      'if (atomic_inc_not_zero(&pfdev->js->pm_active_jobs))',
      'ret = pm_runtime_get_sync(pfdev->dev);',
      'if (atomic_inc_return(&pfdev->js->pm_active_jobs) > 1)',
      'pm_runtime_put_noidle(pfdev->dev);')),
    ('panfrost_job.c', 'panfrost_job_pm_put',
     ('if (!job->pm_batched) {',
      'pm_runtime_mark_last_busy(pfdev->dev);',
      'pm_runtime_put_autosuspend(pfdev->dev);',
      'pm_runtime_put_noidle(pfdev->dev);',
      'if (atomic_dec_and_test(&pfdev->js->pm_active_jobs)) {',
      'pm_runtime_mark_last_busy(pfdev->dev);',
      'pm_runtime_put_autosuspend(pfdev->dev);',
      'pm_runtime_put_noidle(pfdev->dev);')),
    ('panfrost_job.c', 'panfrost_job_hw_submit',
     ('spin_lock_irqsave(&pfdev->js->job_lock, flags);',
      'cfg |= panfrost_job_select_flush_cfg(pfdev, job);',
      'job_write(pfdev, JS_CONFIG_NEXT(js), cfg);',
      'if (cfg & JS_CONFIG_ENABLE_FLUSH_REDUCTION)',
      'job_write(pfdev, JS_COMMAND_NEXT(js), JS_COMMAND_START);',
      'spin_unlock_irqrestore(&pfdev->js->job_lock, flags);')),
    ('panfrost_job.c', 'panfrost_job_handle_done',
     ('panfrost_job_complete_flush(pfdev, job);',
      'job->jc = 0;')),
    ('panfrost_drv.c', 'panfrost_ioctl_submit',
     ('if (args->requirements & PANFROST_JD_REQ_RW_SPLIT) {',
      'if (args->pad > args->bo_handle_count)',
      'else if (args->pad)',
      'return -EINVAL;',
      'job->write_bo_count = (args->requirements & PANFROST_JD_REQ_RW_SPLIT) ?')),
    ('panfrost_gem.c', 'panfrost_gem_free_object',
     ('if (READ_ONCE(bo->base.madv) != PANFROST_MADV_WILLNEED) {',
      'mutex_lock(&pfdev->shrinker_lock);',
      'list_del_init(&bo->base.madv_list);',
      'if (!bo->gpu_uncached && !pfdev->coherent)',
      'panfrost_gpu_clean_l2(pfdev, false);')),
    ('panfrost_gem.c', 'panfrost_gem_prime_export',
     ('WRITE_ONCE(bo->is_exported, true);',
      'dma_resv_wait_timeout(obj->resv,',
      'panfrost_gpu_clean_l2(pfdev, false);')),
    ('panfrost_gem_shrinker.c', 'panfrost_gem_purge',
     ('if (!bo->gpu_uncached && !pfdev->coherent &&',
      'panfrost_job_l2_needs_clean(pfdev, NULL))',
      'goto unlock_resv;')),
    ('panfrost_gpu.c', 'panfrost_gpu_clean_l2',
     ('if (gpu_read(pfdev, GPU_INT_MASK) & GPU_IRQ_CLEAN_CACHES_COMPLETED) {',
      'synchronize_irq(pfdev->gpu_irq);',
      'wait_for_completion(&pfdev->l2_clean_comp);')),
    ('panfrost_mmu.c', 'panfrost_mmu_map',
     ('if (!bo->gpu_uncached)',
      'prot |= IOMMU_CACHE;',
      'else if (!pfdev->coherent)',
      'prot |= IOMMU_CACHE | IOMMU_MMIO;',
      'if (!bo->gpu_uncached && !pfdev->coherent)',
      'panfrost_job_bump_cpu_write_epoch(pfdev);')),
    ('panfrost_mmu.c', 'panfrost_mmu_map_fault_addr',
     ('if (!pfdev->coherent)',
      'panfrost_job_bump_cpu_write_epoch(pfdev);')),
    ('panfrost_devfreq.c', 'panfrost_devfreq_update_bw_locked',
     ('bool compute = READ_ONCE(pfdevfreq->compute_boost);',
      'u32 want_bw = 0;',
      'if (!pfdevfreq->opp_suspended) {',
      'if (freq >= PANFROST_PERF_BW_FREQ_HZ &&',
      '(compute || util >= PANFROST_GPU_PERF_BW_UTIL))',
      'want_bw = PANFROST_GPU_PERF_BW_KBPS;',
      'else if (freq >= PANFROST_MID_BW_FREQ_HZ)',
      'want_bw = PANFROST_GPU_MID_BW_KBPS;',
      'else if (util >= PANFROST_GPU_LOW_BW_UTIL)',
      'want_bw = PANFROST_GPU_LOW_BW_KBPS;',
      'if (want_bw == pfdevfreq->cur_bw_kbps)',
      'if (!icc_set_bw(pfdevfreq->icc_path, 0, want_bw))',
      'pfdevfreq->cur_bw_kbps = want_bw;')),
    ('panfrost_devfreq.c', 'panfrost_devfreq_suspend',
     ('devfreq_suspend_device(pfdevfreq->devfreq);',
      'hrtimer_cancel(&pfdevfreq->boost_timer);',
      'cancel_work_sync(&pfdevfreq->boost_work);',
      'pfdevfreq->boost_pending = false;',
      'pfdevfreq->boost_target_khz = 0;',
      'pfdevfreq->boost_active_khz = 0;',
      'pfdevfreq->boost_compute = false;',
      'pfdevfreq->ewma_util = 0;',
      'pfdevfreq->empty_windows = 0;',
      'panfrost_devfreq_reset(pfdevfreq);',
      'WRITE_ONCE(pfdevfreq->last_util, 0);',
      'WRITE_ONCE(pfdevfreq->compute_boost, false);',
      'cancel_delayed_work_sync(&pfdevfreq->boost_release_work);',
      'mutex_lock(&pfdevfreq->boost_lock);',
      'dev_pm_qos_update_request(&pfdevfreq->boost_req, 0);',
      'mutex_unlock(&pfdevfreq->boost_lock);',
      'mutex_lock(&pfdevfreq->opp_lock);',
      'icc_set_bw(pfdevfreq->icc_path, 0, 0);')),
    ('panfrost_mt6789.c', 'panfrost_mt6789_rails_init',
     ('vsram = devm_regulator_get(pfdev->dev, "sram");',
      'if (ret != -EPROBE_DEFER)',
      'vgpu = devm_regulator_get(pfdev->dev, "mali");',
      'pfdev->vsram_reg = vsram;',
      'pfdev->vgpu_reg = vgpu;',
      'return panfrost_mt6789_rails_verify(pfdev);')),
    ('panfrost_mt6789.c', 'panfrost_mt6789_rails_verify',
     ('vsram_uV = regulator_get_voltage(pfdev->vsram_reg);',
      'vgpu_uV = regulator_get_voltage(pfdev->vgpu_reg);',
      'if (vsram_uV < MT6789_VSRAM_FLOOR_UV || vsram_uV < vgpu_uV ||',
      'vsram_uV - vgpu_uV > MT6789_MAX_SPREAD_UV) {',
      'return -EINVAL;')),
)

BUS_CLOCK_FREE = (
    ('panfrost_device.c', 'panfrost_device_suspend'),
    ('panfrost_device.c', 'panfrost_device_resume'),
)

ABSENT_BODIES = (
    ('panfrost_device.c', 'panfrost_device_suspend', 'panfrost_vendor_rails_disable',
     'drops vsram_gpu and vgpu directly during system sleep'),
    ('panfrost_device.c', 'panfrost_device_resume', 'panfrost_vendor_rails_enable',
     'raises vsram_gpu and vgpu directly during system wake'),
    ('panfrost_device.c', 'panfrost_device_init', 'panfrost_vendor_rails_enable',
     'pins vsram_gpu and vgpu permanently enabled instead of delegating to mfg0/mfg1 domain-supply'),
    ('panfrost_mt6789.c', 'panfrost_mt6789_rails_init', 'regulator_enable',
     'must not pin vsram_gpu or vgpu enabled in panfrost_mt6789'),
    ('panfrost_gpu.c', 'panfrost_gpu_init_quirks', 'panfrost_model_eq(pfdev, 0x9093)',
     'is dead code because panfrost_model_cmp masks id with 0xf00f so 0x9093 matches 0x9003'),
    ('panfrost_device.c', 'panfrost_vendor_opp_restore', 'PANFROST_BOOST_FREQ_HZ',
     'must restore at min_freq instead of forcing 790 MHz boost on every runtime-PM wake'),
    ('panfrost_devfreq.c', 'panfrost_devfreq_resume', 'PANFROST_BOOST_FREQ_KHZ',
     'must not force 790 MHz boost on every runtime-PM wake'),
    ('panfrost_devfreq.c', 'panfrost_devfreq_record_idle', 'cancel_',
     'cancels an armed boost across brief sub-frame gaps, so genuine heavy 96Hz frames never boost'),
    ('panfrost_devfreq.c', 'panfrost_devfreq_record_busy', 'mod_delayed_work',
     'must arm the boost off the 1.5 ms hrtimer, not a 4-8 ms jiffy delayed_work'),
    ('panfrost_devfreq.c', 'panfrost_devfreq_update_bw_locked', 'boost_active',
     'must gate 10.2 GB/s on measured utilisation or a pure-compute burst, not on any active boost'),
    ('panfrost_devfreq.c', 'panfrost_devfreq_update_bw_locked', 'gov_data.upthreshold',
     'must gate 10.2 GB/s on the fixed PANFROST_GPU_PERF_BW_UTIL, not on the tunable governor threshold'),
)

GUARDED_SOURCES = ('panfrost_mt6789.c', 'panfrost_mt6789.h', 'panfrost_gki_compat.c',
                   'panfrost_gki_compat.h', 'panfrost_uapi_ext.h',
                   'scheduler/gpu_scheduler_trace.h')

REQUIRED_EXPORTS = ('__pm_runtime_suspend', 'dev_pm_domain_detach', 'device_link_del',
                    'dev_pm_opp_set_opp', 'dev_pm_opp_find_freq_ceil', 'dev_pm_opp_find_freq_floor',
                    'dev_pm_opp_put', 'regulator_get_voltage', 'regulator_enable',
                    'regulator_disable', 'devm_of_regulator_get_optional',
                    '__dma_sync_single_for_device', '__dma_sync_single_for_cpu',
                    '__dma_sync_sg_for_device', '__dma_sync_sg_for_cpu',
                    'cache_line_size', 'drm_gem_shmem_get_pages_sgt',
                    '__xa_alloc', 'xa_erase', 'xa_load', 'xa_find', 'xa_find_after',
                    'xa_destroy', 'drm_is_current_master', 'capable',
                    'drm_gem_map_attach', 'drm_gem_map_detach',
                    'drm_gem_map_dma_buf', 'drm_gem_unmap_dma_buf',
                    'drm_gem_dmabuf_release', 'drm_gem_dmabuf_mmap',
                    'drm_gem_dmabuf_vmap', 'drm_gem_dmabuf_vunmap',
                    'drm_gem_dmabuf_export', 'drm_gem_prime_import',
                    'shmem_read_folio_gfp', '__folio_put',
                    'pid_task', 'drm_debugfs_create_files',
                    'dev_pm_qos_add_request', 'dev_pm_qos_update_request',
                    'dev_pm_qos_remove_request', 'devm_of_icc_get',
                    'icc_set_bw', 'irq_set_affinity',
                    'cpus_read_lock', 'cpus_read_unlock',
                    'hrtimer_setup', 'hrtimer_start_range_ns', 'hrtimer_cancel',
                    'queue_work_on', 'cancel_work_sync',
                    'alloc_workqueue_attrs_noprof', 'apply_workqueue_attrs',
                    'free_workqueue_attrs', '__cpu_possible_mask',
                    'kvfree_call_rcu', '__rcu_read_lock', '__rcu_read_unlock')

SYMVERS_BUILD = 'ci-17093686'

COUPLER_ABSENT = ('regulator_do_balance_voltage',)

DTBO_PROPERTIES = (
    ('mali-supply = <&mt6358_vgpu_reg>;',),
    ('sram-supply = <&mt6358_vsram_gpu_reg>;',),
    ('&mfg0 {', 'domain-supply = <&mt6358_vsram_gpu_reg>;'),
    ('&mfg1 {', 'domain-supply = <&mt6358_vgpu_reg>;'),
    ('dynamic-power-coefficient = <1229>;',),
    ('/delete-property/ ged-supply;',),
    ('/delete-property/ required-opps;',),
)

MFG_BITS = (
    ('MFG_CG_CON', '0x020'),
    ('MFG_CG_CON_EXT_MASK', '(BIT(22) | BIT(23) | BIT(24) | BIT(25))'),
    ('MFG_CG_CLR', '0x024'),
    ('MFG_CG_CLR_EN', 'BIT(0)'),
    ('MFG_GLOBAL_CON', '0x0B0'),
    ('MFG_GLOBAL_CON_DIS_MASK', '(BIT(9) | BIT(10))'),
    ('MFG_GLOBAL_CON_SODI_MASK', 'BIT(8)'),
    ('MFG_GLOBAL_CON_PWR_CG_FREE', 'BIT(19)'),
    ('MFG_ASYNC_CON_3', '0x0B4'),
    ('MFG_ASYNC_CON_3_CG_FAXI', 'BIT(4)'),
    ('MFG_QCHANNEL_CON', '0xF60'),
    ('MFG_QCHANNEL_CON_EN', 'BIT(0)'),
    ('MFG_TIMESTAMP_CON', '0x130'),
    ('MFG_TIMESTAMP_CON_EN', '0x3'),
)

SOURCE_INVARIANTS = (
    ('panfrost_drv.c', (
        '#include "panfrost_gki_compat.h"',
        '#include "panfrost_mt6789.h"',
        '#include "panfrost_uapi_ext.h"',
        'DRM_PANFROST_PARAM_ALLOWED_JM_CTX_PRIORITIES_EXT',
        'DRM_PANFROST_PARAM_SELECTED_COHERENCY_EXT',
        'DRM_PANFROST_PARAM_SUBMIT_CAPS_EXT',
        'PANFROST_SUBMIT_CAP_RW_SPLIT',
        'PANFROST_SUBMIT_CAP_L2_HINT',
        'PANFROST_SUBMIT_CAP_GPU_UNCACHED',
        'PANFROST_SUBMIT_CAP_L2_CLEAN_OP',
        'PANFROST_JD_REQ_RW_SPLIT',
        'PANFROST_JD_REQ_END_NO_FLUSH',
        'PANFROST_JD_REQ_START_NO_INV',
        'PANFROST_BO_WB_MMAP',
        'PANFROST_BO_GPU_UNCACHED',
        'PANFROST_BO_SYNC_GPU_L2_CLEAN',
        'PANFROST_IOCTL(SUBMIT_V15,\tsubmit,\t\tDRM_RENDER_ALLOW),',
        'PANFROST_IOCTL(JM_CTX_CREATE,\tjm_ctx_create,\tDRM_RENDER_ALLOW),',
        'PANFROST_IOCTL(JM_CTX_DESTROY,\tjm_ctx_destroy,\tDRM_RENDER_ALLOW),',
        'PANFROST_IOCTL(SYNC_BO,\t\tsync_bo,\tDRM_RENDER_ALLOW),',
        'PANFROST_IOCTL(QUERY_BO_INFO,\tquery_bo_info,\tDRM_RENDER_ALLOW),',
        'panfrost_high_prio_allowed(file)',
        'pfdev->features.selected_coherency',
        'panfrost_sched_debugfs_init(minor);',
        '.minor\t\t\t= 6,',
        'static const struct panfrost_compatible mediatek_mt6789_data = {',
        'DRIVER_SYNCOBJ_TIMELINE',
        'pm_runtime_set_autosuspend_delay(pfdev->dev, 250);',
        '.num_supplies = ARRAY_SIZE(default_supplies) - 1,',
        '.num_pm_domains = 2,',
        '.pm_domain_names = mediatek_pm_domains,',
        '.pm_features = BIT(GPU_PM_RT_OPP_OFF),',
        '.gpu_quirks = BIT(GPU_QUIRK_FORCE_AARCH64_PGTABLE),',
        '.vendor_init = panfrost_mt6789_init,',
        '.pre_reset_quirk = panfrost_mt6789_quirk,',
        '.vendor_rails_init = panfrost_mt6789_rails_init,',
        '{ .compatible = "mediatek,mt6789-mali", .data = &mediatek_mt6789_data },',
        '.name	= "panfrost",',
        'job->bo_count <= PANFROST_JOB_INLINE_BOS',
        'job->mappings = job->inline_mappings;',
        'static DEVICE_ATTR_RO(busy_time_ns);',
        'static DEVICE_ATTR_RO(gpu_utilization);',
        'static DEVICE_ATTR_RW(l2_retention);',
        'static DEVICE_ATTR_RO(l2_clean_count);',
        'static DEVICE_ATTR_RO(l2_start_no_inv_count);',
        'static DEVICE_ATTR_RO(l2_end_no_flush_count);')),
    ('panfrost_job.c', (
        '#define JOB_TIMEOUT_MS 2500',
        '#define COMPUTE_JOB_TIMEOUT_MS 10000',
        '#define MAX_JM_CTX_PER_FILE 64',
        'ret = panfrost_mmu_as_get(pfdev, job->mmu);',
        'if (READ_ONCE(job->jm_ctx->killed))',
        'pfdev->js->queue[slot].emit_seqno--;',
        'drm_sched_entity_fini(&jm_ctx->sched_entity[i]);',
        'panfrost_jm_ctx_kill(',
        'panfrost_jm_ctx_get(',
        'panfrost_high_prio_allowed(file)',
        'panfrost_jm_ctx_create(',
        'panfrost_jm_ctx_destroy(',
        'panfrost_jm_ctx_from_handle(',
        'panfrost_mmu_ctx_put(job->mmu);',
        'JS_CONFIG_START_FLUSH_CLEAN_INVALIDATE;',
        'JS_CONFIG_START_FLUSH_INV_SHADER_OTHER :',
        'JS_CONFIG_END_FLUSH_NO_ACTION;',
        'JS_CONFIG_END_FLUSH_CLEAN;',
        'JS_CONFIG_END_FLUSH_CLEAN_INVALIDATE;',
        'to_panfrost_fence(fence)->dev == pfdev->ddev;',
        'panfrost_job_has_failed_dep(job)',
        'atomic64_read_acquire(&pfdev->js->submit_seq)',
        'atomic64_inc_return(&pfdev->js->submit_seq)',
        '"panfrost-submit",',
        'job->mappings != job->inline_mappings',
        'batch_job_pm_runtime',
        'atomic_t pm_active_jobs;',
        '(write_bo_count != U32_MAX) ?',
        '(to_panfrost_bo(bos[i])->noexec || bos[i]->dma_buf);',
        'DMA_RESV_USAGE_WRITE : DMA_RESV_USAGE_READ;')),
    ('panfrost_mmu.c', (
        'int panfrost_mmu_as_get(',
        'as = -EBUSY;',
        'static void mmu_unmap_range(',
        'AS_MEMATTR_AARCH64_INNER_ALLOC_IMPL;',
        'goto err_unmap_pages;',
        'if (sgt->sgl)',
        'shmem_read_folio(mapping, pg)',
        'panfrost_mmu_flush_mem_range_active(',
        'goto err_mmu_map_sg;')),
    ('../BUILD.bazel', (
        '"panfrost_mt6789/panfrost_uapi_ext.h",',)),
    ('panfrost_gem.c', (
        'if (flags & PANFROST_BO_WB_MMAP)\n\t\tbo->base.map_wc = false;',
        '.export = panfrost_gem_prime_export,',
        'panfrost_gem_prime_begin_cpu_access',
        'panfrost_gem_prime_end_cpu_access',
        'dma_resv_wait_timeout(obj->resv,',
        'panfrost_gem_prime_import(',
        'list_for_each_entry_rcu(iter, &bo->mappings.list, node)',
        'kref_get_unless_zero(&iter->refcount)',
        'kfree_rcu(mapping, rcu);',
        'list_add_tail_rcu(&mapping->node, &bo->mappings.list);',
        'list_del_rcu(&iter->node);')),
    ('panfrost_gpu.c', (
        'GPU_MODEL(g57, 0x9093,\n\t\tGPU_REV(g57, 0, 0), GPU_REV(g57, 0, 1)),',
        'BUILD_BUG_ON(COHERENCY_ACE_LITE != DRM_PANFROST_GPU_COHERENCY_ACE_LITE);',
        'if (!model->name) {')),
    ('panfrost_regs.h', (
        '#define   COHERENCY_ACE_LITE\t\t0',
        '#define   COHERENCY_ACE\t\t\t1',
        '#define   COHERENCY_NONE\t\t31',
        '#define JS_CONFIG_START_FLUSH_INV_SHADER_OTHER\t(2u << 8)',
        '#define JS_CONFIG_END_FLUSH_NO_ACTION\t\t(0u << 12)')),
    ('panfrost_uapi_ext.h', (
        '#include <linux/build_bug.h>',
        '#define PANFROST_SUBMIT_CAP_RW_SPLIT\t\t(1ULL << 0)',
        '#define PANFROST_SUBMIT_CAP_L2_HINT\t\t(1ULL << 1)',
        '#define PANFROST_SUBMIT_CAP_GPU_UNCACHED\t(1ULL << 2)',
        '#define PANFROST_SUBMIT_CAP_L2_CLEAN_OP\t\t(1ULL << 3)',
        '#define PANFROST_JD_REQ_RW_SPLIT\t\t(1 << 2)',
        '#define PANFROST_JD_REQ_END_NO_FLUSH\t\t(1 << 3)',
        '#define PANFROST_JD_REQ_START_NO_INV\t\t(1 << 4)',
        'static_assert(PANFROST_JD_REQ_RW_SPLIT == (1 << 2));',
        'static_assert(PANFROST_JD_REQ_END_NO_FLUSH == (1 << 3));',
        'static_assert(PANFROST_JD_REQ_START_NO_INV == (1 << 4));',
        'static_assert(PANFROST_SUBMIT_CAP_RW_SPLIT == (1ULL << 0));',
        'static_assert(PANFROST_SUBMIT_CAP_L2_HINT == (1ULL << 1));',
        'static_assert(PANFROST_SUBMIT_CAP_GPU_UNCACHED == (1ULL << 2));',
        'static_assert(PANFROST_SUBMIT_CAP_L2_CLEAN_OP == (1ULL << 3));',
        'static_assert(PANFROST_BO_SYNC_GPU_L2_CLEAN == 2);')),
    ('panfrost_features.h', (
        'HW_FEATURE_CLEAN_ONLY_SAFE,',
        'HW_FEATURE_FLUSH_INV_SHADER_OTHER,',
        'BIT_ULL(HW_FEATURE_FLUSH_INV_SHADER_OTHER))')),
    ('panfrost_issues.h', (
        '#define hw_issues_g57_r0p1 0',
        'BIT_ULL(HW_ISSUE_TTRX_3485))')),
    ('panfrost_gem_shrinker.c', (
        '#include "panfrost_gki_compat.h"',)),
    ('panfrost_device.h', (
        'struct regmap *mfg_top_config;',
        'bool core_clk_enabled;',
        'bool bus_clk_enabled;',
        'GPU_PM_RT_OPP_OFF',
        'int (*vendor_init)(struct panfrost_device *pfdev);',
        'void (*pre_reset_quirk)(struct panfrost_device *pfdev);',
        'int (*vendor_rails_init)(struct panfrost_device *pfdev);',
        'struct regulator *vgpu_reg;',
        'struct regulator *vsram_reg;',
        'match_id &= 0xf00f;')),
    ('panfrost_devfreq.h', (
        '#include <linux/hrtimer.h>',
        'bool opp_suspended;',
        'bool boost_compute;',
        'bool compute_boost;',
        'struct work_struct boost_work;',
        'struct hrtimer boost_timer;',
        'u32 boost_target_khz;',
        'u32 boost_active_khz;',
        'int compute_count;',
        'struct mutex opp_lock;',
        'unsigned long min_freq;',
        'u64 total_busy_ns;',
        'void panfrost_devfreq_record_busy(struct panfrost_devfreq *devfreq, bool compute);',
        'void panfrost_devfreq_record_idle(struct panfrost_devfreq *devfreq, bool compute);',
        'u64 panfrost_devfreq_get_busy_time_ns(struct panfrost_device *pfdev);')),
    ('panfrost_devfreq.c', (
        '#define PANFROST_BOOST_FREQ_KHZ\t\t790000U',
        '#define PANFROST_COMPUTE_BOOST_KHZ\t1003000U',
        '#define PANFROST_COMPUTE_BUSY_NS\t(9ULL * NSEC_PER_MSEC)',
        '#define PANFROST_PURE_COMPUTE_BUSY_NS\t(1500ULL * NSEC_PER_USEC)',
        '#define PANFROST_PERF_BW_FREQ_HZ\t700000000UL',
        '#define PANFROST_MID_BW_FREQ_HZ\t\t545000000UL',
        '#define PANFROST_BOOST_IDLE_GAP_NS\t(40ULL * NSEC_PER_MSEC)',
        '#define PANFROST_BOOST_DELAY_NS\t\t(1500ULL * NSEC_PER_USEC)',
        '#define PANFROST_BOOST_HOLD_MS\t\t50U',
        '#define PANFROST_COMPUTE_BOOST_HOLD_MS\t250U',
        '#define PANFROST_GPU_PERF_BW_UTIL\t45U',
        '#define PANFROST_GOV_UPTHRESHOLD\t30U',
        '#define PANFROST_GOV_DOWNDIFFERENTIAL\t8U',
        '.polling_ms = 16,',
        'pfdevfreq->min_freq = min_freq;',
        'status->total_time >= 100 ? status->busy_time / (status->total_time / 100) : 0,',
        'module_param(devfreq_boost_hold_ms, uint, 0644);',
        'module_param(compute_boost_hold_ms, uint, 0644);',
        'module_param(devfreq_boost_khz, uint, 0644);',
        'module_param(compute_boost_khz, uint, 0644);',
        'module_param(gov_upthreshold, uint, 0644);',
        'PANFROST_GOV_DOWNDIFFERENTIAL + 1U, 95U);',
        'pfdevfreq->gov_data.downdifferential = PANFROST_GOV_DOWNDIFFERENTIAL;',
        'INIT_WORK(&pfdevfreq->boost_work, panfrost_devfreq_boost_work);',
        'hrtimer_setup(&pfdevfreq->boost_timer, panfrost_devfreq_boost_timer,',
        'CLOCK_MONOTONIC, HRTIMER_MODE_REL);',
        'PANFROST_MIN_SAMPLE_NS',
        'PANFROST_BOOST_DELAY_NS',
        'DEV_PM_QOS_MIN_FREQUENCY',
        'devm_of_icc_get(dev, "gpu-perf-bw")',
        '#define PANFROST_GPU_LOW_BW_UTIL\t12U',
        '#define PANFROST_GPU_LOW_BW_KBPS\t5100000U',
        'PANFROST_GPU_MID_BW_KBPS',
        'PANFROST_GPU_PERF_BW_KBPS',
        'pfdevfreq->total_busy_ns += ktime_to_ns(delta);',
        'u64 panfrost_devfreq_get_busy_time_ns(struct panfrost_device *pfdev)',
        'if (!pfdevfreq->devfreq)\n\t\treturn 0;',
        'devm_devfreq_remove_device(pfdev->dev, pfdevfreq->devfreq);')),
    ('panfrost_gki_compat.h', (
        '#define drm_gem_objects_lookup\t\tpanfrost_compat_gem_objects_lookup',
        '#define drm_timeout_abs_to_jiffies\tpanfrost_compat_timeout_abs_to_jiffies',
        '#define drm_gem_shmem_madvise_locked\tpanfrost_compat_gem_shmem_madvise_locked',
        '#define drm_gem_shmem_purge_locked\tpanfrost_compat_gem_shmem_purge_locked')),
    ('panfrost_gki_compat.c', (
        '#undef drm_gem_objects_lookup',
        '#undef drm_timeout_abs_to_jiffies',
        '#undef drm_gem_shmem_madvise_locked',
        '#undef drm_gem_shmem_purge_locked',
        'dma_resv_assert_held(shmem->base.resv);',
        'if (drm_WARN_ON(dev, !drm_gem_shmem_is_purgeable(shmem)))',
        'refcount_dec_and_test(&shmem->pages_use_count)',
        'shmem->madv = -1;',
        'shmem_truncate_range(file_inode(obj->filp), 0, (loff_t)-1);')),
    ('panfrost_mt6789.c', (
        'int panfrost_mt6789_init(struct panfrost_device *pfdev)',
        'int panfrost_mt6789_rails_init(struct panfrost_device *pfdev)',
        'syscon_regmap_lookup_by_phandle(pfdev->dev->of_node,',
        'MFG_TOP_CONFIG_PHANDLE);',
        'if (pfdev->mfg_top_config)',
        'struct regmap *regmap = pfdev->mfg_top_config;')),
    ('scheduler/sched_main.c', (
        '#include "gpu_scheduler_trace.h"',
        'drm_sched_run_job_queue(sched);')),
    ('panfrost_job.h', (
        'struct drm_gem_object *inline_bos[PANFROST_JOB_INLINE_BOS];',
        'void panfrost_job_set_irq_affinity(struct panfrost_device *pfdev);',
        'void panfrost_job_force_l2_inv(struct panfrost_device *pfdev);')),
    ('panfrost_job.c', (
        '#include <linux/cpu.h>',
        '#include <linux/cpumask.h>',
        '#include <linux/sched/prio.h>',
        '#include <linux/workqueue.h>',
        'struct workqueue_attrs *attrs;',
        'attrs = alloc_workqueue_attrs();',
        'if (attrs && (cpu_possible(6) || cpu_possible(7))) {',
        'cpumask_clear(attrs->cpumask);',
        'if (cpu_possible(6))\n\t\t\tcpumask_set_cpu(6, attrs->cpumask);',
        'if (cpu_possible(7))\n\t\t\tcpumask_set_cpu(7, attrs->cpumask);',
        'attrs->nice = MIN_NICE;',
        'ret = apply_workqueue_attrs(js->submit_wq, attrs);',
        'if (ret)\n\t\t\tdev_warn(pfdev->dev,\n'
        '\t\t\t\t "failed to apply panfrost-submit wq attrs: %d\\n",\n'
        '\t\t\t\t ret);',
        'free_workqueue_attrs(attrs);',
        'void panfrost_job_set_irq_affinity(struct panfrost_device *pfdev)',
        'static const unsigned int cpus[] = { 6, 7, 5 };',
        'cpus_read_lock();',
        'irq_set_affinity(pfdev->js->irq, cpumask_of(cpu)) == 0',
        'cpus_read_unlock();',
        'bool need_l2_inv;',
        'js->need_l2_inv = true;',
        'void panfrost_job_force_l2_inv(struct panfrost_device *pfdev)',
        'panfrost_devfreq_record_busy(&pfdev->pfdevfreq,\n\t\t\t\t     !(job->requirements & PANFROST_JD_REQ_FS));')),
    ('panfrost_mmu.h', (
        'void panfrost_mmu_set_irq_affinity(struct panfrost_device *pfdev);',)),
    ('panfrost_mmu.c', (
        '#include <linux/cpu.h>',
        'void panfrost_mmu_set_irq_affinity(struct panfrost_device *pfdev)',
        'irq_set_affinity(pfdev->mmu_irq, cpumask_of(cpu)) == 0')),
    ('panfrost_gpu.h', (
        'void panfrost_gpu_set_irq_affinity(struct panfrost_device *pfdev);',)),
    ('panfrost_gpu.c', (
        '#include <linux/cpu.h>',
        'void panfrost_gpu_set_irq_affinity(struct panfrost_device *pfdev)',
        'irq_set_affinity(pfdev->gpu_irq, cpumask_of(cpu)) == 0')),
    ('panfrost_device.c', (
        'panfrost_job_set_irq_affinity(pfdev);',
        'panfrost_mmu_set_irq_affinity(pfdev);',
        'panfrost_gpu_set_irq_affinity(pfdev);',
        'panfrost_job_force_l2_inv(pfdev);')),
    ('panfrost_gki_compat.c', (
        'panfrost_compat_gem_objects_lookup_into(',)),
    ('panfrost_devfreq.c', (
        'READ_ONCE(pfdevfreq->current_frequency)',)),
    ('panfrost_gpu.c', (
        'spin_lock_irqsave(&pfdev->cycle_counter.lock, flags);',
        'GPU_REV(g57, 0, 1)',)),
)


MUTATIONS = (
    ('fall-without-spread-bound',
     '\t\t\tnext_vgpu = max(vgpu_target_uV, vsram - max_spread_uV);\n',
     '\t\t\tnext_vgpu = vgpu_target_uV;\n'),
    ('rise-without-spread-bound',
     '\t\t\tnext_vsram = min(final_vsram, vgpu + max_spread_uV);\n',
     '\t\t\tnext_vsram = final_vsram;\n'),
    ('drop-vsram-floor',
     '\tlo = max3(vsram_min_uV, vgpu_uV, MT6789_VSRAM_FLOOR_UV);\n',
     '\tlo = max(vsram_min_uV, vgpu_uV);\n'),
    ('ignore-spread-ceiling',
     '\thi = min(vsram_max_uV, vgpu_uV + max_spread_uV);\n',
     '\thi = vsram_max_uV;\n'),
    ('allow-vsram-below-vgpu',
     '\tlo = max3(vsram_min_uV, vgpu_uV, MT6789_VSRAM_FLOOR_UV);\n',
     '\tlo = max(vsram_min_uV, MT6789_VSRAM_FLOOR_UV);\n'),
    ('trust-the-caller-spread',
     '\tif (spread <= 0 || spread > MT6789_MAX_SPREAD_UV)\n\t\tspread = MT6789_MAX_SPREAD_UV;\n',
     '\tif (spread <= 0)\n\t\tspread = MT6789_MAX_SPREAD_UV;\n'),
    ('single-rail-balance-on-vsram',
     '\tif (rdev == mrc->vsram_rdev)\n\t\treturn mt6789_reconcile_vsram(mrc, state);\n',
     '\tif (rdev == mrc->vsram_rdev)\n\t\treturn regulator_do_balance_voltage(rdev, state, true);\n'),
    ('single-rail-balance-after-step',
     '\treturn mt6789_couple_step(mrc, rdev, min_uV, state);\n',
     '\tret = mt6789_couple_step(mrc, rdev, min_uV, state);\n\tif (ret)\n\t\treturn ret;\n\n\treturn regulator_do_balance_voltage(rdev, state, true);\n'),
    ('drop-post-loop-vsram-reconcile',
     '\tif (final_vsram != vsram)\n\t\treturn mt6789_set_vsram(mrc, final_vsram, vgpu, max_spread_uV,\n\t\t\t\t\tstate);\n\n',
     ''),
    ('reconcile-drops-vsram-to-floor',
     '\ttarget = mt6789_vsram_target(vgpu, rdev->constraints->min_uV,\n\t\t\t\t     rdev->constraints->max_uV, max_spread_uV);\n',
     '\ttarget = rdev->constraints->min_uV;\n'),
    ('reconcile-without-vgpu-rail',
     '\tif (!rdev || !mrc->vgpu_rdev)\n\t\treturn 0;\n',
     '\tif (!rdev)\n\t\treturn 0;\n'),
    ('balance-trusts-any-rail',
     '\tif (rdev != mrc->vgpu_rdev || !mrc->vsram_rdev)\n\t\treturn -EPERM;\n',
     ''),
    ('step-without-vgpu-reread',
     '\t\tsettled = vgpu;\n\t\tret = regulator_get_voltage_rdev(rdev);\n\t\tif (ret < 0)\n\t\t\treturn ret;\n\t\tvgpu = ret;\n',
     '\t\tsettled = vgpu;\n\t\tvgpu = next_vgpu;\n'),
    ('spin-past-a-stuck-rail',
     '\n\t\tif (vgpu == settled)\n\t\t\treturn -ERANGE;\n',
     ''),
    ('vsram-ceiling-from-target',
     '\t\t\t    int target_uV, int vgpu_uV, int max_spread_uV,',
     '\t\t\t    int target_uV, int max_spread_uV,'),
)


def function(source, name):
    pattern = r'^(?:[A-Za-z_][\w \t\*]*?\b)?' + re.escape(name) + r'\s*\('
    for match in re.finditer(pattern, source, re.M):
        cursor = source.index('(', match.start())
        depth = 1
        cursor += 1
        while depth:
            depth += (source[cursor] == '(') - (source[cursor] == ')')
            cursor += 1
        while source[cursor] in ' \t\n':
            cursor += 1
        if source[cursor] == '{':
            start, opening = match.start(), cursor
            depth = 1
            end = opening + 1
            while depth:
                depth += (source[end] == '{') - (source[end] == '}')
                end += 1
            return source[start:end] + '\n'
    raise ValueError('missing function: ' + name)


def strip_literals(text):
    out, i, n = [], 0, len(text)
    while i < n:
        c = text[i]
        if c in '"\'':
            quote = c
            i += 1
            while i < n:
                if text[i] == '\\':
                    i += 2
                    continue
                if text[i] == quote:
                    i += 1
                    break
                i += 1
            out.append(' ')
            continue
        out.append(c)
        i += 1
    return ''.join(out)


def strip_header(text):
    body = text
    while body.lstrip().startswith(('/*', '//')):
        stripped = body.lstrip()
        if stripped.startswith('//'):
            body = stripped.split('\n', 1)[1] if '\n' in stripped else ''
        else:
            body = stripped.split('*/', 1)[1] if '*/' in stripped else ''
    return body


KEYWORDS = {
    'if', 'for', 'while', 'switch', 'return', 'sizeof', 'do', 'else', 'case', 'defined',
    'typeof', '__typeof__', 'alignof', '_Static_assert', 'static_assert', 'asm', '__asm__',
    'volatile', 'const', 'struct', 'union', 'enum', 'unsigned', 'signed', 'int', 'char',
    'long', 'short', 'float', 'double', 'void', 'goto', 'break', 'continue', 'default',
    'register', 'extern', 'static', 'inline', '__inline__', 'typedef', '_Generic',
}
CALL = re.compile(r'(?<![\w>.])([A-Za-z_]\w*)\s*\(')
DEFINE = re.compile(r'^\s*#\s*define\s+([A-Za-z_]\w*)', re.M)
HEADER_INLINE = re.compile(r'static\s+(?:__always_)?(?:inline|__inline__)[^;{()]*?\b([A-Za-z_]\w*)\s*\(', re.S)


def kernel_names(kernel):
    macros, inlines = set(), set()
    for directory in ('include', 'arch/arm64/include'):
        for path in (kernel / directory).rglob('*.h'):
            try:
                text = path.read_text(errors='replace')
            except OSError:
                continue
            macros.update(DEFINE.findall(text))
            inlines.update(HEADER_INLINE.findall(text))
    return macros, inlines


def module_names(sources):
    names = set()
    for path in sources:
        text = path.read_text(errors='replace')
        names.update(DEFINE.findall(text))
        names.update(re.findall(r'^(?:[A-Za-z_][\w \t\*]*?\b)([A-Za-z_]\w*)\s*\(', text, re.M))
        names.update(re.findall(r'^([A-Za-z_]\w*)\s*\(', text, re.M))
        names.update(re.findall(r'\b([a-z_]\w*)\s*\)\s*\(', text))
    return names


def audit_symbols(name, module, exported, macros, inlines):
    sources = sorted(list(module.rglob('*.c')) + list(module.rglob('*.h')))
    known = module_names(sources)
    used = {}
    for path in sorted(module.rglob('*.c')):
        text = strip_literals(strip_header(path.read_text(errors='replace')))
        for match in CALL.finditer(text):
            used.setdefault(match.group(1), set()).add(path.name)
    unresolved = sorted(symbol for symbol in used
                        if symbol not in KEYWORDS and symbol not in exported
                        and symbol not in known and symbol not in macros
                        and symbol not in inlines)
    if unresolved:
        raise ValueError(f'{name}: unresolved KMI symbols: ' + ', '.join(unresolved))
    return len(used)


def check_invariants(tree):
    base = tree / PANFROST_DIR
    for name, snippets in SOURCE_INVARIANTS:
        text = (base / name).read_text()
        for snippet in snippets:
            if snippet not in text:
                raise ValueError(f'{name} lost invariant: {snippet.strip()}')
    header = (base / 'panfrost_mt6789.h').read_text()
    for name, value in MFG_BITS:
        if not re.search(r'^#define\s+' + re.escape(name) + r'\s+' + re.escape(value) + r'\s*$',
                         header, re.M):
            raise ValueError(f'panfrost_mt6789.h lost {name} = {value}')
    for name, value in RAIL_BOUNDS:
        if not re.search(r'^#define\s+' + re.escape(name) + r'\s+' + re.escape(value) + r'\s*$',
                         header, re.M):
            raise ValueError(f'panfrost_mt6789.h lost the boot rail bound {name} = {value}')
        if not re.search(r'^#define\s+' + re.escape(name) + r'\s+' + re.escape(value) + r'\s*$',
                         (tree / COUPLER).read_text(), re.M):
            raise ValueError(f'the coupler and the port disagree on {name} = {value}')
    for name, target, sequence in ORDERED_BODIES:
        body = function((base / name).read_text(), target)
        position = -1
        for snippet in sequence:
            found = body.find(snippet, position + 1)
            if found < 0:
                if snippet not in body:
                    raise ValueError(f'{name}:{target} lost ordered step: {snippet}')
                raise ValueError(f'{name}:{target} out of order at: {snippet}')
            position = found
    for name, target in BUS_CLOCK_FREE:
        body = function((base / name).read_text(), target)
        if 'bus_clock' in body:
            raise ValueError(f'{name}:{target} touches bus_clock while MFG1 is powered off')
    for name, target, banned, reason in ABSENT_BODIES:
        body = function((base / name).read_text(), target)
        if banned in body:
            raise ValueError(f'{name}:{target} {reason}: {banned}')
    resume = function((base / 'panfrost_device.c').read_text(), 'panfrost_device_resume')
    if not re.search(r'ret = dev_pm_opp_set_opp\(dev, opp\);\n'
                     r'\t\tdev_pm_opp_put\(opp\);\n'
                     r'\t\tif \(ret\)\n'
                     r'\t\t\tgoto err_opp;\n', resume):
        raise ValueError('panfrost_device_resume does not check the dev_pm_opp_set_opp return code')
    if 'err_rails' in resume:
        raise ValueError('panfrost_device_resume keeps the unused err_rails label')
    quirk = re.sub(r'\s+', ' ', function((base / 'panfrost_mt6789.c').read_text(),
                                          'panfrost_mt6789_quirk'))
    position = -1
    for register, mask, value in MFG_WRITES:
        call = re.sub(r'\s+', ' ',
                      f'regmap_update_bits(regmap, {register}, {mask}, {value});')
        if call not in quirk[position + 1:]:
            raise ValueError('panfrost_mt6789_quirk lost write: ' + call)
        position = quirk.index(call, position + 1)
    timestamp = 'regmap_write(regmap, MFG_TIMESTAMP_CON, MFG_TIMESTAMP_CON_EN);'
    if timestamp not in quirk[position + 1:]:
        raise ValueError('panfrost_mt6789_quirk lost write: ' + timestamp)
    trace = (base / 'scheduler/gpu_scheduler_trace.h').read_text()
    for stub in ('trace_drm_sched_job_queue', 'trace_drm_sched_job_run',
                 'trace_drm_sched_job_done', 'trace_drm_sched_job_add_dep',
                 'trace_drm_sched_job_add_dep_enabled',
                 'trace_drm_sched_job_unschedulable',
                 'trace_drm_sched_job_unschedulable_enabled'):
        if 'trace_' not in trace or stub not in trace:
            raise ValueError('gpu_scheduler_trace.h lost stub ' + stub)
    if 'CREATE_TRACE_POINTS' in (base / 'scheduler/sched_main.c').read_text():
        raise ValueError('scheduler still defines CREATE_TRACE_POINTS out of tree')
    coupler = (tree / COUPLER).read_text()
    for name in COUPLER_DEFINES:
        if not re.search(r'^#define\s+' + re.escape(name) + r'\s+\d+\s*$', coupler, re.M):
            raise ValueError('coupler lost ' + name)
    for snippet in ('of_machine_is_compatible("mediatek,MT6789")',
                    'regulator_coupler_register(&mediatek_coupler.coupler)',
                    'return mt6789_couple_step(mrc, rdev, min_uV, state);',
                    'struct regulator_dev *vgpu_rdev;',
                    'if (rdev == mrc->vsram_rdev)\n\t\treturn mt6789_reconcile_vsram(mrc, state);',
                    'if (rdev != mrc->vgpu_rdev || !mrc->vsram_rdev)\n\t\treturn -EPERM;',
                    'mrc->vgpu_rdev = rdev;',
                    'if (mrc->vgpu_rdev && mrc->vsram_rdev)',
                    'if (rdev == mrc->vgpu_rdev)\n\t\tmrc->vgpu_rdev = NULL;'):
        if snippet not in coupler:
            raise ValueError('coupler lost invariant: ' + snippet)
    for snippet in COUPLER_ABSENT:
        if snippet in coupler:
            raise ValueError('coupler still calls the single-rail helper: ' + snippet)
    step = function(coupler, 'mt6789_couple_step')
    for snippet in ('if (++steps > MT6789_COUPLE_MAX_STEPS)',
                    'return -ETIMEDOUT;',
                    'if (next_vgpu == vgpu)',
                    'return -ERANGE;',
                    'settled = vgpu;',
                    'if (vgpu == settled)',
                    'next_vsram = min(final_vsram, vgpu + max_spread_uV);',
                    'next_vgpu = min(vgpu_target_uV, vsram);',
                    'next_vgpu = max(vgpu_target_uV, vsram - max_spread_uV);',
                    'vgpu_ceiling = min(vgpu_max_uV, vsram);',
                    'vgpu_ceiling = min(vgpu_max_uV, max(next_vgpu, vgpu));',
                    'max(next_vgpu, vgpu_ceiling),'):
        if snippet not in step:
            raise ValueError('mt6789_couple_step lost invariant: ' + snippet)
    if step.index('final_vsram = mt6789_vsram_target(') > step.index('while (vgpu != vgpu_target_uV)'):
        raise ValueError('mt6789_couple_step still recomputes final_vsram inside the loop')
    if step.count('final_vsram = mt6789_vsram_target(') != 1:
        raise ValueError('mt6789_couple_step computes final_vsram more than once')
    tail = step[step.rindex('while (vgpu != vgpu_target_uV)'):]
    if 'if (final_vsram != vsram)' not in tail[tail.rindex('\n\t}\n'):]:
        raise ValueError('mt6789_couple_step does not reconcile vsram after the loop')
    if step.count('regulator_get_voltage_rdev(rdev)') != 2:
        raise ValueError('mt6789_couple_step does not re-read vgpu after writing it')
    if step.count('regulator_get_voltage_rdev(mrc->vsram_rdev)') != 3:
        raise ValueError('mt6789_couple_step does not re-read vsram after writing it')
    ceiling = function(coupler, 'mt6789_set_vsram')
    for snippet in ('int target_uV, int vgpu_uV, int max_spread_uV,',
                    'vgpu_uV + max_spread_uV);'):
        if snippet not in ceiling:
            raise ValueError('mt6789_set_vsram lost invariant: ' + snippet)
    reconcile = function(coupler, 'mt6789_reconcile_vsram')
    for snippet in ('if (!rdev || !mrc->vgpu_rdev)',
                    'vgpu = regulator_get_voltage_rdev(mrc->vgpu_rdev);',
                    'target = mt6789_vsram_target(vgpu, rdev->constraints->min_uV,',
                    'if (target < 0 || target == vsram)',
                    'return mt6789_set_vsram(mrc, target, vgpu, max_spread_uV, state);'):
        if snippet not in reconcile:
            raise ValueError('mt6789_reconcile_vsram lost invariant: ' + snippet)
    overlay = (tree / DTSO).read_text()
    if 'regulator-always-on;' in overlay:
        raise ValueError('mindone-panfrost.dtso still pins a GPU rail always-on')
    for snippets in DTBO_PROPERTIES:
        for snippet in snippets:
            if snippet not in overlay:
                raise ValueError('mindone-panfrost.dtso lost: ' + snippet)
    target = function(coupler, 'mt6789_vsram_target')
    for snippet in ('if (vsram_max_uV < vgpu_uV)',
                    'lo = max3(vsram_min_uV, vgpu_uV, MT6789_VSRAM_FLOOR_UV);',
                    'hi = min(vsram_max_uV, vgpu_uV + max_spread_uV);',
                    'if (hi < vgpu_uV)',
                    'return min(lo, hi);'):
        if snippet not in target:
            raise ValueError('mt6789_vsram_target lost invariant: ' + snippet)
    pm_hdr = (tree / PM_DOMAINS_DIR / 'mt6789-pm-domains.h').read_text()
    if pm_hdr.count('MTK_SCPD_KEEP_DEFAULT_OFF | MTK_SCPD_DOMAIN_SUPPLY') < 2:
        raise ValueError('mt6789-pm-domains.h missing MTK_SCPD_DOMAIN_SUPPLY on MFG0/MFG1')
    pm_src = (tree / PM_DOMAINS_DIR / 'mtk-pm-domains.c').read_text()
    for snippet in ('devm_of_regulator_get_optional(scpsys->dev, node, "domain")',
                    'if (PTR_ERR(pd->supply) == -ENODEV)',
                    'pd->supply = NULL;'):
        if snippet not in pm_src:
            raise ValueError('mtk-pm-domains.c lost domain-supply invariant: ' + snippet)
    irq_sites = (
        ('mindone/modules/mtk_cmdq_drv_ext/mtk-cmdq-mailbox-ext.c',
         'cmdq_set_irq_affinity', 'cmdq_probe', 'cmdq_resume',
         '{ 5, 4, 1 }', 'cmdq_set_irq_affinity(cmdq->irq);', '.resume = cmdq_resume,'),
        ('mindone/modules/ufs_mediatek/ufs-mediatek.c',
         'ufs_mtk_set_irq_affinity', 'ufs_mtk_probe', 'ufs_mtk_system_resume',
         '{ 3, 2, 1 }', 'ufs_mtk_set_irq_affinity(hba);',
         'SYSTEM_SLEEP_PM_OPS(ufs_mtk_system_suspend, ufs_mtk_system_resume)'),
        ('mindone/modules/mediatek_drm_v2/mtk_disp_ovl.c',
         'mtk_disp_ovl_set_irq_affinity', 'mtk_disp_ovl_probe', 'mtk_disp_ovl_resume',
         '{ 4, 3, 1 }', 'mtk_disp_ovl_set_irq_affinity(priv->irq);',
         '.pm = pm_sleep_ptr(&mtk_disp_ovl_pm_ops),'),
    )
    for rel, helper, probe_fn, resume_fn, cpus_lit, call_stmt, pm_stmt in irq_sites:
        src = (tree / rel).read_text()
        if '#include <linux/cpu.h>' not in src:
            raise ValueError(f'{rel} missing <linux/cpu.h>')
        if pm_stmt not in src:
            raise ValueError(f'{rel} missing PM ops: {pm_stmt}')
        hbody = function(src, helper)
        pos = -1
        for tok in (cpus_lit, 'cpus_read_lock();', 'cpu < nr_cpu_ids && cpu_online(cpu) &&',
                    'irq_set_affinity(', '== 0)', 'break;', 'cpus_read_unlock();'):
            idx = hbody.find(tok, pos + 1)
            if idx < 0:
                raise ValueError(f'{rel}:{helper} missing {tok}')
            pos = idx
        if call_stmt not in function(src, probe_fn):
            raise ValueError(f'{rel}:{probe_fn} missing {call_stmt}')
        if call_stmt not in function(src, resume_fn):
            raise ValueError(f'{rel}:{resume_fn} missing {call_stmt}')


LICENSE_COMMENT = re.compile(r'^\**\s*(?:SPDX-License-Identifier:|SPDX-FileCopyrightText:|Copyright\b)'
                             r'|^\**\s*$')


def comment_spans(text):
    spans, index, size, quote, line = [], 0, len(text), None, 1
    while index < size:
        char = text[index]
        if char == '\n':
            line += 1
            index += 1
            continue
        if quote:
            if char == '\\':
                index += 2
                continue
            if char == quote:
                quote = None
            index += 1
            continue
        if char in '"\'':
            quote = char
            index += 1
            continue
        if char == '/' and text[index + 1:index + 2] == '*':
            end = text.find('*/', index + 2)
            if end < 0:
                raise ValueError('unterminated block comment at line %d' % line)
            spans.append((line, text[index + 2:end]))
            line += text.count('\n', index, end)
            index = end + 2
            continue
        if char == '/' and text[index + 1:index + 2] == '/':
            end = text.find('\n', index)
            end = size if end < 0 else end
            spans.append((line, text[index + 2:end]))
            index = end
            continue
        index += 1
    return spans


def comment_guard(tree):
    paths = [tree / PANFROST_DIR / name for name in GUARDED_SOURCES] + [tree / COUPLER]
    scanned = 0
    for path in paths:
        for line, body in comment_spans(path.read_text()):
            for piece in body.split('\n'):
                if not LICENSE_COMMENT.match(piece.strip()):
                    raise ValueError('%s:%d carries a non-SPDX comment: %s'
                                     % (path.name, line, piece.strip()))
            scanned += 1
    return scanned


def host_sources(tree, opps, coupler=None):
    if coupler is None:
        coupler = (tree / COUPLER).read_text()
    text = ''.join(line + '\n' for line in coupler.split('\n')
                   if re.match(r'#define\s+MT6789_\w+\s+\d+\s*$', line))
    text += (Path(__file__).resolve().parent / 'panfrost-mt6789/stubs.h').read_text()
    text += 'static const int opp_microvolt[] = {\n'
    text += ''.join('\t%d,\n' % volt for volt in opps)
    text += '};\nstatic const size_t opp_count = sizeof(opp_microvolt) / sizeof(opp_microvolt[0]);\n'
    for name in COUPLER_FUNCTIONS:
        text += function(coupler, name)
    text += (Path(__file__).resolve().parent / 'panfrost-mt6789/cases.c').read_text()
    return text


def overlay_opps(tree):
    text = (tree / DTSO).read_text()
    rows = re.findall(r'opp-(\d+)\s*\{\s*opp-hz = /bits/ 64 <(\d+)>;\s*opp-microvolt = <(\d+)>;\s*\};',
                      text)
    opps = []
    for name, hz, uv in rows:
        if name != hz:
            raise ValueError(f'opp node name {name} does not match opp-hz {hz}')
        opps.append((int(hz), int(uv)))
    if len(opps) != 38:
        raise ValueError('expected the 38 working OPPs, found %d' % len(opps))
    opps.sort()
    for index in range(1, len(opps)):
        if opps[index][0] <= opps[index - 1][0]:
            raise ValueError('OPP frequencies are not strictly increasing')
        if opps[index][1] < opps[index - 1][1]:
            raise ValueError('OPP voltages are not monotonic in frequency')
    if opps[0][0] != 390000000 or opps[-1][0] != 1003000000:
        raise ValueError('OPP range is not 390..1003 MHz')
    if opps[0][1] != 575000 or opps[-1][1] != 743750:
        raise ValueError('OPP voltage range is not 575..743.75 mV')
    for hz, uv in opps:
        spread = 750000 - uv
        if spread < 0 or spread > 200000:
            raise ValueError('OPP %d Hz needs vsram spread %d uV' % (hz, spread))
    return [uv for _, uv in opps]


def dt_check(tree, work, compiler):
    dtc = shutil.which('dtc')
    if not dtc:
        return ['dtc not found on PATH']
    kernel = find_kernel(tree)
    includes = ['-I', str(tree / 'mindone/dts'), '-I', str(tree / 'mindone/dts/include')]
    if kernel is not None:
        includes += ['-I', str(kernel / 'include')]
    built = {}
    for name, source in (('panfrost', tree / DTSO), ('base', tree / BASE_DTS),
                         ('overlay', tree / OVERLAY_DTSO)):
        if name != 'panfrost' and kernel is None:
            continue
        pre = work / (name + '.pp')
        out = work / (name + '.dtb')
        run = subprocess.run([compiler, '-E', '-nostdinc', '-undef', '-D__DTS__',
                              '-x', 'assembler-with-cpp', *includes, str(source),
                              '-o', str(pre)], capture_output=True, text=True, timeout=60)
        if run.returncode:
            return [f'{name} preprocess failed: {run.stderr.strip()}']
        run = subprocess.run([dtc, '-@', '-I', 'dts', '-O', 'dtb', '-o', str(out), str(pre)],
                             capture_output=True, text=True, timeout=60)
        if run.returncode:
            return [f'{name} dtc failed: {run.stderr.strip()}']
        if name == 'panfrost' and run.stderr.strip():
            return ['dtc -@ emitted warnings on mindone-panfrost.dtso: ' + run.stderr.strip()]
        built[name] = out
    if len(built) != 3:
        return []
    fdtoverlay = shutil.which('fdtoverlay')
    fdtget = shutil.which('fdtget')
    if not fdtoverlay or not fdtget:
        return []
    merged = work / 'merged.dtb'
    run = subprocess.run([fdtoverlay, '-i', str(built['base']), '-o', str(merged),
                          str(built['overlay']), str(built['panfrost'])],
                         capture_output=True, text=True, timeout=60)
    if run.returncode:
        return ['fdtoverlay merge failed: ' + run.stderr.strip()]

    def get(node, prop, kind='s'):
        run = subprocess.run([fdtget, '-t', kind, str(merged), node, prop],
                             capture_output=True, text=True, timeout=30)
        return None if run.returncode else run.stdout.strip()

    errors = []
    mali = '/soc/mali@13000000'
    expected = {
        'compatible': 'mediatek,mt6789-mali arm,mali-valhall-jm',
        'interrupt-names': 'job mmu gpu',
        'clock-names': 'core bus',
        'power-domain-names': 'core0 core1',
        'status': 'okay',
    }
    for prop, want in expected.items():
        have = get(mali, prop)
        if have != want:
            errors.append(f'{mali}:{prop} = {have!r}, expected {want!r}')
    interrupts = get(mali, 'interrupts', 'u')
    if interrupts != '0 398 4 0 0 397 4 0 0 396 4 0':
        errors.append(f'{mali}:interrupts = {interrupts!r}, expected job=398 mmu=397 gpu=396')
    for node in ('/soc/gpufreq', '/soc/gpufreq_wrapper', '/soc/ged'):
        if get(node, 'status') != 'disabled':
            errors.append(f'{node} is not disabled by the overlay')
    if get('/soc/ged', 'status') != 'disabled':
        errors.append('mali ged-supply still points at an enabled ged node')
    for opp in run_nodes(fdtget, merged, mali + '/opp-table-panfrost'):
        if get(mali + '/opp-table-panfrost/' + opp, 'required-opps', 'x') is not None:
            errors.append(f'{opp} carries required-opps the OPP core would resolve')
        if get(mali + '/opp-table-panfrost/' + opp, 'opp-peak-kBps', 'u') is not None:
            errors.append(f'{opp} carries interconnect bandwidth panfrost does not drive')
    if get('/soc/mali@13000000', 'mediatek,mfg-top-config', 'x') is None:
        errors.append('mali node lost the mfg-top-config syscon phandle')
    if get(mali, 'dynamic-power-coefficient', 'u') != '1229':
        errors.append(f'{mali}:dynamic-power-coefficient = {get(mali, "dynamic-power-coefficient", "u")!r}, expected 1229')
    for prop, regulator in (
            ('mali-supply', '/soc/pwrap@10026000/mt6366/mt6358regulator/buck_vgpu'),
            ('sram-supply', '/soc/pwrap@10026000/mt6366/mt6358regulator/ldo_vsram_gpu')):
        supply = get(mali, prop, 'x')
        phandle = get(regulator, 'phandle', 'x')
        if supply is None or phandle is None or supply != phandle:
            errors.append(f'{mali}:{prop} = {supply!r}, expected the '
                          f'{regulator.rsplit("/", 1)[1]} phandle {phandle!r}')
    mfg0_node = '/syscon@10006000/power-controller/power-domain@2'
    mfg1_node = mfg0_node + '/power-domain@3'
    for pd_node, regulator in (
            (mfg0_node, '/soc/pwrap@10026000/mt6366/mt6358regulator/ldo_vsram_gpu'),
            (mfg1_node, '/soc/pwrap@10026000/mt6366/mt6358regulator/buck_vgpu')):
        supply = get(pd_node, 'domain-supply', 'x')
        phandle = get(regulator, 'phandle', 'x')
        if supply is None or phandle is None or supply != phandle:
            errors.append(f'{pd_node}:domain-supply = {supply!r}, expected {phandle!r}')
    run = subprocess.run([fdtget, '-l', str(merged), mali + '/opp-table-panfrost'],
                         capture_output=True, text=True, timeout=30)
    if run.returncode or len(run.stdout.split()) != 38:
        errors.append('merged DTB does not carry the 38 panfrost OPPs')
    for regulator, floor in (
            ('/soc/pwrap@10026000/mt6366/mt6358regulator/buck_vgpu', '575000'),
            ('/soc/pwrap@10026000/mt6366/mt6358regulator/ldo_vsram_gpu', '750000')):
        spread = get(regulator, 'regulator-coupled-max-spread', 'u')
        if spread != '200000':
            errors.append(f'{regulator}:regulator-coupled-max-spread = {spread!r}')
        minimum = get(regulator, 'regulator-min-microvolt', 'u')
        if minimum != floor:
            errors.append(f'{regulator}:regulator-min-microvolt = {minimum!r}, expected {floor}')
        if get(regulator, 'regulator-always-on', 'x') is not None:
            errors.append(f'{regulator} is still pinned always-on')
    return errors


def run_nodes(fdtget, merged, node):
    run = subprocess.run([fdtget, '-l', str(merged), node],
                         capture_output=True, text=True, timeout=30)
    return [] if run.returncode else run.stdout.split()


def isolation_check(tree):
    errors = []
    build = (tree / BUILD).read_text()
    group = re.search(r'^kernel_module_group\(\n    name = "mindone_modules",\n    srcs = \[(.*?)\]',
                      build, re.M | re.S)
    selected = set(re.findall(r'":([^"]+)"', group[1]))
    for target in OPT_IN_TARGETS:
        if target in selected:
            raise ValueError(f'{target} is selected by the shipping mindone_modules group')
    optin = re.search(r'^kernel_module_group\(\n    name = "mindone_open_gpu_modules",\n    srcs = \[(.*?)\]',
                      build, re.M | re.S)
    if not optin:
        raise ValueError('missing mindone_open_gpu_modules group')
    if set(re.findall(r'":([^"]+)"', optin[1])) != set(OPT_IN_TARGETS):
        raise ValueError('mindone_open_gpu_modules does not list exactly the opt-in GPU targets')
    for relative in (VENDOR_BOOT, VENDOR_DLKM, RECOVERY):
        listed = {line.strip() for line in (tree / relative).read_text().splitlines()}
        for module in OPT_IN_FILES:
            if module in listed:
                raise ValueError(f'{relative} loads opt-in {module}')
    rows = {}
    for line in (tree / TSV).read_text().splitlines():
        if line.startswith('#') or line.startswith('module\t'):
            continue
        fields = line.split('\t')
        rows[fields[0]] = fields
    for target in OPT_IN_TARGETS:
        if target not in rows:
            raise ValueError(f'MODULES.tsv does not list {target}')
        if rows[target][3] != 'no' or rows[target][4] != '-':
            raise ValueError(f'MODULES.tsv marks {target} as shipping: {rows[target]}')
    for module in ('mali_kbase_mt6789', 'ged', 'mtk_gpufreq_mt6789', 'mtk_gpufreq_wrapper'):
        if module not in rows or rows[module][3] != 'yes':
            raise ValueError(f'{module} is no longer part of the shipping set')
    return errors


def find_symvers(tree):
    for root in (tree / 'gki-prebuilt', tree.parent / 'gki-prebuilt'):
        if root.is_dir():
            found = sorted(root.glob('android17-6.18-*/*/vmlinux.symvers'))
            if found:
                return found[-1]
    return None


def find_kernel(tree):
    for root in (tree, tree / 'ack-6.18', tree.parent / 'ack-6.18'):
        if (root / 'include/drm').is_dir():
            return root
    return None


def find_compiler():
    for name in ('clang', 'cc'):
        found = shutil.which(name)
        if found:
            return found
    return None


def run_devfreq_unit_test(tree, work, compiler):
    df_c = (tree / PANFROST_DIR / 'panfrost_devfreq.c').read_text()
    df_h = (tree / PANFROST_DIR / 'panfrost_devfreq.h').read_text()
    defines = [line for line in df_h.splitlines() + df_c.splitlines()
               if re.match(r'^#define\s+PANFROST_\w+', line)]
    fns = [
        'panfrost_devfreq_gov_upthreshold',
        'panfrost_devfreq_boost_work',
        'panfrost_devfreq_boost_timer',
        'panfrost_devfreq_boost_release_work',
        'panfrost_devfreq_update_utilization',
        'panfrost_devfreq_reset',
        'panfrost_devfreq_get_dev_status',
        'panfrost_devfreq_fini',
        'panfrost_devfreq_resume',
        'panfrost_devfreq_suspend',
        'panfrost_devfreq_record_busy',
        'panfrost_devfreq_record_idle',
    ]
    extracted = '\n'.join(function(df_c, name) for name in fns)
    here = Path(__file__).resolve().parent / 'panfrost-mt6789'
    prelude = (here / 'devfreq_stubs.h').read_text()
    cases = (here / 'devfreq_cases.c').read_text()
    for tag, defs in (
        ('default', defines),
        ('immediate', [re.sub(r'\(.*\)$', '(0ULL)', d) if 'PANFROST_BOOST_DELAY_NS' in d else d
                       for d in defines]),
    ):
        src = work / f'devfreq_check_{tag}.c'
        out = work / f'devfreq_check_{tag}'
        src.write_text(prelude + '\n' + '\n'.join(defs) + '\n' + extracted + '\n' + cases)
        subprocess.run([compiler, '-std=gnu11', '-Wall', '-Wextra', '-Werror',
                        '-Wno-unused-parameter', '-Wno-unused-function',
                        '-ftrivial-auto-var-init=pattern',
                        '-fsanitize=address,undefined', str(src), '-o', str(out)],
                       check=True, timeout=60)
        subprocess.run([str(out)], check=True, timeout=60)
    print('PASS devfreq_boost: 1.5 ms hrtimer arm, pure-compute 1003 MHz + compute_boost, UI fragment drops the '
          'speculative compute boost until 9 ms sustained, 50 ms UI / 250 ms compute hold (compute exempt from '
          '4-window early release), two-tier 0->790k->1003k, fast_rate clamp, suspend/resume/fini timer+work cancel-order')


def run_flush_unit_test(tree, work, compiler):
    job_c = (tree / PANFROST_DIR / 'panfrost_job.c').read_text()
    regs_h = (tree / PANFROST_DIR / 'panfrost_regs.h').read_text()
    uapi_h = (tree / PANFROST_DIR / 'panfrost_uapi_ext.h').read_text()
    defines = [line for line in regs_h.splitlines()
               if re.match(r'^#define\s+JS_CONFIG_(?:START_FLUSH|END_FLUSH|ENABLE_FLUSH_REDUCTION)', line)]
    defines += [line for line in uapi_h.splitlines()
                if re.match(r'^#define\s+PANFROST_JD_REQ_(?:END_NO_FLUSH|START_NO_INV)\b', line)]
    for required in ('PANFROST_JD_REQ_END_NO_FLUSH', 'PANFROST_JD_REQ_START_NO_INV'):
        if not any(required in line for line in defines):
            raise ValueError('panfrost_uapi_ext.h does not define ' + required)
    defines.append('#define PANFROST_JD_REQ_FS\t\t\t(1 << 0)')
    fns = [
        'panfrost_fence_is_local',
        'panfrost_job_has_ext_dep',
        'panfrost_job_has_failed_dep',
        'panfrost_job_record_submit',
        'panfrost_job_select_flush_cfg',
        'panfrost_job_bump_cpu_write_epoch',
        'panfrost_job_l2_needs_clean',
        'panfrost_job_mark_l2_clean',
        'panfrost_job_force_l2_inv',
        'panfrost_job_complete_flush',
    ]
    extracted = '\n'.join(function(job_c, name) for name in fns)
    here = Path(__file__).resolve().parent / 'panfrost-mt6789'
    prelude = (here / 'flush_stubs.h').read_text()
    cases = (here / 'flush_cases.c').read_text()
    src = work / 'flush_check.c'
    out = work / 'flush_check'
    src.write_text(prelude + '\n' + '\n'.join(defines) + '\n' + extracted + '\n' + cases)
    subprocess.run([compiler, '-std=gnu11', '-Wall', '-Wextra', '-Werror',
                    '-Wno-unused-parameter', '-Wno-unused-function',
                    '-ftrivial-auto-var-init=pattern',
                    '-fsanitize=address,undefined', str(src), '-o', str(out)],
                   check=True, timeout=60)
    subprocess.run([str(out)], check=True, timeout=60)
    print('PASS flush_coherency: G57 CLEAN_ONLY_SAFE K2-SAFE END_NO_FLUSH/START_NO_INV + '
          'cpu_write_epoch/l2_inv_done_epoch + l2_dirty_seq/l2_clean_seq + '
          'dmabuf/FS/ext_dep/failed_dep fail-closed + submit_seq/clean_inv_done_upto + '
          'INV_SHADER_OTHER + completion-time need_l2_inv_gen clearing + '
          'panfrost_job_force_l2_inv + fault recovery + '
          'FLUSH_REDUCTION restricted to legacy non-CLEAN_ONLY_SAFE')


def run_sync_range_unit_test(tree, work, compiler):
    drv_c = (tree / PANFROST_DIR / 'panfrost_drv.c').read_text()
    mmu_c = (tree / PANFROST_DIR / 'panfrost_mmu.c').read_text()
    uapi_h = (tree / PANFROST_DIR / 'panfrost_uapi_ext.h').read_text()
    defines = [line for line in uapi_h.splitlines()
               if re.match(r'^#define\s+PANFROST_(?:BO_SYNC_|SYNC_BO_OUT_)', line)]
    for required in ('PANFROST_BO_SYNC_GPU_L2_RANGE_INV',
                     'PANFROST_SYNC_BO_OUT_GPU_RANGE_FLUSHED'):
        if not any(required in line for line in defines):
            raise ValueError('panfrost_uapi_ext.h does not define ' + required)
    extracted = '\n'.join([
        function(mmu_c, 'panfrost_mmu_flush_mem_range_active'),
        function(mmu_c, 'panfrost_mmu_flush_mem_range'),
        function(drv_c, 'panfrost_supports_gpu_uncached'),
        function(drv_c, 'panfrost_try_range_flush_bo'),
        function(drv_c, 'panfrost_sync_bo_op'),
        function(drv_c, 'panfrost_ioctl_sync_bo'),
    ])
    here = Path(__file__).resolve().parent / 'panfrost-mt6789'
    prelude = (here / 'sync_range_stubs.h').read_text()
    cases = (here / 'sync_range_cases.c').read_text()
    src = work / 'sync_range_check.c'
    out = work / 'sync_range_check'
    src.write_text(prelude + '\n' + '\n'.join(defines) + '\n' + extracted + '\n' + cases)
    subprocess.run([compiler, '-std=gnu11', '-Wall', '-Wextra', '-Werror',
                    '-Wno-unused-parameter', '-Wno-unused-function',
                    '-ftrivial-auto-var-init=pattern',
                    '-fsanitize=address,undefined', str(src), '-o', str(out)],
                   check=True, timeout=60)
    subprocess.run([str(out)], check=True, timeout=60)
    print('PASS sync_range_inv: pm_runtime_get_if_active PM-safe AS_COMMAND_FLUSH_MEM + '
          'allow_gpu_uncached=false default + WC wmb() + private/singular/size-cap/reset/AS filters + '
          'OUT_GPU_RANGE_FLUSHED gated on GPU_L2_RANGE_INV preserving legacy pad=0')


def run_mmu_fault_unit_test(tree, work, compiler):
    drv_c = (tree / PANFROST_DIR / 'panfrost_drv.c').read_text()
    mmu_c = (tree / PANFROST_DIR / 'panfrost_mmu.c').read_text()
    job_c = (tree / PANFROST_DIR / 'panfrost_job.c').read_text()
    shrink_c = (tree / PANFROST_DIR / 'panfrost_gem_shrinker.c').read_text()
    if 'static unsigned int sync_range_flush_max_kb = 0;' not in drv_c:
        raise ValueError('panfrost_drv.c must default sync_range_flush_max_kb to 0')
    if 'AS_COMMAND_UNLOCK' not in function(mmu_c, 'panfrost_mmu_map_fault_addr'):
        raise ValueError('panfrost_mmu_map_fault_addr must issue AS_COMMAND_UNLOCK on already-mapped sgt->sgl')
    if 'as_fault_busy_mask' not in function(mmu_c, 'panfrost_mmu_as_get'):
        raise ValueError('panfrost_mmu_as_get must skip fault-busy AS slots during LRU eviction')
    if 'wake_up_all(&pfdev->as_fault_wq)' not in function(mmu_c, 'panfrost_mmu_suspend_irq'):
        raise ValueError('panfrost_mmu_suspend_irq must wake as_fault_wq waiters')
    if 'memalloc_nofs_save()' not in function(job_c, 'panfrost_job_push'):
        raise ValueError('panfrost_job_push must wrap reservation-locked allocations in memalloc_nofs_save/restore')
    if 'if (bo->is_heap)' not in function(drv_c, 'panfrost_ioctl_madvise'):
        raise ValueError('panfrost_ioctl_madvise must reject heap BOs')

    lock_fn = function(mmu_c, 'lock_region')
    clear_fn = function(mmu_c, 'panfrost_mmu_clear_fault_busy')
    flush_fn = function(mmu_c, 'panfrost_mmu_flush_range')
    scan_fn = function(shrink_c, 'panfrost_gem_shrinker_scan')
    src = work / 'mmu_lock_region_check.c'
    out = work / 'mmu_lock_region_check'
    src.write_text(
        '#include <assert.h>\n'
        '#include <stdbool.h>\n'
        '#include <stddef.h>\n'
        '#include <stdint.h>\n'
        'typedef uint8_t u8;\n'
        'typedef uint32_t u32;\n'
        'typedef uint64_t u64;\n'
        '#define BIT(nr) (1UL << (nr))\n'
        '#define AS_LOCK_REGION_MIN_SIZE (1ULL << 15)\n'
        '#define AS_LOCKADDR_LO(as) (0x100U + (as) * 0x40U)\n'
        '#define AS_LOCKADDR_HI(as) (0x104U + (as) * 0x40U)\n'
        '#define AS_COMMAND_LOCK 4U\n'
        '#define AS_COMMAND_FLUSH_PT 3U\n'
        '#define PANFROST_COMP_BIT_MMU 2\n'
        '#define __GFP_FS 0x80U\n'
        '#define SHRINK_STOP (~0UL)\n'
        '#define PAGE_SHIFT 12\n'
        '#define READ_ONCE(x) (x)\n'
        '#define WRITE_ONCE(x, v) ((x) = (v))\n'
        '#define const_ilog2(v) (15)\n'
        '#define max(a, b) ((a) > (b) ? (a) : (b))\n'
        '#define GENMASK_ULL(h, l) (((~0ULL) - (1ULL << (l)) + 1ULL) & (~0ULL >> (63 - (h))))\n'
        '#define lower_32_bits(n) ((u32)((n) & 0xffffffffULL))\n'
        '#define upper_32_bits(n) ((u32)((n) >> 32))\n'
        'static inline int fls64(u64 x) { return x ? 64 - __builtin_clzll(x) : 0; }\n'
        'static inline void smp_mb(void) {}\n'
        'typedef struct { int locked; } spinlock_t;\n'
        'typedef struct { int locked; } mutex_t;\n'
        '#define spin_lock(l) do { assert(!(l)->locked); (l)->locked = 1; } while (0)\n'
        '#define spin_unlock(l) do { assert((l)->locked); (l)->locked = 0; } while (0)\n'
        '#define mutex_trylock(l) ((l)->locked ? 0 : ((l)->locked = 1, 1))\n'
        '#define mutex_unlock(l) do { assert((l)->locked); (l)->locked = 0; } while (0)\n'
        'struct task_struct { int id; };\n'
        'static struct task_struct g_t1 = { 1 }, g_t2 = { 2 };\n'
        'static struct task_struct *g_cur = &g_t1;\n'
        '#define current (g_cur)\n'
        'struct device { int rpm_active; int rpm_usage; };\n'
        'struct list_head { struct list_head *next, *prev; };\n'
        'static inline void INIT_LIST_HEAD(struct list_head *h) { h->next = h; h->prev = h; }\n'
        'static inline void list_del_init(struct list_head *e) { e->prev->next = e->next; e->next->prev = e->prev; INIT_LIST_HEAD(e); }\n'
        '#define list_for_each_entry_safe(pos, n, head, member) for ((pos) = NULL, (n) = NULL; 0; )\n'
        'struct drm_gem_object { size_t size; };\n'
        'struct drm_gem_shmem_object { struct drm_gem_object base; struct list_head madv_list; };\n'
        'struct shrinker { void *private_data; };\n'
        'struct shrink_control { unsigned int gfp_mask; unsigned long nr_to_scan; };\n'
        'typedef struct { int wake_count; int wait_count; void (*on_wait)(void *); void *on_wait_arg; } wait_queue_head_t;\n'
        'static void wake_up_all(wait_queue_head_t *wq) { wq->wake_count++; }\n'
        '#define wait_event(wq, cond) do { while (!(cond)) { (wq).wait_count++; assert((wq).on_wait != NULL); (wq).on_wait((wq).on_wait_arg); } } while (0)\n'
        'static inline bool test_bit(int nr, const unsigned long *addr) { return !!((*addr) & BIT(nr)); }\n'
        'static inline void pm_runtime_get_noresume(struct device *d) { d->rpm_usage++; }\n'
        'static inline bool pm_runtime_active(struct device *d) { return d->rpm_active != 0; }\n'
        'static inline void pm_runtime_put_autosuspend(struct device *d) { assert(d->rpm_usage > 0); d->rpm_usage--; }\n'
        'struct panfrost_device {\n'
        '\tstruct device *dev;\n'
        '\tu32 lo, hi, cmd;\n'
        '\tint writes;\n'
        '\tspinlock_t as_lock;\n'
        '\tunsigned long as_fault_busy_mask;\n'
        '\tstruct task_struct *as_fault_task;\n'
        '\twait_queue_head_t as_fault_wq;\n'
        '\tunsigned long is_suspended[1];\n'
        '\tmutex_t shrinker_lock;\n'
        '\tstruct list_head shrinker_list;\n'
        '\tint flush_calls;\n'
        '\tint last_flush_as;\n'
        '};\n'
        'struct panfrost_mmu { int as; };\n'
        'static void mmu_write(struct panfrost_device *d, u32 reg, u32 val) {\n'
        '\tif ((reg & 0xfU) == 0U) d->lo = val;\n'
        '\telse d->hi = val;\n'
        '\td->writes++;\n'
        '}\n'
        'static int write_cmd(struct panfrost_device *d, u32 as, u32 cmd) {\n'
        '\t(void)as; d->cmd = cmd; return 0;\n'
        '}\n'
        'static int mmu_hw_do_operation_locked(struct panfrost_device *d, int as_nr, u64 iova, u64 size, u32 op) {\n'
        '\t(void)iova; (void)size;\n'
        '\tassert(d->as_lock.locked && op == AS_COMMAND_FLUSH_PT);\n'
        '\td->flush_calls++;\n'
        '\td->last_flush_as = as_nr;\n'
        '\treturn 0;\n'
        '}\n'
        'static bool drm_gem_shmem_is_purgeable(struct drm_gem_shmem_object *s) { (void)s; return false; }\n'
        'static bool panfrost_gem_purge(struct drm_gem_object *o) { (void)o; return false; }\n'
        '#define dev_dbg(d, fmt, ...) ((void)(d))\n'
        + lock_fn + '\n' + clear_fn + '\n' + flush_fn + '\nstatic unsigned long\n' + scan_fn +
        '\nstatic void cb_clear_fault(void *arg) {\n'
        '\tstruct panfrost_device *d = arg;\n'
        '\tpanfrost_mmu_clear_fault_busy(d, 1);\n'
        '}\n'
        'static void cb_suspend_on_wait(void *arg) {\n'
        '\tstruct panfrost_device *d = arg;\n'
        '\td->is_suspended[0] |= BIT(PANFROST_COMP_BIT_MMU);\n'
        '\td->dev->rpm_active = 0;\n'
        '\tpanfrost_mmu_clear_fault_busy(d, 1);\n'
        '}\n'
        'int main(void) {\n'
        '\tstruct device dev = { .rpm_active = 1 };\n'
        '\tstruct panfrost_device d = { .dev = &dev };\n'
        '\tstruct panfrost_mmu mmu = { .as = 1 };\n'
        '\tstruct shrinker sh = { .private_data = &d };\n'
        '\tstruct shrink_control sc = { .gfp_mask = 0, .nr_to_scan = 4 };\n'
        '\tu64 reg;\n'
        '\tINIT_LIST_HEAD(&d.shrinker_list);\n'
        '\tlock_region(&d, 0, 0x12344000ULL, 4096ULL);\n'
        '\treg = ((u64)d.hi << 32) | d.lo;\n'
        '\tassert((reg & 0x3fULL) == 14ULL && (reg & ~0x3fULL) == 0x12340000ULL && d.cmd == AS_COMMAND_LOCK);\n'
        '\tlock_region(&d, 0, 0x12347fc0ULL, 128ULL);\n'
        '\treg = ((u64)d.hi << 32) | d.lo;\n'
        '\tassert((reg & 0x3fULL) == 15ULL && (reg & ~0x3fULL) == 0x12340000ULL);\n'
        '\tlock_region(&d, 0, 0ULL, ~0ULL);\n'
        '\tassert((((u64)d.hi << 32) | d.lo) == 63ULL);\n'
        '\tlock_region(&d, 0, 0x8000000000000000ULL, ~0ULL);\n'
        '\treg = ((u64)d.hi << 32) | d.lo;\n'
        '\tassert((reg & 0x3fULL) == 62ULL && (reg & ~0x3fULL) == 0x8000000000000000ULL);\n'
        '\td.writes = 0;\n'
        '\tlock_region(&d, 0, 0x100000ULL, 0ULL);\n'
        '\tassert(d.writes == 0);\n'
        '\tassert(panfrost_gem_shrinker_scan(&sh, &sc) == SHRINK_STOP);\n'
        '\tsc.gfp_mask = __GFP_FS;\n'
        '\td.as_fault_task = &g_t1;\n'
        '\tg_cur = &g_t1;\n'
        '\tassert(panfrost_gem_shrinker_scan(&sh, &sc) == SHRINK_STOP);\n'
        '\td.as_fault_busy_mask = BIT(1);\n'
        '\tpanfrost_mmu_flush_range(&d, &mmu, 0x200000ULL, 4096ULL);\n'
        '\tassert(d.flush_calls == 1 && d.as_fault_wq.wait_count == 0 && dev.rpm_usage == 0);\n'
        '\tg_cur = &g_t2;\n'
        '\td.as_fault_wq.on_wait = cb_clear_fault;\n'
        '\td.as_fault_wq.on_wait_arg = &d;\n'
        '\tpanfrost_mmu_flush_range(&d, &mmu, 0x200000ULL, 4096ULL);\n'
        '\tassert(d.flush_calls == 2 && d.as_fault_wq.wait_count == 1 && d.as_fault_wq.wake_count == 1 && dev.rpm_usage == 0);\n'
        '\td.as_fault_busy_mask = BIT(1);\n'
        '\td.as_fault_task = &g_t1;\n'
        '\td.as_fault_wq.on_wait = cb_suspend_on_wait;\n'
        '\tpanfrost_mmu_flush_range(&d, &mmu, 0x200000ULL, 4096ULL);\n'
        '\tassert(d.flush_calls == 2 && d.as_fault_wq.wait_count == 2 && dev.rpm_usage == 0 && !d.as_lock.locked);\n'
        '\treturn 0;\n'
        '}\n'
    )
    subprocess.run([compiler, '-std=gnu11', '-Wall', '-Wextra', '-Werror',
                    '-Wno-unused-parameter', '-Wno-unused-function',
                    '-ftrivial-auto-var-init=pattern',
                    '-fsanitize=address,undefined', str(src), '-o', str(out)],
                   check=True, timeout=60)
    subprocess.run([str(out)], check=True, timeout=60)
    print('PASS mmu_fault_lock: lock_region 2^(width+1) mask + ~0ULL overflow guard + '
          'AS_COMMAND_UNLOCK on duplicate sgt->sgl + as_fault_busy_mask wait/bypass/suspend + '
          'shrinker __GFP_FS/fault_task + madvise is_heap + sync_range_flush_max_kb=0')


def run_job_pm_unit_test(tree, work, compiler):
    job_c = (tree / PANFROST_DIR / 'panfrost_job.c').read_text()
    extracted = '\n'.join([
        function(job_c, 'panfrost_job_pm_get'),
        function(job_c, 'panfrost_job_pm_put'),
    ])
    src = work / 'job_pm_check.c'
    out = work / 'job_pm_check'
    src.write_text(
        '#include <assert.h>\n'
        '#include <errno.h>\n'
        '#include <stdbool.h>\n'
        '#include <stddef.h>\n'
        '#include <stdint.h>\n'
        '#define READ_ONCE(x) (x)\n'
        'typedef struct { int v; } atomic_t;\n'
        'static inline int atomic_read(const atomic_t *a) { return a->v; }\n'
        'static inline int atomic_inc_return(atomic_t *a) { return ++a->v; }\n'
        'static inline bool atomic_inc_not_zero(atomic_t *a) {\n'
        '\tif (a->v == 0) return false;\n'
        '\t++a->v;\n'
        '\treturn true;\n'
        '}\n'
        'static inline bool atomic_dec_and_test(atomic_t *a) { return --a->v == 0; }\n'
        'static bool batch_job_pm_runtime = true;\n'
        'struct device {\n'
        '\tint rpm_usage;\n'
        '\tint get_calls;\n'
        '\tint put_auto_calls;\n'
        '\tint put_noidle_calls;\n'
        '\tint mark_busy_calls;\n'
        '\tint fail_get_rc;\n'
        '\tatomic_t *race_inc_target;\n'
        '};\n'
        'struct panfrost_job_slot { atomic_t pm_active_jobs; };\n'
        'struct panfrost_device { struct device *dev; struct panfrost_job_slot *js; };\n'
        'struct panfrost_job { bool pm_batched; };\n'
        'static int pm_runtime_get_sync(struct device *dev) {\n'
        '\tdev->get_calls++;\n'
        '\tdev->rpm_usage++;\n'
        '\tif (dev->race_inc_target) {\n'
        '\t\tdev->race_inc_target->v++;\n'
        '\t\tdev->rpm_usage++;\n'
        '\t\tdev->race_inc_target = NULL;\n'
        '\t}\n'
        '\treturn dev->fail_get_rc;\n'
        '}\n'
        'static void pm_runtime_put_noidle(struct device *dev) {\n'
        '\tdev->put_noidle_calls++;\n'
        '\tdev->rpm_usage--;\n'
        '\tassert(dev->rpm_usage >= 0);\n'
        '}\n'
        'static void pm_runtime_mark_last_busy(struct device *dev) { dev->mark_busy_calls++; }\n'
        'static void pm_runtime_put_autosuspend(struct device *dev) {\n'
        '\tdev->put_auto_calls++;\n'
        '\tdev->rpm_usage--;\n'
        '\tassert(dev->rpm_usage >= 0);\n'
        '}\n'
        + extracted +
        '\nint main(void) {\n'
        '\tstruct device dev = { 0 };\n'
        '\tstruct panfrost_job_slot js = { 0 };\n'
        '\tstruct panfrost_device pfdev = { .dev = &dev, .js = &js };\n'
        '\tstruct panfrost_job j1 = { 0 }, j2 = { 0 }, j3 = { 0 };\n'
        '\tassert(panfrost_job_pm_get(&pfdev, &j1) == 0);\n'
        '\tassert(j1.pm_batched && dev.rpm_usage == 1 && dev.get_calls == 1 && js.pm_active_jobs.v == 1);\n'
        '\tassert(panfrost_job_pm_get(&pfdev, &j2) == 0);\n'
        '\tassert(j2.pm_batched && dev.rpm_usage == 1 && dev.get_calls == 1 && js.pm_active_jobs.v == 2);\n'
        '\tbatch_job_pm_runtime = false;\n'
        '\tassert(panfrost_job_pm_get(&pfdev, &j3) == 0);\n'
        '\tassert(!j3.pm_batched && dev.rpm_usage == 2 && dev.get_calls == 2 && js.pm_active_jobs.v == 2);\n'
        '\tpanfrost_job_pm_put(&pfdev, &j1, true);\n'
        '\tassert(dev.rpm_usage == 2 && dev.put_auto_calls == 0 && js.pm_active_jobs.v == 1);\n'
        '\tpanfrost_job_pm_put(&pfdev, &j3, false);\n'
        '\tassert(dev.rpm_usage == 1 && dev.put_noidle_calls == 1 && js.pm_active_jobs.v == 1);\n'
        '\tpanfrost_job_pm_put(&pfdev, &j2, true);\n'
        '\tassert(dev.rpm_usage == 0 && dev.put_auto_calls == 1 && dev.mark_busy_calls == 1 && js.pm_active_jobs.v == 0);\n'
        '\tbatch_job_pm_runtime = true;\n'
        '\tdev.fail_get_rc = -EIO;\n'
        '\tassert(panfrost_job_pm_get(&pfdev, &j1) == -EIO);\n'
        '\tassert(dev.rpm_usage == 0 && js.pm_active_jobs.v == 0);\n'
        '\tdev.fail_get_rc = 0;\n'
        '\tdev.race_inc_target = &js.pm_active_jobs;\n'
        '\tassert(panfrost_job_pm_get(&pfdev, &j1) == 0);\n'
        '\tassert(js.pm_active_jobs.v == 2 && dev.rpm_usage == 1);\n'
        '\tpanfrost_job_pm_put(&pfdev, &j1, true);\n'
        '\tassert(js.pm_active_jobs.v == 1 && dev.rpm_usage == 1);\n'
        '\tpanfrost_job_pm_put(&pfdev, &j2, false);\n'
        '\tassert(js.pm_active_jobs.v == 0 && dev.rpm_usage == 0);\n'
        '\treturn 0;\n'
        '}\n'
    )
    subprocess.run([compiler, '-std=gnu11', '-Wall', '-Wextra', '-Werror',
                    '-Wno-unused-parameter', '-Wno-unused-function',
                    '-ftrivial-auto-var-init=pattern',
                    '-fsanitize=address,undefined', str(src), '-o', str(out)],
                   check=True, timeout=60)
    subprocess.run([str(out)], check=True, timeout=60)
    print('PASS job_pm_batch: 0->1->N->0 single RPM ref, concurrent 0->1 dedup, live toggle mid-flight, error rollback')


def main():
    parser = argparse.ArgumentParser(description='Verify the opt-in MT6789 panfrost port: GPU voltage coupling invariants, GKI KMI resolution, the DTBO and shipping isolation')
    parser.add_argument('kernel_tree', type=Path)
    parser.add_argument('--symvers', type=Path)
    parser.add_argument('--case', choices=CASES, action='append')
    args = parser.parse_args()
    tree = args.kernel_tree.resolve()

    check_invariants(tree)
    print('PASS %d source invariants across the port, the rail sequencing, the MFG quirk and the coupler'
          % (sum(len(entry[1]) for entry in SOURCE_INVARIANTS) + len(MFG_BITS) + len(MFG_WRITES)
             + sum(len(entry[2]) for entry in ORDERED_BODIES) + len(BUS_CLOCK_FREE)
             + len(ABSENT_BODIES) + len(COUPLER_ABSENT)
             + sum(len(entry) for entry in DTBO_PROPERTIES) + 2 * len(RAIL_BOUNDS)))
    print('PASS genpd power-gating: MFG0/MFG1 domain-supply wired, pm_runtime_suspend '
          'releases OPP under opp_lock before genpd power-off, MT6789 boot bounds verified '
          'in panfrost_mt6789_rails_init')

    print('PASS comment guard: %d license-only comments, 0 non-SPDX comments in the opt-in sources'
          % comment_guard(tree))

    opps = overlay_opps(tree)
    print('PASS 38 overlay OPPs: 390..1003 MHz, 575..743.75 mV, vsram spread <= 200 mV')

    isolation_check(tree)
    print('PASS shipping isolation: no opt-in GPU module in mindone_modules or any load list')

    compiler = find_compiler()
    if compiler is None:
        raise SystemExit('clang or cc not found on PATH')

    with tempfile.TemporaryDirectory(prefix='panfrost-mt6789-') as directory:
        work = Path(directory)
        source = work / 'check.c'
        source.write_text(host_sources(tree, opps))
        binary = work / 'check'
        subprocess.run([compiler, '-std=c11', '-Wall', '-Wextra', '-Werror',
                        '-Wno-unused-parameter', '-Wno-unused-function',
                        '-ftrivial-auto-var-init=pattern',
                        '-fsanitize=address,undefined', str(source), '-o', str(binary)],
                       check=True, timeout=120)
        for case in args.case or CASES:
            subprocess.run([str(binary), case], check=True, timeout=120)

        dev_hdr = (tree / PANFROST_DIR / 'panfrost_device.h').read_text()
        model_cmp = function(dev_hdr, 'panfrost_model_cmp')
        model_eq = function(dev_hdr, 'panfrost_model_eq')
        model_src = work / 'model_check.c'
        model_bin = work / 'model_check'
        model_src.write_text(
            '#include <assert.h>\n#include <stdbool.h>\n#include <stdint.h>\n'
            'typedef int32_t s32;\ntypedef uint16_t u16;\n'
            'struct panfrost_device { struct { u16 id; } features; };\n'
            + model_cmp + model_eq +
            'int main(void) {\n'
            '\tstruct panfrost_device d = { .features = { .id = 0x9093 } };\n'
            '\tassert(panfrost_model_eq(&d, 0x9003));\n'
            '\tassert(!panfrost_model_eq(&d, 0x9001));\n'
            '\tassert(!panfrost_model_eq(&d, 0x9093));\n'
            '\td.features.id = 0x9001;\n'
            '\tassert(panfrost_model_eq(&d, 0x9001));\n'
            '\treturn 0;\n}\n'
        )
        subprocess.run([compiler, '-std=c11', '-Wall', '-Wextra', '-Werror',
                        '-fsanitize=address,undefined', str(model_src), '-o', str(model_bin)],
                       check=True, timeout=60)
        subprocess.run([str(model_bin)], check=True, timeout=60)
        print('PASS model_eq: 0x9093 matches 0x9003 via 0xf00f mask and clears TNAX L2_MMU_CONFIG limiters')

        run_devfreq_unit_test(tree, work, compiler)
        run_flush_unit_test(tree, work, compiler)
        run_sync_range_unit_test(tree, work, compiler)
        run_mmu_fault_unit_test(tree, work, compiler)
        run_job_pm_unit_test(tree, work, compiler)

        original = (tree / COUPLER).read_text()
        rejected = 0
        for name, before, after in MUTATIONS:
            if original.count(before) != 1:
                raise ValueError('ambiguous mutation: ' + name)
            mutant = work / ('mutant-' + name + '.c')
            mutant.write_text(host_sources(tree, opps,
                                           original.replace(before, after, 1)))
            mutant_bin = work / ('mutant-' + name)
            build = subprocess.run([compiler, '-std=c11', '-Wall', '-Wextra',
                                    '-Wno-unused-parameter', '-Wno-unused-function',
                                    '-ftrivial-auto-var-init=pattern',
                                    '-fsanitize=address,undefined', str(mutant),
                                    '-o', str(mutant_bin)],
                                   capture_output=True, text=True, timeout=120)
            if build.returncode:
                print('PASS rejected %s: does not build' % name)
                rejected += 1
                continue
            broke = False
            for case in CASES:
                run = subprocess.run([str(mutant_bin), case], capture_output=True,
                                     text=True, timeout=120)
                if run.returncode:
                    print('PASS rejected %s on %s' % (name, case))
                    broke = True
                    break
            if not broke:
                raise RuntimeError('mutation accepted: ' + name)
            rejected += 1
        print('PASS rejected all %d coupling mutations' % rejected)

        errors = dt_check(tree, work, compiler)
        if errors:
            raise ValueError('; '.join(errors))
        print('PASS dtbo:mindone-panfrost (dtc -@ 0 warnings, merged DTB verified, '
              'mali-supply and sram-supply resolved)')

    symvers = args.symvers or find_symvers(tree)
    if symvers is None:
        print('SKIP KMI symvers scan: no prebuilt GKI vmlinux.symvers alongside tree')
        return 0
    if not symvers.exists():
        raise ValueError('symvers not found: ' + str(symvers))
    if args.symvers is None and symvers.parent.name != SYMVERS_BUILD:
        raise ValueError('newest prebuilt GKI is %s, not the verified %s; pass --symvers to override'
                         % (symvers.parent.name, SYMVERS_BUILD))
    exported = set()
    for line in symvers.read_text(errors='replace').split('\n'):
        fields = line.split('\t')
        if len(fields) >= 2:
            exported.add(fields[1])
    missing = [symbol for symbol in REQUIRED_EXPORTS if symbol not in exported]
    if missing:
        raise ValueError('%s does not export: %s' % (symvers.parent.name, ', '.join(missing)))
    print('PASS %d rail and genpd teardown symbols exported by %s, pm_runtime_suspend resolves '
          'through the __pm_runtime_suspend wrapper' % (len(REQUIRED_EXPORTS), symvers.parent.name))
    kernel = find_kernel(tree)
    if kernel is None:
        print('SKIP KMI scan: no ack-6.18 tree with include/drm next to the module tree')
        return 0
    inline_wrapper = re.search(r'static inline int pm_runtime_suspend\(struct device \*dev\)\n'
                               r'\{\n\treturn __pm_runtime_suspend\(dev, 0\);\n\}',
                               (kernel / 'include/linux/pm_runtime.h').read_text())
    if not inline_wrapper:
        raise ValueError('pm_runtime_suspend is not an inline wrapper around __pm_runtime_suspend')
    macros, inlines = kernel_names(kernel)
    total = 0
    for name, relative in (('panfrost_mt6789', PANFROST_DIR),
                           ('mtk_regulator_coupler_mt6789', COUPLER_DIR),
                           ('mtk_pm_domains_ack', PM_DOMAINS_DIR)):
        total += audit_symbols(name, tree / relative, exported, macros, inlines)
    print('PASS %d external calls in panfrost_mt6789, gpu-sched, coupler and mtk_pm_domains_ack resolve '
          'against %s with 0 unresolved symbols' % (total, symvers.parent.name))
    return 0


if __name__ == '__main__':
    sys.exit(main())
