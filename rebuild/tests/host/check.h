/* Minimal assertions for host unit tests: each test file is one executable,
 * and its exit status is the CTest result. */
#ifndef CHECK_H
#define CHECK_H

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

static int check_failures;

#define CHECK(cond)                                                             \
    do {                                                                        \
        if (!(cond)) {                                                          \
            fprintf(stderr, "%s:%d: CHECK failed: %s\n", __FILE__, __LINE__,    \
                    #cond);                                                     \
            check_failures++;                                                   \
        }                                                                       \
    } while (0)

#define CHECK_EQ_INT(a, b)                                                      \
    do {                                                                        \
        long long check_a_ = (long long)(a), check_b_ = (long long)(b);         \
        if (check_a_ != check_b_) {                                             \
            fprintf(stderr, "%s:%d: %s == %s failed: %lld != %lld\n", __FILE__, \
                    __LINE__, #a, #b, check_a_, check_b_);                      \
            check_failures++;                                                   \
        }                                                                       \
    } while (0)

#define CHECK_MEM(a, b, n) CHECK(memcmp((a), (b), (n)) == 0)

#define CHECK_DONE()                                                            \
    do {                                                                        \
        if (check_failures) {                                                   \
            fprintf(stderr, "%d check(s) failed\n", check_failures);            \
            return EXIT_FAILURE;                                                \
        }                                                                       \
        return EXIT_SUCCESS;                                                    \
    } while (0)

#endif
