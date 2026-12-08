/*
 * alerts_watcher.c
 * Parte do Gabriel.
 * A thread avaliadora espera em cond_update (SHM3). Nao faz espera ativa.
 * Quando uma regra passa de conforme para violada, grava um alerta e,
 * se tiver acao, pede ao controlador com mtype = 1 (prioritario).
 * O envio para MQ_ALERTS usa IPC_NOWAIT: se a fila estiver cheia, descarta.
 */

#include "home_iot.h"

#include <errno.h>
#include <pthread.h>
#include <stdio.h>
#include <string.h>
#include <sys/msg.h>

#define AQ_CAP 32

typedef struct {
    char name[20];
    int on;
    int duration;
} action_job_t;

static pthread_mutex_t g_aq_mu = PTHREAD_MUTEX_INITIALIZER;
static pthread_cond_t g_aq_cv = PTHREAD_COND_INITIALIZER;
static action_job_t g_aq[AQ_CAP];
static int g_aq_h;
static int g_aq_t;
static int g_aq_n;
static int g_act_stop;
static int g_eval_stop;

static void on_sigterm(int sig)
{
    (void)sig;
    g_stop = 1;
}

static const char *sev_name(int severity)
{
    if (severity == 1) {
        return "CRITICO";
    }
    if (severity == 2) {
        return "AVISO";
    }
    return "INFO";
}

static int enqueue_action(const action_job_t *job)
{
    pthread_mutex_lock(&g_aq_mu);
    if (g_aq_n == AQ_CAP) {
        pthread_mutex_unlock(&g_aq_mu);
        log_event(LOG_WARNING, "ALERTS", "DROP", "fila de acoes automaticas cheia");
        return -1;
    }
    g_aq[g_aq_t] = *job;
    g_aq_t = (g_aq_t + 1) % AQ_CAP;
    g_aq_n++;
    pthread_cond_signal(&g_aq_cv);
    pthread_mutex_unlock(&g_aq_mu);
    return 0;
}

static int alloc_alert_locked(void)
{
    int i;
    int oldest_resolved = -1;
    int oldest_any = 0;

    if (g_shm4->total_alerts < g_cfg.max_alerts) {
        return g_shm4->total_alerts++;
    }
    for (i = 0; i < g_shm4->total_alerts; i++) {
        if (g_shm4->alerts[i].timestamp_ut < g_shm4->alerts[oldest_any].timestamp_ut) {
            oldest_any = i;
        }
        if (g_shm4->alerts[i].state == ALERT_RESOLVED) {
            if (oldest_resolved < 0 ||
                g_shm4->alerts[i].timestamp_ut <
                    g_shm4->alerts[oldest_resolved].timestamp_ut) {
                oldest_resolved = i;
            }
        }
    }
    if (oldest_resolved >= 0) {
        return oldest_resolved;
    }
    return oldest_any;
}

static void resolve_rule_locked(const char *rule_id)
{
    int i;

    for (i = 0; i < g_shm4->total_alerts; i++) {
        if (strcmp(g_shm4->alerts[i].rule_id, rule_id) == 0 &&
            g_shm4->alerts[i].state != ALERT_RESOLVED) {
            g_shm4->alerts[i].state = ALERT_RESOLVED;
        }
    }
}

static void evaluate(const key_telemetry_t *keys, int nkeys)
{
    char notes[MAX_RULES][220];
    action_job_t acts[MAX_RULES];
    int nnotes = 0;
    int nacts = 0;
    int r;

    pthread_mutex_lock(&g_shm1->mutex);
    pthread_mutex_lock(&g_shm4->mutex);

    for (r = 0; r < g_shm4->total_rules; r++) {
        alert_rule_entry_t *rule = &g_shm4->rules[r];
        int k;
        int found = 0;
        int value = 0;
        int bad;

        for (k = 0; k < nkeys; k++) {
            if (strcmp(keys[k].key, rule->key) == 0) {
                value = keys[k].last_value;
                found = 1;
                break;
            }
        }
        if (!found) {
            continue;
        }
        bad = (value < rule->min_limit || value > rule->max_limit);
        if (bad && !rule->is_active_alert) {
            int slot = alloc_alert_locked();
            alert_entry_t *a = &g_shm4->alerts[slot];
            int seq = g_shm4->next_alert_seq++;

            memset(a, 0, sizeof(*a));
            snprintf(a->alert_id, sizeof a->alert_id, "AL_%03d", seq);
            copy_str(a->rule_id, sizeof a->rule_id, rule->rule_id);
            a->value = value;
            a->timestamp_ut = current_ut();
            a->state = ALERT_ACTIVE;
            rule->is_active_alert = 1;
            g_shm1->total_alerts++;

            if (nnotes < MAX_RULES) {
                snprintf(notes[nnotes], sizeof notes[nnotes],
                         "%s %s %s=%d regra=%s ut=%d",
                         a->alert_id, sev_name(rule->severity),
                         rule->key, value, rule->rule_id, a->timestamp_ut);
                nnotes++;
            }
            if (rule->auto_actuator[0] && nacts < MAX_RULES) {
                copy_str(acts[nacts].name, sizeof acts[nacts].name, rule->auto_actuator);
                acts[nacts].on = rule->auto_action_on ? 1 : 0;
                acts[nacts].duration = rule->auto_action_duration;
                nacts++;
            }
        } else if (!bad && rule->is_active_alert) {
            rule->is_active_alert = 0;
            resolve_rule_locked(rule->rule_id);
        }
    }

    pthread_mutex_unlock(&g_shm4->mutex);
    pthread_mutex_unlock(&g_shm1->mutex);

    for (r = 0; r < nnotes; r++) {
        iot_msg_t msg;
        char detail[240];

        copy_str(detail, sizeof detail, notes[r]);
        log_event(LOG_CRITICAL, "ALERTS", "THRESHOLD", detail);

        memset(&msg, 0, sizeof msg);
        msg.mtype = 1;
        copy_str(msg.origin, sizeof msg.origin, "ALERTS_ENGINE");
        copy_str(msg.payload, sizeof msg.payload, notes[r]);
        if (msgsnd(g_qid_alert, &msg, MSG_PAYLOAD_SIZE, IPC_NOWAIT) == -1) {
            log_event(LOG_WARNING, "ALERTS", "DROP",
                      "MQ_ALERTS cheia, notificacao descartada");
        } else {
            log_event(LOG_INFO, "ALERTS", "ALERT_SENT", detail);
        }
    }
    for (r = 0; r < nacts; r++) {
        enqueue_action(&acts[r]);
    }
}

static void *eval_thread(void *arg)
{
    unsigned long seen = 0;

    (void)arg;
    pthread_mutex_lock(&g_shm3->mutex);
    while (!g_eval_stop) {
        key_telemetry_t local[MAX_KEYS];
        int n;

        while (!g_eval_stop && g_shm3->update_seq == seen) {
            pthread_cond_wait(&g_shm3->cond_update, &g_shm3->mutex);
        }
        if (g_eval_stop) {
            break;
        }
        seen = g_shm3->update_seq;
        n = g_shm3->total_keys;
        if (n > MAX_KEYS) {
            n = MAX_KEYS;
        }
        memcpy(local, g_shm3->keys, (size_t)n * sizeof(key_telemetry_t));
        pthread_mutex_unlock(&g_shm3->mutex);
        evaluate(local, n);
        pthread_mutex_lock(&g_shm3->mutex);
    }
    pthread_mutex_unlock(&g_shm3->mutex);
    return NULL;
}

static void *action_thread(void *arg)
{
    (void)arg;
    for (;;) {
        action_job_t job;
        iot_msg_t msg;

        pthread_mutex_lock(&g_aq_mu);
        while (g_aq_n == 0 && !g_act_stop) {
            pthread_cond_wait(&g_aq_cv, &g_aq_mu);
        }
        if (g_aq_n == 0 && g_act_stop) {
            pthread_mutex_unlock(&g_aq_mu);
            break;
        }
        job = g_aq[g_aq_h];
        g_aq_h = (g_aq_h + 1) % AQ_CAP;
        g_aq_n--;
        pthread_cond_signal(&g_aq_cv);
        pthread_mutex_unlock(&g_aq_mu);

        memset(&msg, 0, sizeof msg);
        msg.mtype = 1;
        msg.console_id = 0;
        msg.cmd_code = CMD_ACTUATOR;
        msg.param_val = job.duration;
        copy_str(msg.origin, sizeof msg.origin, "ALERTS_ENGINE");
        copy_str(msg.target, sizeof msg.target, job.name);
        copy_str(msg.payload, sizeof msg.payload, job.on ? "ON" : "OFF");
        if (msgsnd(g_qid_cmd, &msg, MSG_PAYLOAD_SIZE, 0) == -1) {
            log_event(LOG_ERROR, "ALERTS", "AUTO_ACT", "falha ao pedir atuador");
        } else {
            log_event(LOG_INFO, "ALERTS", "AUTO_REQ", job.name);
        }
    }
    return NULL;
}

static int actuator_known(const char *name)
{
    int i;

    for (i = 0; i < g_shm2->total_actuators; i++) {
        if (strcmp(g_shm2->actuators[i].id, name) == 0) {
            return 1;
        }
    }
    return 0;
}

void cmd_add_rule(const char *args, char *out, size_t out_sz)
{
    char id[16];
    char key[32];
    char action[64];
    char onoff[8];
    char act_name[20];
    int minv = 0;
    int maxv = 0;
    int sev = 0;
    int act_dur = 0;
    int act_on = 1;
    int got;
    int i;
    int slot = -1;

    out[0] = '\0';
    action[0] = '\0';
    act_name[0] = '\0';
    onoff[0] = '\0';
    if (!args) {
        args = "";
    }
    got = sscanf(args, "%15s key: %31s min: %d max: %d severity: %d action: %63s",
                 id, key, &minv, &maxv, &sev, action);
    if (got < 5) {
        snprintf(out, out_sz,
                 "uso: add_rule ID key: CHAVE min: N max: M severity: S [action: ACT:ON:D]\n");
        return;
    }
    if (minv > maxv) {
        snprintf(out, out_sz, "limites invalidos\n");
        return;
    }
    if (sev < 1 || sev > 3) {
        snprintf(out, out_sz, "severidade deve ser 1, 2 ou 3\n");
        return;
    }
    if (got >= 6) {
        if (sscanf(action, "%19[^:]:%7[^:]:%d", act_name, onoff, &act_dur) < 2) {
            snprintf(out, out_sz, "acao invalida (use ACT:ON:DURACAO)\n");
            return;
        }
        if (strcmp(onoff, "ON") != 0 && strcmp(onoff, "OFF") != 0) {
            snprintf(out, out_sz, "acao invalida (ON ou OFF)\n");
            return;
        }
        act_on = (strcmp(onoff, "ON") == 0);
        if (!actuator_known(act_name)) {
            snprintf(out, out_sz, "atuador da acao desconhecido\n");
            return;
        }
    }

    pthread_mutex_lock(&g_shm4->mutex);
    for (i = 0; i < g_shm4->total_rules; i++) {
        if (strcmp(g_shm4->rules[i].rule_id, id) == 0) {
            slot = i;
            break;
        }
    }
    if (slot < 0) {
        if (g_shm4->total_rules >= g_cfg.max_rules) {
            pthread_mutex_unlock(&g_shm4->mutex);
            snprintf(out, out_sz, "tabela de regras cheia\n");
            return;
        }
        slot = g_shm4->total_rules++;
    }
    memset(&g_shm4->rules[slot], 0, sizeof g_shm4->rules[slot]);
    copy_str(g_shm4->rules[slot].rule_id, sizeof g_shm4->rules[slot].rule_id, id);
    copy_str(g_shm4->rules[slot].key, sizeof g_shm4->rules[slot].key, key);
    g_shm4->rules[slot].min_limit = minv;
    g_shm4->rules[slot].max_limit = maxv;
    g_shm4->rules[slot].severity = sev;
    if (act_name[0]) {
        snprintf(g_shm4->rules[slot].auto_actuator,
                 sizeof g_shm4->rules[slot].auto_actuator, "%s", act_name);
        g_shm4->rules[slot].auto_action_on = act_on;
        g_shm4->rules[slot].auto_action_duration = act_dur;
    }
    pthread_mutex_unlock(&g_shm4->mutex);
    snprintf(out, out_sz, "regra %s gravada\n", id);
}

void cmd_list_rules(char *out, size_t out_sz)
{
    int i;

    out[0] = '\0';
    pthread_mutex_lock(&g_shm4->mutex);
    if (g_shm4->total_rules == 0) {
        snprintf(out, out_sz, "nenhuma regra\n");
    } else {
        for (i = 0; i < g_shm4->total_rules; i++) {
            alert_rule_entry_t *r = &g_shm4->rules[i];
            buf_appendf(out, out_sz,
                        "%s key=%s min=%d max=%d severity=%d action=%s:%s:%d ativa=%d\n",
                        r->rule_id, r->key, r->min_limit, r->max_limit, r->severity,
                        r->auto_actuator[0] ? r->auto_actuator : "-",
                        r->auto_action_on ? "ON" : "OFF",
                        r->auto_action_duration, r->is_active_alert);
        }
    }
    pthread_mutex_unlock(&g_shm4->mutex);
}

void cmd_remove_rule(const char *args, char *out, size_t out_sz)
{
    char id[16];
    int i;
    int found = -1;

    out[0] = '\0';
    if (!args || sscanf(args, "%15s", id) != 1) {
        snprintf(out, out_sz, "uso: remove_rule ID\n");
        return;
    }
    pthread_mutex_lock(&g_shm4->mutex);
    for (i = 0; i < g_shm4->total_rules; i++) {
        if (strcmp(g_shm4->rules[i].rule_id, id) == 0) {
            found = i;
            break;
        }
    }
    if (found < 0) {
        pthread_mutex_unlock(&g_shm4->mutex);
        snprintf(out, out_sz, "regra %s nao existe\n", id);
        return;
    }
    for (i = found; i < g_shm4->total_rules - 1; i++) {
        g_shm4->rules[i] = g_shm4->rules[i + 1];
    }
    g_shm4->total_rules--;
    pthread_mutex_unlock(&g_shm4->mutex);
    snprintf(out, out_sz, "regra %s removida\n", id);
}

void cmd_list_alerts(char *out, size_t out_sz)
{
    int i;

    out[0] = '\0';
    pthread_mutex_lock(&g_shm4->mutex);
    if (g_shm4->total_alerts == 0) {
        snprintf(out, out_sz, "nenhum alerta\n");
    } else {
        for (i = 0; i < g_shm4->total_alerts; i++) {
            alert_entry_t *a = &g_shm4->alerts[i];
            const char *st = "ACTIVE";
            if (a->state == ALERT_ACKED) {
                st = "ACKED";
            } else if (a->state == ALERT_RESOLVED) {
                st = "RESOLVED";
            }
            buf_appendf(out, out_sz, "%s regra=%s valor=%d ut=%d %s\n",
                        a->alert_id, a->rule_id, a->value, a->timestamp_ut, st);
        }
    }
    pthread_mutex_unlock(&g_shm4->mutex);
}

void cmd_ack(const char *args, char *out, size_t out_sz)
{
    char id[16];
    int i;
    int found = 0;

    out[0] = '\0';
    if (!args || sscanf(args, "%15s", id) != 1) {
        snprintf(out, out_sz, "uso: ack AL_001\n");
        return;
    }
    pthread_mutex_lock(&g_shm4->mutex);
    for (i = 0; i < g_shm4->total_alerts; i++) {
        if (strcmp(g_shm4->alerts[i].alert_id, id) == 0) {
            if (g_shm4->alerts[i].state == ALERT_RESOLVED) {
                snprintf(out, out_sz, "%s ja esta resolvido\n", id);
            } else {
                g_shm4->alerts[i].state = ALERT_ACKED;
                snprintf(out, out_sz, "%s confirmado\n", id);
            }
            found = 1;
            break;
        }
    }
    pthread_mutex_unlock(&g_shm4->mutex);
    if (!found) {
        snprintf(out, out_sz, "alerta %s nao existe\n", id);
    }
}

void run_alerts_watcher(void)
{
    pthread_t tid_eval;
    pthread_t tid_act;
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

    block_worker_signals(0);
    if (pthread_create(&tid_eval, NULL, eval_thread, NULL) != 0 ||
        pthread_create(&tid_act, NULL, action_thread, NULL) != 0) {
        log_event(LOG_ERROR, "ALERTS", "THREAD", "pthread_create falhou");
        notify_ready();
        return;
    }
    notify_ready();

    sigemptyset(&empty);
    while (!g_stop) {
        sigsuspend(&empty);
    }

    pthread_mutex_lock(&g_shm3->mutex);
    g_eval_stop = 1;
    pthread_cond_broadcast(&g_shm3->cond_update);
    pthread_mutex_unlock(&g_shm3->mutex);

    pthread_mutex_lock(&g_aq_mu);
    g_act_stop = 1;
    pthread_cond_broadcast(&g_aq_cv);
    pthread_mutex_unlock(&g_aq_mu);

    pthread_join(tid_eval, NULL);
    pthread_join(tid_act, NULL);
    log_event(LOG_INFO, "ALERTS", "STOP", "monitor de alertas terminou");
}
