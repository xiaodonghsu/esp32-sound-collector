#include "system_time.h"
#include "diagnostics.h"
#include "esp_event.h"
#include "esp_log.h"
#include "esp_netif.h"
#include "esp_netif_sntp.h"
#include "esp_timer.h"
#include "freertos/FreeRTOS.h"

static portMUX_TYPE clock_lock = portMUX_INITIALIZER_UNLOCKED;
static int64_t boot_epoch_ms;

int64_t system_time_at_ms(int64_t uptime_ms)
{
    portENTER_CRITICAL(&clock_lock);
    int64_t offset = boot_epoch_ms;
    portEXIT_CRITICAL(&clock_lock);
    return offset ? offset + uptime_ms : 0;
}

int64_t system_time_now_ms(void)
{
    return system_time_at_ms(esp_timer_get_time() / 1000);
}

static void on_sync(struct timeval *tv)
{
    int64_t offset = (int64_t)tv->tv_sec * 1000 + tv->tv_usec / 1000 - esp_timer_get_time() / 1000;
    portENTER_CRITICAL(&clock_lock);
    boot_epoch_ms = offset;
    portEXIT_CRITICAL(&clock_lock);
    diagnostics_event("time_synced", 1);
}

static void on_ip(void *arg, esp_event_base_t base, int32_t id, void *data)
{
    esp_err_t err = esp_netif_sntp_start();
    if (err != ESP_OK) ESP_LOGW("clock", "SNTP start failed: %s", esp_err_to_name(err));
}

esp_err_t system_time_init(void)
{
    esp_sntp_config_t config = ESP_NETIF_SNTP_DEFAULT_CONFIG("ntp.aliyun.com");
    config.start = false;
    config.wait_for_sync = false;
    config.sync_cb = on_sync;
    esp_err_t err = esp_netif_sntp_init(&config);
    if (err != ESP_OK) return err;
    err = esp_event_handler_register(IP_EVENT, IP_EVENT_STA_GOT_IP, on_ip, NULL);
    if (err != ESP_OK) esp_netif_sntp_deinit();
    return err;
}
