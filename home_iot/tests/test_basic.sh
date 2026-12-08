#!/bin/bash
# Teste 1: uma leitura e o comando stats na consola.
source "$(dirname "$0")/common.sh"
trap stop_sim EXIT

start_sim || exit 1
echo "SALA_T1#TEMP_SALA#22" > SENSOR_PIPE

ok=0
i=0
while [ "$i" -lt 20 ]; do
    printf 'stats TEMP_SALA\nexit\n' | ./user_console 1 > logs/test_basic_console.txt 2>&1 || true
    if grep -q "min=22" logs/test_basic_console.txt && grep -q "contagem=1" logs/test_basic_console.txt; then
        ok=1
        break
    fi
    i=$((i + 1))
    sleep 0.3
done

if [ "$ok" -ne 1 ]; then
    echo "Teste 1 falhou. Saida da consola:" >&2
    cat logs/test_basic_console.txt >&2 || true
    exit 1
fi
echo "Teste 1 OK"
