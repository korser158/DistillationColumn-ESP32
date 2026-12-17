// heater2.h
#ifndef HEATER2_H
#define HEATER2_H

#include <stdbool.h>
#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

typedef struct {
    float last_voltage;      // Последнее измеренное среднее напряжение
    bool active1;             // Активен ли 1кВт
    bool active2;             // Активен ли 2кВт
    uint32_t off_delay_ms;    // Время задержки выключения для ШИМ (мс)
    bool manual_mode;         // true - ручной режим, false - автоматический
} heater_state_t;

void heater_init(void);
void heater_set_manual_control(bool active1, bool active2, uint32_t off_delay_ms);
void heater_set_auto_params(int power, bool correction);
void heater_set_manual_mode(bool active);
heater_state_t heater_get_state(void);

#ifdef __cplusplus
}
#endif

#endif // HEATER2_H