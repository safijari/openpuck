// check.h -- assertion helpers shared by the xboxbt suites.
#pragma once
#include <stdio.h>
#include <string.h>

static int g_fails;

#define CHECK(cond)                                                   \
	do {                                                          \
		if (!(cond)) {                                        \
			g_fails++;                                    \
			printf("FAIL %s:%d: %s\n", __FILE__, __LINE__, \
			       #cond);                                \
		}                                                     \
	} while (0)

#define CHECK_EQ(a, b)                                                    \
	do {                                                              \
		long long va = (long long)(a), vb = (long long)(b);       \
		if (va != vb) {                                           \
			g_fails++;                                        \
			printf("FAIL %s:%d: %s (%lld) != %s (%lld)\n",    \
			       __FILE__, __LINE__, #a, va, #b, vb);       \
		}                                                         \
	} while (0)

static inline int finish(const char *name)
{
	printf("%s: %s\n", g_fails ? "FAIL" : "PASS", name);
	return g_fails != 0;
}
