int LinkTestAdd(int first, int second)
{
    return first + second;
}

int (*const link_test_table[])(int, int) = {LinkTestAdd};
