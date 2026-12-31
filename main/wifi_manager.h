#pragma once

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>
#include "esp_err.h"
#include "esp_wifi_types_generic.h"

typedef void (*wifi_manager_state_cb_t)(bool connected, void *ctx);

esp_err_t wifi_manager_init(void);
void wifi_manager_set_ap_enabled(bool enabled);
esp_err_t wifi_manager_apply_saved(void);
esp_err_t wifi_manager_test_and_save(const char *ssid, const char *password, uint32_t timeout_ms);
esp_err_t wifi_manager_scan(wifi_ap_record_t **records, uint16_t *count);
bool wifi_manager_is_connected(void);
int wifi_manager_rssi(void);
typedef struct {
    const char *protocol;
    unsigned bandwidth_mhz;
    uint8_t channel;
} wifi_radio_info_t;

/* NULL/zero fields indicate an unavailable STA association or PHY reading. */
wifi_radio_info_t wifi_manager_radio_info(void);
/* Primary-channel center frequency in MHz; 0 for an unknown channel. */
unsigned wifi_manager_frequency_mhz(uint8_t channel);
void wifi_manager_ip(char *out, size_t size);
void wifi_manager_ssid(char *out, size_t size);
void wifi_manager_set_state_callback(wifi_manager_state_cb_t callback, void *ctx);

/* Optional diagnostic is captured before rolling back the attempted network. */
esp_err_t wifi_manager_test_and_save_detailed(const char *ssid, const char *password,
                                             uint32_t timeout_ms, char *message, size_t size);
