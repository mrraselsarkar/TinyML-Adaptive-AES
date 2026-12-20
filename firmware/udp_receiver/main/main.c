#include <stdio.h>
#include <string.h>
#include <stdint.h>
#include <stdbool.h>
#include <errno.h>

#include "freertos/FreeRTOS.h"
#include "freertos/event_groups.h"
#include "freertos/task.h"

#include "esp_event.h"
#include "esp_log.h"
#include "esp_netif.h"
#include "esp_system.h"
#include "esp_wifi.h"
#include "nvs_flash.h"

#include "lwip/sockets.h"
#include "lwip/netdb.h"
#include "lwip/inet.h"

#include "aes_reduced.h"
#include "aes_context_key.h"

/*
 * ============================================================
 * ESP32 Adaptive UDP Receiver with Cached HMAC-derived AES Keys
 * Multi-block dashboard version
 * ============================================================
 *
 * This receiver:
 *   - connects to Wi-Fi
 *   - listens on UDP port 5000
 *   - receives adaptive encrypted packets from sender
 *   - supports up to 256-byte ciphertext payloads
 *   - sends ACK immediately after packet ID is read
 *   - decrypts multiple AES blocks using cached K[selected_round, sensitivity]
 *   - prints receiver CSV line for backend/dashboard
 *
 * It must use the same:
 *   - aes_context_key.c
 *   - master key
 *   - HMAC label format
 *   - packet structure
 * as the sender.
 */

/* =========================
 * Wi-Fi configuration
 * ========================= */

#define WIFI_SSID      "YOUR_WIFI_SSID"      /* set before flashing */
#define WIFI_PASSWORD  "YOUR_WIFI_PASSWORD"  /* set before flashing */

#define UDP_LISTEN_PORT 5000

#define WIFI_CONNECTED_BIT BIT0
#define WIFI_FAIL_BIT      BIT1

/* =========================
 * Multi-block payload config
 * Must match sender.
 * ========================= */

#define AES_BLOCK_SIZE        16
#define MAX_PAYLOAD_BYTES     256
#define MAX_PAYLOAD_BLOCKS    (MAX_PAYLOAD_BYTES / AES_BLOCK_SIZE)

/*
 * Packet is approximately 275 bytes.
 * Keep receive buffer larger than the maximum packet.
 */
#define RX_BUFFER_SIZE        512

/* =========================
 * Cached context-key config
 * ========================= */

#define NUM_ROUND_OPTIONS 4
#define NUM_SENS_CLASSES  4

static const int round_options[NUM_ROUND_OPTIONS] = {7, 8, 9, 10};

static uint8_t context_key_cache[NUM_ROUND_OPTIONS][NUM_SENS_CLASSES][16];
static bool context_key_cache_ready = false;

/* =========================
 * Globals
 * ========================= */

static const char *TAG = "ADAPTIVE_RX";

static EventGroupHandle_t wifi_event_group;
static int wifi_retry_count = 0;
static const int max_wifi_retries = 10;

/* =========================
 * Packet structures
 * Must match sender exactly.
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

#define ADAPTIVE_PACKET_HEADER_SIZE \
    (sizeof(adaptive_udp_packet_t) - MAX_PAYLOAD_BYTES)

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

static bool is_valid_round(int round)
{
    return round == 7 || round == 8 || round == 9 || round == 10;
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
     * Prints only first 4 bytes of cached context key.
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
 * Print helpers
 * -------------------------------------------------------------------------- */

static void print_hex_short(const uint8_t *data, int len)
{
    /*
     * For dashboard readability, print up to first 64 ciphertext bytes.
     * If the message is longer, append "...".
     */
    int print_len = len;

    if (print_len > 64) {
        print_len = 64;
    }

    for (int i = 0; i < print_len; i++) {
        printf("%02x", data[i]);
    }

    if (len > print_len) {
        printf("...");
    }
}

static void print_decrypted_text_variable(
    const uint8_t *decrypted,
    int payload_len
)
{
    /*
     * Print up to payload_len as comma-free printable text.
     * Non-printable characters are dots.
     * CSV-breaking characters are replaced.
     */
    int print_len = payload_len;

    if (print_len < 0) {
        print_len = 0;
    }

    if (print_len > MAX_PAYLOAD_BYTES) {
        print_len = MAX_PAYLOAD_BYTES;
    }

    for (int i = 0; i < print_len; i++) {
        if (decrypted[i] >= 32 && decrypted[i] <= 126) {
            char c = (char)decrypted[i];

            if (c == ',' || c == '|') {
                printf("_");
            } else {
                printf("%c", c);
            }

        } else {
            printf(".");
        }
    }

    /*
     * If payload_len is zero for any reason, print a placeholder so the CSV
     * field is not empty.
     */
    if (print_len == 0) {
        printf(".");
    }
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
        ESP_LOGI(TAG, "Receiver IP address: " IPSTR, IP2STR(&event->ip_info.ip));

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

    strncpy(
        (char *)wifi_config.sta.ssid,
        WIFI_SSID,
        sizeof(wifi_config.sta.ssid)
    );

    strncpy(
        (char *)wifi_config.sta.password,
        WIFI_PASSWORD,
        sizeof(wifi_config.sta.password)
    );

    wifi_config.sta.threshold.authmode = WIFI_AUTH_WPA2_PSK;
    wifi_config.sta.pmf_cfg.capable = true;
    wifi_config.sta.pmf_cfg.required = false;

    ESP_ERROR_CHECK(esp_wifi_set_mode(WIFI_MODE_STA));
    ESP_ERROR_CHECK(esp_wifi_set_config(WIFI_IF_STA, &wifi_config));
    ESP_ERROR_CHECK(esp_wifi_start());

    /*
     * Disable Wi-Fi power saving on receiver.
     * This helps reduce ACK delay and RTT variation.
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
 * UDP receiver task
 * -------------------------------------------------------------------------- */

static void udp_receiver_task(void *pvParameters)
{
    uint8_t rx_buffer[RX_BUFFER_SIZE];

    struct sockaddr_in listen_addr;
    memset(&listen_addr, 0, sizeof(listen_addr));

    listen_addr.sin_family = AF_INET;
    listen_addr.sin_addr.s_addr = htonl(INADDR_ANY);
    listen_addr.sin_port = htons(UDP_LISTEN_PORT);

    int sock = socket(AF_INET, SOCK_DGRAM, IPPROTO_IP);

    if (sock < 0) {
        ESP_LOGE(TAG, "Unable to create UDP socket. errno=%d", errno);
        vTaskDelete(NULL);
        return;
    }

    ESP_LOGI(TAG, "UDP socket created");

    int bind_result = bind(
        sock,
        (struct sockaddr *)&listen_addr,
        sizeof(listen_addr)
    );

    if (bind_result < 0) {
        ESP_LOGE(TAG, "Socket bind failed. errno=%d", errno);
        close(sock);
        vTaskDelete(NULL);
        return;
    }

    ESP_LOGI(TAG, "Listening on UDP port %d", UDP_LISTEN_PORT);

    printf("\nReceiver ready.\n");
    printf("Waiting for adaptive encrypted UDP packets on port %d...\n", UDP_LISTEN_PORT);

    /*
     * IMPORTANT:
     * Keep this CSV format unchanged because backend parser expects 17 fields.
     */
    printf("ADAPTIVE_RX_DECRYPTED_HEADER,packet_id,selected_round,min_round,valid,sensitivity,message_type,battery_mV,battery_level,threat_score,payload_len,rx_bytes,sender_ip,sender_port,ciphertext_hex,decrypted_text,ack_sent\n");

    while (1) {
        struct sockaddr_in source_addr;
        socklen_t socklen = sizeof(source_addr);

        int rx_len = recvfrom(
            sock,
            rx_buffer,
            sizeof(rx_buffer),
            0,
            (struct sockaddr *)&source_addr,
            &socklen
        );

        if (rx_len < 0) {
            ESP_LOGE(TAG, "recvfrom failed. errno=%d", errno);
            continue;
        }

        char sender_ip[INET_ADDRSTRLEN];

        inet_ntoa_r(
            source_addr.sin_addr,
            sender_ip,
            sizeof(sender_ip)
        );

        int sender_port = ntohs(source_addr.sin_port);

        if (rx_len < (int)ADAPTIVE_PACKET_HEADER_SIZE) {
            printf("RX_UNKNOWN,%d,%s,%d,0\n",
                   rx_len,
                   sender_ip,
                   sender_port);
            fflush(stdout);
            continue;
        }

        adaptive_udp_packet_t *packet = (adaptive_udp_packet_t *)rx_buffer;

        /*
         * Send ACK before decrypting and printing.
         * This keeps sender-side UDP RTT cleaner.
         */
        udp_ack_packet_t ack;
        memset(&ack, 0, sizeof(ack));
        ack.packet_id = packet->packet_id;
        ack.ack_code = 1;

        int sent = sendto(
            sock,
            &ack,
            sizeof(ack),
            0,
            (struct sockaddr *)&source_addr,
            sizeof(source_addr)
        );

        int ack_sent = 0;

        if (sent < 0) {
            ESP_LOGE(TAG, "ACK send failed. errno=%d", errno);
            ack_sent = 0;
        } else {
            ack_sent = 1;
        }

        float battery_level =
            (float)packet->battery_level_milli / 1000.0f;

        float threat_score =
            (float)packet->threat_score_milli / 1000.0f;

        uint8_t payload_blocks = packet->payload_blocks;
        uint16_t payload_len = packet->payload_len;

        int ciphertext_len = (int)payload_blocks * AES_BLOCK_SIZE;

        bool packet_valid_for_decrypt = true;

        if (!is_valid_round(packet->selected_round)) {
            packet_valid_for_decrypt = false;
        }

        if (packet->sensitivity_class >= NUM_SENS_CLASSES) {
            packet_valid_for_decrypt = false;
        }

        if (payload_blocks < 1 || payload_blocks > MAX_PAYLOAD_BLOCKS) {
            packet_valid_for_decrypt = false;
        }

        if (payload_len > MAX_PAYLOAD_BYTES) {
            packet_valid_for_decrypt = false;
        }

        if (payload_len > ciphertext_len) {
            packet_valid_for_decrypt = false;
        }

        if (rx_len < (int)(ADAPTIVE_PACKET_HEADER_SIZE + ciphertext_len)) {
            packet_valid_for_decrypt = false;
        }

        if (!packet_valid_for_decrypt) {
            printf("RX_PACKET_ERROR,%lu,selected_round,%u,sensitivity,%u,payload_len,%u,payload_blocks,%u,rx_len,%d\n",
                   (unsigned long)packet->packet_id,
                   packet->selected_round,
                   packet->sensitivity_class,
                   payload_len,
                   payload_blocks,
                   rx_len);

            /*
             * Still print a receiver row so backend/dashboard can show something.
             */
            printf("ADAPTIVE_RX_DECRYPTED,%lu,%u,%u,%u,%u,%u,%u,%.3f,%.3f,%u,%d,%s,%d,",
                   (unsigned long)packet->packet_id,
                   packet->selected_round,
                   packet->min_round,
                   packet->valid,
                   packet->sensitivity_class,
                   packet->message_type,
                   packet->battery_mV,
                   battery_level,
                   threat_score,
                   payload_len,
                   rx_len,
                   sender_ip,
                   sender_port);

            print_hex_short(packet->ciphertext, 16);
            printf(",PACKET_ERROR,%d\n", ack_sent);
            fflush(stdout);

            continue;
        }

        const uint8_t *context_key = get_cached_key_for_context_local(
            packet->selected_round,
            packet->sensitivity_class
        );

        if (context_key == NULL) {
            printf("KEY_CACHE_ERROR_RX,%lu,%u,%u\n",
                   (unsigned long)packet->packet_id,
                   packet->selected_round,
                   packet->sensitivity_class);

            printf("ADAPTIVE_RX_DECRYPTED,%lu,%u,%u,%u,%u,%u,%u,%.3f,%.3f,%u,%d,%s,%d,",
                   (unsigned long)packet->packet_id,
                   packet->selected_round,
                   packet->min_round,
                   packet->valid,
                   packet->sensitivity_class,
                   packet->message_type,
                   packet->battery_mV,
                   battery_level,
                   threat_score,
                   payload_len,
                   rx_len,
                   sender_ip,
                   sender_port);

            print_hex_short(packet->ciphertext, ciphertext_len);
            printf(",KEY_CACHE_ERROR,%d\n", ack_sent);
            fflush(stdout);

            continue;
        }

        /*
         * Debug only.
         * This should match sender KEY_CTX_TX for the same packet,
         * selected round and sensitivity.
         */
        print_key_fingerprint(
            "KEY_CTX_RX",
            packet->packet_id,
            packet->selected_round,
            packet->sensitivity_class,
            context_key
        );

        uint8_t decrypted[MAX_PAYLOAD_BYTES];
        memset(decrypted, 0, sizeof(decrypted));

        /*
         * Multi-block AES decryption.
         */
        for (int b = 0; b < payload_blocks; b++) {
            aes128_decrypt_reduced(
                &packet->ciphertext[b * AES_BLOCK_SIZE],
                &decrypted[b * AES_BLOCK_SIZE],
                context_key,
                packet->selected_round
            );
        }

        /*
         * Debug/status line.
         * Backend will ignore this unless parser support is added.
         */
        printf("PAYLOAD_INFO_RX,%lu,%u,%u,%u\n",
               (unsigned long)packet->packet_id,
               (unsigned int)payload_len,
               (unsigned int)payload_blocks,
               (unsigned int)ciphertext_len);

        /*
         * IMPORTANT:
         * Keep this CSV row exactly compatible with backend parser:
         *
         * ADAPTIVE_RX_DECRYPTED,
         * packet_id,selected_round,min_round,valid,
         * sensitivity,message_type,battery_mV,battery_level,threat_score,
         * payload_len,rx_bytes,sender_ip,sender_port,ciphertext_hex,
         * decrypted_text,ack_sent
         */
        printf("ADAPTIVE_RX_DECRYPTED,%lu,%u,%u,%u,%u,%u,%u,%.3f,%.3f,%u,%d,%s,%d,",
               (unsigned long)packet->packet_id,
               packet->selected_round,
               packet->min_round,
               packet->valid,
               packet->sensitivity_class,
               packet->message_type,
               packet->battery_mV,
               battery_level,
               threat_score,
               payload_len,
               rx_len,
               sender_ip,
               sender_port);

        print_hex_short(packet->ciphertext, ciphertext_len);

        printf(",");

        print_decrypted_text_variable(
            decrypted,
            payload_len
        );

        printf(",%d\n", ack_sent);
        fflush(stdout);
    }

    close(sock);
    vTaskDelete(NULL);
}

/* --------------------------------------------------------------------------
 * app_main
 * -------------------------------------------------------------------------- */

void app_main(void)
{
    printf("\n\n===== ESP32 Adaptive UDP Receiver with Cached Context Keys - Multi-block Mode =====\n");

    esp_err_t ret = nvs_flash_init();

    if (ret == ESP_ERR_NVS_NO_FREE_PAGES ||
        ret == ESP_ERR_NVS_NEW_VERSION_FOUND) {
        ESP_ERROR_CHECK(nvs_flash_erase());
        ret = nvs_flash_init();
    }

    ESP_ERROR_CHECK(ret);

    printf("\nAES validation on receiver:\n");
    aes128_validate_nist();
    aes128_validate_reduced_rounds();

    printf("\nInitialising cached HMAC-derived context keys on receiver...\n");
    init_context_key_cache_local();

    bool wifi_ok = wifi_init_sta();

    if (!wifi_ok) {
        printf("Wi-Fi connection failed. Check SSID/password/router.\n");

        while (1) {
            vTaskDelay(pdMS_TO_TICKS(1000));
        }
    }

    xTaskCreate(
        udp_receiver_task,
        "udp_receiver_task",
        8192,
        NULL,
        5,
        NULL
    );
}