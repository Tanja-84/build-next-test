/*
 * bn_test.h — минимальный тестовый каркас без зависимостей.
 * Один исполняемый файл на модуль. Код возврата 0 — успех. Запускается через CTest
 * нативно и под node (wasm), поэтому каждый тест работает на обеих платформах.
 */
#ifndef BN_TEST_H
#define BN_TEST_H

#include <stdio.h>
#include <stdint.h>
#include <inttypes.h>

static int bn_test_failures = 0;
static int bn_test_checks   = 0;

#define BN_CHECK(cond) do { \
    ++bn_test_checks; \
    if (!(cond)) { ++bn_test_failures; \
        fprintf(stderr, "%s:%d: CHECK FAILED: %s\n", __FILE__, __LINE__, #cond); } \
} while (0)

#define BN_CHECK_EQ_I64(a, b) do { \
    int64_t va_ = (int64_t)(a), vb_ = (int64_t)(b); ++bn_test_checks; \
    if (va_ != vb_) { ++bn_test_failures; \
        fprintf(stderr, "%s:%d: %s == %s failed: %" PRId64 " != %" PRId64 "\n", \
                __FILE__, __LINE__, #a, #b, va_, vb_); } \
} while (0)

#define BN_CHECK_EQ_U64(a, b) do { \
    uint64_t va_ = (uint64_t)(a), vb_ = (uint64_t)(b); ++bn_test_checks; \
    if (va_ != vb_) { ++bn_test_failures; \
        fprintf(stderr, "%s:%d: %s == %s failed: 0x%016" PRIx64 " != 0x%016" PRIx64 "\n", \
                __FILE__, __LINE__, #a, #b, va_, vb_); } \
} while (0)

#define BN_RUN(fn) do { fn(); } while (0)

#define BN_TEST_MAIN_END() do { \
    if (bn_test_failures) { fprintf(stderr, "FAILED: %d of %d checks\n", bn_test_failures, bn_test_checks); return 1; } \
    printf("OK: %d checks\n", bn_test_checks); return 0; \
} while (0)

#endif /* BN_TEST_H */
