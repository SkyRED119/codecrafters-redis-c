#include "parsing.h"
#include "store.h"

#include <errno.h>
#include <stdbool.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <strings.h>
#include <sys/socket.h>
#include <unistd.h>

static int parse_number_line(const char *buf, size_t len, size_t *pos,
							 size_t max_value, size_t *value);
static int parse_request(const char *buf, size_t len, resp_arg_t *args,
						 size_t *arg_count, size_t *request_len);
static int send_all(int client_fd, const char *buf, size_t len);
static int send_bulk_string(int client_fd, const char *data, size_t len);
static int handle_request(int client_fd, const resp_arg_t *args, size_t arg_count);

void *send_response(void *client_fd_ptr) {
	int client_fd = *(int *)client_fd_ptr;
	free(client_fd_ptr);

	char buf[4096];
	size_t buffered = 0;

	while (true) {
		if (buffered == sizeof(buf)) {
			fprintf(stderr, "Request exceeds the input buffer limit\n");
			break;
		}

		ssize_t bytes_read = recv(client_fd, buf + buffered, sizeof(buf) - buffered, 0);
		if (bytes_read < 0 && errno == EINTR) continue;
		if (bytes_read <= 0) break;
		buffered += (size_t)bytes_read;

		while (buffered > 0) {
			resp_arg_t args[16];
			size_t arg_count = 0;
			size_t request_len = 0;
			int parsed = parse_request(buf, buffered, args, &arg_count, &request_len);
			if (parsed == 0) break; // Wait for the rest of this request.
			if (parsed < 0 || handle_request(client_fd, args, arg_count) < 0) {
				buffered = 0;
				goto done;
			}

			buffered -= request_len;
			memmove(buf, buf + request_len, buffered);
		}
	}

	done:
	close(client_fd);
	return NULL;
}

static int parse_number_line(const char *buf, size_t len, size_t *pos,
							 size_t max_value, size_t *value) {
	size_t number = 0;
	size_t i = *pos;
	if (i == len) return 0;
	if (buf[i] < '0' || buf[i] > '9') return -1;

	while (i < len && buf[i] >= '0' && buf[i] <= '9') {
		size_t digit = (size_t)(buf[i] - '0');
		number = number * 10 + digit;
		if (number > max_value) return -1;
		i++;
	}
	if (i == len) return 0;
	if (buf[i] != '\r') return -1;
	if (i + 1 == len) return 0;
	if (buf[i + 1] != '\n') return -1;

	*pos = i + 2;
	*value = number;
	return 1;
}

static int parse_request(const char *buf, size_t len, resp_arg_t *args,
						 size_t *arg_count, size_t *request_len) {
	size_t pos = 0;
	size_t count = 0;
	if (len == 0) return 0;
	if (buf[pos++] != '*') return -1;

	int result = parse_number_line(buf, len, &pos, 16, &count);
	if (result <= 0) return result;
	if (count == 0) return -1;

	for (size_t i = 0; i < count; i++) {
		if (pos == len) return 0;
		if (buf[pos++] != '$') return -1;

		size_t bulk_len = 0;
		result = parse_number_line(buf, len, &pos, sizeof(char[4096]), &bulk_len);
		if (result <= 0) return result;
		if (bulk_len > len - pos || len - pos - bulk_len < 2) return 0;
		if (buf[pos + bulk_len] != '\r' || buf[pos + bulk_len + 1] != '\n') return -1;

		args[i].data = buf + pos;
		args[i].len = bulk_len;
		pos += bulk_len + 2;
	}

	*arg_count = count;
	*request_len = pos;
	return 1;
}

static int send_all(int client_fd, const char *buf, size_t len) {
	while (len > 0) {
		ssize_t sent = send(client_fd, buf, len, 0);
		if (sent < 0 && errno == EINTR) continue;
		if (sent <= 0) return -1;
		buf += sent;
		len -= (size_t)sent;
	}
	return 0;
}

static int send_bulk_string(int client_fd, const char *data, size_t len) {
	char header[32];
	int header_len = snprintf(header, sizeof(header), "$%zu\r\n", len);
	if (header_len < 0 || (size_t)header_len >= sizeof(header)) return -1;
	if (send_all(client_fd, header, (size_t)header_len) < 0 ||
		send_all(client_fd, data, len) < 0 ||
		send_all(client_fd, "\r\n", 2) < 0) return -1;
	return 0;
}

static int handle_request(int client_fd, const resp_arg_t *args, size_t arg_count) {
	if (args[0].len == 4 && strncasecmp(args[0].data, "PING", 4) == 0) {
		return send_all(client_fd, "+PONG\r\n", 7);
	}

	if (args[0].len == 4 && strncasecmp(args[0].data, "ECHO", 4) == 0 && arg_count == 2) {
		return send_bulk_string(client_fd, args[1].data, args[1].len);
	}

	if (args[0].len == 3 && strncasecmp(args[0].data, "SET", 3) == 0 && arg_count == 3) {
		if (store_set(args[1].data, args[1].len, args[2].data, args[2].len) < 0) {
			static const char err[] = "-ERR out of memory\r\n";
			return send_all(client_fd, err, sizeof(err) - 1);
		}
		return send_all(client_fd, "+OK\r\n", 5);
	}

	if (args[0].len == 3 && strncasecmp(args[0].data, "GET", 3) == 0 && arg_count == 2) {
		char *value = NULL;
		size_t value_len = 0;
		int found = store_get(args[1].data, args[1].len, &value, &value_len);
		if (found < 0) {
			static const char err[] = "-ERR out of memory\r\n";
			return send_all(client_fd, err, sizeof(err) - 1);
		}
		if (found == 0) {
			return send_all(client_fd, "$-1\r\n", 5);
		}
		int rc = send_bulk_string(client_fd, value, value_len);
		free(value);
		return rc;
	}

    if (args[0].len == 3 && strncasecmp(args[0].data, "SET", 3) == 0 && arg_count == 5) {
        long long time;
        char type;
        if (args[3].len == 2 && strncasecmp(args[3].data, "EX", 2) == 0) {
            time = strtoll(args[4].data, NULL, 10);
            type = 's';
        }

        if (args[3].len == 2 && strncasecmp(args[3].data, "PX", 2) == 0) {
            time = strtoll(args[4].data, NULL, 10);
            type = 'm';
        }

        // Just trust that the command is valid since we're only doing this for ex and px

        if (store_set_with_expiry(args[1].data, args[1].len, args[2].data, args[2].len, time, type) < 0) {
            static const char err[] = "-ERR out of memory\r\n";
            return send_all(client_fd, err, sizeof(err) - 1);
        }

        return send_all(client_fd, "+OK\r\n", 5);
    }

	static const char error[] = "-ERR unknown or invalid command\r\n";
	return send_all(client_fd, error, sizeof(error) - 1);
}