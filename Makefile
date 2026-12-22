CC ?= cc
CFLAGS ?= -std=c11 -Wall -Wextra -Wpedantic -O2
gitlet: gitlet_main.c gitlet.c gitlet.h
	$(CC) $(CFLAGS) gitlet_main.c gitlet.c -o $@
.PHONY: test clean
test: gitlet
	sh test.sh
clean:
	rm -f gitlet
