struct Inner {
    int x;
    int y;
};

struct Outer {
    struct Inner inner;
    int z;
};

int nested_answer(void)
{
    struct Outer value = {{1, 2}, 3};
    return value.inner.x;
}
