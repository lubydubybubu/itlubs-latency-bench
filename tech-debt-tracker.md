# Tech debt tracker

- h743 firmware: the closer (PULSE up to 5000 ms, CLICKRUN with no duty cap) is not under the 500 ms actuator guard; the hall/push-pull limit (hold <= 20 ms, duty <= 10 %) is only an operator rule in hardware/README.md 4.4.7. Follow-up: add a closer on-time/duty cap in firmware.
- hardware v0.9 scope port: selecting closer A or MOTION on J17 adds R74 (1 MOhm) + a few pF to the sense node, which can shift the threshold crossing on weak pull-ups; README "timing-neutral" claim (around line 218) is optimistic. Compare jumper on/off at bring-up and leave J17 open during real measurements.
- hardware v0.9 silk: 15 KiCad silk warnings (14 connector outlines past the edge, D4 ref on its outline); J8 caption sits close to J7. Cosmetic, shipped as-is.
