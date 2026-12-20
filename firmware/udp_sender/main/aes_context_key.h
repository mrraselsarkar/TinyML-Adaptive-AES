#ifndef AES_CONTEXT_KEY_H
#define AES_CONTEXT_KEY_H

#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

/*
 * Derive a context-specific AES-128 key from:
 * - selected AES round count
 * - payload sensitivity class
 *
 * Output:
 * - aes_key_out must be 16 bytes
 */
void derive_aes_key_for_context(
    uint8_t selected_round,
    uint8_t sensitivity_class,
    uint8_t aes_key_out[16]
);

#ifdef __cplusplus
}
#endif

#endif