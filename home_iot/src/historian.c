/*
 * historian.c
 * Parte do Martim.
 * De tempos a tempos grava history/{CHAVE}.csv e um snapshot.
 * SIGUSR2 (reencaminhado pelo gestor) pede um snapshot ja.
 * No SIGTERM grava results/final_report.txt.
 * As esperas sao pthread_cond_timedwait, nao ciclos com sleep.
 */

#include "home_iot.h"

#include <ctype.h>
#include <pthread.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>

static pthread_mutex_t g_hist_mu = PTHREAD_MUTEX_INITIALIZER;
static pthread_cond_t g_hist_cv = PTHREAD_COND_INITIALIZER;
static int g_hist_stop = 0;
static int g_do_snap = 0;

static void on_sigterm(int sig)
{
    (void)sig;
    g_stop = 1;
}

static void on_sigusr2(int sig)
{
    (void)sig;
    g_snapshot_requested = 1;
}

static int safe_key(const char *key)
{
    size_t i;

    if (!key || key[0] == '\0') {
        return 0;
    }
    for (i = 0; key[i]; i++) {
        unsigned char c = (unsigned char)key[i];
        if (!(isalnum(c) || c == '_')) {
            return 0;
        }
    }
    return 1;
}

static void flush_history(void)
{
    history_item_t *items;
    int n = 0;
    int i;

    items = calloc(HISTORY_RING_SIZE, sizeof(*items));
    if (!items) {
        return;
    }

    pthread_mutex_lock(&g_shm3->mutex);
    while (g_shm3->history_count > 0 && n < HISTORY_RING_SIZE) {
        items[n++] = g_shm3->history[g_shm3->history_read];
        g_shm3->history_read = (g_shm3->history_read + 1) % HISTORY_RING_SIZE;
        g_shm3->history_count--;
    }
    pthread_mutex_unlock(&g_shm3->mutex);

    for (i = 0; i < n; i++) {
        char path[160];
        FILE *fp;
        long pos;

        if (!safe_key(items[i].key)) {
            continue;
        }
        snprintf(path, sizeof path, "history/%s.csv", items[i].key);
        fp = fopen(path, "a+");
        if (!fp) {
            continue;
        }
        if (fseek(fp, 0, SEEK_END) != 0) {
            fclose(fp);
            continue;
        }
        pos = ftell(fp);
        if (pos == 0) {
            fprintf(fp, "timestamp_ut,sensor_id,valor\n");
        }
        fprintf(fp, "%d,%s,%d\n",
                items[i].timestamp_ut, items[i].sensor_id, items[i].value);
        fclose(fp);
    }
    free(items);
}

/* Chamadas com g_hist_mu adquirido. Voltam a dormir se acordarem cedo. */
static void wait_for_ut(int target_ut, int watch_snap)
{
    while (!g_hist_stop && !(watch_snap && g_do_snap) && current_ut() < target_ut) {
        struct timespec abs;
        long ms = ms_until_ut(target_ut);

        if (ms < g_cfg.time_unit_ms) {
            ms = g_cfg.time_unit_ms;
        }
        abs_realtime_after_ms(&abs, ms);
        pthread_cond_timedwait(&g_hist_cv, &g_hist_mu, &abs);
    }
}

static void *flusher_thread(void *arg)
{
    int last = current_ut();

    (void)arg;
    pthread_mutex_lock(&g_hist_mu);
    while (!g_hist_stop) {
        wait_for_ut(last + g_cfg.history_flush_interval, 0);
        if (g_hist_stop) {
            break;
        }
        pthread_mutex_unlock(&g_hist_mu);
        flush_history();
        last = current_ut();
        pthread_mutex_lock(&g_hist_mu);
    }
    pthread_mutex_unlock(&g_hist_mu);
    flush_history();
    return NULL;
}

static void *snapshot_thread(void *arg)
{
    int last = current_ut();

    (void)arg;
    pthread_mutex_lock(&g_hist_mu);
    for (;;) {
        wait_for_ut(last + g_cfg.snapshot_interval, 1);
        if (g_hist_stop && !g_do_snap) {
            break;
        }
        g_do_snap = 0;
        pthread_mutex_unlock(&g_hist_mu);
        report_write_snapshot();
        last = current_ut();
        pthread_mutex_lock(&g_hist_mu);
        if (g_hist_stop) {
            break;
        }
    }
    pthread_mutex_unlock(&g_hist_mu);
    return NULL;
}

void run_historian(void)
{
    pthread_t tid_flush;
    pthread_t tid_snap;
    struct sigaction sa;
    sigset_t empty;

    signal(SIGINT, SIG_IGN);
    memset(&sa, 0, sizeof sa);
    sa.sa_handler = SIG_IGN;
    sigaction(SIGPIPE, &sa, NULL);

    memset(&sa, 0, sizeof sa);
    sa.sa_handler = on_sigterm;
    sigemptyset(&sa.sa_mask);
    sa.sa_flags = 0;
    sigaction(SIGTERM, &sa, NULL);

    memset(&sa, 0, sizeof sa);
    sa.sa_handler = on_sigusr2;
    sigemptyset(&sa.sa_mask);
    sa.sa_flags = 0;
    sigaction(SIGUSR2, &sa, NULL);

    block_worker_signals(1);
    if (pthread_create(&tid_flush, NULL, flusher_thread, NULL) != 0 ||
        pthread_create(&tid_snap, NULL, snapshot_thread, NULL) != 0) {
        log_event(LOG_ERROR, "HISTORIAN", "THREAD", "pthread_create falhou");
        notify_ready();
        return;
    }
    notify_ready();

    sigemptyset(&empty);
    while (!g_stop) {
        sigsuspend(&empty);
        pthread_mutex_lock(&g_hist_mu);
        if (g_snapshot_requested) {
            g_snapshot_requested = 0;
            g_do_snap = 1;
        }
        if (g_stop) {
            g_hist_stop = 1;
        }
        pthread_cond_broadcast(&g_hist_cv);
        pthread_mutex_unlock(&g_hist_mu);
    }

    pthread_join(tid_flush, NULL);
    pthread_join(tid_snap, NULL);
    report_write_final();
    log_event(LOG_INFO, "HISTORIAN", "STOP", "historiador terminou");
}
