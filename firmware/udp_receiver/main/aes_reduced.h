#ifndef AES_REDUCED_H
#define AES_REDUCED_H

#include <stdint.h>
#include <stdbool.h>

void aes128_encrypt_reduced(
    const uint8_t input[16],
    uint8_t output[16],
    const uint8_t key[16],
    int rounds
);

void aes128_decrypt_reduced(
    const uint8_t input[16],
    uint8_t output[16],
    const uint8_t key[16],
    int rounds
);

bool aes128_validate_nist(void);
bool aes128_validate_reduced_rounds(void);
bool aes128_validate_reduced_round_decrypt(void);

#endif