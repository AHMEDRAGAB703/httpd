#include "http.h"

#include <errno.h>
#include <stdarg.h>
#include <stdio.h>
#include <string.h>
#include <sys/socket.h>
#include <sys/types.h>

int http_send_all(int fd, const void *buf, size_t len)
{
    const char *p = buf;
    while (len > 0) {
        ssize_t n = send(fd, p, len, MSG_NOSIGNAL);
        if (n < 0) {
            if (errno == EINTR)
                continue;
            return -1;
        }
        p += n;
        len -= (size_t)n;
    }
    return 0;
}

static int append(char *buf, size_t cap, size_t *off, const char *fmt, ...)
{
    va_list ap;
    va_start(ap, fmt);
    int n = vsnprintf(buf + *off, cap - *off, fmt, ap);
    va_end(ap);
    if (n < 0 || (size_t)n >= cap - *off)
        return -1;
    *off += (size_t)n;
    return 0;
}

int http_send_head(int fd, int status, int keep_alive, const char *content_type,
                   long long content_length, const char *extra_headers)
{
    char head[2048];
    char date[64];
    size_t off = 0;
    http_format_time(time(NULL), date, sizeof date);

    if (append(head, sizeof head, &off,
               "HTTP/1.1 %d %s\r\nDate: %s\r\nServer: chttpd/1.0\r\nConnection: %s\r\n",
               status, http_status_text(status), date, keep_alive ? "keep-alive" : "close") < 0)
        return -1;
    if (content_type && append(head, sizeof head, &off, "Content-Type: %s\r\n", content_type) < 0)
        return -1;
    if (content_length >= 0 &&
        append(head, sizeof head, &off, "Content-Length: %lld\r\n", content_length) < 0)
        return -1;
    if (extra_headers && append(head, sizeof head, &off, "%s", extra_headers) < 0)
        return -1;
    if (append(head, sizeof head, &off, "\r\n") < 0)
        return -1;
    return http_send_all(fd, head, off);
}

int http_send_error(int fd, int status, int keep_alive, int head_only,
                    const char *extra_headers)
{
    char body[1536];
    const char *text = http_status_text(status);
    int n = snprintf(body, sizeof body,
                     "<!DOCTYPE html><html><head><meta charset=\"utf-8\">"
                     "<meta name=\"viewport\" content=\"width=device-width,initial-scale=1\">"
                     "<title>%d %s</title><style>"
                     "body{font-family:system-ui,sans-serif;display:grid;place-items:center;"
                     "min-height:100vh;margin:0;background:#0b1020;color:#e8ecf8}"
                     "main{text-align:center;padding:2rem}"
                     "h1{font-size:2.4rem;margin:0 0 .5rem;background:linear-gradient(90deg,#818cf8,#22d3ee);"
                     "-webkit-background-clip:text;background-clip:text;color:transparent}"
                     "p{color:#94a3c4;margin:0 0 1.4rem}"
                     "a{color:#22d3ee;text-decoration:none;border:1px solid #22d3ee55;"
                     "padding:.5rem 1rem;border-radius:999px}"
                     "</style></head><body><main><h1>%d %s</h1><p>chttpd/1.0</p>"
                     "<a href=\"/\">Back to home</a></main></body></html>\n",
                     status, text, status, text);
    if (n < 0 || (size_t)n >= sizeof body)
        return -1;
    if (http_send_head(fd, status, keep_alive, "text/html; charset=utf-8", n, extra_headers) < 0)
        return -1;
    if (head_only)
        return 0;
    return http_send_all(fd, body, (size_t)n) < 0 ? -1 : n;
}