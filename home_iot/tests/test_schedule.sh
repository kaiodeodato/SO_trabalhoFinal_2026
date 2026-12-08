#!/bin/bash
# Teste 5: o agendamento so dispara quando o tempo simulado chega a 50 ut.
# Com TIME_UNIT_MS=200, 50 ut sao 10 segundos desde o arranque.
source "$(dirname "$0")/common.sh"
trap stop_sim EXIT

start_sim || exit 1
printf '%s\n' '0#schedule#S1 at: 50 actuator: ILUMINACAO duration: 20' > COMMAND_PIPE
sleep 2

if grep -q "ILUMINACAO ligado" logs/home_iot_log.txt; then
    echo "Teste 5 falhou: a ILUMINACAO ligou cedo demais." >&2
    exit 1
fi

sleep 10
if ! grep -q "ILUMINACAO ligado" logs/home_iot_log.txt; then
    echo "Teste 5 falhou: a ILUMINACAO nao ligou ao fim de 50 ut." >&2
    grep SCHEDULE logs/home_iot_log.txt >&2 || true
    exit 1
fi
echo "Teste 5 OK"
