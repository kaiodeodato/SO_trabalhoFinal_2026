/*
 * main.c
 * Parte do Kaio: Gestor Central.
 * Cria o IPC, faz fork dos 4 processos e trata os sinais.
 * A thread leitora tira comandos do COMMAND_PIPE.
 * A thread despachante ou responde ela propria (stats, regras, ...)
 * ou encaminha actuator/schedule para MQ_COMMANDS.
 */

#include "home_iot.h"

#include <errno.h>
#include <fcntl.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <sys/wait.h>
#include <unistd.h>

#define QCAP 64

static char g_q[QCAP][512];
static int g_qh;
static int g_qt;
static int g_qn;
static pthread_mutex_t g_qmu = PTHREAD_MUTEX_INITIALIZER;
static pthread_cond_t g_qcv = PTHREAD_COND_INITIALIZER;

static int g_fd_command = -1;
static int g_ready_read = -1;
static volatile sig_atomic_t g_reader_exit = 0;
static pthread_t g_tid_reader;
static pthread_t g_tid_dispatch;

static void on_sigint(int sig)
{
    (void)sig;
    g_shutdown_requested = 1;
}

static void on_sigusr1(int sig)
{
    (void)sig;
    g_stats_requested = 1;
}

static void on_sigusr2(int sig)
{
    (void)sig;
    g_snapshot_requested = 1;
}

static void on_sigchld(int sig)
{
    (void)sig;
    g_child_died = 1;
}

static void enqueue_line(const char *line)
{
    pthread_mutex_lock(&g_qmu);
    while (g_qn == QCAP) {
        pthread_cond_wait(&g_qcv, &g_qmu);
    }
    copy_str(g_q[g_qt], sizeof g_q[g_qt], line);
    g_qt = (g_qt + 1) % QCAP;
    g_qn++;
    pthread_cond_signal(&g_qcv);
    pthread_mutex_unlock(&g_qmu);
}

static void on_cmd_line(const char *line, void *user)
{
    (void)user;
    if (g_reader_exit || line[0] == '\0') {
        return;
    }
    enqueue_line(line);
    if (strstr(line, "#shutdown#") != NULL) {
        g_reader_exit = 1;
    }
}

static void *reader_thread(void *arg)
{
    char acc[4096];
    size_t acc_len = 0;
    char tmp[1024];

    (void)arg;
    while (!g_reader_exit) {
        ssize_t n = read(g_fd_command, tmp, sizeof tmp);

        if (n < 0) {
            if (errno == EINTR) {
                continue;
            }
            break;
        }
        if (n == 0) {
            continue;
        }
        pipe_consume(acc, &acc_len, sizeof acc, tmp, (size_t)n, on_cmd_line, NULL);
    }
    return NULL;
}

static void take_line(char *dst, size_t dst_sz)
{
    pthread_mutex_lock(&g_qmu);
    while (g_qn == 0) {
        pthread_cond_wait(&g_qcv, &g_qmu);
    }
    copy_str(dst, dst_sz, g_q[g_qh]);
    g_qh = (g_qh + 1) % QCAP;
    g_qn--;
    pthread_cond_signal(&g_qcv);
    pthread_mutex_unlock(&g_qmu);
}

static int send_queue(const iot_msg_t *msg)
{
    while (msgsnd(g_qid_cmd, msg, MSG_PAYLOAD_SIZE, 0) == -1) {
        if (errno != EINTR) {
            return -1;
        }
    }
    return 0;
}

static void bump_commands(void)
{
    pthread_mutex_lock(&g_shm1->mutex);
    g_shm1->total_commands++;
    pthread_mutex_unlock(&g_shm1->mutex);
}

static void forward_actuator(int id, const char *origin, const char *args)
{
    char name[20];
    char state[16];
    int duration = 0;
    int n;
    iot_msg_t msg;

    n = sscanf(args, "%19s %15s duration: %d", name, state, &duration);
    if (n < 2) {
        ipc_send_response(id, origin, "uso: actuator NOME ON|OFF [duration: UT]\n");
        return;
    }
    memset(&msg, 0, sizeof msg);
    msg.mtype = 2;
    msg.console_id = id;
    msg.cmd_code = CMD_ACTUATOR;
    msg.param_val = (n >= 3) ? duration : 0;
    copy_str(msg.origin, sizeof msg.origin, origin);
    copy_str(msg.target, sizeof msg.target, name);
    copy_str(msg.payload, sizeof msg.payload, state);
    if (send_queue(&msg) != 0) {
        ipc_send_response(id, origin, "falha ao enviar comando de atuador\n");
    }
}

static void forward_schedule(int id, const char *origin, const char *args)
{
    char sid[20];
    char act[20];
    int at = 0;
    int dur = 0;
    iot_msg_t msg;

    if (sscanf(args, "%19s at: %d actuator: %19s duration: %d",
               sid, &at, act, &dur) != 4) {
        ipc_send_response(id, origin,
                          "uso: schedule ID at: UT actuator: NOME duration: UT\n");
        return;
    }
    memset(&msg, 0, sizeof msg);
    msg.mtype = 2;
    msg.console_id = id;
    msg.cmd_code = CMD_SCHEDULE;
    msg.param_val = at;
    copy_str(msg.origin, sizeof msg.origin, origin);
    copy_str(msg.target, sizeof msg.target, sid);
    snprintf(msg.payload, sizeof msg.payload, "%s:%d", act, dur);
    if (send_queue(&msg) != 0) {
        ipc_send_response(id, origin, "falha ao enviar agendamento\n");
    }
}

static void dispatch_line(const char *line)
{
    char buf[512];
    char cmd[32];
    char args[448];
    char origin[20];
    char out[12288];
    char *h1;
    char *h2;
    int id;

    copy_str(buf, sizeof buf, line);
    h1 = strchr(buf, '#');
    h2 = h1 ? strchr(h1 + 1, '#') : NULL;
    if (!h1 || !h2) {
        log_event(LOG_WARNING, "DISPATCH", "INVALID", line);
        return;
    }
    *h1 = '\0';
    *h2 = '\0';
    id = atoi(buf);
    copy_str(cmd, sizeof cmd, h1 + 1);
    copy_str(args, sizeof args, h2 + 1);
    if (strcmp(cmd, "shutdown") == 0) {
        return;
    }

    bump_commands();
    if (id > 0) {
        snprintf(origin, sizeof origin, "CONSOLE_%d", id);
    } else {
        snprintf(origin, sizeof origin, "SCRIPT");
    }

    out[0] = '\0';
    if (strcmp(cmd, "actuator") == 0) {
        forward_actuator(id, origin, args);
    } else if (strcmp(cmd, "schedule") == 0) {
        forward_schedule(id, origin, args);
    } else if (strcmp(cmd, "stats") == 0) {
        cmd_stats(args, out, sizeof out);
    } else if (strcmp(cmd, "reset") == 0) {
        cmd_reset(out, sizeof out);
    } else if (strcmp(cmd, "sensors") == 0) {
        cmd_sensors(out, sizeof out);
    } else if (strcmp(cmd, "status") == 0) {
        cmd_status(out, sizeof out);
    } else if (strcmp(cmd, "add_rule") == 0) {
        cmd_add_rule(args, out, sizeof out);
    } else if (strcmp(cmd, "list_rules") == 0) {
        cmd_list_rules(out, sizeof out);
    } else if (strcmp(cmd, "remove_rule") == 0) {
        cmd_remove_rule(args, out, sizeof out);
    } else if (strcmp(cmd, "alerts") == 0) {
        cmd_list_alerts(out, sizeof out);
    } else if (strcmp(cmd, "ack") == 0) {
        cmd_ack(args, out, sizeof out);
    } else {
        snprintf(out, sizeof out, "comando desconhecido: %s\n", cmd);
    }

    if (out[0] != '\0') {
        ipc_send_response(id, origin, out);
    }
}

static void *dispatch_thread(void *arg)
{
    (void)arg;
    for (;;) {
        char line[512];

        take_line(line, sizeof line);
        if (strstr(line, "#shutdown#") != NULL) {
            break;
        }
        dispatch_line(line);
    }
    return NULL;
}

static void write_pids(void)
{
    FILE *fp = fopen("logs/pids.txt", "w");

    if (!fp) {
        return;
    }
    fprintf(fp, "manager=%d\n", (int)getpid());
    fprintf(fp, "gateway=%d\n", (int)g_pid_gateway);
    fprintf(fp, "actuators=%d\n", (int)g_pid_actuators);
    fprintf(fp, "alerts=%d\n", (int)g_pid_alerts);
    fprintf(fp, "historian=%d\n", (int)g_pid_historian);
    fclose(fp);
}

static void execute_graceful_shutdown(void)
{
    const char *cmd_bye = "0#shutdown#\n";
    const char *sens_bye = "SHUTDOWN\n";
    int w;
    int i;
    pid_t order[4];

    log_event(LOG_INFO, "SYSTEM", "SHUTDOWN", "A iniciar encerramento gracioso...");

    w = open(COMMAND_PIPE_PATH, O_WRONLY);
    if (w >= 0) {
        if (write(w, cmd_bye, strlen(cmd_bye)) < 0) {
            log_event(LOG_WARNING, "SYSTEM", "SHUTDOWN", "falha na sentinela de comandos");
        }
        close(w);
    }
    pthread_join(g_tid_reader, NULL);
    pthread_join(g_tid_dispatch, NULL);
    if (g_fd_command >= 0) {
        close(g_fd_command);
        g_fd_command = -1;
    }

    w = open(SENSOR_PIPE_PATH, O_WRONLY);
    if (w >= 0) {
        if (write(w, sens_bye, strlen(sens_bye)) < 0) {
            log_event(LOG_WARNING, "SYSTEM", "SHUTDOWN", "falha na sentinela dos sensores");
        }
        close(w);
    }

    /* Sem isto, o handler de SIGCHLD pode "roubar" o waitpid e dar ECHILD. */
    signal(SIGCHLD, SIG_DFL);

    order[0] = g_pid_gateway;
    order[1] = g_pid_actuators;
    order[2] = g_pid_alerts;
    order[3] = g_pid_historian;
    for (i = 0; i < 4; i++) {
        if (order[i] <= 0) {
            continue;
        }
        if (kill(order[i], SIGTERM) == -1 && errno == ESRCH) {
            continue;
        }
        while (waitpid(order[i], NULL, 0) == -1 && errno == EINTR) {
        }
    }

    log_event(LOG_INFO, "SYSTEM", "SHUTDOWN", "Sistema encerrado com sucesso.");
    ipc_cleanup();
    exit(0);
}

static int wait_children_ready(void)
{
    int got = 0;

    while (got < 4) {
        char b;
        ssize_t n = read(g_ready_read, &b, 1);

        if (n < 0) {
            if (errno == EINTR) {
                continue;
            }
            return -1;
        }
        if (n == 0) {
            return -1;
        }
        got++;
    }
    return 0;
}

static pid_t spawn(void (*fn)(void))
{
    pid_t pid = fork();

    if (pid == 0) {
        signal(SIGINT, SIG_IGN);
        if (g_ready_read >= 0) {
            close(g_ready_read);
            g_ready_read = -1;
        }
        fn();
        _exit(0);
    }
    return pid;
}

static int install_handlers(void)
{
    struct sigaction sa;

    memset(&sa, 0, sizeof sa);
    sigemptyset(&sa.sa_mask);
    sa.sa_flags = 0;
    sa.sa_handler = on_sigint;
    if (sigaction(SIGINT, &sa, NULL) != 0) return -1;
    sa.sa_handler = on_sigusr1;
    if (sigaction(SIGUSR1, &sa, NULL) != 0) return -1;
    sa.sa_handler = on_sigusr2;
    if (sigaction(SIGUSR2, &sa, NULL) != 0) return -1;
    sa.sa_handler = on_sigchld;
    if (sigaction(SIGCHLD, &sa, NULL) != 0) return -1;
    return 0;
}

int main(int argc, char **argv)
{
    const char *cfg_path = (argc > 1) ? argv[1] : "config/config.txt";
    int ready_pipe[2];
    sigset_t blocked;
    sigset_t empty;

    mkdir("logs", 0777);
    mkdir("history", 0777);
    mkdir("results", 0777);

    if (config_load(cfg_path, &g_cfg) != 0) {
        return 1;
    }
    if (ipc_setup() != 0) {
        ipc_cleanup();
        return 1;
    }

    if (pipe(ready_pipe) != 0) {
        perror("pipe");
        ipc_cleanup();
        return 1;
    }
    g_ready_read = ready_pipe[0];
    g_ready_write_fd = ready_pipe[1];

    g_pid_gateway = spawn(run_sensor_gateway);
    g_pid_actuators = spawn(run_actuator_controller);
    g_pid_alerts = spawn(run_alerts_watcher);
    g_pid_historian = spawn(run_historian);
    if (g_pid_gateway < 0 || g_pid_actuators < 0 ||
        g_pid_alerts < 0 || g_pid_historian < 0) {
        perror("fork");
        ipc_cleanup();
        return 1;
    }

    close(g_ready_write_fd);
    g_ready_write_fd = -1;
    if (wait_children_ready() != 0) {
        fprintf(stderr, "os processos filhos nao ficaram prontos\n");
        ipc_cleanup();
        return 1;
    }
    close(g_ready_read);
    g_ready_read = -1;

    if (install_handlers() != 0) {
        perror("sigaction");
        return 1;
    }

    sigemptyset(&blocked);
    sigaddset(&blocked, SIGINT);
    sigaddset(&blocked, SIGUSR1);
    sigaddset(&blocked, SIGUSR2);
    sigaddset(&blocked, SIGCHLD);
    pthread_sigmask(SIG_BLOCK, &blocked, NULL);
    signal(SIGPIPE, SIG_IGN);

    g_fd_command = open(COMMAND_PIPE_PATH, O_RDWR);
    if (g_fd_command < 0) {
        perror(COMMAND_PIPE_PATH);
        ipc_cleanup();
        return 1;
    }
    if (pthread_create(&g_tid_reader, NULL, reader_thread, NULL) != 0 ||
        pthread_create(&g_tid_dispatch, NULL, dispatch_thread, NULL) != 0) {
        fprintf(stderr, "pthread_create falhou\n");
        ipc_cleanup();
        return 1;
    }

    write_pids();
    log_event(LOG_INFO, "SYSTEM", "READY", "Simulador pronto");

    sigemptyset(&empty);
    while (!g_shutdown_requested) {
        sigsuspend(&empty);
        if (g_stats_requested) {
            char text[256];
            g_stats_requested = 0;
            report_summary(text, sizeof text);
            fputs(text, stdout);
            fflush(stdout);
        }
        if (g_snapshot_requested) {
            g_snapshot_requested = 0;
            if (g_pid_historian > 0) {
                kill(g_pid_historian, SIGUSR2);
            }
        }
        if (g_child_died) {
            int status;
            pid_t p;
            g_child_died = 0;
            while ((p = waitpid(-1, &status, WNOHANG)) > 0) {
                char line[80];
                snprintf(line, sizeof line, "filho %d terminou de forma inesperada", (int)p);
                log_event(LOG_ERROR, "SYSTEM", "CHILD", line);
                g_shutdown_requested = 1;
            }
        }
    }

    execute_graceful_shutdown();
    return 0;
}
