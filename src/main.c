#include <stdio.h>
#include <stdlib.h>
#include <sys/socket.h>
#include <netinet/in.h>
#include <netinet/ip.h>
#include <string.h>
#include <errno.h>
#include <unistd.h>
#include <pthread.h>
#include <stdbool.h>
#include <strings.h>

void *send_response(void *client_fd_ptr);

typedef struct {
	const char *data;
	size_t len;
} resp_arg_t;

static int parse_number_line(const char *buf, size_t len, size_t *pos,
							 size_t max_value, size_t *value);
static int parse_request(const char *buf, size_t len, resp_arg_t *args,
						 size_t *arg_count, size_t *request_len);
static int send_all(int client_fd, const char *buf, size_t len);
static int handle_request(int client_fd, const resp_arg_t *args, size_t arg_count);

int main() {
	// Disable output buffering
	setbuf(stdout, NULL);
	setbuf(stderr, NULL);
	
	// You can use print statements as follows for debugging, they'll be visible when running tests.
	printf("Logs from your program will appear here!\n");
	
	int server_fd;
	
	server_fd = socket(AF_INET, SOCK_STREAM, 0);
	if (server_fd == -1) {
		printf("Socket creation failed: %s...\n", strerror(errno));
		return 1;
	}
	
	// Since the tester restarts your program quite often, setting SO_REUSEADDR
	// ensures that we don't run into 'Address already in use' errors
	int reuse = 1;
	if (setsockopt(server_fd, SOL_SOCKET, SO_REUSEADDR, &reuse, sizeof(reuse)) < 0) {
		printf("SO_REUSEADDR failed: %s \n", strerror(errno));
		return 1;
	}
	
	struct sockaddr_in serv_addr = { .sin_family = AF_INET ,
									 .sin_port = htons(6379),
									 .sin_addr = { htonl(INADDR_ANY) },
									};
	
	if (bind(server_fd, (struct sockaddr *) &serv_addr, sizeof(serv_addr)) != 0) {
		printf("Bind failed: %s \n", strerror(errno));
		return 1;
	}
	
	int connection_backlog = 5;
	if (listen(server_fd, connection_backlog) != 0) {
		printf("Listen failed: %s \n", strerror(errno));
		return 1;
	}
	
	printf("Waiting for a client to connect...\n");

	while (true) {
		int client_fd = accept(server_fd, NULL, NULL);
		if (client_fd < 0) {
			if (errno == EINTR) continue;
			printf("Accept failed: %s \n", strerror(errno));
			break;
			}

		printf("Client connected\n");

		int *client_fd_arg = malloc(sizeof(*client_fd_arg));
		if (client_fd_arg == NULL) {
			printf("Could not allocate client thread arguments\n");
			close(client_fd);
			continue;
		}
		*client_fd_arg = client_fd;

		pthread_t this_thread;
		int thread_error = pthread_create(&this_thread, NULL, send_response, client_fd_arg);
		if (thread_error != 0) {
			printf("Thread creation failed: %s\n", strerror(thread_error));
			close(client_fd);
			free(client_fd_arg);
			continue;
		}

		thread_error = pthread_detach(this_thread);
		if (thread_error != 0) {
			printf("Thread detach failed: %s\n", strerror(thread_error));
			pthread_join(this_thread, NULL);
		}
	}

	close(server_fd);

	return 0;
}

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
		if (number > max_value) return -1;
		number = number * 10 + digit;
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

static int handle_request(int client_fd, const resp_arg_t *args, size_t arg_count) {
	if (args[0].len == 4 && strncasecmp(args[0].data, "PING", 4) == 0) {
		return send_all(client_fd, "+PONG\r\n", 7);
	}

	if (args[0].len == 4 && strncasecmp(args[0].data, "ECHO", 4) == 0 && arg_count == 2) {
		char header[32];
		int header_len = snprintf(header, sizeof(header), "$%zu\r\n", args[1].len);
		if (header_len < 0 || (size_t)header_len >= sizeof(header)) return -1;
		if (send_all(client_fd, header, (size_t)header_len) < 0 ||
			send_all(client_fd, args[1].data, args[1].len) < 0 ||
			send_all(client_fd, "\r\n", 2) < 0) return -1;
		return 0;
	}

    if (args[0].len == 3 && strncasecmp(args[0].data, "SET", 3) == 0 && arg_count == 3) {
        const char *key = args[1].data;
        size_t key_len = args[1].len;
        const char *value = args[2].data;
        size_t value_len = args[2].len;

        FILE *fptr = fopen("db.txt", "a");
        if (fptr == NULL) {
            return send_all(client_fd, "-ERR Error opening db.txt\r\n", 29);
        }

        fprintf(fptr, "%.*s %.*s\n", 
            (int)key_len, key,
            (int)value_len, value
        );

        fflush(fptr);
        fclose(fptr);
        return send_all(client_fd, "+OK\r\n", 5);
    }

    if (args[0].len == 3 && strncasecmp(args[0].data, "GET", 3) == 0 && arg_count == 2) {
        const char *key = args[1].data;
        size_t key_len = args[1].len;

        FILE *fptr = fopen("db.txt", "r");
        if (fptr == NULL) {
            return send_all(client_fd, "-ERR db.txt not found\r\n", 21);
        }

        char line[4096];
        while (fgets(line, sizeof(line), fptr)) {
            char read_key[100];
            char read_value[100];
            if (sscanf(line, "%99s %99s", read_key, read_value) == 2) {
                if (strncmp(key, read_key, key_len) == 0) {
                    fclose(fptr);
                    char header[32];
                    int header_len = snprintf(header, sizeof(header), "$%zu\r\n", strlen(read_value));
                    if (header_len < 0 || (size_t)header_len >= sizeof(header)) return -1;
                    if (send_all(client_fd, header, (size_t)header_len) < 0 ||
                        send_all(client_fd, read_value, strlen(read_value)) < 0 ||
                        send_all(client_fd, "\r\n", 2) < 0) return -1;
                    return 0;
                }
            }
        }
        fclose(fptr);
        const char *null_bulk_string = "$-1\r\n";
        return send_all(client_fd, null_bulk_string, strlen(null_bulk_string));
    }

	static const char error[] = "-ERR unknown or invalid command\r\n";
	return send_all(client_fd, error, sizeof(error) - 1);
}