/*
 * config_parser.c
 * Parte do Kaio.
 * Le config/config.txt. Formato simples: CHAVE = VALOR.
 * Linhas vazias e linhas que comecam por # sao ignoradas.
 */

#include "home_iot.h"

#include <ctype.h>
#include <errno.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

static char *trim(char *s)
{
    char *end;

    while (*s && isspace((unsigned char)*s)) {
        s++;
    }
    if (*s == '\0') {
        return s;
    }
    end = s + strlen(s) - 1;
    while (end > s && isspace((unsigned char)*end)) {
        *end = '\0';
        end--;
    }
    return s;
}

static int parse_int(const char *text, int *out)
{
    char *end = NULL;
    long v;

    errno = 0;
    v = strtol(text, &end, 10);
    if (errno != 0 || end == text || *end != '\0') {
        return -1;
    }
    *out = (int)v;
    return 0;
}

static int check_limit(const char *name, int value, int min_v, int max_v)
{
    if (value < min_v || value > max_v) {
        fprintf(stderr, "config: %s=%d fora do intervalo [%d, %d]\n",
                name, value, min_v, max_v);
        return -1;
    }
    return 0;
}

int config_load(const char *path, app_config_t *cfg)
{
    FILE *fp;
    char raw[256];

    memset(cfg, 0, sizeof(*cfg));
    cfg->time_unit_ms = 200;
    cfg->max_keys = MAX_KEYS;
    cfg->max_sensors = MAX_SENSORS;
    cfg->max_actuators = MAX_ACTUATORS;
    cfg->max_energy_budget = 2;
    cfg->max_rules = MAX_RULES;
    cfg->max_alerts = MAX_ALERTS;
    cfg->cooldown_min = 10;
    cfg->cooldown_max = 20;
    cfg->history_flush_interval = 50;
    cfg->snapshot_interval = 300;
    cfg->sensor_timeout = 50;
    cfg->reading_buffer_size = 64;

    fp = fopen(path, "r");
    if (!fp) {
        perror(path);
        return -1;
    }

    while (fgets(raw, sizeof raw, fp)) {
        char *line = trim(raw);
        char *eq;
        char *key;
        char *val;
        int number;

        if (line[0] == '\0' || line[0] == '#') {
            continue;
        }
        eq = strchr(line, '=');
        if (!eq) {
            fprintf(stderr, "config: linha sem '=': %s\n", line);
            fclose(fp);
            return -1;
        }
        *eq = '\0';
        key = trim(line);
        val = trim(eq + 1);

        /* ACTUATOR_1, ACTUATOR_2, ... Os tempos de cooldown nao entram aqui. */
        if (strncmp(key, "ACTUATOR_", 9) == 0 && isdigit((unsigned char)key[9])) {
            char name[MAX_ACTUATOR_NAME];
            int high = 0;

            if (cfg->actuator_count >= MAX_ACTUATORS) {
                fprintf(stderr, "config: demasiados atuadores\n");
                fclose(fp);
                return -1;
            }
            if (sscanf(val, "%19[^:]:%d", name, &high) != 2) {
                fprintf(stderr, "config: atuador invalido: %s\n", val);
                fclose(fp);
                return -1;
            }
            snprintf(cfg->actuator_name[cfg->actuator_count],
                     MAX_ACTUATOR_NAME, "%s", name);
            cfg->actuator_high[cfg->actuator_count] = high ? 1 : 0;
            cfg->actuator_count++;
            continue;
        }

        if (parse_int(val, &number) != 0) {
            fprintf(stderr, "config: valor invalido em %s\n", key);
            fclose(fp);
            return -1;
        }

        if (strcmp(key, "TIME_UNIT_MS") == 0) cfg->time_unit_ms = number;
        else if (strcmp(key, "MAX_KEYS") == 0) cfg->max_keys = number;
        else if (strcmp(key, "MAX_SENSORS") == 0) cfg->max_sensors = number;
        else if (strcmp(key, "MAX_ACTUATORS") == 0) cfg->max_actuators = number;
        else if (strcmp(key, "MAX_ENERGY_BUDGET") == 0) cfg->max_energy_budget = number;
        else if (strcmp(key, "MAX_RULES") == 0) cfg->max_rules = number;
        else if (strcmp(key, "MAX_ALERTS") == 0) cfg->max_alerts = number;
        else if (strcmp(key, "ACTUATOR_COOLDOWN_MIN") == 0) cfg->cooldown_min = number;
        else if (strcmp(key, "ACTUATOR_COOLDOWN_MAX") == 0) cfg->cooldown_max = number;
        else if (strcmp(key, "HISTORY_FLUSH_INTERVAL") == 0) cfg->history_flush_interval = number;
        else if (strcmp(key, "SNAPSHOT_INTERVAL") == 0) cfg->snapshot_interval = number;
        else if (strcmp(key, "SENSOR_TIMEOUT") == 0) cfg->sensor_timeout = number;
        else if (strcmp(key, "READING_BUFFER_SIZE") == 0) cfg->reading_buffer_size = number;
        else {
            fprintf(stderr, "config: chave desconhecida %s\n", key);
            fclose(fp);
            return -1;
        }
    }

    fclose(fp);

    if (check_limit("TIME_UNIT_MS", cfg->time_unit_ms, 1, 60000) ||
        check_limit("MAX_KEYS", cfg->max_keys, 1, MAX_KEYS) ||
        check_limit("MAX_SENSORS", cfg->max_sensors, 1, MAX_SENSORS) ||
        check_limit("MAX_ACTUATORS", cfg->max_actuators, 1, MAX_ACTUATORS) ||
        check_limit("MAX_ENERGY_BUDGET", cfg->max_energy_budget, 1, 32) ||
        check_limit("MAX_RULES", cfg->max_rules, 1, MAX_RULES) ||
        check_limit("MAX_ALERTS", cfg->max_alerts, 1, MAX_ALERTS) ||
        check_limit("ACTUATOR_COOLDOWN_MIN", cfg->cooldown_min, 0, 100000) ||
        check_limit("ACTUATOR_COOLDOWN_MAX", cfg->cooldown_max, cfg->cooldown_min, 100000) ||
        check_limit("HISTORY_FLUSH_INTERVAL", cfg->history_flush_interval, 1, 100000) ||
        check_limit("SNAPSHOT_INTERVAL", cfg->snapshot_interval, 1, 100000) ||
        check_limit("SENSOR_TIMEOUT", cfg->sensor_timeout, 1, 100000) ||
        check_limit("READING_BUFFER_SIZE", cfg->reading_buffer_size, 1, 4096)) {
        return -1;
    }
    if (cfg->actuator_count > cfg->max_actuators) {
        fprintf(stderr, "config: ha mais atuadores do que MAX_ACTUATORS\n");
        return -1;
    }
    if (cfg->actuator_count == 0) {
        fprintf(stderr, "config: nenhum atuador definido\n");
        return -1;
    }
    return 0;
}
