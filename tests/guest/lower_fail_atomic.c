/* xdlower must refuse atomics, naming the function. */
int g_counter;
int guest_atomic(void) { return __atomic_fetch_add(&g_counter, 1, __ATOMIC_SEQ_CST); }
