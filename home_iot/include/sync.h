#ifndef SYNC_H
#define SYNC_H

#include <semaphore.h>
#include <time.h>

/*
 * Semaforos com nome (energia e log) e ajudas de tempo simulado.
 * O tempo simulado (ut) vem do relogio monotonico guardado na SHM1.
 */

extern sem_t *g_sem_energy;
extern sem_t *g_sem_log;
extern char g_sem_energy_name[64];
extern char g_sem_log_name[64];

int sem_wait_retry(sem_t *sem);
int current_ut(void);
void abs_realtime_after_ms(struct timespec *ts, long ms);
long ms_until_ut(int target_ut);

/* Bloqueia sinais nas threads trabalhadoras para eles irem a thread principal. */
void block_worker_signals(int also_sigusr2);

#endif
