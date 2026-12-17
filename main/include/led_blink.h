// led_blink.h
#ifndef LED_BLINK_H
#define LED_BLINK_H

#ifdef __cplusplus
extern "C" {
#endif

/**
 * @brief Инициализация задачи мигания светодиодом на GPIO 2.
 */
void led_blink_init(void);

#ifdef __cplusplus
}
#endif

#endif // LED_BLINK_H