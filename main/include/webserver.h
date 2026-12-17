#pragma once
#include "esp_log.h"
#include "esp_err.h"

#include "esp_wifi.h"
#include "esp_event.h"
#include "esp_http_server.h"

#include "config.h"

extern bool water;

void start_webserver(void);
void wifi_init_softap(void);
void stop_webserver(void);