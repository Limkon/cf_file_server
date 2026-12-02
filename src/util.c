#include "util.h"

#include <ctype.h>
#include <inttypes.h>
#include <stdarg.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>

void sb_init(strbuf_t *sb, size_t initial_cap) {
    if (initial_cap < 256) initial_cap = 256;
    sb->data = (char *)malloc(initial_cap);
    sb->len = 0;
    sb->cap = sb->data ? initial_cap : 0;
    if (sb->data) sb->data[0] = '\0';
}

void sb_free(strbuf_t *sb) {
    if (sb && sb->data) {
        free(sb->data);
        sb->data = NULL;
        sb->len = 0;
        sb->cap = 0;
    }
}

static int sb_reserve(strbuf_t *sb, size_t extra) {
    if (!sb->data) return -1;
    if (sb->len + extra + 1 <= sb->cap) return 0;
    size_t new_cap = sb->cap * 2;
    while (new_cap < sb->len + extra + 1) {
        new_cap *= 2;
    }
    char *p = (char *)realloc(sb->data, new_cap);
    if (!p) return -1;
    sb->data = p;
    sb->cap = new_cap;
    return 0;
}

int sb_append_mem(strbuf_t *sb, const char *s, size_t n) {
    if (n == 0) return 0;
    if (sb_reserve(sb, n) != 0) return -1;
    memcpy(sb->data + sb->len, s, n);
    sb->len += n;
    sb->data[sb->len] = '\0';
    return 0;
}

int sb_append_str(strbuf_t *sb, const char *s) {
    if (!s) return 0;
    return sb_append_mem(sb, s, strlen(s));
}

int sb_appendf(strbuf_t *sb, const char *fmt, ...) {
    va_list ap, ap2;
    va_start(ap, fmt);
    va_copy(ap2, ap);
    int needed = vsnprintf(NULL, 0, fmt, ap);
    va_end(ap);
    if (needed < 0) {
        va_end(ap2);
        return -1;
    }
    if (sb_reserve(sb, (size_t)needed) != 0) {
        va_end(ap2);
        return -1;
    }
    vsnprintf(sb->data + sb->len, (size_t)needed + 1, fmt, ap2);
    va_end(ap2);
    sb->len += (size_t)needed;
    return 0;
}

int sb_append_html_escaped(strbuf_t *sb, const char *s) {
    if (!s) return 0;
    for (; *s; s++) {
        switch (*s) {
            case '&':  if (sb_append_str(sb, "&amp;") != 0) return -1; break;
            case '<':  if (sb_append_str(sb, "&lt;") != 0) return -1; break;
            case '>':  if (sb_append_str(sb, "&gt;") != 0) return -1; break;
            case '"':  if (sb_append_str(sb, "&quot;") != 0) return -1; break;
            case '\'': if (sb_append_str(sb, "&#39;") != 0) return -1; break;
            default:   if (sb_append_mem(sb, s, 1) != 0) return -1; break;
        }
    }
    return 0;
}

int sb_append_url_encoded_path(strbuf_t *sb, const char *s) {
    static const char hex[] = "0123456789ABCDEF";
    if (!s) return 0;
    for (; *s; s++) {
        unsigned char c = (unsigned char)*s;
        if ((c >= 'A' && c <= 'Z') || (c >= 'a' && c <= 'z') ||
            (c >= '0' && c <= '9') || c == '-' || c == '_' ||
            c == '.' || c == '~' || c == '/') {
            if (sb_append_mem(sb, (const char *)&c, 1) != 0) return -1;
        } else {
            char enc[3] = { '%', hex[c >> 4], hex[c & 0x0F] };
            if (sb_append_mem(sb, enc, 3) != 0) return -1;
        }
    }
    return 0;
}

int sb_append_json_escaped(strbuf_t *sb, const char *s) {
    if (!s) return 0;
    for (; *s; s++) {
        unsigned char c = (unsigned char)*s;
        switch (c) {
            case '"':  if (sb_append_str(sb, "\\\"") != 0) return -1; break;
            case '\\': if (sb_append_str(sb, "\\\\") != 0) return -1; break;
            case '\n': if (sb_append_str(sb, "\\n") != 0) return -1; break;
            case '\r': if (sb_append_str(sb, "\\r") != 0) return -1; break;
            case '\t': if (sb_append_str(sb, "\\t") != 0) return -1; break;
            default:
                if (c < 0x20) {
                    if (sb_appendf(sb, "\\u%04x", (unsigned int)c) != 0) return -1;
                } else {
                    if (sb_append_mem(sb, (const char *)&c, 1) != 0) return -1;
                }
                break;
        }
    }
    return 0;
}

char *str_trim(char *s) {
    if (!s) return NULL;
    /* Strip UTF-8 BOM if present at start of line */
    if ((unsigned char)s[0] == 0xEF &&
        (unsigned char)s[1] == 0xBB &&
        (unsigned char)s[2] == 0xBF) {
        s += 3;
    }
    while (*s && isspace((unsigned char)*s)) s++;
    size_t len = strlen(s);
    while (len > 0 && isspace((unsigned char)s[len - 1])) {
        s[--len] = '\0';
    }
    return s;
}

char *str_next_tok(char *str, const char *delim, char **saveptr) {
    char *s = str ? str : *saveptr;
    if (!s) return NULL;
    s += strspn(s, delim);
    if (*s == '\0') {
        *saveptr = NULL;
        return NULL;
    }
    char *end = s + strcspn(s, delim);
    if (*end != '\0') {
        *end = '\0';
        *saveptr = end + 1;
    } else {
        *saveptr = NULL;
    }
    return s;
}

static int hex_val(char c) {
    if (c >= '0' && c <= '9') return c - '0';
    if (c >= 'a' && c <= 'f') return c - 'a' + 10;
    if (c >= 'A' && c <= 'F') return c - 'A' + 10;
    return -1;
}

int url_decode(const char *src, char *dst, size_t dst_sz) {
    if (!src || !dst || dst_sz == 0) return -1;
    size_t di = 0;
    for (size_t si = 0; src[si] != '\0'; si++) {
        if (di + 1 >= dst_sz) return -1;
        if (src[si] == '%' && src[si + 1] && src[si + 2]) {
            int h1 = hex_val(src[si + 1]);
            int h2 = hex_val(src[si + 2]);
            if (h1 >= 0 && h2 >= 0) {
                unsigned char ch = (unsigned char)((h1 << 4) | h2);
                if (ch == 0) return -1; /* Reject embedded NUL byte */
                dst[di++] = (char)ch;
                si += 2;
                continue;
            }
        } else if (src[si] == '+') {
            dst[di++] = ' ';
            continue;
        }
        dst[di++] = src[si];
    }
    dst[di] = '\0';
    return 0;
}

int query_get_param(const char *query, const char *key, char *out, size_t out_sz) {
    if (!query || !key || !out || out_sz == 0) return -1;
    size_t klen = strlen(key);
    const char *p = query;
    while (*p) {
        const char *amp = strchr(p, '&');
        size_t seg_len = amp ? (size_t)(amp - p) : strlen(p);
        const char *eq = memchr(p, '=', seg_len);
        if (eq && (size_t)(eq - p) == klen && strncmp(p, key, klen) == 0) {
            size_t vlen = seg_len - klen - 1;
            char raw[2048];
            if (vlen >= sizeof(raw)) return -1;
            memcpy(raw, eq + 1, vlen);
            raw[vlen] = '\0';
            return url_decode(raw, out, out_sz);
        }
        if (!amp) break;
        p = amp + 1;
    }
    return -1;
}

static int b64_idx(unsigned char c) {
    if (c >= 'A' && c <= 'Z') return c - 'A';
    if (c >= 'a' && c <= 'z') return c - 'a' + 26;
    if (c >= '0' && c <= '9') return c - '0' + 52;
    if (c == '+') return 62;
    if (c == '/') return 63;
    return -1;
}

int base64_decode(const char *in, unsigned char *out, size_t out_cap, size_t *out_len) {
    if (!in || !out || out_cap == 0) return -1;
    size_t o = 0;
    uint32_t val = 0;
    int bits = -8;
    for (const unsigned char *p = (const unsigned char *)in; *p; p++) {
        if (isspace(*p)) continue;
        if (*p == '=') break;
        int d = b64_idx(*p);
        if (d < 0) return -1;
        val = (val << 6) | (uint32_t)d;
        bits += 6;
        if (bits >= 0) {
            if (o + 1 >= out_cap) return -1;
            out[o++] = (unsigned char)((val >> bits) & 0xFF);
            bits -= 8;
        }
    }
    out[o] = '\0';
    if (out_len) *out_len = o;
    return 0;
}

bool is_valid_single_name(const char *name) {
    if (!name || *name == '\0') return false;
    if (strcmp(name, ".") == 0 || strcmp(name, "..") == 0) return false;
    size_t len = strlen(name);
    if (len > 240) return false;
    /* Disallow trailing dot or space on Windows */
    if (name[len - 1] == '.' || name[len - 1] == ' ') return false;

    for (size_t i = 0; i < len; i++) {
        unsigned char c = (unsigned char)name[i];
        if (c < 0x20) return false;
        if (c == '/' || c == '\\' || c == ':' || c == '*' ||
            c == '?' || c == '"' || c == '<' || c == '>' || c == '|') {
            return false;
        }
    }
    return true;
}

static int str_ieq(const char *a, const char *b) {
    while (*a && *b) {
        if (tolower((unsigned char)*a) != tolower((unsigned char)*b)) return 0;
        a++;
        b++;
    }
    return *a == '\0' && *b == '\0';
}

const char *guess_mime_type(const char *filename) {
    if (!filename) return "application/octet-stream";
    const char *dot = strrchr(filename, '.');
    if (!dot || dot[1] == '\0') return "application/octet-stream";
    const char *ext = dot + 1;

    if (str_ieq(ext, "html") || str_ieq(ext, "htm")) return "text/html; charset=utf-8";
    if (str_ieq(ext, "txt") || str_ieq(ext, "log") || str_ieq(ext, "ini") ||
        str_ieq(ext, "md") || str_ieq(ext, "c") || str_ieq(ext, "h") ||
        str_ieq(ext, "py") || str_ieq(ext, "bat") || str_ieq(ext, "ps1"))
        return "text/plain; charset=utf-8";
    if (str_ieq(ext, "json")) return "application/json; charset=utf-8";
    if (str_ieq(ext, "css")) return "text/css; charset=utf-8";
    if (str_ieq(ext, "js")) return "application/javascript; charset=utf-8";
    if (str_ieq(ext, "pdf")) return "application/pdf";

    if (str_ieq(ext, "jpg") || str_ieq(ext, "jpeg")) return "image/jpeg";
    if (str_ieq(ext, "png")) return "image/png";
    if (str_ieq(ext, "gif")) return "image/gif";
    if (str_ieq(ext, "webp")) return "image/webp";
    if (str_ieq(ext, "svg")) return "image/svg+xml";
    if (str_ieq(ext, "ico")) return "image/x-icon";

    if (str_ieq(ext, "mp4") || str_ieq(ext, "m4v")) return "video/mp4";
    if (str_ieq(ext, "webm")) return "video/webm";
    if (str_ieq(ext, "mkv")) return "video/x-matroska";
    if (str_ieq(ext, "mov")) return "video/quicktime";
    if (str_ieq(ext, "mp3")) return "audio/mpeg";
    if (str_ieq(ext, "wav")) return "audio/wav";
    if (str_ieq(ext, "flac")) return "audio/flac";
    if (str_ieq(ext, "ogg") || str_ieq(ext, "opus")) return "audio/ogg";
    if (str_ieq(ext, "m4a") || str_ieq(ext, "aac")) return "audio/mp4";

    if (str_ieq(ext, "zip")) return "application/zip";
    if (str_ieq(ext, "7z")) return "application/x-7z-compressed";
    if (str_ieq(ext, "rar")) return "application/vnd.rar";

    return "application/octet-stream";
}

bool is_previewable_media(const char *filename) {
    const char *mime = guess_mime_type(filename);
    return (strncmp(mime, "video/", 6) == 0 ||
            strncmp(mime, "audio/", 6) == 0 ||
            strncmp(mime, "image/", 6) == 0 ||
            strncmp(mime, "text/plain", 10) == 0 ||
            strcmp(mime, "application/pdf") == 0);
}

void format_human_size(uint64_t bytes, char *buf, size_t sz) {
    static const char *units[] = { "B", "KB", "MB", "GB", "TB" };
    double val = (double)bytes;
    int u = 0;
    while (val >= 1024.0 && u < 4) {
        val /= 1024.0;
        u++;
    }
    if (u == 0) {
        snprintf(buf, sz, "%" PRIu64 " B", bytes);
    } else {
        snprintf(buf, sz, "%.2f %s", val, units[u]);
    }
}

void format_mtime(int64_t mtime, char *buf, size_t sz) {
    if (mtime <= 0) {
        snprintf(buf, sz, "-");
        return;
    }
    time_t t = (time_t)mtime;
    struct tm tmv;
#ifdef _WIN32
    if (localtime_s(&tmv, &t) != 0) {
        snprintf(buf, sz, "-");
        return;
    }
#else
    if (localtime_r(&t, &tmv) == NULL) {
        snprintf(buf, sz, "-");
        return;
    }
#endif
    strftime(buf, sz, "%Y-%m-%d %H:%M", &tmv);
}

int parse_http_range(const char *range_hdr, uint64_t file_size, uint64_t *start_out, uint64_t *end_out) {
    if (!range_hdr || file_size == 0) return -1;
    if (strncmp(range_hdr, "bytes=", 6) != 0) return -1;
    const char *spec = range_hdr + 6;
    const char *dash = strchr(spec, '-');
    if (!dash) return -1;

    uint64_t start = 0;
    uint64_t end = file_size - 1;

    if (dash == spec) {
        /* Suffix range: bytes=-500 */
        char *endp = NULL;
        unsigned long long suffix = strtoull(dash + 1, &endp, 10);
        if (endp == dash + 1 || suffix == 0) return -1;
        start = (suffix >= file_size) ? 0 : (file_size - suffix);
    } else {
        char *endp = NULL;
        unsigned long long s = strtoull(spec, &endp, 10);
        if (endp != dash) return -1;
        start = (uint64_t)s;
        if (dash[1] != '\0' && dash[1] != ',') {
            char *endp2 = NULL;
            unsigned long long e = strtoull(dash + 1, &endp2, 10);
            if (endp2 == dash + 1) return -1;
            end = (uint64_t)e;
        }
    }

    if (start >= file_size || start > end) return -2; /* 416 Range Not Satisfiable */
    if (end >= file_size) end = file_size - 1;

    *start_out = start;
    *end_out = end;
    return 0;
}
