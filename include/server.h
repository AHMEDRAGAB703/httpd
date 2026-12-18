#ifndef SERVER_H
#define SERVER_H

#include <signal.h>

#define SERVER_MAX_CONNECTIONS 256
#define SERVER_MAX_REQUESTS_PER_CONN 100
#define SERVER_RECV_TIMEOUT_SEC 5
#define SERVER_SEND_TIMEOUT_SEC 10
#define SERVER_MAX_POOL 1024

extern int server_log_enabled;
extern int server_pool_size; /* 0 = one thread per connection, N = pool of N workers */

int server_listen(int port, int *bound_port);
int server_serve(int listen_fd, const char *root, volatile sig_atomic_t *stop);

#endif