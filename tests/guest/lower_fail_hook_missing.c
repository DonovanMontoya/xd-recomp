/* tests/guest/hooks_fail.txt wraps guest_hook_mispelled, which this unit does not
 * define: xdlower -prepare must fail and name the rule and the symbol. */
static int guest_hook_misspelled(int x) { return x + 1; }
int guest_hook_user(int x) { return guest_hook_misspelled(x); }
