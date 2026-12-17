#include "motor_controller.h"
#include "freertos/FreeRTOS.h"
#include "freertos/task.h"
#include "freertos/queue.h"
#include "freertos/semphr.h"
#include "driver/gpio.h"
#include "esp_log.h"

// Настройки пинов
#define DV_1_GPIO      GPIO_NUM_17
#define DV_2_GPIO      GPIO_NUM_33
#define DV_3_GPIO      GPIO_NUM_32
#define SHAG_GPIO      GPIO_NUM_26
#define NAPRAV_GPIO    GPIO_NUM_25

// Настройки двигателя
#define STEP_DELAY_US  10000  // 10 мс в микросекундах
#define QUEUE_SIZE     10
#define TASK_STACK_SIZE 4096

static const char *TAG = "motor_controller";

// Структура команды двигателя
typedef struct {
    int motor_num;
    int steps;
    SemaphoreHandle_t completion_sem;
} motor_command_t;

// Очередь команд
static QueueHandle_t motor_queue = NULL;
static TaskHandle_t motor_task_handle = NULL;
static bool motor_controller_initialized = false;

/**
 * @brief Установка активного двигателя
 */
static void set_active_motor(int motor_num) {
    gpio_set_level(DV_1_GPIO, 1);
    gpio_set_level(DV_2_GPIO, 1);
    gpio_set_level(DV_3_GPIO, 1);

    vTaskDelay(pdMS_TO_TICKS(2));

    switch(motor_num) {
        case 1:
            gpio_set_level(DV_1_GPIO, 0);
            ESP_LOGD(TAG, "Motor 1 enabled (DV_1=0)");
            break;
        case 2:
            gpio_set_level(DV_2_GPIO, 0);
            ESP_LOGD(TAG, "Motor 2 enabled (DV_2=0)");
            break;
        case 3:
            gpio_set_level(DV_3_GPIO, 0);
            ESP_LOGD(TAG, "Motor 3 enabled (DV_3=0)");
            break;
    }
    
    vTaskDelay(pdMS_TO_TICKS(2));
}

/**
 * @brief Выполнение одного шага (неблокирующая версия)
 */
static void perform_single_step_nonblocking(uint32_t step_delay_ms) {
    gpio_set_level(SHAG_GPIO, 1);
    vTaskDelay(pdMS_TO_TICKS(step_delay_ms));
    gpio_set_level(SHAG_GPIO, 0);
    vTaskDelay(pdMS_TO_TICKS(step_delay_ms));
}

/**
 * @brief Выполнение одного шага (блокирующая версия для точности)
 */
static void perform_single_step_blocking(void) {
    gpio_set_level(SHAG_GPIO, 1);
    esp_rom_delay_us(STEP_DELAY_US);
    gpio_set_level(SHAG_GPIO, 0);
    esp_rom_delay_us(STEP_DELAY_US);
}

/**
 * @brief Задача обработчика двигателей
 */
static void motor_task(void *arg) {
    motor_command_t cmd;
    
    ESP_LOGI(TAG, "Motor task started");
    
    while(1) {
        // Ожидание команды из очереди
        if(xQueueReceive(motor_queue, &cmd, portMAX_DELAY) == pdTRUE) {
            ESP_LOGI(TAG, "Executing command: motor %d, steps: %d", 
                    cmd.motor_num, cmd.steps);
            
            // Проверка номера двигателя
            if(cmd.motor_num < 1 || cmd.motor_num > 3) {
                ESP_LOGE(TAG, "Invalid motor number: %d", cmd.motor_num);
                if(cmd.completion_sem != NULL) {
                    xSemaphoreGive(cmd.completion_sem);
                }
                continue;
            }
            
            int steps_to_move = cmd.steps;
            uint8_t direction;
            
            // Установка направления
            if(steps_to_move >= 0) {
                direction = 1;
                gpio_set_level(NAPRAV_GPIO, 1);
                ESP_LOGI(TAG, "Direction: forward (NAPRAV=1)");
            } else {
                direction = 0;
                gpio_set_level(NAPRAV_GPIO, 0);
                steps_to_move = -steps_to_move;
                ESP_LOGI(TAG, "Direction: reverse (NAPRAV=0)");
            }
            
            vTaskDelay(pdMS_TO_TICKS(5));
            
            // Включение двигателя
            ESP_LOGI(TAG, "Enabling motor %d", cmd.motor_num);
            set_active_motor(cmd.motor_num);
            
            // Выполнение шагов
            ESP_LOGI(TAG, "Starting %d steps", steps_to_move);
            
            for(int i = 0; i < steps_to_move; i++) {
                // Версия 1: блокирующая
                perform_single_step_blocking();
                
                // Версия 2: неблокирующая
                // perform_single_step_nonblocking(10);
                
                if ((i + 1) % 10 == 0) {
                    ESP_LOGD(TAG, "Step %d/%d completed", i + 1, steps_to_move);
                }
            }
            
            // Отключение двигателя
            ESP_LOGI(TAG, "Disabling all motors");
            gpio_set_level(DV_1_GPIO, 1);
            gpio_set_level(DV_2_GPIO, 1);
            gpio_set_level(DV_3_GPIO, 1);
            
            // Обнуляем пины шага и направления для безопасности
            gpio_set_level(SHAG_GPIO, 0);
            gpio_set_level(NAPRAV_GPIO, 0);
            
            ESP_LOGI(TAG, "Command completed: motor %d, total steps: %d", 
                    cmd.motor_num, steps_to_move);
            
            // Уведомление о завершении команды
            if(cmd.completion_sem != NULL) {
                xSemaphoreGive(cmd.completion_sem);
            }
        }
    }
}

void motor_controller_init(void) {
    if(motor_controller_initialized) {
        return;
    }
    
    // Настройка пинов GPIO
    gpio_config_t io_conf = {
        .pin_bit_mask = (1ULL << DV_1_GPIO) | (1ULL << DV_2_GPIO) | 
                        (1ULL << DV_3_GPIO) | (1ULL << SHAG_GPIO) | 
                        (1ULL << NAPRAV_GPIO),
        .mode = GPIO_MODE_OUTPUT,
        .pull_up_en = GPIO_PULLUP_DISABLE,
        .pull_down_en = GPIO_PULLDOWN_DISABLE,
        .intr_type = GPIO_INTR_DISABLE,
    };
    
    ESP_ERROR_CHECK(gpio_config(&io_conf));

    gpio_set_level(DV_1_GPIO, 1);
    gpio_set_level(DV_2_GPIO, 1);
    gpio_set_level(DV_3_GPIO, 1);
    gpio_set_level(SHAG_GPIO, 0);
    gpio_set_level(NAPRAV_GPIO, 0);

    motor_queue = xQueueCreate(QUEUE_SIZE, sizeof(motor_command_t));
    if(motor_queue == NULL) {
        ESP_LOGE(TAG, "Не удалось создать очередь команд");
        return;
    }

    BaseType_t result = xTaskCreate(
        motor_task,
        "motor_task",
        TASK_STACK_SIZE,
        NULL,
        tskIDLE_PRIORITY + 2,
        &motor_task_handle
    );
    
    if(result != pdPASS) {
        ESP_LOGE(TAG, "Не удалось создать задачу двигателя");
        vQueueDelete(motor_queue);
        motor_queue = NULL;
        return;
    }
    
    motor_controller_initialized = true;
    ESP_LOGI(TAG, "Контроллер двигателей инициализирован");
}

bool motor_move(int motor_num, int steps) {
    if(!motor_controller_initialized || motor_queue == NULL) {
        ESP_LOGE(TAG, "Контроллер двигателей не инициализирован");
        return false;
    }
    
    if(motor_num < 1 || motor_num > 3) {
        ESP_LOGE(TAG, "Неверный номер двигателя: %d", motor_num);
        return false;
    }
    
    if(steps == 0) {
        ESP_LOGW(TAG, "Нулевое количество шагов, команда игнорируется");
        return true;
    }

    motor_command_t cmd = {
        .motor_num = motor_num,
        .steps = steps,
        .completion_sem = xSemaphoreCreateBinary()
    };
    
    if(cmd.completion_sem == NULL) {
        ESP_LOGE(TAG, "Не удалось создать семафор");
        return false;
    }

    if(xQueueSend(motor_queue, &cmd, portMAX_DELAY) != pdTRUE) {
        vSemaphoreDelete(cmd.completion_sem);
        ESP_LOGE(TAG, "Не удалось добавить команду в очередь");
        return false;
    }
    
    ESP_LOGI(TAG, "Команда добавлена в очередь: двигатель %d, шагов: %d", 
            motor_num, steps);

    if(xSemaphoreTake(cmd.completion_sem, portMAX_DELAY) != pdTRUE) {
        ESP_LOGE(TAG, "Таймаут ожидания выполнения команды");
        vSemaphoreDelete(cmd.completion_sem);
        return false;
    }

    vSemaphoreDelete(cmd.completion_sem);
    
    return true;
}

size_t motor_queue_size(void) {
    if(!motor_controller_initialized || motor_queue == NULL) {
        return 0;
    }
    
    return uxQueueMessagesWaiting(motor_queue);
}

void motor_clear_queue(void) {
    if(!motor_controller_initialized || motor_queue == NULL) {
        return;
    }
    
    xQueueReset(motor_queue);
    ESP_LOGI(TAG, "Очередь команд очищена");
}

void motor_controller_deinit(void) {
    if(!motor_controller_initialized) {
        return;
    }

    motor_clear_queue();

    if(motor_task_handle != NULL) {
        vTaskDelete(motor_task_handle);
        motor_task_handle = NULL;
    }

    if(motor_queue != NULL) {
        vQueueDelete(motor_queue);
        motor_queue = NULL;
    }

    gpio_set_level(DV_1_GPIO, 0);
    gpio_set_level(DV_2_GPIO, 0);
    gpio_set_level(DV_3_GPIO, 0);
    gpio_set_level(SHAG_GPIO, 0);
    gpio_set_level(NAPRAV_GPIO, 0);
    
    motor_controller_initialized = false;
    ESP_LOGI(TAG, "Контроллер двигателей деинициализирован");
}

void motor_test_single(int motor_num, int steps) {
    if (motor_num < 1 || motor_num > 3) return;
    
    ESP_LOGI(TAG, "=== TEST MODE: Motor %d, Steps %d ===", motor_num, steps);

    gpio_config_t io_conf = {
        .pin_bit_mask = (1ULL << DV_1_GPIO) | (1ULL << DV_2_GPIO) | 
                        (1ULL << DV_3_GPIO) | (1ULL << SHAG_GPIO) | 
                        (1ULL << NAPRAV_GPIO),
        .mode = GPIO_MODE_OUTPUT,
        .pull_up_en = GPIO_PULLUP_DISABLE,
        .pull_down_en = GPIO_PULLDOWN_DISABLE,
        .intr_type = GPIO_INTR_DISABLE,
    };
    gpio_config(&io_conf);

    gpio_set_level(DV_1_GPIO, 1);
    gpio_set_level(DV_2_GPIO, 1);
    gpio_set_level(DV_3_GPIO, 1);
    gpio_set_level(SHAG_GPIO, 0);
    gpio_set_level(NAPRAV_GPIO, steps >= 0 ? 1 : 0);
    
    vTaskDelay(pdMS_TO_TICKS(100));

    switch(motor_num) {
        case 1: gpio_set_level(DV_1_GPIO, 0); break;
        case 2: gpio_set_level(DV_2_GPIO, 0); break;
        case 3: gpio_set_level(DV_3_GPIO, 0); break;
    }
    
    vTaskDelay(pdMS_TO_TICKS(100));

    int abs_steps = steps >= 0 ? steps : -steps;
    for (int i = 0; i < abs_steps; i++) {
        gpio_set_level(SHAG_GPIO, 1);
        ESP_LOGI(TAG, "Step %d: SHAG=1", i+1);
        vTaskDelay(pdMS_TO_TICKS(100));
        
        gpio_set_level(SHAG_GPIO, 0);
        ESP_LOGI(TAG, "Step %d: SHAG=0", i+1);
        vTaskDelay(pdMS_TO_TICKS(100));
    }

    gpio_set_level(DV_1_GPIO, 1);
    gpio_set_level(DV_2_GPIO, 1);
    gpio_set_level(DV_3_GPIO, 1);
    
    ESP_LOGI(TAG, "=== TEST COMPLETED ===");
}

/**
 * @brief Проверка состояния всех пинов
 */
void motor_check_pins(void) {
    ESP_LOGI(TAG, "=== PIN STATES ===");
    ESP_LOGI(TAG, "DV_1 (GPIO%d): %d", DV_1_GPIO, gpio_get_level(DV_1_GPIO));
    ESP_LOGI(TAG, "DV_2 (GPIO%d): %d", DV_2_GPIO, gpio_get_level(DV_2_GPIO));
    ESP_LOGI(TAG, "DV_3 (GPIO%d): %d", DV_3_GPIO, gpio_get_level(DV_3_GPIO));
    ESP_LOGI(TAG, "SHAG (GPIO%d): %d", SHAG_GPIO, gpio_get_level(SHAG_GPIO));
    ESP_LOGI(TAG, "NAPRAV (GPIO%d): %d", NAPRAV_GPIO, gpio_get_level(NAPRAV_GPIO));
    ESP_LOGI(TAG, "==================");
}