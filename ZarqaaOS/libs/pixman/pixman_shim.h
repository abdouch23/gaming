/*
 * SPDX-License-Identifier: MIT
 *
 * Pixman Freestanding Kernel Shim for ZarqaaOS
 */

#pragma once

#include "kernel/heap.h"
#include "zarqaa/string.h"
#include "pixman.h"

static inline void *pixman_malloc(size_t size) {
    return kmalloc(size);
}

static inline void *pixman_calloc(size_t nmemb, size_t size) {
    return kcalloc(nmemb, size);
}

static inline void pixman_free(void *ptr) {
    kfree(ptr);
}

static inline void *pixman_realloc(void *ptr, size_t new_size) {
    return krealloc(ptr, new_size);
}
