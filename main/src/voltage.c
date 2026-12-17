#include "voltage.h"
#include "driver/adc.h"
#include "esp_adc_cal.h"
#include "freertos/FreeRTOS.h"
#include "freertos/task.h"
#include "esp_log.h"
#include "esp_timer.h"
#include "settings.h"
#include <stdlib.h>
#include <string.h>

static const char *TAG = "VOLTAGE";

// Конфигурация ADC
#define VOLTAGE_ADC_CHANNEL ADC1_CHANNEL_7
#define VOLTAGE_ADC_UNIT    ADC_UNIT_1
#define VOLTAGE_ADC_WIDTH   ADC_WIDTH_BIT_12
#define VOLTAGE_ADC_ATTEN   ADC_ATTEN_DB_11

#define MEASUREMENT_PERIOD_US    10000
#define CALIBRATION_MEASUREMENTS 40
#define CALIBRATION_DISCARD      10

static esp_adc_cal_characteristics_t *adc_chars = NULL;

static int compare_float(const void *a, const void *b) {
    float fa = *(const float *)a;
    float fb = *(const float *)b;
    return (fa > fb) - (fa < fb);
}

static float measure_single_raw(void) {
    uint32_t sum_mv = 0;
    uint32_t samples = 0;
    int64_t start_time = esp_timer_get_time();

    while (esp_timer_get_time() - start_time < MEASUREMENT_PERIOD_US) {
        int raw = adc1_get_raw(VOLTAGE_ADC_CHANNEL);
        uint32_t mv = esp_adc_cal_raw_to_voltage(raw, adc_chars);
        sum_mv += mv;
        samples++;
    }

    if (samples == 0) {
        ESP_LOGE(TAG, "No samples collected during period");
        return 0.0f;
    }


    float avg_mv = (float)sum_mv / samples;
    return avg_mv / 1000.0f;
}

// Инициализация модуля
void voltage_init(void) {
    ESP_LOGI(TAG, "Initializing voltage measurement module");

    ESP_ERROR_CHECK(adc1_config_width(VOLTAGE_ADC_WIDTH));
    ESP_ERROR_CHECK(adc1_config_channel_atten(VOLTAGE_ADC_CHANNEL, VOLTAGE_ADC_ATTEN));

    adc_chars = calloc(1, sizeof(esp_adc_cal_characteristics_t));
    esp_adc_cal_characterize(VOLTAGE_ADC_UNIT, VOLTAGE_ADC_ATTEN,
                             VOLTAGE_ADC_WIDTH, 1100, adc_chars);
}

// Мгновенное измерение
float voltage_measure_now(void) {
    settings_data_t *settings = settings_get();
    float raw_volts = measure_single_raw();
    float calibrated = raw_volts * settings->rare.v_coef;
    ESP_LOGD(TAG, "measure_now: raw=%.3f V, cal=%.3f V", raw_volts, calibrated);
    return calibrated;
}

// Калибровочное измерение
bool voltage_measure_calibrate(float coeff, float *raw_value, float *calibrated_value) {
    if (!raw_value || !calibrated_value) {
        ESP_LOGE(TAG, "Invalid pointers in calibration measurement");
        return false;
    }

    float measurements[CALIBRATION_MEASUREMENTS];

    for (int i = 0; i < CALIBRATION_MEASUREMENTS; i++) {
        measurements[i] = measure_single_raw();
        vTaskDelay(pdMS_TO_TICKS(2));
    }

    qsort(measurements, CALIBRATION_MEASUREMENTS, sizeof(float), compare_float);

    float sum = 0.0f;
    int valid = CALIBRATION_MEASUREMENTS - 2 * CALIBRATION_DISCARD;
    for (int i = CALIBRATION_DISCARD; i < CALIBRATION_MEASUREMENTS - CALIBRATION_DISCARD; i++) {
        sum += measurements[i];
    }

    float raw_avg = sum / valid;
    *raw_value = raw_avg;
    *calibrated_value = raw_avg * coeff;

    ESP_LOGI(TAG, "Calibration: raw=%.3f V, coeff=%.6f, cal=%.3f V",
             raw_avg, coeff, *calibrated_value);
    return true;
}