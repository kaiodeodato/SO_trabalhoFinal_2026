#!/bin/bash
# Teste 4: regra de fumo, alerta na consola e ALARME automatico.
source "$(dirname "$0")/common.sh"
trap stop_sim EXIT

start_sim || exit 1
printf '%s\n' '0#add_rule#R1 key: SMOKE_COZ min: 0 max: 10 severity: 1 action: ALARME:ON:100' > COMMAND_PIPE
sleep 0.3

(sleep 3; printf 'exit\n') | ./user_console 1 > logs/test_alerts_console.txt 2>&1 &
cpid=$!
sleep 0.5
printf '%s\n' 'COZ_F1#SMOKE_COZ#80' > SENSOR_PIPE
wait "$cpid" || true

if ! grep -q "ALERTA" logs/test_alerts_console.txt; then
    echo "Teste 4 falhou: a consola nao mostrou o alerta." >&2
    cat logs/test_alerts_console.txt >&2 || true
    exit 1
fi
if ! grep -q "ALARME ligado" logs/home_iot_log.txt; then
    echo "Teste 4 falhou: o ALARME nao foi ligado." >&2
    exit 1
fi
echo "Teste 4 OK"
