#pragma once

/// Publish MQTT Discovery config for the fan entity.
/// Call on every MQTT connect (including reconnects).
void ha_discovery_publish_fan(const char *device_id);
