// The C++ form of lower_fail_return.c: with -fno-strict-return the missing
// return is an undefined value that xdlower names, not unreachable code.
int guest_helper_cxx(int);
int guest_missing_return_cxx(int x)
{
    if (x > 0) return x;
    guest_helper_cxx(x);
}
