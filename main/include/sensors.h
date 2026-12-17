#ifndef SENSORS_H
#define SENSORS_H

#include <stdint.h>
#include <stdbool.h>

#ifdef __cplusplus
extern "C" {
#endif

// Структура для хранения данных с датчиков
typedef struct {
    float temp_column;      // Температура колонны
    float temp_cube;        // Температура куба
    float temp_water;       // Температура воды
    float water_flow;       // Проток воды (л/мин)
    bool power_error;       // Ошибка питания (true - нет питания)
} sensor_data_t;

// Структура для информации о датчике
typedef struct {
    uint64_t address;       // Адрес датчика
    char name[32];          // Название позиции
    bool assigned;          // Назначен ли датчик
} sensor_info_t;

// Инициализация модуля датчиков
void sensors_init(void);

// Получение текущих данных с датчиков
const sensor_data_t* sensors_get_data(void);

// Получение общего объема потока воды
float sensors_get_total_flow(void);

// Сброс счетчика общего объема
void sensors_reset_total_flow(void);

// Запуск опроса датчиков температуры
void sensors_start_polling(void);

// Запуск мониторинга протока воды и питания
void sensors_start_flow_power_monitoring(void);

// Остановка опроса датчиков температуры
void sensors_stop_polling(void);

// Остановка мониторинга протока воды и питания
void sensors_stop_flow_power_monitoring(void);

// Сканирование всех DS18B20 на шине
int sensors_scan_devices(sensor_info_t* devices, int max_devices);

// Назначение датчика на позицию
bool sensors_assign_device(uint64_t address, const char* position);

// Получение информации о назначенных датчиках
void sensors_get_assigned_devices(uint64_t* column, uint64_t* water, uint64_t* cube);

// Сохранение назначений датчиков в файл
bool sensors_save_assignments(void);

// Загрузка назначений датчиков из файла
bool sensors_load_assignments(void);

bool error_grace_period(bool error_present);

#ifdef __cplusplus
}
#endif

#endif // SENSORS_H