#pragma once
#include <stdbool.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

enum { MAX_JSON = 1024 * 1024 };
typedef struct { char *s; size_t len, cap; bool bad; } Json;

static inline void append(Json *j, const char *s, size_t n) {
    if (j->bad) return;
    if (n > MAX_JSON - j->len) { j->bad = true; return; }
    size_t need = j->len + n + 1;
    if (need > j->cap) {
        size_t cap = need * 2;
        if (cap > MAX_JSON + 1) cap = MAX_JSON + 1;
        char *p = realloc(j->s, cap);
        if (!p) { j->bad = true; return; }
        j->s = p;
        j->cap = cap;
    }
    memcpy(j->s + j->len, s, n);
    j->len += n;
    j->s[j->len] = 0;
}
static inline void text(Json *j, const char *s) { append(j, s, strlen(s)); }
static inline void string(Json *j, const char *s) {
    text(j, "\"");
    const unsigned char *p = (const unsigned char *)(s ? s : ""), *start = p;
    for (; *p && !j->bad; p++) {
        if (*p >= 0x20 && *p != '"' && *p != '\\') continue;
        append(j, (const char *)start, (size_t)(p - start));
        if (*p == '"' || *p == '\\') { char esc[] = {'\\', (char)*p}; append(j, esc, 2); }
        else { char esc[7]; snprintf(esc, sizeof esc, "\\u%04x", *p); text(j, esc); }
        start = p + 1;
    }
    append(j, (const char *)start, (size_t)(p - start));
    text(j, "\"");
}
