#pragma once
#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>
#include <strings.h>
#include <string.h>

// FAT paths may have a root slash and mixed case. Never match custom names.
static inline bool boot_package_path(const uint8_t *s, size_t n, bool managed) {
    if (n && *s == '/') { ++s; --n; }
    const char *path = managed ? "atmosphere/package3-openpak" : "atmosphere/package3";
    return n == strlen(path) &&
           !strncasecmp((const char *)s, path, n);
}
