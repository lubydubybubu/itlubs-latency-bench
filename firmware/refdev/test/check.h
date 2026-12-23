/* Minimal check macro shared by the refdev host tests. */
#pragma once
#include <stdio.h>
#include <stdlib.h>

static const char *check_case = "";

#define CASE(name) (check_case = (name))
#define CHECK(cond)                                                                                 \
    do {                                                                                            \
        if (!(cond)) {                                                                              \
            fprintf(stderr, "FAIL %s:%d (%s): %s\n", __FILE__, __LINE__, check_case, #cond);         \
            exit(1);                                                                                \
        }                                                                                           \
    } while (0)
#define CHECK_EQ(a, b)                                                                              \
    do {                                                                                            \
        long long a_ = (long long)(a), b_ = (long long)(b);                                         \
        if (a_ != b_) {                                                                             \
            fprintf(stderr, "FAIL %s:%d (%s): %s == %s (%lld != %lld)\n", __FILE__, __LINE__,        \
                    check_case, #a, #b, a_, b_);                                                    \
            exit(1);                                                                                \
        }                                                                                           \
    } while (0)
