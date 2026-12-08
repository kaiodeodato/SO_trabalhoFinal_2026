CC = gcc
CFLAGS = -Wall -Wextra -Werror -pthread -g -O2 -D_GNU_SOURCE
LDFLAGS = -pthread -lrt
INCLUDES = -Iinclude

TARGETS = home_iot sensor user_console
COMMON_OBJS = src/ipc_utils.o src/sync_utils.o src/log_manager.o

all: directories $(TARGETS)

directories:
	@mkdir -p logs history results

home_iot: src/main.o src/sensor_gateway.o src/actuator_ctrl.o src/alerts_watcher.o \
	src/historian.o src/stats_manager.o src/config_parser.o $(COMMON_OBJS)
	$(CC) -o $@ $^ $(LDFLAGS)

sensor: src/sensor.o
	$(CC) -o $@ $^ $(LDFLAGS)

user_console: src/user_console.o $(COMMON_OBJS)
	$(CC) -o $@ $^ $(LDFLAGS)

%.o: %.c
	$(CC) $(CFLAGS) $(INCLUDES) -c -o $@ $<

clean:
	rm -f src/*.o $(TARGETS) logs/*.txt history/*.csv results/*.txt
	rm -f SENSOR_PIPE COMMAND_PIPE /dev/shm/sem.sem_home_*

test: all
	@for t in tests/test_*.sh; do echo "A executar $$t..."; bash $$t || exit 1; done

check_memory: home_iot
	valgrind --leak-check=full --show-leak-kinds=all --trace-children=yes ./home_iot config/config.txt

.PHONY: all clean test check_memory directories
