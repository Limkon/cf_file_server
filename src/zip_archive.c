#include "zip_archive.h"

#include <stdint.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>

typedef struct {
    char *name;
    uint64_t size;
    uint64_t offset;
    uint32_t crc;
    uint16_t dos_time;
    uint16_t dos_date;
    bool is_dir;
} zip_entry_t;

typedef struct {
    FILE *out;
    zip_entry_t *entries;
    size_t count;
    size_t capacity;
    uint32_t crc_table[256];
    char root[CFFS_MAX_PATH];
    char error[256];
} zip_ctx_t;

static int put_u16(FILE *fp, uint16_t v) {
    unsigned char b[2] = {(unsigned char)v, (unsigned char)(v >> 8)};
    return fwrite(b, 1, sizeof(b), fp) == sizeof(b) ? 0 : -1;
}

static int put_u32(FILE *fp, uint32_t v) {
    unsigned char b[4] = {(unsigned char)v, (unsigned char)(v >> 8),
                          (unsigned char)(v >> 16), (unsigned char)(v >> 24)};
    return fwrite(b, 1, sizeof(b), fp) == sizeof(b) ? 0 : -1;
}

static int put_u64(FILE *fp, uint64_t v) {
    unsigned char b[8];
    for (int i = 0; i < 8; i++) b[i] = (unsigned char)(v >> (i * 8));
    return fwrite(b, 1, sizeof(b), fp) == sizeof(b) ? 0 : -1;
}

static uint64_t out_pos(FILE *fp) {
    int64_t pos = fs_ftell64(fp);
    return pos < 0 ? UINT64_MAX : (uint64_t)pos;
}

static bool path_is_within_root(const char *root, const char *target) {
    size_t root_len = strlen(root);
    if (strlen(target) < root_len) return false;
#ifdef _WIN32
    for (size_t i = 0; i < root_len; i++) {
        unsigned char a = (unsigned char)root[i];
        unsigned char b = (unsigned char)target[i];
        if (a >= 'A' && a <= 'Z') a = (unsigned char)(a - 'A' + 'a');
        if (b >= 'A' && b <= 'Z') b = (unsigned char)(b - 'A' + 'a');
        if (a != b) return false;
    }
#else
    if (strncmp(root, target, root_len) != 0) return false;
#endif
    return target[root_len] == '\0' || root[root_len - 1] == PATH_SEP_CHAR ||
           target[root_len] == PATH_SEP_CHAR;
}

static void init_crc_table(zip_ctx_t *ctx) {
    for (uint32_t i = 0; i < 256; i++) {
        uint32_t c = i;
        for (int bit = 0; bit < 8; bit++) c = (c & 1) ? (0xedb88320U ^ (c >> 1)) : (c >> 1);
        ctx->crc_table[i] = c;
    }
}

static uint32_t crc_update(zip_ctx_t *ctx, uint32_t crc, const unsigned char *data, size_t len) {
    for (size_t i = 0; i < len; i++) crc = ctx->crc_table[(crc ^ data[i]) & 0xffU] ^ (crc >> 8);
    return crc;
}

static void dos_datetime(int64_t timestamp, uint16_t *dos_date, uint16_t *dos_time) {
    time_t value = (time_t)timestamp;
    struct tm tm_value;
#ifdef _WIN32
    if (localtime_s(&tm_value, &value) != 0) memset(&tm_value, 0, sizeof(tm_value));
#else
    if (!localtime_r(&value, &tm_value)) memset(&tm_value, 0, sizeof(tm_value));
#endif
    int year = tm_value.tm_year + 1900;
    if (year < 1980) year = 1980;
    if (year > 2107) year = 2107;
    *dos_date = (uint16_t)(((year - 1980) << 9) | ((tm_value.tm_mon + 1) << 5) | tm_value.tm_mday);
    *dos_time = (uint16_t)((tm_value.tm_hour << 11) | (tm_value.tm_min << 5) | (tm_value.tm_sec / 2));
}

static int add_entry_meta(zip_ctx_t *ctx, const char *name, bool is_dir, int64_t mtime,
                          zip_entry_t **out) {
    size_t name_len = strlen(name);
    if (name_len == 0 || name_len > UINT16_MAX) return -1;
    if (ctx->count == ctx->capacity) {
        size_t next = ctx->capacity ? ctx->capacity * 2 : 128;
        zip_entry_t *p = (zip_entry_t *)realloc(ctx->entries, next * sizeof(*p));
        if (!p) return -1;
        ctx->entries = p;
        ctx->capacity = next;
    }
    zip_entry_t *entry = &ctx->entries[ctx->count++];
    memset(entry, 0, sizeof(*entry));
    entry->name = (char *)malloc(name_len + 1);
    if (!entry->name) return -1;
    memcpy(entry->name, name, name_len + 1);
    entry->is_dir = is_dir;
    dos_datetime(mtime, &entry->dos_date, &entry->dos_time);
    entry->offset = out_pos(ctx->out);
    if (entry->offset == UINT64_MAX) return -1;
    *out = entry;
    return 0;
}

static int write_local_header(zip_ctx_t *ctx, zip_entry_t *entry) {
    size_t name_len = strlen(entry->name);
    if (put_u32(ctx->out, 0x04034b50U) || put_u16(ctx->out, 45) ||
        put_u16(ctx->out, 0x0800) || put_u16(ctx->out, 0) ||
        put_u16(ctx->out, entry->dos_time) || put_u16(ctx->out, entry->dos_date) ||
        put_u32(ctx->out, 0) || put_u32(ctx->out, UINT32_MAX) || put_u32(ctx->out, UINT32_MAX) ||
        put_u16(ctx->out, (uint16_t)name_len) || put_u16(ctx->out, 20) ||
        fwrite(entry->name, 1, name_len, ctx->out) != name_len ||
        put_u16(ctx->out, 0x0001) || put_u16(ctx->out, 16) ||
        put_u64(ctx->out, 0) || put_u64(ctx->out, 0)) return -1;
    return 0;
}

static int patch_local_header(zip_ctx_t *ctx, zip_entry_t *entry) {
    uint64_t end = out_pos(ctx->out);
    size_t name_len = strlen(entry->name);
    if (end == UINT64_MAX || fs_fseek64(ctx->out, entry->offset + 14, SEEK_SET) != 0 ||
        put_u32(ctx->out, entry->crc) != 0 ||
        fs_fseek64(ctx->out, entry->offset + 30 + name_len + 4, SEEK_SET) != 0 ||
        put_u64(ctx->out, entry->size) != 0 || put_u64(ctx->out, entry->size) != 0 ||
        fs_fseek64(ctx->out, end, SEEK_SET) != 0) return -1;
    return 0;
}

static int archive_item(zip_ctx_t *ctx, const char *root, const char *real_path,
                        const char *zip_name, bool is_dir, int64_t mtime) {
    zip_entry_t *entry;
    if (add_entry_meta(ctx, zip_name, is_dir, mtime, &entry) != 0 || write_local_header(ctx, entry) != 0) {
        snprintf(ctx->error, sizeof(ctx->error), "无法创建 ZIP 条目");
        return -1;
    }

    if (!is_dir) {
        FILE *in = fs_fopen_utf8(real_path, "rb");
        if (!in) {
            snprintf(ctx->error, sizeof(ctx->error), "无法读取文件: %s", zip_name);
            return -1;
        }
        unsigned char *buf = (unsigned char *)malloc(65536);
        if (!buf) { fclose(in); return -1; }
        uint32_t crc = UINT32_MAX;
        size_t got;
        while ((got = fread(buf, 1, 65536, in)) > 0) {
            if (fwrite(buf, 1, got, ctx->out) != got) {
                free(buf); fclose(in);
                snprintf(ctx->error, sizeof(ctx->error), "临时 ZIP 写入失败（磁盘空间可能不足）");
                return -1;
            }
            crc = crc_update(ctx, crc, buf, got);
            entry->size += got;
        }
        bool read_error = ferror(in) != 0;
        free(buf);
        fclose(in);
        if (read_error) {
            snprintf(ctx->error, sizeof(ctx->error), "读取文件失败: %s", zip_name);
            return -1;
        }
        entry->crc = crc ^ UINT32_MAX;
    }
    if (patch_local_header(ctx, entry) != 0) return -1;

    if (is_dir) {
        fs_dir_t *dir = fs_opendir_utf8(real_path);
        if (!dir) {
            snprintf(ctx->error, sizeof(ctx->error), "无法读取目录: %s", zip_name);
            return -1;
        }
        fs_dirent_t child;
        while (fs_readdir_utf8(dir, &child) > 0) {
            if (strcmp(child.name, ".cffs_trash") == 0) continue; /* recycle bin */
            char child_real[CFFS_MAX_PATH];
            char child_zip[CFFS_MAX_PATH];
            int rn = snprintf(child_real, sizeof(child_real), "%s%s%s", real_path,
                              real_path[strlen(real_path) - 1] == PATH_SEP_CHAR ? "" : PATH_SEP_STR,
                              child.name);
            int zn = snprintf(child_zip, sizeof(child_zip), "%s%s%s", zip_name,
                              zip_name[strlen(zip_name) - 1] == '/' ? "" : "/", child.name);
            if (rn < 0 || (size_t)rn >= sizeof(child_real) || zn < 0 || (size_t)zn >= sizeof(child_zip)) {
                fs_closedir_utf8(dir);
                snprintf(ctx->error, sizeof(ctx->error), "目录层级或文件名过长");
                return -1;
            }
            char canonical_child[CFFS_MAX_PATH];
            if (fs_canonicalize_utf8(child_real, canonical_child, sizeof(canonical_child)) != 0 ||
                !path_is_within_root(root, canonical_child)) {
                continue; /* Do not follow links or junctions outside the shared root. */
            }
            if (child.is_dir) {
                size_t len = strlen(child_zip);
                if (len + 1 >= sizeof(child_zip)) { fs_closedir_utf8(dir); return -1; }
                child_zip[len] = '/'; child_zip[len + 1] = '\0';
            }
            if (archive_item(ctx, root, canonical_child, child_zip, child.is_dir, child.mtime) != 0) {
                fs_closedir_utf8(dir);
                return -1;
            }
        }
        fs_closedir_utf8(dir);
    }
    return 0;
}

static int write_central_directory(zip_ctx_t *ctx) {
    uint64_t central_offset = out_pos(ctx->out);
    if (central_offset == UINT64_MAX) return -1;
    for (size_t i = 0; i < ctx->count; i++) {
        zip_entry_t *e = &ctx->entries[i];
        size_t name_len = strlen(e->name);
        uint32_t attrs = e->is_dir ? 0x10U : 0U;
        if (put_u32(ctx->out, 0x02014b50U) || put_u16(ctx->out, 45) || put_u16(ctx->out, 45) ||
            put_u16(ctx->out, 0x0800) || put_u16(ctx->out, 0) || put_u16(ctx->out, e->dos_time) ||
            put_u16(ctx->out, e->dos_date) || put_u32(ctx->out, e->crc) ||
            put_u32(ctx->out, UINT32_MAX) || put_u32(ctx->out, UINT32_MAX) ||
            put_u16(ctx->out, (uint16_t)name_len) || put_u16(ctx->out, 28) || put_u16(ctx->out, 0) ||
            put_u16(ctx->out, 0) || put_u16(ctx->out, 0) || put_u32(ctx->out, attrs) ||
            put_u32(ctx->out, UINT32_MAX) || fwrite(e->name, 1, name_len, ctx->out) != name_len ||
            put_u16(ctx->out, 0x0001) || put_u16(ctx->out, 24) ||
            put_u64(ctx->out, e->size) || put_u64(ctx->out, e->size) || put_u64(ctx->out, e->offset)) return -1;
    }
    uint64_t central_end = out_pos(ctx->out);
    if (central_end == UINT64_MAX) return -1;
    uint64_t central_size = central_end - central_offset;
    uint64_t zip64_end_offset = central_end;
    if (put_u32(ctx->out, 0x06064b50U) || put_u64(ctx->out, 44) || put_u16(ctx->out, 45) ||
        put_u16(ctx->out, 45) || put_u32(ctx->out, 0) || put_u32(ctx->out, 0) ||
        put_u64(ctx->out, ctx->count) || put_u64(ctx->out, ctx->count) ||
        put_u64(ctx->out, central_size) || put_u64(ctx->out, central_offset) ||
        put_u32(ctx->out, 0x07064b50U) || put_u32(ctx->out, 0) ||
        put_u64(ctx->out, zip64_end_offset) || put_u32(ctx->out, 1) ||
        put_u32(ctx->out, 0x06054b50U) || put_u16(ctx->out, 0) || put_u16(ctx->out, 0) ||
        put_u16(ctx->out, UINT16_MAX) || put_u16(ctx->out, UINT16_MAX) ||
        put_u32(ctx->out, UINT32_MAX) || put_u32(ctx->out, UINT32_MAX) || put_u16(ctx->out, 0)) return -1;
    return 0;
}

FILE *zip_archive_directory(const char *real_path, const char *root_name,
                            uint64_t *archive_size, char *err, size_t err_size) {
    if (!real_path || !root_name || !archive_size) return NULL;
    zip_ctx_t ctx;
    memset(&ctx, 0, sizeof(ctx));
    init_crc_table(&ctx);
    ctx.out = tmpfile();
    if (!ctx.out) {
        if (err) snprintf(err, err_size, "无法创建临时 ZIP 文件");
        return NULL;
    }
    fs_info_t root_info;
    char zip_root[CFFS_MAX_PATH];
    int n = snprintf(zip_root, sizeof(zip_root), "%s/", root_name);
    int rc = (n > 1 && (size_t)n < sizeof(zip_root) &&
              fs_canonicalize_utf8(real_path, ctx.root, sizeof(ctx.root)) == 0 &&
              fs_stat_utf8(ctx.root, &root_info) == 0 && root_info.is_dir)
                 ? archive_item(&ctx, ctx.root, ctx.root, zip_root, true, root_info.mtime) : -1;
    if (rc == 0) rc = write_central_directory(&ctx);
    uint64_t size = out_pos(ctx.out);
    if (rc != 0 || size == UINT64_MAX || fs_fseek64(ctx.out, 0, SEEK_SET) != 0) {
        if (err) snprintf(err, err_size, "%s", ctx.error[0] ? ctx.error : "创建 ZIP 文件失败");
        fclose(ctx.out);
        ctx.out = NULL;
    } else {
        *archive_size = size;
    }
    for (size_t i = 0; i < ctx.count; i++) free(ctx.entries[i].name);
    free(ctx.entries);
    return ctx.out;
}

FILE *zip_archive_selection(const char **real_paths, const char **zip_names,
                            const bool *is_dir, const int64_t *mtimes, size_t n,
                            uint64_t *archive_size, char *err, size_t err_size) {
    if (!real_paths || !zip_names || !is_dir || !mtimes || n == 0 || !archive_size) {
        if (err) snprintf(err, err_size, "所选条目为空");
        return NULL;
    }
    zip_ctx_t ctx;
    memset(&ctx, 0, sizeof(ctx));
    init_crc_table(&ctx);
    ctx.out = tmpfile();
    if (!ctx.out) {
        if (err) snprintf(err, err_size, "无法创建临时 ZIP 文件");
        return NULL;
    }
    int rc = 0;
    for (size_t i = 0; i < n && rc == 0; i++) {
        char canon_root[CFFS_MAX_PATH];
        if (!real_paths[i] || !zip_names[i] || zip_names[i][0] == '\0' ||
            fs_canonicalize_utf8(real_paths[i], canon_root, sizeof(canon_root)) != 0) {
            snprintf(ctx.error, sizeof(ctx.error), "所选路径无效，已跳过剩余条目");
            rc = -1;
            break;
        }
        rc = archive_item(&ctx, canon_root, canon_root, zip_names[i], is_dir[i], mtimes[i]);
    }
    if (rc == 0) rc = write_central_directory(&ctx);
    uint64_t size = out_pos(ctx.out);
    if (rc != 0 || size == UINT64_MAX || fs_fseek64(ctx.out, 0, SEEK_SET) != 0) {
        if (err) snprintf(err, err_size, "%s", ctx.error[0] ? ctx.error : "创建 ZIP 文件失败");
        fclose(ctx.out);
        ctx.out = NULL;
    } else {
        *archive_size = size;
    }
    for (size_t i = 0; i < ctx.count; i++) free(ctx.entries[i].name);
    free(ctx.entries);
    return ctx.out;
}
