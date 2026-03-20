# AQM Fan Controller Board

KiCad project for a PWM fan controller, part of the AQM (air quality monitor) project.

## Prefer kct tool
When reasoning about the KiCad files, use the kct tool whenever possible for analysis rather than hand crafted bash command lines or ad-hoc python scripts.

## Review Checklist (from aqm_sensor board bring-up lessons)

### ESP32-C3 SuperMini Footprint
The aqm_sensor board had the ESP32-C3 SuperMini footprint **rotated 180 degrees**. The antenna cutout was next to pin 5 but should be next to pin 21. The module is socketed so it can be inserted flipped as a workaround, but the antenna won't align with the keepout zone. **This board's orientation has been verified correct.**

### Connector Pin Mapping
Any connectors with cables should be verified against the actual cable pin order. The PMS5003 cable on the sensor board turned out to mirror the pin order (pin 1↔8). Don't assume cables are straight-through — verify with continuity testing.

### SK6812 LED (if present)
- The SK6812 in 5050 PLCC4 package comes in RGB (3-channel) and RGBW (4-channel) variants
- The RGB variant uses WS2812-compatible 24-bit GRB protocol
- Works at 3.3V VDD despite 3.7V datasheet minimum
- Pin 1 (marked with triangle/chamfer) is VSS/GND, not VDD

### General PCB Notes from Sensor Board
- Add test points for power rails (5V, 3.3V, GND) — invaluable for bring-up
- Add silkscreen labels on connectors, especially power pin polarity
- Verify passive footprints match parts on hand (1206 vs 0805)
- If using I2C, add pull-up resistors (4.7k to 3.3V) — don't rely on internal pull-ups

### Firmware
- ESP-IDF v5.x at ~/esp/esp-idf
- macOS serial port typically /dev/cu.usbmodem1101
- WiFi: use reduced TX power (8.5 dBm / value 34) for bad-xtal ESP32-C3 SuperMini variants
- Build: `source ~/esp/esp-idf/export.sh && idf.py build`
- Flash: `idf.py -p /dev/cu.usbmodem1101 flash monitor`

### Fan
- 2-wire DC fans, low-side PWM switched via N-MOSFET (AO3400A)
- Not compatible with 4-pin PWM fans

### TPS562201 Buck Converter
- 0.1uF bootstrap cap between VBST and SW
- Output capacitance: 20-68uF effective (after DC bias derating). MLCC derating is worse in smaller packages — a 47uF 0805 can derate worse than a 22uF 1210 at the same voltage. Prefer larger packages or multiple caps for margin.
- EN tied to VIN or controlled with proper threshold
- Feedback divider: Vout = 0.765 × (1 + R_top/R_bottom)
- EasyEDA-imported symbol has "Unspecified" pin types — set VIN to PWR_IN to fix ERC. Other pins (SW, VBST, VFB, EN, GND) can remain unspecified (causes benign pin_to_pin warnings).

### KiCad ERC Notes
- GND net needs a `PWR_FLAG` symbol
- +5V net also needs `PWR_FLAG` since no component pin directly outputs +5V (the buck converter output comes through the inductor).

## Related Projects
- aqm_sensor at ../aqm_sensor — sensor board (PMS5003, QWIIC, LED)
- cyd-aqm at ../cyd-aqm
