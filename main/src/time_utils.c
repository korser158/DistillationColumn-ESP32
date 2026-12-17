#include "time_utils.h"

uint64_t time_offset = 0;

void time_init() {
    setenv("TZ", "MSK-3", 1);
    tzset();
}

void set_time(uint64_t server_us) {
    time_offset = (server_us * 1000) - esp_timer_get_time();
}

const char* get_formatted_time() {
    static char buf[40];
    if (!time_offset) return "()";
    uint64_t current_ms = (time_offset + esp_timer_get_time()) / 1000;

    struct timeval tv = {
        .tv_sec = current_ms / 1000,
        .tv_usec = (current_ms % 1000) * 1000
    };
    
    struct tm *tm = localtime(&tv.tv_sec);
    if (!tm) return "()";
    
    snprintf(buf, sizeof(buf), "(%02d.%02d.%04d %02d:%02d:%02d)",
        tm->tm_mday,
        tm->tm_mon + 1,
        tm->tm_year + 1900,
        tm->tm_hour,
        tm->tm_min,
        tm->tm_sec
    );
    
    return buf;
}