/* What PinWeaver needs from its chip, provided by the host: storage in the state directory,
 * a clock that starts at power-on, and OpenSSL. Behaviour follows ChromeOS's tpm2-simulator
 * (pinweaver_eal.cc), except that the device key is random per VM instead of a constant. */
#include "cros-tpm.h"
#include "pinweaver/pinweaver_eal.h"
#include <errno.h>
#include <fcntl.h>
#include <openssl/crypto.h>
#include <openssl/ec.h>
#include <openssl/evp.h>
#include <openssl/obj_mac.h>
#include <openssl/rand.h>
#include <string.h>
#include <sys/stat.h>
#include <time.h>
#include <unistd.h>

static int dir = -1;
static uint8_t device_key[32];
static time_t power_on;

static time_t now(void) { struct timespec t; clock_gettime(CLOCK_MONOTONIC, &t); return t.tv_sec; }

static int load(const char *name, void *buf, size_t size)
{
    uint8_t extra;
    int fd = openat(dir, name, O_RDONLY | O_CLOEXEC);
    if (fd < 0) return -1;
    int ok = read(fd, buf, size) == (ssize_t)size && read(fd, &extra, 1) == 0;
    close(fd);
    if (!ok) { fprintf(stderr, "cros-tpm: %s has the wrong size\n", name); errno = EINVAL; }
    return ok ? 0 : -1;
}

/* Replaces the file in one step, so a crash leaves either the old or the new contents. */
static int save(const char *name, const void *buf, size_t size)
{
    int fd = openat(dir, "new", O_WRONLY | O_CREAT | O_TRUNC | O_CLOEXEC, 0600);
    int ok = fd >= 0 && write(fd, buf, size) == (ssize_t)size && fsync(fd) == 0;
    if (fd >= 0 && close(fd)) ok = 0;
    if (ok && renameat(dir, "new", dir, name) == 0) return 0;
    fprintf(stderr, "cros-tpm: can't write %s: %s\n", name, strerror(errno));
    return -1;
}

int pw_host_open(int state_dirfd)
{
    dir = state_dirfd;
    if (load("device-key", device_key, sizeof(device_key)) == 0) return 0;
    /* Only a missing key may be created: a new key makes every stored PIN unusable. */
    if (errno != ENOENT) return -1;
    if (RAND_bytes(device_key, sizeof(device_key)) != 1) return -1;
    return save("device-key", device_key, sizeof(device_key));
}

/* Kept in a file: the VM can be stopped between the request and the next power-on. */
int pw_host_clear_requested(void) { return faccessat(dir, "clear-request", F_OK, 0) == 0; }
int pw_host_request_clear(int wanted)
{
    if (wanted) return save("clear-request", "", 0);
    return unlinkat(dir, "clear-request", 0) && errno != ENOENT ? -1 : 0;
}

void pw_host_power_on(void) { power_on = now(); }

uint64_t pinweaver_eal_seconds_since_boot(void) { return now() - power_on; }

int pinweaver_eal_sha256_init(pinweaver_eal_sha256_ctx_t *c) { return SHA256_Init(c) == 1 ? 0 : -1; }
int pinweaver_eal_sha256_update(pinweaver_eal_sha256_ctx_t *c, const void *d, size_t n) { return SHA256_Update(c, d, n) == 1 ? 0 : -1; }
int pinweaver_eal_sha256_final(pinweaver_eal_sha256_ctx_t *c, void *res) { return SHA256_Final(res, c) == 1 ? 0 : -1; }

int pinweaver_eal_hmac_sha256_init(pinweaver_eal_hmac_sha256_ctx_t *c, const void *key, size_t n)
{
    *c = HMAC_CTX_new();
    return *c && HMAC_Init_ex(*c, key, (int)n, EVP_sha256(), NULL) == 1 ? 0 : -1;
}
int pinweaver_eal_hmac_sha256_update(pinweaver_eal_hmac_sha256_ctx_t *c, const void *d, size_t n) { return HMAC_Update(*c, d, n) == 1 ? 0 : -1; }
int pinweaver_eal_hmac_sha256_final(pinweaver_eal_hmac_sha256_ctx_t *c, void *res)
{
    unsigned len;
    int ok = HMAC_Final(*c, res, &len) == 1;
    HMAC_CTX_free(*c);
    *c = NULL;
    return ok ? 0 : -1;
}

int pinweaver_eal_aes256_ctr(const void *key, size_t key_size, const void *iv, const void *data, size_t size, void *res)
{
    int n, last, ok;
    EVP_CIPHER_CTX *c;
    if (key_size != 32 || !(c = EVP_CIPHER_CTX_new())) return -1;
    ok = EVP_EncryptInit_ex(c, EVP_aes_256_ctr(), NULL, key, iv) == 1 && EVP_EncryptUpdate(c, res, &n, data, (int)size) == 1 &&
         EVP_EncryptFinal_ex(c, (uint8_t *)res + n, &last) == 1;
    EVP_CIPHER_CTX_free(c);
    return ok ? 0 : -1;
}
int pinweaver_eal_aes256_ctr_custom(const void *key, size_t key_size, const void *iv, const void *data, size_t size, void *res)
{
    return pinweaver_eal_aes256_ctr(key, key_size, iv, data, size, res);
}

int pinweaver_eal_safe_memcmp(const void *a, const void *b, size_t n) { return CRYPTO_memcmp(a, b, n) != 0; }
int pinweaver_eal_rand_bytes(void *buf, size_t n) { return RAND_bytes(buf, (int)n) == 1 ? 0 : -1; }

int pinweaver_eal_memcpy_s(void *dest, size_t destsz, const void *src, size_t count)
{
    if (!count) return 0;
    if (!dest) return EINVAL;
    if (!src || destsz < count) { memset(dest, 0, destsz); return src ? ERANGE : EINVAL; }
    memcpy(dest, src, count);
    return 0;
}

static int derive(const char *label, const uint8_t nonce[16], uint8_t out[32])
{
    pinweaver_eal_hmac_sha256_ctx_t c;
    if (pinweaver_eal_hmac_sha256_init(&c, device_key, sizeof(device_key))) return -1;
    int bad = pinweaver_eal_hmac_sha256_update(&c, label, 8) || pinweaver_eal_hmac_sha256_update(&c, nonce, 16);
    return pinweaver_eal_hmac_sha256_final(&c, out) || bad ? -1 : 0;
}
int pinweaver_eal_derive_keys(struct merkle_tree_t *t)
{
    return derive("WRAPWRAP", t->key_derivation_nonce, t->wrap_key) || derive("HMACHMAC", t->key_derivation_nonce, t->hmac_key) ? -1 : 0;
}
void pinweaver_eal_clear_keys(void) {}

/* Called once per power-on, so every call is a new boot. */
int pinweaver_eal_storage_init_state(uint8_t root[PW_HASH_SIZE], uint32_t *restart_count)
{
    struct pw_log_storage_t log;
    if (pinweaver_eal_storage_get_log(&log)) return -1;
    memcpy(root, log.entries[0].root, PW_HASH_SIZE);
    ++log.restart_count;
    if (pinweaver_eal_storage_set_log(&log)) return -1;
    *restart_count = log.restart_count;
    return 0;
}
int pinweaver_eal_storage_get_log(struct pw_log_storage_t *d) { return load("pinweaver-log", d, sizeof(*d)); }
int pinweaver_eal_storage_set_log(const struct pw_log_storage_t *d) { return save("pinweaver-log", d, sizeof(*d)); }
int pinweaver_eal_storage_get_tree_data(struct pw_long_term_storage_t *d) { return load("pinweaver-tree", d, sizeof(*d)); }
int pinweaver_eal_storage_set_tree_data(const struct pw_long_term_storage_t *d) { return save("pinweaver-tree", d, sizeof(*d)); }

int pinweaver_eal_storage_get_ba_pk(uint8_t channel, struct pw_ba_pk_t *pk)
{
    char name[24];
    snprintf(name, sizeof(name), "pinweaver-pk%u", channel);
    if (load(name, pk, sizeof(*pk)) == 0) return 0;
    return errno == ENOENT ? PW_ERR_BIO_AUTH_PK_NOT_ESTABLISHED : -1;
}
int pinweaver_eal_storage_set_ba_pk(uint8_t channel, const struct pw_ba_pk_t *pk)
{
    char name[24];
    snprintf(name, sizeof(name), "pinweaver-pk%u", channel);
    return save(name, pk, sizeof(*pk));
}

uint8_t pinweaver_eal_get_current_pcr_digest(const uint8_t bitmask[2], uint8_t out[32])
{
    SHA256_CTX c;
    uint8_t pcr[32];
    SHA256_Init(&c);
    for (unsigned i = 0; i < 16; i++)
        if (bitmask[i / 8] >> (i % 8) & 1) {
            if (tpm_read_pcr(i, pcr)) return 1;
            SHA256_Update(&c, pcr, sizeof(pcr));
        }
    SHA256_Final(out, &c);
    return 0;
}

/* New P-256 key; the secret is the shared point's x coordinate. */
int pinweaver_eal_ecdh_derive(const struct pw_ba_ecc_pt_t *in, void *secret, size_t *secret_size, struct pw_ba_ecc_pt_t *out)
{
    int ok = 0;
    EC_KEY *key = EC_KEY_new_by_curve_name(NID_X9_62_prime256v1);
    const EC_GROUP *g = key ? EC_KEY_get0_group(key) : NULL;
    EC_POINT *peer = g ? EC_POINT_new(g) : NULL;
    uint8_t p[65] = { 4 };
    memcpy(p + 1, in->x, 32);
    memcpy(p + 33, in->y, 32);
    if (peer && *secret_size >= 32 && EC_KEY_generate_key(key) == 1 && EC_POINT_oct2point(g, peer, p, sizeof(p), NULL) == 1 &&
        ECDH_compute_key(secret, 32, peer, key, NULL) == 32 &&
        EC_POINT_point2oct(g, EC_KEY_get0_public_key(key), POINT_CONVERSION_UNCOMPRESSED, p, sizeof(p), NULL) == sizeof(p)) {
        memcpy(out->x, p + 1, 32);
        memcpy(out->y, p + 33, 32);
        *secret_size = 32;
        ok = 1;
    }
    EC_POINT_free(peer);
    EC_KEY_free(key);
    return ok ? 0 : -1;
}
