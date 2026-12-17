idf_component_register(
    SRCS 
        "main.c"
        "src/time_utils.c"
        "src/webserver.c"
        "src/cJSON.c"
        "src/settings.c"
        "src/sensors.c"
        "src/heater2.c"
        "src/voltage.c"
        "src/motor_controller.c"
        "src/water_controller.c"
        "src/script_engine.c"
        "src/led_blink.c"
    INCLUDE_DIRS
        "include"
        "."
)

spiffs_create_partition_image(storage ../components/files FLASH_IN_PROJECT)