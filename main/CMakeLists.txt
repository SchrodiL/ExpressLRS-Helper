option(CRSF2_TELEMETRY_TEST "Build the CRSF2 (PL18 Ultra) virtual telemetry test firmware" OFF)
set(extra_srcs)
if(CRSF2_TELEMETRY_TEST)
    list(APPEND extra_srcs "v2/v2_crsf2_test.c")
endif()

idf_component_register(SRCS
                            "main.c"
                            "log_gate.c"
                            "crsf_driver.c"
                            "crsf_params.c"
                            "halfduplex_uart.c"
                            "ota_wifi.c"
                            "v2/v2_main.c"
                            "v2/v2_display.c"
                            "v2/v2_key.c"
                            "v2/v2_ui.c"
                            "v2/qrcodegen.c"
                            ${extra_srcs}
                        INCLUDE_DIRS "." "v2"
                        PRIV_REQUIRES nvs_flash esp_timer esp_driver_gpio esp_driver_spi
                                     esp_driver_uart esp_adc esp_lcd
                                     esp_wifi esp_netif esp_event esp_http_server app_update
                                     esp_driver_usb_serial_jtag
                        EMBED_FILES "ota_page.html" "rog.otf")

target_compile_definitions(${COMPONENT_LIB} PUBLIC BOARD_V2=1)
if(CRSF2_TELEMETRY_TEST)
    target_compile_definitions(${COMPONENT_LIB} PRIVATE V2_CRSF2_TELEMETRY_TEST=1)
endif()
