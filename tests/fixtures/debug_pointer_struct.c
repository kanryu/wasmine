struct Point {
    int x;
    int y;
};

int pointer_struct_answer(void)
{
    struct Point point = {3, 4};
    struct Point *ptr = &point;
    return ptr->y;
}
