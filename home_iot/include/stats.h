#ifndef STATS_H
#define STATS_H

#include <stddef.h>

/*
 * Consultas da telemetria (comandos stats, reset, sensors)
 * e texto dos relatorios do Historiador.
 * Quem implementa: Afondo, em stats_manager.c.
 *
 * telemetry_refresh_online_locked so pode ser chamada
 * com o mutex da SHM3 ja adquirido.
 */

void cmd_stats(const char *args, char *out, size_t out_sz);
void cmd_reset(char *out, size_t out_sz);
void cmd_sensors(char *out, size_t out_sz);
void telemetry_refresh_online_locked(void);
void report_summary(char *out, size_t out_sz);
int report_write_snapshot(void);
int report_write_final(void);

#endif
