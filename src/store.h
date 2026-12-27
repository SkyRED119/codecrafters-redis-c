#ifndef STORE_H
#define STORE_H

#include <stddef.h>

// Stores or overwrites key -> value. Returns 0 on success, -1 on allocation failure.
int store_set(const char *key, size_t key_len, const char *value, size_t value_len);

// Looks up key.
// Returns 1 if found (caller must free(*out_value)), 0 if not found, -1 on allocation failure.
int store_get(const char *key, size_t key_len, char **out_value, size_t *out_len);

// Stores or overwrites key -> value with an expiration time.
// Returns 0 on success, -1 on allocation failure.
int store_set_with_expiry(const char *key, size_t key_len, const char *value, size_t value_len, long long time, char type);

#endif