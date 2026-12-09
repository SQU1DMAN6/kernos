int main (
    void
)
{
    __asm__ volatile("movb (%%rax), %%al" ::"a"(0UL)
                     : "memory");
    return 1;
}
