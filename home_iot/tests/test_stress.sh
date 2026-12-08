#!/bin/bash
# Teste 6: 10 sensores ao mesmo tempo e buffer pequeno (4 posicoes).
# Nenhuma leitura valida se pode perder: total_leituras == soma_amostras.
source "$(dirname "$0")/common.sh"
trap 'stop_sim; for p in $sensor_pids; do kill -INT "$p" 2>/dev/null || true; done' EXIT

sensor_pids=""
start_sim tests/config_stress.txt || exit 1

i=1
while [ "$i" -le 10 ]; do
    ./sensor "S$i" 30 "K$i" 1 5 &
    sensor_pids="$sensor_pids $!"
    i=$((i + 1))
done

sleep 2
for p in $sensor_pids; do
    kill -INT "$p" 2>/dev/null || true
done
for p in $sensor_pids; do
    wait "$p" 2>/dev/null || true
done
sensor_pids=""
sleep 1

printf '%s\n' '0#stats#ALL' > COMMAND_PIPE
sleep 0.6

total="$(grep 'total_leituras=' logs/home_iot_log.txt | tail -1 | sed 's/.*total_leituras=//' | sed 's/[^0-9].*//')"
soma="$(grep 'soma_amostras=' logs/home_iot_log.txt | tail -1 | sed 's/.*soma_amostras=//' | sed 's/[^0-9].*//')"

if [ -z "$total" ] || [ -z "$soma" ] || [ "$total" -le 0 ] || [ "$total" != "$soma" ]; then
    echo "Teste 6 falhou: total_leituras=$total soma_amostras=$soma" >&2
    exit 1
fi
echo "Teste 6 OK (leituras=$total)"
