#ifndef WATER_CONTROLLER_H
#define WATER_CONTROLLER_H

#include <stdbool.h>
#include "freertos/FreeRTOS.h"
#include "freertos/task.h"
#include "freertos/queue.h"
#include "freertos/semphr.h"

// Состояния воды
typedef enum {
    WATER_STATUS_MANUAL = 1,
    WATER_STATUS_ON = 2,
    WATER_STATUS_OFF = 3,
    WATER_STATUS_ERROR = 4
} water_status_t;

// Состояние контроллера воды
typedef struct {
    water_status_t status;
    bool manual_mode;
    bool water_error;
    bool valve_state;
    float current_water_flow;
    float current_column_temp;
    float current_water_temp;
    char error_message[64];
} water_state_t;

// Инициализация контроллера воды
void water_controller_init(void);

// Запуск задачи управления водой
void water_controller_start(void);

// Остановка задачи управления водой
void water_controller_stop(void);

// Получение текущего состояния
water_state_t water_controller_get_state(void);

// Установка ручного режима (просто вкл/выкл)
esp_err_t water_controller_set_manual(bool manual);

#endif // WATER_CONTROLLER_H