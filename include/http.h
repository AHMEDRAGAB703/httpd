#ifndef HTTP_H
#define HTTP_H

#include <stddef.h>
#include <time.h>

#define HTTP_MAX_HEADERS 64
#define HTTP_MAX_REQUEST 65536
#define HTTP_MAX_TARGET 2048

typedef struct {
    char name[64];
    char value[1024];
} http_header_t;

typedef struct {
    char method[16];
    char path[HTTP_MAX_TARGET];
    char query[HTTP_MAX_TARGET];
    int version_minor;
    int keep_alive;
    size_t content_length;
    http_header_t headers[HTTP_MAX_HEADERS];
    int header_count;
} http_request_t;

typedef enum {
    HTTP_PARSE_OK = 0,
    HTTP_PARSE_INCOMPLETE,
    HTTP_PARSE_BAD,
    HTTP_PARSE_VERSION,
    HTTP_PARSE_TOO_LARGE,
    HTTP_PARSE_URI_TOO_LONG,
    HTTP_PARSE_UNSUPPORTED
} http_parse_result_t;

typedef enum {
    HTTP_PATH_OK = 0,
    HTTP_PATH_BAD,
    HTTP_PATH_FORBIDDEN,
    HTTP_PATH_NOT_FOUND
} http_path_result_t;

http_parse_result_t http_parse_request(const char *buf, size_t len,
                                       http_request_t *req, size_t *consumed);
const char *http_header(const http_request_t *req, const char *name);
int http_url_decode(const char *src, char *dst, size_t cap);
http_path_result_t http_resolve_path(const char *root, const char *raw_path,
                                     char *out, size_t cap);
const char *http_mime_type(const char *path);
const char *http_status_text(int status);
void http_format_time(time_t t, char *buf, size_t cap);
time_t http_parse_time(const char *s);

int http_send_all(int fd, const void *buf, size_t len);
int http_send_head(int fd, int status, int keep_alive, const char *content_type,
                   long long content_length, const char *extra_headers);
int http_send_error(int fd, int status, int keep_alive, int head_only,
                    const char *extra_headers);

#endif
