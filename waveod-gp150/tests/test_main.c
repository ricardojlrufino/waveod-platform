/*
 * Host unit tests of the GP-150's parts (the checks' macros: waveOD's tests/test.h).
 *
 *   build/host/gp150-tests
 */
#include "test.h"
#include <stdio.h>

int test_failures, test_checks;

void test_bt(void);
void test_vfx(void);

int main(void)
{
    test_bt();
    test_vfx();
    printf("%d checks, %d failed\n", test_checks, test_failures);
    return test_failures ? 1 : 0;
}
