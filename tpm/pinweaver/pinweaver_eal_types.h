/* Host types for PinWeaver, used by cros-tpm. */
#ifndef __PINWEAVER_EAL_TYPES_H
#define __PINWEAVER_EAL_TYPES_H
#include <openssl/hmac.h>
#include <openssl/sha.h>
#include <stdio.h>
#ifndef __packed
#define __packed __attribute__((packed))
#endif
#ifndef __aligned
#define __aligned(x) __attribute__((aligned(x)))
#endif
#define PINWEAVER_EAL_INFO(...) (fprintf(stderr, "cros-tpm: " __VA_ARGS__), fputc('\n', stderr))
typedef SHA256_CTX pinweaver_eal_sha256_ctx_t;
typedef HMAC_CTX *pinweaver_eal_hmac_sha256_ctx_t;
#endif
