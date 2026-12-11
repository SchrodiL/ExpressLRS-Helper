idf_component_register(SRCS
                            "main.c"
                            "crsf_driver.c"
                            "crsf_params.c"
                            "halfduplex_uart.c"
                            "ota_wifi.c"
                            "v2/v2_main.c"
                            "v2/v2_anim.c"
                            "v2/v2_assets.c"
                            "v2/v2_display.c"
                            "v2/v2_font.c"
                            "v2/v2_image.c"
                            "v2/v2_theme.c"
                            "v2/v2_key.c"
                            "v2/v2_ui.c"
                            "v2/qrcodegen.c"
                        INCLUDE_DIRS "." "v2"
                        PRIV_REQUIRES nvs_flash esp_timer esp_driver_gpio esp_driver_spi
                                     esp_driver_uart esp_adc esp_lcd
                                     esp_wifi esp_netif esp_event esp_http_server app_update
                        EMBED_FILES "ota_page.html" "rog.otf")

target_compile_definitions(${COMPONENT_LIB} PUBLIC BOARD_V2=1)
