/*
 * sensor_gateway.c
 * Parte do Afondo.
 * Le SENSOR_PIPE (produtor) e atualiza a SHM3 (consumidor).
 * O buffer circular usa dois semaforos sem nome:
 *   sem_slots  posicoes livres
 *   sem_items  leituras prontas
 * Ordem obrigatoria: sem_wait ANTES do mutex. A ordem inversa provoca deadlock.
 */

#include "home_iot.h"

#include <errno.h>
#include <fcntl.h>
#include <limits.h>
#include <pthread.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>

typedef struct {
    char sensor_id[32];
    char key[32];
    int value;
    int end_mark;
} reading_t;

static reading_t *g_buf;
static int g_cap;
static int g_in;
static int g_out;
static pthread_mutex_t g_buf_mu = PTHREAD_MUTEX_INITIALIZER;
static sem_t g_slots;
static sem_t g_items;
static int g_fd = -1;
static int g_sems_ready = 0;
static volatile sig_atomic_t g_reader_stop = 0;

static void on_sigterm(int sig)
{
    (void)sig;
    g_stop = 1;
}

static int token_ok(const char *s, size_t max_len)
{
    size_t n;
    size_t i;

    if (!s || s[0] == '\0') {
        return 0;
    }
    n = strlen(s);
    if (n > max_len) {
        return 0;
    }
    for (i = 0; i < n; i++) {
        char c = s[i];
        int ok = (c >= 'A' && c <= 'Z') ||
                 (c >= 'a' && c <= 'z') ||
                 (c >= '0' && c <= '9') ||
                 c == '_';
        if (!ok) {
            return 0;
        }
    }
    return 1;
}

static int parse_reading(const char *line, reading_t *r)
{
    char tmp[160];
    char *p1;
    char *p2;
    char *end = NULL;
    long v;

    memset(r, 0, sizeof(*r));
    copy_str(tmp, sizeof tmp, line);
    p1 = strchr(tmp, '#');
    if (!p1) {
        return 0;
    }
    *p1 = '\0';
    p2 = strchr(p1 + 1, '#');
    if (!p2) {
        return 0;
    }
    *p2 = '\0';
    if (!token_ok(tmp, 31) || !token_ok(p1 + 1, 31)) {
        return 0;
    }
    errno = 0;
    v = strtol(p2 + 1, &end, 10);
    if (errno || end == p2 + 1 || *end != '\0' || v > INT_MAX || v < INT_MIN) {
        return 0;
    }
    copy_str(r->sensor_id, sizeof r->sensor_id, tmp);
    copy_str(r->key, sizeof r->key, p1 + 1);
    r->value = (int)v;
    return 1;
}

static int push_reading(const reading_t *r)
{
    if (sem_wait_retry(&g_slots) != 0) {
        return -1;
    }
    pthread_mutex_lock(&g_buf_mu);
    g_buf[g_in] = *r;
    g_in = (g_in + 1) % g_cap;
    pthread_mutex_unlock(&g_buf_mu);
    if (sem_post(&g_items) != 0) {
        return -1;
    }
    return 0;
}

static void push_end_mark(void)
{
    reading_t r;

    memset(&r, 0, sizeof r);
    r.end_mark = 1;
    push_reading(&r);
}

static void on_line(const char *line, void *user)
{
    reading_t r;
    (void)user;

    if (g_reader_stop || line[0] == '\0') {
        return;
    }
    if (strcmp(line, "SHUTDOWN") == 0) {
        push_end_mark();
        g_reader_stop = 1;
        return;
    }
    if (!parse_reading(line, &r)) {
        log_event(LOG_WARNING, "GATEWAY", "INVALID", line);
        return;
    }
    push_reading(&r);
}

static void *reader_thread(void *arg)
{
    char acc[4096];
    size_t acc_len = 0;
    char tmp[1024];

    (void)arg;
    while (!g_reader_stop) {
        ssize_t n = read(g_fd, tmp, sizeof tmp);
        if (n < 0) {
            if (errno == EINTR) {
                continue;
            }
            break;
        }
        if (n == 0) {
            continue;
        }
        pipe_consume(acc, &acc_len, sizeof acc, tmp, (size_t)n, on_line, NULL);
    }
    if (!g_reader_stop) {
        /* Saiu por erro: nao deixar o consumidor bloqueado. */
        push_end_mark();
    }
    return NULL;
}

static void remember_history_locked(const reading_t *r, int ut)
{
    history_item_t *h;

    if (g_shm3->history_count == HISTORY_RING_SIZE) {
        g_shm3->history_read = (g_shm3->history_read + 1) % HISTORY_RING_SIZE;
        g_shm3->history_count--;
    }
    h = &g_shm3->history[g_shm3->history_write];
    memset(h, 0, sizeof(*h));
    h->timestamp_ut = ut;
    h->value = r->value;
    copy_str(h->sensor_id, sizeof h->sensor_id, r->sensor_id);
    copy_str(h->key, sizeof h->key, r->key);
    g_shm3->history_write = (g_shm3->history_write + 1) % HISTORY_RING_SIZE;
    g_shm3->history_count++;
}

static void update_one(const reading_t *r)
{
    int ut = current_ut();
    int i;
    int key_i = -1;
    int sen_i = -1;
    key_telemetry_t *k;

    /* Ordem SHM1 depois SHM3. Largar antes de escrever no log. */
    pthread_mutex_lock(&g_shm1->mutex);
    pthread_mutex_lock(&g_shm3->mutex);

    for (i = 0; i < g_shm3->total_keys; i++) {
        if (strcmp(g_shm3->keys[i].key, r->key) == 0) {
            key_i = i;
            break;
        }
    }
    if (key_i < 0) {
        if (g_shm3->total_keys >= g_cfg.max_keys) {
            pthread_mutex_unlock(&g_shm3->mutex);
            pthread_mutex_unlock(&g_shm1->mutex);
            log_event(LOG_WARNING, "GATEWAY", "FULL", "tabela de chaves cheia");
            return;
        }
        key_i = g_shm3->total_keys++;
        memset(&g_shm3->keys[key_i], 0, sizeof g_shm3->keys[key_i]);
        copy_str(g_shm3->keys[key_i].key, sizeof g_shm3->keys[key_i].key, r->key);
    }

    k = &g_shm3->keys[key_i];
    k->sample_count++;
    k->last_value = r->value;
    if (k->sample_count == 1) {
        k->min_value = r->value;
        k->max_value = r->value;
        k->avg_value = r->value;
    } else {
        if (r->value < k->min_value) k->min_value = r->value;
        if (r->value > k->max_value) k->max_value = r->value;
        k->avg_value = (k->avg_value * (k->sample_count - 1) + r->value) / k->sample_count;
    }

    for (i = 0; i < g_shm3->total_sensors; i++) {
        if (strcmp(g_shm3->sensors[i].sensor_id, r->sensor_id) == 0) {
            sen_i = i;
            break;
        }
    }
    if (sen_i < 0) {
        if (g_shm3->total_sensors >= g_cfg.max_sensors) {
            pthread_cond_broadcast(&g_shm3->cond_update);
            g_shm3->update_seq++;
            g_shm1->total_readings++;
            pthread_mutex_unlock(&g_shm3->mutex);
            pthread_mutex_unlock(&g_shm1->mutex);
            log_event(LOG_WARNING, "GATEWAY", "FULL", "tabela de sensores cheia");
            return;
        }
        sen_i = g_shm3->total_sensors++;
        memset(&g_shm3->sensors[sen_i], 0, sizeof g_shm3->sensors[sen_i]);
        copy_str(g_shm3->sensors[sen_i].sensor_id,
                 sizeof g_shm3->sensors[sen_i].sensor_id, r->sensor_id);
    }
    g_shm3->sensors[sen_i].online = 1;
    g_shm3->sensors[sen_i].last_seen_ut = ut;
    g_shm3->sensors[sen_i].total_readings++;

    remember_history_locked(r, ut);
    g_shm1->total_readings++;
    g_shm1->simulation_time_units = ut;
    g_shm3->update_seq++;
    pthread_cond_broadcast(&g_shm3->cond_update);

    pthread_mutex_unlock(&g_shm3->mutex);
    pthread_mutex_unlock(&g_shm1->mutex);
}

static void *updater_thread(void *arg)
{
    (void)arg;
    while (1) {
        reading_t r;

        if (sem_wait_retry(&g_items) != 0) {
            break;
        }
        pthread_mutex_lock(&g_buf_mu);
        r = g_buf[g_out];
        g_out = (g_out + 1) % g_cap;
        pthread_mutex_unlock(&g_buf_mu);
        if (sem_post(&g_slots) != 0) {
            break;
        }
        if (r.end_mark) {
            break;
        }
        update_one(&r);
    }
    return NULL;
}

static void gateway_cleanup(void)
{
    if (g_sems_ready) {
        sem_destroy(&g_slots);
        sem_destroy(&g_items);
        g_sems_ready = 0;
    }
    free(g_buf);
    g_buf = NULL;
    if (g_fd >= 0) {
        close(g_fd);
        g_fd = -1;
    }
}

void run_sensor_gateway(void)
{
    pthread_t tid_reader;
    pthread_t tid_updater;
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

    g_cap = g_cfg.reading_buffer_size;
    g_buf = calloc((size_t)g_cap, sizeof(reading_t));
    if (!g_buf) {
        log_event(LOG_ERROR, "GATEWAY", "NOMEM", "buffer de leituras");
        notify_ready();
        return;
    }
    if (sem_init(&g_slots, 0, (unsigned)g_cap) != 0 ||
        sem_init(&g_items, 0, 0) != 0) {
        log_event(LOG_ERROR, "GATEWAY", "SEM", "sem_init falhou");
        gateway_cleanup();
        notify_ready();
        return;
    }
    g_sems_ready = 1;

    /* O_RDWR: o read fica bloqueado a espera de dados e nao recebe EOF
       quando um sensor fecha o pipe. */
    g_fd = open(SENSOR_PIPE_PATH, O_RDWR);
    if (g_fd < 0) {
        perror(SENSOR_PIPE_PATH);
        gateway_cleanup();
        notify_ready();
        return;
    }

    /* Bloqueia SIGTERM nas threads que vao ser criadas.
       Esta thread tambem fica com o sinal bloqueado, mas o sigsuspend
       abre a mascara so enquanto espera. */
    block_worker_signals(0);

    if (pthread_create(&tid_reader, NULL, reader_thread, NULL) != 0 ||
        pthread_create(&tid_updater, NULL, updater_thread, NULL) != 0) {
        log_event(LOG_ERROR, "GATEWAY", "THREAD", "pthread_create falhou");
        g_reader_stop = 1;
        push_end_mark();
        notify_ready();
        return;
    }

    notify_ready();

    sigemptyset(&empty);
    while (!g_stop) {
        sigsuspend(&empty);
    }

    pthread_join(tid_reader, NULL);
    pthread_join(tid_updater, NULL);
    gateway_cleanup();
    log_event(LOG_INFO, "GATEWAY", "STOP", "sensor gateway terminou");
}
