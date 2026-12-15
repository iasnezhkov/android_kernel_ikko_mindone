# SPDX-License-Identifier: GPL-2.0
# SPDX-FileCopyrightText: 2026 The LineageOS Project
import argparse
from pathlib import Path
import re
import subprocess
import tempfile


CASES = ("timer", "dlpt", "boot", "car", "cycles", "aging", "zcv", "eoc", "tracking", "shutdown-timer", "zcv-errors", "zcv-current-error", "zcv-car-error", "eoc-error", "learning-zero", "eoc-convergence", "eoc-full-tracking", "charger-events", "cold-boot", "cold-boot-ocv", "cold-boot-relax", "boot-modes")

FUNCTIONS = ("set_fg_time", "get_d0_c_soc_cust", "get_uisoc_cust", "get_imix_r", "fg_adc_reset",
             "set_kernel_soc", "Set_fg_c_d0_by_ocv", "fgr_set_soc_by_vc_mode", "fgr_update_c_dod",
             "fgr_cold_boot_relaxed", "fgr_cold_boot_vbat", "fgr_cold_boot_rac", "fgr_cold_boot_ocv",
             "fgr_dod_init", "fgr_imix_error_calibration",
             "fgr_dlpt_sd_handler", "fgr_shutdown_int_handler", "fgr_cycle_capacity", "fgr_sw_cycle_accu",
             "fgr_update_uisoc_threshold", "fgr_update_uisoc_ht", "fgr_update_uisoc_lt",
             "fgr_update_fg_bat_int1_threshold", "fgr_bat_int1_handler", "fgr_bat_int2_h_handler",
             "fgr_bat_int2_l_handler", "fgr_bat_int2_handler", "fgr_time_handler",
             "fgr_learn_aging_factor", "fgr_zcv_recal_handler", "fgr_chr_full_int_handler",
             "fgr_charger_int_handler", "fgr_error_calibration2", "fgr_int_end_flow")

DISPATCHED = ("FG_INTR_CHR_FULL", "FG_INTR_CHARGER_IN", "FG_INTR_CHARGER_OUT",
              "FG_INTR_TIMER_UPDATE", "FG_INTR_NAG_C_DLTV", "FG_INTR_FG_TIME")

FORBIDDEN = ("filp_open", "kernel_read", "kernel_write", "call_usermodehelper", "fgd_pid",
             "wakeup_fg_daemon", "netlink", "vfs_read", "vfs_write")


def function(source, name):
    match = re.search(r"^(?:static )?(?:(?:signed )?int|void|bool|ssize_t|irqreturn_t) " + re.escape(name) + r"\(", source, re.M)
    if not match:
        raise ValueError(f"Missing function: {name}")
    opening = source.index("{", match.start())
    depth = 1
    end = opening + 1
    while depth:
        depth += (source[end] == "{") - (source[end] == "}")
        end += 1
    return source[match.start():end] + "\n"


def constants(header):
    found = dict(re.findall(r"^#define (FGR_[A-Z0-9_]+)\s+(\d+)\s*$", header, re.M))
    for name in ("FGR_AGING_MIN_BP", "FGR_EOC_UISOC_STEP", "FGR_EOC_TRACKING_STEP",
                 "FGR_COLD_BOOT_IR_MAX", "FGR_COLD_BOOT_VBAT_MIN", "FGR_COLD_BOOT_VBAT_MAX",
                 "FGR_COLD_BOOT_VBAT_MIN_01MV", "FGR_COLD_BOOT_VBAT_MAX_01MV",
                 "FGR_COLD_BOOT_IBAT_MAX", "FGR_COLD_BOOT_RAC_MAX", "FGR_COLD_BOOT_RAC_SCALE",
                 "FGR_COLD_BOOT_CELL_R", "FGR_COLD_BOOT_IR_DIV",
                 "FGR_COLD_BOOT_RELAX_SECONDS"):
        if name not in found:
            raise ValueError("Missing constant: " + name)
    return "".join(f"#define {name} {value}\n" for name, value in found.items())


def interrupts(header):
    match = re.search(r"^enum Fg_interrupt_flags \{.*?\n\};", header, re.M | re.S)
    if not match:
        raise ValueError("Missing enum Fg_interrupt_flags")
    return match.group(0) + "\n"


def nag_dispatch(source):
    body = function(source, "do_fg_algo")
    start = body.index("\tcase FG_INTR_NAG_C_DLTV:")
    branch = body[start:body.index("\n\t\tbreak;", start)]
    if "fgr_zcv_recal_handler" in branch:
        raise ValueError("FG_INTR_NAG_C_DLTV still recalibrates against sticky ZCV registers")
    if "fgr_bat_int1_handler" not in branch:
        raise ValueError("FG_INTR_NAG_C_DLTV no longer refreshes the coulomb reference")
    start = body.index("\tcase FG_INTR_FG_ZCV:")
    if "fgr_zcv_recal_handler" not in body[start:body.index("\n\t\tbreak;", start)]:
        raise ValueError("FG_INTR_FG_ZCV no longer drives fgr_zcv_recal_handler")


def charger_out_gate(source):
    body = function(source, "mtk_battery_external_power_changed")
    match = re.search(r"FG_INTR_CHARGER_OUT\)", body)
    if not match:
        raise ValueError("Missing FG_INTR_CHARGER_OUT wakeup")
    gate = [m.start() for m in re.finditer(r"if \(is_algo_active\(gm\)\)", body)]
    if len(gate) != 1:
        raise ValueError("Expected exactly one kernel-algorithm gate in the charger event path")
    plug_out = body.index("chr plug out")
    if not plug_out < gate[0] < match.start():
        raise ValueError("FG_INTR_CHARGER_OUT is not gated on the kernel algorithm")
    plug_in = body.index("FG_INTR_CHARGER_IN")
    if gate[0] > plug_in:
        raise ValueError("FG_INTR_CHARGER_IN must stay ungated")


def dispatch(source, names):
    body = function(source, "do_fg_algo")
    text = "static void dispatch(struct mtk_battery *gm, unsigned int intr_num)\n{\n\tswitch (intr_num) {\n"
    for name in names:
        marker = "\tcase " + name + ":"
        if body.count(marker) != 1:
            raise ValueError("Missing or ambiguous interrupt branch: " + name)
        start = body.index(marker)
        end = body.index("\n\t\tbreak;", start) + len("\n\t\tbreak;")
        text += body[start:end] + "\n"
    return text + "\tdefault:\n\t\tabort();\n\t}\n}\n"


def main():
    parser = argparse.ArgumentParser(description="Exercise exact kernel gauge functions with mocked clocks, PMIC values and profile conversion")
    parser.add_argument("kernel_tree", type=Path)
    parser.add_argument("--case", choices=CASES, action="append")
    args = parser.parse_args()
    base = args.kernel_tree / "mindone/modules/mt6358_battery"
    algorithm = (base / "mtk_battery_algo.c").read_text()
    battery = (base / "mtk_battery.c").read_text()
    header = (base / "mtk_battery.h").read_text()
    leaked = sorted({name for name in FORBIDDEN if name in algorithm})
    if leaked:
        raise ValueError("Kernel-mode algorithm depends on userspace or /data: " + ", ".join(leaked))
    probe = function(battery, "battery_init")
    if "b_recovery_mode == 0 && !kernel_algo" not in probe:
        raise ValueError("battery_init no longer activates the kernel algorithm for recovery or kernel_algo")
    nag_dispatch(algorithm)
    charger_out_gate(battery)
    minimum = re.search(r"^#define CAR_MIN_GAP\s+(\d+)\s*$", algorithm, re.M)
    if not minimum:
        raise ValueError("Missing CAR_MIN_GAP")
    fixtures = Path(__file__).resolve().parent / "gauge-algo"
    source = constants(header)
    source += "#define CAR_MIN_GAP " + minimum.group(1) + "\n"
    source += (fixtures / "stubs.h").read_text()
    source += interrupts(header)
    source += (fixtures / "flow.h").read_text()
    for name in FUNCTIONS:
        if name == "fgr_update_c_dod" and "static void fgr_update_c_dod_car(" in algorithm:
            source += function(algorithm, "fgr_update_c_dod_car")
        if name == "fgr_sw_cycle_accu" and "void fgr_sw_cycle_accu_car(" in algorithm:
            source += function(algorithm, "fgr_sw_cycle_accu_car")
        source += function(algorithm, name)
    source += function(battery, "power_misc_handler")
    source += function(battery, "is_recovery_mode")
    source += function(battery, "is_kernel_power_off_charging")
    source += dispatch(algorithm, DISPATCHED)
    source += (fixtures / "cases.c").read_text()
    with tempfile.TemporaryDirectory(prefix="gauge-algo-") as directory:
        path = Path(directory)
        (path / "check.c").write_text(source)
        subprocess.run(["cc", "-std=c11", "-Wall", "-Wextra", "-Werror", "-Wno-unused-parameter", "-Wno-unused-but-set-variable", "-Wno-deprecated-declarations", "-ftrivial-auto-var-init=pattern", "-fsanitize=undefined", str(path / "check.c"), "-o", str(path / "check")], check=True)
        for case in args.case or CASES:
            subprocess.run([str(path / "check"), case], check=True)


if __name__ == "__main__":
    main()
