#include <limits.h>
#include <signal.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>

#include "server.h"

static volatile sig_atomic_t stop_flag;

static void on_signal(int sig)
{
    (void)sig;
    stop_flag = 1;
}

static void usage(const char *prog)
{
    fprintf(stderr, "usage: %s [-p port] [-r document_root] [-t pool_threads] [-q]\n", prog);
}

int main(int argc, char **argv)
{
    int port = 8080;
    const char *root = "./www";
    int quiet = 0;
    int opt;

    while ((opt = getopt(argc, argv, "p:r:t:qh")) != -1) {
        switch (opt) {
        case 'p':
            port = atoi(optarg);
            if (port < 0 || port > 65535) {
                fprintf(stderr, "invalid port: %s\n", optarg);
                return 2;
            }
            break;
        case 'r':
            root = optarg;
            break;
        case 't':
            server_pool_size = atoi(optarg);
            if (server_pool_size < 0 || server_pool_size > SERVER_MAX_POOL) {
                fprintf(stderr, "invalid pool size: %s\n", optarg);
                return 2;
            }
            break;
        case 'q':
            quiet = 1;
            break;
        default:
            usage(argv[0]);
            return opt == 'h' ? 0 : 2;
        }
    }

    char real[PATH_MAX];
    if (!realpath(root, real)) {
        perror(root);
        return 1;
    }

    struct sigaction sa;
    memset(&sa, 0, sizeof sa);
    sa.sa_handler = on_signal;
    sigemptyset(&sa.sa_mask);
    sigaction(SIGINT, &sa, NULL);
    sigaction(SIGTERM, &sa, NULL);
    signal(SIGPIPE, SIG_IGN);

    int bound = 0;
    int lfd = server_listen(port, &bound);
    if (lfd < 0) {
        perror("listen");
        return 1;
    }

    server_log_enabled = !quiet;
    fprintf(stderr, "chttpd listening on http://0.0.0.0:%d serving %s\n", bound, real);
    if (server_pool_size > 0)
        fprintf(stderr, "mode: thread pool with %d workers\n", server_pool_size);
    else
        fprintf(stderr, "mode: one thread per connection\n");

    int rc = server_serve(lfd, real, &stop_flag);
    close(lfd);
    fprintf(stderr, "shutdown\n");
    return rc == 0 ? 0 : 1;
}