#include <criterion/criterion.h>
#include <errno.h>
#include <signal.h>
#include "debug.h"
#include "sfmm.h"
#define TEST_TIMEOUT 15

/*
 * Assert the total number of free blocks of a specified size.
 * If size == 0, then assert the total number of all free blocks.
 */
void assert_free_block_count(size_t size, int count) {
    int cnt = 0;
    for(int i = 0; i < NUM_FREE_LISTS; i++) {
        sf_block *bp = sf_free_list_heads[i].body.links.next;
        while(bp != &sf_free_list_heads[i]) {
	    if(size == 0 || size == ((bp->header ^ sf_magic()) & ~0xffffffff0000000f))
	        cnt++;
	    bp = bp->body.links.next;
	}
    }
    if(size == 0) {
	cr_assert_eq(cnt, count, "Wrong number of free blocks (exp=%d, found=%d)",
		     count, cnt);
    } else {
	cr_assert_eq(cnt, count, "Wrong number of free blocks of size %ld (exp=%d, found=%d)",
		     size, count, cnt);
    }
}

/*
 * Assert the total number of quick list blocks of a specified size.
 * If size == 0, then assert the total number of all quick list blocks.
 */
void assert_quick_list_block_count(size_t size, int count) {
    int cnt = 0;
    for(int i = 0; i < NUM_QUICK_LISTS; i++) {
	sf_block *bp = sf_quick_lists[i].first;
	while(bp != NULL) {
	    if(size == 0 || size == ((bp->header ^ sf_magic()) & ~0xffffffff0000000f))
		cnt++;
	    bp = bp->body.links.next;
	}
    }
    if(size == 0) {
	cr_assert_eq(cnt, count, "Wrong number of quick list blocks (exp=%d, found=%d)",
		     count, cnt);
    } else {
	cr_assert_eq(cnt, count, "Wrong number of quick list blocks of size %ld (exp=%d, found=%d)",
		     size, count, cnt);
    }
}

Test(sfmm_basecode_suite, malloc_an_int, .timeout = TEST_TIMEOUT) {
	sf_errno = 0;
	size_t sz = sizeof(int);
	int *x = sf_malloc(sz);

	cr_assert_not_null(x, "x is NULL!");

	*x = 4;

	cr_assert(*x == 4, "sf_malloc failed to give proper space for an int!");

	assert_quick_list_block_count(0, 0);
	assert_free_block_count(0, 1);
	assert_free_block_count(4016, 1);

	cr_assert(sf_errno == 0, "sf_errno is not zero!");
	cr_assert(sf_mem_start() + PAGE_SZ == sf_mem_end(), "Allocated more than necessary!");
}

Test(sfmm_basecode_suite, malloc_four_pages, .timeout = TEST_TIMEOUT) {
	sf_errno = 0;

	// We want to allocate up to exactly four pages, so there has to be space
	// for the header and the link pointers.
	void *x = sf_malloc(16316);
	cr_assert_not_null(x, "x is NULL!");
	assert_quick_list_block_count(0, 0);
	assert_free_block_count(0, 0);
	cr_assert(sf_errno == 0, "sf_errno is not 0!");
}

Test(sfmm_basecode_suite, malloc_too_large, .timeout = TEST_TIMEOUT) {
	sf_errno = 0;
	void *x = sf_malloc(151505);

	cr_assert_null(x, "x is not NULL!");
	assert_quick_list_block_count(0, 0);
	assert_free_block_count(0, 1);
	assert_free_block_count(151504, 1);
	cr_assert(sf_errno == ENOMEM, "sf_errno is not ENOMEM!");
}

Test(sfmm_basecode_suite, free_quick, .timeout = TEST_TIMEOUT) {
	sf_errno = 0;
	size_t sz_x = 8, sz_y = 32, sz_z = 1;
	/* void *x = */ sf_malloc(sz_x);
	void *y = sf_malloc(sz_y);
	/* void *z = */ sf_malloc(sz_z);

	sf_free(y);

	assert_quick_list_block_count(0, 1);
	assert_quick_list_block_count(48, 1);
	assert_free_block_count(0, 1);
	assert_free_block_count(3936, 1);
	cr_assert(sf_errno == 0, "sf_errno is not zero!");
}

Test(sfmm_basecode_suite, free_no_coalesce, .timeout = TEST_TIMEOUT) {
	sf_errno = 0;
	size_t sz_x = 8, sz_y = 200, sz_z = 1;
	/* void *x = */ sf_malloc(sz_x);
	void *y = sf_malloc(sz_y);
	/* void *z = */ sf_malloc(sz_z);

	sf_free(y);

	assert_quick_list_block_count(0, 0);
	assert_free_block_count(0, 2);
	assert_free_block_count(224, 1);
	assert_free_block_count(3760, 1);

	cr_assert(sf_errno == 0, "sf_errno is not zero!");
}

Test(sfmm_basecode_suite, free_coalesce, .timeout = TEST_TIMEOUT) {
	sf_errno = 0;
	size_t sz_w = 8, sz_x = 200, sz_y = 300, sz_z = 4;
	/* void *w = */ sf_malloc(sz_w);
	void *x = sf_malloc(sz_x);
	void *y = sf_malloc(sz_y);
	/* void *z = */ sf_malloc(sz_z);

	sf_free(y);
	sf_free(x);

	assert_quick_list_block_count(0, 0);
	assert_free_block_count(0, 2);
	assert_free_block_count(544, 1);
	assert_free_block_count(3440, 1);

	cr_assert(sf_errno == 0, "sf_errno is not zero!");
}

Test(sfmm_basecode_suite, freelist, .timeout = TEST_TIMEOUT) {
        size_t sz_u = 200, sz_v = 300, sz_w = 200, sz_x = 500, sz_y = 200, sz_z = 700;
	void *u = sf_malloc(sz_u);
	/* void *v = */ sf_malloc(sz_v);
	void *w = sf_malloc(sz_w);
	/* void *x = */ sf_malloc(sz_x);
	void *y = sf_malloc(sz_y);
	/* void *z = */ sf_malloc(sz_z);

	sf_free(u);
	sf_free(w);
	sf_free(y);

	assert_quick_list_block_count(0, 0);
	assert_free_block_count(0, 4);
	assert_free_block_count(224, 3);
	assert_free_block_count(1808, 1);

	// First block in list should be the most recently freed block.
	int i = 3;
	sf_block *bp = sf_free_list_heads[i].body.links.next;
	cr_assert_eq(bp, (char *)y - 8,
		     "Wrong first block in free list %d: (found=%p, exp=%p)",
                     i, bp, (char *)y - 8);
}

Test(sfmm_basecode_suite, realloc_larger_block, .timeout = TEST_TIMEOUT) {
        size_t sz_x = sizeof(int), sz_y = 10, sz_x1 = sizeof(int) * 20;
	void *x = sf_malloc(sz_x);
	/* void *y = */ sf_malloc(sz_y);
	x = sf_realloc(x, sz_x1);

	cr_assert_not_null(x, "x is NULL!");
	sf_block *bp = (sf_block *)((char *)x - 8);
	cr_assert((bp->header ^ sf_magic()) & 0x1, "Allocated bit is not set!");
	cr_assert(((bp->header ^ sf_magic()) & ~0xffffffff0000000f) == 96,
		  "Realloc'ed block size (%ld) not what was expected (%ld)!",
		  (bp->header ^ sf_magic()) & ~0xffffffff0000000f, 96);

	assert_quick_list_block_count(0, 1);
	assert_quick_list_block_count(32, 1);
	assert_free_block_count(0, 1);
	assert_free_block_count(3888, 1);
}

Test(sfmm_basecode_suite, realloc_smaller_block_splinter, .timeout = TEST_TIMEOUT) {
        size_t sz_x = sizeof(int) * 20, sz_y = sizeof(int) * 16;
	void *x = sf_malloc(sz_x);
	void *y = sf_realloc(x, sz_y);

	cr_assert_not_null(y, "y is NULL!");
	cr_assert(x == y, "Payload addresses are different!");

	sf_block *bp = (sf_block *)((char *)x - 8);
	cr_assert((bp->header ^ sf_magic()) & 0x1, "Allocated bit is not set!");
	cr_assert(((bp->header ^ sf_magic()) & ~0xffffffff0000000f) == 96,
		  "Realloc'ed block size (%ld) not what was expected (%ld)!",
		  (bp->header ^ sf_magic()) & ~0xffffffff0000000f, 96);

	// There should be only one free block.
	assert_quick_list_block_count(0, 0);
	assert_free_block_count(0, 1);
	assert_free_block_count(3952, 1);
}

Test(sfmm_basecode_suite, realloc_smaller_block_free_block, .timeout = TEST_TIMEOUT) {
        size_t sz_x = sizeof(double) * 8, sz_y = sizeof(int);
	void *x = sf_malloc(sz_x);
	void *y = sf_realloc(x, sz_y);

	cr_assert_not_null(y, "y is NULL!");

	sf_block *bp = (sf_block *)((char *)x - 8);
	cr_assert((bp->header ^ sf_magic()) & 0x1, "Allocated bit is not set!");
	cr_assert(((bp->header ^ sf_magic()) & ~0xffffffff0000000f) == 32,
		  "Realloc'ed block size (%ld) not what was expected (%ld)!",
		  (bp->header ^ sf_magic()) & ~0xffffffff0000000f, 32);

	// After realloc'ing x, we can return a block of size ADJUSTED_BLOCK_SIZE(sz_x) - ADJUSTED_BLOCK_SIZE(sz_y)
	// to the freelist.  This block will go into the main freelist and be coalesced.
	// Note that we don't put split blocks into the quick lists because their sizes are not sizes
	// that were requested by the client, so they are not very likely to satisfy a new request.
	assert_quick_list_block_count(0, 0);	
	assert_free_block_count(0, 1);
	assert_free_block_count(4016, 1);
}

//############################################
//STUDENT UNIT TESTS SHOULD BE WRITTEN BELOW
//DO NOT DELETE OR MANGLE THESE COMMENTS
//############################################

//Test(sfmm_student_suite, student_test_1, .timeout = TEST_TIMEOUT) {
//}

Test(sfmm_student_suite, quick_list_reuse, .timeout = TEST_TIMEOUT) {
    void *a = sf_malloc(8);
    void *b = sf_malloc(8);

    cr_assert_not_null(a);
    cr_assert_not_null(b);

    sf_free(a);
    sf_free(b);

    cr_assert_eq(sf_quick_lists[0].length, 2);

    void *c = sf_malloc(16);

    cr_assert_eq(c, b);
    cr_assert_eq(sf_quick_lists[0].length, 1);

    sf_block *block = (sf_block *)((char *)c - 8);
    sf_header header = block->header ^ MAGIC;

    cr_assert(header & THIS_BLOCK_ALLOCATED);
    cr_assert(!(header & IN_QUICK_LIST));
    cr_assert_eq(header >> 32, 16);

    void *d = sf_malloc(8);

    cr_assert_eq(d, a);
    cr_assert_eq(sf_quick_lists[0].length, 0);
    cr_assert_null(sf_quick_lists[0].first);

    assert_free_block_count(3984, 1);
}

Test(sfmm_student_suite, quick_list_flush, .timeout = TEST_TIMEOUT) {
    void *ptrs[QUICK_LIST_MAX + 1];

    for (int i = 0; i <= QUICK_LIST_MAX; ++i) { ptrs[i] = sf_malloc(8); cr_assert_not_null(ptrs[i]); }
    for (int i = 0; i < QUICK_LIST_MAX; ++i) sf_free(ptrs[i]);

    cr_assert_eq(sf_quick_lists[0].length, QUICK_LIST_MAX);

    assert_quick_list_block_count(32, QUICK_LIST_MAX);

    sf_free(ptrs[QUICK_LIST_MAX]);

    cr_assert_eq(sf_quick_lists[0].length, 1);
    cr_assert_eq(sf_quick_lists[0].first, (sf_block *)((char *)ptrs[QUICK_LIST_MAX] - 8));

    assert_quick_list_block_count(0, 1);

    assert_free_block_count(0, 2);
    assert_free_block_count(160, 1);
    assert_free_block_count(3856, 1);
}

Test(sfmm_student_suite, invalid_double_free, .timeout = TEST_TIMEOUT, .signal = SIGABRT) {
    void *ptr = sf_malloc(8);

    cr_assert_not_null(ptr);
    sf_free(ptr);
    sf_free(ptr);
}

Test(sfmm_student_suite, realloc_preserve_payload, .timeout = TEST_TIMEOUT) {

    unsigned char *ptr = sf_malloc(64);

    cr_assert_not_null(ptr);

    for (int i = 0; i < 64; ++i) ptr[i] = (unsigned char)(i + 1);

    unsigned char *expanded = sf_realloc(ptr, 512);

    cr_assert_not_null(expanded);
    cr_assert_neq(expanded, ptr);

    for (int i = 0; i < 64; ++i) cr_assert_eq(expanded[i], i + 1);

    unsigned char *shrunk = sf_realloc(expanded, 24);

    cr_assert_not_null(shrunk);
    cr_assert_eq(shrunk, expanded);

    for (int i = 0; i < 24; ++i) cr_assert_eq(shrunk[i], i + 1);

    sf_block *block = (sf_block *)((char *)shrunk - 8);
    sf_header header = block->header ^ MAGIC;

    cr_assert_eq(header >> 32, 24);
    cr_assert_eq(header & 0xFFFFFFF0ULL, 48);
}

Test(sfmm_student_suite, memory_statistics, .timeout = TEST_TIMEOUT) {
    cr_assert_float_eq(sf_fragmentation(), 0.0, 1e-9);
    cr_assert_float_eq(sf_utilization(), 0.0, 1e-9);

    void *a = sf_malloc(16);

    cr_assert_not_null(a);

    cr_assert_float_eq(sf_fragmentation(), 16.0 / 32, 1e-9);
    cr_assert_float_eq(sf_utilization(), 16.0 / 4096, 1e-9);

    void *b = sf_malloc(100);

    cr_assert_not_null(b);

    cr_assert_float_eq(sf_fragmentation(), 116.0 / 160, 1e-9);
    cr_assert_float_eq(sf_utilization(), 116.0 / 4096, 1e-9);

    sf_free(a);

    cr_assert_float_eq(sf_fragmentation(), 100.0 / 128, 1e-9);
    cr_assert_float_eq(sf_utilization(), 116.0 / 4096, 1e-9);

    void *resized = sf_realloc(b, 50);

    cr_assert_eq(resized, b);

    cr_assert_float_eq(sf_fragmentation(), 50.0 / 80, 1e-9);
    cr_assert_float_eq(sf_utilization(), 116.0 / 4096, 1e-9);

    void *c = sf_malloc(8);

    cr_assert_eq(c, a);

    cr_assert_float_eq(sf_fragmentation(), 58.0 / 112, 1e-9);
    cr_assert_float_eq(sf_utilization(), 116.0 / 4096, 1e-9);

    sf_free(c);
    sf_free(resized);

    cr_assert_float_eq(sf_fragmentation(), 0.0, 1e-9);
    cr_assert_float_eq(sf_utilization(), 116.0 / 4096, 1e-9);
}
