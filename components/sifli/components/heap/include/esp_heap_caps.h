#pragma once
#include <stdint.h>
#include <stddef.h>
#define MALLOC_CAP_8BIT (1U << 2)
#define MALLOC_CAP_32BIT (1U << 1)
#define MALLOC_CAP_DMA (1U << 3)
#define MALLOC_CAP_INTERNAL (1U << 11)
#define MALLOC_CAP_SPIRAM (1U << 10)
#define MALLOC_CAP_DEFAULT (1U << 12)
#ifdef __cplusplus
extern "C" {
#endif
typedef struct {
    size_t total_free_bytes, total_allocated_bytes, largest_free_block, minimum_free_bytes;
    size_t allocated_blocks, free_blocks, total_blocks;
} multi_heap_info_t;
void heap_caps_get_info(multi_heap_info_t *, uint32_t);
size_t heap_caps_get_largest_free_block(uint32_t);
size_t heap_caps_get_total_size(uint32_t);
void *heap_caps_aligned_alloc(size_t, size_t, uint32_t);
void *heap_caps_aligned_calloc(size_t, size_t, size_t, uint32_t);
#define heap_caps_aligned_free heap_caps_free
void *heap_caps_malloc(size_t size, uint32_t caps);
void *heap_caps_calloc(size_t count, size_t size, uint32_t caps);
void *heap_caps_realloc(void *ptr, size_t size, uint32_t caps);
void heap_caps_free(void *ptr);
size_t heap_caps_get_free_size(uint32_t caps);
size_t heap_caps_get_minimum_free_size(uint32_t caps);
#ifdef __cplusplus
}
#endif
