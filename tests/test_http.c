#include <limits.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <unistd.h>

#include "http.h"
#include "stats.h"

static int checks;
static int failures;

#define CHECK(cond)                                                          \
    do {                                                                     \
        checks++;                                                            \
        if (!(cond)) {                                                       \
            failures++;                                                      \
            fprintf(stderr, "FAIL %s:%d: %s\n", __FILE__, __LINE__, #cond);  \
        }                                                                    \
    } while (0)

static http_parse_result_t parse(const char *s, http_request_t *req, size_t *consumed)
{
    return http_parse_request(s, strlen(s), req, consumed);
}

static void test_basic_parse(void)
{
    http_request_t req;
    size_t used = 0;
    const char *raw = "GET /index.html?a=1&b=2 HTTP/1.1\r\nHost: example.com\r\nAccept: */*\r\n\r\n";
    CHECK(parse(raw, &req, &used) == HTTP_PARSE_OK);
    CHECK(strcmp(req.method, "GET") == 0);
    CHECK(strcmp(req.path, "/index.html") == 0);
    CHECK(strcmp(req.query, "a=1&b=2") == 0);
    CHECK(req.version_minor == 1);
    CHECK(req.keep_alive == 1);
    CHECK(req.header_count == 2);
    CHECK(used == strlen(raw));
    CHECK(strcmp(http_header(&req, "host"), "example.com") == 0);
    CHECK(strcmp(http_header(&req, "ACCEPT"), "*/*") == 0);
    CHECK(http_header(&req, "X-Missing") == NULL);
}

static void test_incomplete(void)
{
    http_request_t req;
    size_t used = 0;
    CHECK(parse("GET / HTTP/1.1\r\nHost: a\r\n", &req, &used) == HTTP_PARSE_INCOMPLETE);
    CHECK(parse("", &req, &used) == HTTP_PARSE_INCOMPLETE);
    CHECK(parse("POST / HTTP/1.1\r\nHost: a\r\nContent-Length: 5\r\n\r\nab", &req, &used) ==
          HTTP_PARSE_INCOMPLETE);
}

static void test_body_and_pipelining(void)
{
    http_request_t req;
    size_t used = 0;
    const char *first = "POST /x HTTP/1.1\r\nHost: a\r\nContent-Length: 5\r\n\r\nhello";
    char both[512];
    snprintf(both, sizeof both, "%sGET /y HTTP/1.1\r\nHost: a\r\n\r\n", first);
    CHECK(parse(both, &req, &used) == HTTP_PARSE_OK);
    CHECK(used == strlen(first));
    CHECK(req.content_length == 5);
    CHECK(parse(both + used, &req, &used) == HTTP_PARSE_OK);
    CHECK(strcmp(req.path, "/y") == 0);
}

static void test_keep_alive(void)
{
    http_request_t req;
    size_t used;
    CHECK(parse("GET / HTTP/1.1\r\nHost: a\r\nConnection: close\r\n\r\n", &req, &used) == HTTP_PARSE_OK);
    CHECK(req.keep_alive == 0);
    CHECK(parse("GET / HTTP/1.0\r\n\r\n", &req, &used) == HTTP_PARSE_OK);
    CHECK(req.keep_alive == 0);
    CHECK(parse("GET / HTTP/1.0\r\nConnection: keep-alive\r\n\r\n", &req, &used) == HTTP_PARSE_OK);
    CHECK(req.keep_alive == 1);
}

static void test_rejections(void)
{
    http_request_t req;
    size_t used;
    CHECK(parse("GET / HTTP/1.1\r\n\r\n", &req, &used) == HTTP_PARSE_BAD);
    CHECK(parse("GET / HTTP/1.1\r\nHost: a\r\nHost: b\r\n\r\n", &req, &used) == HTTP_PARSE_BAD);
    CHECK(parse("GET / HTTP/2.0\r\nHost: a\r\n\r\n", &req, &used) == HTTP_PARSE_VERSION);
    CHECK(parse("GET / FTP/1.1\r\nHost: a\r\n\r\n", &req, &used) == HTTP_PARSE_BAD);
    CHECK(parse("GET /\r\nHost: a\r\n\r\n", &req, &used) == HTTP_PARSE_BAD);
    CHECK(parse("GET index.html HTTP/1.1\r\nHost: a\r\n\r\n", &req, &used) == HTTP_PARSE_BAD);
    CHECK(parse("GET /a b HTTP/1.1\r\nHost: a\r\n\r\n", &req, &used) == HTTP_PARSE_BAD);
    CHECK(parse("GET / HTTP/1.1\r\nHost: a\r\nBroken\r\n\r\n", &req, &used) == HTTP_PARSE_BAD);
    CHECK(parse("GET / HTTP/1.1\r\nHost: a\r\n folded: x\r\n\r\n", &req, &used) == HTTP_PARSE_BAD);
    CHECK(parse("GET / HTTP/1.1\r\nHost: a\r\nContent-Length: abc\r\n\r\n", &req, &used) == HTTP_PARSE_BAD);
    CHECK(parse("GET / HTTP/1.1\r\nHost: a\r\nContent-Length: 1\r\nContent-Length: 2\r\n\r\n", &req, &used) ==
          HTTP_PARSE_BAD);
    CHECK(parse("POST / HTTP/1.1\r\nHost: a\r\nTransfer-Encoding: chunked\r\n\r\n", &req, &used) ==
          HTTP_PARSE_UNSUPPORTED);
    CHECK(parse("POST / HTTP/1.1\r\nHost: a\r\nContent-Length: 999999\r\n\r\n", &req, &used) ==
          HTTP_PARSE_TOO_LARGE);
}

static void test_uri_too_long(void)
{
    http_request_t req;
    size_t used;
    char *raw = malloc(HTTP_MAX_TARGET + 128);
    size_t n = (size_t)snprintf(raw, 32, "GET /");
    memset(raw + n, 'a', HTTP_MAX_TARGET + 10);
    n += HTTP_MAX_TARGET + 10;
    n += (size_t)snprintf(raw + n, 64, " HTTP/1.1\r\nHost: a\r\n\r\n");
    CHECK(http_parse_request(raw, n, &req, &used) == HTTP_PARSE_URI_TOO_LONG);
    free(raw);
}

static void test_too_many_headers(void)
{
    http_request_t req;
    size_t used;
    char raw[8192];
    size_t n = (size_t)snprintf(raw, sizeof raw, "GET / HTTP/1.1\r\nHost: a\r\n");
    for (int i = 0; i < HTTP_MAX_HEADERS + 2; i++)
        n += (size_t)snprintf(raw + n, sizeof raw - n, "X-H%d: v\r\n", i);
    n += (size_t)snprintf(raw + n, sizeof raw - n, "\r\n");
    CHECK(http_parse_request(raw, n, &req, &used) == HTTP_PARSE_TOO_LARGE);
}

static void test_url_decode(void)
{
    char out[64];
    CHECK(http_url_decode("/a%20b", out, sizeof out) == 4);
    CHECK(strcmp(out, "/a b") == 0);
    CHECK(http_url_decode("/%41%62", out, sizeof out) == 3);
    CHECK(strcmp(out, "/Ab") == 0);
    CHECK(http_url_decode("/%zz", out, sizeof out) == -1);
    CHECK(http_url_decode("/%4", out, sizeof out) == -1);
    CHECK(http_url_decode("/%00", out, sizeof out) == -1);
    CHECK(http_url_decode("/abcdef", out, 4) == -1);
}

static void test_mime(void)
{
    CHECK(strncmp(http_mime_type("/a/b.html"), "text/html", 9) == 0);
    CHECK(strncmp(http_mime_type("x.CSS"), "text/css", 8) == 0);
    CHECK(strcmp(http_mime_type("x.png"), "image/png") == 0);
    CHECK(strcmp(http_mime_type("noext"), "application/octet-stream") == 0);
    CHECK(strcmp(http_mime_type("/dir.d/file"), "application/octet-stream") == 0);
}

static void test_time(void)
{
    char buf[64];
    http_format_time(0, buf, sizeof buf);
    CHECK(strcmp(buf, "Thu, 01 Jan 1970 00:00:00 GMT") == 0);
    CHECK(http_parse_time(buf) == 0);
    CHECK(http_parse_time("garbage") == (time_t)-1);
}

static void write_file(const char *path, const char *content)
{
    FILE *f = fopen(path, "w");
    if (f) {
        fputs(content, f);
        fclose(f);
    }
}

static void test_resolve_path(void)
{
    char tmpl[] = "/tmp/chttpd_unit_XXXXXX";
    char *base = mkdtemp(tmpl);
    CHECK(base != NULL);
    if (!base)
        return;

    char root[PATH_MAX], p[PATH_MAX], out[PATH_MAX];
    snprintf(root, sizeof root, "%s/www", base);
    mkdir(root, 0755);
    snprintf(p, sizeof p, "%s/index.html", root);
    write_file(p, "home");
    snprintf(p, sizeof p, "%s/a.txt", root);
    write_file(p, "a");
    snprintf(p, sizeof p, "%s/sub", root);
    mkdir(p, 0755);
    snprintf(p, sizeof p, "%s/sub/index.html", root);
    write_file(p, "sub");
    snprintf(p, sizeof p, "%s/secret.txt", base);
    write_file(p, "secret");
    snprintf(p, sizeof p, "%s/link", root);
    char target[PATH_MAX];
    snprintf(target, sizeof target, "%s/secret.txt", base);
    CHECK(symlink(target, p) == 0);

    char realroot[PATH_MAX];
    CHECK(realpath(root, realroot) != NULL);

    CHECK(http_resolve_path(realroot, "/", out, sizeof out) == HTTP_PATH_OK);
    CHECK(strstr(out, "/www/index.html") != NULL);
    CHECK(http_resolve_path(realroot, "/a.txt", out, sizeof out) == HTTP_PATH_OK);
    CHECK(http_resolve_path(realroot, "/sub/", out, sizeof out) == HTTP_PATH_OK);
    CHECK(strstr(out, "/sub/index.html") != NULL);
    CHECK(http_resolve_path(realroot, "/sub", out, sizeof out) == HTTP_PATH_OK);
    CHECK(http_resolve_path(realroot, "/missing", out, sizeof out) == HTTP_PATH_NOT_FOUND);
    CHECK(http_resolve_path(realroot, "/../secret.txt", out, sizeof out) == HTTP_PATH_FORBIDDEN);
    CHECK(http_resolve_path(realroot, "/%2e%2e/secret.txt", out, sizeof out) == HTTP_PATH_FORBIDDEN);
    CHECK(http_resolve_path(realroot, "/sub/../a.txt", out, sizeof out) == HTTP_PATH_FORBIDDEN);
    CHECK(http_resolve_path(realroot, "/link", out, sizeof out) == HTTP_PATH_FORBIDDEN);
    CHECK(http_resolve_path(realroot, "/a%00.txt", out, sizeof out) == HTTP_PATH_BAD);
    CHECK(http_resolve_path(realroot, "/a\\b", out, sizeof out) == HTTP_PATH_BAD);

    char cmd[PATH_MAX + 16];
    snprintf(cmd, sizeof cmd, "rm -rf '%s'", base);
    if (system(cmd) != 0)
        fprintf(stderr, "cleanup failed\n");
}

static void test_stats(void)
{
    char buf[16384];
    stats_reset();
    stats_record("1.2.3.4:5", "GET", "/a\"b\\c", 200, 100);
    stats_record("1.2.3.4:5", "GET", "/missing", 404, 0);
    stats_connection_opened();

    size_t n = stats_json(buf, sizeof buf, 3);
    CHECK(n > 0);
    CHECK(n == strlen(buf));
    CHECK(strstr(buf, "\"active\":3") != NULL);
    CHECK(strstr(buf, "\"total_requests\":2") != NULL);
    CHECK(strstr(buf, "\"total_connections\":1") != NULL);
    CHECK(strstr(buf, "\"bytes_sent\":100") != NULL);
    CHECK(strstr(buf, "\"2xx\":1") != NULL);
    CHECK(strstr(buf, "\"4xx\":1") != NULL);
    CHECK(strstr(buf, "/a\\\"b\\\\c") != NULL);
    const char *first = strstr(buf, "/missing");
    const char *second = strstr(buf, "/a\\\"b");
    CHECK(first && second && first < second);

    for (int i = 0; i < 100; i++)
        stats_record("9.9.9.9:1", "GET", "/loop", 200, 1);
    n = stats_json(buf, sizeof buf, 0);
    CHECK(n > 0);
    CHECK(strcmp(buf + n - 2, "]}") == 0);

    char tiny[16];
    CHECK(stats_json(tiny, sizeof tiny, 0) == 0);
}

int main(void)
{
    test_basic_parse();
    test_incomplete();
    test_body_and_pipelining();
    test_keep_alive();
    test_rejections();
    test_uri_too_long();
    test_too_many_headers();
    test_url_decode();
    test_mime();
    test_time();
    test_resolve_path();
    test_stats();

    printf("test_http: %d checks, %d failures\n", checks, failures);
    return failures ? 1 : 0;
}
