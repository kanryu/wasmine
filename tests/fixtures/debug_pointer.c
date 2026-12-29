int pointer_answer(void)
{
    int value = 7;
    int *ptr = &value;
    if (ptr == &value)
        return *ptr;
    return value;
}
