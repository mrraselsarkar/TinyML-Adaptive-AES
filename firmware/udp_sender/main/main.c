#include <stdio.h>
#include <string.h>
#include <stdint.h>
#include <stdbool.h>
#include <stdlib.h>
#include <errno.h>
#include <math.h>

#include "freertos/FreeRTOS.h"
#include "freertos/event_groups.h"
#include "freertos/task.h"

#include "esp_event.h"
#include "esp_log.h"
#include "esp_netif.h"
#include "esp_system.h"
#include "esp_timer.h"
#include "esp_wifi.h"
#include "nvs_flash.h"

#include "lwip/sockets.h"
#include "lwip/netdb.h"
#include "lwip/inet.h"

#include "aes_reduced.h"
#include "ina219.h"
#include "rl_mask.h"
#include "tflite_policy.h"
#include "aes_context_key.h"

/*
 * ============================================================
 * ESP32 Adaptive UDP Sender with Cached HMAC-derived AES Keys
 * Multi-block dashboard version
 * ============================================================
 *
 * Dashboard command format:
 *   SEND|<message_type>|<message>
 *
 * Examples:
 *   SEND|0|TEMP25
 *   SEND|1|STATUS_OK
 *   SEND|2|PRIVATE01
 *   SEND|3|CRITICAL_ON
 *
 * This version:
 *   - starts Wi-Fi
 *   - reads battery through INA219
 *   - receives dashboard commands over serial
 *   - supports up to 256-byte dashboard messages
 *   - pads messages to AES 16-byte blocks
 *   - runs TFLite policy + safety mask once per message
 *   - uses cached HMAC-derived AES context keys once per message
 *   - encrypts multiple AES blocks using selected round
 *   - sends one UDP packet to receiver
 *   - waits for ACK
 *   - prints CSV for backend/dashboard
 */

/* =========================
 * Wi-Fi / UDP configuration
 * ========================= */

#define WIFI_SSID      "YOUR_WIFI_SSID"      /* set before flashing */
#define WIFI_PASSWORD  "YOUR_WIFI_PASSWORD"  /* set before flashing */

/*
 * IMPORTANT:
 * Change this to the receiver ESP32 IP printed by receiver monitor:
 *   Receiver IP address: 192.168.0.xxx
 */
#define RECEIVER_IP    "192.168.0.100"
#define RECEIVER_PORT  5000

#define WIFI_CONNECTED_BIT BIT0
#define WIFI_FAIL_BIT      BIT1

#define ACK_TIMEOUT_MS     1000

/* =========================
 * Multi-block payload config
 * ========================= */

#define AES_BLOCK_SIZE        16
#define MAX_PAYLOAD_BYTES     256
#define MAX_PAYLOAD_BLOCKS    (MAX_PAYLOAD_BYTES / AES_BLOCK_SIZE)

/* =========================
 * Cached context-key config
 * ========================= */

#define NUM_ROUND_OPTIONS 4
#define NUM_SENS_CLASSES  4

static const int round_options[NUM_ROUND_OPTIONS] = {7, 8, 9, 10};

static uint8_t context_key_cache[NUM_ROUND_OPTIONS][NUM_SENS_CLASSES][16];
static bool context_key_cache_ready = false;

/* =========================
 * General globals
 * ========================= */

static const char *TAG = "ADAPTIVE_UDP_SENDER";

static EventGroupHandle_t wifi_event_group;
static int wifi_retry_count = 0;
static const int max_wifi_retries = 10;

static uint32_t packet_counter = 0;

static int last_ack_ok = 1;
static int64_t last_udp_rtt_us = 0;

/* =========================
 * Message types
 * ========================= */

typedef enum {
    MSG_ROUTINE_TELEMETRY = 0,
    MSG_STATUS_REPORT     = 1,
    MSG_PRIVATE_DATA      = 2,
    MSG_CRITICAL_COMMAND  = 3
} message_type_t;

/* =========================
 * UDP packet structures
 * Must match receiver exactly.
 * ========================= */

typedef struct __attribute__((packed)) {
    uint32_t packet_id;

    uint8_t selected_round;
    uint8_t min_round;
    uint8_t sensitivity_class;
    uint8_t message_type;

    uint16_t battery_mV;
    uint16_t battery_level_milli;
    uint16_t threat_score_milli;

    uint8_t valid;
    uint16_t payload_len;
    uint8_t payload_blocks;
    uint8_t reserved[1];

    uint8_t ciphertext[MAX_PAYLOAD_BYTES];
} adaptive_udp_packet_t;

typedef struct __attribute__((packed)) {
    uint32_t packet_id;
    uint8_t ack_code;
    uint8_t reserved[3];
} udp_ack_packet_t;

/* --------------------------------------------------------------------------
 * Utility helpers
 * -------------------------------------------------------------------------- */

static const char *message_type_name(message_type_t msg_type)
{
    switch (msg_type) {
        case MSG_ROUTINE_TELEMETRY:
            return "routine_telemetry";

        case MSG_STATUS_REPORT:
            return "status_report";

        case MSG_PRIVATE_DATA:
            return "private_data";

        case MSG_CRITICAL_COMMAND:
            return "critical_command";

        default:
            return "unknown";
    }
}

static int get_payload_sensitivity(message_type_t msg_type)
{
    switch (msg_type) {
        case MSG_ROUTINE_TELEMETRY:
            return 0;

        case MSG_STATUS_REPORT:
            return 1;

        case MSG_PRIVATE_DATA:
            return 2;

        case MSG_CRITICAL_COMMAND:
            return 3;

        default:
            return 3;
    }
}

static float clamp_float(float x, float min_value, float max_value)
{
    if (x < min_value) {
        return min_value;
    }

    if (x > max_value) {
        return max_value;
    }

    return x;
}

static bool is_valid_round(int round)
{
    return round == 7 || round == 8 || round == 9 || round == 10;
}

/* --------------------------------------------------------------------------
 * Threat score
 * -------------------------------------------------------------------------- */

static float calculate_threat_score_from_previous_network_state(void)
{
    /*
     * Lightweight prototype threat score.
     *
     *   no ACK          -> 0.90
     *   RTT > 15000 us  -> 0.70
     *   RTT > 8000 us   -> 0.50
     *   otherwise       -> 0.20
     */
    if (!last_ack_ok) {
        return 0.90f;
    }

    if (last_udp_rtt_us > 15000) {
        return 0.70f;
    }

    if (last_udp_rtt_us > 8000) {
        return 0.50f;
    }

    return 0.20f;
}

/* --------------------------------------------------------------------------
 * Battery helpers
 * -------------------------------------------------------------------------- */

static float get_battery_level_from_ina219(float *battery_voltage_out)
{
    const int samples = 10;
    float voltage_sum = 0.0f;

    for (int i = 0; i < samples; i++) {
        voltage_sum += ina219_read_bus_voltage_V();
        vTaskDelay(pdMS_TO_TICKS(10));
    }

    float voltage = voltage_sum / (float)samples;

    if (battery_voltage_out != NULL) {
        *battery_voltage_out = voltage;
    }

    /*
     * Approximate one-cell Li-ion mapping.
     * 4.20 V = full
     * 3.30 V = low
     */
    const float voltage_empty = 3.30f;
    const float voltage_full = 4.20f;

    float level = (voltage - voltage_empty) / (voltage_full - voltage_empty);

    return clamp_float(level, 0.0f, 1.0f);
}

/* --------------------------------------------------------------------------
 * Cached HMAC-derived AES context keys
 * -------------------------------------------------------------------------- */

static int round_to_index(int round)
{
    switch (round) {
        case 7:
            return 0;

        case 8:
            return 1;

        case 9:
            return 2;

        case 10:
            return 3;

        default:
            return -1;
    }
}

static void init_context_key_cache_local(void)
{
    for (int r_idx = 0; r_idx < NUM_ROUND_OPTIONS; r_idx++) {
        int round = round_options[r_idx];

        for (int sens = 0; sens < NUM_SENS_CLASSES; sens++) {
            derive_aes_key_for_context(
                (uint8_t)round,
                (uint8_t)sens,
                context_key_cache[r_idx][sens]
            );
        }

        vTaskDelay(pdMS_TO_TICKS(1));
    }

    context_key_cache_ready = true;

    printf("CONTEXT_KEY_CACHE_READY,rounds=7_8_9_10,sensitivity=0_1_2_3,total_keys=16\n");
    printf("KEY_MODE,cached_context_key_lookup\n");
}

static const uint8_t *get_cached_key_for_context_local(
    int selected_round,
    int sensitivity_class
)
{
    if (!context_key_cache_ready) {
        return NULL;
    }

    int r_idx = round_to_index(selected_round);

    if (r_idx < 0) {
        return NULL;
    }

    if (sensitivity_class < 0 || sensitivity_class >= NUM_SENS_CLASSES) {
        return NULL;
    }

    return context_key_cache[r_idx][sensitivity_class];
}

static void print_key_fingerprint(
    const char *prefix,
    uint32_t packet_id,
    uint8_t selected_round,
    uint8_t sensitivity_class,
    const uint8_t key[16]
)
{
    /*
     * Debug only.
     * Prints first 4 bytes of cached context key.
     * Do not print full keys.
     */
    printf("%s,%lu,%u,%u,%02X%02X%02X%02X\n",
           prefix,
           (unsigned long)packet_id,
           selected_round,
           sensitivity_class,
           key[0],
           key[1],
           key[2],
           key[3]);
}

/* --------------------------------------------------------------------------
 * Plaintext command handling
 * -------------------------------------------------------------------------- */

static void sanitize_message(char *message)
{
    /*
     * Avoid characters that break command parsing or CSV output.
     */
    for (int i = 0; message[i] != '\0'; i++) {
        if (message[i] == ',' || message[i] == '|') {
            message[i] = '_';
        }
    }
}

static int build_multiblock_plaintext_from_dashboard_message(
    uint8_t plaintext[MAX_PAYLOAD_BYTES],
    const char *message,
    uint16_t *payload_len_out,
    uint8_t *payload_blocks_out
)
{
    memset(plaintext, '.', MAX_PAYLOAD_BYTES);

    int len = strlen(message);

    if (len > MAX_PAYLOAD_BYTES) {
        len = MAX_PAYLOAD_BYTES;
    }

    memcpy(plaintext, message, len);

    int blocks = (len + AES_BLOCK_SIZE - 1) / AES_BLOCK_SIZE;

    if (blocks < 1) {
        blocks = 1;
    }

    if (blocks > MAX_PAYLOAD_BLOCKS) {
        blocks = MAX_PAYLOAD_BLOCKS;
    }

    if (payload_len_out != NULL) {
        *payload_len_out = (uint16_t)len;
    }

    if (payload_blocks_out != NULL) {
        *payload_blocks_out = (uint8_t)blocks;
    }

    return blocks;
}

static bool parse_send_command(
    char *line,
    message_type_t *msg_type_out,
    char message_out[MAX_PAYLOAD_BYTES + 1]
)
{
    /*
     * Expected:
     *   SEND|<type>|<message>
     */

    line[strcspn(line, "\r\n")] = '\0';

    if (strncmp(line, "SEND|", 5) != 0) {
        printf("COMMAND_ERROR,expected_SEND_pipe_type_pipe_message\n");
        return false;
    }

    char *type_str = line + 5;
    char *sep = strchr(type_str, '|');

    if (sep == NULL) {
        printf("COMMAND_ERROR,missing_message_separator\n");
        return false;
    }

    *sep = '\0';
    char *message = sep + 1;

    int type_int = atoi(type_str);

    if (type_int < 0 || type_int > 3) {
        printf("COMMAND_ERROR,message_type_must_be_0_1_2_3\n");
        return false;
    }

    if (strlen(message) == 0) {
        printf("COMMAND_ERROR,message_empty\n");
        return false;
    }

    sanitize_message(message);

    memset(message_out, 0, MAX_PAYLOAD_BYTES + 1);
    strncpy(message_out, message, MAX_PAYLOAD_BYTES);
    message_out[MAX_PAYLOAD_BYTES] = '\0';

    *msg_type_out = (message_type_t)type_int;

    return true;
}

/* --------------------------------------------------------------------------
 * Wi-Fi
 * -------------------------------------------------------------------------- */

static void wifi_event_handler(
    void *arg,
    esp_event_base_t event_base,
    int32_t event_id,
    void *event_data
)
{
    if (event_base == WIFI_EVENT && event_id == WIFI_EVENT_STA_START) {
        esp_wifi_connect();

    } else if (event_base == WIFI_EVENT && event_id == WIFI_EVENT_STA_DISCONNECTED) {
        if (wifi_retry_count < max_wifi_retries) {
            wifi_retry_count++;

            ESP_LOGW(
                TAG,
                "Wi-Fi disconnected. Retrying %d/%d...",
                wifi_retry_count,
                max_wifi_retries
            );

            esp_wifi_connect();

        } else {
            xEventGroupSetBits(wifi_event_group, WIFI_FAIL_BIT);
        }

    } else if (event_base == IP_EVENT && event_id == IP_EVENT_STA_GOT_IP) {
        ip_event_got_ip_t *event = (ip_event_got_ip_t *)event_data;

        ESP_LOGI(TAG, "Wi-Fi connected");
        ESP_LOGI(TAG, "Sender IP address: " IPSTR, IP2STR(&event->ip_info.ip));

        wifi_retry_count = 0;
        xEventGroupSetBits(wifi_event_group, WIFI_CONNECTED_BIT);
    }
}

static bool wifi_init_sta(void)
{
    wifi_event_group = xEventGroupCreate();

    ESP_ERROR_CHECK(esp_netif_init());
    ESP_ERROR_CHECK(esp_event_loop_create_default());

    esp_netif_create_default_wifi_sta();

    wifi_init_config_t wifi_init_config = WIFI_INIT_CONFIG_DEFAULT();
    ESP_ERROR_CHECK(esp_wifi_init(&wifi_init_config));

    esp_event_handler_instance_t instance_any_id;
    esp_event_handler_instance_t instance_got_ip;

    ESP_ERROR_CHECK(
        esp_event_handler_instance_register(
            WIFI_EVENT,
            ESP_EVENT_ANY_ID,
            &wifi_event_handler,
            NULL,
            &instance_any_id
        )
    );

    ESP_ERROR_CHECK(
        esp_event_handler_instance_register(
            IP_EVENT,
            IP_EVENT_STA_GOT_IP,
            &wifi_event_handler,
            NULL,
            &instance_got_ip
        )
    );

    wifi_config_t wifi_config = {0};

    strncpy((char *)wifi_config.sta.ssid, WIFI_SSID, sizeof(wifi_config.sta.ssid));
    strncpy((char *)wifi_config.sta.password, WIFI_PASSWORD, sizeof(wifi_config.sta.password));

    wifi_config.sta.threshold.authmode = WIFI_AUTH_WPA2_PSK;
    wifi_config.sta.pmf_cfg.capable = true;
    wifi_config.sta.pmf_cfg.required = false;

    ESP_ERROR_CHECK(esp_wifi_set_mode(WIFI_MODE_STA));
    ESP_ERROR_CHECK(esp_wifi_set_config(WIFI_IF_STA, &wifi_config));
    ESP_ERROR_CHECK(esp_wifi_start());

    /*
     * Disable Wi-Fi power saving to reduce ACK/RTT variation.
     */
    ESP_ERROR_CHECK(esp_wifi_set_ps(WIFI_PS_NONE));

    ESP_LOGI(TAG, "Connecting to Wi-Fi SSID: %s", WIFI_SSID);

    EventBits_t bits = xEventGroupWaitBits(
        wifi_event_group,
        WIFI_CONNECTED_BIT | WIFI_FAIL_BIT,
        pdFALSE,
        pdFALSE,
        pdMS_TO_TICKS(30000)
    );

    if (bits & WIFI_CONNECTED_BIT) {
        ESP_LOGI(TAG, "Connected to Wi-Fi");
        return true;
    }

    if (bits & WIFI_FAIL_BIT) {
        ESP_LOGE(TAG, "Failed to connect to Wi-Fi");
        return false;
    }

    ESP_LOGE(TAG, "Wi-Fi connection timed out");
    return false;
}

/* --------------------------------------------------------------------------
 * UDP sender
 * -------------------------------------------------------------------------- */

static int create_udp_socket(void)
{
    int sock = socket(AF_INET, SOCK_DGRAM, IPPROTO_IP);

    if (sock < 0) {
        ESP_LOGE(TAG, "Unable to create UDP socket. errno=%d", errno);
        return -1;
    }

    struct timeval timeout;
    timeout.tv_sec = ACK_TIMEOUT_MS / 1000;
    timeout.tv_usec = (ACK_TIMEOUT_MS % 1000) * 1000;

    setsockopt(
        sock,
        SOL_SOCKET,
        SO_RCVTIMEO,
        &timeout,
        sizeof(timeout)
    );

    ESP_LOGI(TAG, "Command-mode adaptive UDP sender socket created");
    ESP_LOGI(TAG, "Receiver: %s:%d", RECEIVER_IP, RECEIVER_PORT);

    return sock;
}

static void send_one_adaptive_packet(
    int sock,
    const struct sockaddr_in *dest_addr,
    message_type_t msg_type,
    const char *dashboard_message
)
{
    uint32_t packet_id = packet_counter++;

    float battery_voltage = 0.0f;
    float battery_level = get_battery_level_from_ina219(&battery_voltage);

    float threat_score = calculate_threat_score_from_previous_network_state();
    const char *threat_band = threat_band_name(threat_score);

    int sensitivity_class = get_payload_sensitivity(msg_type);

    int min_round = threat_adjusted_minimum_round(
        sensitivity_class,
        threat_score
    );

    int selected_round = tflite_policy_select_round(
        battery_level,
        threat_score,
        sensitivity_class
    );

    if (selected_round < min_round) {
        selected_round = min_round;
    }

    if (!is_valid_round(selected_round)) {
        selected_round = min_round;
    }

    int valid = 0;

    if (is_valid_round(selected_round) && selected_round >= min_round) {
        valid = 1;
    }

    uint8_t plaintext[MAX_PAYLOAD_BYTES];

    uint16_t payload_len = 0;
    uint8_t payload_blocks = 0;

    build_multiblock_plaintext_from_dashboard_message(
        plaintext,
        dashboard_message,
        &payload_len,
        &payload_blocks
    );

    adaptive_udp_packet_t packet;
    memset(&packet, 0, sizeof(packet));

    packet.packet_id = packet_id;
    packet.selected_round = (uint8_t)selected_round;
    packet.min_round = (uint8_t)min_round;
    packet.sensitivity_class = (uint8_t)sensitivity_class;
    packet.message_type = (uint8_t)msg_type;

    packet.battery_mV = (uint16_t)(battery_voltage * 1000.0f);
    packet.battery_level_milli = (uint16_t)(battery_level * 1000.0f);
    packet.threat_score_milli = (uint16_t)(threat_score * 1000.0f);

    packet.valid = (uint8_t)valid;
    packet.payload_len = payload_len;
    packet.payload_blocks = payload_blocks;

    int64_t encrypt_start_us = esp_timer_get_time();

    const uint8_t *context_key = get_cached_key_for_context_local(
        selected_round,
        sensitivity_class
    );

    if (context_key == NULL) {
        printf("KEY_CACHE_ERROR_TX,%lu,%d,%d\n",
               (unsigned long)packet_id,
               selected_round,
               sensitivity_class);

        last_ack_ok = 0;
        last_udp_rtt_us = -1;
        return;
    }

    print_key_fingerprint(
        "KEY_CTX_TX",
        packet_id,
        selected_round,
        sensitivity_class,
        context_key
    );

    /*
     * Multi-block AES encryption.
     * TFLite + mask + cached-key lookup are done once per message.
     * AES encryption is repeated for each 16-byte block.
     */
    for (int b = 0; b < payload_blocks; b++) {
        aes128_encrypt_reduced(
            &plaintext[b * AES_BLOCK_SIZE],
            &packet.ciphertext[b * AES_BLOCK_SIZE],
            context_key,
            selected_round
        );
    }

    int64_t encrypt_end_us = esp_timer_get_time();

    int encrypt_us = (int)(encrypt_end_us - encrypt_start_us);

    /*
     * Send only the used portion of the packet:
     * fixed header + payload_blocks × 16 bytes of ciphertext.
     */
    size_t packet_size =
        sizeof(adaptive_udp_packet_t) -
        MAX_PAYLOAD_BYTES +
        ((size_t)payload_blocks * AES_BLOCK_SIZE);

    int64_t send_start_us = esp_timer_get_time();

    int sent = sendto(
        sock,
        &packet,
        packet_size,
        0,
        (const struct sockaddr *)dest_addr,
        sizeof(*dest_addr)
    );

    int ack_ok = 0;
    int udp_rtt_us = -1;
    int end_to_end_us = -1;

    if (sent < 0) {
        ESP_LOGE(TAG, "sendto failed. errno=%d", errno);

    } else {
        udp_ack_packet_t ack;
        struct sockaddr_in source_addr;
        socklen_t source_len = sizeof(source_addr);

        int rx_len = recvfrom(
            sock,
            &ack,
            sizeof(ack),
            0,
            (struct sockaddr *)&source_addr,
            &source_len
        );

        int64_t ack_time_us = esp_timer_get_time();

        if (rx_len == (int)sizeof(ack) &&
            ack.packet_id == packet_id &&
            ack.ack_code == 1) {
            ack_ok = 1;
            udp_rtt_us = (int)(ack_time_us - send_start_us);
            end_to_end_us = (int)(ack_time_us - encrypt_start_us);

        } else {
            ack_ok = 0;
            udp_rtt_us = -1;
            end_to_end_us = -1;
        }
    }

    last_ack_ok = ack_ok;
    last_udp_rtt_us = udp_rtt_us;

    /*
     * Debug/status line.
     * Backend will ignore this unless you add parser support.
     */
    printf("PAYLOAD_INFO_TX,%lu,%u,%u,%u\n",
           (unsigned long)packet_id,
           (unsigned int)payload_len,
           (unsigned int)payload_blocks,
           (unsigned int)(payload_blocks * AES_BLOCK_SIZE));

    /*
     * IMPORTANT:
     * Keep this CSV as exactly 15 fields because backend parser expects 15.
     *
     * packet_id,battery_V,battery_level,threat_band,threat_score,
     * message_type,message_type_name,sensitivity,min_round,selected_round,
     * valid,encrypt_us,udp_rtt_us,end_to_end_us,ack_ok
     */
    printf("%lu,%.4f,%.3f,%s,%.2f,%d,%s,%d,%d,%d,%d,%d,%d,%d,%d\n",
           (unsigned long)packet_id,
           battery_voltage,
           battery_level,
           threat_band,
           threat_score,
           (int)msg_type,
           message_type_name(msg_type),
           sensitivity_class,
           min_round,
           selected_round,
           valid,
           encrypt_us,
           udp_rtt_us,
           end_to_end_us,
           ack_ok);

    fflush(stdout);
}

/* --------------------------------------------------------------------------
 * Serial command reader
 * -------------------------------------------------------------------------- */

static bool read_serial_command_line(char *line, size_t line_size)
{
    if (line == NULL || line_size == 0) {
        return false;
    }

    size_t pos = 0;
    memset(line, 0, line_size);

    while (1) {
        int ch = getchar();

        if (ch < 0) {
            vTaskDelay(pdMS_TO_TICKS(10));
            continue;
        }

        if (ch == '\r') {
            continue;
        }

        if (ch == '\n') {
            if (pos == 0) {
                continue;
            }

            line[pos] = '\0';
            return true;
        }

        if (pos < line_size - 1) {
            line[pos++] = (char)ch;
        } else {
            line[pos] = '\0';
            printf("COMMAND_ERROR,line_too_long\n");
            return false;
        }
    }
}

/* --------------------------------------------------------------------------
 * Command loop
 * -------------------------------------------------------------------------- */

static void command_mode_loop(void)
{
    int sock = create_udp_socket();

    if (sock < 0) {
        printf("UDP_SOCKET_ERROR\n");
        return;
    }

    struct sockaddr_in dest_addr;
    memset(&dest_addr, 0, sizeof(dest_addr));

    dest_addr.sin_family = AF_INET;
    dest_addr.sin_port = htons(RECEIVER_PORT);
    inet_pton(AF_INET, RECEIVER_IP, &dest_addr.sin_addr);

    printf("\nAdaptive UDP CSV header:\n");
    printf("packet_id,battery_V,battery_level,threat_band,threat_score,message_type,message_type_name,sensitivity,min_round,selected_round,valid,encrypt_us,udp_rtt_us,end_to_end_us,ack_ok\n\n");

    printf("READY_FOR_WEB_COMMANDS\n");
    printf("Command format: SEND|<type>|<message>\n");
    printf("Maximum message length: %d bytes\n", MAX_PAYLOAD_BYTES);
    printf("Examples:\n");
    printf("SEND|0|TEMP25\n");
    printf("SEND|1|STATUS_OK\n");
    printf("SEND|2|PRIVATE01\n");
    printf("SEND|3|CRITICAL_ON\n");

    char line[MAX_PAYLOAD_BYTES + 32];

    while (1) {
        bool got_line = read_serial_command_line(line, sizeof(line));

        if (!got_line) {
            continue;
        }

        printf("RX_COMMAND_LINE,%s\n", line);
        fflush(stdout);

        message_type_t msg_type;
        char dashboard_message[MAX_PAYLOAD_BYTES + 1];

        bool ok = parse_send_command(
            line,
            &msg_type,
            dashboard_message
        );

        if (!ok) {
            continue;
        }

        send_one_adaptive_packet(
            sock,
            &dest_addr,
            msg_type,
            dashboard_message
        );
    }

    close(sock);
}

/* --------------------------------------------------------------------------
 * app_main
 * -------------------------------------------------------------------------- */

void app_main(void)
{
    printf("\n\n===== ESP32 Adaptive UDP Sender with Cached Context Keys - Multi-block Mode =====\n");

    esp_err_t ret = nvs_flash_init();

    if (ret == ESP_ERR_NVS_NO_FREE_PAGES ||
        ret == ESP_ERR_NVS_NEW_VERSION_FOUND) {
        ESP_ERROR_CHECK(nvs_flash_erase());
        ret = nvs_flash_init();
    }

    ESP_ERROR_CHECK(ret);

    printf("\nInitialising INA219 for automatic battery input...\n");

    if (!ina219_i2c_init()) {
        printf("INA219 I2C initialisation failed. Stop here.\n");
        return;
    }

    if (!ina219_detect()) {
        printf("INA219 detection failed. Stop here and check wiring.\n");
        return;
    }

    printf("\nAES validation before adaptive UDP command mode:\n");
    aes128_validate_nist();

    printf("\nReduced-round AES validation:\n");
    aes128_validate_reduced_rounds();

    printf("\nInitialising TFLite adaptive policy...\n");

    if (!tflite_policy_init()) {
        printf("TFLite policy init failed. Stop here.\n");
        return;
    }

    printf("\nInitialising cached HMAC-derived context keys...\n");
    init_context_key_cache_local();

    printf("\nConnecting Wi-Fi...\n");

    bool wifi_ok = wifi_init_sta();

    if (!wifi_ok) {
        printf("Wi-Fi connection failed. Check SSID/password/router.\n");

        while (1) {
            vTaskDelay(pdMS_TO_TICKS(1000));
        }
    }

    printf("\nWarming up for 3 seconds before web command mode...\n");
    vTaskDelay(pdMS_TO_TICKS(3000));

    command_mode_loop();

    while (1) {
        vTaskDelay(pdMS_TO_TICKS(1000));
    }
}