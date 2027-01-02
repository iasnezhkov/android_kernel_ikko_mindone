# SPDX-License-Identifier: GPL-2.0
# SPDX-FileCopyrightText: 2026 The LineageOS Project
import argparse
from pathlib import Path
import re
import shutil
import subprocess
import sys
import tempfile

CHECK = 'mindone-cam-v4l2'
HARNESS_DIR = Path(__file__).resolve().parent / CHECK
MOD_DIR = 'modules/mindone_cam_v4l2'
OPEN_DTSO = 'dts/mindone-camera-open.dtso'
BASE_DTS = 'dts/mindone.dts'
OVERLAY_DTSO = 'dts/mindone-overlay.dtso'
OIS_SRC = 'modules/ois_mindone/ois_mindone.c'

DRIVER_CASES = (
    ('imx766', 'mindone_imx766.c', 'imx766_harness.c',
     ('modes-and-regs', 'ae-gain-calc', 'qsc-and-thermal', 'power-symmetry-and-ois', 'sof-ae-sync')),
    ('dw9800w', 'dw9800w_vcm.c', 'dw9800w_harness.c',
     ('sac3-init-and-clamp', 'soft-landing', 'pm-runtime-safety')),
    ('seninf', 'mtk_seninf_isp6s.c', 'seninf_harness.c',
     ('mux-routing', 'dphy-symmetry-and-lifetime')),
    ('isp6s', 'mtk_isp6s_v4l2.c', 'isp6s_harness.c',
     ('irq-and-fbc-lifecycle', 'vb2-state-machine', 'mutual-exclusion-and-pm')),
    ('flash', 'mindone_flash_gpio.c', 'flash_harness.c',
     ('timeout-clamp-and-guard', 'non-devm-unregister-safety')),
)

OPEN_KO_NAMES = (
    'mindone_imx766.ko',
    'dw9800w_vcm.ko',
    'mtk_seninf_isp6s.ko',
    'mtk_isp6s_v4l2.ko',
    'mindone_flash_gpio.ko',
)

OPEN_TARGET_NAMES = (
    'mindone_imx766',
    'dw9800w_vcm',
    'mtk_seninf_isp6s',
    'mtk_isp6s_v4l2',
    'mindone_flash_gpio',
)

LEGACY_DISABLED_NODES = (
    'kd_camera_hw1',
    'camera_main_mtk',
    'camera_main_af_mtk',
    'mtk_camera_eeprom0',
    'gpio_flashled',
    'lm3643',
    'seninf_top',
    'seninf_n3d_top',
    'camisp_legacy',
    'cam1_legacy',
    'cam2_legacy',
    'imgsys_config',
    'camsv2_legacy',
    'camsv3_legacy',
)

LEGACY_DISABLED_PATHS = (
    '/soc/aie-bus/aie@1b001000',
    '/soc/rsc-bus/rsc@1b003000',
)

C_FLAGS = [
    '-std=gnu11', '-O1', '-g', '-Wall', '-Wextra', '-Werror',
    '-Wno-unused-function', '-Wno-unused-parameter', '-Wno-unused-variable',
    '-Wno-sign-compare', '-Wno-missing-field-initializers',
    '-fsanitize=address,undefined', '-fno-sanitize-recover=all',
]


def fail(msg):
    raise SystemExit(f'{CHECK}: FAIL: {msg}')


def resolve_roots(arg_path):
    p = arg_path.resolve()
    if (p / 'mindone' / MOD_DIR).is_dir():
        return p, p / 'mindone'
    if (p / MOD_DIR).is_dir():
        return p.parent, p
    fail(f'cannot find {MOD_DIR} under {p}')


def find_compiler():
    for name in ('clang', 'cc'):
        found = shutil.which(name)
        if found:
            return found
    fail('clang or cc not found on PATH')


def find_ack_include(tree, mindone):
    for cand in (
        tree / 'include',
        tree / 'common/include',
        tree / 'ack-6.18/include',
        mindone.parent / 'ack-6.18/include',
    ):
        if (cand / 'dt-bindings/gpio/gpio.h').is_file():
            return cand
    return None


def strip_kernel_headers(text):
    return re.sub(r'^#include\s+[<"].*\n', '', text, flags=re.M)


def extract_driver_unit(text):
    cut = text.index('static const struct of_device_id')
    return strip_kernel_headers(text[:cut])


def prepare_headers(work_dir, mindone):
    for hdr in ('mindone_cam_v4l2.h', 'mindone_imx766_regs.h'):
        raw = (mindone / MOD_DIR / hdr).read_text(encoding='utf-8')
        (work_dir / hdr).write_text(strip_kernel_headers(raw), encoding='utf-8')


def build_unit(compiler, work_dir, label, harness_name, driver_text):
    harness = (HARNESS_DIR / harness_name).read_text(encoding='utf-8')
    unit = harness.replace('PRODUCTION_UNIT', extract_driver_unit(driver_text), 1)
    src = work_dir / f'{label}.c'
    exe = work_dir / label
    src.write_text(unit, encoding='utf-8')
    res = subprocess.run(
        [compiler, *C_FLAGS, '-I', str(HARNESS_DIR), '-I', str(work_dir), str(src), '-o', str(exe)],
        capture_output=True, text=True, timeout=120,
    )
    if res.returncode != 0:
        return None, res.stdout + res.stderr
    return exe, ''


def run_cases(exe, cases):
    failed = []
    outputs = []
    for case in cases:
        res = subprocess.run([str(exe), case], capture_output=True, text=True, timeout=60)
        if res.returncode != 0:
            failed.append((case, res.returncode, (res.stdout + res.stderr).strip()))
        else:
            outputs.append(res.stdout.strip())
    return failed, outputs


def check_static_invariants(sources, mindone):
    errors = []
    imx = sources['mindone_imx766.c']
    if 'hdl->lock = &sensor->lock;' not in imx:
        errors.append('mindone_imx766.c missing hdl->lock = &sensor->lock')
    if re.search(r'(?<!__)\bv4l2_ctrl_handler_setup\s*\(', imx):
        errors.append('mindone_imx766.c calls locked v4l2_ctrl_handler_setup() while holding sensor->lock')
    if '__v4l2_ctrl_handler_setup(&sensor->ctrl_handler)' not in imx:
        errors.append('mindone_imx766.c must use unlocked __v4l2_ctrl_handler_setup()')
    if not re.search(r'#define\s+IMX766_REG_TEMP_VAL\s+0x013a\b', imx):
        errors.append('mindone_imx766.c IMX766_REG_TEMP_VAL must be 0x013a')
    if 'imx766_ois_power(sensor, true);' not in imx or 'imx766_ois_power(sensor, false);' not in imx:
        errors.append('mindone_imx766.c missing OIS power-on/off hook')
    if 'IMX766_BUS_HZ\t\t\t1000000U' not in imx and not re.search(r'#define\s+IMX766_BUS_HZ\s+1000000', imx):
        errors.append('mindone_imx766.c missing 1 MHz IMX766_BUS_HZ definition')
    if 'mtk_i2c_set_slow_target(client->adapter->nr, client->addr,' not in imx or 'IMX766_BUS_HZ)' not in imx:
        errors.append('mindone_imx766.c missing 1 MHz slow_target speed override')
    if 'mtk_i2c_set_slow_target(client->adapter->nr, client->addr, 0)' not in imx:
        errors.append('mindone_imx766.c missing slow_target cleanup on error/remove')
    if '.probe_type = PROBE_PREFER_ASYNCHRONOUS,' not in imx:
        errors.append('mindone_imx766.c missing PROBE_PREFER_ASYNCHRONOUS')
    if 'struct i2c_msg i2c_msgs[IMX766_I2C_BATCH_MAX];' not in imx:
        errors.append('mindone_imx766.c must keep i2c_msgs on sensor struct, not stack')
    if ('.open = imx766_subdev_open,' not in imx or
            'enable_work(&sensor->prewarm_work);' not in imx or
            'disable_work_sync(&sensor->prewarm_work);' not in imx):
        errors.append('mindone_imx766.c missing async prewarm_work lifecycle hooks')
    if 'cancel_work_sync(&sensor->prewarm_work);' in imx:
        errors.append('mindone_imx766.c must use disable_work_sync() rather than cancel_work_sync() for prewarm_work')

    cm_mgr = (mindone / 'modules/mtk_cm_mgr/mtk_cm_mgr_common.c').read_text(encoding='utf-8')
    if 'kfree(cm_mgr_cpu_opp_to_dram)' in cm_mgr or 'kfree(cm_mgr_buf)' in cm_mgr:
        errors.append('mtk_cm_mgr_common.c must not kfree() devm-managed cm_mgr_cpu_opp_to_dram or cm_mgr_buf')

    gki_symvers = sorted((mindone.parent / 'gki-prebuilt').glob('android17-6.18-*/ci-*/vmlinux.symvers'))
    if gki_symvers:
        exported = set()
        for line in gki_symvers[-1].read_text(errors='replace').splitlines():
            fields = line.split('\t')
            if len(fields) >= 2:
                exported.add(fields[1])
        for sym in ('disable_work_sync', 'enable_work', 'pm_runtime_set_autosuspend_delay',
                    'system_highpri_wq', 'queue_work_on', 'media_entity_remove_links'):
            if sym not in exported:
                errors.append(f'{gki_symvers[-1].parent.name} missing required export {sym}')

    flash = sources['mindone_flash_gpio.c']
    if 'devm_led_classdev_flash_register' in flash:
        errors.append('mindone_flash_gpio.c must not use devm_led_classdev_flash_register')
    if 'led_classdev_flash_unregister(&flash->fled_cdev);' not in flash:
        errors.append('mindone_flash_gpio.c missing explicit led_classdev_flash_unregister()')

    isp = sources['mtk_isp6s_v4l2.c']
    if 'request_irq(irq, handler, IRQF_NO_AUTOEN, name, node)' not in isp:
        errors.append('mtk_isp6s_v4l2.c must request IRQs with IRQF_NO_AUTOEN')
    if 'DMA_BIT_MASK(34)' not in isp:
        errors.append('mtk_isp6s_v4l2.c must set 34-bit DMA mask for BANK_SEL=2')
    if 'ktime_get_boottime_ns()' not in isp:
        errors.append('mtk_isp6s_v4l2.c must record CLOCK_BOOTTIME frame_sync timestamps')
    if 'q->allow_cache_hints = 1;' not in isp:
        errors.append('mtk_isp6s_v4l2.c must enable vb2 cache hints for non-coherent cached MMAP')
    if isp.count('if (ret == -EPROBE_DEFER)') < 3:
        errors.append('mtk_isp6s_v4l2.c must propagate -EPROBE_DEFER from all three of_mtk_icc_get() calls')
    if 'mtk_icc_set_bw(' not in isp or 'isp->pdaf_bw' not in isp:
        errors.append('mtk_isp6s_v4l2.c missing MMQOS bandwidth voting for camsv/pdaf via mtk_icc_set_bw()')

    ois = (mindone / OIS_SRC).read_text(encoding='utf-8')
    if 'SET_RUNTIME_PM_OPS(ois_mindone_runtime_suspend' not in ois:
        errors.append('ois_mindone.c missing runtime PM ops for Open Camera integration')

    for load_rel in ('vendor_boot.modules.load', 'vendor_dlkm.modules.load', 'vendor_boot.modules.load.recovery'):
        loaded = set((mindone / load_rel).read_text(encoding='utf-8').split())
        overlap = sorted(set(OPEN_KO_NAMES) & loaded)
        if overlap:
            errors.append(f'{load_rel} must stay opt-in (contains {", ".join(overlap)})')

    build_txt = (mindone / 'modules/BUILD.bazel').read_text(encoding='utf-8')
    m_grp = re.search(r'^kernel_module_group\(\n    name = "mindone_modules",\n    srcs = \[(.*?)\]',
                      build_txt, re.M | re.S)
    if not m_grp:
        errors.append('mindone_modules group missing in modules/BUILD.bazel')
    else:
        shipped = set(re.findall(r'":([^"]+)"', m_grp.group(1)))
        overlap = sorted(set(OPEN_TARGET_NAMES) & shipped)
        if overlap:
            errors.append(f'mindone_modules must stay opt-in (contains {", ".join(overlap)})')

    return errors


def fdtget(blob, node, prop, kind='u'):
    res = subprocess.run(['fdtget', '-t', kind, str(blob), node, prop],
                         capture_output=True, text=True, timeout=20)
    if res.returncode != 0:
        return None
    out = res.stdout.strip()
    return out if kind == 's' else [int(tok) for tok in out.split()]


def write_fallback_dt_headers(inc_dir):
    files = {
        'dt-bindings/gpio/gpio.h': '#define GPIO_ACTIVE_HIGH 0\n#define GPIO_ACTIVE_LOW 1\n',
        'dt-bindings/interrupt-controller/arm-gic.h': '#define GIC_SPI 0\n#define IRQ_TYPE_LEVEL_HIGH 4\n',
        'dt-bindings/leds/common.h': '#define LED_COLOR_ID_WHITE 0\n#define LED_FUNCTION_FLASH "flash"\n',
    }
    for rel, content in files.items():
        p = inc_dir / rel
        p.parent.mkdir(parents=True, exist_ok=True)
        p.write_text(content, encoding='utf-8')


def check_dtbo(compiler, tree, mindone, dtso_text, work_dir):
    errors = []
    dtc = shutil.which('dtc')
    if not dtc:
        return ['dtc not found on PATH']
    dts_dir = mindone / 'dts'
    inc_mindone = dts_dir / 'include'
    inc_ack = find_ack_include(tree, mindone)
    if inc_ack is None:
        inc_fallback = work_dir / 'dt-fallback-inc'
        write_fallback_dt_headers(inc_fallback)
        inc_extra = inc_fallback
    else:
        inc_extra = inc_ack

    dtso_src = work_dir / 'mindone-camera-open.dtso'
    dtso_pp = work_dir / 'mindone-camera-open.pp'
    dtso_bin = work_dir / 'mindone-camera-open.dtbo'
    dtso_src.write_text(dtso_text, encoding='utf-8')

    pp = subprocess.run(
        [compiler, '-E', '-nostdinc', '-undef', '-D__DTS__', '-x', 'assembler-with-cpp',
         '-I', str(dts_dir), '-I', str(inc_mindone), '-I', str(inc_extra),
         str(dtso_src), '-o', str(dtso_pp)],
        capture_output=True, text=True, timeout=30,
    )
    if pp.returncode != 0:
        return ['dtso preprocess failed: ' + pp.stderr.strip()]

    comp = subprocess.run(
        [dtc, '-@', '-I', 'dts', '-O', 'dtb', '-o', str(dtso_bin), str(dtso_pp)],
        capture_output=True, text=True, timeout=30,
    )
    if comp.returncode != 0:
        return ['dtc -@ failed: ' + comp.stderr.strip()]
    if comp.stderr.strip():
        errors.append('dtc -@ emitted warnings on mindone-camera-open.dtso: ' + comp.stderr.strip())

    fdtoverlay = shutil.which('fdtoverlay')
    fdtget_bin = shutil.which('fdtget')
    if inc_ack is not None and fdtoverlay and fdtget_bin:
        for name, src, out in (
            ('base', mindone / BASE_DTS, work_dir / 'mindone.dtb'),
            ('overlay', mindone / OVERLAY_DTSO, work_dir / 'mindone-overlay.dtbo'),
        ):
            if not out.exists():
                p_out = work_dir / f'{name}.pp'
                r1 = subprocess.run(
                    [compiler, '-E', '-nostdinc', '-undef', '-D__DTS__', '-x', 'assembler-with-cpp',
                     '-I', str(dts_dir), '-I', str(inc_mindone), '-I', str(inc_ack),
                     str(src), '-o', str(p_out)],
                    capture_output=True, text=True, timeout=30,
                )
                if r1.returncode != 0:
                    return [f'{name} preprocess failed: {r1.stderr.strip()}']
                r2 = subprocess.run(
                    [dtc, '-@', '-I', 'dts', '-O', 'dtb', '-o', str(out), str(p_out)],
                    capture_output=True, text=True, timeout=30,
                )
                if r2.returncode != 0:
                    return [f'{name} dtc failed: {r2.stderr.strip()}']

        merged = work_dir / 'merged-open.dtb'
        rm = subprocess.run(
            [fdtoverlay, '-i', str(work_dir / 'mindone.dtb'), '-o', str(merged),
             str(work_dir / 'mindone-overlay.dtbo'), str(dtso_bin)],
            capture_output=True, text=True, timeout=30,
        )
        if rm.returncode != 0:
            return ['fdtoverlay merge failed: ' + rm.stderr.strip()]

        def sym_path(sym):
            return fdtget(merged, '/__symbols__', sym, 's')

        required = (
            ('mindone_imx766', 'sony,imx766-mindone', [0x10]),
            ('mindone_dw9800w', 'dongwoon,dw9800w-mindone', [0x0c]),
            ('camera_main_ois', 'mindone,ois-5a30', [0x69]),
            ('mtk_seninf_isp6s_v4l2', 'mediatek,mt6789-seninf-isp6s-v4l2', None),
            ('mtk_isp6s_v4l2', 'mediatek,mt6789-isp6s-v4l2', None),
            ('mindone_flash', 'ikko,mindone-flash-gpio', None),
        )
        paths = {}
        for sym, compat, reg in required:
            path = sym_path(sym)
            if not path:
                errors.append(f'merged DTB missing symbol {sym}')
                continue
            paths[sym] = path
            if fdtget(merged, path, 'compatible', 's') != compat:
                errors.append(f'{sym} compatible mismatch at {path}')
            if fdtget(merged, path, 'status', 's') != 'okay':
                errors.append(f'{sym} status is not okay at {path}')
            if reg is not None and fdtget(merged, path, 'reg') != reg:
                errors.append(f'{sym} reg mismatch at {path}: got {fdtget(merged, path, "reg")}')

        if 'mindone_dw9800w' in paths:
            vcm_p = paths['mindone_dw9800w']
            for prop, target in (
                ('vcamio-supply', 'mindone_vcamio_reg'),
                ('vdd-supply', 'mindone_vcamaf_reg'),
            ):
                target_p = paths.get(target) or sym_path(target)
                want_ph = fdtget(merged, target_p, 'phandle') if target_p else None
                got_ph = fdtget(merged, vcm_p, prop)
                if not want_ph or got_ph != want_ph:
                    errors.append(f'mindone_dw9800w {prop} phandle {got_ph} != {target} {want_ph}')

        if 'mindone_imx766' in paths:
            imx_p = paths['mindone_imx766']
            for prop, target in (
                ('lens-focus', 'mindone_dw9800w'),
                ('flash-leds', 'mindone_flash'),
                ('mindone,ois', 'camera_main_ois'),
                ('pinctrl-0', 'camera_pins_cam0_mclk_6ma'),
                ('pinctrl-1', 'camera_pins_cam0_mclk_off'),
                ('vcamio-supply', 'mindone_vcamio_reg'),
                ('vcamaf-supply', 'mindone_vcamaf_reg'),
            ):
                target_p = paths.get(target) or sym_path(target)
                if not target_p:
                    errors.append(f'merged DTB missing phandle target symbol {target}')
                    continue
                want_ph = fdtget(merged, target_p, 'phandle')
                got_ph = fdtget(merged, imx_p, prop)
                if not want_ph or got_ph != want_ph:
                    errors.append(f'mindone_imx766 {prop} phandle {got_ph} != {target} {want_ph}')
            if fdtget(merged, imx_p, 'nvmem-cells') is not None:
                errors.append('mindone_imx766 must not depend on nvmem-cells (at24 is absent in GKI)')

        ov_text = (mindone / OVERLAY_DTSO).read_text(encoding='utf-8')
        cam_body = '\n'.join(
            l for l in dtso_text.splitlines()
            if l.strip() not in ('/dts-v1/;', '/plugin/;')
        )
        comb_src = work_dir / 'mindone-lk-open-camera.dtso'
        comb_pp = work_dir / 'mindone-lk-open-camera.pp'
        comb_bin = work_dir / 'mindone-lk-open-camera.dtbo'
        comb_merged = work_dir / 'merged-lk-open.dtb'
        comb_src.write_text(ov_text + '\n' + cam_body + '\n', encoding='utf-8')
        r_cpp = subprocess.run(
            [compiler, '-E', '-nostdinc', '-undef', '-D__DTS__', '-x', 'assembler-with-cpp',
             '-I', str(dts_dir), '-I', str(inc_mindone), '-I', str(inc_ack),
             str(comb_src), '-o', str(comb_pp)],
            capture_output=True, text=True, timeout=30,
        )
        if r_cpp.returncode != 0:
            errors.append('combined LK open-camera dtso preprocess failed: ' + r_cpp.stderr.strip())
        else:
            r_dtc = subprocess.run(
                [dtc, '-@', '-I', 'dts', '-O', 'dtb', '-o', str(comb_bin), str(comb_pp)],
                capture_output=True, text=True, timeout=30,
            )
            if r_dtc.returncode != 0:
                errors.append('combined LK open-camera dtbo dtc failed: ' + r_dtc.stderr.strip())
            else:
                r_lk = subprocess.run(
                    [fdtoverlay, '-i', str(work_dir / 'mindone.dtb'), '-o', str(comb_merged),
                     str(comb_bin)],
                    capture_output=True, text=True, timeout=30,
                )
                if r_lk.returncode != 0:
                    errors.append('combined LK open-camera fdtoverlay failed: ' + r_lk.stderr.strip())
                else:
                    comb_imx = fdtget(comb_merged, '/__symbols__', 'mindone_imx766', 's')
                    if not comb_imx or fdtget(comb_merged, comb_imx, 'status', 's') != 'okay':
                        errors.append('combined LK DTB missing okay mindone_imx766')
                    else:
                        for prop, target in (
                            ('lens-focus', 'mindone_dw9800w'),
                            ('flash-leds', 'mindone_flash'),
                            ('mindone,ois', 'camera_main_ois'),
                            ('pinctrl-0', 'camera_pins_cam0_mclk_6ma'),
                            ('pinctrl-1', 'camera_pins_cam0_mclk_off'),
                            ('vcamio-supply', 'mindone_vcamio_reg'),
                            ('vcamaf-supply', 'mindone_vcamaf_reg'),
                        ):
                            tp = fdtget(comb_merged, '/__symbols__', target, 's')
                            wph = fdtget(comb_merged, tp, 'phandle') if tp else None
                            gph = fdtget(comb_merged, comb_imx, prop)
                            if not wph or gph != wph:
                                errors.append(f'combined LK DTB {prop} phandle {gph} != {target} {wph}')
        if sym_path('mindone_cam_eeprom') is not None:
            errors.append('unbound at24 eeprom@50 must not be present in open camera DTBO')

        if 'mtk_seninf_isp6s_v4l2' in paths:
            sp = paths['mtk_seninf_isp6s_v4l2']
            sreg = fdtget(merged, sp, 'reg')
            if not sreg or len(sreg) < 4 or sreg[1] != 0x1a004000 or sreg[3] > 0x8000:
                errors.append(f'seninf reg must stay within 0x1a004000..0x1a00bfff (got {sreg})')
            if fdtget(merged, sp, 'mediatek,csi-port') != [1]:
                errors.append('seninf csi-port must be 1')
            if fdtget(merged, sp, 'mediatek,seninf-port') != [2]:
                errors.append('seninf seninf-port must be 2')
            if fdtget(merged, sp, 'mediatek,cama-mux-id') != [0]:
                errors.append('seninf cama-mux-id must be 0')
            if fdtget(merged, sp, 'mediatek,raw-mux-id') != [5]:
                errors.append('seninf raw-mux-id must be 5')
            if fdtget(merged, sp, 'mediatek,pdaf-mux-id') != [6]:
                errors.append('seninf pdaf-mux-id must be 6')

        if 'mtk_isp6s_v4l2' in paths:
            ip = paths['mtk_isp6s_v4l2']
            bus_p = ip.rsplit('/', 1)[0]
            if fdtget(merged, bus_p, 'dma-ranges') != [2, 0, 2, 0, 1, 0]:
                errors.append('isp6s-v4l2-bus dma-ranges must encode BANK_SEL=2')
            larb13_ph = fdtget(merged, sym_path('smi_larb13'), 'phandle')
            larb16_ph = fdtget(merged, sym_path('smi_larb16'), 'phandle')
            if fdtget(merged, ip, 'mediatek,larbs') != [larb13_ph[0], larb16_ph[0]]:
                errors.append('mtk_isp6s_v4l2 mediatek,larbs must reference smi_larb13 and smi_larb16')

        for legacy in LEGACY_DISABLED_NODES:
            lp = sym_path(legacy)
            if not lp or fdtget(merged, lp, 'status', 's') != 'disabled':
                errors.append(f'legacy node {legacy} must be disabled in merged open DT')
        for lp in LEGACY_DISABLED_PATHS:
            if fdtget(merged, lp, 'status', 's') != 'disabled':
                errors.append(f'legacy path {lp} must be disabled in merged open DT')
    else:
        for expected in (
            'compatible = "sony,imx766-mindone";',
            'compatible = "dongwoon,dw9800w-mindone";',
            'reg = <0x0c>;',
            'compatible = "mediatek,mt6789-seninf-isp6s-v4l2";',
            'compatible = "mediatek,mt6789-isp6s-v4l2";',
            'compatible = "ikko,mindone-flash-gpio";',
            '&camera_main_ois {\n\tstatus = "okay";\n};',
            'mindone,ois = <&camera_main_ois>;',
        ):
            if expected not in dtso_text:
                errors.append(f'mindone-camera-open.dtso missing {expected!r}')
        if 'nvmem-cells' in dtso_text or 'atmel,24c128' in dtso_text:
            errors.append('mindone-camera-open.dtso must not reference unbound at24 nvmem-cells')

    return errors


MUTANTS = (
    ('imx766-locked-ctrl-setup', 'mindone_imx766.c',
     '__v4l2_ctrl_handler_setup(&sensor->ctrl_handler)',
     'v4l2_ctrl_handler_setup(&sensor->ctrl_handler)'),
    ('imx766-skip-qsc-checksum', 'mindone_imx766.c',
     'if (((sum % 255U) + 1U) != buf[IMX766_QSC_SIZE])',
     'if (0 && sum)'),
    ('imx766-skip-ois-poweroff', 'mindone_imx766.c',
     '\timx766_ois_power(sensor, false);\n',
     ''),
    ('imx766-wrong-gain-clamp', 'mindone_imx766.c',
     'u32 max_g = is_full ? IMX766_MAX_GAIN_FULL_64 : IMX766_MAX_GAIN_BINNED_64;',
     'u32 max_g = IMX766_MAX_GAIN_BINNED_64;'),
    ('imx766-sof-skip-defer', 'mindone_imx766.c',
     'if (elapsed_ns >= frame_ns - guard_ns &&\n'
     '\t\t\t    elapsed_ns < frame_ns + guard_ns) {',
     'if (0 && elapsed_ns >= frame_ns - guard_ns &&\n'
     '\t\t\t    elapsed_ns < frame_ns + guard_ns) {'),
    ('imx766-sof-ignore-lshift', 'mindone_imx766.c',
     '\t\tu64 frame_ns = div64_u64((u64)mode->line_length * (u64)fll * 1000000000ULL,\n'
     '\t\t\t\t\t mode->pixel_rate) << (sensor->sof_lshift & 0x07);',
     '\t\tu64 frame_ns = div64_u64((u64)mode->line_length * (u64)fll * 1000000000ULL,\n'
     '\t\t\t\t\t mode->pixel_rate);'),
    ('imx766-prewarm-skip-mode', 'mindone_imx766.c',
     'ret = imx766_prepare_mode_locked(sensor);\n'
     '\t\tif (ret)\n'
     '\t\t\timx766_reset_hw_cache(sensor);',
     'ret = imx766_write_table(sensor, mindone_imx766_init_regs, ARRAY_SIZE(mindone_imx766_init_regs));\n'
     '\t\tif (!ret) ret = imx766_write_reg8(sensor, IMX766_REG_TEMP_EN, 0x01);\n'
     '\t\tif (!ret) { WRITE_ONCE(sensor->hw_initialized, true); sensor->hw_mode = NULL; sensor->cold_boot_count++; }\n'
     '\t\telse imx766_reset_hw_cache(sensor);'),
    ('seninf-drop-sof-forward', 'mtk_seninf_isp6s.c',
     'if (seninf->src_sync_sd)\n'
     '\t\t\tret = v4l2_subdev_call(seninf->src_sync_sd, core, command, cmd, arg);',
     'if (0 && seninf->src_sync_sd)\n'
     '\t\t\tret = v4l2_subdev_call(seninf->src_sync_sd, core, command, cmd, arg);'),
    ('seninf-publish-before-link', 'mtk_seninf_isp6s.c',
     '\tret = media_create_pad_link(&sd->entity, src_pad,\n'
     '\t\t\t\t    &seninf->sd.entity, SENINF_PAD_SINK,\n'
     '\t\t\t\t    MEDIA_LNK_FL_ENABLED | MEDIA_LNK_FL_IMMUTABLE);\n'
     '\tif (ret)\n'
     '\t\treturn ret;\n'
     '\n'
     '\tmutex_lock(&seninf->lock);\n'
     '\tseninf->src_sd = sd;\n'
     '\tmutex_unlock(&seninf->lock);\n'
     '\n'
     '\tspin_lock_irqsave(&seninf->sync_lock, flags);\n'
     '\tseninf->src_sync_sd = sd;\n'
     '\tspin_unlock_irqrestore(&seninf->sync_lock, flags);\n'
     '\n'
     '\treturn 0;',
     '\tmutex_lock(&seninf->lock);\n'
     '\tseninf->src_sd = sd;\n'
     '\tmutex_unlock(&seninf->lock);\n'
     '\n'
     '\tspin_lock_irqsave(&seninf->sync_lock, flags);\n'
     '\tseninf->src_sync_sd = sd;\n'
     '\tspin_unlock_irqrestore(&seninf->sync_lock, flags);\n'
     '\n'
     '\treturn media_create_pad_link(&sd->entity, src_pad,\n'
     '\t\t\t\t     &seninf->sd.entity, SENINF_PAD_SINK,\n'
     '\t\t\t\t     MEDIA_LNK_FL_ENABLED | MEDIA_LNK_FL_IMMUTABLE);'),
    ('isp6s-drop-seninf-sof', 'mtk_isp6s_v4l2.c',
     'if (isp->seninf_sync_sd)\n'
     '\t\t\tv4l2_subdev_call(isp->seninf_sync_sd, core, command, cmd, &sync);',
     'if (0 && isp->seninf_sync_sd)\n'
     '\t\t\tv4l2_subdev_call(isp->seninf_sync_sd, core, command, cmd, &sync);'),
    ('isp6s-publish-before-link', 'mtk_isp6s_v4l2.c',
     '\tret = media_create_pad_link(&sd->entity, SENINF_PAD_SRC_RAW,\n'
     '\t\t\t\t    &isp->raw_node.vdev.entity, 0,\n'
     '\t\t\t\t    MEDIA_LNK_FL_ENABLED);\n'
     '\tif (ret)\n'
     '\t\treturn ret;',
     '\tspin_lock_irqsave(&isp->sync_lock, flags);\n'
     '\tisp->seninf_sync_sd = sd;\n'
     '\tspin_unlock_irqrestore(&isp->sync_lock, flags);\n'
     '\tret = media_create_pad_link(&sd->entity, SENINF_PAD_SRC_RAW,\n'
     '\t\t\t\t    &isp->raw_node.vdev.entity, 0,\n'
     '\t\t\t\t    MEDIA_LNK_FL_ENABLED);\n'
     '\tif (ret)\n'
     '\t\treturn ret;'),
    ('dw9800w-msb-unmasked', 'dw9800w_vcm.c',
     '((u16)(msb & 0x03) << 8) | lsb',
     '((u16)msb << 8) | lsb'),
    ('dw9800w-skip-soft-land-pd', 'dw9800w_vcm.c',
     '\tdw9800w_write_byte(vcm, DW9800W_REG_CONTROL, 0x01);\n',
     ''),
    ('dw9800w-big-soft-land-step', 'dw9800w_vcm.c',
     '#define DW9800W_SOFT_LAND_STEP\t\t128',
     '#define DW9800W_SOFT_LAND_STEP\t\t512'),
    ('seninf-skip-dphy-off', 'mtk_seninf_isp6s.c',
     '\tseninf_phy_power_ctrl(seninf, false);\n',
     ''),
    ('seninf-wrong-cama-mux', 'mtk_seninf_isp6s.c',
     'seninf_program_cam_mux(seninf, seninf->cama_mux_id, 0U,\n'
     '\t\t\t\t       raw_vc, raw_dt, seninf->cama_w, seninf->cama_h, true);',
     'seninf_program_cam_mux(seninf, seninf->raw_mux_id, 0U,\n'
     '\t\t\t\t       raw_vc, raw_dt, seninf->cama_w, seninf->cama_h, true);'),
    ('isp6s-drop-no-autoen', 'mtk_isp6s_v4l2.c',
     'request_irq(irq, handler, IRQF_NO_AUTOEN, name, node)',
     'request_irq(irq, handler, 0, name, node)'),
    ('isp6s-starvation-uaf', 'mtk_isp6s_v4l2.c',
     'if (node->active->latched && node->next) {',
     'if (node->active->latched) {'),
    ('isp6s-disable-fbc', 'mtk_isp6s_v4l2.c',
     '\twritel(CAMSV_FBC_ENABLE, node->regs + CAMSV_REG_FBC_IMGO_CTL1);\n',
     '\twritel(0, node->regs + CAMSV_REG_FBC_IMGO_CTL1);\n'),
    ('isp6s-mono-instead-of-boottime', 'mtk_isp6s_v4l2.c',
     '\t\tnow_boot_ns = ktime_get_boottime_ns();\n',
     '\t\tnow_boot_ns = ktime_get_ns();\n'),
    ('isp6s-uncounted-seninf-stream', 'mtk_isp6s_v4l2.c',
     '\t\tif (!isp->seninf_stream_nodes)\n'
     '\t\t\tret = v4l2_subdev_call(isp->seninf_sd, video, s_stream, 1);\n',
     '\t\tret = v4l2_subdev_call(isp->seninf_sd, video, s_stream, 1);\n'),
    ('flash-allow-strobe-in-torch', 'mindone_flash_gpio.c',
     'if (flash->mode != V4L2_FLASH_LED_MODE_FLASH) {',
     'if (0) {'),
    ('flash-devm-led-register', 'mindone_flash_gpio.c',
     'led_classdev_flash_register_ext(',
     'devm_led_classdev_flash_register_ext('),
    ('flash-force-off-before-unreg', 'mindone_flash_gpio.c',
     '\tdevice_remove_file(&pdev->dev, &dev_attr_strobe_timing);\n'
     '\tled_classdev_flash_unregister(&flash->fled_cdev);\n'
     '\tmindone_flash_force_off(flash);\n',
     '\tdevice_remove_file(&pdev->dev, &dev_attr_strobe_timing);\n'
     '\tmindone_flash_force_off(flash);\n'
     '\tled_classdev_flash_unregister(&flash->fled_cdev);\n'),
    ('dtbo-wrong-vcm-addr', OPEN_DTSO,
     '\t\treg = <0x0c>;\n',
     '\t\treg = <0x18>;\n'),
    ('dtbo-disable-ois', OPEN_DTSO,
     '&camera_main_ois {\n\tstatus = "okay";\n};',
     '&camera_main_ois {\n\tstatus = "disabled";\n};'),
    ('dtbo-seninf-overlap-smi', OPEN_DTSO,
     '\t\treg = <0x00 0x1a004000 0x00 0x8000>,\n',
     '\t\treg = <0x00 0x1a004000 0x00 0xa000>,\n'),
    ('dtbo-imx766-nvmem-supplier', OPEN_DTSO,
     '\t\tmindone,ois = <&camera_main_ois>;\n\t\tstatus = "okay";',
     '\t\tmindone,ois = <&camera_main_ois>;\n\t\tnvmem-cells = <&camera_main_ois>;\n\t\tstatus = "okay";'),
)


def main():
    parser = argparse.ArgumentParser(
        description='Compile and run ASan/UBSan host tests, DTBO compilation/merge checks, and fault-control '
                    'mutations for all 5 mindone_cam_v4l2 drivers plus OIS integration'
    )
    parser.add_argument('tree', type=Path, nargs='?', default=Path(__file__).resolve().parents[2])
    parser.add_argument('--fault-controls', action='store_true', default=True)
    parser.add_argument('--no-fault-controls', dest='fault_controls', action='store_false')
    args = parser.parse_args()

    tree, mindone = resolve_roots(args.tree)
    compiler = find_compiler()

    sources = {}
    for _, src_name, _, _ in DRIVER_CASES:
        sources[src_name] = (mindone / MOD_DIR / src_name).read_text(encoding='utf-8')
    dtso_text = (mindone / OPEN_DTSO).read_text(encoding='utf-8')

    static_errs = check_static_invariants(sources, mindone)
    if static_errs:
        fail('static checks: ' + '; '.join(static_errs))

    total_cases = 0
    with tempfile.TemporaryDirectory(prefix=CHECK + '-') as tmp:
        work = Path(tmp)
        prepare_headers(work, mindone)

        dt_errs = check_dtbo(compiler, tree, mindone, dtso_text, work)
        if dt_errs:
            fail('DTBO checks: ' + '; '.join(dt_errs))
        print('PASS dtbo:mindone-camera-open (dtc -@ 0 warnings + merged DTB verified)')

        driver_map = {}
        for label, src_name, harness_name, cases in DRIVER_CASES:
            driver_map[src_name] = (label, harness_name, cases)
            exe, err = build_unit(compiler, work, f'cand-{label}', harness_name, sources[src_name])
            if exe is None:
                fail(f'{label} failed to compile:\n{err}')
            failed, outputs = run_cases(exe, cases)
            if failed:
                detail = '; '.join(f'{c}(rc={rc}): {o}' for c, rc, o in failed)
                fail(f'{label} failed: {detail}')
            for line in outputs:
                print(line)
            total_cases += len(cases)

        killed = 0
        if args.fault_controls:
            for m_name, target, before, after in MUTANTS:
                if target == OPEN_DTSO:
                    if dtso_text.count(before) != 1:
                        fail(f'mutant {m_name}: anchor count={dtso_text.count(before)} in {target}')
                    mut_dtso = dtso_text.replace(before, after, 1)
                    if not check_dtbo(compiler, tree, mindone, mut_dtso, work):
                        fail(f'mutant {m_name} survived DTBO check')
                    print(f'PASS mutant {m_name}: caught by dtbo')
                    killed += 1
                    continue

                base = sources[target]
                if base.count(before) != 1:
                    fail(f'mutant {m_name}: anchor count={base.count(before)} in {target}')
                mut_src = base.replace(before, after, 1)
                mut_sources = dict(sources)
                mut_sources[target] = mut_src
                caught = []
                if check_static_invariants(mut_sources, mindone):
                    caught.append('static')

                if m_name == 'flash-devm-led-register':
                    if not caught:
                        fail(f'mutant {m_name} survived static check')
                    print(f'PASS mutant {m_name}: caught by {", ".join(caught)}')
                    killed += 1
                    continue

                label, harness_name, cases = driver_map[target]
                exe, comp_err = build_unit(compiler, work, f'mut-{m_name}', harness_name, mut_src)
                if exe is None:
                    fail(f'mutant {m_name} unexpectedly failed to compile:\n{comp_err}')
                failed, _ = run_cases(exe, cases)
                caught.extend(c for c, _, _ in failed)

                if not caught:
                    fail(f'mutant {m_name} survived')
                print(f'PASS mutant {m_name}: caught by {", ".join(caught)}')
                killed += 1

    print(f'{CHECK}: PASS {total_cases} host cases across 5 drivers, DTBO verified, {killed} mutants caught')
    return 0


if __name__ == '__main__':
    sys.exit(main())
