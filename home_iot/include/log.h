#ifndef LOG_H
#define LOG_H

#include <stddef.h>
#include <stdarg.h>

typedef enum {
    LOG_INFO = 0,
    LOG_WARNING = 1,
    LOG_CRITICAL = 2,
    LOG_ERROR = 3
} log_level_t;

void log_event(log_level_t level, const char *component,
               const char *event, const char *details);

void buf_appendf(char *out, size_t out_sz, const char *fmt, ...);

/* Copia no maximo n-1 caracteres e poe o terminador. */
void copy_str(char *dst, size_t n, const char *src);

#endif
