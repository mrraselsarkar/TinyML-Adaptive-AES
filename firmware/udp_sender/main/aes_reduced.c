#include "aes_reduced.h"

#include <stdio.h>
#include <stdint.h>
#include <string.h>

#include <math.h>

#include "esp_timer.h"
#include "xtensa/core-macros.h"

#include "freertos/FreeRTOS.h"
#include "freertos/task.h"

#define AES_BLOCK_SIZE 16
#define AES_128_KEY_SIZE 16
#define AES_EXPANDED_KEY_SIZE 176

static volatile uint8_t benchmark_sink = 0;

/* Standard AES S-box */
static const uint8_t sbox[256] = {
    0x63,0x7c,0x77,0x7b,0xf2,0x6b,0x6f,0xc5,0x30,0x01,0x67,0x2b,0xfe,0xd7,0xab,0x76,
    0xca,0x82,0xc9,0x7d,0xfa,0x59,0x47,0xf0,0xad,0xd4,0xa2,0xaf,0x9c,0xa4,0x72,0xc0,
    0xb7,0xfd,0x93,0x26,0x36,0x3f,0xf7,0xcc,0x34,0xa5,0xe5,0xf1,0x71,0xd8,0x31,0x15,
    0x04,0xc7,0x23,0xc3,0x18,0x96,0x05,0x9a,0x07,0x12,0x80,0xe2,0xeb,0x27,0xb2,0x75,
    0x09,0x83,0x2c,0x1a,0x1b,0x6e,0x5a,0xa0,0x52,0x3b,0xd6,0xb3,0x29,0xe3,0x2f,0x84,
    0x53,0xd1,0x00,0xed,0x20,0xfc,0xb1,0x5b,0x6a,0xcb,0xbe,0x39,0x4a,0x4c,0x58,0xcf,
    0xd0,0xef,0xaa,0xfb,0x43,0x4d,0x33,0x85,0x45,0xf9,0x02,0x7f,0x50,0x3c,0x9f,0xa8,
    0x51,0xa3,0x40,0x8f,0x92,0x9d,0x38,0xf5,0xbc,0xb6,0xda,0x21,0x10,0xff,0xf3,0xd2,
    0xcd,0x0c,0x13,0xec,0x5f,0x97,0x44,0x17,0xc4,0xa7,0x7e,0x3d,0x64,0x5d,0x19,0x73,
    0x60,0x81,0x4f,0xdc,0x22,0x2a,0x90,0x88,0x46,0xee,0xb8,0x14,0xde,0x5e,0x0b,0xdb,
    0xe0,0x32,0x3a,0x0a,0x49,0x06,0x24,0x5c,0xc2,0xd3,0xac,0x62,0x91,0x95,0xe4,0x79,
    0xe7,0xc8,0x37,0x6d,0x8d,0xd5,0x4e,0xa9,0x6c,0x56,0xf4,0xea,0x65,0x7a,0xae,0x08,
    0xba,0x78,0x25,0x2e,0x1c,0xa6,0xb4,0xc6,0xe8,0xdd,0x74,0x1f,0x4b,0xbd,0x8b,0x8a,
    0x70,0x3e,0xb5,0x66,0x48,0x03,0xf6,0x0e,0x61,0x35,0x57,0xb9,0x86,0xc1,0x1d,0x9e,
    0xe1,0xf8,0x98,0x11,0x69,0xd9,0x8e,0x94,0x9b,0x1e,0x87,0xe9,0xce,0x55,0x28,0xdf,
    0x8c,0xa1,0x89,0x0d,0xbf,0xe6,0x42,0x68,0x41,0x99,0x2d,0x0f,0xb0,0x54,0xbb,0x16
};

static const uint8_t rcon[11] = {
    0x00, 0x01, 0x02, 0x04, 0x08, 0x10, 0x20, 0x40, 0x80, 0x1B, 0x36
};

static uint8_t xtime(uint8_t x)
{
    return (uint8_t)((x << 1) ^ (((x >> 7) & 1U) * 0x1B));
}

static void add_round_key(uint8_t state[16], const uint8_t *round_key)
{
    for (int i = 0; i < 16; i++) {
        state[i] ^= round_key[i];
    }
}

static void sub_bytes(uint8_t state[16])
{
    for (int i = 0; i < 16; i++) {
        state[i] = sbox[state[i]];
    }
}

static void shift_rows(uint8_t state[16])
{
    uint8_t tmp;

    /* Row 1 shift left by 1 */
    tmp = state[1];
    state[1] = state[5];
    state[5] = state[9];
    state[9] = state[13];
    state[13] = tmp;

    /* Row 2 shift left by 2 */
    tmp = state[2];
    state[2] = state[10];
    state[10] = tmp;

    tmp = state[6];
    state[6] = state[14];
    state[14] = tmp;

    /* Row 3 shift left by 3 */
    tmp = state[15];
    state[15] = state[11];
    state[11] = state[7];
    state[7] = state[3];
    state[3] = tmp;
}

static void mix_columns(uint8_t state[16])
{
    for (int c = 0; c < 4; c++) {
        uint8_t *col = &state[c * 4];

        uint8_t a0 = col[0];
        uint8_t a1 = col[1];
        uint8_t a2 = col[2];
        uint8_t a3 = col[3];

        uint8_t t = (uint8_t)(a0 ^ a1 ^ a2 ^ a3);
        uint8_t u = a0;

        col[0] ^= t ^ xtime((uint8_t)(a0 ^ a1));
        col[1] ^= t ^ xtime((uint8_t)(a1 ^ a2));
        col[2] ^= t ^ xtime((uint8_t)(a2 ^ a3));
        col[3] ^= t ^ xtime((uint8_t)(a3 ^ u));
    }
}

static void key_expansion(const uint8_t key[16], uint8_t round_keys[176])
{
    memcpy(round_keys, key, 16);

    uint8_t temp[4];
    int bytes_generated = 16;
    int rcon_iter = 1;

    while (bytes_generated < AES_EXPANDED_KEY_SIZE) {
        for (int i = 0; i < 4; i++) {
            temp[i] = round_keys[bytes_generated - 4 + i];
        }

        if (bytes_generated % 16 == 0) {
            /* RotWord */
            uint8_t k = temp[0];
            temp[0] = temp[1];
            temp[1] = temp[2];
            temp[2] = temp[3];
            temp[3] = k;

            /* SubWord */
            temp[0] = sbox[temp[0]];
            temp[1] = sbox[temp[1]];
            temp[2] = sbox[temp[2]];
            temp[3] = sbox[temp[3]];

            temp[0] ^= rcon[rcon_iter];
            rcon_iter++;
        }

        for (int i = 0; i < 4; i++) {
            round_keys[bytes_generated] =
                (uint8_t)(round_keys[bytes_generated - 16] ^ temp[i]);
            bytes_generated++;
        }
    }
}

void aes128_encrypt_reduced(
    const uint8_t *plaintext,
    uint8_t *ciphertext,
    const uint8_t *key,
    int num_rounds
)
{
    if (plaintext == NULL || ciphertext == NULL || key == NULL) {
        return;
    }

    if (num_rounds < 7 || num_rounds > 10) {
        memset(ciphertext, 0, AES_BLOCK_SIZE);
        return;
    }

    uint8_t state[16];
    uint8_t round_keys[AES_EXPANDED_KEY_SIZE];

    memcpy(state, plaintext, AES_BLOCK_SIZE);
    key_expansion(key, round_keys);

    /* Initial AddRoundKey */
    add_round_key(state, &round_keys[0]);

    /*
     * Reduced-round AES definition:
     * Rounds 1 to N-1:
     *   SubBytes, ShiftRows, MixColumns, AddRoundKey
     * Final round N:
     *   SubBytes, ShiftRows, AddRoundKey
     */
    for (int round = 1; round < num_rounds; round++) {
        sub_bytes(state);
        shift_rows(state);
        mix_columns(state);
        add_round_key(state, &round_keys[round * 16]);
    }

    /* Final round: no MixColumns */
    sub_bytes(state);
    shift_rows(state);
    add_round_key(state, &round_keys[num_rounds * 16]);

    memcpy(ciphertext, state, AES_BLOCK_SIZE);
}

static void print_hex16(const uint8_t data[16])
{
    for (int i = 0; i < 16; i++) {
        printf("%02x", data[i]);
    }
}

void aes128_validate_nist(void)
{
    const uint8_t key[16] = {
        0x00,0x01,0x02,0x03,
        0x04,0x05,0x06,0x07,
        0x08,0x09,0x0a,0x0b,
        0x0c,0x0d,0x0e,0x0f
    };

    const uint8_t plaintext[16] = {
        0x00,0x11,0x22,0x33,
        0x44,0x55,0x66,0x77,
        0x88,0x99,0xaa,0xbb,
        0xcc,0xdd,0xee,0xff
    };

    const uint8_t expected[16] = {
        0x69,0xc4,0xe0,0xd8,
        0x6a,0x7b,0x04,0x30,
        0xd8,0xcd,0xb7,0x80,
        0x70,0xb4,0xc5,0x5a
    };

    uint8_t ciphertext[16];

    aes128_encrypt_reduced(plaintext, ciphertext, key, 10);

    printf("AES-128 10-round NIST validation: ");

    if (memcmp(ciphertext, expected, 16) == 0) {
        printf("PASS\n");
    } else {
        printf("FAIL\n");
        printf("Expected: ");
        print_hex16(expected);
        printf("\nGot:      ");
        print_hex16(ciphertext);
        printf("\n");
    }
}

void aes128_validate_reduced_rounds(void)
{
    const uint8_t key[16] = {
        0x00,0x01,0x02,0x03,
        0x04,0x05,0x06,0x07,
        0x08,0x09,0x0a,0x0b,
        0x0c,0x0d,0x0e,0x0f
    };

    const uint8_t plaintext[16] = {
        0x00,0x11,0x22,0x33,
        0x44,0x55,0x66,0x77,
        0x88,0x99,0xaa,0xbb,
        0xcc,0xdd,0xee,0xff
    };

    /*
     * Expected outputs for the reduced-round definition:
     *
     * Initial AddRoundKey
     * Rounds 1 to N-1:
     *     SubBytes, ShiftRows, MixColumns, AddRoundKey
     * Final round N:
     *     SubBytes, ShiftRows, AddRoundKey
     *
     * For N=10, this matches standard AES-128.
     */
    const uint8_t expected_7[16] = {
        0xa0,0xa1,0x62,0x56,
        0x8b,0xe9,0x68,0x8d,
        0x0f,0x93,0x27,0x63,
        0x11,0xbc,0x95,0x6a
    };

    const uint8_t expected_8[16] = {
        0x79,0x5f,0xa5,0xf5,
        0x12,0xe0,0xda,0xcf,
        0x6d,0xbe,0xea,0x93,
        0x58,0xa8,0x7e,0x47
    };

    const uint8_t expected_9[16] = {
        0x00,0x40,0xa2,0x70,
        0x9b,0x25,0xcd,0xdd,
        0x86,0x28,0x19,0x92,
        0x1f,0x3d,0xe7,0x61
    };

    const uint8_t expected_10[16] = {
        0x69,0xc4,0xe0,0xd8,
        0x6a,0x7b,0x04,0x30,
        0xd8,0xcd,0xb7,0x80,
        0x70,0xb4,0xc5,0x5a
    };

    const uint8_t *expected_list[4] = {
        expected_7,
        expected_8,
        expected_9,
        expected_10
    };

    const int rounds_list[4] = {7, 8, 9, 10};

    uint8_t ciphertext[16];

    printf("\nReduced-round AES validation:\n");

    for (int i = 0; i < 4; i++) {
        int rounds = rounds_list[i];
        const uint8_t *expected = expected_list[i];

        aes128_encrypt_reduced(plaintext, ciphertext, key, rounds);

        printf("AES-128 %d-round validation: ", rounds);

        if (memcmp(ciphertext, expected, 16) == 0) {
            printf("PASS\n");
        } else {
            printf("FAIL\n");
            printf("Expected: ");
            print_hex16(expected);
            printf("\nGot:      ");
            print_hex16(ciphertext);
            printf("\n");
        }
    }
}

void aes128_benchmark_rounds(int num_rounds, int num_blocks, int repetitions)
{
    const uint8_t key[16] = {
        0x00,0x01,0x02,0x03,
        0x04,0x05,0x06,0x07,
        0x08,0x09,0x0a,0x0b,
        0x0c,0x0d,0x0e,0x0f
    };

    uint8_t plaintext[16] = {
        0x00,0x11,0x22,0x33,
        0x44,0x55,0x66,0x77,
        0x88,0x99,0xaa,0xbb,
        0xcc,0xdd,0xee,0xff
    };

    uint8_t ciphertext[16];

    if (num_rounds < 7 || num_rounds > 10 || num_blocks <= 0 || repetitions <= 1) {
        printf("Invalid benchmark parameters\n");
        return;
    }

    double cycles_values[64];
    double time_values[64];
    double throughput_values[64];

    if (repetitions > 64) {
        printf("Repetitions too high. Max supported = 64\n");
        return;
    }

    /* Warm-up */
    for (int i = 0; i < 1000; i++) {
        aes128_encrypt_reduced(plaintext, ciphertext, key, num_rounds);
        benchmark_sink ^= ciphertext[0];
        plaintext[0]++;
    }

    for (int rep = 0; rep < repetitions; rep++) {
        uint32_t cycle_start = xthal_get_ccount();
        int64_t time_start_us = esp_timer_get_time();

        for (int i = 0; i < num_blocks; i++) {
            aes128_encrypt_reduced(plaintext, ciphertext, key, num_rounds);

            /*
             * Prevent compiler from treating the loop as removable.
             * Also vary plaintext slightly between blocks.
             */
            benchmark_sink ^= ciphertext[0];
            plaintext[0]++;
        }

        int64_t time_end_us = esp_timer_get_time();
        uint32_t cycle_end = xthal_get_ccount();

        uint32_t total_cycles = cycle_end - cycle_start;
        int64_t total_time_us = time_end_us - time_start_us;

        double cycles_per_block = (double)total_cycles / (double)num_blocks;
        double time_us_per_block = (double)total_time_us / (double)num_blocks;

        /*
         * Throughput in kilobits per second:
         * one AES block = 16 bytes = 128 bits.
         * kbps = bits_per_block / time_us_per_block * 1000.
         */
        double throughput_kbps = (128.0 / time_us_per_block) * 1000.0;

        cycles_values[rep] = cycles_per_block;
        time_values[rep] = time_us_per_block;
        throughput_values[rep] = throughput_kbps;

        printf(
            "%d,%d,%d,%lu,%lld,%.2f,%.4f,%.2f\n",
            num_rounds,
            rep,
            num_blocks,
            (unsigned long)total_cycles,
            (long long)total_time_us,
            cycles_per_block,
            time_us_per_block,
            throughput_kbps
        );

        /* Yield to FreeRTOS so the watchdog does not trigger. */
        vTaskDelay(pdMS_TO_TICKS(10));
    }

    double cycles_sum = 0.0;
    double time_sum = 0.0;
    double throughput_sum = 0.0;

    for (int i = 0; i < repetitions; i++) {
        cycles_sum += cycles_values[i];
        time_sum += time_values[i];
        throughput_sum += throughput_values[i];
    }

    double cycles_mean = cycles_sum / repetitions;
    double time_mean = time_sum / repetitions;
    double throughput_mean = throughput_sum / repetitions;

    double cycles_sq_sum = 0.0;
    double time_sq_sum = 0.0;
    double throughput_sq_sum = 0.0;

    for (int i = 0; i < repetitions; i++) {
        cycles_sq_sum += (cycles_values[i] - cycles_mean) * (cycles_values[i] - cycles_mean);
        time_sq_sum += (time_values[i] - time_mean) * (time_values[i] - time_mean);
        throughput_sq_sum += (throughput_values[i] - throughput_mean) * (throughput_values[i] - throughput_mean);
    }

    double cycles_sd = sqrt(cycles_sq_sum / (repetitions - 1));
    double time_sd = sqrt(time_sq_sum / (repetitions - 1));
    double throughput_sd = sqrt(throughput_sq_sum / (repetitions - 1));

    printf(
        "SUMMARY,%d,%d,cycles_mean,%.2f,cycles_sd,%.2f,time_us_mean,%.4f,time_us_sd,%.4f,throughput_kbps_mean,%.2f,throughput_kbps_sd,%.2f\n",
        num_rounds,
        repetitions,
        cycles_mean,
        cycles_sd,
        time_mean,
        time_sd,
        throughput_mean,
        throughput_sd
    );
}