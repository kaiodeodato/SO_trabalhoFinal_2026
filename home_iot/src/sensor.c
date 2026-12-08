/*
 * sensor.c
 * Parte do Afondo.
 * Uso: ./sensor ID INTERVALO_MS CHAVE MIN MAX
 * Exemplo: ./sensor SALA_T1 500 TEMP_SALA 18 28
 * Cada leitura e um unico write(), mais pequeno que PIPE_BUF,
 * por isso nao se mistura com a de outro sensor.
 */

#include "ipc.h"

#include <errno.h>
#include <fcntl.h>
#include <signal.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>
#include <unistd.h>

static volatile sig_atomic_t g_exit_sensor = 0;

static void on_sigint(int sig)
{
    (void)sig;
    g_exit_sensor = 1;
}

static void usage(const char *argv0)
{
    fprintf(stderr, "uso: %s id_sensor intervalo_ms chave min max\n", argv0);
}

int main(int argc, char **argv)
{
    const char *id;
    const char *key;
    int interval;
    int min_v;
    int max_v;
    int fd;
    struct sigaction sa;
    unsigned seed;

    if (argc != 6) {
        usage(argv[0]);
        return 1;
    }
    id = argv[1];
    interval = atoi(argv[2]);
    key = argv[3];
    min_v = atoi(argv[4]);
    max_v = atoi(argv[5]);
    if (interval <= 0 || min_v > max_v || id[0] == '\0' || key[0] == '\0') {
        usage(argv[0]);
        return 1;
    }

    memset(&sa, 0, sizeof sa);
    sigemptyset(&sa.sa_mask);
    sa.sa_flags = 0;
    sa.sa_handler = on_sigint;
    sigaction(SIGINT, &sa, NULL);
    signal(SIGPIPE, SIG_IGN);

    fd = open(SENSOR_PIPE_PATH, O_WRONLY);
    if (fd < 0) {
        perror(SENSOR_PIPE_PATH);
        return 1;
    }

    seed = (unsigned)time(NULL) ^ (unsigned)getpid();
    while (!g_exit_sensor) {
        int span = max_v - min_v + 1;
        int value = min_v + (int)(rand_r(&seed) % (unsigned)span);
        char buf[128];
        int n;
        struct timespec ts;

        n = snprintf(buf, sizeof buf, "%s#%s#%d\n", id, key, value);
        if (n < 0 || n >= (int)sizeof buf) {
            break;
        }
        if (write(fd, buf, (size_t)n) != n) {
            if (errno == EPIPE || errno == EINTR) {
                break;
            }
            perror("write");
            break;
        }
        ts.tv_sec = interval / 1000;
        ts.tv_nsec = (long)(interval % 1000) * 1000000L;
        while (nanosleep(&ts, &ts) == -1 && errno == EINTR) {
            if (g_exit_sensor) {
                break;
            }
        }
    }

    close(fd);
    return 0;
}
