#ifndef SETTINGS_H
#define SETTINGS_H

#include <stdbool.h>
#include <stdint.h>  // Добавляем для int32_t
#include "cJSON.h"

// Структура для часто изменяемых настроек
typedef struct {
    int32_t program_num;
    int32_t program_stage;
    float program_end_t;
    int32_t program_outputs;
} frequent_settings_t;

// Структура для редко изменяемых настроек
typedef struct {
    float end_first;
    float end_second;
    float end_second_step;
    
    int32_t step2_1;
    int32_t step2_2;
    int32_t step2_3;
    int32_t step2_4;
    int32_t step2_5;
    int32_t step2_6;
    
    int32_t tails_step2_1;

    int32_t p1;
    int32_t p2;
    int32_t p2t;
    int32_t p3;

    float v_coef;

    float column_temp_threshold;
    float water_flow_threshold;
    float temp_water_high;
    float temp_water_low;
    float water_flow_low;
    float water_flow_high;
    int motor_step_up;
    int motor_step_down;
    int count_threshold;
} rare_settings_t;

// Полная структура настроек
typedef struct {
    frequent_settings_t frequent;
    rare_settings_t rare;
} settings_data_t;

// Инициализация модуля настроек
void settings_init(void);

// Получение указателя на текущие настройки
const settings_data_t* settings_get(void);

// Обновление настроек из JSON объекта
bool settings_update_from_json(cJSON* json);

// Сохранение всех настроек (принудительно)
bool settings_save_all(void);

// Функции для работы с NVS
bool nvs_save_frequent(const frequent_settings_t* settings);
bool nvs_load_frequent(frequent_settings_t* settings);
bool nvs_clear_frequent(void);

// Функции для работы с файлом
bool file_save_rare(const rare_settings_t* settings);
bool file_load_rare(rare_settings_t* settings);
bool file_create_default_rare(void);

#endif