CC     = gcc
CFLAGS = -Wall -Wextra -g
LDFLAGS = -lm

all: main supervisor worker

main: main.c stocksim.h
	$(CC) $(CFLAGS) -o main main.c $(LDFLAGS)

supervisor: supervisor.c stocksim.h
	$(CC) $(CFLAGS) -o supervisor supervisor.c $(LDFLAGS)

worker: worker.c stocksim.h
	$(CC) $(CFLAGS) -o worker worker.c $(LDFLAGS)

clean:
	rm -f main supervisor worker

.PHONY: all clean
