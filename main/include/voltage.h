#ifndef VOLTAGE_H
#define VOLTAGE_H

#include <stdint.h>
#include <stdbool.h>

// Инициализация модуля напряжения
void voltage_init(void);

// Мгновенное измерение
float voltage_measure_now(void);

// Измерение для калибровки с фильтрацией
bool voltage_measure_calibrate(float coeff, float *raw_value, float *calibrated_value);

#endif /* VOLTAGE_H */