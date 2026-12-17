# Tech debt tracker

- hardware v0.8 PCB: terminal/connector silk legends (`CONTACT SIG GND`, `PC IN SIG GND`, `SOL OUT +12V SW`, `SLOW DECAY`, `DUT`) are partly hidden under parts; shipped as-is because it is cosmetic (no electrical or assembly impact) and moving them is not worth a re-spin before the first boards (hardware/README.md 6.8 item 10).
- h743 firmware: closer channels (PULSE up to 5000 ms, CLICKRUN with no duty cap) are not under the 500 ms actuator guard; the hall/push-pull limit (hold <= 20 ms, duty <= 10 %) is only an operator rule in hardware/README.md 4.4.7. Follow-up: add a closer on-time/duty cap in firmware.
