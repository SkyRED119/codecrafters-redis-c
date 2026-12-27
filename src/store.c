#include "store.h"

#include <pthread.h>
#include <stdint.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>

#define STORE_BUCKET_COUNT 1024

typedef struct store_entry {
	char *key;
	size_t key_len;
	char *value;
	size_t value_len;
	struct store_entry *next;
} store_entry_t;

typedef struct {
	char *key;
	size_t key_len;
	long long expiration;
	char type;
} expiry_task_t;

static store_entry_t *buckets[STORE_BUCKET_COUNT];
static pthread_mutex_t store_mutex = PTHREAD_MUTEX_INITIALIZER;

static size_t hash_key(const char *key, size_t key_len) {
	uint64_t hash = 14695981039346656037ULL;
	for (size_t i = 0; i < key_len; i++) {
		hash ^= (unsigned char)key[i];
		hash *= 1099511628211ULL;
	}
	return (size_t)(hash % STORE_BUCKET_COUNT);
}

static char *copy_bytes(const char *src, size_t len) {
	char *dst = malloc(len > 0 ? len : 1);
	if (dst == NULL) return NULL;
	if (len > 0) memcpy(dst, src, len);
	return dst;
}

int store_set(const char *key, size_t key_len, const char *value, size_t value_len) {
	size_t bucket = hash_key(key, key_len);

	pthread_mutex_lock(&store_mutex);

	for (store_entry_t *entry = buckets[bucket]; entry != NULL; entry = entry->next) {
		if (entry->key_len == key_len &&
			(key_len == 0 || memcmp(entry->key, key, key_len) == 0)) {
			char *new_value = copy_bytes(value, value_len);
			if (new_value == NULL) {
				pthread_mutex_unlock(&store_mutex);
				return -1;
			}
			free(entry->value);
			entry->value = new_value;
			entry->value_len = value_len;
			pthread_mutex_unlock(&store_mutex);
			return 0;
		}
	}

	store_entry_t *entry = malloc(sizeof(*entry));
	if (entry == NULL) {
		pthread_mutex_unlock(&store_mutex);
		return -1;
	}

	entry->key = copy_bytes(key, key_len);
	entry->value = copy_bytes(value, value_len);
	if (entry->key == NULL || entry->value == NULL) {
		free(entry->key);
		free(entry->value);
		free(entry);
		pthread_mutex_unlock(&store_mutex);
		return -1;
	}

	entry->key_len = key_len;
	entry->value_len = value_len;
	entry->next = buckets[bucket];
	buckets[bucket] = entry;

	pthread_mutex_unlock(&store_mutex);
	return 0;
}

int store_get(const char *key, size_t key_len, char **out_value, size_t *out_len) {
	size_t bucket = hash_key(key, key_len);

	pthread_mutex_lock(&store_mutex);

	for (store_entry_t *entry = buckets[bucket]; entry != NULL; entry = entry->next) {
		if (entry->key_len == key_len &&
			(key_len == 0 || memcmp(entry->key, key, key_len) == 0)) {
			char *copy = copy_bytes(entry->value, entry->value_len);
			size_t len = entry->value_len;
			pthread_mutex_unlock(&store_mutex);
			if (copy == NULL) return -1;
			*out_value = copy;
			*out_len = len;
			return 1;
		}
	}

	pthread_mutex_unlock(&store_mutex);
	*out_value = NULL;
	*out_len = 0;
	return 0;
}

static void store_delete(const char *key, size_t key_len) {
	size_t bucket = hash_key(key, key_len);

	pthread_mutex_lock(&store_mutex);

	store_entry_t **prev = &buckets[bucket];
	while (*prev != NULL) {
		store_entry_t *entry = *prev;
		if (entry->key_len == key_len &&
			(key_len == 0 || memcmp(entry->key, key, key_len) == 0)) {
			*prev = entry->next;
			free(entry->key);
			free(entry->value);
			free(entry);
			break;
		}
		prev = &entry->next;
	}

	pthread_mutex_unlock(&store_mutex);
}

static void *expiry_worker(void *arg) {
	expiry_task_t *task = (expiry_task_t *)arg;

	if (task->expiration > 0) {
		if (task->type == 's') {
			sleep((unsigned int)task->expiration);
		} else if (task->type == 'm') {
			long long secs = task->expiration / 1000;
			long long rem_ms = task->expiration % 1000;
			if (secs > 0) sleep((unsigned int)secs);
			if (rem_ms > 0) usleep((useconds_t)(rem_ms * 1000));
		}
	}

	store_delete(task->key, task->key_len);
	free(task->key);
	free(task);
	return NULL;
}

int store_set_with_expiry(const char *key, size_t key_len, const char *value, size_t value_len, long long expiration, char type) {
	if (store_set(key, key_len, value, value_len) < 0) {
		return -1;
	}

	expiry_task_t *task = malloc(sizeof(*task));
	if (task == NULL) return -1;

	task->key = copy_bytes(key, key_len);
	if (task->key == NULL) {
		free(task);
		return -1;
	}
	task->key_len = key_len;
	task->expiration = expiration;
	task->type = type;

	pthread_t tid;
	if (pthread_create(&tid, NULL, expiry_worker, task) != 0) {
		free(task->key);
		free(task);
		return -1;
	}
	pthread_detach(tid);

	return 0;
}