# Home IoT

Simulador de uma casa com sensores, atuadores e alertas.
Trabalho de Sistemas Operativos. O programa corre em Linux (na escola, ou no WSL do Windows).

A divisao do grupo esta no ficheiro `DIVISAO_DO_GRUPO.md`, na pasta acima desta.

## Compilar

Na pasta `home_iot`:

```bash
make
```

Isto cria tres programas: `home_iot`, `sensor` e `user_console`.

## Correr

Num terminal, na pasta `home_iot`:

```bash
./home_iot config/config.txt
```

Noutro terminal, ainda na mesma pasta:

```bash
./sensor SALA_T1 500 TEMP_SALA 18 28
./user_console 1
```

No prompt `HomeIoT [1]>` podes escrever, por exemplo:

```text
stats TEMP_SALA
sensors
status ALL
actuator AQUECEDOR ON duration: 50
add_rule R1 key: SMOKE_COZ min: 0 max: 10 severity: 1 action: ALARME:ON:100
alerts
exit
```

Ctrl+C no simulador encerra tudo e apaga os pipes, as filas e a memoria partilhada.
Ctrl+C na consola so fecha a consola.

## Testes

```bash
make test
```

Os sete testes do enunciado estao em `tests/test_*.sh`.
O teste da energia e o do agendamento demoram cerca de meio minuto, porque 1 ut = 200 ms.

## Sinais uteis (com o simulador a correr)

- `kill -USR1 <pid>` mostra um resumo no ecra
- `kill -USR2 <pid>` pede um snapshot ao historiador
- `kill -INT <pid>` encerra

O pid do gestor fica em `logs/pids.txt`.
