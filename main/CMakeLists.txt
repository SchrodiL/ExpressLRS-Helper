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
                        INCLUDE_DIRS "." "v2")

target_compile_definitions(${COMPONENT_LIB} PUBLIC BOARD_V2=1)
