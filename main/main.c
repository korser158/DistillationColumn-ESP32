#include <stdio.h>

#include "freertos/FreeRTOS.h"
#include "freertos/task.h"

#include "esp_log.h"
#include "esp_err.h"

#include "time_utils.h"
#include "webserver.h"
#include "settings.h"
#include "sensors.h"
#include "heater2.h"
#include "voltage.h"
#include "motor_controller.h"
#include "water_controller.h"
#include "script_engine.h"

#include "led_blink.h"

#include "cJSON.h"

const char *TAG = "DataServer";
bool water = false;

float config_cache[CONFIG_MAX_PARAMS];

void webserver_task(void *pvParameters) {
    start_webserver();
    ESP_LOGI(TAG, "Server ready! Connect to SSID: %s", WIFI_SSID);
    while(1) {
        vTaskDelay(pdMS_TO_TICKS(1000));
    }
}

void app_main() {
    ESP_LOGI(TAG, "Starting Distillery Control System");
    settings_init();
    sensors_init();
    sensors_start_polling();
    sensors_start_flow_power_monitoring();
    wifi_init_softap();
    time_init();
    motor_controller_init();
    water_controller_init();
    script_engine_init();
    heater_init();
    voltage_init();
    led_blink_init();

    water_controller_start();
    script_engine_start();

    xTaskCreate(
        webserver_task,
        "webserver_task",
        4096,
        NULL,
        5,
        NULL
    );
}