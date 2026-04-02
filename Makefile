CC = gcc
CFLAGS = -Wall -Wextra -Werror
LDFLAGS = -lrt -pthread -lm

all: Carpark

Carpark: simulator manager firealarm

simulator: simulator.c
	$(CC) $(CFLAGS) simulator.c -o simulator $(LDFLAGS)

manager: manager.c
	$(CC) $(CFLAGS) manager.c -o manager $(LDFLAGS)

firealarm: firealarm.c
	$(CC) $(CFLAGS) firealarm.c -o firealarm $(LDFLAGS)

clean: 
	rm -f simulator manager firealarm

.PHONY: all clean
