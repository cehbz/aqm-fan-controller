# PWM12V Fan Controller TODO

## Next: Validate smoke test firmware on hardware

- [ ] Flash smoke test firmware to fan controller board (currently only tested on sensor board)
- [ ] Verify: onboard LED blink, SK6812, WiFi, MQTT, HA fan entity, PWM control from HA

## ESP-WIFI-MESH integration

- [ ] Validate ESP-WIFI-MESH interop between T-Display S3 (root) and C3 SuperMini (node) — proof of concept with 2-3 nodes
- [ ] Extract `fan.hpp/cpp` from `main.cpp` — LEDC PWM with percent API + state tracking
- [ ] Extract `status_led.hpp/cpp` — SK6812 semantic status functions
- [ ] Replace WiFi + MQTT transport with mesh node firmware — fan receives commands from root, sends state updates
- [ ] Move HA discovery + MQTT publishing to gateway (T-Display S3)
- [ ] Verify: fan entity in HA, on/off + percentage, bidirectional control via mesh
