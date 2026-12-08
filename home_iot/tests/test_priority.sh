#!/bin/bash
# Teste 2: a acao automatica (mtype 1) passa a frente dos pedidos manuais
# que ainda estavam na fila (mtype 2).
# O controlador e parado com SIGSTOP so para os pedidos manuais
# ficarem na fila, como pede o enunciado. Sem isso o controlador
# e tao rapido que esvazia a fila antes do alarme entrar.
source "$(dirname "$0")/common.sh"
trap stop_sim EXIT

start_sim || exit 1
sleep 0.3
printf '%s\n' '0#add_rule#R1 key: SMOKE_COZ min: 0 max: 10 severity: 1 action: ALARME:ON:100' > COMMAND_PIPE
sleep 0.4

apid="$(grep '^actuators=' logs/pids.txt | cut -d= -f2)"
if [ -z "$apid" ]; then
    echo "Teste 2 falhou: pid do controlador em falta" >&2
    exit 1
fi

kill -STOP "$apid"
i=1
while [ "$i" -le 8 ]; do
    printf '%s\n' '0#actuator#VENTILACAO ON duration: 5' > COMMAND_PIPE
    i=$((i + 1))
done
printf '%s\n' 'COZ_F1#SMOKE_COZ#80' > SENSOR_PIPE

# O controlador continua parado ate o pedido mtype 1 estar mesmo na fila.
# ALERT_SENT so prova que o aviso saiu. AUTO_REQ prova o msgsnd do atuador.
ok=0
i=0
while [ "$i" -lt 50 ]; do
    if grep -q "AUTO_REQ" logs/home_iot_log.txt; then
        ok=1
        break
    fi
    i=$((i + 1))
    sleep 0.1
done
if [ "$ok" -ne 1 ]; then
    echo "Teste 2 falhou: o pedido prioritario nao entrou na fila" >&2
    grep -E "ALARME|VENTILACAO|ALERT|AUTO_REQ" logs/home_iot_log.txt >&2 || true
    exit 1
fi

kill -CONT "$apid"
sleep 1

if ! awk '
    /ALARME ligado/ && !alarm { alarm = NR }
    /VENTILACAO ligado/ && !vent { vent = NR }
    END {
        if (!alarm) exit 1
        if (vent && alarm > vent) exit 1
        exit 0
    }
' logs/home_iot_log.txt; then
    echo "Teste 2 falhou. O ALARME devia ser tratado antes da VENTILACAO que estava na fila." >&2
    grep -E "ALARME|VENTILACAO|ALERT" logs/home_iot_log.txt >&2 || true
    exit 1
fi
echo "Teste 2 OK"
