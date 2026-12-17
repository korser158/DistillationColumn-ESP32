// led_blink.c
#include "led_blink.h"
#include "driver/gpio.h"
#include "freertos/FreeRTOS.h"
#include "freertos/task.h"
#include "esp_log.h"

#define LED_GPIO_PIN        2
#define BLINK_PERIOD_MS     500

static const char *TAG = "led_blink";

// Задача мигания
static void led_blink_task(void *pvParameter) {
    gpio_set_direction(LED_GPIO_PIN, GPIO_MODE_OUTPUT);
    bool level = 0;

    while (1) {
        gpio_set_level(LED_GPIO_PIN, level);
        level = !level;
        vTaskDelay(pdMS_TO_TICKS(BLINK_PERIOD_MS));
    }
}

void led_blink_init(void) {
    xTaskCreate(led_blink_task, "led_blink", 2048, NULL, 5, NULL);
    ESP_LOGI(TAG, "Blink task started on GPIO %d", LED_GPIO_PIN);
}