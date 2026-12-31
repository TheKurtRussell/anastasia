idf_component_register(
    SRCS "anastasia_main.c" "anastasia_ui.c"
    INCLUDE_DIRS "."
    REQUIRES app_update nvs_flash esp_lcd_touch
)
