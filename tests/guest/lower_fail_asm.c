/* xdlower must refuse inline assembly it does not recognize, naming the function. */
unsigned int guest_unknown_asm(void)
{
    unsigned int v;
    __asm__ volatile("mfspr %0, 1008" : "=r"(v));
    return v;
}
