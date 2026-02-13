// AQM Fan Controller — diagnostic firmware
// Blinks onboard LED, drives SK6812, connects WiFi, sweeps fan PWM.

#include <cstdio>
#include <cstring>
#include <cstdint>

#include "freertos/FreeRTOS.h"
#include "freertos/task.h"
#include "freertos/event_groups.h"
#include "driver/gpio.h"
#include "driver/ledc.h"
#include "esp_wifi.h"
#include "esp_event.h"
#include "esp_log.h"
#include "esp_netif.h"
#include "nvs_flash.h"
#include "led_strip.h"

#include "wifi_credentials.h"

static constexpr const char *TAG = "aqm_fan";

// --- Pin assignments (from schematic) ---
static constexpr gpio_num_t PIN_ONBOARD_LED = GPIO_NUM_8;
static constexpr gpio_num_t PIN_SK6812      = GPIO_NUM_20;
static constexpr gpio_num_t PIN_FAN_PWM     = GPIO_NUM_0;

// --- PWM config ---
static constexpr uint32_t PWM_FREQ_HZ   = 25000;
static constexpr auto     PWM_RESOLUTION = LEDC_TIMER_10_BIT;
static constexpr int      PWM_MAX_DUTY   = (1 << 10) - 1;  // 1023

// --- Globals ---
static led_strip_handle_t s_strip = nullptr;
static EventGroupHandle_t s_wifi_events = nullptr;
static constexpr int WIFI_CONNECTED_BIT = BIT0;
static constexpr int WIFI_FAIL_BIT      = BIT1;

// ============================================================
// Onboard LED (GPIO8) — early sign of life
// ============================================================

static void blink_onboard_led(int count, int on_ms = 100, int off_ms = 100) {
    gpio_config_t cfg = {};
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

static void init_sk6812() {
    led_strip_config_t cfg = {};
    cfg.strip_gpio_num          = PIN_SK6812;
    cfg.max_leds                = 1;
    cfg.led_model               = LED_MODEL_WS2812;  // SK6812 RGB uses same protocol
    cfg.color_component_format  = LED_STRIP_COLOR_COMPONENT_FMT_GRB;
    cfg.flags.invert_out        = false;

    led_strip_rmt_config_t rmt = {};
    rmt.clk_src        = RMT_CLK_SRC_DEFAULT;
    rmt.resolution_hz  = 0;  // default
    rmt.flags.with_dma = false;

    ESP_ERROR_CHECK(led_strip_new_rmt_device(&cfg, &rmt, &s_strip));
    led_strip_clear(s_strip);
    led_strip_refresh(s_strip);
}

static void set_led(uint8_t r, uint8_t g, uint8_t b) {
    led_strip_set_pixel(s_strip, 0, r, g, b);
    led_strip_refresh(s_strip);
}

static void flash_led(uint8_t r, uint8_t g, uint8_t b,
                       int count = 3, int on_ms = 200, int off_ms = 200) {
    for (int i = 0; i < count; ++i) {
        set_led(r, g, b);
        vTaskDelay(pdMS_TO_TICKS(on_ms));
        set_led(0, 0, 0);
        vTaskDelay(pdMS_TO_TICKS(off_ms));
    }
}

// ============================================================
// WiFi
// ============================================================

static void wifi_event_handler(void *arg, esp_event_base_t base,
                                int32_t id, void *data) {
    if (base == WIFI_EVENT && id == WIFI_EVENT_STA_START) {
        esp_wifi_connect();
    } else if (base == WIFI_EVENT && id == WIFI_EVENT_STA_DISCONNECTED) {
        ESP_LOGW(TAG, "WiFi disconnected");
        xEventGroupSetBits(s_wifi_events, WIFI_FAIL_BIT);
    } else if (base == IP_EVENT && id == IP_EVENT_STA_GOT_IP) {
        auto *event = static_cast<ip_event_got_ip_t *>(data);
        ESP_LOGI(TAG, "Connected — IP: " IPSTR, IP2STR(&event->ip_info.ip));
        xEventGroupSetBits(s_wifi_events, WIFI_CONNECTED_BIT);
    }
}

static bool wifi_connect() {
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

    wifi_config_t wifi_cfg = {};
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

static void init_fan_pwm() {
    ledc_timer_config_t timer_cfg = {};
    timer_cfg.speed_mode      = LEDC_LOW_SPEED_MODE;
    timer_cfg.duty_resolution = PWM_RESOLUTION;
    timer_cfg.timer_num       = LEDC_TIMER_0;
    timer_cfg.freq_hz         = PWM_FREQ_HZ;
    timer_cfg.clk_cfg         = LEDC_AUTO_CLK;
    ESP_ERROR_CHECK(ledc_timer_config(&timer_cfg));

    ledc_channel_config_t ch_cfg = {};
    ch_cfg.gpio_num   = PIN_FAN_PWM;
    ch_cfg.speed_mode = LEDC_LOW_SPEED_MODE;
    ch_cfg.channel    = LEDC_CHANNEL_0;
    ch_cfg.timer_sel  = LEDC_TIMER_0;
    ch_cfg.duty       = 0;
    ch_cfg.hpoint     = 0;
    ESP_ERROR_CHECK(ledc_channel_config(&ch_cfg));
}

static void set_fan_duty(int duty) {
    ledc_set_duty(LEDC_LOW_SPEED_MODE, LEDC_CHANNEL_0, duty);
    ledc_update_duty(LEDC_LOW_SPEED_MODE, LEDC_CHANNEL_0);
}

// ============================================================
// Main
// ============================================================

extern "C" void app_main() {
    ESP_ERROR_CHECK(nvs_flash_init());

    // 1. Sign of life — blink onboard LED 5 times
    ESP_LOGI(TAG, "Booting — blinking onboard LED");
    blink_onboard_led(5);

    // 2. Init SK6812 — dim blue = alive
    init_sk6812();
    set_led(0, 0, 40);
    ESP_LOGI(TAG, "SK6812 initialized");

    // 3. WiFi — amber while connecting
    set_led(40, 25, 0);
    bool connected = wifi_connect();
    if (connected) {
        ESP_LOGI(TAG, "WiFi OK");
        flash_led(0, 60, 0);   // green = success
    } else {
        ESP_LOGE(TAG, "WiFi FAILED");
        flash_led(60, 0, 0);   // red = failure
    }

    // 4. PWM sweep — LED brightness tracks duty cycle
    init_fan_pwm();
    ESP_LOGI(TAG, "Starting PWM sweep (25 kHz, 10-bit)");
    ESP_LOGI(TAG, "Measure DC voltage on J2 pin 1 vs GND");

    constexpr int STEP = 4;            // ~256 steps per ramp
    constexpr int STEP_DELAY_MS = 20;  // ~5 seconds per ramp

    while (true) {
        // Ramp up 0% → 100%
        for (int duty = 0; duty <= PWM_MAX_DUTY; duty += STEP) {
            set_fan_duty(duty);
            auto brightness = static_cast<uint8_t>(duty * 255 / PWM_MAX_DUTY);
            set_led(0, 0, brightness);
            vTaskDelay(pdMS_TO_TICKS(STEP_DELAY_MS));
        }
        set_fan_duty(PWM_MAX_DUTY);
        set_led(0, 0, 255);
        vTaskDelay(pdMS_TO_TICKS(1000));  // hold at max

        // Ramp down 100% → 0%
        for (int duty = PWM_MAX_DUTY; duty >= 0; duty -= STEP) {
            set_fan_duty(duty);
            auto brightness = static_cast<uint8_t>(duty * 255 / PWM_MAX_DUTY);
            set_led(0, 0, brightness);
            vTaskDelay(pdMS_TO_TICKS(STEP_DELAY_MS));
        }
        set_fan_duty(0);
        set_led(0, 0, 0);
        vTaskDelay(pdMS_TO_TICKS(2000));  // pause at zero

        ESP_LOGI(TAG, "Sweep cycle complete");
    }
}
