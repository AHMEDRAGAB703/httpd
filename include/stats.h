#ifndef STATS_H
#define STATS_H

#include <stddef.h>

void stats_init(void);
void stats_reset(void);
void stats_connection_opened(void);
void stats_record(const char *peer, const char *method, const char *path, int status,
                  long long bytes);
size_t stats_json(char *buf, size_t cap, int active);

#endif
