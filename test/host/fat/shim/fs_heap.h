/* SPDX-License-Identifier: MIT */
#pragma once
#include <stdlib.h>
#define fs_heap_zalloc(n)  calloc(1, n)
#define fs_heap_malloc(n)  malloc(n)
#define fs_heap_free(p)    free(p)
#define fat_dma_alloc(n)   malloc(n)
#define fat_dma_free(p, n) free(p)
