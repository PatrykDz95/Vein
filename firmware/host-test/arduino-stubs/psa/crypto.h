#pragma once
#include <stddef.h>
#include <stdint.h>
typedef int32_t psa_status_t;
typedef uint32_t psa_key_id_t, psa_algorithm_t, psa_key_usage_t;
typedef uint16_t psa_key_type_t;
struct psa_key_attributes_t { int type; };
#define PSA_SUCCESS 0
#define PSA_KEY_ATTRIBUTES_INIT {0}
#define PSA_KEY_TYPE_AES 0x2400
#define PSA_ALG_ECB_NO_PADDING 0x04404400
#define PSA_ALG_SHA_256 0x02000009
#define PSA_ALG_SHA_384 0x0200000a
#define PSA_KEY_USAGE_ENCRYPT 0x100
psa_status_t psa_crypto_init(void);
void psa_set_key_type(psa_key_attributes_t* attributes, psa_key_type_t type);
void psa_set_key_algorithm(psa_key_attributes_t* attributes, psa_algorithm_t alg);
void psa_set_key_usage_flags(psa_key_attributes_t* attributes, psa_key_usage_t usage);
psa_status_t psa_import_key(const psa_key_attributes_t* attributes, const uint8_t* data, size_t data_length, psa_key_id_t* key);
psa_status_t psa_destroy_key(psa_key_id_t key);
psa_status_t psa_hash_compute(psa_algorithm_t alg, const uint8_t* input, size_t input_length, uint8_t* hash, size_t hash_size, size_t* hash_length);
