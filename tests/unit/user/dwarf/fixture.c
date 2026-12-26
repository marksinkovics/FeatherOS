struct point
{
    int x;
    int y;
};

struct shape
{
    char name[8];
    struct point origin;
    double scale;
    struct point* next;
    unsigned flags;
    _Bool visible;
};

enum color
{
    Red,
    Green = 5,
    Blue
};

int counter = 7;
const char* greeting = "hello";
int values[4] = {10, 20, 30, 40};

__attribute__((noinline)) int add(int left, int right)
{
    int sum = left + right;
    {
        int scoped = sum * 2;
        counter += scoped;
    }
    return sum;
}

__attribute__((noinline)) int compute(struct shape* shape, enum color color)
{
    int total = 0;
    for (int index = 0; index < 4; ++index)
    {
        total = add(total, values[index]);
    }
    shape->origin.x = total;
    return total + (int)color;
}

int main(void)
{
    struct shape shape;
    shape.name[0] = 'b';
    shape.name[1] = 'o';
    shape.name[2] = 'x';
    shape.name[3] = 0;
    shape.origin.x = 1;
    shape.origin.y = 2;
    shape.scale = 1.5;
    shape.next = 0;
    shape.flags = 3;
    shape.visible = 1;
    int result = compute(&shape, Green);
    return result;
}

void _start(void)
{
    main();
    for (;;)
    {
    }
}
