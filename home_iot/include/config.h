#ifndef CONFIG_H
#define CONFIG_H

/*
 * Limites de compilacao (tamanho dos arrays na memoria partilhada).
 * Os valores do config.txt podem ser menores, nunca maiores.
 * Ver enunciado, seccoes 3.9 e 5.2.
 */

#define MAX_KEYS 50
#define MAX_SENSORS 20
#define MAX_ACTUATORS 10
#define MAX_RULES 30
#define MAX_ALERTS 100
#define MAX_ACTUATOR_NAME 20

typedef struct {
    int time_unit_ms;
    int max_keys;
    int max_sensors;
    int max_actuators;
    int max_energy_budget;
    int max_rules;
    int max_alerts;
    int cooldown_min;
    int cooldown_max;
    int history_flush_interval;
    int snapshot_interval;
    int sensor_timeout;
    int reading_buffer_size;
    int actuator_count;
    char actuator_name[MAX_ACTUATORS][MAX_ACTUATOR_NAME];
    int actuator_high[MAX_ACTUATORS];
} app_config_t;

/* Definida em ipc_utils.c. O parser preenche-a antes do fork. */
extern app_config_t g_cfg;

int config_load(const char *path, app_config_t *cfg);

#endif
