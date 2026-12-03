#define DYLD_INTERPOSE(replacement,original) __attribute__((used,section("__DATA,__interpose"))) static const struct { const void* r; const void* o; } pair_##original = {(const void*)&replacement,(const void*)&original};
#include <stdlib.h>
#include <stdbool.h>
#include <stddef.h>
static _Thread_local bool watching;
static _Thread_local size_t allocations;
void tide_heap_watch(int active){watching=active!=0;}
size_t tide_heap_count(void){return allocations;}
void tide_heap_clear(void){allocations=0;}
static void* watched_malloc(size_t n){if(watching)++allocations;return malloc(n);}
static void* watched_calloc(size_t n,size_t size){if(watching)++allocations;return calloc(n,size);}
static void* watched_realloc(void* ptr,size_t n){if(watching)++allocations;return realloc(ptr,n);}
static int watched_align(void** p,size_t align,size_t n){if(watching)++allocations;return posix_memalign(p,align,n);}
DYLD_INTERPOSE(watched_malloc,malloc)
DYLD_INTERPOSE(watched_calloc,calloc)
DYLD_INTERPOSE(watched_realloc,realloc)
DYLD_INTERPOSE(watched_align,posix_memalign)
