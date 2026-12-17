# Tech debt tracker

- h743 firmware: the closer (PULSE up to 5000 ms, CLICKRUN with no duty cap) is not under the 500 ms actuator guard; the hall/push-pull limit (hold <= 20 ms, duty <= 10 %) is only an operator rule in hardware/README.md 4.4.7. Follow-up: add a closer on-time/duty cap in firmware.
- hardware v0.9 scope port: selecting closer A or MOTION on J17 adds R74 (1 MOhm) + a few pF to the sense node, which can shift the threshold crossing on weak pull-ups; README "timing-neutral" claim (around line 218) is optimistic. Compare jumper on/off at bring-up and leave J17 open during real measurements.
- hardware v0.9 silk: 15 KiCad silk warnings (14 connector outlines past the edge, D4 ref on its outline); J8 caption sits close to J7. Cosmetic, shipped as-is.
- hardware v0.9 F3 (1.5 A 1812 solenoid polyfuse): margin is thin only at the actuator guard limit duty (solenoid 500 ms on / 1 ms off continuously): sim RMS 1.18 A vs 1.23 A hold at 40 °C. Normal duty is far below; if bring-up runs long guard-limit loops in a warm enclosure, measure F3 temperature or lower the firmware duty limit.
- hardware v0.9 solenoid model: TSN0101B inductance and pull-in current are assumed (5–50 mH, 0.6–0.9 A) in hardware/sim/run.py, not measured. Measure L (current rise L/R on the SOL current waveform) and pull-in time/current at bring-up and update the sim.
- hardware/sim closer: the 5 us variable-error budget holds only up to about 100 nF DUT node capacitance (110 nF at 5 V slow corner gives +5.21 us); README should state 100 nF as the qualified limit and bring-up should check real mice.
- hardware/sim scope deck still uses R74 = 1 MOhm; board is now 10 MOhm. Update the standalone scope deck. Check leakage/noise pickup on the 330k sense divider and 10M scope input at bring-up.
