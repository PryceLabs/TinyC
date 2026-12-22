FROM alpine:3.23 AS build
WORKDIR /src
RUN apk add --no-cache gcc musl-dev make
COPY Makefile server.c config.h limits.h sites.h request.h ./
RUN make tinyc && strip tinyc

FROM alpine:3.23
LABEL org.opencontainers.image.source="https://github.com/PryceLabs/TinyC"
WORKDIR /srv/tinyc
COPY --from=build /src/tinyc /usr/local/bin/tinyc
COPY public/index.html public/style.css public/app.js ./public/
USER 10001:10001
ENV PORT=8080
EXPOSE 8080
HEALTHCHECK --interval=10s --timeout=3s --start-period=5s --retries=3 CMD wget -qO- "http://127.0.0.1:$PORT/api/status" || exit 1
CMD ["sh", "-c", "exec tinyc --bind 0.0.0.0 --port \"$PORT\" --root public --status --log errors"]
