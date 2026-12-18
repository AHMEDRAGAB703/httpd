#include <arpa/inet.h>
#include <limits.h>
#include <netinet/in.h>
#include <pthread.h>
#include <signal.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/socket.h>
#include <sys/stat.h>
#include <sys/time.h>
#include <sys/wait.h>
#include <unistd.h>

#include "server.h"

#define BIG_SIZE 300000

static int checks;
static int failures;
static int port;

#define CHECK(cond)                                                          \
    do {                                                                     \
        checks++;                                                            \
        if (!(cond)) {                                                       \
            failures++;                                                      \
            fprintf(stderr, "FAIL %s:%d: %s\n", __FILE__, __LINE__, #cond);  \
        }                                                                    \
    } while (0)

static int connect_server(void)
{
    int fd = socket(AF_INET, SOCK_STREAM, 0);
    struct sockaddr_in a;
    memset(&a, 0, sizeof a);
    a.sin_family = AF_INET;
    a.sin_port = htons((uint16_t)port);
    inet_pton(AF_INET, "127.0.0.1", &a.sin_addr);
    if (connect(fd, (struct sockaddr *)&a, sizeof a) < 0) {
        close(fd);
        return -1;
    }
    struct timeval tv = {.tv_sec = 3, .tv_usec = 0};
    setsockopt(fd, SOL_SOCKET, SO_RCVTIMEO, &tv, sizeof tv);
    return fd;
}

static char *exchange_n(const char *req, size_t req_len, size_t *out_len)
{
    int fd = connect_server();
    if (fd < 0)
        return NULL;
    size_t sent = 0;
    while (sent < req_len) {
        ssize_t n = send(fd, req + sent, req_len - sent, MSG_NOSIGNAL);
        if (n <= 0)
            break;
        sent += (size_t)n;
    }
    size_t cap = 1 << 16;
    size_t len = 0;
    char *buf = malloc(cap + 1);
    for (;;) {
        if (len == cap) {
            cap *= 2;
            buf = realloc(buf, cap + 1);
        }
        ssize_t n = recv(fd, buf + len, cap - len, 0);
        if (n <= 0)
            break;
        len += (size_t)n;
    }
    close(fd);
    buf[len] = '\0';
    if (out_len)
        *out_len = len;
    return buf;
}

static char *exchange(const char *req, size_t *out_len)
{
    return exchange_n(req, strlen(req), out_len);
}

static int starts_with(const char *s, const char *prefix)
{
    return s && strncmp(s, prefix, strlen(prefix)) == 0;
}

static int contains(const char *s, const char *needle)
{
    return s && strstr(s, needle) != NULL;
}

static int count(const char *s, const char *needle)
{
    int c = 0;
    for (const char *p = s; (p = strstr(p, needle)) != NULL; p += strlen(needle))
        c++;
    return c;
}

static const char *body_of(const char *resp)
{
    const char *p = strstr(resp, "\r\n\r\n");
    return p ? p + 4 : NULL;
}

static void write_file(const char *path, const char *content, size_t len)
{
    FILE *f = fopen(path, "wb");
    if (f) {
        fwrite(content, 1, len, f);
        fclose(f);
    }
}

static void test_get_index(void)
{
    char *r = exchange("GET / HTTP/1.1\r\nHost: t\r\nConnection: close\r\n\r\n", NULL);
    CHECK(starts_with(r, "HTTP/1.1 200 OK\r\n"));
    CHECK(contains(r, "Content-Type: text/html"));
    CHECK(contains(r, "Content-Length: 24\r\n"));
    CHECK(contains(r, "Server: chttpd/1.0\r\n"));
    CHECK(contains(r, "Date: "));
    CHECK(contains(r, "Last-Modified: "));
    CHECK(contains(r, "Connection: close\r\n"));
    CHECK(body_of(r) && strcmp(body_of(r), "<html>Hello World</html>") == 0);
    free(r);
}

static void test_head(void)
{
    char *r = exchange("HEAD / HTTP/1.1\r\nHost: t\r\nConnection: close\r\n\r\n", NULL);
    CHECK(starts_with(r, "HTTP/1.1 200 OK\r\n"));
    CHECK(contains(r, "Content-Length: 24\r\n"));
    CHECK(body_of(r) && strlen(body_of(r)) == 0);
    free(r);
}

static void test_mime_and_static(void)
{
    char *r = exchange("GET /s.css HTTP/1.1\r\nHost: t\r\nConnection: close\r\n\r\n", NULL);
    CHECK(starts_with(r, "HTTP/1.1 200 OK\r\n"));
    CHECK(contains(r, "Content-Type: text/css"));
    CHECK(body_of(r) && strcmp(body_of(r), "body{}") == 0);
    free(r);
}

static void test_subdir_index(void)
{
    char *r = exchange("GET /sub/ HTTP/1.1\r\nHost: t\r\nConnection: close\r\n\r\n", NULL);
    CHECK(starts_with(r, "HTTP/1.1 200 OK\r\n"));
    CHECK(body_of(r) && strcmp(body_of(r), "sub-index") == 0);
    free(r);
}

static void test_query_string_ignored(void)
{
    char *r = exchange("GET /s.css?v=3 HTTP/1.1\r\nHost: t\r\nConnection: close\r\n\r\n", NULL);
    CHECK(starts_with(r, "HTTP/1.1 200 OK\r\n"));
    free(r);
}

static void test_percent_encoded_name(void)
{
    char *r = exchange("GET /with%20space.txt HTTP/1.1\r\nHost: t\r\nConnection: close\r\n\r\n", NULL);
    CHECK(starts_with(r, "HTTP/1.1 200 OK\r\n"));
    CHECK(body_of(r) && strcmp(body_of(r), "spaced") == 0);
    free(r);
}

static void test_not_found(void)
{
    char *r = exchange("GET /nope HTTP/1.1\r\nHost: t\r\nConnection: close\r\n\r\n", NULL);
    CHECK(starts_with(r, "HTTP/1.1 404 Not Found\r\n"));
    CHECK(contains(r, "<h1>404 Not Found</h1>"));
    free(r);
}

static void test_traversal(void)
{
    char *r = exchange("GET /../secret.txt HTTP/1.1\r\nHost: t\r\nConnection: close\r\n\r\n", NULL);
    CHECK(starts_with(r, "HTTP/1.1 403 Forbidden\r\n"));
    CHECK(!contains(r, "TOPSECRET"));
    free(r);

    r = exchange("GET /%2e%2e/secret.txt HTTP/1.1\r\nHost: t\r\nConnection: close\r\n\r\n", NULL);
    CHECK(starts_with(r, "HTTP/1.1 403 Forbidden\r\n"));
    CHECK(!contains(r, "TOPSECRET"));
    free(r);

    r = exchange("GET /%2e%2e%2fsecret.txt HTTP/1.1\r\nHost: t\r\nConnection: close\r\n\r\n", NULL);
    CHECK(!contains(r, "TOPSECRET"));
    free(r);

    r = exchange("GET /link HTTP/1.1\r\nHost: t\r\nConnection: close\r\n\r\n", NULL);
    CHECK(starts_with(r, "HTTP/1.1 403 Forbidden\r\n"));
    CHECK(!contains(r, "TOPSECRET"));
    free(r);
}

static void test_methods(void)
{
    char *r = exchange("POST / HTTP/1.1\r\nHost: t\r\nContent-Length: 3\r\nConnection: close\r\n\r\nabc", NULL);
    CHECK(starts_with(r, "HTTP/1.1 405 Method Not Allowed\r\n"));
    CHECK(contains(r, "Allow: GET, HEAD, OPTIONS\r\n"));
    free(r);

    r = exchange("BREW / HTTP/1.1\r\nHost: t\r\nConnection: close\r\n\r\n", NULL);
    CHECK(starts_with(r, "HTTP/1.1 501 Not Implemented\r\n"));
    free(r);

    r = exchange("OPTIONS / HTTP/1.1\r\nHost: t\r\nConnection: close\r\n\r\n", NULL);
    CHECK(starts_with(r, "HTTP/1.1 204 No Content\r\n"));
    CHECK(contains(r, "Allow: GET, HEAD, OPTIONS\r\n"));
    free(r);
}

static void test_bad_requests(void)
{
    char *r = exchange("GET / HTTP/1.1\r\n\r\n", NULL);
    CHECK(starts_with(r, "HTTP/1.1 400 Bad Request\r\n"));
    free(r);

    r = exchange("garbage\r\n\r\n", NULL);
    CHECK(starts_with(r, "HTTP/1.1 400 Bad Request\r\n"));
    free(r);

    r = exchange("GET / HTTP/2.0\r\nHost: t\r\n\r\n", NULL);
    CHECK(starts_with(r, "HTTP/1.1 505 HTTP Version Not Supported\r\n"));
    free(r);

    r = exchange("POST / HTTP/1.1\r\nHost: t\r\nTransfer-Encoding: chunked\r\n\r\n", NULL);
    CHECK(starts_with(r, "HTTP/1.1 501 Not Implemented\r\n"));
    free(r);
}

static void test_uri_too_long(void)
{
    size_t n = 4096;
    char *req = malloc(n + 128);
    size_t o = (size_t)sprintf(req, "GET /");
    memset(req + o, 'a', n);
    o += n;
    o += (size_t)sprintf(req + o, " HTTP/1.1\r\nHost: t\r\nConnection: close\r\n\r\n");
    char *r = exchange_n(req, o, NULL);
    CHECK(starts_with(r, "HTTP/1.1 414 URI Too Long\r\n"));
    free(r);
    free(req);
}

static void test_http10(void)
{
    char *r = exchange("GET / HTTP/1.0\r\n\r\n", NULL);
    CHECK(starts_with(r, "HTTP/1.1 200 OK\r\n"));
    CHECK(contains(r, "Connection: close\r\n"));
    free(r);
}

static void test_keep_alive_header(void)
{
    char *r = exchange("GET / HTTP/1.1\r\nHost: t\r\n\r\nGET / HTTP/1.1\r\nHost: t\r\nConnection: close\r\n\r\n", NULL);
    CHECK(contains(r, "Connection: keep-alive\r\n"));
    CHECK(contains(r, "Connection: close\r\n"));
    free(r);
}

static void test_pipelining(void)
{
    const char *req =
        "GET / HTTP/1.1\r\nHost: t\r\n\r\n"
        "GET /s.css HTTP/1.1\r\nHost: t\r\n\r\n"
        "GET /nope HTTP/1.1\r\nHost: t\r\nConnection: close\r\n\r\n";
    char *r = exchange(req, NULL);
    CHECK(count(r, "HTTP/1.1 200 OK\r\n") == 2);
    CHECK(count(r, "HTTP/1.1 404 Not Found\r\n") == 1);
    CHECK(contains(r, "<html>Hello World</html>"));
    CHECK(contains(r, "body{}"));
    free(r);
}

static void test_split_request(void)
{
    int fd = connect_server();
    CHECK(fd >= 0);
    if (fd < 0)
        return;
    const char *parts[] = {"GE", "T /s.c", "ss HTTP/1.1\r\nHo", "st: t\r\nConnection: close\r\n", "\r\n"};
    for (size_t i = 0; i < sizeof parts / sizeof parts[0]; i++) {
        send(fd, parts[i], strlen(parts[i]), MSG_NOSIGNAL);
        usleep(30000);
    }
    char buf[2048];
    size_t len = 0;
    ssize_t n;
    while ((n = recv(fd, buf + len, sizeof buf - 1 - len, 0)) > 0)
        len += (size_t)n;
    buf[len] = '\0';
    close(fd);
    CHECK(starts_with(buf, "HTTP/1.1 200 OK\r\n"));
    CHECK(contains(buf, "body{}"));
}

static void test_conditional_get(void)
{
    char *r = exchange("GET /s.css HTTP/1.1\r\nHost: t\r\nConnection: close\r\n\r\n", NULL);
    const char *lm = strstr(r, "Last-Modified: ");
    CHECK(lm != NULL);
    if (lm) {
        lm += strlen("Last-Modified: ");
        const char *e = strstr(lm, "\r\n");
        char date[64];
        size_t l = (size_t)(e - lm);
        memcpy(date, lm, l);
        date[l] = '\0';
        char req[512];
        snprintf(req, sizeof req,
                 "GET /s.css HTTP/1.1\r\nHost: t\r\nIf-Modified-Since: %s\r\nConnection: close\r\n\r\n", date);
        char *r2 = exchange(req, NULL);
        CHECK(starts_with(r2, "HTTP/1.1 304 Not Modified\r\n"));
        CHECK(body_of(r2) && strlen(body_of(r2)) == 0);
        free(r2);

        snprintf(req, sizeof req,
                 "GET /s.css HTTP/1.1\r\nHost: t\r\nIf-Modified-Since: Thu, 01 Jan 1970 00:00:00 GMT\r\n"
                 "Connection: close\r\n\r\n");
        r2 = exchange(req, NULL);
        CHECK(starts_with(r2, "HTTP/1.1 200 OK\r\n"));
        free(r2);
    }
    free(r);
}

static void test_large_file(void)
{
    size_t len = 0;
    char *r = exchange("GET /big.bin HTTP/1.1\r\nHost: t\r\nConnection: close\r\n\r\n", &len);
    CHECK(starts_with(r, "HTTP/1.1 200 OK\r\n"));
    CHECK(contains(r, "Content-Length: 300000\r\n"));
    CHECK(contains(r, "Content-Type: application/octet-stream\r\n"));
    const char *b = r ? body_of(r) : NULL;
    CHECK(b != NULL);
    if (b) {
        size_t blen = len - (size_t)(b - r);
        CHECK(blen == BIG_SIZE);
        int ok = 1;
        for (size_t i = 0; i < blen; i++) {
            if ((unsigned char)b[i] != (unsigned char)('A' + (i % 26))) {
                ok = 0;
                break;
            }
        }
        CHECK(ok);
    }
    free(r);
}

static void test_stats_endpoint(void)
{
    char *r = exchange("GET /api/stats HTTP/1.1\r\nHost: t\r\nConnection: close\r\n\r\n", NULL);
    CHECK(starts_with(r, "HTTP/1.1 200 OK\r\n"));
    CHECK(contains(r, "Content-Type: application/json\r\n"));
    CHECK(contains(r, "Cache-Control: no-store\r\n"));
    CHECK(contains(r, "\"total_requests\":"));
    CHECK(contains(r, "\"recent\":["));
    CHECK(contains(r, "\"path\":\"/big.bin\""));
    CHECK(!contains(r, "\"path\":\"/api/stats\""));
    free(r);

    r = exchange("HEAD /api/stats HTTP/1.1\r\nHost: t\r\nConnection: close\r\n\r\n", NULL);
    CHECK(starts_with(r, "HTTP/1.1 200 OK\r\n"));
    CHECK(body_of(r) && strlen(body_of(r)) == 0);
    free(r);
}

static void test_error_bytes_counted(void)
{
    char *r = exchange("GET /bytes-check HTTP/1.1\r\nHost: t\r\nConnection: close\r\n\r\n", NULL);
    CHECK(body_of(r) != NULL);
    char want[128];
    snprintf(want, sizeof want, "\"path\":\"/bytes-check\",\"status\":404,\"bytes\":%zu}",
             body_of(r) ? strlen(body_of(r)) : 0);
    free(r);
    usleep(50000);

    r = exchange("GET /api/stats HTTP/1.1\r\nHost: t\r\nConnection: close\r\n\r\n", NULL);
    CHECK(contains(r, want));
    free(r);
}

static void *client_thread(void *arg)
{
    int *result = arg;
    *result = 1;
    for (int i = 0; i < 20; i++) {
        char *r = exchange("GET /s.css HTTP/1.1\r\nHost: t\r\nConnection: close\r\n\r\n", NULL);
        if (!starts_with(r, "HTTP/1.1 200 OK\r\n") || !contains(r, "body{}"))
            *result = 0;
        free(r);
    }
    return NULL;
}

static void test_concurrency(void)
{
    enum { N = 16 };
    pthread_t th[N];
    int results[N];
    for (int i = 0; i < N; i++)
        pthread_create(&th[i], NULL, client_thread, &results[i]);
    for (int i = 0; i < N; i++) {
        pthread_join(th[i], NULL);
        CHECK(results[i] == 1);
    }
}

static void run_all(void)
{
    test_get_index();
    test_head();
    test_mime_and_static();
    test_subdir_index();
    test_query_string_ignored();
    test_percent_encoded_name();
    test_not_found();
    test_traversal();
    test_methods();
    test_bad_requests();
    test_uri_too_long();
    test_http10();
    test_keep_alive_header();
    test_pipelining();
    test_split_request();
    test_conditional_get();
    test_large_file();
    test_stats_endpoint();
    test_error_bytes_counted();
    test_concurrency();
}

int main(int argc, char **argv)
{
    signal(SIGPIPE, SIG_IGN);
    if (argc > 1 && strcmp(argv[1], "pool") == 0)
        server_pool_size = 2; /* fewer workers than the 16 concurrent clients: forces queueing */

    char tmpl[] = "/tmp/chttpd_it_XXXXXX";
    char *base = mkdtemp(tmpl);
    if (!base) {
        perror("mkdtemp");
        return 1;
    }

    char root[PATH_MAX], p[PATH_MAX], target[PATH_MAX];
    snprintf(root, sizeof root, "%s/www", base);
    mkdir(root, 0755);
    snprintf(p, sizeof p, "%s/index.html", root);
    write_file(p, "<html>Hello World</html>", 24);
    snprintf(p, sizeof p, "%s/s.css", root);
    write_file(p, "body{}", 6);
    snprintf(p, sizeof p, "%s/with space.txt", root);
    write_file(p, "spaced", 6);
    snprintf(p, sizeof p, "%s/sub", root);
    mkdir(p, 0755);
    snprintf(p, sizeof p, "%s/sub/index.html", root);
    write_file(p, "sub-index", 9);
    snprintf(p, sizeof p, "%s/secret.txt", base);
    write_file(p, "TOPSECRET", 9);
    snprintf(target, sizeof target, "%s/secret.txt", base);
    snprintf(p, sizeof p, "%s/link", root);
    if (symlink(target, p) != 0)
        perror("symlink");

    char *big = malloc(BIG_SIZE);
    for (size_t i = 0; i < BIG_SIZE; i++)
        big[i] = (char)('A' + (i % 26));
    snprintf(p, sizeof p, "%s/big.bin", root);
    write_file(p, big, BIG_SIZE);
    free(big);

    int lfd = server_listen(0, &port);
    if (lfd < 0) {
        perror("server_listen");
        return 1;
    }

    pid_t pid = fork();
    if (pid < 0) {
        perror("fork");
        return 1;
    }
    if (pid == 0) {
        static volatile sig_atomic_t never = 0;
        server_serve(lfd, root, &never);
        _exit(0);
    }
    close(lfd);
    usleep(150000);

    run_all();

    kill(pid, SIGKILL);
    waitpid(pid, NULL, 0);

    char cmd[PATH_MAX + 16];
    snprintf(cmd, sizeof cmd, "rm -rf '%s'", base);
    if (system(cmd) != 0)
        fprintf(stderr, "cleanup failed\n");

    printf("test_server (%s): %d checks, %d failures\n", server_pool_size ? "pool" : "thread per connection",
           checks, failures);
    return failures ? 1 : 0;
}