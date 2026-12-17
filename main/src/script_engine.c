#include "script_engine.h"
#include "esp_log.h"
#include "esp_err.h"
#include "driver/gpio.h"
#include "freertos/FreeRTOS.h"
#include "freertos/task.h"
#include "freertos/timers.h"
#include "settings.h"
#include "sensors.h"
#include "heater2.h"
#include "motor_controller.h"
#include "water_controller.h"
#include <string.h>
#include "esp_timer.h"

static const char *TAG = "ScriptEngine";

// Глобальные переменные
static int current_program = 0;
static int current_stage = 0;
static float current_end_t = 0;
static int current_outputs = 0;
static char stage_description[128] = "Остановлено";
static bool delay_active = false;
static unsigned long delay_start_time = 0;
static unsigned long delay_duration = 0;
static bool stop_delay_flag = false;
static SemaphoreHandle_t script_mutex = NULL;

// Вспомогательные функции
static void update_settings(void) {
   cJSON *json = cJSON_CreateObject();
   cJSON_AddNumberToObject(json, "program_num", current_program);
   cJSON_AddNumberToObject(json, "program_stage", current_stage);
   cJSON_AddNumberToObject(json, "program_end_t", current_end_t);
   cJSON_AddNumberToObject(json, "program_outputs", current_outputs);

   settings_update_from_json(json);
   cJSON_Delete(json);
}

bool is_napolnenie_stable(void)
{
    static int64_t high_start_us = 0;
    int level = gpio_get_level(SENSOR_NAPOLNENIE_GPIO);
    int64_t now = esp_timer_get_time();
    if (level == 1) {
        if (high_start_us == 0) {
            high_start_us = now;
        } else {
            int64_t elapsed = now - high_start_us;
            if (elapsed >= 6000000) {
                high_start_us = 0;
                return false;
            }
            if (elapsed >= 3000000) {
                high_start_us = 0;
                return true;
            }
        }
    } else {
        high_start_us = 0;
    }
    return false;
}

void restore_from_settings (void) {
    const settings_data_t* settings = settings_get();
    
    current_program = settings->frequent.program_num;
    current_stage = settings->frequent.program_stage;
    current_end_t = settings->frequent.program_end_t;
    current_outputs = settings->frequent.program_outputs;
    
    if (current_program > 0) {
        strcpy(stage_description, "Восстановлено из памяти");
        ESP_LOGI(TAG, "Восстановлено: программа %d, этап %d", 
                current_program, current_stage);
    }
}

// Простая задержка с возможностью прерывания
void script_delay(unsigned long milliseconds) {
    delay_active = true;
    delay_start_time = xTaskGetTickCount() * portTICK_PERIOD_MS;
    delay_duration = milliseconds;
    stop_delay_flag = false;
    
    unsigned long remaining = milliseconds;
    
    while ((xTaskGetTickCount() * portTICK_PERIOD_MS - delay_start_time) < milliseconds) {
        if (stop_delay_flag) {
            ESP_LOGI(TAG, "Задержка прервана");
            break;
        }
        
        remaining = milliseconds - (xTaskGetTickCount() * portTICK_PERIOD_MS - delay_start_time);   
        vTaskDelay(pdMS_TO_TICKS(100));
    }
    
    delay_active = false;
    delay_duration = 0;
}

// Получить оставшееся время задержки (в секундах)
int script_get_delay_remaining(void) {
    if (!delay_active) return 0;
    
    unsigned long elapsed = xTaskGetTickCount() * portTICK_PERIOD_MS - delay_start_time;
    if (elapsed >= delay_duration) return 0;
    
    return (delay_duration - elapsed) / 1000;
}

// Установить описание этапа
void script_set_stage_description(const char* description) {
    if (xSemaphoreTake(script_mutex, portMAX_DELAY) == pdTRUE) {
        strncpy(stage_description, description, sizeof(stage_description)-1);
        stage_description[sizeof(stage_description)-1] = '\0';
        xSemaphoreGive(script_mutex);
    }
}

// Управление сценарием
void script_start(int program_num) {
    if (xSemaphoreTake(script_mutex, portMAX_DELAY) == pdTRUE) {
        current_program = program_num;
        current_stage = 0;
        current_end_t = 0;
        current_outputs = 0;
        strcpy(stage_description, "Старт программы");
        xSemaphoreGive(script_mutex);
    }
    
    update_settings();
    ESP_LOGI(TAG, "Старт программы %d", program_num);
}

void script_stop(void) {
    if (xSemaphoreTake(script_mutex, portMAX_DELAY) == pdTRUE) {
        current_program = 0;
        current_stage = 0;
        current_end_t = 0;
        current_outputs = 0;
        strcpy(stage_description, "Остановлено");
        xSemaphoreGive(script_mutex);
    }
    
    // Прерываем задержку если активна
    if (delay_active) {
        stop_delay_flag = true;
    }
    
    update_settings();
    ESP_LOGI(TAG, "Сценарий остановлен");
}

void script_next(void) {
    if (xSemaphoreTake(script_mutex, portMAX_DELAY) == pdTRUE) {
        current_stage++;
        xSemaphoreGive(script_mutex);
    }
    
    // Прерываем текущую задержку
    if (delay_active) {
        stop_delay_flag = true;
    }
    
    update_settings();
    ESP_LOGI(TAG, "Следующий этап: %d", current_stage);
}

void script_prev(void) {
    if (xSemaphoreTake(script_mutex, portMAX_DELAY) == pdTRUE) {
        if (current_stage > 0) {
            current_stage--;
        }
        xSemaphoreGive(script_mutex);
    }
    
    // Прерываем текущую задержку
    if (delay_active) {
        stop_delay_flag = true;
    }
    
    update_settings();
    ESP_LOGI(TAG, "Предыдущий этап: %d", current_stage);
}

void script_reset_delay(void) {
    if (delay_active) {
        stop_delay_flag = true;
        ESP_LOGI(TAG, "Задержка прервана командой");
    }
}

// Получить текущий статус
int script_get_current_program(void) {
    int program = current_program;
    return program;
}

int script_get_current_stage(void) {
    int stage = current_stage;
    return stage;
}

const char* script_get_stage_description(void) {
    const char* desc = stage_description;
    return desc;
}

// Основная задача сценария
static void script_task(void *pvParameters) {
    ESP_LOGI(TAG, "Задача сценария запущена");


    
    while (1) {
        if (current_program == 1) {
            sensor_data_t* sensor_data = sensors_get_data();
            water_state_t water_state = water_controller_get_state();
            if (sensor_data->temp_cube < -20.0f || sensor_data->temp_water < -20.0f || sensor_data->power_error || water_state.water_error) {
                if (error_grace_period(true)) {
                    script_set_stage_description("На паузе из за ошибки");
                    heater_set_auto_params(0, false);
                    gpio_set_level(RELE_SPIRT_GPIO, 1);
                    vTaskDelay(pdMS_TO_TICKS(100));
                    continue;
                }
            } else {
                error_grace_period(false);
            }

            if (sensor_data->temp_column < 70) {
                script_set_stage_description("Ждём нагрева до 70°C");
                heater_set_auto_params(3000, false);
                gpio_set_level(RELE_SPIRT_GPIO, 1);
                vTaskDelay(pdMS_TO_TICKS(100));
                continue;
            }

            settings_data_t* settings = settings_get();

            switch (current_stage) {
                case 0:
                    script_set_stage_description("0) Ждём температуры завершения");
                    heater_set_auto_params(settings->rare.p1, true);
                    gpio_set_level(RELE_SPIRT_GPIO, 1);

                    if (sensor_data->temp_column > settings->rare.end_first) {
                        script_set_stage_description("0) Завершаем");
                        heater_set_auto_params(0, false);
                        script_stop();
                    }
                    break;
                default:
                    script_stop();
                    break;
            }
        } 
        else if (current_program == 2) {
            sensor_data_t* sensor_data = sensors_get_data();
            water_state_t water_state = water_controller_get_state();

            if (sensor_data->temp_cube < -20.0f || sensor_data->temp_water < -20.0f || sensor_data->power_error || water_state.water_error) {
                if (error_grace_period(true)) {
                    script_set_stage_description("На паузе из за ошибки");
                    heater_set_auto_params(0, false);
                    vTaskDelay(pdMS_TO_TICKS(100));
                    continue;
                }
            } else {
                error_grace_period(false);
            }

            if (sensor_data->temp_column < 40) {
                script_set_stage_description("Ждём нагрева до 40°C");
                heater_set_auto_params(3000, false);
                vTaskDelay(pdMS_TO_TICKS(100));
                continue;
            }

            settings_data_t* settings = settings_get();

            switch (current_stage) {
                case 0:
                    script_set_stage_description("0) Ждём нагрева до 75°C");
                    gpio_set_level(RELE_SPIRT_GPIO, 1);
                    heater_set_auto_params(settings->rare.p2, true);

                    if (sensor_data->temp_column > 75) {
                        script_set_stage_description("0) Ждём 30 минут");
                        script_delay(30 * 60 * 1000);

                        current_end_t = sensor_data->temp_column + 0.52f;
                        update_settings();

                        gpio_set_level(RELE_SPIRT_GPIO, 0);

                        script_set_stage_description("0) Открываем кран");
                        motor_move(2, settings->rare.step2_1);
                        script_delay(5000);
                        motor_move(2, settings->rare.step2_2);

                        current_stage = 1;
                        update_settings();
                    }
                    break;
                    
                case 1:
                    gpio_set_level(RELE_SPIRT_GPIO, 0);
                    script_set_stage_description("1) Ждём наполнения");
                    heater_set_auto_params(settings->rare.p2, true);

                    if (is_napolnenie_stable()) {
                        script_set_stage_description("1) Переключаем на тело");
                        gpio_set_level(RELE_SPIRT_GPIO, 1);
                        current_end_t = sensor_data->temp_column + 0.52f;
                        update_settings();
                        motor_move(3, settings->rare.step2_3);
                        motor_move(2, settings->rare.step2_4);
                        current_stage = 2;
                        update_settings();
                    }
                    break;

                case 2:
                    gpio_set_level(RELE_SPIRT_GPIO, 0);
                    char desc[128];
                    snprintf(desc, sizeof(desc), "2) Ждём температуры окончания %.2f°C, отборов: %d", current_end_t, current_outputs);
                    script_set_stage_description(desc);
                    heater_set_auto_params(settings->rare.p2, true);
                    vTaskDelay(pdMS_TO_TICKS(100));
                    
                    if ((sensor_data->temp_column >= current_end_t) && (sensor_data->temp_cube < settings->rare.end_second_step)) {
                        gpio_set_level(RELE_SPIRT_GPIO, 1);
                        snprintf(desc, sizeof(desc), "2) Отбор номер %d", current_outputs);
                        script_set_stage_description(desc);
                        script_delay(5 * 60 * 1000);

                        gpio_set_level(RELE_SPIRT_GPIO, 0);

                        if (current_outputs < 7) {
                            motor_move(2, 50);
                            motor_move(2, -65);
                        }

                        current_outputs++;
                        update_settings();


                    }
                    if (sensor_data->temp_cube >= settings->rare.end_second_step) {
                        script_set_stage_description("2) Перелючаем на хвосты");
                        gpio_set_level(RELE_SPIRT_GPIO, 1);
                        motor_move(3, settings->rare.step2_5);
                        motor_move(2, settings->rare.step2_6);
                        gpio_set_level(RELE_SPIRT_GPIO, 0);
                        current_stage = 3;
                        update_settings();
                    }
                    break;

                case 3:
                    script_set_stage_description("3) Ждём температуры окончания");
                    gpio_set_level(RELE_SPIRT_GPIO, 0);
                    heater_set_auto_params(settings->rare.p2t, true);

                    if ( sensor_data->temp_column > settings->rare.end_second ) {
                        script_set_stage_description("3) Завершаем");
                        heater_set_auto_params(0, false);
                        script_stop();
                    }
                    break;
                    
                default:
                    script_stop();
                    break;
            }
        } 
        else if (current_program == 3) {
            sensor_data_t* sensor_data = sensors_get_data();
            water_state_t water_state = water_controller_get_state();

            if (sensor_data->temp_cube < -20.0f || sensor_data->temp_water < -20.0f || sensor_data->power_error || water_state.water_error) {
                if (error_grace_period(true)) {
                    script_set_stage_description("На паузе из за ошибки");
                    heater_set_auto_params(0, false);
                    vTaskDelay(pdMS_TO_TICKS(100));
                    continue;
                }
            } else {
                error_grace_period(false);
            }

            if (sensor_data->temp_column < 40) {
                script_set_stage_description("Ждём нагрева до 40°C");
                heater_set_auto_params(3000, false);
                gpio_set_level(RELE_SPIRT_GPIO, 1);
                vTaskDelay(pdMS_TO_TICKS(100));
                continue;
            }

            settings_data_t* settings = settings_get();

            switch (current_stage) {
                case 0:
                    script_set_stage_description("0) Ждём нагрева до 70°C");
                    gpio_set_level(RELE_SPIRT_GPIO, 1);
                    heater_set_auto_params(settings->rare.p3, true);

                    if (sensor_data->temp_column > 70) {
                        script_set_stage_description("0) Ждём 30 минут");
                        script_delay(30 * 60 * 1000);

                        current_end_t = sensor_data->temp_column + 0.52f;
                        update_settings();

                        gpio_set_level(RELE_SPIRT_GPIO, 0);

                        script_set_stage_description("0) Открываем кран");
                        motor_move(2, settings->rare.step2_1 + settings->rare.step2_2 + settings->rare.step2_4);

                        current_stage = 1;
                        update_settings();
                    }
                    break;
                    
                case 1:

                     gpio_set_level(RELE_SPIRT_GPIO, 0);
                    char desc[128];
                    snprintf(desc, sizeof(desc), "2) Ждём температуры окончания %.2f°C, отборов: %d", current_end_t, current_outputs);
                    script_set_stage_description(desc);
                    heater_set_auto_params(settings->rare.p2, true);
                    vTaskDelay(pdMS_TO_TICKS(100));
                    
                    if ((sensor_data->temp_column >= current_end_t) && (sensor_data->temp_cube < settings->rare.end_second_step)) {
                        gpio_set_level(RELE_SPIRT_GPIO, 1);
                        snprintf(desc, sizeof(desc), "2) Отбор номер %d", current_outputs);
                        script_set_stage_description(desc);
                        script_delay(5 * 60 * 1000);

                        gpio_set_level(RELE_SPIRT_GPIO, 0);

                        if (current_outputs < 7) {
                            motor_move(2, 50);
                            motor_move(2, -65);
                        }

                        current_outputs++;
                        update_settings();


                    }
                    if (sensor_data->temp_cube >= settings->rare.end_second_step) {
                        script_set_stage_description("1) Завершаем");
                        heater_set_auto_params(0, false);
                        script_stop();
                    }
                    break;
                    
                default:
                    script_stop();
                    break;
            }
        }
        else if (current_program == 4) {
            sensor_data_t* sensor_data = sensors_get_data();
            water_state_t water_state = water_controller_get_state();
            settings_data_t* settings = settings_get();

            switch (current_stage) {
                case 0:
                    script_set_stage_description("1) Ждём наполнения");

                    if (is_napolnenie_stable()) {
                        current_stage = 1;
                        update_settings();
                    }
                    break;

                case 1:
                    script_set_stage_description("2) Реле спирта 3 раза");

                    script_delay(500);
                    gpio_set_level(RELE_SPIRT_GPIO, 0);
                    script_delay(500);
                    gpio_set_level(RELE_SPIRT_GPIO, 1);
                    script_delay(500);
                    gpio_set_level(RELE_SPIRT_GPIO, 0);
                    script_delay(500);
                    gpio_set_level(RELE_SPIRT_GPIO, 1);
                    script_delay(500);
                    gpio_set_level(RELE_SPIRT_GPIO, 0);
                    script_delay(500);
                    gpio_set_level(RELE_SPIRT_GPIO, 1);
                    script_delay(500);

                    script_set_stage_description("2) Двигатель 1 +300");
                    motor_move(1, 300);
                    script_delay(500);
                    script_set_stage_description("2) Двигатель 1 -300");
                    motor_move(1, -300);
                    script_delay(500);

                    script_set_stage_description("3) Реле спирта 2 раза");

                    gpio_set_level(RELE_SPIRT_GPIO, 0);
                    script_delay(500);
                    gpio_set_level(RELE_SPIRT_GPIO, 1);
                    script_delay(500);
                    gpio_set_level(RELE_SPIRT_GPIO, 0);
                    script_delay(500);
                    gpio_set_level(RELE_SPIRT_GPIO, 1);

                    script_set_stage_description("3) Двигатель 2 +300");
                    motor_move(2, 300);
                    script_delay(500);
                    script_set_stage_description("3) Двигатель 2 -300");
                    motor_move(2, -300);
                    script_delay(500);

                    script_set_stage_description("4) Реле спирта 1 раз");

                    script_delay(500);
                    gpio_set_level(RELE_SPIRT_GPIO, 0);
                    script_delay(500);
                    gpio_set_level(RELE_SPIRT_GPIO, 1);

                    script_set_stage_description("4) Двигатель 3 переключаем на тело");

                    script_delay(500);
                    motor_move(3, settings->rare.step2_3);
                    script_delay(3000);

                    script_set_stage_description("5) Двигатель 3 переключаем на хвосты");
                    motor_move(3, settings->rare.step2_5);
                    script_delay(5000);

                    script_set_stage_description("6) Двигатель 3 в исходное");
                    motor_move(3, (0 - settings->rare.step2_5 - settings->rare.step2_3));

                    script_set_stage_description("7) 3авершаем тест");
                    script_delay(500);
                    gpio_set_level(RELE_SPIRT_GPIO, 0);
                    script_delay(500);
                    gpio_set_level(RELE_SPIRT_GPIO, 1);
                    script_delay(500);

                    script_stop();

                default:
                    script_stop();
                    break;
            }

        }
        else {
            heater_set_auto_params(0, false);
            vTaskDelay(pdMS_TO_TICKS(100));
        }

        vTaskDelay(pdMS_TO_TICKS(100));
    }
}

// Инициализация
void script_engine_init(void) {
    ESP_LOGI(TAG, "Инициализация сценариста");

    script_mutex = xSemaphoreCreateMutex();
    if (script_mutex == NULL) {
        ESP_LOGE(TAG, "Ошибка создания мьютекса");
        return;
    }

    gpio_config_t io_conf = {
        .pin_bit_mask = (1ULL << RELE_SPIRT_GPIO),
        .mode = GPIO_MODE_OUTPUT,
        .pull_up_en = GPIO_PULLUP_DISABLE,
        .pull_down_en = GPIO_PULLDOWN_DISABLE,
        .intr_type = GPIO_INTR_DISABLE
    };
    gpio_config(&io_conf);

    gpio_config_t napolnenie_conf = {
        .pin_bit_mask = (1ULL << SENSOR_NAPOLNENIE_GPIO),
        .mode = GPIO_MODE_INPUT,
        .pull_up_en = GPIO_PULLUP_ENABLE,
        .pull_down_en = GPIO_PULLDOWN_DISABLE,
        .intr_type = GPIO_INTR_DISABLE
    };
    gpio_config(&napolnenie_conf);

    gpio_set_level(RELE_SPIRT_GPIO, 1);

    restore_from_settings();
    
    ESP_LOGI(TAG, "Сценарист инициализирован");
}

// Запуск задачи
void script_engine_start(void) {
    xTaskCreate(
        script_task,
        "script_task",
        4096,
        NULL,
        4,
        NULL
    );
    
    ESP_LOGI(TAG, "Задача сценариста запущена");
}