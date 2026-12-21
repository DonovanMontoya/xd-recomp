/* xdlower must refuse a non-void function that falls off its end: MWCC
   returns whatever r3 holds there (MusyX 2.0.3 voiceAllocate relies on it). */
int guest_helper(int);
int guest_missing_return(int x)
{
    if (x > 0) return x;
    guest_helper(x);
}
