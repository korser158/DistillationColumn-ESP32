#ifndef MOTOR_CONTROLLER_H
#define MOTOR_CONTROLLER_H

#include <stdbool.h>
#include <stdint.h>
#include <stddef.h>

/**
 * @brief Инициализация контроллера шаговых двигателей
 * @note Должна быть вызвана один раз в начале программы
 */
void motor_controller_init(void);

/**
 * @brief Постановка команды движения в очередь
 * 
 * @param motor_num Номер двигателя (1-3)
 * @param steps Количество шагов (отрицательное для обратного направления)
 * @return true - команда успешно добавлена в очередь
 * @return false - ошибка
 * 
 * @note Функция блокирует выполнение, пока команда не будет выполнена
 */
bool motor_move(int motor_num, int steps);

/**
 * @brief Получение текущего состояния очереди
 * 
 * @return Количество команд в очереди
 */
size_t motor_queue_size(void);

/**
 * @brief Очистка очереди команд (остановка всех ожидающих команд)
 */
void motor_clear_queue(void);

/**
 * @brief Деинициализация контроллера
 */
void motor_controller_deinit(void);

#endif // MOTOR_CONTROLLER_H

void motor_test_single(int motor_num, int step_count);