#include <stdio.h>

int LinkTestAdd(int first, int second);
extern int (*const link_test_table[])(int, int);

int main(void)
{
    printf("link-sum %d link-table %d\n", LinkTestAdd(20, 22), link_test_table[0](40, 2));
    return 0;
}
