#ifndef IPC_H
#define IPC_H

#include "config.h"

#include <pthread.h>
#include <sys/ipc.h>
#include <sys/msg.h>
#include <time.h>

/*
 * Estruturas de IPC do enunciado (seccoes 5.1 e 5.2).
 * Nomes dos FIFOs e chaves ftok sao relativos a raiz do projeto.
 * O simulador, a consola, os sensores e os testes correm nessa pasta.
 */

#define SENSOR_PIPE_PATH "SENSOR_PIPE"
#define COMMAND_PIPE_PATH "COMMAND_PIPE"
#define FTOK_PATH "config/config.txt"

#define CMD_ACTUATOR 1
#define CMD_SCHEDULE 2
#define CMD_SHUTDOWN 99

#define ACT_OFF 0
#define ACT_ON 1
#define ACT_COOLDOWN 2

#define ALERT_ACTIVE 0
#define ALERT_ACKED 1
#define ALERT_RESOLVED 2

typedef struct {
    long mtype;
    int console_id;
    int cmd_code;
    char origin[20];
    char target[20];
    int param_val;
    char payload[256];
    int more;
} iot_msg_t;

#define MSG_PAYLOAD_SIZE (sizeof(iot_msg_t) - sizeof(long))

typedef struct {
    pthread_mutex_t mutex;
    int total_readings;
    int total_commands;
    int total_alerts;
    int total_actuator_starts;
    struct timespec start_time;
    int simulation_time_units;
} global_stats_shm_t;

typedef struct {
    char id[20];
    int is_high_power;
    int status;
    int on_until_ut;
    int cooldown_until_ut;
    pthread_mutex_t mutex;
} actuator_shm_entry_t;

typedef struct {
    actuator_shm_entry_t actuators[MAX_ACTUATORS];
    int total_actuators;
    int active_high_power_count;
    pthread_mutex_t global_mutex;
} actuator_shm_t;

typedef struct {
    char key[32];
    int last_value;
    int min_value;
    int max_value;
    double avg_value;
    int sample_count;
} key_telemetry_t;

typedef struct {
    char sensor_id[32];
    int online;
    int last_seen_ut;
    int total_readings;
} sensor_entry_t;

/*
 * Anel de leituras para o Historiador gravar history/{CHAVE}.csv.
 * O enunciado pede uma linha por leitura. As medias continuam em keys[].
 * 1024 posicoes chegam para os testes sem complicar a estrutura.
 */
#define HISTORY_RING_SIZE 1024

typedef struct {
    int timestamp_ut;
    char sensor_id[32];
    char key[32];
    int value;
} history_item_t;

typedef struct {
    key_telemetry_t keys[MAX_KEYS];
    int total_keys;
    sensor_entry_t sensors[MAX_SENSORS];
    int total_sensors;
    pthread_mutex_t mutex;
    pthread_cond_t cond_update;
    unsigned long update_seq;
    history_item_t history[HISTORY_RING_SIZE];
    int history_write;
    int history_read;
    int history_count;
} telemetry_shm_t;

typedef struct {
    char rule_id[16];
    char key[32];
    int min_limit;
    int max_limit;
    int severity;
    char auto_actuator[20];
    int auto_action_on;
    int auto_action_duration;
    int is_active_alert;
} alert_rule_entry_t;

typedef struct {
    char alert_id[16];
    char rule_id[16];
    int value;
    int timestamp_ut;
    int state;
} alert_entry_t;

typedef struct {
    alert_rule_entry_t rules[MAX_RULES];
    int total_rules;
    alert_entry_t alerts[MAX_ALERTS];
    int total_alerts;
    int next_alert_seq;
    pthread_mutex_t mutex;
} alerts_shm_t;

extern int g_qid_cmd;
extern int g_qid_alert;
extern int g_qid_resp;

extern int g_shmid1;
extern int g_shmid2;
extern int g_shmid3;
extern int g_shmid4;

extern global_stats_shm_t *g_shm1;
extern actuator_shm_t *g_shm2;
extern telemetry_shm_t *g_shm3;
extern alerts_shm_t *g_shm4;

int ipc_setup(void);
void ipc_cleanup(void);
int ipc_attach_queues(void);
void ipc_send_response(int console_id, const char *origin, const char *text);

/* Parte uma leitura de pipe em linhas. Usado pelo gestor e pelo gateway. */
typedef void (*pipe_line_fn)(const char *line, void *user);
void pipe_consume(char *acc, size_t *acc_len, size_t acc_cap,
                  const char *data, size_t n,
                  pipe_line_fn fn, void *user);

#endif
