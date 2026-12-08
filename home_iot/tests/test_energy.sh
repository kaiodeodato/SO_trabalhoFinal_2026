#!/bin/bash
# Teste 3: orcamento de 2 atuadores de alta potencia e cooldown.
# 40 ut * 200 ms = 8 s. O cooldown vai ate 20 ut (4 s).
source "$(dirname "$0")/common.sh"
trap stop_sim EXIT

start_sim || exit 1

printf '%s\n' '0#actuator#AQUECEDOR ON duration: 40' > COMMAND_PIPE
printf '%s\n' '0#actuator#AR_CONDICIONADO ON duration: 40' > COMMAND_PIPE
printf '%s\n' '0#actuator#FORNO ON duration: 40' > COMMAND_PIPE

found=0
i=0
while [ "$i" -lt 20 ]; do
    if grep -q "orçamento esgotado" logs/home_iot_log.txt; then
        found=1
        break
    fi
    i=$((i + 1))
    sleep 0.25
done
if [ "$found" -ne 1 ]; then
    echo "Teste 3 falhou: o FORNO devia ser rejeitado por orcamento." >&2
    exit 1
fi

found=0
i=0
while [ "$i" -lt 80 ]; do
    if grep -q "AQUECEDOR desligado -> em arrefecimento" logs/home_iot_log.txt; then
        found=1
        break
    fi
    i=$((i + 1))
    sleep 0.25
done
if [ "$found" -ne 1 ]; then
    echo "Teste 3 falhou: o AQUECEDOR nao entrou em cooldown." >&2
    exit 1
fi

printf '%s\n' '0#actuator#AQUECEDOR ON duration: 10' > COMMAND_PIPE
sleep 0.6
if ! grep -q "atuador ocupado" logs/home_iot_log.txt; then
    echo "Teste 3 falhou: ligar durante o cooldown devia dar atuador ocupado." >&2
    exit 1
fi

found=0
i=0
while [ "$i" -lt 40 ]; do
    if grep -q "AQUECEDOR livre para nova ativação" logs/home_iot_log.txt; then
        found=1
        break
    fi
    i=$((i + 1))
    sleep 0.25
done
if [ "$found" -ne 1 ]; then
    echo "Teste 3 falhou: o AQUECEDOR nao ficou livre depois do cooldown." >&2
    exit 1
fi

printf '%s\n' '0#actuator#AQUECEDOR ON duration: 5' > COMMAND_PIPE
sleep 0.6
count="$(grep -c "AQUECEDOR ligado" logs/home_iot_log.txt || true)"
if [ "${count:-0}" -lt 2 ]; then
    echo "Teste 3 falhou: depois do cooldown o AQUECEDOR devia voltar a ligar." >&2
    exit 1
fi
echo "Teste 3 OK"
