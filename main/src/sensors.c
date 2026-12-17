#include "sensors.h"
#include <freertos/FreeRTOS.h>
#include <freertos/task.h>
#include <esp_log.h>
#include <driver/gpio.h>
#include <ds18b20.h>
#include <onewire_bus.h>
#include <string.h>
#include <sys/stat.h>
#include <stdio.h>
#include "cJSON.h"
#include "esp_timer.h"

static const char* TAG = "Sensors";

// Пин для OneWire
#define ONEWIRE_BUS_GPIO GPIO_NUM_16
#define MAX_DS18B20_SENSORS 8

// Пины для датчика протока и питания
#define FLOW_SENSOR_GPIO GPIO_NUM_36
#define POWER_SENSOR_GPIO GPIO_NUM_34

// Константы для датчика протока YF-S201
#define FLOW_DEBOUNCE_MS 50  // Время антидребезга

// Глобальные переменные
static sensor_data_t current_data = {
    .temp_column = -127.0,
    .temp_cube = -127.0,
    .temp_water = -127.0,
    .water_flow = 0.0,
    .power_error = true
};

// Статические переменные для датчиков DS18B20
static int sensor_count = 0;
static uint64_t assigned_addresses[3] = {0};

static TaskHandle_t polling_task_handle = NULL;
static TaskHandle_t flow_power_task_handle = NULL;
static bool polling_active = false;
static bool flow_power_active = false;

// Handles для шины и датчиков
static onewire_bus_handle_t bus = NULL;
static ds18b20_device_handle_t ds18b20_sensors[MAX_DS18B20_SENSORS] = {NULL};

// Переменные для датчика протока
static volatile unsigned int flow_pulse_counter = 0;
static portMUX_TYPE flow_spinlock = portMUX_INITIALIZER_UNLOCKED;
static float flow_rate_l_min = 0.0f;
static float total_flow_liters = 0.0f;

// Прототипы статических функций
static bool sensors_init_detected(void);
static bool find_sensor_by_address(uint64_t target_addr, ds18b20_device_handle_t* sensor_handle);
static void flow_power_task(void* arg);
static void flow_sensor_isr_handler(void* arg);

// Функция для поиска датчиков по адресам
static bool find_sensor_by_address(uint64_t target_addr, ds18b20_device_handle_t* sensor_handle) {
    onewire_device_iter_handle_t iter = NULL;
    onewire_device_t device;
    esp_err_t search_result;
    bool found = false;
    
    if (onewire_new_device_iter(bus, &iter) != ESP_OK) {
        ESP_LOGE(TAG, "Failed to create device iterator");
        return false;
    }
    
    ESP_LOGD(TAG, "Searching for device: %016llX", target_addr);
    
    do {
        search_result = onewire_device_iter_get_next(iter, &device);
        if (search_result == ESP_OK) {
            ESP_LOGD(TAG, "Found device: %016llX", device.address);
            
            if (device.address == target_addr) {
                ds18b20_config_t ds_cfg = {};
                
                if (ds18b20_new_device_from_enumeration(&device, &ds_cfg, sensor_handle) == ESP_OK) {
                    ESP_LOGI(TAG, "Successfully created DS18B20 device for address: %016llX", target_addr);
                    found = true;
                    break;
                } else {
                    ESP_LOGE(TAG, "Failed to create DS18B20 device for address: %016llX", target_addr);
                }
            }
        }
    } while (search_result != ESP_ERR_NOT_FOUND);
    
    onewire_del_device_iter(iter);
    return found;
}

// Обработчик прерывания для датчика протока
static void IRAM_ATTR flow_sensor_isr_handler(void* arg) {
    portENTER_CRITICAL_ISR(&flow_spinlock);
    flow_pulse_counter++;
    portEXIT_CRITICAL_ISR(&flow_spinlock);
}

// Расчет расхода воды
static float calculate_flow_from_freq(float freq_hz) {
    if (freq_hz <= 0.0f) return 0.0f;
    float flow_lps = freq_hz / (freq_hz * 5.9f + 4570.0f);  // л/с
    return flow_lps * 60.0f;  // л/мин
}

// Задача для опроса датчика протока и питания
static void flow_power_task(void* arg) {
    ESP_LOGI(TAG, "Flow and power monitoring task started (simple pulse counting)");
    
    unsigned int last_sample_time = xTaskGetTickCount();
    unsigned int last_counter = 0;
    
    while (flow_power_active) {
        vTaskDelay(pdMS_TO_TICKS(2000));
        
        unsigned int now = xTaskGetTickCount();
        float elapsed_sec = (now - last_sample_time) * portTICK_PERIOD_MS / 1000.0f;
        if (elapsed_sec < 0.9f) continue;

        unsigned int current_counter;
        portENTER_CRITICAL(&flow_spinlock);
        current_counter = flow_pulse_counter;
        portEXIT_CRITICAL(&flow_spinlock);
        
        unsigned int pulses = current_counter - last_counter;
        last_counter = current_counter;

        float freq_hz = pulses / elapsed_sec;

        flow_rate_l_min = calculate_flow_from_freq(freq_hz);
        current_data.water_flow = flow_rate_l_min;

        total_flow_liters += flow_rate_l_min * (elapsed_sec / 60.0f);
        
        ESP_LOGD(TAG, "Flow: %.2f L/min, pulses=%u, freq=%.2f Hz", flow_rate_l_min, pulses, freq_hz);

        int power_state = gpio_get_level(POWER_SENSOR_GPIO);
        current_data.power_error = (power_state == 0);
        
        last_sample_time = now;
    }
    
    ESP_LOGI(TAG, "Flow and power monitoring task stopped");
    vTaskDelete(NULL);
}

// Инициализация датчиков на основе назначенных адресов
static bool sensors_init_detected(void) {
    ESP_LOGI(TAG, "Initializing sensors with assigned addresses...");

    for (int i = 0; i < sensor_count; i++) {
        if (ds18b20_sensors[i]) {
            ds18b20_del_device(ds18b20_sensors[i]);
            ds18b20_sensors[i] = NULL;
        }
    }
    sensor_count = 0;

    current_data.temp_column = -127.0;
    current_data.temp_cube = -127.0;
    current_data.temp_water = -127.0;

    bool column_found = false, water_found = false, cube_found = false;
    
    for (int i = 0; i < 3; i++) {
        if (assigned_addresses[i] != 0) {
            if (find_sensor_by_address(assigned_addresses[i], &ds18b20_sensors[sensor_count])) {
                const char* pos_name = (i == 0) ? "column" : (i == 1) ? "water" : "cube";
                ESP_LOGI(TAG, "Initialized %s sensor: %016llX", pos_name, assigned_addresses[i]);
                sensor_count++;
                
                if (i == 0) column_found = true;
                else if (i == 1) water_found = true;
                else if (i == 2) cube_found = true;
            } else {
                ESP_LOGE(TAG, "Failed to initialize sensor at position %d: %016llX", i, assigned_addresses[i]);
            }
        }
    }

    if (!column_found) {
        ESP_LOGW(TAG, "Column sensor not assigned, using default address");
        assigned_addresses[0] = 0x863C58E38142E628;
        if (find_sensor_by_address(assigned_addresses[0], &ds18b20_sensors[sensor_count])) {
            sensor_count++;
            column_found = true;
        }
    }
    
    if (!water_found) {
        ESP_LOGW(TAG, "Water sensor not assigned, using default address");
        assigned_addresses[1] = 0xA10722A04B512028;
        if (find_sensor_by_address(assigned_addresses[1], &ds18b20_sensors[sensor_count])) {
            sensor_count++;
            water_found = true;
        }
    }
    
    if (!cube_found) {
        ESP_LOGW(TAG, "Cube sensor not assigned, using default address");
        assigned_addresses[2] = 0xBF0000002C8FCB28;
        if (find_sensor_by_address(assigned_addresses[2], &ds18b20_sensors[sensor_count])) {
            sensor_count++;
            cube_found = true;
        }
    }
    
    ESP_LOGI(TAG, "Initialized %d temperature sensor(s)", sensor_count);
    return (sensor_count > 0);
}

// Задача опроса датчиков температуры (последовательный опрос)
static void polling_task(void* arg) {
    ESP_LOGI(TAG, "Temperature polling task started");
    
    while (polling_active) {
        for (int i = 0; i < sensor_count && i < 3; i++) {
            float temperature;
            
            esp_err_t conv_result = ds18b20_trigger_temperature_conversion(ds18b20_sensors[i]);
            
            if (conv_result == ESP_OK) {
                vTaskDelay(800 / portTICK_PERIOD_MS);
                
                esp_err_t read_result = ds18b20_get_temperature(ds18b20_sensors[i], &temperature);
                
                if (read_result == ESP_OK) {
                    uint64_t addr = assigned_addresses[i];
                    
                    if (addr == assigned_addresses[0]) {
                        current_data.temp_column = temperature;
                        ESP_LOGD(TAG, "Column: %.1f°C", temperature);
                    } else if (addr == assigned_addresses[1]) {
                        current_data.temp_water = temperature;
                        ESP_LOGD(TAG, "Water: %.1f°C", temperature);
                    } else if (addr == assigned_addresses[2]) {
                        current_data.temp_cube = temperature;
                        ESP_LOGD(TAG, "Cube: %.1f°C", temperature);
                    }
                } else {
                    uint64_t addr = assigned_addresses[i];
                    
                    if (addr == assigned_addresses[0]) {
                        current_data.temp_column = -127.0;
                        ESP_LOGE(TAG, "Failed to read column sensor");
                    } else if (addr == assigned_addresses[1]) {
                        current_data.temp_water = -127.0;
                        ESP_LOGE(TAG, "Failed to read water sensor");
                    } else if (addr == assigned_addresses[2]) {
                        current_data.temp_cube = -127.0;
                        ESP_LOGE(TAG, "Failed to read cube sensor");
                    }
                }
            } else {
                ESP_LOGE(TAG, "Failed to trigger temperature conversion for sensor %d", i);
                
                uint64_t addr = assigned_addresses[i];
                if (addr == assigned_addresses[0]) {
                    current_data.temp_column = -127.0;
                } else if (addr == assigned_addresses[1]) {
                    current_data.temp_water = -127.0;
                } else if (addr == assigned_addresses[2]) {
                    current_data.temp_cube = -127.0;
                }
            }

            vTaskDelay(200 / portTICK_PERIOD_MS);
        }
    }
    
    ESP_LOGI(TAG, "Temperature polling task stopped");
    vTaskDelete(NULL);
}

// Инициализация модуля датчиков
void sensors_init(void) {
    ESP_LOGI(TAG, "Initializing sensors module");

    onewire_bus_config_t bus_config = {
        .bus_gpio_num = ONEWIRE_BUS_GPIO,
        .flags = {
            .en_pull_up = true,
        }
    };
    
    onewire_bus_rmt_config_t rmt_config = {
        .max_rx_bytes = 10,
    };
    
    esp_err_t ret = onewire_new_bus_rmt(&bus_config, &rmt_config, &bus);
    if (ret != ESP_OK) {
        ESP_LOGE(TAG, "Failed to initialize OneWire bus: %s", esp_err_to_name(ret));
        return;
    }
    
    ESP_LOGI(TAG, "OneWire bus initialized on GPIO %d", ONEWIRE_BUS_GPIO);

    gpio_config_t flow_gpio_config = {
        .pin_bit_mask = (1ULL << FLOW_SENSOR_GPIO),
        .mode = GPIO_MODE_INPUT,
        .pull_up_en = GPIO_PULLUP_ENABLE,
        .pull_down_en = GPIO_PULLDOWN_DISABLE,
        .intr_type = GPIO_INTR_POSEDGE
    };
    gpio_config(&flow_gpio_config);
    gpio_install_isr_service(0);
    gpio_isr_handler_add(FLOW_SENSOR_GPIO, flow_sensor_isr_handler, NULL);

    gpio_config_t power_gpio_config = {
        .pin_bit_mask = (1ULL << POWER_SENSOR_GPIO),
        .mode = GPIO_MODE_INPUT,
        .pull_up_en = GPIO_PULLUP_ENABLE,
        .pull_down_en = GPIO_PULLDOWN_DISABLE,
        .intr_type = GPIO_INTR_DISABLE
    };
    gpio_config(&power_gpio_config);

    sensors_load_assignments();

    sensors_init_detected();
    
    ESP_LOGI(TAG, "Sensors module initialized");
}

// Получение текущих данных с датчиков
const sensor_data_t* sensors_get_data(void) {
    static sensor_data_t safe_copy;
    safe_copy = current_data;
    return &safe_copy;
}

// Получение общего объема потока воды
float sensors_get_total_flow(void) {
    return total_flow_liters;
}

// Сброс счетчика общего объема
void sensors_reset_total_flow(void) {
    total_flow_liters = 0.0;
}

// Запуск опроса датчиков температуры
void sensors_start_polling(void) {
    if (polling_active) {
        ESP_LOGW(TAG, "Temperature polling already active");
        return;
    }
    
    if (sensor_count == 0) {
        ESP_LOGW(TAG, "No temperature sensors available for polling");
        return;
    }
    
    polling_active = true;
    
    BaseType_t result = xTaskCreate(
        polling_task,
        "temp_poll",
        4096,
        NULL,
        5,
        &polling_task_handle
    );
    
    if (result == pdPASS) {
        ESP_LOGI(TAG, "Temperature polling started");
    } else {
        ESP_LOGE(TAG, "Failed to create temperature polling task");
        polling_active = false;
    }
}

// Запуск мониторинга протока воды и питания
void sensors_start_flow_power_monitoring(void) {
    if (flow_power_active) return;
    flow_power_active = true;

    portENTER_CRITICAL(&flow_spinlock);
    flow_pulse_counter = 0;
    portEXIT_CRITICAL(&flow_spinlock);
    total_flow_liters = 0.0f;
    
    xTaskCreate(flow_power_task, "flow_power", 4096, NULL, 4, &flow_power_task_handle);
    ESP_LOGI(TAG, "Flow and power monitoring started");
}

// Остановка опроса датчиков температуры
void sensors_stop_polling(void) {
    if (!polling_active) {
        return;
    }
    
    ESP_LOGI(TAG, "Stopping temperature polling");
    polling_active = false;
    
    if (polling_task_handle) {
        vTaskDelay(100 / portTICK_PERIOD_MS);
        vTaskDelete(polling_task_handle);
        polling_task_handle = NULL;
    }
}

// Остановка мониторинга протока воды и питания
void sensors_stop_flow_power_monitoring(void) {
    if (!flow_power_active) {
        return;
    }
    
    ESP_LOGI(TAG, "Stopping flow and power monitoring");
    flow_power_active = false;
    
    if (flow_power_task_handle) {
        vTaskDelay(100 / portTICK_PERIOD_MS);
        vTaskDelete(flow_power_task_handle);
        flow_power_task_handle = NULL;
    }
}

// Сканирование всех датчиков на шине
int sensors_scan_devices(sensor_info_t* devices, int max_devices) {
    onewire_device_iter_handle_t iter = NULL;
    onewire_device_t device;
    esp_err_t search_result;
    int count = 0;
    
    if (bus == NULL) {
        ESP_LOGE(TAG, "OneWire bus not initialized");
        return 0;
    }
    
    if (onewire_new_device_iter(bus, &iter) != ESP_OK) {
        ESP_LOGE(TAG, "Failed to create device iterator");
        return 0;
    }
    
    ESP_LOGI(TAG, "Scanning for DS18B20 devices...");
    
    do {
        search_result = onewire_device_iter_get_next(iter, &device);
        if (search_result == ESP_OK) {
            if ((device.address & 0xFF) == 0x28) {
                if (count < max_devices) {
                    devices[count].address = device.address;
                    devices[count].assigned = false;
                    
                    for (int i = 0; i < 3; i++) {
                        if (assigned_addresses[i] == device.address) {
                            devices[count].assigned = true;
                            if (i == 0) strcpy(devices[count].name, "column");
                            else if (i == 1) strcpy(devices[count].name, "water");
                            else if (i == 2) strcpy(devices[count].name, "cube");
                            break;
                        }
                    }
                    
                    if (!devices[count].assigned) {
                        strcpy(devices[count].name, "unassigned");
                    }
                    
                    ESP_LOGI(TAG, "Found DS18B20[%d]: %016llX (%s)", 
                             count, device.address, devices[count].name);
                    count++;
                }
            } else {
                ESP_LOGW(TAG, "Found non-DS18B20 device: %016llX", device.address);
            }
        }
    } while (search_result != ESP_ERR_NOT_FOUND && count < max_devices);
    
    onewire_del_device_iter(iter);
    
    ESP_LOGI(TAG, "Scan complete, found %d DS18B20 device(s)", count);
    return count;
}

// Назначение датчика на позицию
bool sensors_assign_device(uint64_t address, const char* position) {
    int pos_index = -1;
    
    if (strcmp(position, "column") == 0) {
        pos_index = 0;
    } else if (strcmp(position, "water") == 0) {
        pos_index = 1;
    } else if (strcmp(position, "cube") == 0) {
        pos_index = 2;
    } else {
        ESP_LOGE(TAG, "Invalid position: %s", position);
        return false;
    }
    
    for (int i = 0; i < 3; i++) {
        if (i != pos_index && assigned_addresses[i] == address) {
            ESP_LOGE(TAG, "Address %016llX already assigned to another position", address);
            return false;
        }
    }
    
    assigned_addresses[pos_index] = address;
    ESP_LOGI(TAG, "Assigned address %016llX to %s position", address, position);
    
    sensors_init_detected();
    return true;
}

// Получение информации о назначенных датчиках
void sensors_get_assigned_devices(uint64_t* column, uint64_t* water, uint64_t* cube) {
    if (column) *column = assigned_addresses[0];
    if (water) *water = assigned_addresses[1];
    if (cube) *cube = assigned_addresses[2];
}

// Сохранение назначений датчиков в файл
bool sensors_save_assignments(void) {
    char filepath[] = "/spiffs/sensor_assignments.json";
    
    cJSON* json = cJSON_CreateObject();
    cJSON* assignments = cJSON_CreateObject();
    
    char addr_str[17];
    
    if (assigned_addresses[0] != 0) {
        snprintf(addr_str, sizeof(addr_str), "%016llX", assigned_addresses[0]);
        cJSON_AddStringToObject(assignments, "column", addr_str);
    }
    
    if (assigned_addresses[1] != 0) {
        snprintf(addr_str, sizeof(addr_str), "%016llX", assigned_addresses[1]);
        cJSON_AddStringToObject(assignments, "water", addr_str);
    }
    
    if (assigned_addresses[2] != 0) {
        snprintf(addr_str, sizeof(addr_str), "%016llX", assigned_addresses[2]);
        cJSON_AddStringToObject(assignments, "cube", addr_str);
    }
    
    cJSON_AddItemToObject(json, "assignments", assignments);
    
    char* json_str = cJSON_PrintUnformatted(json);
    if (!json_str) {
        ESP_LOGE(TAG, "Failed to print JSON");
        cJSON_Delete(json);
        return false;
    }
    
    size_t json_str_len = strlen(json_str);
    
    FILE* file = fopen(filepath, "w");
    if (!file) {
        ESP_LOGE(TAG, "Failed to open file %s for writing", filepath);
        free(json_str);
        cJSON_Delete(json);
        return false;
    }
    
    size_t written = fwrite(json_str, 1, json_str_len, file);
    fclose(file);
    
    free(json_str);
    cJSON_Delete(json);
    
    if (written != json_str_len) {
        ESP_LOGE(TAG, "Failed to write all data to file");
        return false;
    }
    
    ESP_LOGI(TAG, "Sensor assignments saved to %s", filepath);
    return true;
}

// Загрузка назначений датчиков из файла
bool sensors_load_assignments(void) {
    char filepath[] = "/spiffs/sensor_assignments.json";
    
    struct stat st;
    if (stat(filepath, &st) != 0) {
        ESP_LOGW(TAG, "Sensor assignments file not found, using defaults");
        return false;
    }
    
    FILE* file = fopen(filepath, "r");
    if (!file) {
        ESP_LOGE(TAG, "Failed to open file %s for reading", filepath);
        return false;
    }
    
    fseek(file, 0, SEEK_END);
    long file_size = ftell(file);
    fseek(file, 0, SEEK_SET);
    
    char* json_str = malloc(file_size + 1);
    if (!json_str) {
        ESP_LOGE(TAG, "Failed to allocate memory for JSON");
        fclose(file);
        return false;
    }
    
    size_t read = fread(json_str, 1, file_size, file);
    fclose(file);
    json_str[read] = '\0';
    
    cJSON* json = cJSON_Parse(json_str);
    free(json_str);
    
    if (!json) {
        ESP_LOGE(TAG, "Failed to parse sensor assignments JSON");
        return false;
    }
    
    cJSON* assignments = cJSON_GetObjectItem(json, "assignments");
    if (assignments) {
        cJSON* item;
        
        if ((item = cJSON_GetObjectItem(assignments, "column"))) {
            assigned_addresses[0] = strtoull(item->valuestring, NULL, 16);
            ESP_LOGI(TAG, "Loaded column assignment: %016llX", assigned_addresses[0]);
        }
        
        if ((item = cJSON_GetObjectItem(assignments, "water"))) {
            assigned_addresses[1] = strtoull(item->valuestring, NULL, 16);
            ESP_LOGI(TAG, "Loaded water assignment: %016llX", assigned_addresses[1]);
        }
        
        if ((item = cJSON_GetObjectItem(assignments, "cube"))) {
            assigned_addresses[2] = strtoull(item->valuestring, NULL, 16);
            ESP_LOGI(TAG, "Loaded cube assignment: %016llX", assigned_addresses[2]);
        }
    }
    
    cJSON_Delete(json);
    return true;
}

static uint64_t error_start_us = 0;
static bool error_active = false;
bool error_grace_period(bool error_present) {
    uint64_t now = esp_timer_get_time();

    if (!error_present) {
        error_active = false;
        error_start_us = 0;
        return false;
    }

    if (!error_active) {
        error_active = true;
        error_start_us = now;
        return false;
    }
    uint64_t elapsed_s = (now - error_start_us) / 1000000ULL;
    return elapsed_s >= 5;
}