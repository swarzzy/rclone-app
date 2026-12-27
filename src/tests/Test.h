#pragma once

// Unit tests. A test is a function that runs checks. A failed check prints one line
// and the test goes on (Expect) or returns (Require).
//
//     Test(BaseArrayCount)
//     {
//         u32 values[7] = {0};
//         ExpectEq(ArrayCount(values), 7);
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

#define Expect(condition) testCheck((condition) != 0, __FILE__, __LINE__, #condition)
// NOTE: ExpectEq compares as i64: integers, enums, pointer differences. Floats would be truncated.
#define ExpectEq(a, b) testCheckEq((i64)(a), (i64)(b), __FILE__, __LINE__, #a, #b)
// NOTE: Require returns from the function it is written in, so it stops the test only in the test body.
#define Require(condition) do { if (!Expect(condition)) { return; } } while (0)

b32 testCheck(b32 isPassed, const char* file, i32 line, const char* expression);
b32 testCheckEq(i64 a, i64 b, const char* file, i32 line, const char* expressionA, const char* expressionB);
