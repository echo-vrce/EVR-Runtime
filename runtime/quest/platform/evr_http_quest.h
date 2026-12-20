/* C ABI of crates/evr-http-quest (Rust static library libevr_http_quest.a). Used only by http_quest.cpp and
 * crypto_quest.cpp; the runtime calls evr::Http / evr::Sha256Hex instead. */
#pragma once
#include <stddef.h>
#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

/* 1 = the transfer completed (any HTTP status), 0 = it did not (connect, TLS, timeout, body over max_bytes).
 * *body is freed with evr_http_free(*body, *body_len); err (nullable) gets a NUL-terminated reason. */
int32_t evr_http_request(const char* method, const char* url, const char* bearer, const uint8_t* payload,
                         size_t payload_len, size_t max_bytes, int64_t* status, uint8_t** body, size_t* body_len,
                         char* err, size_t err_cap);
void evr_http_free(uint8_t* body, size_t len);
void evr_sha256(const uint8_t* data, size_t len, uint8_t out[32]);

#ifdef __cplusplus
}
#endif
