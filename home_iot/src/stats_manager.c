/*
 * stats_manager.c
 * Parte do Afondo.
 * Consultas da telemetria e texto dos relatorios.
 * O Martim (historian.c) decide quando gravar. Este ficheiro so monta o texto.
 *
 * Regra de locks: SHM1, depois SHM2, depois SHM3, depois SHM4.
 * Nunca escrever em disco com um mutex adquirido.
 */

#include "home_iot.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>

void telemetry_refresh_online_locked(void)
{
    int now = current_ut();
    int i;

    for (i = 0; i < g_shm3->total_sensors; i++) {
        sensor_entry_t *s = &g_shm3->sensors[i];
        int age = now - s->last_seen_ut;

        s->online = (age <= g_cfg.sensor_timeout) ? 1 : 0;
    }
}

static void append_keys(char *out, size_t out_sz)
{
    int i;

    if (g_shm3->total_keys == 0) {
        buf_appendf(out, out_sz, "nenhuma chave registada\n");
        return;
    }
    for (i = 0; i < g_shm3->total_keys; i++) {
        key_telemetry_t *k = &g_shm3->keys[i];
        buf_appendf(out, out_sz,
                    "%s: min=%d, max=%d, avg=%.1f, contagem=%d\n",
                    k->key, k->min_value, k->max_value,
                    k->avg_value, k->sample_count);
    }
}

void cmd_stats(const char *args, char *out, size_t out_sz)
{
    int i;
    int sum = 0;
    char key[32];

    out[0] = '\0';
    key[0] = '\0';
    if (args && args[0] != '\0') {
        copy_str(key, sizeof key, args);
    }

    pthread_mutex_lock(&g_shm1->mutex);
    pthread_mutex_lock(&g_shm3->mutex);
    g_shm1->simulation_time_units = current_ut();

    for (i = 0; i < g_shm3->total_keys; i++) {
        sum += g_shm3->keys[i].sample_count;
    }
    buf_appendf(out, out_sz, "total_leituras=%d\n", g_shm1->total_readings);
    buf_appendf(out, out_sz, "soma_amostras=%d\n", sum);

    if (key[0] == '\0' || strcmp(key, "ALL") == 0) {
        append_keys(out, out_sz);
    } else {
        int found = 0;
        for (i = 0; i < g_shm3->total_keys; i++) {
            if (strcmp(g_shm3->keys[i].key, key) == 0) {
                key_telemetry_t *k = &g_shm3->keys[i];
                buf_appendf(out, out_sz,
                            "%s: min=%d, max=%d, avg=%.1f, contagem=%d\n",
                            k->key, k->min_value, k->max_value,
                            k->avg_value, k->sample_count);
                found = 1;
                break;
            }
        }
        if (!found) {
            buf_appendf(out, out_sz, "chave %s ainda sem leituras\n", key);
        }
    }

    pthread_mutex_unlock(&g_shm3->mutex);
    pthread_mutex_unlock(&g_shm1->mutex);
}

void cmd_reset(char *out, size_t out_sz)
{
    int i;

    out[0] = '\0';
    pthread_mutex_lock(&g_shm3->mutex);
    for (i = 0; i < g_shm3->total_keys; i++) {
        key_telemetry_t *k = &g_shm3->keys[i];
        k->last_value = 0;
        k->min_value = 0;
        k->max_value = 0;
        k->avg_value = 0;
        k->sample_count = 0;
    }
    pthread_mutex_unlock(&g_shm3->mutex);
    snprintf(out, out_sz, "metricas reiniciadas (sensores mantidos)\n");
}

void cmd_sensors(char *out, size_t out_sz)
{
    int i;

    out[0] = '\0';
    pthread_mutex_lock(&g_shm3->mutex);
    telemetry_refresh_online_locked();
    if (g_shm3->total_sensors == 0) {
        snprintf(out, out_sz, "nenhum sensor registado\n");
    } else {
        for (i = 0; i < g_shm3->total_sensors; i++) {
            sensor_entry_t *s = &g_shm3->sensors[i];
            buf_appendf(out, out_sz, "%s %s leituras=%d ultimo_ut=%d\n",
                        s->sensor_id,
                        s->online ? "ONLINE" : "OFFLINE",
                        s->total_readings,
                        s->last_seen_ut);
        }
    }
    pthread_mutex_unlock(&g_shm3->mutex);
}

void report_summary(char *out, size_t out_sz)
{
    int ut;

    out[0] = '\0';
    ut = current_ut();
    pthread_mutex_lock(&g_shm1->mutex);
    g_shm1->simulation_time_units = ut;
    snprintf(out, out_sz,
             "ut=%d leituras=%d comandos=%d alertas=%d arranques=%d\n",
             ut,
             g_shm1->total_readings,
             g_shm1->total_commands,
             g_shm1->total_alerts,
             g_shm1->total_actuator_starts);
    pthread_mutex_unlock(&g_shm1->mutex);
}

static void dump_state(FILE *fp, const char *title)
{
    global_stats_shm_t s1;
    actuator_shm_t s2;
    telemetry_shm_t *s3;
    alerts_shm_t *s4;
    int i;

    s3 = malloc(sizeof(*s3));
    s4 = malloc(sizeof(*s4));
    if (!s3 || !s4) {
        free(s3);
        free(s4);
        fprintf(fp, "sem memoria para o relatorio\n");
        return;
    }

    pthread_mutex_lock(&g_shm1->mutex);
    pthread_mutex_lock(&g_shm2->global_mutex);
    for (i = 0; i < g_shm2->total_actuators; i++) {
        pthread_mutex_lock(&g_shm2->actuators[i].mutex);
    }
    pthread_mutex_lock(&g_shm3->mutex);
    pthread_mutex_lock(&g_shm4->mutex);

    g_shm1->simulation_time_units = current_ut();
    telemetry_refresh_online_locked();
    s1 = *g_shm1;
    s2 = *g_shm2;
    memcpy(s3, g_shm3, sizeof(*s3));
    memcpy(s4, g_shm4, sizeof(*s4));

    pthread_mutex_unlock(&g_shm4->mutex);
    pthread_mutex_unlock(&g_shm3->mutex);
    for (i = g_shm2->total_actuators - 1; i >= 0; i--) {
        pthread_mutex_unlock(&g_shm2->actuators[i].mutex);
    }
    pthread_mutex_unlock(&g_shm2->global_mutex);
    pthread_mutex_unlock(&g_shm1->mutex);

    fprintf(fp, "%s\n", title);
    fprintf(fp, "ut=%d\n", s1.simulation_time_units);
    fprintf(fp, "leituras=%d comandos=%d alertas=%d arranques=%d\n\n",
            s1.total_readings, s1.total_commands,
            s1.total_alerts, s1.total_actuator_starts);

    fprintf(fp, "CHAVES\n");
    if (s3->total_keys == 0) {
        fprintf(fp, "(nenhuma)\n");
    }
    for (i = 0; i < s3->total_keys; i++) {
        key_telemetry_t *k = &s3->keys[i];
        fprintf(fp, "%s last=%d min=%d max=%d avg=%.1f n=%d\n",
                k->key, k->last_value, k->min_value, k->max_value,
                k->avg_value, k->sample_count);
    }

    fprintf(fp, "\nSENSORES\n");
    if (s3->total_sensors == 0) {
        fprintf(fp, "(nenhum)\n");
    }
    for (i = 0; i < s3->total_sensors; i++) {
        sensor_entry_t *s = &s3->sensors[i];
        fprintf(fp, "%s %s leituras=%d ultimo_ut=%d\n",
                s->sensor_id, s->online ? "ONLINE" : "OFFLINE",
                s->total_readings, s->last_seen_ut);
    }

    fprintf(fp, "\nATUADORES\n");
    fprintf(fp, "alta_potencia_ligados=%d orcamento_max=%d\n",
            s2.active_high_power_count, g_cfg.max_energy_budget);
    for (i = 0; i < s2.total_actuators; i++) {
        const char *st = "OFF";
        if (s2.actuators[i].status == ACT_ON) st = "ON";
        else if (s2.actuators[i].status == ACT_COOLDOWN) st = "COOLDOWN";
        fprintf(fp, "%s %s alta=%d\n",
                s2.actuators[i].id, st, s2.actuators[i].is_high_power);
    }

    fprintf(fp, "\nREGRAS\n");
    if (s4->total_rules == 0) {
        fprintf(fp, "(nenhuma)\n");
    }
    for (i = 0; i < s4->total_rules; i++) {
        alert_rule_entry_t *r = &s4->rules[i];
        fprintf(fp, "%s key=%s min=%d max=%d sev=%d ativa=%d acao=%s:%s:%d\n",
                r->rule_id, r->key, r->min_limit, r->max_limit, r->severity,
                r->is_active_alert,
                r->auto_actuator[0] ? r->auto_actuator : "-",
                r->auto_action_on ? "ON" : "OFF",
                r->auto_action_duration);
    }

    fprintf(fp, "\nALERTAS\n");
    if (s4->total_alerts == 0) {
        fprintf(fp, "(nenhum)\n");
    }
    for (i = 0; i < s4->total_alerts; i++) {
        alert_entry_t *a = &s4->alerts[i];
        const char *st = "ACTIVE";
        if (a->state == ALERT_ACKED) st = "ACKED";
        else if (a->state == ALERT_RESOLVED) st = "RESOLVED";
        fprintf(fp, "%s regra=%s valor=%d ut=%d %s\n",
                a->alert_id, a->rule_id, a->value, a->timestamp_ut, st);
    }

    free(s3);
    free(s4);
}

int report_write_snapshot(void)
{
    char path[128];
    FILE *fp;
    time_t now = time(NULL);

    snprintf(path, sizeof path, "results/stats_snapshot_%ld.txt", (long)now);
    fp = fopen(path, "w");
    if (!fp) {
        perror(path);
        return -1;
    }
    dump_state(fp, "SNAPSHOT");
    fclose(fp);
    log_event(LOG_INFO, "HISTORIAN", "SNAPSHOT", path);
    return 0;
}

int report_write_final(void)
{
    FILE *fp = fopen("results/final_report.txt", "w");

    if (!fp) {
        perror("results/final_report.txt");
        return -1;
    }
    dump_state(fp, "RELATORIO FINAL");
    fclose(fp);
    log_event(LOG_INFO, "HISTORIAN", "FINAL", "results/final_report.txt");
    return 0;
}
