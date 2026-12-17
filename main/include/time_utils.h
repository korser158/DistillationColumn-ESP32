#pragma once
#include <sys/time.h>
#include "esp_err.h"
#include "esp_timer.h"

extern uint64_t time_offset;

// Инициализация модуля времени
void time_init(void);

// Установка системного времени
void set_time(uint64_t server_us);

// Получение форматированной строки времени
const char* get_formatted_time(void);