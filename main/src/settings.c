#include "settings.h"
#include <stdio.h>
#include <string.h>
#include <esp_log.h>
#include <esp_spiffs.h>
#include <nvs_flash.h>
#include <nvs.h>
#include <sys/stat.h>
#include <math.h>
#include "script_engine.h"

static const char* TAG = "Settings";

static settings_data_t current_settings;
static bool settings_loaded = false;
static bool spiffs_mounted = false;

static const frequent_settings_t default_frequent = {
    .program_num = 0,
    .program_stage = 0,
    .program_end_t = 0.0,
    .program_outputs = 0
};

static const rare_settings_t default_rare = {
    .end_first = 99.1,
    .end_second = 98.0,
    .end_second_step = 97.2,
    
    .step2_1 = 700,
    .step2_2 = -625,
    .step2_3 = -380,
    .step2_4 = 80,
    .step2_5 = -540,
    .step2_6 = 500,
    
    .tails_step2_1 = -545,

    .p1 = 2000,
    .p2 = 667,
    .p2t = 862,
    .p3 = 667,

    .v_coef = 165,

    .column_temp_threshold = 65.0f,
    .water_flow_threshold = 0.02f,
    .temp_water_high = 32.0f,
    .temp_water_low = 28.0f,
    .water_flow_low = 0.3f,
    .water_flow_high = 0.55f,
    .motor_step_up = 100,
    .motor_step_down = -50,
    .count_threshold = 10
};

// ==================== SPIFFS ИНИЦИАЛИЗАЦИЯ ====================
static bool init_spiffs(void) {
    if (spiffs_mounted) {
        return true;
    }
    
    ESP_LOGI(TAG, "Initializing SPIFFS");
    
    esp_vfs_spiffs_conf_t conf = {
        .base_path = "/spiffs",
        .partition_label = NULL,
        .max_files = 10,
        .format_if_mount_failed = false
    };
    
    esp_err_t ret = esp_vfs_spiffs_register(&conf);
    
    if (ret != ESP_OK) {
        if (ret == ESP_FAIL) {
            ESP_LOGE(TAG, "Failed to mount or format filesystem");
        } else if (ret == ESP_ERR_NOT_FOUND) {
            ESP_LOGE(TAG, "Failed to find SPIFFS partition");
        } else {
            ESP_LOGE(TAG, "Failed to initialize SPIFFS (%s)", esp_err_to_name(ret));
        }
        return false;
    }
    
    size_t total = 0, used = 0;
    ret = esp_spiffs_info(NULL, &total, &used);
    if (ret != ESP_OK) {
        ESP_LOGE(TAG, "Failed to get SPIFFS partition information (%s)", esp_err_to_name(ret));
    } else {
        ESP_LOGI(TAG, "SPIFFS partition size: total: %d, used: %d", total, used);
    }
    
    spiffs_mounted = true;
    return true;
}

// ==================== NVS ФУНКЦИИ ====================
bool nvs_save_frequent(const frequent_settings_t* settings) {
    nvs_handle_t nvs_handle;
    esp_err_t err;

    err = nvs_open("frequent", NVS_READWRITE, &nvs_handle);
    if (err != ESP_OK) {
        ESP_LOGE(TAG, "Failed to open NVS: %s", esp_err_to_name(err));
        return false;
    }

    err = nvs_set_i32(nvs_handle, "prg_num", settings->program_num);
    if (err != ESP_OK) {
        ESP_LOGE(TAG, "Failed to save program_num: %s", esp_err_to_name(err));
        nvs_close(nvs_handle);
        return false;
    }
    
    err = nvs_set_i32(nvs_handle, "prg_stage", settings->program_stage);
    if (err != ESP_OK) {
        ESP_LOGE(TAG, "Failed to save program_stage: %s", esp_err_to_name(err));
        nvs_close(nvs_handle);
        return false;
    }

    int32_t program_end_t_scaled = (int32_t)(settings->program_end_t * 1000.0f);
    err = nvs_set_i32(nvs_handle, "end_t", program_end_t_scaled);
    if (err != ESP_OK) {
        ESP_LOGE(TAG, "Failed to save program_end_t: %s", esp_err_to_name(err));
        nvs_close(nvs_handle);
        return false;
    }
    
    err = nvs_set_i32(nvs_handle, "outputs", settings->program_outputs);
    if (err != ESP_OK) {
        ESP_LOGE(TAG, "Failed to save program_outputs: %s", esp_err_to_name(err));
        nvs_close(nvs_handle);
        return false;
    }

    err = nvs_commit(nvs_handle);
    if (err != ESP_OK) {
        ESP_LOGE(TAG, "Failed to commit NVS: %s", esp_err_to_name(err));
        nvs_close(nvs_handle);
        return false;
    }
    
    nvs_close(nvs_handle);
    ESP_LOGI(TAG, "Frequent settings saved to NVS");
    return true;
}

bool nvs_load_frequent(frequent_settings_t* settings) {
    nvs_handle_t nvs_handle;
    esp_err_t err;

    err = nvs_open("frequent", NVS_READONLY, &nvs_handle);
    if (err != ESP_OK) {
        ESP_LOGW(TAG, "NVS not found or error opening: %s", esp_err_to_name(err));
        return false;
    }

    err = nvs_get_i32(nvs_handle, "prg_num", &settings->program_num);
    if (err != ESP_OK) {
        ESP_LOGE(TAG, "Failed to load program_num: %s", esp_err_to_name(err));
        nvs_close(nvs_handle);
        return false;
    }
    
    err = nvs_get_i32(nvs_handle, "prg_stage", &settings->program_stage);
    if (err != ESP_OK) {
        ESP_LOGE(TAG, "Failed to load program_stage: %s", esp_err_to_name(err));
        nvs_close(nvs_handle);
        return false;
    }
    
    int32_t program_end_t_scaled;
    err = nvs_get_i32(nvs_handle, "end_t", &program_end_t_scaled);
    if (err != ESP_OK) {
        ESP_LOGE(TAG, "Failed to load program_end_t: %s", esp_err_to_name(err));
        nvs_close(nvs_handle);
        return false;
    }
    settings->program_end_t = program_end_t_scaled / 1000.0f;
    
    err = nvs_get_i32(nvs_handle, "outputs", &settings->program_outputs);
    if (err != ESP_OK) {
        ESP_LOGE(TAG, "Failed to load program_outputs: %s", esp_err_to_name(err));
        nvs_close(nvs_handle);
        return false;
    }
    
    nvs_close(nvs_handle);
    ESP_LOGI(TAG, "Frequent settings loaded from NVS");
    return true;
}

bool nvs_clear_frequent(void) {
    nvs_handle_t nvs_handle;
    esp_err_t err;
    
    err = nvs_open("frequent", NVS_READWRITE, &nvs_handle);
    if (err != ESP_OK) {
        ESP_LOGE(TAG, "Failed to open NVS for clearing: %s", esp_err_to_name(err));
        return false;
    }
    
    err = nvs_erase_all(nvs_handle);
    if (err != ESP_OK) {
        ESP_LOGE(TAG, "Failed to erase NVS: %s", esp_err_to_name(err));
        nvs_close(nvs_handle);
        return false;
    }
    
    err = nvs_commit(nvs_handle);
    if (err != ESP_OK) {
        ESP_LOGE(TAG, "Failed to commit NVS after clearing: %s", esp_err_to_name(err));
        nvs_close(nvs_handle);
        return false;
    }
    
    nvs_close(nvs_handle);
    ESP_LOGI(TAG, "NVS frequent settings cleared");
    return true;
}

// ==================== ФАЙЛОВЫЕ ФУНКЦИИ ====================
bool file_save_rare(const rare_settings_t* settings) {
    char filepath[] = "/spiffs/settings_rare.json";
    cJSON* json = cJSON_CreateObject();
    
    if (!json) {
        ESP_LOGE(TAG, "Failed to create JSON object");
        return false;
    }

    cJSON_AddNumberToObject(json, "end_first", round(settings->end_first* 1000.0) / 1000.0);
    cJSON_AddNumberToObject(json, "end_second", round(settings->end_second* 1000.0) / 1000.0);
    cJSON_AddNumberToObject(json, "end_second_step", round(settings->end_second_step* 1000.0) / 1000.0);
    
    cJSON_AddNumberToObject(json, "step2_1", settings->step2_1);
    cJSON_AddNumberToObject(json, "step2_2", settings->step2_2);
    cJSON_AddNumberToObject(json, "step2_3", settings->step2_3);
    cJSON_AddNumberToObject(json, "step2_4", settings->step2_4);
    cJSON_AddNumberToObject(json, "step2_5", settings->step2_5);
    cJSON_AddNumberToObject(json, "step2_6", settings->step2_6);
    
    cJSON_AddNumberToObject(json, "tails_step2_1", settings->tails_step2_1);

    cJSON_AddNumberToObject(json, "p1", settings->p1);
    cJSON_AddNumberToObject(json, "p2", settings->p2);
    cJSON_AddNumberToObject(json, "p2t", settings->p2t);
    cJSON_AddNumberToObject(json, "p3", settings->p3);

    cJSON_AddNumberToObject(json, "v_coef", round(settings->v_coef* 1000.0) / 1000.0);

    cJSON_AddNumberToObject(json, "column_temp_threshold", round(settings->column_temp_threshold * 1000.0) / 1000.0); 
    cJSON_AddNumberToObject(json, "water_flow_threshold", round(settings->water_flow_threshold * 1000.0) / 1000.0);
    cJSON_AddNumberToObject(json, "temp_water_high", round(settings->temp_water_high * 1000.0) / 1000.0);
    cJSON_AddNumberToObject(json, "temp_water_low", round(settings->temp_water_low * 1000.0) / 1000.0);
    cJSON_AddNumberToObject(json, "water_flow_low", round(settings->water_flow_low * 1000.0) / 1000.0);
    cJSON_AddNumberToObject(json, "water_flow_high", round(settings->water_flow_high * 1000.0) / 1000.0);
    cJSON_AddNumberToObject(json, "motor_step_up", settings->motor_step_up);
    cJSON_AddNumberToObject(json, "motor_step_down", settings->motor_step_down);
    cJSON_AddNumberToObject(json, "count_threshold", settings->count_threshold);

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
    
    ESP_LOGI(TAG, "Rare settings saved to %s", filepath);
    return true;
}

bool file_load_rare(rare_settings_t* settings) {
    char filepath[] = "/spiffs/settings_rare.json";

    struct stat st;
    if (stat(filepath, &st) != 0) {
        ESP_LOGW(TAG, "File %s does not exist", filepath);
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
    
    if (file_size <= 0) {
        ESP_LOGE(TAG, "File %s is empty", filepath);
        fclose(file);
        return false;
    }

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
        const char* error_ptr = cJSON_GetErrorPtr();
        if (error_ptr != NULL) {
            ESP_LOGE(TAG, "JSON parse error: %s", error_ptr);
        }
        return false;
    }

    cJSON* item;
    
    if ((item = cJSON_GetObjectItem(json, "end_first"))) settings->end_first = item->valuedouble;
    if ((item = cJSON_GetObjectItem(json, "end_second"))) settings->end_second = item->valuedouble;
    if ((item = cJSON_GetObjectItem(json, "end_second_step"))) settings->end_second_step = item->valuedouble;
    
    if ((item = cJSON_GetObjectItem(json, "step2_1"))) settings->step2_1 = item->valueint;
    if ((item = cJSON_GetObjectItem(json, "step2_2"))) settings->step2_2 = item->valueint;
    if ((item = cJSON_GetObjectItem(json, "step2_3"))) settings->step2_3 = item->valueint;
    if ((item = cJSON_GetObjectItem(json, "step2_4"))) settings->step2_4 = item->valueint;
    if ((item = cJSON_GetObjectItem(json, "step2_5"))) settings->step2_5 = item->valueint;
    if ((item = cJSON_GetObjectItem(json, "step2_6"))) settings->step2_6 = item->valueint;
    
    if ((item = cJSON_GetObjectItem(json, "tails_step2_1"))) settings->tails_step2_1 = item->valueint;

    if ((item = cJSON_GetObjectItem(json, "p1"))) settings->p1 = item->valueint;
    if ((item = cJSON_GetObjectItem(json, "p2"))) settings->p2 = item->valueint;
    if ((item = cJSON_GetObjectItem(json, "p2t"))) settings->p2t = item->valueint;
    if ((item = cJSON_GetObjectItem(json, "p3"))) settings->p3 = item->valueint;

    if ((item = cJSON_GetObjectItem(json, "v_coef"))) settings->v_coef = item->valuedouble;

    if ((item = cJSON_GetObjectItem(json, "column_temp_threshold"))) settings->column_temp_threshold = item->valuedouble;
    if ((item = cJSON_GetObjectItem(json, "water_flow_threshold"))) settings->water_flow_threshold = item->valuedouble;
    if ((item = cJSON_GetObjectItem(json, "temp_water_high"))) settings->temp_water_high = item->valuedouble;
    if ((item = cJSON_GetObjectItem(json, "temp_water_low"))) settings->temp_water_low = item->valuedouble;
    if ((item = cJSON_GetObjectItem(json, "water_flow_low"))) settings->water_flow_low = item->valuedouble;
    if ((item = cJSON_GetObjectItem(json, "water_flow_high"))) settings->water_flow_high = item->valuedouble;
    if ((item = cJSON_GetObjectItem(json, "motor_step_up"))) settings->motor_step_up = item->valueint;
    if ((item = cJSON_GetObjectItem(json, "motor_step_down"))) settings->motor_step_down = item->valueint;
    if ((item = cJSON_GetObjectItem(json, "count_threshold"))) settings->count_threshold = item->valueint;
    
    cJSON_Delete(json);
    ESP_LOGI(TAG, "Rare settings loaded from %s", filepath);
    return true;
}

bool file_create_default_rare(void) {
    ESP_LOGI(TAG, "Creating default rare settings file");
    return file_save_rare(&default_rare);
}

// ==================== ОСНОВНЫЕ ФУНКЦИИ ====================
void settings_init(void) {
    ESP_LOGI(TAG, "Initializing settings module");

    if (!init_spiffs()) {
        ESP_LOGE(TAG, "Failed to initialize SPIFFS");
        return;
    }

    esp_err_t ret = nvs_flash_init();
    if (ret == ESP_ERR_NVS_NO_FREE_PAGES || ret == ESP_ERR_NVS_NEW_VERSION_FOUND) {
        ESP_LOGW(TAG, "NVS needs to be erased, erasing...");
        ESP_ERROR_CHECK(nvs_flash_erase());
        ret = nvs_flash_init();
    }
    ESP_ERROR_CHECK(ret);

    if (nvs_load_frequent(&current_settings.frequent)) {
        ESP_LOGI(TAG, "Frequent settings loaded from NVS");
    } else {
        current_settings.frequent = default_frequent;
        ESP_LOGW(TAG, "Using default frequent settings (0)");
        if (!nvs_save_frequent(&current_settings.frequent)) {
            ESP_LOGE(TAG, "Failed to save default frequent settings to NVS");
        }
    }

    if (file_load_rare(&current_settings.rare)) {
        ESP_LOGI(TAG, "Rare settings loaded from file");
    } else {

        ESP_LOGW(TAG, "Rare settings file not found, creating default...");
        if (file_create_default_rare()) {
            if (file_load_rare(&current_settings.rare)) {
                ESP_LOGI(TAG, "Default rare settings loaded");
            } else {
                ESP_LOGE(TAG, "Failed to load even default rare settings");
                current_settings.rare = default_rare;
            }
        } else {
            ESP_LOGE(TAG, "Failed to create default rare settings file");
            current_settings.rare = default_rare;
        }
    }
    
    settings_loaded = true;
    ESP_LOGI(TAG, "Settings module initialized successfully");
}

const settings_data_t* settings_get(void) {
    if (!settings_loaded) {
        ESP_LOGW(TAG, "Settings not loaded, initializing...");
        settings_init();
    }
    return &current_settings;
}

bool settings_update_from_json(cJSON* json) {
    if (!json) {
        ESP_LOGE(TAG, "Invalid JSON pointer");
        return false;
    }
    
    bool frequent_changed = false;
    bool rare_changed = false;
    
    frequent_settings_t new_frequent = current_settings.frequent;
    rare_settings_t new_rare = current_settings.rare;
    
    cJSON* item;

    if ((item = cJSON_GetObjectItem(json, "program_num"))) {
        new_frequent.program_num = item->valueint;
        frequent_changed = true;
    }
    if ((item = cJSON_GetObjectItem(json, "program_stage"))) {
        new_frequent.program_stage = item->valueint;
        frequent_changed = true;
    }
    if ((item = cJSON_GetObjectItem(json, "program_end_t"))) {
        new_frequent.program_end_t = item->valuedouble;
        frequent_changed = true;
    }
    if ((item = cJSON_GetObjectItem(json, "program_outputs"))) {
        new_frequent.program_outputs = item->valueint;
        frequent_changed = true;
    }

    if ((item = cJSON_GetObjectItem(json, "end_first"))) {
        new_rare.end_first = item->valuedouble;
        rare_changed = true;
    }
    if ((item = cJSON_GetObjectItem(json, "end_second"))) {
        new_rare.end_second = item->valuedouble;
        rare_changed = true;
    }
    if ((item = cJSON_GetObjectItem(json, "end_second_step"))) {
        new_rare.end_second_step = item->valuedouble;
        rare_changed = true;
    }
    
    if ((item = cJSON_GetObjectItem(json, "step2_1"))) {
        new_rare.step2_1 = item->valueint;
        rare_changed = true;
    }
    if ((item = cJSON_GetObjectItem(json, "step2_2"))) {
        new_rare.step2_2 = item->valueint;
        rare_changed = true;
    }
    if ((item = cJSON_GetObjectItem(json, "step2_3"))) {
        new_rare.step2_3 = item->valueint;
        rare_changed = true;
    }
    if ((item = cJSON_GetObjectItem(json, "step2_4"))) {
        new_rare.step2_4 = item->valueint;
        rare_changed = true;
    }
    if ((item = cJSON_GetObjectItem(json, "step2_5"))) {
        new_rare.step2_5 = item->valueint;
        rare_changed = true;
    }
    if ((item = cJSON_GetObjectItem(json, "step2_6"))) {
        new_rare.step2_6 = item->valueint;
        rare_changed = true;
    }
    
    if ((item = cJSON_GetObjectItem(json, "tails_step2_1"))) {
        new_rare.tails_step2_1 = item->valueint;
        rare_changed = true;
    }

    if ((item = cJSON_GetObjectItem(json, "p1"))) {
        new_rare.p1 = item->valueint;
        rare_changed = true;
    }
    if ((item = cJSON_GetObjectItem(json, "p2"))) {
        new_rare.p2 = item->valueint;
        rare_changed = true;
    }
    if ((item = cJSON_GetObjectItem(json, "p2t"))) {
        new_rare.p2t = item->valueint;
        rare_changed = true;
    }
    if ((item = cJSON_GetObjectItem(json, "p3"))) {
        new_rare.p3 = item->valueint;
        rare_changed = true;
    }

    if ((item = cJSON_GetObjectItem(json, "v_coef"))) {
        new_rare.v_coef = item->valuedouble;
        rare_changed = true;
    }
    if ((item = cJSON_GetObjectItem(json, "column_temp_threshold"))) {
        new_rare.column_temp_threshold = item->valuedouble;
        rare_changed = true;
    }
    if ((item = cJSON_GetObjectItem(json, "water_flow_threshold"))) {
        new_rare.water_flow_threshold = item->valuedouble;
        rare_changed = true;
    }
    if ((item = cJSON_GetObjectItem(json, "temp_water_high"))) {
        new_rare.temp_water_high = item->valuedouble;
        rare_changed = true;
    }
    if ((item = cJSON_GetObjectItem(json, "temp_water_low"))) {
        new_rare.temp_water_low = item->valuedouble;
        rare_changed = true;
    }
    if ((item = cJSON_GetObjectItem(json, "water_flow_low"))) {
        new_rare.water_flow_low = item->valuedouble;
        rare_changed = true;
    }
    if ((item = cJSON_GetObjectItem(json, "water_flow_high"))) {
        new_rare.water_flow_high = item->valuedouble;
        rare_changed = true;
    }
    if ((item = cJSON_GetObjectItem(json, "motor_step_up"))) {
        new_rare.motor_step_up = item->valueint;
        rare_changed = true;
    }
    if ((item = cJSON_GetObjectItem(json, "motor_step_down"))) {
        new_rare.motor_step_down = item->valueint;
        rare_changed = true;
    }
    if ((item = cJSON_GetObjectItem(json, "count_threshold"))) {
        new_rare.count_threshold = item->valueint;
        rare_changed = true;
    }

    bool success = true;
    
    if (frequent_changed) {
        if (nvs_save_frequent(&new_frequent)) {
            current_settings.frequent = new_frequent;
            ESP_LOGI(TAG, "Frequent settings updated");
        } else {
            success = false;
            ESP_LOGE(TAG, "Failed to save frequent settings to NVS");
        }
    }
    
    if (rare_changed) {
        if (file_save_rare(&new_rare)) {
            current_settings.rare = new_rare;
            ESP_LOGI(TAG, "Rare settings updated");
        } else {
            success = false;
            ESP_LOGE(TAG, "Failed to save rare settings to file");
        }
    }
    
    if (!frequent_changed && !rare_changed) {
        ESP_LOGW(TAG, "No settings changed in JSON update");
    }

    restore_from_settings();
    
    return success;
}

bool settings_save_all(void) {
    bool success = true;

    if (!nvs_save_frequent(&current_settings.frequent)) {
        ESP_LOGE(TAG, "Failed to save frequent settings to NVS");
        success = false;
    }

    if (!file_save_rare(&current_settings.rare)) {
        ESP_LOGE(TAG, "Failed to save rare settings to file");
        success = false;
    }
    
    if (success) {
        ESP_LOGI(TAG, "All settings saved successfully");
    }
    
    return success;
}