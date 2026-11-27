/**
 * Do not submit your assignment with a main function in this file.
 * If you submit with a main function in this file, you will get a zero.
 */
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <errno.h>
#include <stdint.h>
#include "debug.h"
#include "sfmm.h"

#define MIN_BLOCK_SIZE 32
#define ALIGN_SIZE 16
#define BLOCK_OVERHEAD (sizeof(sf_header) + sizeof(sf_footer))
#define BLOCK_SIZE_MASK 0x00000000FFFFFFF0ULL
#define PAYLOAD_SIZE_MASK 0xFFFFFFFF00000000ULL

static size_t current_payload = 0;
static size_t current_allocated_size = 0;
static size_t peak_payload = 0;

static sf_header decode_header(sf_block *block);
static size_t get_block_size(sf_block *block);
static size_t get_payload_size(sf_block *block);
static bool is_allocated(sf_block *block);
static bool is_in_quick_list(sf_block *block);
static sf_footer *get_footer(sf_block *block);

static void write_block(sf_block *block, size_t block_size, size_t payload_size, 
        bool allocated, bool in_quick_list);
static sf_block *next_block(sf_block *block);
static sf_block *prev_block(sf_block *block);
static size_t adjusted_block_size(size_t payload_size);

static int free_list_index(size_t size);
static int quick_list_index(size_t size);
static void init_lists(void);
static void insert_free_block(sf_block *block);
static void remove_free_block(sf_block *block);
static sf_block *find_fit(size_t size);
static bool init_heap(void);

static sf_block *coalesce(sf_block *block);
static bool grow_heap(void);
static void allocate_block(sf_block *block, size_t block_size, size_t payload_size);

static bool valid_pointer(void *pp);
static void flush_quick_list(int idx);
static void push_quick_list(sf_block *block, int idx);
static sf_block *pop_quick_list(int idx);

static void record_allocation(sf_block *block);
static void record_deallocation(sf_block *block);
static void update_peak_payload(void);


void *sf_malloc(size_t size) {
    if (!size) return NULL;
    size_t block_size = adjusted_block_size(size);

    if (!block_size) { sf_errno = ENOMEM; return NULL; }

    if (sf_mem_start() == sf_mem_end()) if (!init_heap()) return NULL;

    int idx = quick_list_index(block_size);
    if (idx >= 0) { 
        sf_block *quick_block = pop_quick_list(idx); 

        if (quick_block) { 
            write_block(quick_block, block_size, size, true, false); 
            record_allocation(quick_block);
            return quick_block->body.payload;
        }
    }

    sf_block *block = find_fit(block_size);

    while (!block) { if (!grow_heap()) return NULL; block = find_fit(block_size); }

    allocate_block(block, block_size, size);
    record_allocation(block);
    return block->body.payload;
}

void sf_free(void *pp) {
    if (!valid_pointer(pp)) { sf_errno = EINVAL; abort(); }

    sf_block *block = (sf_block *)((char *)pp - sizeof(sf_header));
    record_deallocation(block);

    size_t size = get_block_size(block);
    int idx = quick_list_index(size);

    if (idx >= 0) push_quick_list(block, idx);
    else { write_block(block, size, 0, false, false); block = coalesce(block); insert_free_block(block); }
}

void *sf_realloc(void *pp, size_t rsize) {
    if (!valid_pointer(pp)) { sf_errno = EINVAL; return NULL; }
    if (!rsize) { sf_free(pp); return NULL; }

    sf_block *block = (sf_block *)((char *)pp - sizeof(sf_header));

    size_t old_size = get_block_size(block);
    size_t old_payload = get_payload_size(block);
    size_t new_size = adjusted_block_size(rsize);

    if (!new_size) { sf_errno = ENOMEM; return NULL; }
    if (new_size > old_size) {
        size_t saved_peak = peak_payload;

        void *new_pp = sf_malloc(rsize);
        if (!new_pp) return NULL;
        memcpy(new_pp, pp, old_payload);
        sf_free(pp);

        peak_payload = saved_peak;
        update_peak_payload();

        return new_pp;
    }

    size_t remainder_size = old_size - new_size;
    if (remainder_size < MIN_BLOCK_SIZE) { 
        record_deallocation(block);
        write_block(block, old_size, rsize, true, false); 
        record_allocation(block);
        return pp; 
    }

    record_deallocation(block);
    write_block(block, new_size, rsize, true, false);
    record_allocation(block);

    sf_block *remainder = next_block(block);

    write_block(remainder, remainder_size, 0, false, false);

    remainder = coalesce(remainder);
    insert_free_block(remainder);

    return pp;
}

double sf_fragmentation() {
    if (sf_mem_start() == sf_mem_end()) return 0.0;
    if (!current_allocated_size) return 0.0;
    return (double)current_payload / (double)current_allocated_size;
}

double sf_utilization() {
    if (sf_mem_start() == sf_mem_end()) return 0.0;
    size_t heap_size = (char *)sf_mem_end() - (char *)sf_mem_start();
    return (double)peak_payload / (double)heap_size;
}

static sf_header decode_header(sf_block *block) {
    return block->header ^ MAGIC;
}

static size_t get_block_size(sf_block *block) {
    return decode_header(block) & BLOCK_SIZE_MASK;
}

static size_t get_payload_size(sf_block *block) {
    return (decode_header(block) & PAYLOAD_SIZE_MASK) >> 32;
}

static bool is_allocated(sf_block *block) {
    return (decode_header(block) & THIS_BLOCK_ALLOCATED) != 0;
}

static bool is_in_quick_list(sf_block *block) {
    return (decode_header(block) & IN_QUICK_LIST) != 0;
}

static sf_footer *get_footer(sf_block *block) {
    return (sf_footer *)((char *)block + get_block_size(block) - sizeof(sf_footer));
}

static void write_block(sf_block *block, size_t block_size, size_t payload_size, 
        bool allocated, bool in_quick_list) {

    sf_header header = ((sf_header)payload_size << 32) | block_size;

    if (allocated) header |= THIS_BLOCK_ALLOCATED;
    if (in_quick_list) header |= IN_QUICK_LIST;

    block->header = header ^ MAGIC;

    if (block_size) *get_footer(block) = block->header;
}

static sf_block *next_block(sf_block *block) {
    return (sf_block *)((char *)block + get_block_size(block));
}

static sf_block *prev_block(sf_block *block) {
    sf_footer *prev_footer = (sf_footer *)((char *)block - sizeof(sf_footer));
    size_t prev_size = (*prev_footer ^ MAGIC) & BLOCK_SIZE_MASK;

    return (sf_block *)((char *)block - prev_size);
}

static size_t adjusted_block_size(size_t payload_size) {
    if (payload_size > BLOCK_SIZE_MASK - BLOCK_OVERHEAD) return 0;

    size_t size = payload_size + BLOCK_OVERHEAD;
    size = (size + ALIGN_SIZE - 1) & ~((size_t)ALIGN_SIZE - 1);

    if (size < MIN_BLOCK_SIZE) size = MIN_BLOCK_SIZE;

    return size;
}

static int free_list_index(size_t size) {
    int idx = 0;
    size_t upper_bound = MIN_BLOCK_SIZE;

    while (size > upper_bound && idx < NUM_FREE_LISTS - 1) { upper_bound *= 2; idx++; }

    return idx;
}

static int quick_list_index(size_t size) {
    if (size < MIN_BLOCK_SIZE || size % ALIGN_SIZE) return -1;

    size_t idx = (size - MIN_BLOCK_SIZE) / ALIGN_SIZE;

    if (idx >= NUM_QUICK_LISTS) return -1;

    return (int)idx;
}

static void init_lists(void) {
    int i;
    for (i = 0; i < NUM_FREE_LISTS; ++i) {
        sf_block *head = &sf_free_list_heads[i];

        head->body.links.next = head;
        head->body.links.prev = head;
    }

    for (i = 0; i < NUM_QUICK_LISTS; ++i) {
        sf_quick_lists[i].length = 0;
        sf_quick_lists[i].first = NULL;
    }
}

static void insert_free_block(sf_block *block) {
    int idx = free_list_index(get_block_size(block));

    sf_block *head = &sf_free_list_heads[idx];
    sf_block *first = head->body.links.next;

    block->body.links.next = first;
    block->body.links.prev = head;

    first->body.links.prev = block;
    head->body.links.next = block;
}

static void remove_free_block(sf_block *block) {
    sf_block *prev = block->body.links.prev;
    sf_block *next = block->body.links.next;

    prev->body.links.next = next;
    next->body.links.prev = prev;

    block->body.links.next = NULL;
    block->body.links.prev = NULL;
}

static sf_block *find_fit(size_t size) {
    for (int i = free_list_index(size); i < NUM_FREE_LISTS; ++i) {
        sf_block *head = &sf_free_list_heads[i];
        sf_block *block = head->body.links.next;

        while (block != head) {
            if (get_block_size(block) >= size) return block;
            block = block->body.links.next;
        }
    }
    return NULL;
}

static bool init_heap(void) {
    current_payload = current_allocated_size = peak_payload = 0;

    init_lists();

    if (!sf_mem_grow()) { sf_errno = ENOMEM; return false; }

    char *start = (char *)sf_mem_start();
    char *end = (char *)sf_mem_end();

    sf_block *prologue = (sf_block *)(start + sizeof(sf_header));
    write_block(prologue, MIN_BLOCK_SIZE, 0, true, false);

    sf_block *epilogue = (sf_block *)(end - sizeof(sf_header));
    write_block(epilogue, 0, 0, true, false);

    sf_block *initial_free = next_block(prologue);
    size_t free_size = (char *)epilogue - (char *)initial_free;
    write_block(initial_free, free_size, 0, false, false);
    insert_free_block(initial_free);

    return true;
}

static sf_block *coalesce(sf_block *block) {
    size_t size = get_block_size(block);

    sf_block *prev = prev_block(block);
    sf_block *next = next_block(block);

    if (!is_allocated(prev)) { remove_free_block(prev); size += get_block_size(prev); block = prev; }
    if (!is_allocated(next)) { remove_free_block(next); size += get_block_size(next); }

    write_block(block, size, 0, false, false);
    return block;
}

static bool grow_heap(void) {
    sf_block *block = (sf_block *)((char *)sf_mem_end() - sizeof(sf_header));

    if (!sf_mem_grow()) { sf_errno = ENOMEM; return false; }

    sf_block *epilogue = (sf_block *)((char *)sf_mem_end() - sizeof(sf_header));
    write_block(epilogue, 0, 0, true, false);

    write_block(block, PAGE_SZ, 0, false, false);

    block = coalesce(block);
    insert_free_block(block);

    return true;
}

static void allocate_block(sf_block *block, size_t block_size, size_t payload_size) {
    size_t original_size = get_block_size(block);
    size_t remainder_size = original_size - block_size;

    remove_free_block(block);

    if (remainder_size >= MIN_BLOCK_SIZE) {
        write_block(block, block_size, payload_size, true, false);

        sf_block *remainder = next_block(block);

        write_block(remainder, remainder_size, 0, false, false);
        insert_free_block(remainder);
    } else write_block(block, original_size, payload_size, true, false);
}

static bool valid_pointer(void *pp) {
    if (!pp) return false;
    if ((uintptr_t)pp % ALIGN_SIZE) return false;
    if (sf_mem_start() == sf_mem_end()) return false;

    uintptr_t start = (uintptr_t)sf_mem_start();
    uintptr_t end = (uintptr_t)sf_mem_end();
    uintptr_t addr = (uintptr_t)pp;

    uintptr_t first_payload = start + MIN_BLOCK_SIZE + 2 * sizeof(sf_header);
    uintptr_t epilogue = end - sizeof(sf_header);

    if (addr < first_payload || addr >= epilogue) return false;

    sf_block *block = (sf_block *)(addr - sizeof(sf_header));
    size_t size = get_block_size(block);

    if (size < MIN_BLOCK_SIZE || size % ALIGN_SIZE) return false;
    if (size > epilogue - (uintptr_t)block) return false;
    if (!is_allocated(block) || is_in_quick_list(block)) return false;
    if (get_payload_size(block) > size - BLOCK_OVERHEAD) return false;
    if (*get_footer(block) != block->header) return false;

    return true;
}

static void flush_quick_list(int idx) {
    sf_block *block;
    while ((block = pop_quick_list(idx))) {
        size_t size = get_block_size(block);
        write_block(block, size, 0, false, false);

        block = coalesce(block);
        insert_free_block(block);
    }

}

static void push_quick_list(sf_block *block, int idx) {
    if (sf_quick_lists[idx].length >= QUICK_LIST_MAX) flush_quick_list(idx);

    size_t size = get_block_size(block);

    write_block(block, size, 0, true, true);

    block->body.links.next = sf_quick_lists[idx].first;

    sf_quick_lists[idx].first = block;
    sf_quick_lists[idx].length++;
}

static sf_block *pop_quick_list(int idx) {
    sf_block *block = sf_quick_lists[idx].first;
    if (!block) return NULL;

    sf_quick_lists[idx].first = block->body.links.next;
    sf_quick_lists[idx].length--;

    block->body.links.next = NULL;
    return block;
}

static void record_allocation(sf_block *block) {
    current_payload += get_payload_size(block);
    current_allocated_size += get_block_size(block);

    update_peak_payload();
}

static void record_deallocation(sf_block *block) {
    current_payload -= get_payload_size(block);
    current_allocated_size -= get_block_size(block);
}

static void update_peak_payload(void) {
    if (current_payload > peak_payload) peak_payload = current_payload;
}




















