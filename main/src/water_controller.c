#include "water_controller.h"
#include "esp_log.h"
#include "esp_err.h"
#include "driver/gpio.h"
#include "sensors.h"
#include "motor_controller.h"
#include "settings.h"
#include <string.h>

static const char *TAG = "WaterController";

// Текущее состояние
static water_state_t water_state = {
    .status = WATER_STATUS_OFF,
    .manual_mode = false,
    .water_error = false,
    .valve_state = false,
    .current_water_flow = 0.0f,
    .current_column_temp = 0.0f,
    .current_water_temp = 0.0f,
    .error_message = ""
};

static TaskHandle_t water_task_handle = NULL;
static SemaphoreHandle_t water_mutex = NULL;

// Пин управления реле воды
#define WATER_RELAY_GPIO 19

// Вспомогательные функции
static void update_water_state(water_state_t *new_state) {
    if (xSemaphoreTake(water_mutex, portMAX_DELAY) == pdTRUE) {
        water_state = *new_state;
        xSemaphoreGive(water_mutex);
    }
}

static water_state_t get_water_state_copy(void) {
    water_state_t state_copy;
    if (xSemaphoreTake(water_mutex, portMAX_DELAY) == pdTRUE) {
        state_copy = water_state;
        xSemaphoreGive(water_mutex);
    }
    return state_copy;
}

// Управление реле воды
static void set_water_valve(bool open) {
    gpio_set_level(WATER_RELAY_GPIO, open ? 0 : 1);
    
    water_state_t current_state = get_water_state_copy();
    current_state.valve_state = open;
    update_water_state(&current_state);
}

// Задача управления водой
static void water_controller_task(void *pvParameters) {
    ESP_LOGI(TAG, "Water controller task started");
    
    int count = 0;
    
    while (1) {
        settings_data_t* settings = settings_get();
        rare_settings_t cfg = settings->rare;
        const sensor_data_t* sensor_data = sensors_get_data();
        water_state_t current_state = get_water_state_copy();
        
        if (current_state.manual_mode) {
            // РУЧНОЙ РЕЖИМ
            current_state.status = WATER_STATUS_MANUAL;
            set_water_valve(true);
            current_state.valve_state = true;

            if (sensor_data->water_flow < cfg.water_flow_threshold) {
                snprintf(current_state.error_message, sizeof(current_state.error_message),
                        "Вода: ВРУЧНУЮ (малый проток!)");
            } else {
                snprintf(current_state.error_message, sizeof(current_state.error_message),
                        "Вода: ВРУЧНУЮ");
            }
            current_state.water_error = false;
            
        } else {
            // АВТОМАТИЧЕСКИЙ РЕЖИМ
            if ((sensor_data->temp_column > cfg.column_temp_threshold) || (sensor_data->temp_column < -10)) {

                if (!current_state.valve_state) {
                    set_water_valve(true);
                    current_state.valve_state = true;
                    vTaskDelay(pdMS_TO_TICKS(4000));
                    sensor_data = sensors_get_data();
                }

                if (sensor_data->water_flow < cfg.water_flow_threshold) {
                    current_state.status = WATER_STATUS_ERROR;
                    current_state.water_error = true;
                    snprintf(current_state.error_message, sizeof(current_state.error_message),
                            "Вода: НЕТ!");
                } else {
                    current_state.status = WATER_STATUS_ON;
                    current_state.water_error = false;
                    snprintf(current_state.error_message, sizeof(current_state.error_message),
                            "Вода: ЕСТЬ");

                    if (count++ > cfg.count_threshold) {
                        if ((sensor_data->temp_water > cfg.temp_water_high) ||
                            (sensor_data->water_flow < cfg.water_flow_low)) {
                            motor_move(1, cfg.motor_step_up);
                        }
                        if (sensor_data->temp_water > 36) {
                            motor_move(1, cfg.motor_step_up*2);
                        }
                        if ((sensor_data->temp_water < cfg.temp_water_low) &&
                            (sensor_data->water_flow > cfg.water_flow_high)) {
                            motor_move(1, cfg.motor_step_down);
                        }
                        count = 0;
                    }
                }
            } else {

                current_state.status = WATER_STATUS_OFF;
                current_state.water_error = false;
                set_water_valve(false);
                current_state.valve_state = false;
                snprintf(current_state.error_message, sizeof(current_state.error_message), "Вода: ОТКЛ (ждем >%.1f°C)", cfg.column_temp_threshold);
            }
        }

        current_state.current_water_flow = sensor_data->water_flow;
        current_state.current_column_temp = sensor_data->temp_column;
        current_state.current_water_temp = sensor_data->temp_water;
        
        update_water_state(&current_state);

        vTaskDelay(pdMS_TO_TICKS(190));
    }
}

// Инициализация контроллера воды
void water_controller_init(void) {
    ESP_LOGI(TAG, "Initializing water controller");

    water_mutex = xSemaphoreCreateMutex();
    if (water_mutex == NULL) {
        ESP_LOGE(TAG, "Failed to create mutex");
        return;
    }

    gpio_config_t io_conf = {
        .pin_bit_mask = (1ULL << WATER_RELAY_GPIO),
        .mode = GPIO_MODE_OUTPUT,
        .pull_up_en = GPIO_PULLUP_DISABLE,
        .pull_down_en = GPIO_PULLDOWN_DISABLE,
        .intr_type = GPIO_INTR_DISABLE
    };
    gpio_config(&io_conf);

    set_water_valve(false);
    
    ESP_LOGI(TAG, "Water controller initialized");
}

// Запуск задачи управления водой
void water_controller_start(void) {
    if (water_task_handle != NULL) {
        ESP_LOGW(TAG, "Water controller task already running");
        return;
    }
    
    xTaskCreate(
        water_controller_task,
        "water_controller",
        4096,
        NULL,
        5,
        &water_task_handle
    );
    
    ESP_LOGI(TAG, "Water controller task created");
}

// Остановка задачи управления водой
void water_controller_stop(void) {
    if (water_task_handle != NULL) {
        vTaskDelete(water_task_handle);
        water_task_handle = NULL;
        ESP_LOGI(TAG, "Water controller task stopped");
    }
}

// Получение текущего состояния
water_state_t water_controller_get_state(void) {
    return get_water_state_copy();
}

// Установка ручного режима
esp_err_t water_controller_set_manual(bool manual) {
    water_state_t current_state = get_water_state_copy();
    current_state.manual_mode = manual;
    update_water_state(&current_state);
    
    ESP_LOGI(TAG, "Manual mode: %s", manual ? "ON" : "OFF");
    return ESP_OK;
}