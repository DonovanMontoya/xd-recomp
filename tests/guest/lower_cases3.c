/* Hook-manifest self-test unit: tests/guest/hooks_selftest.txt applies to it in
 * `xdlower -prepare`, and tests/guest/lower_test.cpp defines the host hooks and
 * checks that every use reaches them and that the originals still run. */

int hook_counter; /* the originals count their runs here */

/* wrap hook_target: every use reaches the host's xdg_hook_target. */
int hook_target(int x)
{
    hook_counter++;
    return x * 10;
}

/* An intra-unit call that -O2 would otherwise inline. */
int hook_intra(int x) { return hook_target(x) + 1; }

/* Address-taken uses: a static initializer and a function value. */
typedef int (*hook_fn)(int);
hook_fn g_hook_pointer = hook_target;
int hook_via_pointer(int x) { return g_hook_pointer(x); }
hook_fn hook_address(void) { return hook_target; }

/* wrap lower_cases3::scale_static: a static the caller would inline. */
static int scale_static(int x)
{
    hook_counter += 100;
    return x + 5;
}
int hook_static_caller(int x) { return scale_static(x) * 2; }

/* redirect lower_cases3::redirect_caller -> hook_source: only the call written in
 * redirect_caller is redirected, and it stays redirected after -O2 inlines
 * redirect_caller (and hook_source) into hook_redirect_outer. */
int hook_source(void) { return 7; }
static int redirect_caller(int x) { return hook_source() + x; }
int hook_redirect_outer(int x) { return redirect_caller(x) * 3; }
int hook_source_direct(void) { return hook_source(); }

/* export lower_cases3::hidden_state: never written by guest code, so -O2 would fold
 * it to a constant if it stayed internal; exported, host writes are seen. */
static int hidden_state = 42;
int hook_read_hidden(void) { return hidden_state; }
