#include "http.h"

#include <ctype.h>
#include <errno.h>
#include <limits.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <strings.h>
#include <sys/stat.h>
#include <time.h>

static int is_token_char(unsigned char c)
{
    return c != 0 && (isalnum(c) || strchr("!#$%&'*+-.^_`|~", c) != NULL);
}

static int hex_value(int c)
{
    if (c >= '0' && c <= '9')
        return c - '0';
    return tolower(c) - 'a' + 10;
}

const char *http_header(const http_request_t *req, const char *name)
{
    for (int i = 0; i < req->header_count; i++) {
        if (strcasecmp(req->headers[i].name, name) == 0)
            return req->headers[i].value;
    }
    return NULL;
}

static int parse_content_length(const char *s, size_t *out)
{
    size_t n = strlen(s);
    if (n == 0 || n > 9)
        return -1;
    size_t v = 0;
    for (size_t i = 0; i < n; i++) {
        if (!isdigit((unsigned char)s[i]))
            return -1;
        v = v * 10 + (size_t)(s[i] - '0');
    }
    *out = v;
    return 0;
}

http_parse_result_t http_parse_request(const char *buf, size_t len,
                                       http_request_t *req, size_t *consumed)
{
    const char *end = memmem(buf, len, "\r\n\r\n", 4);
    if (!end)
        return len >= HTTP_MAX_REQUEST ? HTTP_PARSE_TOO_LARGE : HTTP_PARSE_INCOMPLETE;

    size_t head_len = (size_t)(end - buf) + 4;
    const char *hdr_end = end + 2;
    memset(req, 0, sizeof *req);

    const char *line_end = memmem(buf, (size_t)(hdr_end - buf), "\r\n", 2);
    size_t line_len = (size_t)(line_end - buf);
    const char *sp1 = memchr(buf, ' ', line_len);
    const char *sp2 = memrchr(buf, ' ', line_len);
    if (!sp1 || sp1 == sp2)
        return HTTP_PARSE_BAD;

    size_t mlen = (size_t)(sp1 - buf);
    if (mlen == 0 || mlen >= sizeof req->method)
        return HTTP_PARSE_BAD;
    for (size_t i = 0; i < mlen; i++) {
        if (!is_token_char((unsigned char)buf[i]))
            return HTTP_PARSE_BAD;
    }
    memcpy(req->method, buf, mlen);

    const char *target = sp1 + 1;
    size_t tlen = (size_t)(sp2 - target);
    if (tlen == 0)
        return HTTP_PARSE_BAD;
    if (tlen >= HTTP_MAX_TARGET)
        return HTTP_PARSE_URI_TOO_LONG;
    for (size_t i = 0; i < tlen; i++) {
        unsigned char c = (unsigned char)target[i];
        if (c <= 0x20 || c == 0x7f)
            return HTTP_PARSE_BAD;
    }
    if (target[0] != '/')
        return HTTP_PARSE_BAD;

    const char *ver = sp2 + 1;
    size_t vlen = (size_t)(line_end - ver);
    if (vlen == 8 && memcmp(ver, "HTTP/1.1", 8) == 0)
        req->version_minor = 1;
    else if (vlen == 8 && memcmp(ver, "HTTP/1.0", 8) == 0)
        req->version_minor = 0;
    else if (vlen == 8 && memcmp(ver, "HTTP/", 5) == 0 && isdigit((unsigned char)ver[5]) &&
             ver[6] == '.' && isdigit((unsigned char)ver[7]))
        return HTTP_PARSE_VERSION;
    else
        return HTTP_PARSE_BAD;

    char full[HTTP_MAX_TARGET];
    memcpy(full, target, tlen);
    full[tlen] = '\0';
    char *frag = strchr(full, '#');
    if (frag)
        *frag = '\0';
    char *q = strchr(full, '?');
    if (q) {
        *q = '\0';
        snprintf(req->query, sizeof req->query, "%s", q + 1);
    }
    snprintf(req->path, sizeof req->path, "%s", full);

    const char *p = line_end + 2;
    while (p < hdr_end) {
        const char *le = memmem(p, (size_t)(hdr_end - p), "\r\n", 2);
        if (!le || le == p)
            return HTTP_PARSE_BAD;
        if (*p == ' ' || *p == '\t')
            return HTTP_PARSE_BAD;
        const char *colon = memchr(p, ':', (size_t)(le - p));
        if (!colon || colon == p)
            return HTTP_PARSE_BAD;
        size_t nlen = (size_t)(colon - p);
        if (nlen >= sizeof req->headers[0].name)
            return HTTP_PARSE_BAD;
        for (size_t i = 0; i < nlen; i++) {
            if (!is_token_char((unsigned char)p[i]))
                return HTTP_PARSE_BAD;
        }
        const char *v = colon + 1;
        const char *ve = le;
        while (v < ve && (*v == ' ' || *v == '\t'))
            v++;
        while (ve > v && (ve[-1] == ' ' || ve[-1] == '\t'))
            ve--;
        size_t vl = (size_t)(ve - v);
        if (vl >= sizeof req->headers[0].value)
            return HTTP_PARSE_TOO_LARGE;
        if (memchr(v, '\0', vl))
            return HTTP_PARSE_BAD;
        if (req->header_count >= HTTP_MAX_HEADERS)
            return HTTP_PARSE_TOO_LARGE;
        http_header_t *h = &req->headers[req->header_count++];
        memcpy(h->name, p, nlen);
        memcpy(h->value, v, vl);
        p = le + 2;
    }

    int host_count = 0;
    int have_cl = 0;
    size_t cl = 0;
    for (int i = 0; i < req->header_count; i++) {
        const http_header_t *h = &req->headers[i];
        if (strcasecmp(h->name, "Host") == 0) {
            host_count++;
        } else if (strcasecmp(h->name, "Content-Length") == 0) {
            size_t v;
            if (parse_content_length(h->value, &v) < 0)
                return HTTP_PARSE_BAD;
            if (have_cl && v != cl)
                return HTTP_PARSE_BAD;
            have_cl = 1;
            cl = v;
        } else if (strcasecmp(h->name, "Transfer-Encoding") == 0) {
            return HTTP_PARSE_UNSUPPORTED;
        }
    }
    if (host_count > 1)
        return HTTP_PARSE_BAD;
    if (req->version_minor == 1) {
        const char *host = http_header(req, "Host");
        if (!host || !*host)
            return HTTP_PARSE_BAD;
    }

    const char *conn = http_header(req, "Connection");
    if (req->version_minor == 1)
        req->keep_alive = !(conn && strcasestr(conn, "close"));
    else
        req->keep_alive = conn && strcasestr(conn, "keep-alive") != NULL;

    req->content_length = cl;
    if (cl > HTTP_MAX_REQUEST - head_len)
        return HTTP_PARSE_TOO_LARGE;
    if (len < head_len + cl)
        return HTTP_PARSE_INCOMPLETE;

    *consumed = head_len + cl;
    return HTTP_PARSE_OK;
}

int http_url_decode(const char *src, char *dst, size_t cap)
{
    if (cap == 0)
        return -1;
    size_t o = 0;
    for (size_t i = 0; src[i]; i++) {
        unsigned char c = (unsigned char)src[i];
        if (c == '%') {
            if (!isxdigit((unsigned char)src[i + 1]) || !isxdigit((unsigned char)src[i + 2]))
                return -1;
            c = (unsigned char)(hex_value(src[i + 1]) * 16 + hex_value(src[i + 2]));
            if (c == 0)
                return -1;
            i += 2;
        }
        if (o + 1 >= cap)
            return -1;
        dst[o++] = (char)c;
    }
    dst[o] = '\0';
    return (int)o;
}

static int inside_root(const char *root, size_t rl, const char *p)
{
    if (rl == 1 && root[0] == '/')
        return 1;
    if (strncmp(p, root, rl) != 0)
        return 0;
    return p[rl] == '/' || p[rl] == '\0';
}

http_path_result_t http_resolve_path(const char *root, const char *raw_path,
                                     char *out, size_t cap)
{
    char decoded[HTTP_MAX_TARGET];
    if (http_url_decode(raw_path, decoded, sizeof decoded) < 0)
        return HTTP_PATH_BAD;
    if (decoded[0] != '/' || strchr(decoded, '\\'))
        return HTTP_PATH_BAD;

    for (const char *s = decoded; *s;) {
        while (*s == '/')
            s++;
        const char *e = s;
        while (*e && *e != '/')
            e++;
        if (e - s == 2 && s[0] == '.' && s[1] == '.')
            return HTTP_PATH_FORBIDDEN;
        s = e;
    }

    char cand[PATH_MAX];
    size_t rl = strlen(root);
    int n = snprintf(cand, sizeof cand, "%s%s", root, decoded);
    if (n < 0 || (size_t)n >= sizeof cand)
        return HTTP_PATH_BAD;

    char res[PATH_MAX];
    if (!realpath(cand, res))
        return errno == EACCES ? HTTP_PATH_FORBIDDEN : HTTP_PATH_NOT_FOUND;
    if (!inside_root(root, rl, res))
        return HTTP_PATH_FORBIDDEN;

    struct stat st;
    if (stat(res, &st) != 0)
        return HTTP_PATH_NOT_FOUND;

    if (S_ISDIR(st.st_mode)) {
        size_t l = strlen(res);
        static const char idx[] = "/index.html";
        if (l + sizeof idx > sizeof res)
            return HTTP_PATH_BAD;
        memcpy(res + l, idx, sizeof idx);
        char res2[PATH_MAX];
        if (!realpath(res, res2))
            return errno == EACCES ? HTTP_PATH_FORBIDDEN : HTTP_PATH_NOT_FOUND;
        if (!inside_root(root, rl, res2))
            return HTTP_PATH_FORBIDDEN;
        memcpy(res, res2, strlen(res2) + 1);
    }

    size_t rlen = strlen(res);
    if (rlen >= cap)
        return HTTP_PATH_BAD;
    memcpy(out, res, rlen + 1);
    return HTTP_PATH_OK;
}

const char *http_mime_type(const char *path)
{
    static const struct {
        const char *ext;
        const char *type;
    } table[] = {
        {"html", "text/html; charset=utf-8"},
        {"htm", "text/html; charset=utf-8"},
        {"css", "text/css; charset=utf-8"},
        {"js", "application/javascript; charset=utf-8"},
        {"json", "application/json"},
        {"txt", "text/plain; charset=utf-8"},
        {"xml", "application/xml"},
        {"png", "image/png"},
        {"jpg", "image/jpeg"},
        {"jpeg", "image/jpeg"},
        {"gif", "image/gif"},
        {"svg", "image/svg+xml"},
        {"ico", "image/x-icon"},
        {"pdf", "application/pdf"},
        {"woff2", "font/woff2"},
        {"mp4", "video/mp4"},
        {"zip", "application/zip"},
    };
    const char *dot = strrchr(path, '.');
    const char *slash = strrchr(path, '/');
    if (!dot || (slash && dot < slash))
        return "application/octet-stream";
    for (size_t i = 0; i < sizeof table / sizeof table[0]; i++) {
        if (strcasecmp(dot + 1, table[i].ext) == 0)
            return table[i].type;
    }
    return "application/octet-stream";
}

const char *http_status_text(int status)
{
    switch (status) {
    case 200: return "OK";
    case 204: return "No Content";
    case 304: return "Not Modified";
    case 400: return "Bad Request";
    case 403: return "Forbidden";
    case 404: return "Not Found";
    case 405: return "Method Not Allowed";
    case 408: return "Request Timeout";
    case 413: return "Payload Too Large";
    case 414: return "URI Too Long";
    case 500: return "Internal Server Error";
    case 501: return "Not Implemented";
    case 503: return "Service Unavailable";
    case 505: return "HTTP Version Not Supported";
    default: return "Unknown";
    }
}

void http_format_time(time_t t, char *buf, size_t cap)
{
    struct tm tm;
    gmtime_r(&t, &tm);
    strftime(buf, cap, "%a, %d %b %Y %H:%M:%S GMT", &tm);
}

time_t http_parse_time(const char *s)
{
    struct tm tm;
    memset(&tm, 0, sizeof tm);
    if (!strptime(s, "%a, %d %b %Y %H:%M:%S GMT", &tm))
        return (time_t)-1;
    return timegm(&tm);
}
