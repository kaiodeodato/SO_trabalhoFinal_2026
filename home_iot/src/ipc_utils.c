/*
 * ipc_utils.c
 * Parte do Kaio.
 * Cria e destroi filas, memoria partilhada, FIFOs e semaforos.
 * Os mutex da memoria partilhada nascem com PTHREAD_PROCESS_SHARED,
 * senao nao servem entre processos diferentes (enunciado 5.2).
 */

#include "home_iot.h"

#include <errno.h>
#include <fcntl.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/ipc.h>
#include <sys/msg.h>
#include <sys/shm.h>
#include <sys/stat.h>
#include <unistd.h>

app_config_t g_cfg;

int g_qid_cmd = -1;
int g_qid_alert = -1;
int g_qid_resp = -1;
int g_shmid1 = -1;
int g_shmid2 = -1;
int g_shmid3 = -1;
int g_shmid4 = -1;

global_stats_shm_t *g_shm1 = NULL;
actuator_shm_t *g_shm2 = NULL;
telemetry_shm_t *g_shm3 = NULL;
alerts_shm_t *g_shm4 = NULL;

sem_t *g_sem_energy = NULL;
sem_t *g_sem_log = NULL;
char g_sem_energy_name[64];
char g_sem_log_name[64];

volatile sig_atomic_t g_shutdown_requested = 0;
volatile sig_atomic_t g_stats_requested = 0;
volatile sig_atomic_t g_snapshot_requested = 0;
volatile sig_atomic_t g_child_died = 0;
volatile sig_atomic_t g_stop = 0;

pid_t g_pid_gateway = -1;
pid_t g_pid_actuators = -1;
pid_t g_pid_alerts = -1;
pid_t g_pid_historian = -1;
int g_ready_write_fd = -1;

static int create_queue(key_t key, int *qid)
{
    int old = msgget(key, 0666);

    if (old >= 0) {
        msgctl(old, IPC_RMID, NULL);
    }
    *qid = msgget(key, IPC_CREAT | 0666);
    if (*qid < 0) {
        perror("msgget");
        return -1;
    }
    return 0;
}

static int create_shm(key_t key, size_t size, int *id, void **ptr)
{
    int old = shmget(key, 0, 0666);
    void *p;

    if (old >= 0) {
        shmctl(old, IPC_RMID, NULL);
    }
    *id = shmget(key, size, IPC_CREAT | 0666);
    if (*id < 0) {
        perror("shmget");
        return -1;
    }
    p = shmat(*id, NULL, 0);
    if (p == (void *)-1) {
        perror("shmat");
        *ptr = NULL;
        return -1;
    }
    *ptr = p;
    memset(p, 0, size);
    return 0;
}

static int init_shared_sync(void)
{
    pthread_mutexattr_t mattr;
    pthread_condattr_t cattr;
    int i;

    if (pthread_mutexattr_init(&mattr) != 0) {
        return -1;
    }
    if (pthread_mutexattr_setpshared(&mattr, PTHREAD_PROCESS_SHARED) != 0) {
        pthread_mutexattr_destroy(&mattr);
        return -1;
    }

    if (pthread_mutex_init(&g_shm1->mutex, &mattr) != 0 ||
        pthread_mutex_init(&g_shm2->global_mutex, &mattr) != 0 ||
        pthread_mutex_init(&g_shm3->mutex, &mattr) != 0 ||
        pthread_mutex_init(&g_shm4->mutex, &mattr) != 0) {
        pthread_mutexattr_destroy(&mattr);
        return -1;
    }

    /* Obrigatorio: um mutex por atuador, alem do global. */
    for (i = 0; i < MAX_ACTUATORS; i++) {
        if (pthread_mutex_init(&g_shm2->actuators[i].mutex, &mattr) != 0) {
            pthread_mutexattr_destroy(&mattr);
            return -1;
        }
    }
    pthread_mutexattr_destroy(&mattr);

    if (pthread_condattr_init(&cattr) != 0) {
        return -1;
    }
    if (pthread_condattr_setpshared(&cattr, PTHREAD_PROCESS_SHARED) != 0) {
        pthread_condattr_destroy(&cattr);
        return -1;
    }
    if (pthread_cond_init(&g_shm3->cond_update, &cattr) != 0) {
        pthread_condattr_destroy(&cattr);
        return -1;
    }
    pthread_condattr_destroy(&cattr);
    return 0;
}

static int make_fifo(const char *path)
{
    if (unlink(path) == -1 && errno != ENOENT) {
        perror(path);
        return -1;
    }
    if (mkfifo(path, 0666) == -1) {
        perror(path);
        return -1;
    }
    return 0;
}

int ipc_setup(void)
{
    key_t kcmd, kalr, kresp, k1, k2, k3, k4;
    int i;

    kcmd = ftok(FTOK_PATH, 'C');
    kalr = ftok(FTOK_PATH, 'A');
    kresp = ftok(FTOK_PATH, 'R');
    k1 = ftok(FTOK_PATH, '1');
    k2 = ftok(FTOK_PATH, '2');
    k3 = ftok(FTOK_PATH, '3');
    k4 = ftok(FTOK_PATH, '4');
    if (kcmd == -1 || kalr == -1 || kresp == -1 ||
        k1 == -1 || k2 == -1 || k3 == -1 || k4 == -1) {
        perror("ftok");
        return -1;
    }

    if (create_queue(kcmd, &g_qid_cmd) ||
        create_queue(kalr, &g_qid_alert) ||
        create_queue(kresp, &g_qid_resp)) {
        return -1;
    }

    if (create_shm(k1, sizeof(global_stats_shm_t), &g_shmid1, (void **)&g_shm1) ||
        create_shm(k2, sizeof(actuator_shm_t), &g_shmid2, (void **)&g_shm2) ||
        create_shm(k3, sizeof(telemetry_shm_t), &g_shmid3, (void **)&g_shm3) ||
        create_shm(k4, sizeof(alerts_shm_t), &g_shmid4, (void **)&g_shm4)) {
        return -1;
    }

    if (init_shared_sync() != 0) {
        fprintf(stderr, "falha a inicializar mutex partilhados\n");
        return -1;
    }

    if (clock_gettime(CLOCK_MONOTONIC, &g_shm1->start_time) != 0) {
        perror("clock_gettime");
        return -1;
    }
    g_shm4->next_alert_seq = 1;

    g_shm2->total_actuators = g_cfg.actuator_count;
    for (i = 0; i < g_cfg.actuator_count; i++) {
        snprintf(g_shm2->actuators[i].id, sizeof g_shm2->actuators[i].id,
                 "%s", g_cfg.actuator_name[i]);
        g_shm2->actuators[i].is_high_power = g_cfg.actuator_high[i];
        g_shm2->actuators[i].status = ACT_OFF;
    }

    if (make_fifo(SENSOR_PIPE_PATH) || make_fifo(COMMAND_PIPE_PATH)) {
        return -1;
    }

    snprintf(g_sem_energy_name, sizeof g_sem_energy_name,
             "/sem_home_energy_%d", (int)getuid());
    snprintf(g_sem_log_name, sizeof g_sem_log_name,
             "/sem_home_log_%d", (int)getuid());
    sem_unlink(g_sem_energy_name);
    sem_unlink(g_sem_log_name);

    g_sem_energy = sem_open(g_sem_energy_name, O_CREAT, 0644, g_cfg.max_energy_budget);
    g_sem_log = sem_open(g_sem_log_name, O_CREAT, 0644, 1);
    if (g_sem_energy == SEM_FAILED || g_sem_log == SEM_FAILED) {
        perror("sem_open");
        g_sem_energy = (g_sem_energy == SEM_FAILED) ? NULL : g_sem_energy;
        g_sem_log = (g_sem_log == SEM_FAILED) ? NULL : g_sem_log;
        return -1;
    }
    return 0;
}

static void destroy_mutexes(void)
{
    int i;

    if (g_shm1) {
        pthread_mutex_destroy(&g_shm1->mutex);
    }
    if (g_shm2) {
        pthread_mutex_destroy(&g_shm2->global_mutex);
        for (i = 0; i < MAX_ACTUATORS; i++) {
            pthread_mutex_destroy(&g_shm2->actuators[i].mutex);
        }
    }
    if (g_shm3) {
        pthread_mutex_destroy(&g_shm3->mutex);
        pthread_cond_destroy(&g_shm3->cond_update);
    }
    if (g_shm4) {
        pthread_mutex_destroy(&g_shm4->mutex);
    }
}

void ipc_cleanup(void)
{
    destroy_mutexes();

    if (g_shm1) { shmdt(g_shm1); g_shm1 = NULL; }
    if (g_shm2) { shmdt(g_shm2); g_shm2 = NULL; }
    if (g_shm3) { shmdt(g_shm3); g_shm3 = NULL; }
    if (g_shm4) { shmdt(g_shm4); g_shm4 = NULL; }

    if (g_shmid1 >= 0) { shmctl(g_shmid1, IPC_RMID, NULL); g_shmid1 = -1; }
    if (g_shmid2 >= 0) { shmctl(g_shmid2, IPC_RMID, NULL); g_shmid2 = -1; }
    if (g_shmid3 >= 0) { shmctl(g_shmid3, IPC_RMID, NULL); g_shmid3 = -1; }
    if (g_shmid4 >= 0) { shmctl(g_shmid4, IPC_RMID, NULL); g_shmid4 = -1; }

    if (g_qid_cmd >= 0) { msgctl(g_qid_cmd, IPC_RMID, NULL); g_qid_cmd = -1; }
    if (g_qid_alert >= 0) { msgctl(g_qid_alert, IPC_RMID, NULL); g_qid_alert = -1; }
    if (g_qid_resp >= 0) { msgctl(g_qid_resp, IPC_RMID, NULL); g_qid_resp = -1; }

    if (g_sem_energy) {
        sem_close(g_sem_energy);
        g_sem_energy = NULL;
    }
    if (g_sem_log) {
        sem_close(g_sem_log);
        g_sem_log = NULL;
    }
    if (g_sem_energy_name[0]) {
        sem_unlink(g_sem_energy_name);
    }
    if (g_sem_log_name[0]) {
        sem_unlink(g_sem_log_name);
    }
    unlink(SENSOR_PIPE_PATH);
    unlink(COMMAND_PIPE_PATH);
}

int ipc_attach_queues(void)
{
    key_t kcmd = ftok(FTOK_PATH, 'C');
    key_t kalr = ftok(FTOK_PATH, 'A');
    key_t kresp = ftok(FTOK_PATH, 'R');

    if (kcmd == -1 || kalr == -1 || kresp == -1) {
        return -1;
    }
    g_qid_cmd = msgget(kcmd, 0666);
    g_qid_alert = msgget(kalr, 0666);
    g_qid_resp = msgget(kresp, 0666);
    if (g_qid_cmd < 0 || g_qid_alert < 0 || g_qid_resp < 0) {
        return -1;
    }
    return 0;
}

static void send_one(int console_id, const char *origin,
                     const char *chunk, int more)
{
    iot_msg_t msg;

    memset(&msg, 0, sizeof msg);
    msg.mtype = console_id;
    msg.console_id = console_id;
    msg.more = more;
    copy_str(msg.origin, sizeof msg.origin, origin ? origin : "");
    copy_str(msg.payload, sizeof msg.payload, chunk);
    if (msgsnd(g_qid_resp, &msg, MSG_PAYLOAD_SIZE, IPC_NOWAIT) == -1) {
        log_event(LOG_WARNING, "DISPATCH", "RESP_DROP",
                  "resposta nao enviada (fila cheia ou inexistente)");
    }
}

void ipc_send_response(int console_id, const char *origin, const char *text)
{
    const char *p;
    int any = 0;

    if (!text) {
        text = "";
    }

    if (console_id <= 0) {
        p = text;
        while (*p) {
            char line[300];
            size_t len;
            const char *nl = strchr(p, '\n');

            len = nl ? (size_t)(nl - p) : strlen(p);
            if (len >= sizeof line) {
                len = sizeof line - 1;
            }
            memcpy(line, p, len);
            line[len] = '\0';
            if (line[0] != '\0') {
                log_event(LOG_INFO, "DISPATCH", "RESULT", line);
            }
            if (!nl) {
                break;
            }
            p = nl + 1;
        }
        return;
    }

    p = text;
    while (*p) {
        const char *nl = strchr(p, '\n');
        size_t len = nl ? (size_t)(nl - p) : strlen(p);
        size_t off = 0;
        int has_next = (nl && nl[1] != '\0');

        if (len == 0 && nl) {
            p = nl + 1;
            continue;
        }
        while (off < len) {
            char chunk[256];
            size_t n = len - off;

            if (n > sizeof(chunk) - 1) {
                n = sizeof(chunk) - 1;
            }
            memcpy(chunk, p + off, n);
            chunk[n] = '\0';
            off += n;
            send_one(console_id, origin, chunk, (off < len || has_next) ? 1 : 0);
            any = 1;
        }
        if (!nl) {
            break;
        }
        p = nl + 1;
    }
    if (!any) {
        send_one(console_id, origin, "(sem dados)", 0);
    }
}

void pipe_consume(char *acc, size_t *acc_len, size_t acc_cap,
                  const char *data, size_t n,
                  pipe_line_fn fn, void *user)
{
    size_t len = *acc_len;
    char *start;
    char *nl;

    if (len + n + 1 >= acc_cap) {
        /* Linha enorme ou lixo: deita fora o acumulado e segue. */
        len = 0;
        if (n + 1 >= acc_cap) {
            return;
        }
    }
    memcpy(acc + len, data, n);
    len += n;
    acc[len] = '\0';

    start = acc;
    while ((nl = strchr(start, '\n')) != NULL) {
        *nl = '\0';
        if (nl > start && nl[-1] == '\r') {
            nl[-1] = '\0';
        }
        fn(start, user);
        start = nl + 1;
    }

    len = strlen(start);
    memmove(acc, start, len);
    acc[len] = '\0';
    *acc_len = len;
}

void notify_ready(void)
{
    char b = 1;

    if (g_ready_write_fd >= 0) {
        if (write(g_ready_write_fd, &b, 1) < 0) {
            /* O pai pode ja ter fechado. Nao e fatal. */
        }
        close(g_ready_write_fd);
        g_ready_write_fd = -1;
    }
}
