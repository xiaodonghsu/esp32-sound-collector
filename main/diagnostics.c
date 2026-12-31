#include "diagnostics.h"
#include "system_time.h"
#include "audio_stream.h"
#include "device_identity.h"
#include "wifi_manager.h"

#include <stdatomic.h>
#include <stdio.h>
#include <stdlib.h>
#include "cJSON.h"
#include "esp_core_dump.h"
#include "esp_heap_caps.h"
#include "esp_insights.h"
#include "esp_system.h"
#include "esp_timer.h"
#include "freertos/FreeRTOS.h"
#include "freertos/queue.h"
#include "mbedtls/base64.h"
#include "mqtt_client.h"

typedef struct {
    const char *name;
    int value;
    int64_t ms;
    int64_t timestamp_ms;
} diag_event_t;

static QueueHandle_t events;
static esp_mqtt_client_handle_t client;
static char topic[64];
static atomic_bool online;
static atomic_bool transport_enabled;
static atomic_bool retry_pending;
static atomic_uint dropped;
static cJSON *crash_preview;

static const char *json_number_or_null(char out[24], int64_t value)
{
    if (!value) return "null";
    snprintf(out, 24, "%lld", (long long)value);
    return out;
}

// Snapshot before Insights can acknowledge and erase the flash image.
static cJSON *read_crash(void)
{
    if (esp_core_dump_image_check() != ESP_OK) return NULL;
    esp_core_dump_summary_t summary = {0};
    if (esp_core_dump_get_summary(&summary) != ESP_OK) return NULL;
    summary.exc_task[sizeof(summary.exc_task) - 1] = 0;
    summary.app_elf_sha256[sizeof(summary.app_elf_sha256) - 1] = 0;
    cJSON *root = cJSON_CreateObject();
    if (!root) return NULL;
    cJSON_AddStringToObject(root, "type", "crash");
    cJSON_AddStringToObject(root, "id", device_identity_id());
    cJSON_AddStringToObject(root, "task", summary.exc_task);
    cJSON_AddNumberToObject(root, "pc", summary.exc_pc);
    cJSON_AddStringToObject(root, "elf_sha256", (char *)summary.app_elf_sha256);
    cJSON_AddNumberToObject(root, "reset_reason", esp_reset_reason());
    // A previous boot's crash time cannot be inferred from this boot's clock.
    cJSON_AddNullToObject(root, "timestamp_ms");
    return root;
}

void diagnostics_event(const char *name, int value)
{
    int64_t ms = esp_timer_get_time() / 1000;
    diag_event_t event = {name, value, ms, system_time_at_ms(ms)};
    if (events && !xQueueSend(events, &event, 0)) ++dropped;
}

// Return a positive packet id. Zero would tell Insights to erase the
// core dump immediately, before the broker has acknowledged receipt.
static int send_insights(void *data, size_t len)
{
    if (!online || len <= 3) return -1;
    const uint8_t *frame = data;
    // Insights prefixes CBOR with a one-byte type and little-endian length.
    len -= 3;
    if (len != (size_t)(frame[1] | (frame[2] << 8))) return -1;
    const size_t cap = 160 + 4 * ((len + 2) / 3);
    char *json = malloc(cap);
    if (!json) return -1;
    char stamp[24];
    int n = snprintf(json, cap, "{\"type\":\"insights\",\"id\":\"%s\",\"timestamp_ms\":%s,\"frame\":%u,\"cbor_base64\":\"",
                     device_identity_id(), json_number_or_null(stamp, system_time_now_ms()), frame[0]);
    size_t written;
    int id = -1;
    if (mbedtls_base64_encode((unsigned char *)json + n, cap - n - 2, &written, frame + 3, len) == 0) {
        n += written;
        json[n++] = '"';
        json[n++] = '}';
        id = esp_mqtt_client_enqueue(client, topic, json, n, 1, false, true);
    }
    free(json);
    return id > 0 ? id : -1;
}

// Insights initializes before Wi-Fi. The worker owns all MQTT lifecycle calls.
static esp_err_t transport_connect(void)
{
    transport_enabled = true;
    return ESP_OK;
}

static void transport_disconnect(void)
{
    transport_enabled = false;
}

static void mqtt_event(void *arg, esp_event_base_t base, int32_t id, void *payload)
{
    esp_mqtt_event_handle_t event = payload;
    if (id == MQTT_EVENT_CONNECTED) {
        online = true;
        diagnostics_event("diag_connected", esp_reset_reason());
    } else if (id == MQTT_EVENT_DISCONNECTED) {
        online = false;
        retry_pending = true;
    } else if (id == MQTT_EVENT_PUBLISHED || id == MQTT_EVENT_DELETED) {
        esp_insights_transport_event_data_t result = {.msg_id = event->msg_id};
        esp_event_post(INSIGHTS_EVENT, id == MQTT_EVENT_PUBLISHED ?
                       INSIGHTS_EVENT_TRANSPORT_SEND_SUCCESS : INSIGHTS_EVENT_TRANSPORT_SEND_FAILED,
                       &result, sizeof(result), pdMS_TO_TICKS(100));
    }
}

static void report_metrics(void)
{
    audio_stream_status_t audio;
    audio_stream_get_status(&audio);
    const unsigned caps = MALLOC_CAP_INTERNAL | MALLOC_CAP_8BIT;
    wifi_radio_info_t radio = wifi_manager_radio_info();
    char json[512], stamp[24], channel[24], width[24], protocol[24] = "null";
    if (radio.protocol) snprintf(protocol, sizeof(protocol), "\"%s\"", radio.protocol);
    int64_t ms = esp_timer_get_time() / 1000;
    int n = snprintf(json, sizeof(json),
        "{\"type\":\"metrics\",\"id\":\"%s\",\"uptime_ms\":%lld,\"timestamp_ms\":%s,\"reset_reason\":%d,"
        "\"heap_free\":%zu,\"heap_min\":%zu,\"heap_largest\":%zu,\"psram_free\":%zu,"
        "\"wifi_protocol\":%s,\"wifi_bandwidth_mhz\":%s,\"wifi_channel\":%s,"
        "\"wifi_rssi\":%d,\"recording\":%s,\"duration\":%lu,\"segments\":%lu,\"dropped\":%u}",
        device_identity_id(), ms, json_number_or_null(stamp, system_time_at_ms(ms)), esp_reset_reason(),
        heap_caps_get_free_size(caps), heap_caps_get_minimum_free_size(caps),
        heap_caps_get_largest_free_block(caps), heap_caps_get_free_size(MALLOC_CAP_SPIRAM),
        protocol, json_number_or_null(width, radio.bandwidth_mhz), json_number_or_null(channel, radio.channel),
        wifi_manager_rssi(), audio.recording ? "true" : "false",
        (unsigned long)audio.duration, (unsigned long)audio.segments, atomic_load(&dropped));
    if (n > 0 && n < sizeof(json)) esp_mqtt_client_enqueue(client, topic, json, n, 0, false, true);
}

static void worker(void *arg)
{
    bool started = false;
    bool was_ready = false;
    int64_t retry_at = 0;
    int64_t next_metrics = 0;
    int64_t sync_deadline = 0;
    for (;;) {
        bool ready = transport_enabled && wifi_manager_is_connected();
        int64_t now = esp_timer_get_time();
        if (!ready) {
            // Disconnect without stopping the client, which would clear the outbox.
            if (started && (was_ready || online)) esp_mqtt_client_disconnect(client);
            retry_at = 0;
        } else if (!online && now >= retry_at) {
            if (!started) {
                started = esp_mqtt_client_start(client) == ESP_OK;
                retry_at = now + 5000000;
            } else if (atomic_exchange(&retry_pending, false)) {
                if (esp_mqtt_client_reconnect(client) != ESP_OK) retry_pending = true;
                retry_at = now + 5000000;
            }
        }
        was_ready = ready;
        if (!ready || !online) {
            next_metrics = 0;
            vTaskDelay(pdMS_TO_TICKS(250));
            continue;
        }
        if (!sync_deadline) sync_deadline = now + 5000000;
        if (now < sync_deadline && !system_time_now_ms()) {
            vTaskDelay(pdMS_TO_TICKS(100));
            continue;
        }
        if (crash_preview) {
            int64_t reported = system_time_now_ms();
            if (reported) cJSON_AddNumberToObject(crash_preview, "reported_at_ms", reported);
            else cJSON_AddNullToObject(crash_preview, "reported_at_ms");
            char *json = cJSON_PrintUnformatted(crash_preview);
            if (json && esp_mqtt_client_enqueue(client, topic, json, 0, 1, false, true) > 0) {
                cJSON_Delete(crash_preview);
                crash_preview = NULL;
            } else {
                cJSON_DeleteItemFromObject(crash_preview, "reported_at_ms");
            }
            cJSON_free(json);
        }
        if (now >= next_metrics) {
            report_metrics();
            esp_insights_send_data();
            next_metrics = now + 10000000;
        }
        diag_event_t event;
        if (xQueuePeek(events, &event, pdMS_TO_TICKS(250))) {
            char json[256], stamp[24];
            if (!event.timestamp_ms) event.timestamp_ms = system_time_at_ms(event.ms);
            int n = snprintf(json, sizeof(json),
                "{\"type\":\"log\",\"id\":\"%s\",\"uptime_ms\":%lld,\"timestamp_ms\":%s,\"event\":\"%s\",\"value\":%d}",
                device_identity_id(), event.ms, json_number_or_null(stamp, event.timestamp_ms), event.name, event.value);
            if (n > 0 && n < sizeof(json) &&
                esp_mqtt_client_enqueue(client, topic, json, n, 0, false, true) >= 0) {
                xQueueReceive(events, &event, 0);
            }
            vTaskDelay(pdMS_TO_TICKS(50));
        }
    }
}

esp_err_t diagnostics_init(void)
{
    char client_id[32];
    snprintf(client_id, sizeof(client_id), "diag-%s", device_identity_id());
    snprintf(topic, sizeof(topic), "from/recorder/diag/%s", device_identity_id());
    esp_mqtt_client_config_t cfg = {
        .broker.address.uri = "mqtt://emqx-mqtt.office.uassist.cn:40012",
        .credentials.client_id = client_id,
        .credentials.username = "bestlink",
        .credentials.authentication.password = "bestlink",
        .outbox.limit = 32768,
        .network.disable_auto_reconnect = true,
    };
    events = xQueueCreate(32, sizeof(diag_event_t));
    if (!events) return ESP_ERR_NO_MEM;
    client = esp_mqtt_client_init(&cfg);
    if (!client) return ESP_ERR_NO_MEM;
    esp_err_t err = esp_mqtt_client_register_event(client, ESP_EVENT_ANY_ID, mqtt_event, NULL);
    esp_insights_transport_config_t transport = {
        .callbacks.connect = transport_connect,
        .callbacks.disconnect = transport_disconnect,
        .callbacks.data_send = send_insights,
    };
    esp_insights_config_t insights = {
        .node_id = device_identity_id(),
        .log_type = ESP_DIAG_LOG_TYPE_ERROR | ESP_DIAG_LOG_TYPE_WARNING | ESP_DIAG_LOG_TYPE_EVENT,
        .alloc_ext_ram = heap_caps_get_free_size(MALLOC_CAP_SPIRAM) > 32768,
    };
    if (err == ESP_OK) err = esp_insights_transport_register(&transport);
    crash_preview = read_crash();
    if (err == ESP_OK) err = esp_insights_init(&insights);
    if (err != ESP_OK) return err;
    return xTaskCreate(worker, "diag", 4096, NULL, 2, NULL) == pdPASS ? ESP_OK : ESP_ERR_NO_MEM;
}
