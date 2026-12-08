#ifndef HOME_IOT_H
#define HOME_IOT_H

/*
 * Contrato comum do simulador.
 * Os prototipos dos comandos sao estaveis: cada colega implementa
 * o corpo no ficheiro da sua parte, o gestor apenas chama.
 */

#include "config.h"
#include "ipc.h"
#include "log.h"
#include "stats.h"
#include "sync.h"

#include <signal.h>
#include <sys/types.h>

extern volatile sig_atomic_t g_shutdown_requested;
extern volatile sig_atomic_t g_stats_requested;
extern volatile sig_atomic_t g_snapshot_requested;
extern volatile sig_atomic_t g_child_died;
extern volatile sig_atomic_t g_stop;

extern pid_t g_pid_gateway;
extern pid_t g_pid_actuators;
extern pid_t g_pid_alerts;
extern pid_t g_pid_historian;

extern int g_ready_write_fd;

void notify_ready(void);

void run_sensor_gateway(void);
void run_actuator_controller(void);
void run_alerts_watcher(void);
void run_historian(void);

void cmd_status(char *out, size_t out_sz);
void cmd_add_rule(const char *args, char *out, size_t out_sz);
void cmd_list_rules(char *out, size_t out_sz);
void cmd_remove_rule(const char *args, char *out, size_t out_sz);
void cmd_list_alerts(char *out, size_t out_sz);
void cmd_ack(const char *args, char *out, size_t out_sz);

#endif
