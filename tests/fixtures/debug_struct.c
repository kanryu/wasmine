struct Point {
    int x;
    int y;
};

int struct_answer(void)
{
    struct Point point = {3, 4};
    return point.x + point.y;
}
