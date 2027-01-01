idf_component_register(SRCS
                            "main.c"
                            "log_gate.c"
                            "crsf_driver.c"
                            "crsf_params.c"
                            "module_family.c"
                            "module_link.c"
                            "module_command.c"
                            "ble_protocol.c"
                            "fc_msp.c"
                            "ble_app.c"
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
                            "v2/v2_radio_link.c"
                            "v2/v2_bridge.c"
                            "v2/v2_ui.c"
                            "v2/qrcodegen.c"
                        INCLUDE_DIRS "." "v2"
                        PRIV_REQUIRES nvs_flash esp_timer esp_driver_gpio esp_driver_spi
                                     esp_driver_uart esp_driver_rmt esp_adc esp_lcd
                                     esp_wifi esp_netif esp_event esp_http_server app_update
                                     esp_driver_usb_serial_jtag bt
                        EMBED_FILES "ota_page.html" "rog.otf")
