#!/bin/bash
# Teste 7: Ctrl+C (SIGINT) encerra os filhos, grava o relatorio e apaga o IPC.
source "$(dirname "$0")/common.sh"

rm -f results/final_report.txt results/stats_snapshot_*.txt
start_sim || exit 1

kill -USR2 "$PID"
sleep 0.6
kill -INT "$PID"
wait "$PID" || true
PID=

if [ ! -f results/final_report.txt ]; then
    echo "Teste 7 falhou: falta results/final_report.txt" >&2
    exit 1
fi
if [ -e SENSOR_PIPE ] || [ -e COMMAND_PIPE ]; then
    echo "Teste 7 falhou: os FIFOs nao foram apagados" >&2
    exit 1
fi
uid="$(id -u)"
if [ -e "/dev/shm/sem.sem_home_energy_${uid}" ] || [ -e "/dev/shm/sem.sem_home_log_${uid}" ]; then
    echo "Teste 7 falhou: os semaforos com nome ficaram em /dev/shm" >&2
    exit 1
fi
if ! ls results/stats_snapshot_*.txt >/dev/null 2>&1; then
    echo "Teste 7 falhou: o SIGUSR2 nao gerou snapshot" >&2
    exit 1
fi
if ! grep -q "Sistema encerrado com sucesso" logs/home_iot_log.txt; then
    echo "Teste 7 falhou: o log nao confirma o encerramento" >&2
    exit 1
fi
echo "Teste 7 OK"
