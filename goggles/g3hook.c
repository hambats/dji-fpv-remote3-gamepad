/*
 * g3hook.so: LD_PRELOAD into a manually started dji_gfsk_agent to observe FPV Remote 3 stick data.
 *
 * - memcmp(last, packet, 13): gfsk_stick_fwd() calls this for every incoming 13-byte stick packet
 *   (modes 3/4), so wrapping it sees the full ~195 Hz stream.
 * - duss_event_send(client, ev): logs the agent's stick forwards (cmd 0x0102 raw 13 B, 0x0605 RC channels).
 *
 * Capture mode: appends changed packets as hex lines with a ms timestamp to G3HOOK_LOG
 * (default /data/local/tmp/sticks.txt). Also publishes every packet (changed or not) as a datagram on
 * the abstract unix socket "\0g3stick" for a live consumer (g3pad, later).
 * Runtime only: restarting the dji_gfsk_agent service without LD_PRELOAD removes it.
 */
#define _GNU_SOURCE
#include <dlfcn.h>
#include <stddef.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/socket.h>
#include <sys/un.h>
#include <time.h>
#include <unistd.h>
#include <pthread.h>

static pthread_mutex_t g_mu = PTHREAD_MUTEX_INITIALIZER;
static FILE *g_log;
static int g_sock = -1;
static struct sockaddr_un g_addr;
static socklen_t g_addrlen;
static uint8_t g_last[13];
static int g_have_last;
static unsigned long g_count;

static uint64_t now_ms(void) {
    struct timespec t;
    clock_gettime(CLOCK_MONOTONIC, &t);
    return (uint64_t)t.tv_sec * 1000 + t.tv_nsec / 1000000;
}

static void init_out(void) {
    if (!g_log) {
        const char *p = getenv("G3HOOK_LOG");
        g_log = fopen(p ? p : "/data/local/tmp/sticks.txt", "a");
        if (g_log) { setvbuf(g_log, NULL, _IOLBF, 0); fprintf(g_log, "# g3hook loaded pid %d\n", getpid()); }
    }
    if (g_sock < 0) {
        g_sock = socket(AF_UNIX, SOCK_DGRAM | SOCK_CLOEXEC | SOCK_NONBLOCK, 0);
        memset(&g_addr, 0, sizeof(g_addr));
        g_addr.sun_family = AF_UNIX;
        memcpy(g_addr.sun_path, "\0g3stick", 8);
        g_addrlen = offsetof(struct sockaddr_un, sun_path) + 8;
    }
}

static void hexline(const char *tag, const uint8_t *b, size_t n) {
    char buf[256];
    int k = snprintf(buf, sizeof(buf), "%llu %s", (unsigned long long)now_ms(), tag);
    for (size_t i = 0; i < n && k < (int)sizeof(buf) - 4; i++) k += snprintf(buf + k, sizeof(buf) - k, " %02x", b[i]);
    if (g_log) fprintf(g_log, "%s\n", buf);
}

/* Private compare: calling memcmp(…, 13) here would recurse into our own wrapper. */
static int plain_cmp(const void *a, const void *b, size_t n) {
    const uint8_t *x = a, *y = b;
    for (size_t i = 0; i < n; i++) if (x[i] != y[i]) return x[i] < y[i] ? -1 : 1;
    return 0;
}

static void on_packet(const uint8_t *p) {
    pthread_mutex_lock(&g_mu);
    init_out();
    g_count++;
    if (g_sock >= 0) sendto(g_sock, p, 13, MSG_DONTWAIT, (struct sockaddr *)&g_addr, g_addrlen);
    if (!g_have_last || plain_cmp(g_last, p, 13) != 0) {
        memcpy(g_last, p, 13);
        g_have_last = 1;
        hexline("PKT", p, 13);
    }
    if (g_count % 1000 == 0 && g_log) fprintf(g_log, "# %lu packets\n", g_count);
    pthread_mutex_unlock(&g_mu);
}

/* ---- memcmp wrapper: every stick packet passes through memcmp(last, pkt, 13) ---- */
typedef int (*memcmp_fn)(const void *, const void *, size_t);
static memcmp_fn real_memcmp;

int memcmp(const void *a, const void *b, size_t n) {
    if (!real_memcmp) real_memcmp = (memcmp_fn)dlsym(RTLD_NEXT, "memcmp");
    if (n == 13) on_packet((const uint8_t *)b);
    return real_memcmp ? real_memcmp(a, b, n) : plain_cmp(a, b, n);
}

/* ---- duss_event_send wrapper: log the agent's stick forwards ---- */
typedef int (*send_fn)(void *, void *);
static send_fn real_send;

int duss_event_send(void *client, void *ev) {
    if (!real_send) real_send = (send_fn)dlsym(RTLD_NEXT, "duss_event_send");
    if (ev) {
        uint32_t cmd = *(uint32_t *)ev;
        uint32_t len = *(uint32_t *)((uint8_t *)ev + 0x10);
        if ((cmd == 0x10002 || cmd == 0x60005) && len <= 64) {
            pthread_mutex_lock(&g_mu);
            init_out();
            static uint64_t last_log;
            uint64_t t = now_ms();
            if (t - last_log > 250) {   /* sample, don't flood */
                hexline(cmd == 0x10002 ? "FWD0102" : "FWD0605", (uint8_t *)ev + 0x14, len);
                last_log = t;
            }
            pthread_mutex_unlock(&g_mu);
        }
    }
    return real_send ? real_send(client, ev) : -1;
}
