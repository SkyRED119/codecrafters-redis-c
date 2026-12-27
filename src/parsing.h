#ifndef PARSING_H
#define PARSING_H

#include <stddef.h>

typedef struct {
	const char *data;
	size_t len;
} resp_arg_t;

void *send_response(void *client_fd_ptr);

#endif


