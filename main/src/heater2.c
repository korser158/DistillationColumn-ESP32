// heater.c
#include "heater2.h"
#include "freertos/FreeRTOS.h"
#include "freertos/task.h"
#include "driver/gpio.h"
#include "esp_timer.h"
#include "esp_log.h"
#include "voltage.h"
#include "sensors.h"
#include "water_controller.h"
#include "settings.h"

static const char *TAG = "heater";

#define HEATER_PIN_1KW  22
#define HEATER_PIN_2KW  23
#define HEATER_T_ON_US   (5 * 1000 * 1000)      // 5 секунд – фиксированное время включения
#define HEATER_TASK_PERIOD_US  (10 * 1000)      // 10 мс
#define HEATER_WATER_MAX_TEMP_C 40.0f

// Режимы работы
typedef enum {
    HEATER_MODE_IDLE,           // ничего не горит
    HEATER_MODE_PWM1,           // ШИМ на 1кВт, 2кВт выключен
    HEATER_MODE_PWM2,           // ШИМ на 2кВт, 1кВт выключен
    HEATER_MODE_PWM1_PLUS2      // 1кВт ШИМ, 2кВт постоянно включён
} heater_auto_mode_t;

// Контекст модуля
typedef struct {
    // Режимы
    bool manual_mode;

    // Параметры авто
    int auto_power;
    bool auto_correction;

    // Текущий режим авто (вычисленный)
    heater_auto_mode_t auto_mode;

    // Состояние автомата авторежима
    bool in_on_phase;           // true – сейчас фаза включения (идёт нагрев), false – пауза
    uint64_t phase_start;       // время начала текущей фазы (мкс)
    uint64_t on_duration;       // всегда HEATER_T_ON_US
    uint64_t off_duration;      // вычисленная длительность паузы (мкс), 0 = нет паузы (постоянно включён)

    // Измерение напряжения
    float voltage_sum;           // сумма за текущую фазу включения
    int voltage_count;           // количество измерений в текущей фазе
    float last_voltage;          // среднее напряжение за последнюю завершённую фазу включения

    // Для ручного режима
    bool manual_active1;         // активен ли 1кВт (ШИМ)
    bool manual_active2;         // активен ли 2кВт (постоянно включён или ШИМ)
    uint32_t manual_off_delay_ms;// задержка выключения для ШИМ (мс)
    uint64_t manual_cycle_start; // для ШИМ в ручном режиме

    // Состояние выходов (для избежания лишних вызовов gpio)
    bool out1_state;
    bool out2_state;
} heater_ctx_t;

static heater_ctx_t ctx = {
    .manual_mode = false,
    .auto_power = 0,
    .auto_correction = false,
    .auto_mode = HEATER_MODE_IDLE,
    .in_on_phase = false,
    .phase_start = 0,
    .on_duration = HEATER_T_ON_US,
    .off_duration = 0,
    .voltage_sum = 0.0f,
    .voltage_count = 0,
    .last_voltage = 220.0f,
    .manual_active1 = false,
    .manual_active2 = false,
    .manual_off_delay_ms = 0,
    .manual_cycle_start = 0,
    .out1_state = false,
    .out2_state = false
};

// Внутренние функции
static void heater_task(void *arg);
static void heater_auto_update(void);
static void heater_manual_update(void);
static void heater_recalc_auto_mode(void);
static uint64_t heater_calc_off_duration(float desired_power, float voltage, float p_nom_shim);
static bool heater_check_errors(void);
static void heater_auto_start_heating(void);

// Проверка температуры воды
static bool heater_water_overtemp(void) {
    const sensor_data_t *sensor = sensors_get_data();

    return sensor->temp_water > HEATER_WATER_MAX_TEMP_C;
}

// Принудительное отключение обоих ТЭНов
static void heater_force_outputs_off(void) {
    gpio_set_level(HEATER_PIN_1KW, 0);
    gpio_set_level(HEATER_PIN_2KW, 0);

    ctx.out1_state = false;
    ctx.out2_state = false;
}

// Инициализация
void heater_init(void) {
    gpio_config_t io_conf = {
        .pin_bit_mask = (1ULL << HEATER_PIN_1KW) | (1ULL << HEATER_PIN_2KW),
        .mode = GPIO_MODE_OUTPUT,
        .pull_up_en = GPIO_PULLUP_DISABLE,
        .pull_down_en = GPIO_PULLDOWN_DISABLE,
        .intr_type = GPIO_INTR_DISABLE
    };
    gpio_config(&io_conf);

    gpio_set_level(HEATER_PIN_1KW, 0);
    gpio_set_level(HEATER_PIN_2KW, 0);
    ctx.out1_state = false;
    ctx.out2_state = false;

    xTaskCreate(heater_task, "heater_task", 4096, NULL, 5, NULL);
    ESP_LOGI(TAG, "Heater module initialized");
}

// Ручное управление
void heater_set_manual_control(bool active1, bool active2, uint32_t off_delay_ms) {
    ctx.manual_active1 = active1;
    ctx.manual_active2 = active2;
    ctx.manual_off_delay_ms = off_delay_ms;

    if (ctx.manual_mode) {
        // Перезапускаем цикл ручного режима
        ctx.manual_cycle_start = esp_timer_get_time();
        // Принудительно выключаем всё для чистоты
        gpio_set_level(HEATER_PIN_1KW, 0);
        gpio_set_level(HEATER_PIN_2KW, 0);
        ctx.out1_state = false;
        ctx.out2_state = false;
    }
}

// Установка параметров авто
void heater_set_auto_params(int power, bool correction) {
    if (ctx.auto_power == power && ctx.auto_correction == correction) {
        return;
    }

    ctx.auto_power = power;
    ctx.auto_correction = correction;

    if (!ctx.manual_mode) {
        heater_recalc_auto_mode();
        heater_auto_start_heating();
    }
}

// Переключение режима
void heater_set_manual_mode(bool active) {
    if (ctx.manual_mode == active) return;

    ctx.manual_mode = active;

    gpio_set_level(HEATER_PIN_1KW, 0);
    gpio_set_level(HEATER_PIN_2KW, 0);
    ctx.out1_state = false;
    ctx.out2_state = false;

    if (active) {
        // Переход в ручной режим
        ctx.manual_cycle_start = esp_timer_get_time();
    } else {
        // Переход в авторежим
        heater_recalc_auto_mode();
        heater_auto_start_heating();
    }
}

heater_state_t heater_get_state(void) {
    heater_state_t state;
    state.last_voltage = ctx.last_voltage;
    state.manual_mode = ctx.manual_mode;

    state.active1 = ctx.out1_state;
    state.active2 = ctx.out2_state;

    if (ctx.manual_mode) {
        state.off_delay_ms = ctx.manual_off_delay_ms;
    } else {
        state.off_delay_ms = ctx.off_duration / 1000;
    }
    return state;
}

// Проверка ошибок (только для авторежима)
static bool heater_check_errors(void) {
    const sensor_data_t *sensor = sensors_get_data();
    const water_state_t water = water_controller_get_state();

    bool err = (sensor->temp_cube < -20.0f || sensor->temp_water < -20.0f ||sensor->temp_column < -20.0f || sensor->power_error ||water.water_error);
    return error_grace_period(err);

    return false;
}

// Пересчёт режима авто на основе желаемой мощности
static void heater_recalc_auto_mode(void) {
    int p = ctx.auto_power;
    if (p <= 0) {
        ctx.auto_mode = HEATER_MODE_IDLE;
        ctx.off_duration = 0; // не используется
    } else if (p <= 1000) {
        ctx.auto_mode = HEATER_MODE_PWM1;
    } else if (p <= 2000) {
        ctx.auto_mode = HEATER_MODE_PWM2;
    } else {
        ctx.auto_mode = HEATER_MODE_PWM1_PLUS2;
    }
    ESP_LOGD(TAG, "Auto mode set to %d", ctx.auto_mode);
}

// Вычисление длительности паузы для ШИМ-канала
static uint64_t heater_calc_off_duration(float desired_power, float voltage, float p_nom_shim) {
    // desired_power – желаемая мощность для этого нагревателя (в ваттах)
    // voltage – напряжение, используемое для коррекции (если correction вкл, то реальное, иначе 220)
    // p_nom_shim – номинальная мощность ШИМ-канала (1000 или 2000)
    float u_nom = 220.0f;
    float p_inst = p_nom_shim * (voltage * voltage) / (u_nom * u_nom);

    if (desired_power <= 0.0f) {
        return UINT64_MAX;
    }
    if (desired_power >= p_inst) {
        return 0;
    }
    // T_off = T_on * (p_inst / desired_power - 1)
    uint64_t toff = (uint64_t)(HEATER_T_ON_US * (p_inst / desired_power - 1.0f));
    return toff;
}

static void heater_auto_update(void) {
    uint64_t now = esp_timer_get_time();

    // Защита от перегрева воды
    if (heater_water_overtemp()) {
        heater_force_outputs_off();
        ctx.in_on_phase = false;
        ctx.phase_start = now;
        ctx.off_duration = 0;
        return;
    }

    // Проверка ошибок
    bool errors = heater_check_errors();
    if (errors) {
        if (ctx.out1_state) gpio_set_level(HEATER_PIN_1KW, 0);
        if (ctx.out2_state) gpio_set_level(HEATER_PIN_2KW, 0);
        ctx.out1_state = ctx.out2_state = false;
        return;
    }

    switch (ctx.auto_mode) {
        case HEATER_MODE_IDLE:
            if (ctx.out1_state) gpio_set_level(HEATER_PIN_1KW, 0);
            if (ctx.out2_state) gpio_set_level(HEATER_PIN_2KW, 0);
            ctx.out1_state = ctx.out2_state = false;
            ctx.in_on_phase = false;
            break;

        case HEATER_MODE_PWM1:
            if (ctx.out2_state) {
                gpio_set_level(HEATER_PIN_2KW, 0);
                ctx.out2_state = false;
            }
            if (ctx.in_on_phase) {
                if (now - ctx.phase_start >= ctx.on_duration) {
                    // Конец включения
                    if (ctx.voltage_count > 0)
                        ctx.last_voltage = ctx.voltage_sum / ctx.voltage_count;
                    float voltage = ctx.auto_correction ? ctx.last_voltage : 220.0f;
                    uint64_t toff = heater_calc_off_duration((float)ctx.auto_power, voltage, 1000.0f);
                    ctx.off_duration = toff;
                    ctx.in_on_phase = false;
                    ctx.phase_start = now;
                    gpio_set_level(HEATER_PIN_1KW, 0);
                    ctx.out1_state = false;
                    ctx.voltage_sum = 0;
                    ctx.voltage_count = 0;
                } else {
                    float v = voltage_measure_now();
                    ctx.voltage_sum += v;
                    ctx.voltage_count++;
                }
            }
            break;

        case HEATER_MODE_PWM2:
            if (ctx.out1_state) {
                gpio_set_level(HEATER_PIN_1KW, 0);
                ctx.out1_state = false;
            }
            if (ctx.in_on_phase) {
                if (now - ctx.phase_start >= ctx.on_duration) {
                    if (ctx.voltage_count > 0)
                        ctx.last_voltage = ctx.voltage_sum / ctx.voltage_count;
                    float voltage = ctx.auto_correction ? ctx.last_voltage : 220.0f;
                    uint64_t toff = heater_calc_off_duration((float)ctx.auto_power, voltage, 2000.0f);
                    ctx.off_duration = toff;
                    ctx.in_on_phase = false;
                    ctx.phase_start = now;
                    gpio_set_level(HEATER_PIN_2KW, 0);
                    ctx.out2_state = false;
                    ctx.voltage_sum = 0;
                    ctx.voltage_count = 0;
                } else {
                    float v = voltage_measure_now();
                    ctx.voltage_sum += v;
                    ctx.voltage_count++;
                }
            }
            break;

        case HEATER_MODE_PWM1_PLUS2:
            if (!ctx.out2_state) {
                gpio_set_level(HEATER_PIN_2KW, 1);
                ctx.out2_state = true;
            }
            if (ctx.in_on_phase) {
                if (now - ctx.phase_start >= ctx.on_duration) {
                    if (ctx.voltage_count > 0)
                        ctx.last_voltage = ctx.voltage_sum / ctx.voltage_count;
                    float voltage = ctx.auto_correction ? ctx.last_voltage : 220.0f;
                    float p2_inst = 2000.0f * (voltage * voltage) / (220.0f * 220.0f);
                    float p1_desired = (float)ctx.auto_power - p2_inst;
                    if (p1_desired < 0) p1_desired = 0;
                    uint64_t toff = heater_calc_off_duration(p1_desired, voltage, 1000.0f);
                    ctx.off_duration = toff;
                    ctx.in_on_phase = false;
                    ctx.phase_start = now;
                    gpio_set_level(HEATER_PIN_1KW, 0);
                    ctx.out1_state = false;
                    ctx.voltage_sum = 0;
                    ctx.voltage_count = 0;
                } else {
                    float v = voltage_measure_now();
                    ctx.voltage_sum += v;
                    ctx.voltage_count++;
                }
            }
            break;
    }

    // Обработка паузы
    if (!ctx.in_on_phase && ctx.auto_mode != HEATER_MODE_IDLE) {
        if (ctx.off_duration != UINT64_MAX && (now - ctx.phase_start >= ctx.off_duration)) {
            ctx.in_on_phase = true;
            ctx.phase_start = now;
            if (ctx.auto_mode == HEATER_MODE_PWM1) {
                gpio_set_level(HEATER_PIN_1KW, 1);
                ctx.out1_state = true;
            } else if (ctx.auto_mode == HEATER_MODE_PWM2) {
                gpio_set_level(HEATER_PIN_2KW, 1);
                ctx.out2_state = true;
            } else if (ctx.auto_mode == HEATER_MODE_PWM1_PLUS2) {
                gpio_set_level(HEATER_PIN_1KW, 1);
                ctx.out1_state = true;
            }
            ctx.voltage_sum = 0;
            ctx.voltage_count = 0;
        }
    }
}

static void heater_auto_start_heating(void) {
    if (heater_water_overtemp()) {
        heater_force_outputs_off();
        ctx.in_on_phase = false;
        ctx.phase_start = esp_timer_get_time();
        ctx.off_duration = 0;
        return;
    }

    ctx.in_on_phase = true;
    ctx.phase_start = esp_timer_get_time();
    ctx.voltage_sum = 0;
    ctx.voltage_count = 0;

    switch (ctx.auto_mode) {
        case HEATER_MODE_PWM1:
            gpio_set_level(HEATER_PIN_1KW, 1);
            gpio_set_level(HEATER_PIN_2KW, 0);
            ctx.out1_state = true;
            ctx.out2_state = false;
            break;
        case HEATER_MODE_PWM2:
            gpio_set_level(HEATER_PIN_1KW, 0);
            gpio_set_level(HEATER_PIN_2KW, 1);
            ctx.out1_state = false;
            ctx.out2_state = true;
            break;
        case HEATER_MODE_PWM1_PLUS2:
            gpio_set_level(HEATER_PIN_1KW, 1);
            gpio_set_level(HEATER_PIN_2KW, 1);
            ctx.out1_state = true;
            ctx.out2_state = true;
            break;
        default:
            break;
    }
}

// Обновление ручного режима
static void heater_manual_update(void) {
    uint64_t now = esp_timer_get_time();
    uint64_t elapsed = now - ctx.manual_cycle_start;
    uint64_t on_time = HEATER_T_ON_US;
    uint64_t off_time = (uint64_t)ctx.manual_off_delay_ms * 1000;
    uint64_t period = on_time + off_time;

    bool in_on_phase = (elapsed < on_time);
    bool out1 = false, out2 = false;

    if (ctx.manual_active1 && ctx.manual_active2) {
        out2 = true;
        out1 = in_on_phase;
    } else if (ctx.manual_active1 && !ctx.manual_active2) {
        out1 = in_on_phase;
        out2 = false;
    } else if (!ctx.manual_active1 && ctx.manual_active2) {
        out1 = false;
        out2 = in_on_phase;
    } else {
        out1 = false;
        out2 = false;
    }

    if (out1 != ctx.out1_state) {
        gpio_set_level(HEATER_PIN_1KW, out1 ? 1 : 0);
        ctx.out1_state = out1;
    }
    if (out2 != ctx.out2_state) {
        gpio_set_level(HEATER_PIN_2KW, out2 ? 1 : 0);
        ctx.out2_state = out2;
    }

    if (elapsed >= period) {
        ctx.manual_cycle_start = now;
    }
}

// Задача управления
static void heater_task(void *arg) {
    ctx.manual_cycle_start = esp_timer_get_time();
    ESP_LOGI(TAG, "Heater task started");

    while (1) {
        if (ctx.manual_mode) {
            heater_manual_update();
        } else {
            heater_auto_update();
        }
        vTaskDelay(pdMS_TO_TICKS(HEATER_TASK_PERIOD_US / 1000));
    }
}