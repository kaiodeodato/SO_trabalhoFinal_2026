# Divisao do grupo

O enunciado tem um Gestor Central e quatro processos especializados, mais a consola.
Somos quatro, por isso o projeto fica em quatro partes. Cada pessoa e dona dos ficheiros da sua parte.
Os outros podem ler esses ficheiros para perceber o sistema, mas nao os mudam sem falar com o dono.

O codigo esta na pasta `home_iot/`.
Compila em Linux (ou WSL). No Windows nativo nao compila, porque usa `fork`, pipes e memoria partilhada.

| Pessoa | Parte | O que defende | Cotação direta |
| --- | --- | --- | --- |
| Kaio | Gestor Central | Arranque, IPC, sinais e encerramento | 4,0 (gestor 2,0 + sinais 2,0) |
| Afondo | Sensores | Leituras, buffer produtor-consumidor e estatísticas | 2,0 do gateway + o núcleo dos 3,0 de sincronização |
| Martim | Atuadores e histórico | Energia, cooldown, agendamento, CSV e relatório | 4,5 (atuadores 2,5 + historiador 2,0) |
| Gabriel | Alertas e consola | Regras, notificações e o menu | 4,5 (alertas 2,5 + consola 2,0) |

A sincronização (3,0), os erros (1,0) e os testes (1,0) são dos quatro. Cada um explica a fatia que escreveu: o Afondo o buffer, o Martim o semáforo de energia, o Gabriel a variável de condição, o Kaio os mutex partilhados.

Em linhas de código da lógica, fica aproximadamente: Kaio 1160, Martim 780, Afondo 690, Gabriel 680. O Kaio tem mais linhas porque o gestor cria filas, memória, pipes e semáforos pela receita do enunciado. Essa parte é longa e repetitiva. A lógica difícil fica repartida pelos quatro.

Antes de mexer no codigo, le so a tua parte e a seccao "Contrato" no fim deste ficheiro.

## Como o grupo trabalha

1. O Kaio e o primeiro a ter os `.h` estaveis. Os outros incluem esses headers, nao inventam estruturas novas.
2. Depois o Afondo, o Martim e o Gabriel podem trabalhar ao mesmo tempo.
3. Cada um corre o teste da sua parte antes de dizer que esta pronto.
4. No fim, na pasta `home_iot`, o grupo corre `make test`.

Comandos, sempre dentro de `home_iot`:

```bash
make
make test
```

## Kaio: Gestor Central

O que esta parte faz: e o processo pai. Le o `config.txt`, cria filas, memoria partilhada, pipes e semaforos, e faz `fork` dos outros quatro. Uma thread le o `COMMAND_PIPE`. Outra thread executa os comandos simples (stats, regras, sensores) ou manda os de atuador para a fila. Tambem trata de `SIGINT`, `SIGUSR1`, `SIGUSR2` e `SIGCHLD`, e no fim apaga o IPC.

Conceitos da cadeira: processos (`fork`, `waitpid`), sinais, pipes com nome, filas de mensagens, memoria partilhada, semaforos com nome.

Ficheiros teus:

- `include/config.h`
- `include/home_iot.h`
- `include/ipc.h`
- `include/sync.h`
- `include/log.h`
- `src/main.c`
- `src/config_parser.c`
- `src/ipc_utils.c`
- `src/sync_utils.c`
- `src/log_manager.c`
- `config/config.txt`
- `Makefile`
- `tests/test_shutdown.sh`

Como rever a tua parte:

- O `fork` dos quatro filhos acontece antes de criares threads no pai.
- Os filhos ignoram `SIGINT`. So o pai trata o Ctrl+C.
- O handler do sinal so poe uma flag. O encerramento corre no ciclo normal, nao dentro do handler.
- No fim existem `results/final_report.txt` e ja nao existem `SENSOR_PIPE`, `COMMAND_PIPE` nem os semaforos `sem_home_*`.
- Os mutex da memoria partilhada sao criados com `PTHREAD_PROCESS_SHARED`.

Como testar: `bash tests/test_shutdown.sh`

O que dizer na defesa: o pai cria os recursos, lanca os filhos e e o unico que decide quando o sistema morre.

## Afondo: Sensores

O que esta parte faz: o Sensor Gateway le o `SENSOR_PIPE`. A thread de leitura e a produtora. A thread de atualizacao e a consumidora. Entre elas ha um buffer circular com `sem_slots` e `sem_items`. A consumidora atualiza min, max e media na SHM3 e acorda o monitor de alertas com `pthread_cond_broadcast`. O programa `sensor` so gera numeros e escreve no pipe. As funcoes de consulta (`stats`, `reset`, `sensors`) e o texto dos relatorios estao em `stats_manager.c`. Quem decide o momento de gravar o CSV e o relatorio e o Martim, no `historian.c`.

Conceitos da cadeira: threads, problema produtor-consumidor, semaforos sem nome, memoria partilhada.

Ficheiros teus:

- `src/sensor_gateway.c`
- `src/sensor.c`
- `src/stats_manager.c`
- `include/stats.h`
- `tests/test_basic.sh`
- `tests/test_stress.sh`
- `tests/config_stress.txt`
- `tests/commands_basic.txt`

Como rever a tua parte:

- `sem_wait` acontece antes de pegar no mutex do buffer. Se for ao contrario, ha deadlock.
- Uma leitura invalida e ignorada e escrita no log. Nao parte o processo.
- A linha `SHUTDOWN` faz as duas threads sairem. Nao se usa `pthread_cancel`.
- `total_leituras` da SHM1 e a soma das amostras da SHM3 batem certo.
- O texto do snapshot e montado sem ficar com o mutex na mao durante o `fprintf`.

Como testar:

```bash
bash tests/test_basic.sh
bash tests/test_stress.sh
```

O que dizer na defesa: as leituras entram por um pipe, passam num buffer limitado e so depois mexem na memoria partilhada.

## Martim: Atuadores e historico

O que esta parte faz: o controlador le `MQ_COMMANDS` com `msgrcv` e tipo `-2`. Assim um pedido automatico (mtype 1) sai da fila antes de um pedido manual (mtype 2). Atuador de alta potencia so liga se `sem_trywait` no semaforo de energia conseguir. Se nao houver orcamento, a resposta e "orçamento esgotado" e a thread nao fica bloqueada. Depois de desligar, o atuador fica em cooldown (10 a 20 ut) e so depois volta a OFF. O `schedule` espera ate ao ut pedido e so ai liga. O Historiador, de X em X unidades de tempo, grava `history/{CHAVE}.csv` e um snapshot. No `SIGUSR2` grava ja. No `SIGTERM` grava `results/final_report.txt`. O texto desses ficheiros e a funcao do Afondo em `stats_manager.c`. O Martim so decide quando ela e chamada.

Conceitos da cadeira: filas de mensagens com prioridade, semaforo contador, threads de temporizacao, exclusao mutua na SHM2, ficheiros.

Ficheiros teus:

- `src/actuator_ctrl.c`
- `src/historian.c`
- `tests/test_energy.sh`
- `tests/test_priority.sh`
- `tests/test_schedule.sh`
- `tests/commands_energy.txt`
- `tests/commands_priority.txt`
- `tests/commands_schedule.txt`

Como rever a tua parte:

- Alta potencia: `sem_trywait`. Se der `EAGAIN`, rejeitar logo.
- ON com o atuador ja em ON ou em COOLDOWN: "atuador ocupado".
- Agendamento no passado: "instante inválido".
- Ao passar de ON para COOLDOWN, devolver a unidade de energia com `sem_post`.
- No SIGTERM a thread de pedidos acorda com uma mensagem `CMD_SHUTDOWN`, nao com `pthread_cancel`.
- A resposta ao utilizador sai por `MQ_RESPONSES` quando o id da consola e maior que 0. Com id 0 so vai para o log.
- O CSV fica em `history/CHAVE.csv` com as colunas `timestamp_ut,sensor_id,valor`.
- O Historiador espera com `pthread_cond_timedwait`, nao com um ciclo de `sleep`.

Como testar:

```bash
bash tests/test_energy.sh
bash tests/test_priority.sh
bash tests/test_schedule.sh
```

O que dizer na defesa: a fila tem prioridade, a energia e um semaforo contador, o tempo do atuador e simulado em ut, e o historiador grava o estado sem segurar o mutex durante a escrita.

## Gabriel: Alertas e consola

O que esta parte faz: o monitor espera na variavel de condicao `cond_update`. Quando um valor sai do intervalo de uma regra, cria um alerta `AL_001`, `AL_002`, ... e manda o texto para `MQ_ALERTS` com `IPC_NOWAIT` (se a fila estiver cheia, descarta e regista no log). Se a regra tiver acao, pede o atuador com mtype 1. Quando o valor volta ao normal, o alerta fica `RESOLVED`. A consola tem duas threads: uma le o teclado, outra imprime alertas. As duas usam `screen_mutex` para o texto nao se misturar. Ctrl+C na consola equivale a `exit`.

Conceitos da cadeira: variavel de condicao entre processos, fila de mensagens, threads na consola, `sigaction` sem `SA_RESTART`.

Ficheiros teus:

- `src/alerts_watcher.c`
- `src/user_console.c`
- `tests/test_alerts.sh`
- `tests/commands_alerts.txt`
- `README.md`

Como rever a tua parte:

- A thread avaliadora dorme em `pthread_cond_wait`. Nao ha ciclo com `sleep` a olhar para os valores.
- Enquanto a regra continua violada, nao nasce outro alerta.
- `msgsnd` dos alertas usa `IPC_NOWAIT`.
- A acao automatica vai para `MQ_COMMANDS` com `mtype = 1`.
- Na consola, o `SIGINT` so muda uma flag. Para acordar a thread dos alertas usa-se `pthread_kill` com `SIGUSR1`.
- Tudo o que se escreve no ecra passa por `screen_mutex`.

Como testar: `bash tests/test_alerts.sh`

O que dizer na defesa: o monitor reage quando o gateway avisa, e a consola recebe esse aviso noutra thread sem estragar o prompt.

## Contrato entre as partes

Estes pontos sao de todos. Se alguém precisa de os mudar, fala com o Kaio, porque os headers sao dele.

- Comando no `COMMAND_PIPE`: `id#comando#argumentos` e termina com `\n`. O id `0` e o dos scripts: executa e escreve no log, nao responde na fila.
- Leitura no `SENSOR_PIPE`: `id#chave#valor` e termina com `\n`.
- Ordem dos mutex da memoria partilhada, quando for preciso mais do que um: SHM1, depois SHM2, depois SHM3, depois SHM4.
- Nao fazer `printf`, `fprintf` nem `write` no log enquanto o mutex da SHM estiver preso. Copiar os dados, largar o mutex, e so depois escrever.
- Nao usar espera ativa. Esperar com `sem_wait`, `pthread_cond_wait`, `msgrcv`, `sigsuspend` ou `nanosleep` de uma duracao real.
- Uma consola de cada vez. O id da consola e o `mtype` da resposta.

Quem chama o que:

- O `main.c` do Kaio chama `cmd_stats`, `cmd_reset` e `cmd_sensors` (Afondo) e `cmd_add_rule`, `cmd_list_rules`, `cmd_remove_rule`, `cmd_list_alerts`, `cmd_ack` (Gabriel) e `cmd_status` (Martim).
- O gateway do Afondo faz `pthread_cond_broadcast` em `cond_update`. O monitor do Gabriel e quem espera nessa condicao.
- O monitor do Gabriel manda pedidos de atuador para a fila. O Martim e quem os executa.
- O `historian.c` do Martim chama `report_write_snapshot` e `report_write_final`, que estao no `stats_manager.c` do Afondo.

## O que cada um nao precisa de explicar

Ninguem tem de dominar o codigo todo na defesa. Chega de saber a propria parte e este desenho:

```text
sensor --> SENSOR_PIPE --> Gateway --> SHM3 --cond--> Alertas --> MQ_COMMANDS
                                                              \--> MQ_ALERTS --> consola

consola --> COMMAND_PIPE --> Gestor --stats/regras--> SHM
                                 \--actuator/schedule--> MQ_COMMANDS --> Atuadores --> SHM2

Gateway e Atuadores e Alertas --> SHM --> Historiador --> history/ e results/
```
