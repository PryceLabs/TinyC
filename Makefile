CC ?= cc
CFLAGS ?= -std=c11 -O2 -Wall -Wextra -Wpedantic -fstack-protector-strong -D_FORTIFY_SOURCE=3
.PHONY: run test clean
tinyc: server.c sites.h request.h
	$(CC) $(CFLAGS) -pthread $< -o $@
run: tinyc
	./tinyc $(ARGS)
test: tinyc
	python3 tests/smoke.py ./tinyc
	python3 tests/sites.py ./tinyc
clean:
	$(RM) tinyc
