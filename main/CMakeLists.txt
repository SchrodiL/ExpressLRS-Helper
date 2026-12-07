idf_component_register(SRCS
                            "main.c"
                            "crsf_driver.c"
                            "crsf_params.c"
                            "halfduplex_uart.c"
                            "v2/v2_main.c"
                            "v2/v2_display.c"
                            "v2/v2_key.c"
                            "v2/v2_ui.c"
                            "v2/qrcodegen.c"
                        INCLUDE_DIRS "." "v2"
                        PRIV_REQUIRES nvs_flash esp_timer esp_driver_gpio esp_driver_spi
                                     esp_driver_uart esp_adc esp_lcd)

target_compile_definitions(${COMPONENT_LIB} PUBLIC BOARD_V2=1)
