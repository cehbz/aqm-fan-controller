// AQM Fan Controller — smoke test firmware
// Blinks onboard LED, drives SK6812, connects WiFi + NTP + MQTT,
// publishes HA discovery for fan control, accepts speed commands.

#include "device_id.hpp"
#include "mqtt.hpp"
#include "ha_discovery.hpp"
#include "wifi_credentials.h"

#include <cstdio>
#include <cstring>
#include <cstdlib>
#include <ctime>

#include "freertos/FreeRTOS.h"
#include "freertos/task.h"
#include "freertos/event_groups.h"
#include "driver/gpio.h"
#include "driver/ledc.h"
#include "esp_wifi.h"
#include "esp_event.h"
#include "esp_log.h"
#include "esp_netif.h"
#include "esp_netif_sntp.h"
#include "nvs_flash.h"
#include "led_strip.h"

namespace {

const char *TAG = "aqm_fan";

// --- Pin assignments (from schematic) ---
constexpr gpio_num_t PIN_ONBOARD_LED = GPIO_NUM_8;
constexpr gpio_num_t PIN_SK6812      = GPIO_NUM_20;
constexpr gpio_num_t PIN_FAN_PWM     = GPIO_NUM_0;

// --- PWM config ---
constexpr uint32_t PWM_FREQ_HZ   = 25000;
constexpr auto     PWM_RESOLUTION = LEDC_TIMER_10_BIT;
constexpr int      PWM_MAX_DUTY   = (1 << 10) - 1;  // 1023

// --- State ---
led_strip_handle_t s_strip{};
int  s_fan_pct{0};
bool s_fan_on{false};

// --- MQTT topics (filled after device_id_init) ---
char s_cmd_topic[64]{};
char s_speed_cmd_topic[64]{};
char s_state_topic[64]{};
char s_speed_state_topic[64]{};

// ============================================================
// Onboard LED (GPIO8) — early sign of life
// ============================================================

void blink_onboard_led(int count, int on_ms = 100, int off_ms = 100)
{
    gpio_config_t cfg{};
    cfg.pin_bit_mask = 1ULL << PIN_ONBOARD_LED;
    cfg.mode         = GPIO_MODE_OUTPUT;
    gpio_config(&cfg);

    for (int i = 0; i < count; ++i) {
        gpio_set_level(PIN_ONBOARD_LED, 0);  // active-low on SuperMini
        vTaskDelay(pdMS_TO_TICKS(on_ms));
        gpio_set_level(PIN_ONBOARD_LED, 1);
        vTaskDelay(pdMS_TO_TICKS(off_ms));
    }
}

// ============================================================
// SK6812 on GPIO20
// ============================================================

void init_sk6812()
{
    led_strip_config_t cfg{};
    cfg.strip_gpio_num          = PIN_SK6812;
    cfg.max_leds                = 1;
    cfg.led_model               = LED_MODEL_WS2812;
    cfg.color_component_format  = LED_STRIP_COLOR_COMPONENT_FMT_GRB;
    cfg.flags.invert_out        = false;

    led_strip_rmt_config_t rmt{};
    rmt.clk_src        = RMT_CLK_SRC_DEFAULT;
    rmt.resolution_hz  = 0;
    rmt.flags.with_dma = false;

    ESP_ERROR_CHECK(led_strip_new_rmt_device(&cfg, &rmt, &s_strip));
    led_strip_clear(s_strip);
    led_strip_refresh(s_strip);
}

void set_led(uint8_t r, uint8_t g, uint8_t b)
{
    led_strip_set_pixel(s_strip, 0, r, g, b);
    led_strip_refresh(s_strip);
}

// ============================================================
// WiFi
// ============================================================

EventGroupHandle_t s_wifi_events{};
constexpr int WIFI_CONNECTED_BIT = BIT0;
constexpr int WIFI_FAIL_BIT      = BIT1;

void wifi_event_handler(void * /*arg*/, esp_event_base_t base,
                        int32_t id, void *data)
{
    if (base == WIFI_EVENT && id == WIFI_EVENT_STA_START) {
        esp_wifi_connect();
    } else if (base == WIFI_EVENT && id == WIFI_EVENT_STA_DISCONNECTED) {
        ESP_LOGW(TAG, "WiFi disconnected — reconnecting");
        esp_wifi_connect();
        xEventGroupSetBits(s_wifi_events, WIFI_FAIL_BIT);
    } else if (base == IP_EVENT && id == IP_EVENT_STA_GOT_IP) {
        auto *event = static_cast<ip_event_got_ip_t *>(data);
        ESP_LOGI(TAG, "Connected — IP: " IPSTR, IP2STR(&event->ip_info.ip));
        xEventGroupSetBits(s_wifi_events, WIFI_CONNECTED_BIT);
    }
}

bool wifi_connect()
{
    s_wifi_events = xEventGroupCreate();

    ESP_ERROR_CHECK(esp_netif_init());
    ESP_ERROR_CHECK(esp_event_loop_create_default());
    esp_netif_create_default_wifi_sta();

    wifi_init_config_t init_cfg = WIFI_INIT_CONFIG_DEFAULT();
    ESP_ERROR_CHECK(esp_wifi_init(&init_cfg));

    ESP_ERROR_CHECK(esp_event_handler_instance_register(
        WIFI_EVENT, ESP_EVENT_ANY_ID, &wifi_event_handler, nullptr, nullptr));
    ESP_ERROR_CHECK(esp_event_handler_instance_register(
        IP_EVENT, IP_EVENT_STA_GOT_IP, &wifi_event_handler, nullptr, nullptr));

    wifi_config_t wifi_cfg{};
    std::strncpy(reinterpret_cast<char *>(wifi_cfg.sta.ssid),
                 WIFI_SSID, sizeof(wifi_cfg.sta.ssid));
    std::strncpy(reinterpret_cast<char *>(wifi_cfg.sta.password),
                 WIFI_PASS, sizeof(wifi_cfg.sta.password));
    wifi_cfg.sta.threshold.authmode = WIFI_AUTH_WPA2_PSK;

    ESP_ERROR_CHECK(esp_wifi_set_mode(WIFI_MODE_STA));
    ESP_ERROR_CHECK(esp_wifi_set_config(WIFI_IF_STA, &wifi_cfg));
    ESP_ERROR_CHECK(esp_wifi_start());

    // Reduce TX power for bad-crystal SuperMini variants
    esp_wifi_set_max_tx_power(34);  // 8.5 dBm

    ESP_LOGI(TAG, "Connecting to %s ...", WIFI_SSID);

    EventBits_t bits = xEventGroupWaitBits(
        s_wifi_events,
        WIFI_CONNECTED_BIT | WIFI_FAIL_BIT,
        pdTRUE, pdFALSE,
        pdMS_TO_TICKS(15000));

    return (bits & WIFI_CONNECTED_BIT) != 0;
}

// ============================================================
// Fan PWM on GPIO0 (low-side MOSFET via AO3400A)
// ============================================================

void init_fan_pwm()
{
    ledc_timer_config_t timer_cfg{};
    timer_cfg.speed_mode      = LEDC_LOW_SPEED_MODE;
    timer_cfg.duty_resolution = PWM_RESOLUTION;
    timer_cfg.timer_num       = LEDC_TIMER_0;
    timer_cfg.freq_hz         = PWM_FREQ_HZ;
    timer_cfg.clk_cfg         = LEDC_AUTO_CLK;
    ESP_ERROR_CHECK(ledc_timer_config(&timer_cfg));

    ledc_channel_config_t ch_cfg{};
    ch_cfg.gpio_num   = PIN_FAN_PWM;
    ch_cfg.speed_mode = LEDC_LOW_SPEED_MODE;
    ch_cfg.channel    = LEDC_CHANNEL_0;
    ch_cfg.timer_sel  = LEDC_TIMER_0;
    ch_cfg.duty       = 0;
    ch_cfg.hpoint     = 0;
    ESP_ERROR_CHECK(ledc_channel_config(&ch_cfg));
}

void set_fan_duty(int duty)
{
    ledc_set_duty(LEDC_LOW_SPEED_MODE, LEDC_CHANNEL_0, duty);
    ledc_update_duty(LEDC_LOW_SPEED_MODE, LEDC_CHANNEL_0);
}

void apply_fan_state()
{
    int duty = s_fan_on ? (s_fan_pct * PWM_MAX_DUTY / 100) : 0;
    set_fan_duty(duty);

    // LED reflects fan speed: blue intensity
    uint8_t brightness = s_fan_on ? static_cast<uint8_t>(s_fan_pct * 255 / 100) : 0;
    set_led(0, 0, brightness);

    // Publish state back
    mqtt_publish(s_state_topic, s_fan_on ? "ON" : "OFF", 0, true);
    char pct_str[8];
    std::snprintf(pct_str, sizeof(pct_str), "%d", s_fan_pct);
    mqtt_publish(s_speed_state_topic, pct_str, 0, true);

    ESP_LOGI(TAG, "Fan %s, speed %d%%", s_fan_on ? "ON" : "OFF", s_fan_pct);
}

// ============================================================
// MQTT callbacks
// ============================================================

void on_mqtt_connect()
{
    ha_discovery_publish_fan(device_id_get());
    mqtt_subscribe(s_cmd_topic);
    mqtt_subscribe(s_speed_cmd_topic);
    apply_fan_state();  // publish current state on reconnect
}

void on_mqtt_data(const char *topic, int topic_len,
                  const char *data, int data_len)
{
    // Null-terminate for easy comparison
    char t[64]{};
    int tlen = (topic_len < 63) ? topic_len : 63;
    std::memcpy(t, topic, tlen);

    char d[16]{};
    int dlen = (data_len < 15) ? data_len : 15;
    std::memcpy(d, data, dlen);

    if (std::strcmp(t, s_cmd_topic) == 0) {
        s_fan_on = (std::strcmp(d, "ON") == 0);
        if (s_fan_on && s_fan_pct == 0) {
            s_fan_pct = 100;  // default to full when turned on with no speed set
        }
        apply_fan_state();
    } else if (std::strcmp(t, s_speed_cmd_topic) == 0) {
        int pct = std::atoi(d);
        if (pct < 0) pct = 0;
        if (pct > 100) pct = 100;
        s_fan_pct = pct;
        s_fan_on = (pct > 0);
        apply_fan_state();
    }
}

} // namespace

extern "C" void app_main()
{
    ESP_ERROR_CHECK(nvs_flash_init());

    // 1. Sign of life — blink onboard LED
    ESP_LOGI(TAG, "Booting — blinking onboard LED");
    blink_onboard_led(5);

    // 2. Init SK6812 — dim blue = alive
    init_sk6812();
    set_led(0, 0, 40);
    ESP_LOGI(TAG, "SK6812 initialized");

    // 3. Device ID
    device_id_init();
    const char *id = device_id_get();
    ESP_LOGI(TAG, "Device ID: %s", id);

    // Build MQTT topic strings
    std::snprintf(s_cmd_topic, sizeof(s_cmd_topic),
                  "aqm/%s/fan/set", id);
    std::snprintf(s_speed_cmd_topic, sizeof(s_speed_cmd_topic),
                  "aqm/%s/fan/speed/set", id);
    std::snprintf(s_state_topic, sizeof(s_state_topic),
                  "aqm/%s/fan/state", id);
    std::snprintf(s_speed_state_topic, sizeof(s_speed_state_topic),
                  "aqm/%s/fan/speed", id);

    // 4. WiFi — amber while connecting
    set_led(40, 25, 0);
    bool connected = wifi_connect();
    if (connected) {
        ESP_LOGI(TAG, "WiFi OK");
        set_led(0, 60, 0);
    } else {
        ESP_LOGW(TAG, "WiFi not connected yet — will auto-reconnect");
        set_led(60, 0, 0);
    }

    // 5. NTP — init regardless of WiFi state; syncs once connected
    setenv("TZ", TIMEZONE, 1);
    tzset();
    esp_sntp_config_t sntp_cfg = ESP_NETIF_SNTP_DEFAULT_CONFIG("pool.ntp.org");
    esp_err_t sntp_err = esp_netif_sntp_init(&sntp_cfg);
    if (sntp_err == ESP_OK) {
        ESP_LOGI(TAG, "SNTP configured, TZ=%s", TIMEZONE);
    } else {
        ESP_LOGE(TAG, "SNTP init failed: %s", esp_err_to_name(sntp_err));
    }

    // 6. Fan PWM
    init_fan_pwm();
    ESP_LOGI(TAG, "Fan PWM initialized (25 kHz, 10-bit)");

    // 7. MQTT
    mqtt_init(id, on_mqtt_connect, on_mqtt_data);

    // Idle — dim green heartbeat, log NTP time periodically
    set_led(0, 10, 0);
    while (true) {
        vTaskDelay(pdMS_TO_TICKS(30000));
        auto now = std::time(nullptr);
        struct tm tm_buf{};
        localtime_r(&now, &tm_buf);
        ESP_LOGI(TAG, "Heartbeat %04d-%02d-%02d %02d:%02d:%02d | fan %s %d%% | mqtt %s",
                 tm_buf.tm_year + 1900, tm_buf.tm_mon + 1, tm_buf.tm_mday,
                 tm_buf.tm_hour, tm_buf.tm_min, tm_buf.tm_sec,
                 s_fan_on ? "ON" : "OFF", s_fan_pct,
                 mqtt_is_connected() ? "connected" : "disconnected");
    }
}
