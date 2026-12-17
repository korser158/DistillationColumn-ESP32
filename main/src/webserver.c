#include "webserver.h"
#include "cJSON.h"
#include <string.h>
#include <stdio.h>
#include <sys/stat.h>
#include "settings.h"
#include "sensors.h"
#include "heater2.h"
#include "cJSON.h"
#include "voltage.h"
#include "motor_controller.h"
#include "water_controller.h"
#include "script_engine.h"

static const char *TAG = "WebServer";
static httpd_handle_t server = NULL;

// ==================== ГЛОБАЛЬНЫЕ ПЕРЕМЕННЫЕ (заглушки) ====================

// Состояние программы
static struct {
    bool is_running;
    const char *program;
    const char *stage;
    int timer;
} program_state = {
    .is_running = false,
    .program = NULL,
    .stage = "Ожидание",
    .timer = 0
};

// ==================== ВСПОМОГАТЕЛЬНЫЕ ФУНКЦИИ ====================
// Отправка JSON ответа
static esp_err_t send_json_response(httpd_req_t *req, cJSON *json) {
    char *response = cJSON_PrintUnformatted(json);
    httpd_resp_set_type(req, "application/json");
    httpd_resp_set_hdr(req, "Cache-Control", "no-store, no-cache, must-revalidate");
    httpd_resp_set_hdr(req, "Pragma", "no-cache");
    httpd_resp_set_hdr(req, "Expires", "0");
    
    esp_err_t ret = httpd_resp_send(req, response, strlen(response));
    free(response);
    return ret;
}

// Отправка ошибки
static esp_err_t send_error(httpd_req_t *req, const char *message, int code) {
    cJSON *json = cJSON_CreateObject();
    cJSON_AddStringToObject(json, "error", message);
    cJSON_AddNumberToObject(json, "code", code);
    
    char *response = cJSON_PrintUnformatted(json);
    httpd_resp_set_status(req, code == 400 ? "400 Bad Request" : "500 Internal Server Error");
    httpd_resp_set_type(req, "application/json");
    
    esp_err_t ret = httpd_resp_send(req, response, strlen(response));
    
    free(response);
    cJSON_Delete(json);
    return ret;
}

// ==================== ОБРАБОТЧИКИ API ====================

// 1. GET /api/sensors - данные с датчиков
// Обновляем обработчик GET /api/sensors
static esp_err_t api_sensors_handler(httpd_req_t *req) {
    ESP_LOGI(TAG, "GET /api/sensors");

    const sensor_data_t* sensor_data = sensors_get_data();

    heater_state_t heater_state = heater_get_state();
    
    water_state_t water_state = water_controller_get_state();

    int script_program = script_get_current_program();
    int script_stage = script_get_current_stage();
    const char* script_description = script_get_stage_description();
    int script_delay_remaining = script_get_delay_remaining();

    cJSON *json = cJSON_CreateObject();

    float voltage = sensor_data->power_error ? -127 : heater_state.last_voltage;

    cJSON_AddNumberToObject(json, "voltage", voltage);

    cJSON_AddBoolToObject(json, "heater_1_active", heater_state.active1);
    cJSON_AddBoolToObject(json, "heater_2_active", heater_state.active2);
    cJSON_AddBoolToObject(json, "heater_manual_mode", heater_state.manual_mode);
    cJSON_AddNumberToObject(json, "heater_ms", heater_state.off_delay_ms);

    cJSON_AddNumberToObject(json, "temp_column", sensor_data->temp_column);
    cJSON_AddNumberToObject(json, "temp_cube", sensor_data->temp_cube);
    cJSON_AddNumberToObject(json, "temp_water", sensor_data->temp_water);
    cJSON_AddNumberToObject(json, "temp_cpu", 0);

    cJSON_AddNumberToObject(json, "water_flow", sensor_data->water_flow);

    cJSON_AddNumberToObject(json, "water_status", water_state.status);

    cJSON_AddNumberToObject(json, "total_flow", sensors_get_total_flow());

    cJSON_AddNumberToObject(json, "script_program", script_program);
    cJSON_AddNumberToObject(json, "script_stage", script_stage);
    cJSON_AddStringToObject(json, "script_description", script_description);
    cJSON_AddNumberToObject(json, "script_delay_remaining", script_delay_remaining);

    char *response = cJSON_PrintUnformatted(json);
    httpd_resp_set_type(req, "application/json");
    httpd_resp_send(req, response, strlen(response));

    free(response);
    cJSON_Delete(json);
    
    return ESP_OK;
}

// Обновляем обработчик GET /api/settings/get
static esp_err_t api_settings_get_handler(httpd_req_t *req) {
    ESP_LOGI(TAG, "GET /api/settings/get");

    const settings_data_t* settings = settings_get();

    cJSON *json = cJSON_CreateObject();

    char buffer[64];

    cJSON_AddNumberToObject(json, "program_num", settings->frequent.program_num);
    cJSON_AddNumberToObject(json, "program_stage", settings->frequent.program_stage);

    snprintf(buffer, sizeof(buffer), "%.3f", settings->frequent.program_end_t);
    cJSON_AddStringToObject(json, "program_end_t", buffer);

    cJSON_AddNumberToObject(json, "program_outputs", settings->frequent.program_outputs);


    snprintf(buffer, sizeof(buffer), "%.3f", settings->rare.end_first);
    cJSON_AddStringToObject(json, "end_first", buffer);

    snprintf(buffer, sizeof(buffer), "%.3f", settings->rare.end_second);
    cJSON_AddStringToObject(json, "end_second", buffer);

    snprintf(buffer, sizeof(buffer), "%.3f", settings->rare.end_second_step);
    cJSON_AddStringToObject(json, "end_second_step", buffer);
    
    cJSON_AddNumberToObject(json, "step2_1", settings->rare.step2_1);
    cJSON_AddNumberToObject(json, "step2_2", settings->rare.step2_2);
    cJSON_AddNumberToObject(json, "step2_3", settings->rare.step2_3);
    cJSON_AddNumberToObject(json, "step2_4", settings->rare.step2_4);
    cJSON_AddNumberToObject(json, "step2_5", settings->rare.step2_5);
    cJSON_AddNumberToObject(json, "step2_6", settings->rare.step2_6);
    
    cJSON_AddNumberToObject(json, "tails_step2_1", settings->rare.tails_step2_1);

    cJSON_AddNumberToObject(json, "p1", settings->rare.p1);
    cJSON_AddNumberToObject(json, "p2", settings->rare.p2);
    cJSON_AddNumberToObject(json, "p2t", settings->rare.p2t);
    cJSON_AddNumberToObject(json, "p3", settings->rare.p3);
    snprintf(buffer, sizeof(buffer), "%.3f", settings->rare.v_coef);
    cJSON_AddStringToObject(json, "v_coef", buffer);

    snprintf(buffer, sizeof(buffer), "%.2f", settings->rare.column_temp_threshold);
    cJSON_AddStringToObject(json, "column_temp_threshold", buffer);

    snprintf(buffer, sizeof(buffer), "%.3f", settings->rare.water_flow_threshold);
    cJSON_AddStringToObject(json, "water_flow_threshold", buffer);

    snprintf(buffer, sizeof(buffer), "%.2f", settings->rare.temp_water_high);
    cJSON_AddStringToObject(json, "temp_water_high", buffer);

    snprintf(buffer, sizeof(buffer), "%.2f", settings->rare.temp_water_low);
    cJSON_AddStringToObject(json, "temp_water_low", buffer);

    snprintf(buffer, sizeof(buffer), "%.3f", settings->rare.water_flow_low);
    cJSON_AddStringToObject(json, "water_flow_low", buffer);

    snprintf(buffer, sizeof(buffer), "%.3f", settings->rare.water_flow_high);
    cJSON_AddStringToObject(json, "water_flow_high", buffer);

    cJSON_AddNumberToObject(json, "motor_step_up", settings->rare.motor_step_up);
    cJSON_AddNumberToObject(json, "motor_step_down", settings->rare.motor_step_down);
    cJSON_AddNumberToObject(json, "count_threshold", settings->rare.count_threshold);

    char *response = cJSON_PrintUnformatted(json);
    httpd_resp_set_type(req, "application/json");
    httpd_resp_send(req, response, strlen(response));

    free(response);
    cJSON_Delete(json);
    
    return ESP_OK;
}

// Обновляем обработчик POST /api/settings/set
static esp_err_t api_settings_set_handler(httpd_req_t *req) {
    ESP_LOGI(TAG, "POST /api/settings/set");

    char buf[512];
    int ret = httpd_req_recv(req, buf, sizeof(buf) - 1);
    if (ret <= 0) {
        if (ret == HTTPD_SOCK_ERR_TIMEOUT) {
            httpd_resp_send_408(req);
        }
        return ESP_FAIL;
    }
    buf[ret] = '\0';

    cJSON *json = cJSON_Parse(buf);
    if (!json) {
        const char *error_ptr = cJSON_GetErrorPtr();
        ESP_LOGE(TAG, "JSON parse error: %s", error_ptr ? error_ptr : "unknown");
        
        cJSON *error_response = cJSON_CreateObject();
        cJSON_AddStringToObject(error_response, "error", "Invalid JSON");
        cJSON_AddStringToObject(error_response, "message", error_ptr ? error_ptr : "unknown");
        
        char *error_str = cJSON_PrintUnformatted(error_response);
        httpd_resp_set_status(req, "400 Bad Request");
        httpd_resp_set_type(req, "application/json");
        httpd_resp_send(req, error_str, strlen(error_str));
        
        free(error_str);
        cJSON_Delete(error_response);
        return ESP_FAIL;
    }

    bool success = settings_update_from_json(json);

    cJSON *response = cJSON_CreateObject();
    if (success) {
        cJSON_AddBoolToObject(response, "success", true);
        cJSON_AddStringToObject(response, "message", "Settings updated successfully");
        
        httpd_resp_set_status(req, "200 OK");
        ESP_LOGI(TAG, "Settings updated successfully");
    } else {
        cJSON_AddBoolToObject(response, "success", false);
        cJSON_AddStringToObject(response, "error", "Failed to update settings");
        
        httpd_resp_set_status(req, "500 Internal Server Error");
        ESP_LOGE(TAG, "Failed to update settings");
    }

    char *response_str = cJSON_PrintUnformatted(response);
    httpd_resp_set_type(req, "application/json");
    httpd_resp_send(req, response_str, strlen(response_str));

    cJSON_Delete(json);
    cJSON_Delete(response);
    free(response_str);
    
    return success ? ESP_OK : ESP_FAIL;
}

static esp_err_t api_script_control_handler(httpd_req_t *req) {
    ESP_LOGI(TAG, "POST /api/script/control");
    
    char buf[256];
    int ret = httpd_req_recv(req, buf, sizeof(buf) - 1);
    if (ret <= 0) {
        if (ret == HTTPD_SOCK_ERR_TIMEOUT) {
            httpd_resp_send_408(req);
        }
        return ESP_FAIL;
    }
    buf[ret] = '\0';
    
    ESP_LOGI(TAG, "Получено: %s", buf);
    
    cJSON *json = cJSON_Parse(buf);
    if (!json) {
        return send_error(req, "Invalid JSON", 400);
    }
    
    cJSON *action = cJSON_GetObjectItem(json, "action");
    cJSON *program = cJSON_GetObjectItem(json, "program");
    
    if (!cJSON_IsString(action)) {
        cJSON_Delete(json);
        return send_error(req, "Missing or invalid 'action' field", 400);
    }
    
    const char* action_str = action->valuestring;
    bool success = true;
    const char* message = "OK";
    
    if (strcmp(action_str, "start") == 0) {
        if (program == NULL) {
            success = false;
            message = "Missing 'program' field for start action";
        } else {
            int program_num = 0;
            
            if (cJSON_IsNumber(program)) {
                program_num = program->valueint;
            } else if (cJSON_IsString(program)) {
                program_num = atoi(program->valuestring);
            } else {
                success = false;
                message = "Invalid 'program' field type";
            }
            
            if (success) {
                if (program_num >= 1 && program_num <= 4) {
                    script_start(program_num);
                } else {
                    success = false;
                    message = "Program number must be 1, 2, or 3";
                }
            }
        }
    }

    else if (strcmp(action_str, "stop") == 0) {
        script_stop();
    } 
    else if (strcmp(action_str, "next") == 0) {
        script_next();
    } 
    else if (strcmp(action_str, "prev") == 0) {
        script_prev();
    } 
    else if (strcmp(action_str, "reset_delay") == 0) {
        script_reset_delay();
    }
    else {
        success = false;
        message = "Unknown action";
    }
    
    cJSON_Delete(json);
    
    cJSON *response = cJSON_CreateObject();
    cJSON_AddBoolToObject(response, "success", success);
    cJSON_AddStringToObject(response, "message", message);
    
    return send_json_response(req, response);
}

// 8. POST /api/manual/water - управление водой
static esp_err_t api_manual_water_handler(httpd_req_t *req) {
    ESP_LOGI(TAG, "POST /api/manual/water");
    
    char buf[256];
    int ret = httpd_req_recv(req, buf, sizeof(buf) - 1);
    if (ret <= 0) {
        if (ret == HTTPD_SOCK_ERR_TIMEOUT) {
            httpd_resp_send_408(req);
        }
        return ESP_FAIL;
    }
    buf[ret] = '\0';
    
    cJSON *json = cJSON_Parse(buf);
    if (!json) {
        return send_error(req, "Invalid JSON", 400);
    }
    
    cJSON *manual = cJSON_GetObjectItem(json, "manual");
    if (!cJSON_IsNumber(manual)) {
        cJSON_Delete(json);
        return send_error(req, "Missing or invalid 'manual' field", 400);
    }
    
    bool manual_mode = (manual->valueint != 0);
    
    cJSON_Delete(json);

    esp_err_t err = water_controller_set_manual(manual_mode);
    
    cJSON *response = cJSON_CreateObject();
    if (err == ESP_OK) {
        cJSON_AddBoolToObject(response, "success", true);
        cJSON_AddStringToObject(response, "message", 
            manual_mode ? "Water control set to manual (water ON)" : 
                         "Water control set to auto");
    } else {
        cJSON_AddBoolToObject(response, "success", false);
        cJSON_AddStringToObject(response, "message", "Failed to set water control mode");
    }
    
    return send_json_response(req, response);
}

// 9. POST /api/manual/motor - управление двигателем
static esp_err_t api_manual_motor_handler(httpd_req_t *req) {
    ESP_LOGI(TAG, "POST /api/manual/motor");
    
    char buf[256];
    int ret = httpd_req_recv(req, buf, sizeof(buf) - 1);
    if (ret <= 0) {
        if (ret == HTTPD_SOCK_ERR_TIMEOUT) {
            httpd_resp_send_408(req);
        }
        return ESP_FAIL;
    }
    buf[ret] = '\0';
    
    cJSON *json = cJSON_Parse(buf);
    if (!json) {
        return send_error(req, "Invalid JSON", 400);
    }
    
    cJSON *motor = cJSON_GetObjectItem(json, "motor");
    cJSON *steps = cJSON_GetObjectItem(json, "steps");
    
    if (!cJSON_IsNumber(motor) || !cJSON_IsNumber(steps)) {
        cJSON_Delete(json);
        return send_error(req, "Missing or invalid 'motor' or 'steps' field", 400);
    }
    
    int motor_num = motor->valueint;
    int step_count = steps->valueint;
    
    bool success = motor_move(motor_num, step_count);
    
    cJSON_Delete(json);
    
    cJSON *response = cJSON_CreateObject();
    cJSON_AddBoolToObject(response, "success", true);
    cJSON_AddNumberToObject(response, "motor", motor_num);
    cJSON_AddNumberToObject(response, "steps", step_count);
    
    return send_json_response(req, response);
}

// 10. POST /set_time - установка времени
static esp_err_t set_time_handler(httpd_req_t *req) {
    ESP_LOGI(TAG, "POST /set_time");
    
    char buf[20];
    int ret = httpd_req_recv(req, buf, sizeof(buf)-1);
    if (ret <= 0) return ESP_FAIL;
    buf[ret] = '\0';
    
    httpd_resp_set_status(req, "204 No Content");
    return httpd_resp_send(req, NULL, 0);
}

// GET /api/tools/scan - сканирование датчиков
static esp_err_t api_tools_scan_handler(httpd_req_t *req) {
    ESP_LOGI(TAG, "GET /api/tools/scan");
    
    sensor_info_t devices[8];
    int count = sensors_scan_devices(devices, 8);
    
    cJSON* json = cJSON_CreateObject();
    cJSON* devices_array = cJSON_CreateArray();
    
    for (int i = 0; i < count; i++) {
        cJSON* device_obj = cJSON_CreateObject();
        
        char addr_str[17];
        snprintf(addr_str, sizeof(addr_str), "%016llX", devices[i].address);
        
        cJSON_AddStringToObject(device_obj, "address", addr_str);
        cJSON_AddStringToObject(device_obj, "name", devices[i].name);
        cJSON_AddBoolToObject(device_obj, "assigned", devices[i].assigned);
        
        cJSON_AddItemToArray(devices_array, device_obj);
    }
    
    cJSON_AddItemToObject(json, "devices", devices_array);
    cJSON_AddNumberToObject(json, "count", count);
    
    char* response = cJSON_PrintUnformatted(json);
    httpd_resp_set_type(req, "application/json");
    httpd_resp_send(req, response, strlen(response));
    
    free(response);
    cJSON_Delete(json);
    
    return ESP_OK;
}

// POST /api/tools/assign - назначение датчика
static esp_err_t api_tools_assign_handler(httpd_req_t *req) {
    ESP_LOGI(TAG, "POST /api/tools/assign");
    
    char buf[256];
    int ret = httpd_req_recv(req, buf, sizeof(buf) - 1);
    if (ret <= 0) {
        if (ret == HTTPD_SOCK_ERR_TIMEOUT) httpd_resp_send_408(req);
        return ESP_FAIL;
    }
    buf[ret] = '\0';
    
    cJSON* json = cJSON_Parse(buf);
    if (!json) {
        httpd_resp_send_err(req, HTTPD_400_BAD_REQUEST, "Invalid JSON");
        return ESP_FAIL;
    }
    
    cJSON* address_json = cJSON_GetObjectItem(json, "address");
    cJSON* position_json = cJSON_GetObjectItem(json, "position");
    
    if (!address_json || !position_json || 
        !cJSON_IsString(address_json) || !cJSON_IsString(position_json)) {
        cJSON_Delete(json);
        httpd_resp_send_err(req, HTTPD_400_BAD_REQUEST, "Missing address or position");
        return ESP_FAIL;
    }
    
    uint64_t address = strtoull(address_json->valuestring, NULL, 16);
    const char* position = position_json->valuestring;
    
    bool success = sensors_assign_device(address, position);
    
    if (success) {
        sensors_save_assignments();
    }
    
    cJSON* response = cJSON_CreateObject();
    cJSON_AddBoolToObject(response, "success", success);
    cJSON_AddStringToObject(response, "message", success ? "Device assigned" : "Assignment failed");
    
    char* response_str = cJSON_PrintUnformatted(response);
    httpd_resp_set_type(req, "application/json");
    httpd_resp_send(req, response_str, strlen(response_str));
    
    cJSON_Delete(json);
    cJSON_Delete(response);
    free(response_str);
    
    return ESP_OK;
}

// GET /api/tools/assignments - получение текущих назначений
static esp_err_t api_tools_assignments_handler(httpd_req_t *req) {
    ESP_LOGI(TAG, "GET /api/tools/assignments");
    
    uint64_t column, water, cube;
    sensors_get_assigned_devices(&column, &water, &cube);
    
    cJSON* json = cJSON_CreateObject();
    cJSON* assignments = cJSON_CreateObject();
    
    char addr_str[17];
    
    if (column != 0) {
        snprintf(addr_str, sizeof(addr_str), "%016llX", column);
        cJSON_AddStringToObject(assignments, "column", addr_str);
    }
    
    if (water != 0) {
        snprintf(addr_str, sizeof(addr_str), "%016llX", water);
        cJSON_AddStringToObject(assignments, "water", addr_str);
    }
    
    if (cube != 0) {
        snprintf(addr_str, sizeof(addr_str), "%016llX", cube);
        cJSON_AddStringToObject(assignments, "cube", addr_str);
    }
    
    cJSON_AddItemToObject(json, "assignments", assignments);
    
    char* response = cJSON_PrintUnformatted(json);
    httpd_resp_set_type(req, "application/json");
    httpd_resp_send(req, response, strlen(response));
    
    free(response);
    cJSON_Delete(json);
    
    return ESP_OK;
}

// API для получения состояния нагревателя
static esp_err_t api_heater_status_handler(httpd_req_t *req) {
    ESP_LOGI(TAG, "GET /api/heater/status");
    
    heater_state_t state = heater_get_state();
    
    cJSON *json = cJSON_CreateObject();
    cJSON_AddBoolToObject(json, "heater_1_active", state.active1);
    cJSON_AddBoolToObject(json, "heater_2_active", state.active2);
    cJSON_AddNumberToObject(json, "voltage", 0);
    cJSON_AddBoolToObject(json, "manual_mode", state.manual_mode);
    
    char *response = cJSON_PrintUnformatted(json);
    httpd_resp_set_type(req, "application/json");
    httpd_resp_send(req, response, strlen(response));
    
    free(response);
    cJSON_Delete(json);
    return ESP_OK;
}

// API для установки ручного управления нагревателем
static esp_err_t api_heater_control_handler(httpd_req_t *req) {
    ESP_LOGI(TAG, "POST /api/heater/control");
    
    char content[256];
    int ret = httpd_req_recv(req, content, sizeof(content)-1);
    if (ret <= 0) {
        httpd_resp_send_err(req, HTTPD_500_INTERNAL_SERVER_ERROR, "Failed to receive data");
        return ESP_FAIL;
    }
    content[ret] = '\0';
    
    cJSON *json = cJSON_Parse(content);
    if (!json) {
        httpd_resp_send_err(req, HTTPD_400_BAD_REQUEST, "Invalid JSON");
        return ESP_FAIL;
    }

    cJSON *manual_mode = cJSON_GetObjectItem(json, "manual_mode");
    cJSON *enable_1kw = cJSON_GetObjectItem(json, "enable_1kw");
    cJSON *enable_2kw = cJSON_GetObjectItem(json, "enable_2kw");
    cJSON *off_delay = cJSON_GetObjectItem(json, "off_delay");

    if (manual_mode && cJSON_IsBool(manual_mode)) {
        heater_set_manual_mode(manual_mode->valueint);
        heater_set_manual_control((bool)enable_1kw->valueint, (bool)enable_2kw->valueint, off_delay->valueint);
    }
    
    cJSON_Delete(json);
    
    httpd_resp_set_type(req, "application/json");
    httpd_resp_send(req, "{\"status\":\"ok\"}", -1);
    return ESP_OK;
}

// GET /api/voltage/get - получение текущего коэффициента
static esp_err_t api_voltage_get_handler(httpd_req_t *req) {
    cJSON *root = cJSON_CreateObject();
    settings_data_t* settings = settings_get();

    cJSON_AddNumberToObject(root, "coefficient", settings->rare.v_coef);
    
    char *response = cJSON_PrintUnformatted(root);
    httpd_resp_set_type(req, "application/json");
    httpd_resp_send(req, response, strlen(response));
    
    cJSON_Delete(root);
    free(response);
    
    return ESP_OK;
}

// GET /api/voltage/measure - измерение напряжения с переданным коэффициентом
static esp_err_t api_voltage_measure_handler(httpd_req_t *req) {
    char buf[100];
    float coeff = 1.0f;

    if (httpd_req_get_url_query_str(req, buf, sizeof(buf)) == ESP_OK) {
        char param[32];
        if (httpd_query_key_value(buf, "coeff", param, sizeof(param)) == ESP_OK) {
            coeff = atof(param);
            if (coeff <= 0) coeff = 1.0f;
        }
    }
    
    float raw_value, calibrated_value;
    bool success = voltage_measure_calibrate(coeff, &raw_value, &calibrated_value);
    
    cJSON *root = cJSON_CreateObject();
    
    if (success) {
        cJSON_AddNumberToObject(root, "voltage", calibrated_value);
        cJSON_AddNumberToObject(root, "raw", raw_value);
        cJSON_AddBoolToObject(root, "success", true);
    } else {
        cJSON_AddBoolToObject(root, "success", false);
        cJSON_AddStringToObject(root, "error", "Measurement failed");
    }
    
    char *response = cJSON_PrintUnformatted(root);
    httpd_resp_set_type(req, "application/json");
    httpd_resp_send(req, response, strlen(response));
    
    cJSON_Delete(root);
    free(response);
    
    return ESP_OK;
}

// POST /api/voltage/set - установка коэффициента (заглушка)
static esp_err_t api_voltage_set_handler(httpd_req_t *req) {
    char content[100];
    int ret;

    if ((ret = httpd_req_recv(req, content, sizeof(content) - 1)) <= 0) {
        if (ret == HTTPD_SOCK_ERR_TIMEOUT) {
            httpd_resp_send_408(req);
        }
        return ESP_FAIL;
    }
    content[ret] = '\0';

    cJSON *root = cJSON_Parse(content);
    if (!root) {
        httpd_resp_send_err(req, HTTPD_400_BAD_REQUEST, "Invalid JSON");
        return ESP_FAIL;
    }
    
    cJSON *coeff_json = cJSON_GetObjectItem(root, "coefficient");
    if (!coeff_json || !cJSON_IsNumber(coeff_json)) {
        cJSON_Delete(root);
        httpd_resp_send_err(req, HTTPD_400_BAD_REQUEST, "Missing or invalid coefficient");
        return ESP_FAIL;
    }
    
    float coeff = coeff_json->valuedouble;
    
    cJSON *json1 = cJSON_CreateObject();
    cJSON_AddNumberToObject(json1, "v_coef", coeff);
    settings_update_from_json(json1);
    cJSON_Delete(json1);
    
    cJSON *response_json = cJSON_CreateObject();
    cJSON_AddStringToObject(response_json, "status", "ok");
    cJSON_AddNumberToObject(response_json, "coefficient", coeff);
    
    char *response = cJSON_PrintUnformatted(response_json);
    httpd_resp_set_type(req, "application/json");
    httpd_resp_send(req, response, strlen(response));
    
    cJSON_Delete(root);
    cJSON_Delete(response_json);
    free(response);
    
    return ESP_OK;
}

// ==================== ОБРАБОТЧИК СТАТИЧЕСКИХ ФАЙЛОВ ====================
static esp_err_t index_handler(httpd_req_t *req) {
    const char* headers_to_remove[] = {"If-Modified-Since", "If-None-Match"};
    for (int i = 0; i < sizeof(headers_to_remove)/sizeof(char*); i++) {
        if (httpd_req_get_hdr_value_len(req, headers_to_remove[i]) > 0) {
            httpd_resp_set_hdr(req, headers_to_remove[i], "");
        }
    }

    FILE* file = fopen("/spiffs/web/index.html", "r");
    if (!file) {
        ESP_LOGE(TAG, "Failed to open index.html");
        return httpd_resp_send_404(req);
    }

    httpd_resp_set_type(req, "text/html");
    httpd_resp_set_hdr(req, "Cache-Control", "no-store, no-cache, must-revalidate");
    httpd_resp_set_hdr(req, "Pragma", "no-cache");
    httpd_resp_set_hdr(req, "Expires", "0");
    httpd_resp_set_hdr(req, "Connection", "close");

    char chunk[CHUNK_SIZE];
    size_t read;
    do {
        read = fread(chunk, 1, CHUNK_SIZE, file);
        if (httpd_resp_send_chunk(req, chunk, read) != ESP_OK) {
            fclose(file);
            return ESP_FAIL;
        }
    } while (read == CHUNK_SIZE);

    ESP_LOGI("TASK", "Свободно стека: %d байт", uxTaskGetStackHighWaterMark(NULL) * 4);

    fclose(file);
    return httpd_resp_send_chunk(req, NULL, 0);
}

// ==================== ИНИЦИАЛИЗАЦИЯ ВЕБ-СЕРВЕРА ====================
void start_webserver(void) {
    httpd_config_t config = HTTPD_DEFAULT_CONFIG();
    config.max_uri_handlers = 20;
    config.stack_size = 8192;
    config.server_port = 80;
    config.recv_wait_timeout = 5;
    config.send_wait_timeout = 5;
    
    ESP_LOGI(TAG, "Starting web server on port %d", config.server_port);
    
    if (httpd_start(&server, &config) != ESP_OK) {
        ESP_LOGE(TAG, "Failed to start web server");
        return;
    }

    httpd_uri_t api_sensors = {
        .uri = "/api/sensors",
        .method = HTTP_GET,
        .handler = api_sensors_handler,
        .user_ctx = NULL
    };
    httpd_register_uri_handler(server, &api_sensors);
    
    httpd_uri_t api_settings_get = {
        .uri = "/api/settings/get",
        .method = HTTP_GET,
        .handler = api_settings_get_handler,
        .user_ctx = NULL
    };
    httpd_register_uri_handler(server, &api_settings_get);
    
    httpd_uri_t api_settings_set = {
        .uri = "/api/settings/set",
        .method = HTTP_POST,
        .handler = api_settings_set_handler,
        .user_ctx = NULL
    };
    httpd_register_uri_handler(server, &api_settings_set);

    httpd_uri_t api_program_control = {
        .uri = "/api/script/control",
        .method = HTTP_POST,
        .handler = api_script_control_handler,
        .user_ctx = NULL
    };
    httpd_register_uri_handler(server, &api_program_control);
    
    httpd_uri_t api_manual_water = {
        .uri = "/api/manual/water",
        .method = HTTP_POST,
        .handler = api_manual_water_handler,
        .user_ctx = NULL
    };
    httpd_register_uri_handler(server, &api_manual_water);
    
    httpd_uri_t api_manual_motor = {
        .uri = "/api/manual/motor",
        .method = HTTP_POST,
        .handler = api_manual_motor_handler,
        .user_ctx = NULL
    };
    httpd_register_uri_handler(server, &api_manual_motor);

    httpd_uri_t set_time_uri = {
        .uri = "/set_time",
        .method = HTTP_POST,
        .handler = set_time_handler,
        .user_ctx = NULL
    };
    httpd_register_uri_handler(server, &set_time_uri);

    httpd_uri_t heater_status = {
        .uri = "/api/heater/status",
        .method = HTTP_GET,
        .handler = api_heater_status_handler,
        .user_ctx = NULL
    };
    httpd_register_uri_handler(server, &heater_status);

    httpd_uri_t heater_control = {
        .uri = "/api/heater/control",
        .method = HTTP_POST,
        .handler = api_heater_control_handler,
        .user_ctx = NULL
    };
    httpd_register_uri_handler(server, &heater_control);

     // GET /api/voltage/get
    httpd_uri_t voltage_get = {
        .uri       = "/api/voltage/get",
        .method    = HTTP_GET,
        .handler   = api_voltage_get_handler,
        .user_ctx  = NULL
    };
    httpd_register_uri_handler(server, &voltage_get);
    
    // GET /api/voltage/measure
    httpd_uri_t voltage_measure = {
        .uri       = "/api/voltage/measure",
        .method    = HTTP_GET,
        .handler   = api_voltage_measure_handler,
        .user_ctx  = NULL
    };
    httpd_register_uri_handler(server, &voltage_measure);
    
    // POST /api/voltage/set
    httpd_uri_t voltage_set = {
        .uri       = "/api/voltage/set",
        .method    = HTTP_POST,
        .handler   = api_voltage_set_handler,
        .user_ctx  = NULL
    };
    httpd_register_uri_handler(server, &voltage_set);
    
    httpd_uri_t index_uri = { 
        .uri = "/", 
        .method = HTTP_GET, 
        .handler = index_handler };
    httpd_register_uri_handler(server, &index_uri);

    // Добавляем обработчики для инструментов
    httpd_uri_t api_tools_scan = {
        .uri = "/api/tools/scan",
        .method = HTTP_GET,
        .handler = api_tools_scan_handler,
        .user_ctx = NULL
    };
    httpd_register_uri_handler(server, &api_tools_scan);
    
    httpd_uri_t api_tools_assign = {
        .uri = "/api/tools/assign",
        .method = HTTP_POST,
        .handler = api_tools_assign_handler,
        .user_ctx = NULL
    };
    httpd_register_uri_handler(server, &api_tools_assign);
    
    httpd_uri_t api_tools_assignments = {
        .uri = "/api/tools/assignments",
        .method = HTTP_GET,
        .handler = api_tools_assignments_handler,
        .user_ctx = NULL
    };
    httpd_register_uri_handler(server, &api_tools_assignments);
    
    ESP_LOGI(TAG, "Web server started successfully");
}

void stop_webserver(void) {
    if (server) {
        httpd_stop(server);
        server = NULL;
        ESP_LOGI(TAG, "Web server stopped");
    }
}

// ==================== ИНИЦИАЛИЗАЦИЯ Wi-Fi ====================
void wifi_init_softap(void) {
    ESP_LOGI(TAG, "Initializing Wi-Fi AP...");
    
    esp_netif_init();
    esp_event_loop_create_default();
    esp_netif_create_default_wifi_ap();
    
    wifi_init_config_t cfg = WIFI_INIT_CONFIG_DEFAULT();
    ESP_ERROR_CHECK(esp_wifi_init(&cfg));
    
    wifi_config_t wifi_config = {
        .ap = {
            .ssid = WIFI_SSID,
            .password = WIFI_PASS,
            .max_connection = MAX_CONN,
            .authmode = WIFI_AUTH_WPA2_PSK,
            .pmf_cfg = {
                .capable = false,
                .required = false
            },
        }
    };

    ESP_ERROR_CHECK(esp_wifi_set_mode(WIFI_MODE_AP));
    ESP_ERROR_CHECK(esp_wifi_set_config(WIFI_IF_AP, &wifi_config));
    ESP_ERROR_CHECK(esp_wifi_start());
    
    ESP_LOGI(TAG, "Wi-Fi AP started. SSID: %s, Password: %s", WIFI_SSID, WIFI_PASS);
}