#!/bin/bash
# Funcoes partilhadas pelos testes. Correr sempre a partir da raiz home_iot/.

ROOT="$(cd "$(dirname "${BASH_SOURCE[0]}")/.." && pwd)"
cd "$ROOT" || exit 1

wait_ready() {
    i=0
    while [ "$i" -lt 50 ]; do
        if grep -q "Simulador pronto" logs/home_iot_log.txt 2>/dev/null; then
            return 0
        fi
        i=$((i + 1))
        sleep 0.2
    done
    echo "timeout: o simulador nao arrancou" >&2
    return 1
}

start_sim() {
    cfg="${1:-config/config.txt}"
    rm -f logs/home_iot_log.txt logs/sim_stdout.txt
    ./home_iot "$cfg" > logs/sim_stdout.txt 2>&1 &
    PID=$!
    if ! wait_ready; then
        echo "---- stdout do simulador ----" >&2
        cat logs/sim_stdout.txt >&2 || true
        kill -INT "$PID" 2>/dev/null || true
        wait "$PID" 2>/dev/null || true
        PID=
        return 1
    fi
}

stop_sim() {
    if [ -n "${PID:-}" ]; then
        kill -INT "$PID" 2>/dev/null || true
        wait "$PID" 2>/dev/null || true
        PID=
    fi
}
