/* Test internal failures without a production error trigger. */
#define main tinyc_main
#include "../server.c"
#undef main
#include <assert.h>

int main(void) {
    int fd[2];
    char large[2049], buf[4096];
    memset(large, 'X', sizeof large - 1);
    large[sizeof large - 1] = 0;
    for (int custom = 0; custom <= 1; custom++) {
        assert(socketpair(AF_UNIX, SOCK_STREAM, 0, fd) == 0);
        if (custom) {
            assets[0] = (Asset){0, 6, "/500.html", "text/html", "custom", 0};
            count_assets = 1;
            error_page(fd[0], 0, 0, "500 Internal Server Error", "Failure", "");
        } else {
            respond(fd[0], 0, "200 OK", "text/plain", "", 0, large, 0);
        }
        close(fd[0]);
        int n = (int)recv(fd[1], buf, sizeof buf - 1, MSG_WAITALL);
        assert(n > 0);
        close(fd[1]);
        buf[n] = 0;
        assert(strstr(buf, "HTTP/1.1 500 Internal Server Error\r\n") == buf);
        assert(strstr(buf, "Cache-Control: no-store"));
        assert(strstr(buf, custom ? "\r\n\r\ncustom" : "<h1>500 Internal Server Error</h1>"));
    }
    puts("Built-in and site-specific 500 responses passed");
}
