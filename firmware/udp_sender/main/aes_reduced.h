#ifndef AES_REDUCED_H
#define AES_REDUCED_H

#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

void aes128_encrypt_reduced(
    const uint8_t *plaintext,
    uint8_t *ciphertext,
    const uint8_t *key,
    int num_rounds
);

void aes128_validate_nist(void);

void aes128_validate_reduced_rounds(void);

void aes128_benchmark_rounds(int num_rounds, int num_blocks, int repetitions);

#ifdef __cplusplus
}
#endif

#endif