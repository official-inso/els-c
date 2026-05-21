/* Growable byte buffer + minimal JSON string writer. No external deps. */
#include "els_internal.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

void els_buf_init(els_buf_t *b) {
    b->data = NULL;
    b->len = 0;
    b->cap = 0;
    b->failed = 0;
}

void els_buf_free(els_buf_t *b) {
    free(b->data);
    b->data = NULL;
    b->len = 0;
    b->cap = 0;
    b->failed = 0;
}

static int els_buf_reserve(els_buf_t *b, size_t extra) {
    if (b->failed) return -1;
    size_t need = b->len + extra + 1; /* +1 for NUL */
    if (need <= b->cap) return 0;
    size_t ncap = b->cap ? b->cap : 256;
    while (ncap < need) {
        size_t doubled = ncap * 2;
        if (doubled < ncap) { /* overflow */
            b->failed = 1;
            return -1;
        }
        ncap = doubled;
    }
    char *nd = (char *)realloc(b->data, ncap);
    if (!nd) {
        b->failed = 1;
        return -1;
    }
    b->data = nd;
    b->cap = ncap;
    return 0;
}

int els_buf_append(els_buf_t *b, const char *s, size_t n) {
    if (els_buf_reserve(b, n) != 0) return -1;
    memcpy(b->data + b->len, s, n);
    b->len += n;
    b->data[b->len] = '\0';
    return 0;
}

int els_buf_append_cstr(els_buf_t *b, const char *s) {
    return els_buf_append(b, s, strlen(s));
}

int els_buf_append_char(els_buf_t *b, char c) {
    return els_buf_append(b, &c, 1);
}

int els_buf_append_json_string(els_buf_t *b, const char *s) {
    if (els_buf_append_char(b, '"') != 0) return -1;
    const unsigned char *p = (const unsigned char *)s;
    for (; *p; ++p) {
        unsigned char c = *p;
        switch (c) {
            case '"':  els_buf_append(b, "\\\"", 2); break;
            case '\\': els_buf_append(b, "\\\\", 2); break;
            case '\b': els_buf_append(b, "\\b", 2); break;
            case '\f': els_buf_append(b, "\\f", 2); break;
            case '\n': els_buf_append(b, "\\n", 2); break;
            case '\r': els_buf_append(b, "\\r", 2); break;
            case '\t': els_buf_append(b, "\\t", 2); break;
            default:
                if (c < 0x20) {
                    char esc[7];
                    snprintf(esc, sizeof(esc), "\\u%04x", c);
                    els_buf_append(b, esc, 6);
                } else {
                    els_buf_append_char(b, (char)c);
                }
        }
    }
    if (els_buf_append_char(b, '"') != 0) return -1;
    return b->failed ? -1 : 0;
}

int els_buf_append_kv(els_buf_t *b, int *first, const char *key, const char *value) {
    if (value == NULL) return 0;
    if (!*first) els_buf_append_char(b, ',');
    *first = 0;
    els_buf_append_json_string(b, key);
    els_buf_append_char(b, ':');
    els_buf_append_json_string(b, value);
    return b->failed ? -1 : 0;
}

int els_buf_append_kv_raw(els_buf_t *b, int *first, const char *key, const char *raw) {
    if (raw == NULL) return 0;
    if (!*first) els_buf_append_char(b, ',');
    *first = 0;
    els_buf_append_json_string(b, key);
    els_buf_append_char(b, ':');
    els_buf_append_cstr(b, raw);
    return b->failed ? -1 : 0;
}
