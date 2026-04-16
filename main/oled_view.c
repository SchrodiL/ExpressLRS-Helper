#include "oled_view.h"

#include "esp_log.h"

#include "oled_driver.h"
#include "user_config.h"

static const char *TAG = "crsf_tx";

static bool oled_baudrate_override_active(const oled_view_state_t *view, TickType_t now)
{
    return view->baudrate_override_active && (now < view->baudrate_override_until);
}

static void oled_advance_page(oled_view_state_t *view)
{
    switch (view->page) {
    case OLED_PAGE_DEVICE:
        view->page = OLED_PAGE_PROTOCOL;
        break;
    case OLED_PAGE_PROTOCOL:
        view->page = OLED_PAGE_FIRMWARE;
        break;
    case OLED_PAGE_FIRMWARE:
        view->page = OLED_PAGE_MODEL_ID;
        break;
    case OLED_PAGE_MODEL_ID:
    default:
        view->page = OLED_PAGE_DEVICE;
        break;
    }
}

static void oled_update_connected_page(const crsf_status_t *status,
                                       oled_view_state_t *view,
                                       TickType_t now)
{
    bool should_redraw = !view->device_shown || view->disconnected_shown;
    esp_err_t oled_err;

    if (!should_redraw &&
        ((now - view->page_tick) >= pdMS_TO_TICKS(OLED_PAGE_SWITCH_MS))) {
        oled_advance_page(view);
        should_redraw = true;
    }

    if (!should_redraw) {
        return;
    }

    if (view->page == OLED_PAGE_DEVICE) {
        oled_err = oled_driver_show_device(status->device_name);
    } else if (view->page == OLED_PAGE_PROTOCOL) {
        uint32_t serial = 0;
        const crsf_discovered_device_t *dev =
            crsf_driver_get_discovered_device_by_id(status->active_device_id);
        if (dev && !dev->is_elrs) {
            serial = dev->serial_number;
        }
        oled_err = oled_driver_show_protocol(status->protocol, serial);
    } else if (view->page == OLED_PAGE_FIRMWARE) {
        oled_err = oled_driver_show_firmware(
            status->fw_major,
            status->fw_minor,
            status->fw_revision);
    } else {
        oled_err = oled_driver_show_model_id(crsf_driver_get_model_id());
    }

    if (oled_err != ESP_OK) {
        ESP_LOGW(TAG, "OLED page draw failed, err=0x%x", (unsigned)oled_err);
        return;
    }

    view->device_shown = true;
    view->disconnected_shown = false;
    view->waiting_shown = false;
    view->page_tick = now;
}

void oled_view_init(oled_view_state_t *view, gpio_num_t scl_pin, gpio_num_t sda_pin)
{
    view->ready = false;
    view->device_shown = false;
    view->disconnected_shown = false;
    view->waiting_shown = false;
    view->baudrate_override_active = false;
    view->baudrate_override_value = 0;
    view->baudrate_override_until = 0;
    view->page_tick = 0;
    view->page = OLED_PAGE_DEVICE;

    esp_err_t oled_err = oled_driver_init(scl_pin, sda_pin);
    if (oled_err == ESP_OK) {
        oled_err = oled_driver_fill_black();
    }
    if (oled_err != ESP_OK) {
        ESP_LOGW(TAG, "OLED init/test skipped, err=0x%x", (unsigned)oled_err);
    } else {
        view->ready = true;
    }
}

void oled_view_show_baudrate(oled_view_state_t *view, uint32_t baudrate, TickType_t now)
{
    if (!view || !view->ready) {
        return;
    }

    view->baudrate_override_active = true;
    view->baudrate_override_value = baudrate;
    view->baudrate_override_until = now + pdMS_TO_TICKS(OLED_BAUD_DISPLAY_HOLD_MS);
    view->page_tick = now;
    view->device_shown = false;
    view->disconnected_shown = false;
    view->waiting_shown = false;
}

void oled_view_update(oled_view_state_t *view, const crsf_status_t *status, TickType_t now)
{
    esp_err_t oled_err;

    if (!view->ready) {
        return;
    }

    if (view->baudrate_override_active) {
        if (oled_baudrate_override_active(view, now)) {
            oled_err = oled_driver_show_baudrate(view->baudrate_override_value);
            if (oled_err != ESP_OK) {
                ESP_LOGW(TAG, "OLED show baudrate failed, err=0x%x", (unsigned)oled_err);
            }
            return;
        }

        view->baudrate_override_active = false;
        view->device_shown = false;
        view->disconnected_shown = false;
        view->waiting_shown = false;
        view->page_tick = now;
    }

    if (!status->connected && !view->device_shown && !view->waiting_shown) {
        oled_err = oled_driver_show_waiting();
        if (oled_err != ESP_OK) {
            ESP_LOGW(TAG, "OLED show waiting failed, err=0x%x", (unsigned)oled_err);
        } else {
            view->waiting_shown = true;
        }
        return;
    }

    if (!status->connected && view->device_shown && !view->disconnected_shown) {
        oled_err = oled_driver_show_disconnected();
        if (oled_err != ESP_OK) {
            ESP_LOGW(TAG, "OLED show disconnected failed, err=0x%x", (unsigned)oled_err);
        } else {
            view->disconnected_shown = true;
            view->page = OLED_PAGE_DEVICE;
        }
        return;
    }

    if (status->connected && status->device_info_ready) {
        oled_update_connected_page(status, view, now);
    }
}
