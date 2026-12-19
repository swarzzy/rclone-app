#pragma once

// Unit tests. A test is a function that runs checks. A failed check prints one line
// and the test goes on (Expect) or returns (Require).
//
//     Test(BaseArrayCount)
//     {
//         u32 a[7] = {0};
//         ExpectEq(ArrayCount(a), 7);
//     }
//
// List every test once in g_Tests (TestMain.c). The tests build fails when the
// list and the Test() count differ, so none is skipped silently.

#include "Base.h"

typedef void TestProc(void);

typedef struct TestCase
{
    const char* name;
    TestProc* proc;
} TestCase;

// NOTE: Each Test() takes one __COUNTER__ value; TestMain.c checks the count against g_Tests.
#define Test(name) enum { testCounter##name = __COUNTER__ }; static void testCase##name(void)
#define TestEntry(name) { #name, testCase##name }

#define Expect(c) testCheck((c) != 0, __FILE__, __LINE__, #c)
// NOTE: ExpectEq compares as i64: integers, enums, pointer differences. Floats would be truncated.
#define ExpectEq(a, b) testCheckEq((i64)(a), (i64)(b), __FILE__, __LINE__, #a, #b)
// NOTE: Require returns from the function it is written in, so it stops the test only in the test body.
#define Require(c) do { if (!Expect(c)) { return; } } while (0)

b32 testCheck(b32 ok, const char* file, i32 line, const char* expr);
b32 testCheckEq(i64 a, i64 b, const char* file, i32 line, const char* exprA, const char* exprB);
