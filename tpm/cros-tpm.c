/* cros-tpm: the TPM a Chromebook has, for QEMU.
 *
 *   QEMU (-tpmdev emulator) <-> cros-tpm <-> swtpm
 *
 * swtpm is a standard TPM 2.0. ChromeOS also needs PinWeaver, a Google chip feature that checks
 * PINs and limits wrong guesses, and expects the firmware to have set the TPM up. This helper
 * answers the PinWeaver commands itself, does the firmware's part at every power-on, and passes
 * everything else through. It serves one QEMU process and exits with it. */
#include "cros-tpm.h"
#include "pinweaver/pinweaver.h"
#include <arpa/inet.h>
#include <errno.h>
#include <fcntl.h>
#include <getopt.h>
#include <openssl/sha.h>
#include <poll.h>
#include <signal.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/file.h>
#include <sys/socket.h>
#include <sys/stat.h>
#include <sys/un.h>
#include <sys/wait.h>
#include <unistd.h>

enum { CMD_INIT = 2, CMD_SET_DATAFD = 0x10 };                      /* QEMU's backends/tpm/tpm_ioctl.h */
enum { ST_NO_SESSIONS = 0x8001, ST_SESSIONS = 0x8002, RH_PLATFORM = 0x4000000c, RS_PW = 0x40000009, ALG_SHA256 = 0xb };
enum { CC_HierarchyControl = 0x121, CC_Clear = 0x126, CC_ClearControl = 0x127, CC_NV_DefineSpace = 0x12a, CC_NV_Write = 0x137, CC_NV_WriteLock = 0x138, CC_Startup = 0x144,
       CC_GetCapability = 0x17a, CC_PCR_Read = 0x17e, CC_PCR_Extend = 0x182, CC_Vendor = 0x20000000, CC_SetLocality = 0x20001000 };
enum { RC_FAILURE = 0x101, RC_COMMAND_SIZE = 0x142, RC_NV_DEFINED = 0x14c, PINWEAVER = 37, CLEAR = 0x434c, HDR = 10, MAX = 4096 };
enum { CAP_TPM_PROPERTIES = 6, PT_MANUFACTURER = 0x105, SIMULATOR = 0x53494d55 /* SIMU */ };
#define FW_INDEX 0x1001007u     /* the firmware's anti-rollback version */
/* PPWRITE, WRITE_STCLEAR, PPREAD, AUTHREAD, PLATFORMCREATE */
#define FW_ATTR (1u << 0 | 1u << 14 | 1u << 16 | 1u << 18 | 1u << 30)

static int qctrl = -1, qdata = -1, sctrl = -1, sdata = -1;
static pid_t swtpm;
static const char *socket_path;

static void put16(uint8_t *p, uint16_t v) { v = htons(v); memcpy(p, &v, 2); }
static void put32(uint8_t *p, uint32_t v) { v = htonl(v); memcpy(p, &v, 4); }
static uint16_t get16(const uint8_t *p) { uint16_t v; memcpy(&v, p, 2); return ntohs(v); }
static uint32_t get32(const uint8_t *p) { uint32_t v; memcpy(&v, p, 4); return ntohl(v); }

static void die(const char *what)
{
    fprintf(stderr, "cros-tpm: %s%s%s\n", what, errno ? ": " : "", errno ? strerror(errno) : "");
    if (socket_path) unlink(socket_path);
    exit(1);
}

/* Read or write exactly n bytes; false when the other side has gone. */
static int rd(int fd, void *buf, size_t n)
{
    for (uint8_t *p = buf; n;) {
        ssize_t r = read(fd, p, n);
        if (r < 0 && errno == EINTR) continue;
        if (r <= 0) return 0;
        p += r; n -= r;
    }
    return 1;
}
static int wr(int fd, const void *buf, size_t n)
{
    for (const uint8_t *p = buf; n;) {
        ssize_t r = write(fd, p, n);
        if (r < 0 && errno == EINTR) continue;
        if (r <= 0) return 0;
        p += r; n -= r;
    }
    return 1;
}

/* One command to swtpm and its answer. Returns the TPM's result code. */
static uint32_t tpm(uint8_t *buf, size_t n, size_t *out)
{
    put32(buf + 2, n);
    if (!wr(sdata, buf, n) || !rd(sdata, buf, HDR)) { errno = 0; die("swtpm stopped"); }
    size_t size = get32(buf + 2);
    if (size < HDR || size > MAX || !rd(sdata, buf + HDR, size - HDR)) { errno = 0; die("bad answer from swtpm"); }
    if (out) *out = size;
    return get32(buf + 6);
}

struct msg { uint8_t b[MAX]; size_t n; };
static void m8(struct msg *m, uint8_t v) { m->b[m->n++] = v; }
static void m16(struct msg *m, uint16_t v) { put16(m->b + m->n, v); m->n += 2; }
static void m32(struct msg *m, uint32_t v) { put32(m->b + m->n, v); m->n += 4; }
static void mem(struct msg *m, const void *p, size_t n) { memcpy(m->b + m->n, p, n); m->n += n; }
static struct msg begin(uint16_t tag, uint32_t code) { struct msg m = { .n = 0 }; m16(&m, tag); m32(&m, 0); m32(&m, code); return m; }
static void empty_password(struct msg *m) { m32(m, 9); m32(m, RS_PW); m16(m, 0); m8(m, 0); m16(m, 0); }
static void run(struct msg *m, const char *what, uint32_t also_ok)
{
    uint32_t rc = tpm(m->b, m->n, NULL);
    if (rc && rc != also_ok) { fprintf(stderr, "cros-tpm: %s failed: 0x%x\n", what, rc); errno = 0; die("can't set the TPM up"); }
}

static void extend(uint32_t pcr, const void *data, size_t n)
{
    uint8_t digest[32] = { 0 };
    memcpy(digest, data, n);
    struct msg m = begin(ST_SESSIONS, CC_PCR_Extend);
    m32(&m, pcr); empty_password(&m); m32(&m, 1); m16(&m, ALG_SHA256); mem(&m, digest, 32);
    run(&m, "PCR_Extend", 0);
}

/* What the firmware does before the kernel starts, as in ChromeOS's tpm2-simulator-init. */
static void firmware(void)
{
    static const uint8_t mode[3] = { 1, 0, 1 };   /* developer mode, not recovery, verified firmware */
    static const char version[8] = "SIMU_FW";
    uint8_t sha1[20];

    struct msg m = begin(ST_NO_SESSIONS, CC_Startup);
    m16(&m, 0); run(&m, "Startup", 0);
    if (pw_host_clear_requested()) {              /* as Chromebook firmware does for clear_tpm_owner_request */
        m = begin(ST_SESSIONS, CC_ClearControl);
        m32(&m, RH_PLATFORM); empty_password(&m); m8(&m, 0); run(&m, "ClearControl", 0);
        m = begin(ST_SESSIONS, CC_Clear);
        m32(&m, RH_PLATFORM); empty_password(&m); run(&m, "Clear", 0);
        if (pw_host_request_clear(0)) die("can't finish clearing the TPM");
        fprintf(stderr, "cros-tpm: cleared, as the OS asked\n");
    }
    SHA1(mode, sizeof(mode), sha1);
    extend(0, sha1, sizeof(sha1));
    extend(1, "PCR1", 4);

    m = begin(ST_SESSIONS, CC_NV_DefineSpace);
    m32(&m, RH_PLATFORM); empty_password(&m); m16(&m, 0);
    m16(&m, 14); m32(&m, FW_INDEX); m16(&m, ALG_SHA256); m32(&m, FW_ATTR); m16(&m, 0); m16(&m, sizeof(version));
    run(&m, "NV_DefineSpace", RC_NV_DEFINED);
    m = begin(ST_SESSIONS, CC_NV_Write);
    m32(&m, RH_PLATFORM); m32(&m, FW_INDEX); empty_password(&m); m16(&m, sizeof(version)); mem(&m, version, sizeof(version)); m16(&m, 0);
    run(&m, "NV_Write", 0);
    m = begin(ST_SESSIONS, CC_NV_WriteLock);
    m32(&m, RH_PLATFORM); m32(&m, FW_INDEX); empty_password(&m);
    run(&m, "NV_WriteLock", 0);
    /* Until the next reset, the OS can't use the platform's rights. */
    m = begin(ST_SESSIONS, CC_HierarchyControl);
    m32(&m, RH_PLATFORM); empty_password(&m); m32(&m, RH_PLATFORM); m8(&m, 0);
    run(&m, "HierarchyControl", 0);
}

int tpm_read_pcr(unsigned index, uint8_t digest[32])
{
    uint8_t sel[3] = { 0 };
    size_t n;
    struct msg m = begin(ST_NO_SESSIONS, CC_PCR_Read);
    sel[index / 8] = 1 << (index % 8);
    m32(&m, 1); m16(&m, ALG_SHA256); m8(&m, 3); mem(&m, sel, 3);
    /* counter, selection, one digest */
    if (tpm(m.b, m.n, &n) || n != HDR + 4 + 10 + 4 + 2 + 32) return -1;
    memcpy(digest, m.b + n - 32, 32);
    return 0;
}

static int reply(uint32_t rc, const void *body, size_t n)
{
    struct msg m = begin(ST_NO_SESSIONS, rc);
    if (n) mem(&m, body, n);
    put32(m.b + 2, m.n);
    return wr(qdata, m.b, m.n);
}

static int pinweaver(const uint8_t *req, size_t n)
{
    /* Request and answer share the buffer, which PinWeaver allows. */
    static _Alignas(16) uint8_t buf[2 + MAX];
    uint8_t *msg = buf + 2;                        /* the TPM subcommand comes first */
    static _Alignas(16) uint8_t work[PW_MAX_MESSAGE_SIZE > sizeof(struct pw_response_t) ? PW_MAX_MESSAGE_SIZE : sizeof(struct pw_response_t)];
    size_t out = 0;
    if (n > PW_MAX_MESSAGE_SIZE) return reply(RC_COMMAND_SIZE, NULL, 0);
    memset(work, 0, sizeof(work));
    memcpy(work, req, n);
    pinweaver_command(work, n, work, &out);
    put16(buf, PINWEAVER);
    memcpy(msg, work, out);
    return reply(0, buf, 2 + out);
}

/* ChromeOS only sends PinWeaver commands to a TPM made by Google (CROS) or to Google's simulator
 * (SIMU), so report the manufacturer as SIMU. */
static int get_capability(uint8_t *buf, size_t size)
{
    size_t n;
    int properties = size >= HDR + 4 && get32(buf + HDR) == CAP_TPM_PROPERTIES;
    if (tpm(buf, size, &n) == 0 && properties)
        for (size_t p = HDR + 9; p + 8 <= n; p += 8)          /* moreData, capability, count, then pairs */
            if (get32(buf + p) == PT_MANUFACTURER) put32(buf + p + 4, SIMULATOR);
    return wr(qdata, buf, n);
}

/* A TPM command from the guest, possibly in pieces. False when QEMU has gone. */
static int guest_command(void)
{
    static uint8_t buf[MAX];
    static size_t have;
    size_t want = HDR;
    if (have >= HDR) want = get32(buf + 2);
    ssize_t r = read(qdata, buf + have, want - have);
    if (r <= 0) return r < 0 && errno == EINTR;
    have += r;
    if (have < HDR) return 1;
    size_t size = get32(buf + 2);
    if (size < HDR || size > MAX) { errno = 0; die("bad command size from QEMU"); }
    if (have < size) return 1;
    have = 0;
    uint32_t code = get32(buf + 6);
    if (code == CC_Vendor && size >= HDR + 2 && get16(buf + HDR) == PINWEAVER) return pinweaver(buf + HDR + 2, size - HDR - 2);
    /* guest/reset/clobber-state sends this before a reset. Real hardware has crossystem clear_tpm_owner_request=1. */
    if (code == CC_Vendor && size == HDR + 2 && get16(buf + HDR) == CLEAR) return reply(pw_host_request_clear(1) ? RC_FAILURE : 0, NULL, 0);
    if (code == CC_SetLocality) return reply(0, NULL, 0);
    /* With a session the answer is authenticated and can't be changed. */
    if (code == CC_GetCapability && get16(buf) == ST_NO_SESSIONS) return get_capability(buf, size);
    return wr(sdata, buf, size);
}

/* The first bytes of a control request can carry the data socket. */
static ssize_t receive(void *p, size_t n, int *fd)
{
    union { struct cmsghdr h; char b[CMSG_SPACE(sizeof(int))]; } c;
    struct iovec v = { p, n };
    struct msghdr m = { .msg_iov = &v, .msg_iovlen = 1, .msg_control = c.b, .msg_controllen = sizeof(c.b) };
    ssize_t r = recvmsg(qctrl, &m, 0);
    struct cmsghdr *h = r > 0 ? CMSG_FIRSTHDR(&m) : NULL;
    if (h && h->cmsg_level == SOL_SOCKET && h->cmsg_type == SCM_RIGHTS) memcpy(fd, CMSG_DATA(h), sizeof(int));
    return r;
}

static int control(void)
{
    uint8_t buf[MAX], flags[4], res[4];
    int fd = -1;
    ssize_t n = receive(buf, 4, &fd);
    if (n <= 0 || (n < 4 && !rd(qctrl, buf + n, 4 - n))) return 0;
    switch (get32(buf)) {
    case CMD_SET_DATAFD:
        if (fd < 0) { errno = 0; die("QEMU sent no data socket"); }
        if (qdata >= 0) close(qdata);
        qdata = fd;
        put32(res, 0);
        return wr(qctrl, res, 4);
    case CMD_INIT:
        if (!rd(qctrl, flags, 4) || !wr(sctrl, buf, 4) || !wr(sctrl, flags, 4) || !rd(sctrl, res, 4)) return 0;
        if (get32(res) == 0) {
            pw_host_power_on();
            firmware();
            pinweaver_init();
        }
        return wr(qctrl, res, 4);
    default:
        /* QEMU writes a request in one go and waits for the answer. */
        n = recv(qctrl, buf + 4, sizeof(buf) - 4, MSG_DONTWAIT);
        return wr(sctrl, buf, 4 + (n > 0 ? n : 0));
    }
}

static int pass(int from, int to)
{
    uint8_t buf[MAX];
    ssize_t n = read(from, buf, sizeof(buf));
    return n > 0 ? wr(to, buf, n) : n < 0 && errno == EINTR;
}

static void start_swtpm(const char *program, const char *state)
{
    int c[2], d[2];
    char ctrl[64], data[16], *dirarg;
    if (socketpair(AF_UNIX, SOCK_STREAM, 0, c) || socketpair(AF_UNIX, SOCK_STREAM, 0, d)) die("socketpair");
    fcntl(c[0], F_SETFD, FD_CLOEXEC);
    fcntl(d[0], F_SETFD, FD_CLOEXEC);
    snprintf(ctrl, sizeof(ctrl), "type=unixio,clientfd=%d,terminate", c[1]);
    snprintf(data, sizeof(data), "%d", d[1]);
    if (asprintf(&dirarg, "dir=%s,mode=0600", state) < 0) die("memory");
    if ((swtpm = fork()) < 0) die("fork");
    if (!swtpm) {
        execlp(program, program, "socket", "--tpm2", "--tpmstate", dirarg, "--ctrl", ctrl, "--fd", data, (char *)NULL);
        fprintf(stderr, "cros-tpm: can't run %s: %s\n", program, strerror(errno));
        _exit(127);
    }
    free(dirarg);
    close(c[1]);
    close(d[1]);
    sctrl = c[0];
    sdata = d[0];
}

int main(int argc, char **argv)
{
    const char *state = NULL, *path = NULL, *program = "swtpm";
    static const struct option options[] = { { "state", 1, 0, 'd' }, { "socket", 1, 0, 's' }, { "swtpm", 1, 0, 'p' }, { 0 } };
    for (int o; (o = getopt_long(argc, argv, "", options, NULL)) != -1;) {
        if (o == 'd') state = optarg;
        else if (o == 's') path = optarg;
        else if (o == 'p') program = optarg;
        else state = path = NULL, optind = argc + 1;
    }
    struct sockaddr_un a = { .sun_family = AF_UNIX };
    if (!state || !path || optind != argc || strlen(path) >= sizeof(a.sun_path) || strchr(state, ',')) {
        fprintf(stderr, "usage: cros-tpm --state DIR --socket PATH [--swtpm PROGRAM]\n"
                        "PATH must be under %zu characters and DIR can't contain a comma.\n", sizeof(a.sun_path));
        return 2;
    }
    signal(SIGPIPE, SIG_IGN);
    umask(077);
    if (mkdir(state, 0700) && errno != EEXIST) die(state);
    int dir = open(state, O_RDONLY | O_DIRECTORY | O_CLOEXEC);
    if (dir < 0) die(state);
    if (flock(dir, LOCK_EX | LOCK_NB)) die("this TPM is in use by another VM");
    if (pw_host_open(dir)) die("can't open the TPM's files");

    int l = socket(AF_UNIX, SOCK_STREAM, 0);
    strcpy(a.sun_path, path);
    unlink(path);
    if (l < 0 || fcntl(l, F_SETFD, FD_CLOEXEC) || bind(l, (struct sockaddr *)&a, sizeof(a)) || listen(l, 1)) die(path);
    socket_path = path;
    start_swtpm(program, state);
    /* Stop waiting for QEMU if swtpm can't start. */
    struct pollfd w[2] = { { .fd = l, .events = POLLIN }, { .fd = sctrl, .events = POLLIN } };
    while (poll(w, 2, -1) < 0 && errno == EINTR) {}
    if (w[1].revents) { errno = 0; die("swtpm didn't start"); }
    if ((qctrl = accept(l, NULL, NULL)) < 0) die("accept");
    fcntl(qctrl, F_SETFD, FD_CLOEXEC);
    close(l);
    unlink(path);
    socket_path = NULL;

    for (int alive = 1; alive;) {
        struct pollfd p[4] = { { .fd = qctrl, .events = POLLIN }, { .fd = sctrl, .events = POLLIN },
                               { .fd = sdata, .events = POLLIN }, { .fd = qdata, .events = POLLIN } };
        if (poll(p, 4, -1) < 0) { if (errno == EINTR) continue; die("poll"); }
        /* Answers go first, so the last one still arrives when swtpm exits. */
        if (p[1].revents) alive = pass(sctrl, qctrl);
        else if (p[2].revents) alive = pass(sdata, qdata);
        else if (p[0].revents) alive = control();
        else if (p[3].revents && !guest_command()) { close(qdata); qdata = -1; }
    }
    close(sctrl);
    close(sdata);
    waitpid(swtpm, NULL, 0);
    return 0;
}
