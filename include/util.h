#ifndef CFFS_UTIL_H
#define CFFS_UTIL_H

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

typedef struct {
    char *data;
    size_t len;
    size_t cap;
} strbuf_t;

void sb_init(strbuf_t *sb, size_t initial_cap);
void sb_free(strbuf_t *sb);
int sb_append_mem(strbuf_t *sb, const char *s, size_t n);
int sb_append_str(strbuf_t *sb, const char *s);
int sb_appendf(strbuf_t *sb, const char *fmt, ...);
int sb_append_html_escaped(strbuf_t *sb, const char *s);
int sb_append_url_encoded_path(strbuf_t *sb, const char *s);
int sb_append_json_escaped(strbuf_t *sb, const char *s);

/* String & encoding utilities */
char *str_trim(char *s);
char *str_next_tok(char *str, const char *delim, char **saveptr);
int url_decode(const char *src, char *dst, size_t dst_sz);
int query_get_param(const char *query, const char *key, char *out, size_t out_sz);
int base64_decode(const char *in, unsigned char *out, size_t out_cap, size_t *out_len);

/* Validation & formatting */
bool is_valid_single_name(const char *name);
const char *guess_mime_type(const char *filename);
bool is_previewable_media(const char *filename);
void format_human_size(uint64_t bytes, char *buf, size_t sz);
void format_mtime(int64_t mtime, char *buf, size_t sz);
int parse_http_range(const char *range_hdr, uint64_t file_size, uint64_t *start_out, uint64_t *end_out);

#endif /* CFFS_UTIL_H */
