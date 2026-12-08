/*
 * log_manager.c
 * Parte do Kaio.
 * Escrita no log protegida por sem_log (semaforo binario com nome).
 * Formato: [TIMESTAMP] [COMPONENTE] [SEVERIDADE] [EVENTO] detalhes
 */

#include "home_iot.h"

#include <errno.h>
#include <stdio.h>
#include <string.h>
#include <time.h>

static const char *level_name(log_level_t level)
{
    switch (level) {
    case LOG_WARNING:
        return "WARNING";
    case LOG_CRITICAL:
        return "CRITICAL";
    case LOG_ERROR:
        return "ERROR";
    case LOG_INFO:
    default:
        return "INFO";
    }
}

void log_event(log_level_t level, const char *component,
               const char *event, const char *details)
{
    FILE *fp;
    char ts[32];
    time_t now;
    struct tm tm_now;
    int locked = 0;

    if (!details) {
        details = "";
    }
    if (!component) {
        component = "?";
    }
    if (!event) {
        event = "?";
    }

    if (g_sem_log) {
        if (sem_wait_retry(g_sem_log) == 0) {
            locked = 1;
        }
    }

    fp = fopen("logs/home_iot_log.txt", "a");
    if (!fp) {
        if (locked) {
            sem_post(g_sem_log);
        }
        return;
    }

    now = time(NULL);
    localtime_r(&now, &tm_now);
    strftime(ts, sizeof ts, "%Y-%m-%d %H:%M:%S", &tm_now);
    fprintf(fp, "[%s] [%s] [%s] [%s] %s\n",
            ts, component, level_name(level), event, details);
    fclose(fp);

    if (locked) {
        sem_post(g_sem_log);
    }
}

void copy_str(char *dst, size_t n, const char *src)
{
    size_t i;

    if (n == 0) {
        return;
    }
    if (!src) {
        src = "";
    }
    for (i = 0; i + 1 < n && src[i] != '\0'; i++) {
        dst[i] = src[i];
    }
    dst[i] = '\0';
}

void buf_appendf(char *out, size_t out_sz, const char *fmt, ...)
{
    size_t len;
    va_list ap;

    if (!out || out_sz == 0) {
        return;
    }
    len = strlen(out);
    if (len >= out_sz) {
        return;
    }
    va_start(ap, fmt);
    vsnprintf(out + len, out_sz - len, fmt, ap);
    va_end(ap);
}
