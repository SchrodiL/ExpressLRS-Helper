# QEMU ESP32-C3 prototype component. The real ELRS Helper UI sources are
# referenced read-only from ../../../main; only the HAL/fixtures live here.
set(FW_ROOT "${CMAKE_CURRENT_LIST_DIR}/../../..")

idf_component_register(
    SRCS
        "qemu_main.c"
        "qemu_hal.c"
        "qemu_fixtures.c"
        "${FW_ROOT}/main/v2/v2_ui.c"
        "${FW_ROOT}/main/v2/v2_display.c"
        "${FW_ROOT}/main/v2/v2_font.c"
        "${FW_ROOT}/main/v2/v2_theme.c"
        "${FW_ROOT}/main/v2/v2_image.c"
        "${FW_ROOT}/main/v2/v2_anim.c"
        "${FW_ROOT}/main/v2/v2_assets.c"
        "${FW_ROOT}/main/v2/v2_key.c"
        "${FW_ROOT}/main/v2/qrcodegen.c"
        "${FW_ROOT}/main/crsf_params.c"
        "${FW_ROOT}/tools/sim/params_fixture.c"
    INCLUDE_DIRS
        "."
        "${FW_ROOT}/main"
        "${FW_ROOT}/main/v2"
    PRIV_REQUIRES
        nvs_flash
        esp_partition
        esp_driver_uart
        esp_driver_gpio
        esp_driver_spi
        esp_adc
        esp_lcd
)

# v2_display.c exposes v2_display_golden_fb() under this define; the QEMU
# heartbeat prints a hash of the real UI framebuffer from it.
target_compile_definitions(${COMPONENT_LIB} PRIVATE V2_GOLDEN_TEST)

# tools/sim/params_fixture.c carries wasm export attributes; GCC ignores them.
target_compile_options(${COMPONENT_LIB} PRIVATE -Wno-attributes)
