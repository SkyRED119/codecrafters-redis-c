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

void *send_response(void *client_fd_ptr);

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

	char buf[1024];
	const char *response = "+PONG\r\n";
	while (true) {
		ssize_t bytes_read = recv(client_fd, buf, sizeof(buf), 0);
		if (bytes_read <= 0) break;
		send(client_fd, response, strlen(response), 0);
	}

	close(client_fd);
	return NULL;
}