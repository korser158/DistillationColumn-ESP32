#ifndef SCRIPT_ENGINE_H
#define SCRIPT_ENGINE_H

#include <stdbool.h>
#include <stdint.h>

// Пин управления реле спирта
#define RELE_SPIRT_GPIO 18

#define SENSOR_NAPOLNENIE_GPIO 39

// Инициализация сценариста
void script_engine_init(void);

// Запуск задачи сценариста
void script_engine_start(void);

// Управление сценарием
void script_start(int program_num);
void script_stop(void);
void script_next(void);
void script_prev(void);
void script_reset_delay(void);

// Задержка для использования в сценариях
void script_delay(unsigned long milliseconds);

// Получить текущий статус (для веб-интерфейса)
int script_get_current_program(void);
int script_get_current_stage(void);
const char* script_get_stage_description(void);
int script_get_delay_remaining(void);   // Оставшееся время в секундах

// Установить описание этапа (использовать в сценарии)
void script_set_stage_description(const char* description);

void restore_from_settings (void);

#endif