/*
 * user_console.c
 * Parte do Gabriel.
 * Uso: ./user_console ID
 * Thread principal: le o teclado e escreve no COMMAND_PIPE.
 * Thread de alertas: le MQ_ALERTS e imprime sem estragar o prompt.
 * As duas escritas no ecra passam pelo screen_mutex.
 * Ctrl+C faz o mesmo que o comando exit.
 */

#include "home_iot.h"

#include <errno.h>
#include <fcntl.h>
#include <pthread.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>

static pthread_mutex_t screen_mutex = PTHREAD_MUTEX_INITIALIZER;
static volatile sig_atomic_t g_exit_requested = 0;
static pthread_t tid_alerts;
static int g_console_id = 0;
static int g_fd_cmd = -1;

static void on_sigint(int sig)
{
    (void)sig;
    g_exit_requested = 1;
}

static void on_sigusr1(int sig)
{
    (void)sig;
}

static void show_prompt(void)
{
    pthread_mutex_lock(&screen_mutex);
    printf("HomeIoT [%d]> ", g_console_id);
    fflush(stdout);
    pthread_mutex_unlock(&screen_mutex);
}

static int known_command(const char *cmd)
{
    const char *names[] = {
        "stats", "reset", "sensors", "add_rule", "list_rules", "remove_rule",
        "alerts", "ack", "actuator", "schedule", "status", "exit", NULL
    };
    int i;

    for (i = 0; names[i]; i++) {
        if (strcmp(cmd, names[i]) == 0) {
            return 1;
        }
    }
    return 0;
}

static void *alerts_thread(void *arg)
{
    iot_msg_t msg;

    (void)arg;
    while (msgrcv(g_qid_alert, &msg, MSG_PAYLOAD_SIZE, 0, IPC_NOWAIT) >= 0) {
        /* Deita fora alertas antigos que ficaram na fila. */
    }

    while (!g_exit_requested) {
        ssize_t n = msgrcv(g_qid_alert, &msg, MSG_PAYLOAD_SIZE, 0, 0);

        if (n < 0) {
            if (errno == EINTR) {
                if (g_exit_requested) {
                    break;
                }
                continue;
            }
            break;
        }
        pthread_mutex_lock(&screen_mutex);
        printf("\n*** ALERTA %s ***\n", msg.payload);
        printf("HomeIoT [%d]> ", g_console_id);
        fflush(stdout);
        pthread_mutex_unlock(&screen_mutex);
    }
    return NULL;
}

static void read_response(void)
{
    for (;;) {
        iot_msg_t msg;
        ssize_t n = msgrcv(g_qid_resp, &msg, MSG_PAYLOAD_SIZE, g_console_id, 0);

        if (n < 0) {
            if (errno == EINTR) {
                if (g_exit_requested) {
                    return;
                }
                continue;
            }
            pthread_mutex_lock(&screen_mutex);
            printf("sem resposta do simulador\n");
            pthread_mutex_unlock(&screen_mutex);
            return;
        }
        pthread_mutex_lock(&screen_mutex);
        printf("%s\n", msg.payload);
        fflush(stdout);
        pthread_mutex_unlock(&screen_mutex);
        if (!msg.more) {
            return;
        }
    }
}

static void send_command(const char *cmd, const char *args)
{
    char out[512];
    int n;

    n = snprintf(out, sizeof out, "%d#%s#%s\n", g_console_id, cmd, args ? args : "");
    if (n < 0 || n >= (int)sizeof out) {
        pthread_mutex_lock(&screen_mutex);
        printf("comando demasiado longo\n");
        pthread_mutex_unlock(&screen_mutex);
        return;
    }
    if (write(g_fd_cmd, out, (size_t)n) != n) {
        pthread_mutex_lock(&screen_mutex);
        printf("nao consegui escrever no COMMAND_PIPE\n");
        pthread_mutex_unlock(&screen_mutex);
        return;
    }
    read_response();
}

static void console_shutdown(void)
{
    g_exit_requested = 1;
    pthread_kill(tid_alerts, SIGUSR1);
    pthread_join(tid_alerts, NULL);
    if (g_fd_cmd >= 0) {
        close(g_fd_cmd);
    }
}

int main(int argc, char **argv)
{
    struct sigaction sa;
    sigset_t set;

    if (argc != 2) {
        fprintf(stderr, "uso: %s id_consola\n", argv[0]);
        return 1;
    }
    g_console_id = atoi(argv[1]);
    if (g_console_id <= 0) {
        fprintf(stderr, "id_consola tem de ser um inteiro > 0\n");
        return 1;
    }

    memset(&sa, 0, sizeof sa);
    sigemptyset(&sa.sa_mask);
    sa.sa_flags = 0;
    sa.sa_handler = on_sigint;
    if (sigaction(SIGINT, &sa, NULL) != 0) {
        perror("sigaction");
        return 1;
    }
    sa.sa_handler = on_sigusr1;
    if (sigaction(SIGUSR1, &sa, NULL) != 0) {
        perror("sigaction");
        return 1;
    }
    signal(SIGPIPE, SIG_IGN);

    if (ipc_attach_queues() != 0) {
        fprintf(stderr, "Nao foi possivel ligar ao simulador. Arranque ./home_iot primeiro.\n");
        return 1;
    }
    g_fd_cmd = open(COMMAND_PIPE_PATH, O_WRONLY);
    if (g_fd_cmd < 0) {
        perror(COMMAND_PIPE_PATH);
        return 1;
    }

    sigemptyset(&set);
    sigaddset(&set, SIGINT);
    pthread_sigmask(SIG_BLOCK, &set, NULL);
    if (pthread_create(&tid_alerts, NULL, alerts_thread, NULL) != 0) {
        fprintf(stderr, "pthread_create falhou\n");
        return 1;
    }
    pthread_sigmask(SIG_UNBLOCK, &set, NULL);

    while (!g_exit_requested) {
        char line[512];
        char cmd[32];
        char args[448];
        int n;

        show_prompt();
        if (!fgets(line, sizeof line, stdin)) {
            if (errno == EINTR && g_exit_requested) {
                break;
            }
            break;
        }
        if (g_exit_requested) {
            break;
        }
        n = (int)strlen(line);
        while (n > 0 && (line[n - 1] == '\n' || line[n - 1] == '\r')) {
            line[--n] = '\0';
        }
        if (line[0] == '\0') {
            continue;
        }
        args[0] = '\0';
        if (sscanf(line, "%31s %447[^\n]", cmd, args) < 1) {
            continue;
        }
        if (!known_command(cmd)) {
            pthread_mutex_lock(&screen_mutex);
            printf("comando desconhecido: %s\n", cmd);
            pthread_mutex_unlock(&screen_mutex);
            continue;
        }
        if (strcmp(cmd, "exit") == 0) {
            break;
        }
        send_command(cmd, args);
    }

    console_shutdown();
    return 0;
}
