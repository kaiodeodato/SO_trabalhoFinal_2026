/*
 * sync_utils.c
 * Parte do Kaio.
 * Tempo simulado e espera em semaforos sem perder EINTR.
 * current_ut() nao precisa de mutex: start_time e escrito uma vez,
 * antes dos filhos e das threads, e depois so e lido.
 */

#include "home_iot.h"

#include <errno.h>
#include <pthread.h>
#include <signal.h>
#include <string.h>
#include <time.h>

int sem_wait_retry(sem_t *sem)
{
    while (sem_wait(sem) == -1) {
        if (errno != EINTR) {
            return -1;
        }
    }
    return 0;
}

int current_ut(void)
{
    struct timespec now;
    long sec;
    long nsec;
    long ms;

    if (!g_shm1 || g_cfg.time_unit_ms <= 0) {
        return 0;
    }
    if (clock_gettime(CLOCK_MONOTONIC, &now) != 0) {
        return 0;
    }
    sec = now.tv_sec - g_shm1->start_time.tv_sec;
    nsec = now.tv_nsec - g_shm1->start_time.tv_nsec;
    if (nsec < 0) {
        sec--;
        nsec += 1000000000L;
    }
    ms = sec * 1000L + nsec / 1000000L;
    if (ms < 0) {
        ms = 0;
    }
    return (int)(ms / g_cfg.time_unit_ms);
}

void abs_realtime_after_ms(struct timespec *ts, long ms)
{
    if (ms < 0) {
        ms = 0;
    }
    clock_gettime(CLOCK_REALTIME, ts);
    ts->tv_sec += ms / 1000L;
    ts->tv_nsec += (ms % 1000L) * 1000000L;
    if (ts->tv_nsec >= 1000000000L) {
        ts->tv_sec++;
        ts->tv_nsec -= 1000000000L;
    }
}

long ms_until_ut(int target_ut)
{
    int now = current_ut();

    if (target_ut <= now) {
        return 0;
    }
    return (long)(target_ut - now) * (long)g_cfg.time_unit_ms;
}

void block_worker_signals(int also_sigusr2)
{
    sigset_t set;

    sigemptyset(&set);
    sigaddset(&set, SIGTERM);
    sigaddset(&set, SIGINT);
    sigaddset(&set, SIGUSR1);
    sigaddset(&set, SIGCHLD);
    if (also_sigusr2) {
        sigaddset(&set, SIGUSR2);
    }
    pthread_sigmask(SIG_BLOCK, &set, NULL);
}
