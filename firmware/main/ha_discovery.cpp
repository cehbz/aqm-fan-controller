#include "ha_discovery.hpp"
#include "mqtt.hpp"

#include <cstdio>
#include "cJSON.h"
#include "esp_log.h"

namespace {

const char *TAG = "ha_disc";

cJSON *make_device_block(const char *device_id)
{
    cJSON *dev = cJSON_CreateObject();
    cJSON *ids = cJSON_CreateArray();
    cJSON_AddItemToArray(ids, cJSON_CreateString(device_id));
    cJSON_AddItemToObject(dev, "identifiers", ids);

    char name[32];
    std::snprintf(name, sizeof(name), "AQM Fan %s", device_id);
    cJSON_AddStringToObject(dev, "name", name);
    cJSON_AddStringToObject(dev, "model", "AQM Fan Controller");
    cJSON_AddStringToObject(dev, "manufacturer", "haynes");
    cJSON_AddStringToObject(dev, "sw_version", "0.2.0");

    return dev;
}

} // namespace

void ha_discovery_publish_fan(const char *device_id)
{
    char topic[128];
    std::snprintf(topic, sizeof(topic),
                  "homeassistant/fan/%s/fan/config", device_id);

    cJSON *root = cJSON_CreateObject();

    cJSON_AddStringToObject(root, "name", "Fan");

    char unique_id[64];
    std::snprintf(unique_id, sizeof(unique_id), "fan_%s", device_id);
    cJSON_AddStringToObject(root, "unique_id", unique_id);
    cJSON_AddStringToObject(root, "object_id", unique_id);

    char buf[64];

    std::snprintf(buf, sizeof(buf), "aqm/%s/fan/set", device_id);
    cJSON_AddStringToObject(root, "command_topic", buf);

    std::snprintf(buf, sizeof(buf), "aqm/%s/fan/state", device_id);
    cJSON_AddStringToObject(root, "state_topic", buf);

    std::snprintf(buf, sizeof(buf), "aqm/%s/fan/speed/set", device_id);
    cJSON_AddStringToObject(root, "percentage_command_topic", buf);

    std::snprintf(buf, sizeof(buf), "aqm/%s/fan/speed", device_id);
    cJSON_AddStringToObject(root, "percentage_state_topic", buf);

    cJSON_AddNumberToObject(root, "speed_range_min", 1);
    cJSON_AddNumberToObject(root, "speed_range_max", 100);

    std::snprintf(buf, sizeof(buf), "aqm/%s/availability", device_id);
    cJSON_AddStringToObject(root, "availability_topic", buf);

    cJSON_AddItemToObject(root, "device", make_device_block(device_id));

    char *json = cJSON_PrintUnformatted(root);
    mqtt_publish(topic, json, 1, true);
    ESP_LOGI(TAG, "Published: %s", topic);

    cJSON_free(json);
    cJSON_Delete(root);
}
