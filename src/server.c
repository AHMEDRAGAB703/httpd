#include "server.h"

#include <arpa/inet.h>
#include <errno.h>
#include <fcntl.h>
#include <limits.h>
#include <netinet/in.h>
#include <poll.h>
#include <pthread.h>
#include <stdatomic.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/socket.h>
#include <sys/stat.h>
#include <sys/time.h>
#include <sys/types.h>
#include <unistd.h>

#include "http.h"
#include "stats.h"

int server_log_enabled = 0;
int server_pool_size = 0;

static atomic_int active_connections;

typedef struct {
    int fd;
    char root[PATH_MAX];
    char peer[INET_ADDRSTRLEN + 8];
} conn_t;

static void log_access(const char *peer, const http_request_t *req, int status, long long bytes)
{
    if (!server_log_enabled)
        return;
    fprintf(stderr, "%s \"%s %s HTTP/1.%d\" %d %lld\n", peer, req->method, req->path,
            req->version_minor, status, bytes);
}

static int is_known_method(const char *m)
{
    static const char *const known[] = {"POST", "PUT", "DELETE", "PATCH", "CONNECT", "TRACE"};
    for (size_t i = 0; i < sizeof known / sizeof known[0]; i++) {
        if (strcmp(m, known[i]) == 0)
            return 1;
    }
    return 0;
}

static int send_error_status(int fd, int status, int keep, int head_only, const char *extra,
                             long long *sent)
{
    int n = http_send_error(fd, status, keep, head_only, extra);
    if (n < 0)
        return -1;
    *sent = n;
    return status;
}

static int handle_request(int fd, const char *root, const http_request_t *req, int keep,
                          long long *sent)
{
    static const char allow[] = "Allow: GET, HEAD, OPTIONS\r\n";
    int is_get = strcmp(req->method, "GET") == 0;
    int is_head = strcmp(req->method, "HEAD") == 0;
    *sent = 0;

    if (!is_get && !is_head) {
        if (strcmp(req->method, "OPTIONS") == 0)
            return http_send_head(fd, 204, keep, NULL, -1, allow) < 0 ? -1 : 204;
        if (is_known_method(req->method))
            return send_error_status(fd, 405, keep, 0, allow, sent);
        return send_error_status(fd, 501, keep, 0, NULL, sent);
    }

    if (strcmp(req->path, "/api/stats") == 0) {
        char json[16384];
        size_t n = stats_json(json, sizeof json, atomic_load(&active_connections));
        if (n == 0)
            return send_error_status(fd, 500, keep, is_head, NULL, sent);
        if (http_send_head(fd, 200, keep, "application/json", (long long)n,
                           "Cache-Control: no-store\r\n") < 0)
            return -1;
        if (is_get) {
            if (http_send_all(fd, json, n) < 0)
                return -1;
            *sent = (long long)n;
        }
        return 200;
    }

    char path[PATH_MAX];
    switch (http_resolve_path(root, req->path, path, sizeof path)) {
    case HTTP_PATH_OK: break;
    case HTTP_PATH_BAD: return send_error_status(fd, 400, keep, is_head, NULL, sent);
    case HTTP_PATH_FORBIDDEN: return send_error_status(fd, 403, keep, is_head, NULL, sent);
    default: return send_error_status(fd, 404, keep, is_head, NULL, sent);
    }

    int f = open(path, O_RDONLY | O_CLOEXEC);
    if (f < 0)
        return send_error_status(fd, errno == EACCES ? 403 : 404, keep, is_head, NULL, sent);

    struct stat st;
    if (fstat(f, &st) != 0 || !S_ISREG(st.st_mode)) {
        close(f);
        return send_error_status(fd, 404, keep, is_head, NULL, sent);
    }

    char lm[64];
    char extra[128];
    http_format_time(st.st_mtime, lm, sizeof lm);
    snprintf(extra, sizeof extra, "Last-Modified: %s\r\n", lm);

    const char *ims = http_header(req, "If-Modified-Since");
    if (ims) {
        time_t t = http_parse_time(ims);
        if (t != (time_t)-1 && st.st_mtime <= t) {
            close(f);
            return http_send_head(fd, 304, keep, NULL, -1, extra) < 0 ? -1 : 304;
        }
    }

    if (http_send_head(fd, 200, keep, http_mime_type(path), (long long)st.st_size, extra) < 0) {
        close(f);
        return -1;
    }

    if (is_get) {
        char chunk[16384];
        ssize_t n;
        while ((n = read(f, chunk, sizeof chunk)) > 0) {
            if (http_send_all(fd, chunk, (size_t)n) < 0) {
                close(f);
                return -1;
            }
            *sent += n;
        }
        if (n < 0) {
            close(f);
            return -1;
        }
    }
    close(f);
    return 200;
}

static int parse_error_status(http_parse_result_t r)
{
    switch (r) {
    case HTTP_PARSE_VERSION: return 505;
    case HTTP_PARSE_TOO_LARGE: return 413;
    case HTTP_PARSE_URI_TOO_LONG: return 414;
    case HTTP_PARSE_UNSUPPORTED: return 501;
    default: return 400;
    }
}

static void serve_connection(int fd, const char *root, const char *peer)
{
    char *buf = malloc(HTTP_MAX_REQUEST);
    if (!buf) {
        close(fd);
        return;
    }
    size_t used = 0;
    int served = 0;

    for (;;) {
        http_request_t req;
        size_t consumed = 0;
        http_parse_result_t r = used ? http_parse_request(buf, used, &req, &consumed)
                                     : HTTP_PARSE_INCOMPLETE;

        if (r == HTTP_PARSE_INCOMPLETE) {
            if (used >= HTTP_MAX_REQUEST) {
                http_send_error(fd, 413, 0, 0, NULL);
                break;
            }
            ssize_t n = recv(fd, buf + used, HTTP_MAX_REQUEST - used, 0);
            if (n < 0 && errno == EINTR)
                continue;
            if (n <= 0) {
                if (n < 0 && (errno == EAGAIN || errno == EWOULDBLOCK) && used > 0)
                    http_send_error(fd, 408, 0, 0, NULL);
                break;
            }
            used += (size_t)n;
            continue;
        }

        if (r != HTTP_PARSE_OK) {
            int es = parse_error_status(r);
            http_send_error(fd, es, 0, 0, NULL);
            stats_record(peer, "-", "-", es, 0);
            break;
        }

        served++;
        int keep = req.keep_alive && served < SERVER_MAX_REQUESTS_PER_CONN;
        long long sent = 0;
        int status = handle_request(fd, root, &req, keep, &sent);
        if (status > 0 && strcmp(req.path, "/api/stats") != 0) {
            log_access(peer, &req, status, sent);
            stats_record(peer, req.method, req.path, status, sent);
        }
        if (status < 0 || !keep)
            break;

        memmove(buf, buf + consumed, used - consumed);
        used -= consumed;
    }

    free(buf);
    shutdown(fd, SHUT_RDWR);
    close(fd);
}

static void *worker(void *arg)
{
    conn_t *c = arg;
    serve_connection(c->fd, c->root, c->peer);
    free(c);
    atomic_fetch_sub(&active_connections, 1);
    return NULL;
}

/* ---- thread pool: a fixed group of workers taking connections from a queue ---- */

typedef struct {
    conn_t *items[SERVER_MAX_CONNECTIONS];
    int head;
    int count;
    int quit;
    pthread_mutex_t lock;
    pthread_cond_t cond;
} queue_t;

static queue_t queue = {.lock = PTHREAD_MUTEX_INITIALIZER, .cond = PTHREAD_COND_INITIALIZER};

static int queue_push(conn_t *c)
{
    int ok = 0;
    pthread_mutex_lock(&queue.lock);
    if (queue.count < SERVER_MAX_CONNECTIONS) {
        queue.items[(queue.head + queue.count) % SERVER_MAX_CONNECTIONS] = c;
        queue.count++;
        ok = 1;
        pthread_cond_signal(&queue.cond);
    }
    pthread_mutex_unlock(&queue.lock);
    return ok ? 0 : -1;
}

static void *pool_worker(void *arg)
{
    (void)arg;
    for (;;) {
        pthread_mutex_lock(&queue.lock);
        while (queue.count == 0 && !queue.quit)
            pthread_cond_wait(&queue.cond, &queue.lock);
        if (queue.count == 0) {
            pthread_mutex_unlock(&queue.lock);
            return NULL;
        }
        conn_t *c = queue.items[queue.head];
        queue.head = (queue.head + 1) % SERVER_MAX_CONNECTIONS;
        queue.count--;
        pthread_mutex_unlock(&queue.lock);

        serve_connection(c->fd, c->root, c->peer);
        free(c);
        atomic_fetch_sub(&active_connections, 1);
    }
}

int server_listen(int port, int *bound_port)
{
    stats_init();
    int fd = socket(AF_INET, SOCK_STREAM | SOCK_CLOEXEC, 0);
    if (fd < 0)
        return -1;
    int one = 1;
    setsockopt(fd, SOL_SOCKET, SO_REUSEADDR, &one, sizeof one);

    struct sockaddr_in addr;
    memset(&addr, 0, sizeof addr);
    addr.sin_family = AF_INET;
    addr.sin_addr.s_addr = htonl(INADDR_ANY);
    addr.sin_port = htons((uint16_t)port);

    if (bind(fd, (struct sockaddr *)&addr, sizeof addr) < 0 || listen(fd, 128) < 0) {
        close(fd);
        return -1;
    }
    if (bound_port) {
        socklen_t sl = sizeof addr;
        if (getsockname(fd, (struct sockaddr *)&addr, &sl) < 0) {
            close(fd);
            return -1;
        }
        *bound_port = ntohs(addr.sin_port);
    }
    return fd;
}

int server_serve(int listen_fd, const char *root, volatile sig_atomic_t *stop)
{
    char real[PATH_MAX];
    if (!realpath(root, real)) {
        perror("realpath");
        return -1;
    }

    pthread_t *pool = NULL;
    int pool_n = 0;
    if (server_pool_size > 0) {
        queue.head = 0;
        queue.count = 0;
        queue.quit = 0;
        pool = malloc((size_t)server_pool_size * sizeof *pool);
        if (!pool)
            return -1;
        for (int i = 0; i < server_pool_size; i++) {
            if (pthread_create(&pool[pool_n], NULL, pool_worker, NULL) != 0)
                break;
            pool_n++;
        }
        if (pool_n == 0) {
            free(pool);
            return -1;
        }
    }

    struct pollfd pfd = {.fd = listen_fd, .events = POLLIN, .revents = 0};
    while (!*stop) {
        if (poll(&pfd, 1, 200) <= 0)
            continue;

        struct sockaddr_in sa;
        socklen_t sl = sizeof sa;
        int cfd = accept4(listen_fd, (struct sockaddr *)&sa, &sl, SOCK_CLOEXEC);
        if (cfd < 0)
            continue;
        stats_connection_opened();

        if (atomic_load(&active_connections) >= SERVER_MAX_CONNECTIONS) {
            http_send_error(cfd, 503, 0, 0, NULL);
            close(cfd);
            continue;
        }

        struct timeval rt = {.tv_sec = SERVER_RECV_TIMEOUT_SEC, .tv_usec = 0};
        struct timeval st = {.tv_sec = SERVER_SEND_TIMEOUT_SEC, .tv_usec = 0};
        setsockopt(cfd, SOL_SOCKET, SO_RCVTIMEO, &rt, sizeof rt);
        setsockopt(cfd, SOL_SOCKET, SO_SNDTIMEO, &st, sizeof st);

        conn_t *c = malloc(sizeof *c);
        if (!c) {
            close(cfd);
            continue;
        }
        c->fd = cfd;
        snprintf(c->root, sizeof c->root, "%s", real);
        char ip[INET_ADDRSTRLEN];
        inet_ntop(AF_INET, &sa.sin_addr, ip, sizeof ip);
        snprintf(c->peer, sizeof c->peer, "%s:%u", ip, ntohs(sa.sin_port));

        atomic_fetch_add(&active_connections, 1);
        if (pool) {
            if (queue_push(c) < 0) {
                atomic_fetch_sub(&active_connections, 1);
                http_send_error(cfd, 503, 0, 0, NULL);
                close(cfd);
                free(c);
            }
            continue;
        }
        pthread_t tid;
        pthread_attr_t attr;
        pthread_attr_init(&attr);
        pthread_attr_setdetachstate(&attr, PTHREAD_CREATE_DETACHED);
        if (pthread_create(&tid, &attr, worker, c) != 0) {
            atomic_fetch_sub(&active_connections, 1);
            close(cfd);
            free(c);
        }
        pthread_attr_destroy(&attr);
    }

    for (int i = 0; i < 100 && atomic_load(&active_connections) > 0; i++)
        usleep(50000);

    if (pool) {
        pthread_mutex_lock(&queue.lock);
        queue.quit = 1;
        pthread_cond_broadcast(&queue.cond);
        pthread_mutex_unlock(&queue.lock);
        for (int i = 0; i < pool_n; i++)
            pthread_join(pool[i], NULL);
        free(pool);
    }
    return 0;
}