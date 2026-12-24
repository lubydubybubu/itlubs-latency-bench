#!/usr/bin/env python3
"""+3V3 / +5V power budget and AMS1117-3.3 margin, v0.9 board vs v1.0 (built-in reference device).

All logic runs from the CONTROL USB-C VBUS: VBUS -> F1 polyfuse (1.5 A hold) -> +5V -> AMS1117-3.3
-> +3V3.  +5V also feeds the DUT port (TPS2051C, 0.5 A) and the scope buffer / gate driver.  v1.0
adds the CH32V305 reference device (MCU + its USBHS PHY + LED + REF_STIM pull-up) on +3V3; its own
USB-C VBUS (from the DUT port through the loop cable) only drives a 47k / 68k detect divider.

The loads are datasheet figures where the datasheet gives one and stated assumptions otherwise
(LOADS, the 'src' column).  For each case the script gives the +3V3 and +5V currents, the AMS1117
input-output headroom against its dropout, its dissipation and junction temperature, and the
polyfuse margin.  Pure stdlib, no ngspice (a linear regulator at DC needs no transient model).

    python3 power_budget.py           # print, write results/power_budget.md
    python3 power_budget.py --check   # also exit 1 if a limit fails (CI, sim job)
"""
import argparse
import os
import sys

HERE = os.path.dirname(os.path.abspath(__file__))
OUT = os.path.join(HERE, "results", "power_budget.md")

# (name, rail, typ mA, max mA, in v0.9, source / assumption)
LOADS = [
    ("STM32H743VIT6, 400 MHz, OTG_FS + OTG_HS (ULPI) on", "3V3", 120.0, 200.0, True,
     "README 2.5 budget (200 mA design maximum)"),
    ("USB3300 ULPI PHY, HS", "3V3", 40.0, 60.0, True, "README 2.5 (about 50 mA), +20 %"),
    ("TLV3501 x2 (SENSE1, MOTION)", "3V3", 6.4, 8.4, True, "TLV3501 datasheet 3.2 / 4.2 mA each"),
    ("LEDs D1 (power, red), D4 (status, white)", "3V3", 1.8, 2.2, True,
     "(3.3 - Vf) / 1k: red Vf 1.8-2.4 V, white 2.6-3.1 V (v1.1 basic LEDs)"),
    ("VTH / VTHM dividers, pull-ups", "3V3", 0.3, 0.5, True, "resistor values"),
    ("CH32V305RBT6, 144 MHz, all peripherals on", "3V3", 22.4, 30.0, False,
     "CH32V30x DS V3.9 table 4-6 (22.4 mA typ), max assumed"),
    ("CH32V305 USBHS PHY transmitting (HS)", "3V3", 25.0, 45.0, False,
     "not in the WCH datasheet: assumed, same order as the USB3300"),
    ("reference LED D22 (white) + REF_STIM 10k pull-up (low)", "3V3", 0.9, 1.1, False,
     "(3.3 - Vf) / 1k + 3.3 / 10k (v1.1 white LED, Vf 2.6-3.1 V)"),
    ("OPA365 scope buffer", "5V", 4.6, 5.0, True, "OPA365 datasheet 4.6 / 5 mA"),
    ("74AHCT1G125, TMUX1101, misc +5V", "5V", 0.1, 0.5, True, "datasheets (uA class)"),
]
DUT_VBUS_MA = 500.0          # TPS2051C limit, a real DUT at full allowed draw
AMS_IQ_MA = (5.0, 10.0)      # AMS1117 ground current typ / max
AMS_DROPOUT = (1.1, 1.3)     # V, AMS1117 dropout typ / max (datasheet, full load; less at 0.4 A)
AMS_RTH = 75.0               # degC/W, SOT-223 on a 4-layer board with the tab on a small pour (assumed)
AMS_TJMAX = 125.0
T_AMBIENT = 40.0
R_FUSE = (0.12, 0.20)        # ohm, F1 1206 1.5 A polyfuse typ / R1max (assumed, class typical)
F1_HOLD = 1.5                # A
VIN = {"nominal": 5.00, "USB 2.0 worst at the device (4.40 V)": 4.40, "USB max (5.25 V)": 5.25}

LIMITS = {
    "tj_max": 110.0,         # degC at 5.25 V in, every load at max, 40 degC ambient
    "fuse_frac": 0.75,       # +5V current / F1 hold
    "v3_frac": 0.5,          # +3V3 current / AMS1117 1 A rating
    "headroom_nominal": AMS_DROPOUT[1],   # V at 5.00 V in, every load at max: regulating
}


def rail(version, rail_, k):
    return sum(l[2 + k] for l in LOADS if l[1] == rail_ and (l[4] or version == "v1.0"))


def case(version, dut, vin, k):
    """k = 0 typ, 1 max.  Returns dict of currents (A), headroom (V), dissipation, Tj."""
    i3 = rail(version, "3V3", k) / 1000
    i5 = i3 + AMS_IQ_MA[k] / 1000 + rail(version, "5V", k) / 1000 + (DUT_VBUS_MA / 1000 if dut else 0.0)
    v5 = vin - i5 * R_FUSE[k]
    head = v5 - 3.3
    p = head * i3 + v5 * AMS_IQ_MA[k] / 1000
    return dict(i3=i3, i5=i5, v5=v5, head=head, p=p, tj=T_AMBIENT + p * AMS_RTH)


def main():
    ap = argparse.ArgumentParser()
    ap.add_argument("--check", action="store_true")
    a = ap.parse_args()
    lines = ["# +3V3 / +5V power budget (v0.9 vs v1.0)", "",
             "`python3 hardware/sim/power_budget.py` (CI `sim` job: `--check`). Loads and assumptions:", "",
             "| load | rail | typ mA | max mA | in v0.9 | source |", "|---|---|---|---|---|---|"]
    for n, r, t, m, old, src in LOADS:
        lines.append(f"| {n} | {r} | {t:g} | {m:g} | {'yes' if old else 'v1.0'} | {src} |")
    lines += ["", f"DUT VBUS {DUT_VBUS_MA:g} mA (TPS2051C limit). AMS1117 Iq {AMS_IQ_MA[0]:g}/{AMS_IQ_MA[1]:g} mA, "
              f"dropout {AMS_DROPOUT[0]}/{AMS_DROPOUT[1]} V, {AMS_RTH:g} degC/W (assumed), ambient {T_AMBIENT:g} degC. "
              f"F1 {R_FUSE[0]}/{R_FUSE[1]} ohm (assumed), hold {F1_HOLD} A.", "",
             "| board | DUT on J6 | VBUS in | loads | +3V3 mA | +5V mA | +5V at U1 | headroom V | AMS1117 W | Tj degC |",
             "|---|---|---|---|---|---|---|---|---|---|"]
    rows = {}
    for version in ("v0.9", "v1.0"):
        for dut in (False, True):
            for vname, vin in VIN.items():
                for k, kn in ((0, "typ"), (1, "max")):
                    c = case(version, dut, vin, k)
                    rows[(version, dut, vname, kn)] = c
                    lines.append(f"| {version} | {'500 mA' if dut else ('none' if version == 'v0.9' else 'none (reference device on the loop cable)')} | "
                                 f"{vin:.2f} V | {kn} | {c['i3'] * 1000:.0f} | {c['i5'] * 1000:.0f} | {c['v5']:.2f} | "
                                 f"{c['head']:.2f} | {c['p']:.2f} | {c['tj']:.0f} |")
    d3 = (rail("v1.0", "3V3", 0) - rail("v0.9", "3V3", 0), rail("v1.0", "3V3", 1) - rail("v0.9", "3V3", 1))
    lines += ["", f"v1.0 adds {d3[0]:.0f} mA typ / {d3[1]:.0f} mA max on +3V3.", ""]
    fails = []
    worst_t = rows[("v1.0", True, "USB max (5.25 V)", "max")]
    if worst_t["tj"] > LIMITS["tj_max"]:
        fails.append(f"AMS1117 Tj {worst_t['tj']:.0f} degC > {LIMITS['tj_max']:g}")
    worst_i = rows[("v1.0", True, "USB 2.0 worst at the device (4.40 V)", "max")]
    if worst_i["i5"] > LIMITS["fuse_frac"] * F1_HOLD:
        fails.append(f"+5V {worst_i['i5']:.2f} A > {LIMITS['fuse_frac']:.0%} of F1 hold")
    if worst_i["i3"] > LIMITS["v3_frac"]:
        fails.append(f"+3V3 {worst_i['i3']:.2f} A > {LIMITS['v3_frac']} A")
    nom = rows[("v1.0", True, "nominal", "max")]
    if nom["head"] < LIMITS["headroom_nominal"]:
        fails.append(f"headroom {nom['head']:.2f} V at 5.00 V in < max dropout {AMS_DROPOUT[1]} V")
    low = rows[("v1.0", True, "USB 2.0 worst at the device (4.40 V)", "max")]
    low9 = rows[("v0.9", True, "USB 2.0 worst at the device (4.40 V)", "max")]
    lines += ["## Checks", "",
              f"- AMS1117 Tj at 5.25 V in, all loads max, DUT 500 mA: {worst_t['tj']:.0f} degC (limit {LIMITS['tj_max']:g})",
              f"- +5V through F1 at 4.40 V in, all max, DUT 500 mA: {worst_i['i5']:.2f} A (limit {LIMITS['fuse_frac'] * F1_HOLD:.2f} A, "
              f"{LIMITS['fuse_frac']:.0%} of the 1.5 A hold)",
              f"- +3V3 at all max: {worst_i['i3']:.2f} A (limit {LIMITS['v3_frac']} A, half the AMS1117 1 A rating)",
              f"- headroom at 5.00 V in, all max, DUT 500 mA: {nom['head']:.2f} V (limit: max dropout {AMS_DROPOUT[1]} V)",
              "",
              "## Note: low VBUS", "",
              f"At the USB 2.0 worst-case device input (4.40 V) with a 500 mA DUT and every load at maximum the "
              f"regulator has {low['head']:.2f} V of headroom (v0.9: {low9['head']:.2f} V), under the 1.1-1.3 V dropout: "
              f"+3V3 then sags to about {low['v5'] - AMS_DROPOUT[1]:.2f}-{low['v5'] - AMS_DROPOUT[0]:.2f} V (USB PHYs need 3.0 V). "
              "That was already so in v0.9; "
              "the reference device adds about "
              f"{(low9['head'] - low['head']) * 1000:.0f} mV. Feed CONTROL from a port or hub that holds VBUS near 5 V "
              "(USB-C ports advertising 1.5 A or more, which the 5.1k Rd on J4 accepts); with the reference device on the "
              "loop cable there is no DUT load on J6 and the headroom is "
              f"{rows[('v1.0', False, 'USB 2.0 worst at the device (4.40 V)', 'max')]['head']:.2f} V.",
              "", "Result: " + ("FAIL: " + "; ".join(fails) if fails else "all checks pass")]
    text = "\n".join(lines) + "\n"
    os.makedirs(os.path.dirname(OUT), exist_ok=True)
    with open(OUT, "w") as f:
        f.write(text)
    print(text)
    return 1 if (a.check and fails) else 0


if __name__ == "__main__":
    sys.exit(main())
