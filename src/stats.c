#include "stats.h"

#include <pthread.h>
#include <stdarg.h>
#include <stdatomic.h>
#include <stdio.h>
#include <string.h>
#include <time.h>

#define RECENT_MAX 30
#define ENTRY_RESERVE 700

typedef struct {
    time_t when;
    char peer[48];
    char method[16];
    char path[128];
    int status;
    long long bytes;
} entry_t;

typedef struct {
    char *buf;
    size_t cap;
    size_t off;
    int err;
} jb_t;

static pthread_mutex_t lock = PTHREAD_MUTEX_INITIALIZER;
static entry_t ring[RECENT_MAX];
static int ring_head;
static int ring_count;
static time_t started;

static atomic_llong total_connections;
static atomic_llong total_requests;
static atomic_llong bytes_sent;
static atomic_llong by_class[6];

void stats_init(void)
{
    pthread_mutex_lock(&lock);
    if (started == 0)
        started = time(NULL);
    pthread_mutex_unlock(&lock);
}

void stats_reset(void)
{
    pthread_mutex_lock(&lock);
    memset(ring, 0, sizeof ring);
    ring_head = 0;
    ring_count = 0;
    started = time(NULL);
    atomic_store(&total_connections, 0);
    atomic_store(&total_requests, 0);
    atomic_store(&bytes_sent, 0);
    for (int i = 0; i < 6; i++)
        atomic_store(&by_class[i], 0);
    pthread_mutex_unlock(&lock);
}

void stats_connection_opened(void)
{
    atomic_fetch_add(&total_connections, 1);
}

void stats_record(const char *peer, const char *method, const char *path, int status,
                  long long bytes)
{
    int cls = status / 100;
    if (cls < 1 || cls > 5)
        cls = 5;
    atomic_fetch_add(&total_requests, 1);
    atomic_fetch_add(&bytes_sent, bytes);
    atomic_fetch_add(&by_class[cls], 1);

    pthread_mutex_lock(&lock);
    entry_t *e = &ring[ring_head];
    e->when = time(NULL);
    snprintf(e->peer, sizeof e->peer, "%s", peer);
    snprintf(e->method, sizeof e->method, "%s", method);
    snprintf(e->path, sizeof e->path, "%s", path);
    e->status = status;
    e->bytes = bytes;
    ring_head = (ring_head + 1) % RECENT_MAX;
    if (ring_count < RECENT_MAX)
        ring_count++;
    pthread_mutex_unlock(&lock);
}

static void jb_printf(jb_t *j, const char *fmt, ...)
{
    if (j->err)
        return;
    va_list ap;
    va_start(ap, fmt);
    int n = vsnprintf(j->buf + j->off, j->cap - j->off, fmt, ap);
    va_end(ap);
    if (n < 0 || (size_t)n >= j->cap - j->off) {
        j->err = 1;
        return;
    }
    j->off += (size_t)n;
}

static void jb_string(jb_t *j, const char *s)
{
    if (j->err)
        return;
    if (j->off + 3 >= j->cap) {
        j->err = 1;
        return;
    }
    j->buf[j->off++] = '"';
    for (; *s; s++) {
        unsigned char c = (unsigned char)*s;
        if (j->off + 4 >= j->cap) {
            j->err = 1;
            return;
        }
        if (c == '"' || c == '\\') {
            j->buf[j->off++] = '\\';
            j->buf[j->off++] = (char)c;
        } else if (c < 0x20 || c >= 0x7f) {
            j->buf[j->off++] = '?';
        } else {
            j->buf[j->off++] = (char)c;
        }
    }
    j->buf[j->off++] = '"';
    j->buf[j->off] = '\0';
}

size_t stats_json(char *buf, size_t cap, int active)
{
    if (cap == 0)
        return 0;
    jb_t j = {.buf = buf, .cap = cap, .off = 0, .err = 0};
    buf[0] = '\0';

    pthread_mutex_lock(&lock);
    long uptime = started ? (long)(time(NULL) - started) : 0;
    jb_printf(&j,
              "{\"uptime\":%ld,\"active\":%d,\"total_connections\":%lld,"
              "\"total_requests\":%lld,\"bytes_sent\":%lld,"
              "\"classes\":{\"2xx\":%lld,\"3xx\":%lld,\"4xx\":%lld,\"5xx\":%lld},\"recent\":[",
              uptime, active, atomic_load(&total_connections), atomic_load(&total_requests),
              atomic_load(&bytes_sent), atomic_load(&by_class[2]), atomic_load(&by_class[3]),
              atomic_load(&by_class[4]), atomic_load(&by_class[5]));

    for (int i = 0; i < ring_count && !j.err; i++) {
        if (j.cap - j.off < ENTRY_RESERVE)
            break;
        const entry_t *e = &ring[(ring_head - 1 - i + 2 * RECENT_MAX) % RECENT_MAX];
        if (i > 0)
            jb_printf(&j, ",");
        jb_printf(&j, "{\"time\":%lld,\"peer\":", (long long)e->when);
        jb_string(&j, e->peer);
        jb_printf(&j, ",\"method\":");
        jb_string(&j, e->method);
        jb_printf(&j, ",\"path\":");
        jb_string(&j, e->path);
        jb_printf(&j, ",\"status\":%d,\"bytes\":%lld}", e->status, e->bytes);
    }
    jb_printf(&j, "]}");
    pthread_mutex_unlock(&lock);

    if (j.err) {
        buf[0] = '\0';
        return 0;
    }
    return j.off;
}
