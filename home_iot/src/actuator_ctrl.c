/*
 * actuator_ctrl.c
 * Parte do Martim.
 * Le MQ_COMMANDS com msgrcv(..., -2, ...): o mtype 1 (automatico)
 * sai antes do mtype 2 (manual). No Linux, se a thread ja estava
 * bloqueada, o nucleo pode entregar a primeira mensagem que chegou.
 * Se essa nao for prioritaria, esvaziam-se primeiro os mtype 1
 * que entretanto entraram na fila.
 * Atuadores de alta potencia gastam uma unidade de sem_energy.
 * Depois de OFF ha cooldown aleatorio. Durante ON ou COOLDOWN
 * um novo ON e rejeitado com "atuador ocupado".
 */

#include "home_iot.h"

#include <errno.h>
#include <pthread.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>
#include <unistd.h>

#define CANCEL_OFF 1
#define CANCEL_SHUT 2
#define MAX_SCHED 32

typedef struct {
    int idx;
    int duration;
    int high;
    char name[20];
} timer_arg_t;

typedef struct {
    int used;
    char id[20];
    char actuator[20];
    int at_ut;
    int duration;
    int console_id;
    char origin[20];
} schedule_t;

static pthread_mutex_t g_slot_mu[MAX_ACTUATORS];
static pthread_cond_t g_slot_cv[MAX_ACTUATORS];
static pthread_mutex_t g_start_mu[MAX_ACTUATORS];
static int g_timer_cancel[MAX_ACTUATORS];
static int g_timer_joinable[MAX_ACTUATORS];
static pthread_t g_timer_tid[MAX_ACTUATORS];

static pthread_mutex_t g_sched_mu = PTHREAD_MUTEX_INITIALIZER;
static pthread_cond_t g_sched_cv = PTHREAD_COND_INITIALIZER;
static int g_sched_stop = 0;
static schedule_t g_sched[MAX_SCHED];

static void on_sigterm(int sig)
{
    (void)sig;
    g_stop = 1;
}

static int find_actuator(const char *name)
{
    int i;

    for (i = 0; i < g_shm2->total_actuators; i++) {
        if (strcmp(g_shm2->actuators[i].id, name) == 0) {
            return i;
        }
    }
    return -1;
}

static int read_status(int idx)
{
    int st;

    pthread_mutex_lock(&g_shm2->global_mutex);
    pthread_mutex_lock(&g_shm2->actuators[idx].mutex);
    st = g_shm2->actuators[idx].status;
    pthread_mutex_unlock(&g_shm2->actuators[idx].mutex);
    pthread_mutex_unlock(&g_shm2->global_mutex);
    return st;
}

static void apply_off_counts(int idx, int release_high)
{
    pthread_mutex_lock(&g_shm1->mutex);
    pthread_mutex_lock(&g_shm2->global_mutex);
    pthread_mutex_lock(&g_shm2->actuators[idx].mutex);
    g_shm2->actuators[idx].status = ACT_OFF;
    g_shm2->actuators[idx].on_until_ut = 0;
    g_shm2->actuators[idx].cooldown_until_ut = 0;
    if (release_high && g_shm2->active_high_power_count > 0) {
        g_shm2->active_high_power_count--;
    }
    pthread_mutex_unlock(&g_shm2->actuators[idx].mutex);
    pthread_mutex_unlock(&g_shm2->global_mutex);
    pthread_mutex_unlock(&g_shm1->mutex);
}

static void tell(int console_id, const char *origin, log_level_t level,
                 const char *event, const char *text)
{
    log_event(level, "ACTUATOR", event, text);
    ipc_send_response(console_id, origin, text);
}

static void budget_text(char *dst, size_t n)
{
    int left = 0;

    if (g_sem_energy && sem_getvalue(g_sem_energy, &left) == 0) {
        int used = g_cfg.max_energy_budget - left;
        if (used < 0) {
            used = 0;
        }
        snprintf(dst, n, "%d/%d", used, g_cfg.max_energy_budget);
    } else {
        snprintf(dst, n, "?/?");
    }
}

static void wait_slot(int idx, int target_ut, int forever)
{
    pthread_mutex_lock(&g_slot_mu[idx]);
    while (g_timer_cancel[idx] == 0) {
        struct timespec abs;
        long ms;

        if (!forever && current_ut() >= target_ut) {
            break;
        }
        ms = forever ? 60000L : ms_until_ut(target_ut);
        if (ms < 1) {
            ms = 1;
        }
        abs_realtime_after_ms(&abs, ms);
        pthread_cond_timedwait(&g_slot_cv[idx], &g_slot_mu[idx], &abs);
    }
    pthread_mutex_unlock(&g_slot_mu[idx]);
}

static void *timer_fn(void *arg)
{
    timer_arg_t *t = arg;
    int idx = t->idx;
    int duration = t->duration;
    int high = t->high;
    char name[20];
    int cancel;
    int cd;
    char line[180];

    copy_str(name, sizeof name, t->name);
    free(t);

    if (duration > 0) {
        wait_slot(idx, current_ut() + duration, 0);
    } else {
        wait_slot(idx, 0, 1);
    }

    pthread_mutex_lock(&g_slot_mu[idx]);
    cancel = g_timer_cancel[idx];
    pthread_mutex_unlock(&g_slot_mu[idx]);

    if (cancel == CANCEL_SHUT) {
        apply_off_counts(idx, high);
        if (high && g_sem_energy) {
            sem_post(g_sem_energy);
        }
        snprintf(line, sizeof line, "%s desligado no encerramento", name);
        log_event(LOG_INFO, "ACTUATOR", "STOP", line);
        return NULL;
    }

    cd = g_cfg.cooldown_min;
    if (g_cfg.cooldown_max > g_cfg.cooldown_min) {
        unsigned seed = (unsigned)time(NULL) ^ (unsigned)(idx + 1) ^ (unsigned)getpid();
        cd += (int)(rand_r(&seed) %
                    (unsigned)(g_cfg.cooldown_max - g_cfg.cooldown_min + 1));
    }

    pthread_mutex_lock(&g_shm1->mutex);
    pthread_mutex_lock(&g_shm2->global_mutex);
    pthread_mutex_lock(&g_shm2->actuators[idx].mutex);
    g_shm2->actuators[idx].status = ACT_COOLDOWN;
    g_shm2->actuators[idx].on_until_ut = 0;
    g_shm2->actuators[idx].cooldown_until_ut = current_ut() + cd;
    if (high && g_shm2->active_high_power_count > 0) {
        g_shm2->active_high_power_count--;
    }
    pthread_mutex_unlock(&g_shm2->actuators[idx].mutex);
    pthread_mutex_unlock(&g_shm2->global_mutex);
    pthread_mutex_unlock(&g_shm1->mutex);

    if (high && g_sem_energy) {
        sem_post(g_sem_energy);
    }

    snprintf(line, sizeof line,
             "%s desligado -> em arrefecimento durante %d ut", name, cd);
    log_event(LOG_INFO, "ACTUATOR", "COOLDOWN", line);

    {
        int target = current_ut() + cd;

        pthread_mutex_lock(&g_slot_mu[idx]);
        if (g_timer_cancel[idx] == CANCEL_OFF) {
            g_timer_cancel[idx] = 0;
        }
        while (g_timer_cancel[idx] != CANCEL_SHUT && current_ut() < target) {
            struct timespec abs;
            long ms = ms_until_ut(target);
            if (ms < 1) {
                ms = 1;
            }
            abs_realtime_after_ms(&abs, ms);
            pthread_cond_timedwait(&g_slot_cv[idx], &g_slot_mu[idx], &abs);
        }
        cancel = g_timer_cancel[idx];
        pthread_mutex_unlock(&g_slot_mu[idx]);
        (void)cancel;
    }

    apply_off_counts(idx, 0);
    snprintf(line, sizeof line, "%s livre para nova ativação", name);
    log_event(LOG_INFO, "ACTUATOR", "READY", line);
    return NULL;
}

static int start_on(int idx, int duration, int console_id, const char *origin)
{
    char name[20];
    int high;
    int took = 0;
    timer_arg_t *arg;
    char line[200];
    char bud[32];
    int ut;

    pthread_mutex_lock(&g_start_mu[idx]);

    if (read_status(idx) != ACT_OFF) {
        pthread_mutex_unlock(&g_start_mu[idx]);
        tell(console_id, origin, LOG_WARNING, "REJECT", "atuador ocupado");
        return -1;
    }
    if (g_timer_joinable[idx]) {
        pthread_join(g_timer_tid[idx], NULL);
        g_timer_joinable[idx] = 0;
    }
    if (read_status(idx) != ACT_OFF) {
        pthread_mutex_unlock(&g_start_mu[idx]);
        tell(console_id, origin, LOG_WARNING, "REJECT", "atuador ocupado");
        return -1;
    }

    pthread_mutex_lock(&g_shm2->global_mutex);
    pthread_mutex_lock(&g_shm2->actuators[idx].mutex);
    high = g_shm2->actuators[idx].is_high_power;
    copy_str(name, sizeof name, g_shm2->actuators[idx].id);
    pthread_mutex_unlock(&g_shm2->actuators[idx].mutex);
    pthread_mutex_unlock(&g_shm2->global_mutex);

    if (high) {
        for (;;) {
            if (sem_trywait(g_sem_energy) == 0) {
                took = 1;
                break;
            }
            if (errno == EINTR) {
                continue;
            }
            pthread_mutex_unlock(&g_start_mu[idx]);
            if (errno == EAGAIN) {
                tell(console_id, origin, LOG_WARNING, "REJECT", "orçamento esgotado");
            } else {
                tell(console_id, origin, LOG_ERROR, "REJECT", "falha no semaforo de energia");
            }
            return -1;
        }
    }

    ut = current_ut();
    pthread_mutex_lock(&g_shm1->mutex);
    pthread_mutex_lock(&g_shm2->global_mutex);
    pthread_mutex_lock(&g_shm2->actuators[idx].mutex);
    if (g_shm2->actuators[idx].status != ACT_OFF) {
        pthread_mutex_unlock(&g_shm2->actuators[idx].mutex);
        pthread_mutex_unlock(&g_shm2->global_mutex);
        pthread_mutex_unlock(&g_shm1->mutex);
        if (took) {
            sem_post(g_sem_energy);
        }
        pthread_mutex_unlock(&g_start_mu[idx]);
        tell(console_id, origin, LOG_WARNING, "REJECT", "atuador ocupado");
        return -1;
    }
    g_shm2->actuators[idx].status = ACT_ON;
    g_shm2->actuators[idx].on_until_ut = duration > 0 ? ut + duration : -1;
    g_shm2->actuators[idx].cooldown_until_ut = 0;
    if (high) {
        g_shm2->active_high_power_count++;
    }
    g_shm1->total_actuator_starts++;
    pthread_mutex_unlock(&g_shm2->actuators[idx].mutex);
    pthread_mutex_unlock(&g_shm2->global_mutex);
    pthread_mutex_unlock(&g_shm1->mutex);

    pthread_mutex_lock(&g_slot_mu[idx]);
    g_timer_cancel[idx] = 0;
    pthread_mutex_unlock(&g_slot_mu[idx]);

    arg = malloc(sizeof(*arg));
    if (!arg) {
        apply_off_counts(idx, high);
        if (took) {
            sem_post(g_sem_energy);
        }
        pthread_mutex_unlock(&g_start_mu[idx]);
        tell(console_id, origin, LOG_ERROR, "REJECT", "sem memoria");
        return -1;
    }
    arg->idx = idx;
    arg->duration = duration;
    arg->high = high;
    copy_str(arg->name, sizeof arg->name, name);

    if (pthread_create(&g_timer_tid[idx], NULL, timer_fn, arg) != 0) {
        free(arg);
        apply_off_counts(idx, high);
        if (took) {
            sem_post(g_sem_energy);
        }
        pthread_mutex_unlock(&g_start_mu[idx]);
        tell(console_id, origin, LOG_ERROR, "REJECT", "nao foi possivel criar a thread do atuador");
        return -1;
    }
    g_timer_joinable[idx] = 1;
    pthread_mutex_unlock(&g_start_mu[idx]);

    budget_text(bud, sizeof bud);
    if (duration > 0) {
        snprintf(line, sizeof line, "%s ligado por %d ut (Orçamento: %s)",
                 name, duration, bud);
    } else {
        snprintf(line, sizeof line, "%s ligado ate comando OFF (Orçamento: %s)",
                 name, bud);
    }
    if (origin && strcmp(origin, "ALERTS_ENGINE") == 0) {
        tell(console_id, origin, LOG_INFO, "AUTO_ACT", line);
    } else {
        tell(console_id, origin, LOG_INFO, "START", line);
    }
    return 0;
}

static void handle_off(int idx, int console_id, const char *origin)
{
    int st = read_status(idx);
    char line[120];
    char name[20];

    copy_str(name, sizeof name, g_shm2->actuators[idx].id);
    if (st == ACT_OFF) {
        snprintf(line, sizeof line, "%s ja esta desligado", name);
        tell(console_id, origin, LOG_INFO, "REJECT", line);
        return;
    }
    if (st == ACT_COOLDOWN) {
        tell(console_id, origin, LOG_WARNING, "REJECT", "atuador ocupado");
        return;
    }
    pthread_mutex_lock(&g_slot_mu[idx]);
    g_timer_cancel[idx] = CANCEL_OFF;
    pthread_cond_signal(&g_slot_cv[idx]);
    pthread_mutex_unlock(&g_slot_mu[idx]);
    snprintf(line, sizeof line, "%s vai desligar e entrar em arrefecimento", name);
    tell(console_id, origin, LOG_INFO, "OFF", line);
}

static void handle_actuator(const iot_msg_t *msg)
{
    int idx = find_actuator(msg->target);
    char state[16];

    if (idx < 0) {
        tell(msg->console_id, msg->origin, LOG_WARNING, "REJECT", "atuador desconhecido");
        return;
    }
    copy_str(state, sizeof state, msg->payload);
    if (strcmp(state, "ON") == 0) {
        start_on(idx, msg->param_val, msg->console_id, msg->origin);
    } else if (strcmp(state, "OFF") == 0) {
        handle_off(idx, msg->console_id, msg->origin);
    } else {
        tell(msg->console_id, msg->origin, LOG_WARNING, "REJECT", "estado invalido (use ON ou OFF)");
    }
}

static int sched_add(const schedule_t *job)
{
    int i;
    int free_i = -1;

    pthread_mutex_lock(&g_sched_mu);
    for (i = 0; i < MAX_SCHED; i++) {
        if (g_sched[i].used && strcmp(g_sched[i].id, job->id) == 0) {
            g_sched[i] = *job;
            g_sched[i].used = 1;
            pthread_cond_signal(&g_sched_cv);
            pthread_mutex_unlock(&g_sched_mu);
            return 0;
        }
        if (!g_sched[i].used && free_i < 0) {
            free_i = i;
        }
    }
    if (free_i < 0) {
        pthread_mutex_unlock(&g_sched_mu);
        return -1;
    }
    g_sched[free_i] = *job;
    g_sched[free_i].used = 1;
    pthread_cond_signal(&g_sched_cv);
    pthread_mutex_unlock(&g_sched_mu);
    return 0;
}

static void handle_schedule(const iot_msg_t *msg)
{
    schedule_t job;
    char line[160];
    int now;

    memset(&job, 0, sizeof job);
    if (sscanf(msg->payload, "%19[^:]:%d", job.actuator, &job.duration) != 2 ||
        job.duration <= 0) {
        tell(msg->console_id, msg->origin, LOG_WARNING, "REJECT", "agendamento incompleto");
        return;
    }
    copy_str(job.id, sizeof job.id, msg->target);
    job.at_ut = msg->param_val;
    job.console_id = msg->console_id;
    copy_str(job.origin, sizeof job.origin, msg->origin);
    job.used = 1;

    if (find_actuator(job.actuator) < 0) {
        tell(msg->console_id, msg->origin, LOG_WARNING, "REJECT", "atuador desconhecido");
        return;
    }
    now = current_ut();
    if (job.at_ut < now) {
        tell(msg->console_id, msg->origin, LOG_WARNING, "REJECT", "instante inválido");
        return;
    }
    if (sched_add(&job) != 0) {
        tell(msg->console_id, msg->origin, LOG_WARNING, "REJECT", "lista de agendamentos cheia");
        return;
    }
    snprintf(line, sizeof line, "%s agendado em %s para ut=%d durante %d",
             job.id, job.actuator, job.at_ut, job.duration);
    tell(msg->console_id, msg->origin, LOG_INFO, "SCHEDULE", line);
}

static void dispatch_cmd(const iot_msg_t *msg)
{
    if (msg->cmd_code == CMD_SCHEDULE) {
        handle_schedule(msg);
    } else {
        handle_actuator(msg);
    }
}

/* Tira da fila os pedidos automaticos (mtype 1) que ja la estejam. */
static int drain_urgent(void)
{
    for (;;) {
        iot_msg_t urgent;
        ssize_t n = msgrcv(g_qid_cmd, &urgent, MSG_PAYLOAD_SIZE, 1, IPC_NOWAIT);

        if (n >= 0) {
            if (urgent.cmd_code == CMD_SHUTDOWN) {
                return 1;
            }
            dispatch_cmd(&urgent);
            continue;
        }
        if (errno == EINTR) {
            continue;
        }
        return 0;
    }
}

static void *request_thread(void *arg)
{
    int looked_again = 0;

    (void)arg;
    for (;;) {
        iot_msg_t msg;
        ssize_t n = msgrcv(g_qid_cmd, &msg, MSG_PAYLOAD_SIZE, -2, 0);

        if (n < 0) {
            if (errno == EINTR) {
                continue;
            }
            break;
        }
        /*
         * O msgrcv(-2) devolve o menor mtype que esta na fila.
         * No Linux, se a thread ja estava bloqueada, o nucleo pode
         * entregar um mtype 2 reservado antes de o mtype 1 aparecer.
         * Devolve-se esse pedido a fila, espera-se um instante e
         * le-se outra vez. Na segunda leitura o alarme, se ja entrou,
         * sai primeiro. So se faz isto uma vez, para nao ficar em ciclo.
         */
        if (msg.mtype != 1 && !looked_again) {
            struct timespec pause;

            if (drain_urgent()) {
                break;
            }
            if (msgsnd(g_qid_cmd, &msg, (size_t)n, IPC_NOWAIT) == 0) {
                pause.tv_sec = 0;
                pause.tv_nsec = 2000000L;
                nanosleep(&pause, NULL);
                looked_again = 1;
                continue;
            }
        }
        looked_again = 0;
        if (msg.mtype != 1 && drain_urgent()) {
            break;
        }
        if (msg.cmd_code == CMD_SHUTDOWN) {
            break;
        }
        dispatch_cmd(&msg);
    }
    return NULL;
}

static void fire_schedule(const schedule_t *job)
{
    int idx = find_actuator(job->actuator);
    char line[160];

    if (idx < 0) {
        log_event(LOG_WARNING, "ACTUATOR", "SCHEDULE", "atuador do agendamento desapareceu");
        return;
    }
    if (start_on(idx, job->duration, job->console_id, job->origin) != 0) {
        snprintf(line, sizeof line, "agendamento %s cancelado", job->id);
        log_event(LOG_WARNING, "ACTUATOR", "SCHEDULE_CANCEL", line);
    }
}

static void *sched_thread(void *arg)
{
    (void)arg;
    pthread_mutex_lock(&g_sched_mu);
    while (!g_sched_stop) {
        int i;
        int now = current_ut();
        int due = -1;
        int soonest = -1;

        for (i = 0; i < MAX_SCHED; i++) {
            if (!g_sched[i].used) {
                continue;
            }
            if (g_sched[i].at_ut <= now) {
                due = i;
                break;
            }
            if (soonest < 0 || g_sched[i].at_ut < soonest) {
                soonest = g_sched[i].at_ut;
            }
        }
        if (due >= 0) {
            schedule_t job = g_sched[due];
            g_sched[due].used = 0;
            pthread_mutex_unlock(&g_sched_mu);
            fire_schedule(&job);
            pthread_mutex_lock(&g_sched_mu);
            continue;
        }
        if (soonest < 0) {
            pthread_cond_wait(&g_sched_cv, &g_sched_mu);
            continue;
        }
        {
            struct timespec abs;
            long ms = ms_until_ut(soonest);
            if (ms < 1) {
                ms = 1;
            }
            abs_realtime_after_ms(&abs, ms);
            pthread_cond_timedwait(&g_sched_cv, &g_sched_mu, &abs);
        }
    }
    pthread_mutex_unlock(&g_sched_mu);
    return NULL;
}

void cmd_status(char *out, size_t out_sz)
{
    int i;
    int left = -1;

    out[0] = '\0';
    if (g_sem_energy) {
        sem_getvalue(g_sem_energy, &left);
    }
    pthread_mutex_lock(&g_shm2->global_mutex);
    for (i = 0; i < g_shm2->total_actuators; i++) {
        const char *st = "OFF";
        pthread_mutex_lock(&g_shm2->actuators[i].mutex);
        if (g_shm2->actuators[i].status == ACT_ON) {
            st = "ON";
        } else if (g_shm2->actuators[i].status == ACT_COOLDOWN) {
            st = "COOLDOWN";
        }
        buf_appendf(out, out_sz, "%s estado=%s alta_potencia=%d\n",
                    g_shm2->actuators[i].id, st,
                    g_shm2->actuators[i].is_high_power);
        pthread_mutex_unlock(&g_shm2->actuators[i].mutex);
    }
    buf_appendf(out, out_sz, "orcamento_disponivel=%d/%d\n",
                left, g_cfg.max_energy_budget);
    pthread_mutex_unlock(&g_shm2->global_mutex);
}

static void stop_timers(void)
{
    int i;

    for (i = 0; i < g_shm2->total_actuators; i++) {
        pthread_mutex_lock(&g_slot_mu[i]);
        g_timer_cancel[i] = CANCEL_SHUT;
        pthread_cond_signal(&g_slot_cv[i]);
        pthread_mutex_unlock(&g_slot_mu[i]);
        if (g_timer_joinable[i]) {
            pthread_join(g_timer_tid[i], NULL);
            g_timer_joinable[i] = 0;
        }
    }
}

void run_actuator_controller(void)
{
    pthread_t tid_req;
    pthread_t tid_sched;
    struct sigaction sa;
    sigset_t empty;
    int i;
    iot_msg_t bye;

    signal(SIGINT, SIG_IGN);
    memset(&sa, 0, sizeof sa);
    sa.sa_handler = SIG_IGN;
    sigaction(SIGPIPE, &sa, NULL);
    memset(&sa, 0, sizeof sa);
    sa.sa_handler = on_sigterm;
    sigemptyset(&sa.sa_mask);
    sa.sa_flags = 0;
    sigaction(SIGTERM, &sa, NULL);

    for (i = 0; i < MAX_ACTUATORS; i++) {
        pthread_mutex_init(&g_slot_mu[i], NULL);
        pthread_cond_init(&g_slot_cv[i], NULL);
        pthread_mutex_init(&g_start_mu[i], NULL);
    }

    block_worker_signals(0);
    if (pthread_create(&tid_req, NULL, request_thread, NULL) != 0 ||
        pthread_create(&tid_sched, NULL, sched_thread, NULL) != 0) {
        log_event(LOG_ERROR, "ACTUATOR", "THREAD", "pthread_create falhou");
        notify_ready();
        return;
    }
    notify_ready();

    sigemptyset(&empty);
    while (!g_stop) {
        sigsuspend(&empty);
    }

    pthread_mutex_lock(&g_sched_mu);
    g_sched_stop = 1;
    pthread_cond_broadcast(&g_sched_cv);
    pthread_mutex_unlock(&g_sched_mu);

    memset(&bye, 0, sizeof bye);
    bye.mtype = 1;
    bye.cmd_code = CMD_SHUTDOWN;
    if (msgsnd(g_qid_cmd, &bye, MSG_PAYLOAD_SIZE, 0) == -1) {
        log_event(LOG_WARNING, "ACTUATOR", "STOP", "nao consegui acordar a thread de pedidos");
    }

    pthread_join(tid_req, NULL);
    pthread_join(tid_sched, NULL);
    stop_timers();

    for (i = 0; i < MAX_ACTUATORS; i++) {
        pthread_mutex_destroy(&g_slot_mu[i]);
        pthread_cond_destroy(&g_slot_cv[i]);
        pthread_mutex_destroy(&g_start_mu[i]);
    }
    log_event(LOG_INFO, "ACTUATOR", "STOP", "controlador terminou");
}
