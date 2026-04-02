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
- Add silkscreen labels on connectors, especially power pin polarity
- Verify passive footprints match parts on hand (1206 vs 0805)

### Firmware
- ESP-IDF v6.0 at ~/.espressif/v6.0/esp-idf
- macOS serial port typically /dev/cu.usbmodem1101
- WiFi: use reduced TX power (8.5 dBm / value 34) for bad-xtal ESP32-C3 SuperMini variants
- Build: `idf.py build` (wrapper at ~/bin/idf.py handles environment)
- Flash: `idf.py -p /dev/cu.usbmodem1101 flash monitor`
- ESP-IDF v6 migration notes: esp-mqtt and cJSON are now managed components (use `idf.py add-dependency`), MbedTLS v4 uses PSA Crypto API, default C lib is Picolibc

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

## Architecture

### Constraints
- **10 C3 SuperMini boards** on hand, designed into current v0.2 PCBs (sensor + fan controller)
- **20+ nodes planned** across the AQM network
- **Consumer ISP WiFi router** — likely 20-30 STA client limit, no enterprise AP
- **Some C3 modules have known-bad crystals** (too close to chip antenna), causing WiFi auth churn even at reduced TX power (8.5 dBm)
- **10 C6 SuperMini boards** on hand, but different footprint — requires board redesign for a future rev
- **LilyGO T-Display S3** available and proven (running WiFi + MQTT + SEN55 + LVGL display in ../aqm_sen55_tdisplays3)

### Options Evaluated

**1. Direct WiFi → MQTT (current smoke test firmware)**
Each node connects to WiFi independently, publishes MQTT directly to Mosquitto. Working today. No single point of failure. Does not scale to 20+ nodes on a consumer router. Bad-crystal C3s show auth churn.

**2. ESP-NOW → T-Display S3 gateway → MQTT**
Nodes send ESP-NOW frames to S3, which bridges to WiFi/MQTT. Nodes don't use WiFi — no router slots, no crystal issues for association. Gateway is a single point of failure. ESP-NOW is peer-to-peer with no multi-hop — every node must be in direct radio range of the gateway.

**3. ESP-WIFI-MESH**
Nodes form a self-organizing WiFi mesh tree (built into ESP-IDF, supports C3). Only the root node connects to the router. Multi-hop routing — nodes only need to reach a neighbor. Self-healing. Tested at 100 nodes. Still uses WiFi PHY (bad crystals affect the radio, but short-range mesh hops are more forgiving than long-range AP association).

**4. ESP-WIFI-MESH with T-Display S3 as root (chosen)**
The S3 is the mesh root and MQTT bridge. C3 nodes form the mesh. Solves router scalability (1 client slot), provides multi-hop for range, self-heals around failed nodes. The S3 already has WiFi + MQTT + display infrastructure. C3 nodes run mesh + sensor/actuator code, no MQTT client needed. Needs validation that S3 and C3 can interoperate in the same mesh.

### Decision
**Option 4: ESP-WIFI-MESH with T-Display S3 as root.** Prove out with 2-3 C3 nodes + S3 before committing all 10 boards.

### Future
C6 SuperMini with Zigbee/Matter/Thread for a future board rev. Eliminates WiFi entirely from endpoints. Requires board redesign (different footprint).

## Domain Model

Two bounded contexts: the sensing/actuation domain (air quality monitoring) and the HA integration domain (home automation). The same physical hardware may be modeled differently in each context.

### Sensing/Actuation Context

**Device** — base entity. Has identity (MAC-derived `id()` and `mac_hex()` as `string_view`). Virtual destructor for cleanup through base pointer. No LED — LED is a separate Device.

**StatusLed : Device** — an RGB light. `set_color(uint8_t r, g, b)`, `off()`. Encapsulates NeoPixel/WS2812 hardware. HA sees it as a light entity. Has no semantic methods (no `booting()`, `air_quality()`, etc.) — color-to-meaning mapping is application policy, not LED behavior.

**Sensor : Device** — abstract. `start()` / `stop()` pure virtuals. Does not define measurement type — each concrete sensor defines its own.

**Pms5003 : Sensor** — constructed with `std::function<void(const PmsMeasurement&)>` callback. Encapsulates UART setup, GPIO control (SET/RESET), frame parsing, polling task. `PmsMeasurement` is a value object (9 × `uint16_t`: 3 PM, 6 particle counts).

**Sen55 : Sensor** — already exists with approximately this shape. Constructed with I2C bus and callback. Pimpl for complex internal state (I2C handle, CRC, command protocol). `Sen55::Measurement` is a value object (8 × `float`).

**Pwm12V : Device** — a 12V PWM output (not "fan" — the board is a generic PWM controller). `set_duty(int pct)`, `duty()`, `on()`, `off()`, `is_on()`. Encapsulates LEDC timer/channel setup. Fan semantics (HA fan entity, percentage) are the Gateway's HA presentation layer.

**Measurement** — value object per sensor type. Immutable snapshot. Transport-independent — doesn't know about MQTT, JSON, or mesh.

### HA Context

**Gateway** — a service in the sensing context, a Device in the HA context (appears in Settings > Devices with its own identity, availability, diagnostic entities). Bridges mesh ↔ MQTT. Timestamps incoming measurements. Publishes HA discovery for itself and all remote Devices. Maintains a node registry. Owns WiFi, NTP, MQTT as infrastructure.

On the T-Display S3, the gateway also hosts a local Sen55 sensor and display — those are composition (the gateway *has* a sensor), not inheritance.

### Infrastructure (no domain identity)

- **Mesh transport** — how Devices communicate with the Gateway
- **MQTT client** — how the Gateway communicates with HA
- **WiFi** — Gateway's network connectivity
- **NTP** — Gateway's time source. Mesh nodes don't run NTP; the gateway timestamps measurements on arrival. Mesh latency (ms) is negligible relative to measurement intervals (~1s)
- **HA Discovery** — serialization protocol for registering entities with HA. Lives on the Gateway

### Design Principles

- DeviceId is a property of Device, not a standalone entity or value object
- Commands (PWM on/off/duty) are operations on Pwm12V, not domain objects
- Hardware peripherals (UART, I2C, LEDC, RMT) are encapsulated inside their parent entity
- StatusLed is a Device, not a component of Device. Devices on the same board are independent; coordination (e.g., "PM2.5 > 35 → LED red") is application policy or HA automation
- Gateway timestamps measurements; mesh nodes don't need NTP
- Shared code goes in an ESP-IDF component (`aqm_common`), not copy-pasted across projects
- Credential header name should be standardized across projects (currently `secrets.h`, `wifi_credentials.h`, `credentials.h`)

### Implementation Notes

- **No exceptions, no RTTI** (disabled in ESP-IDF sdkconfig). Error handling: `esp_err_t` / `ESP_ERROR_CHECK`
- **Virtual dispatch cost:** one vtable per class in flash (~20-40 bytes total), one vptr per instance (4 bytes). Negligible for 4-5 classes
- **`std::function` for sensor callbacks:** ~32 bytes per instance, small captures fit in SBO (no heap allocation). 1-2 per firmware
- **`string_view`** for read-only string references. No `std::string` for topic building — `snprintf` into `char[]` is appropriate for fixed-format strings under 64 bytes
- **No pimpl where not needed.** Sen55 uses pimpl (complex internal state). Pwm12V and StatusLed have a handful of scalar members — direct members are fine
- **FreeRTOS tasks** for sensor polling, owned internally by the concrete sensor class
- **Flash budget:** OO refactor doesn't materially change binary size. ESP-WIFI-MESH is the concern — mesh runs STA + softAP (adds to WiFi stack, doesn't replace it). Current 1MB app partition will likely need to grow. C3 SuperMini has 4MB flash — repartition to 2MB+

## Smoke Test Firmware (current)

Direct WiFi → MQTT firmware in `firmware/`. Validates hardware: onboard LED, SK6812, WiFi, NTP, MQTT, HA Discovery (fan entity with percentage speed control), fan PWM. Tagged v0.1.0 and v0.2.0. Not yet validated on fan controller hardware (was tested on sensor board by mistake).

## Related Projects
- aqm_sensor at ../aqm_sensor — sensor board (PMS5003, QWIIC, LED)
- aqm_sen55_tdisplays3 at ../aqm_sen55_tdisplays3 — T-Display S3 gateway + display + SEN55 sensor
- cyd-aqm at ../cyd-aqm — CYD gateway (original plan, blocked on flashing)
