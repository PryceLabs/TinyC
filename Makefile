CC ?= cc
CFLAGS ?= -std=c11 -O2 -Wall -Wextra -Wpedantic -fstack-protector-strong -D_FORTIFY_SOURCE=3
.PHONY: run test test-tls clean
tinyc: server.c sites.h request.h config.h limits.h
	$(CC) $(CFLAGS) -pthread $< -o $@
tinyc-tls: server.c sites.h request.h config.h limits.h tls.h
	$(CC) $(CFLAGS) -DTINYC_TLS -pthread $< -o $@ -lssl -lcrypto
tinyc-full: server.c sites.h request.h config.h limits.h tls.h gateway.h application.h
	$(CC) $(CFLAGS) -DTINYC_TLS -DTINYC_GATEWAY -pthread $< -o $@ -lssl -lcrypto
test-tls: tinyc-tls
	python3 tests/tls.py ./tinyc-tls
run: tinyc
	./tinyc $(ARGS)
test: tinyc
	$(CC) $(CFLAGS) -pthread tests/errors.c -o tinyc-errors-test
	./tinyc-errors-test
	$(RM) tinyc-errors-test
	python3 tests/smoke.py ./tinyc
	python3 tests/sites.py ./tinyc
	python3 tests/features.py ./tinyc
	python3 tests/operations.py ./tinyc
clean:
	$(RM) tinyc tinyc-tls tinyc-full tinyc-errors-test
