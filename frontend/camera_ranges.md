# Camera hook observation (retail USA)

`camera_ranges.h` contains symbol extents for every hook/replacement registered in
`camera.c`, plus functions with original direct branches to those extents. The
entry/return hooks share one address row. Selection uses the final descriptor,
so option guards (including Companion-only battle tracking) cannot drift from
range guards. Gameplay ranges and user-provided fallback ranges are retained.
The all-off descriptor adds no ranges. Range overflow fails explicitly.

Audit/reproduce with:

```
python tests/camera_ranges_audit.py PATH_TO_INPUT_CHECKOUT --check
```

The input checkout supplies `extracted/GXXE01/sys/main.dol` and
`.cache/review-xd-decomp/config/GXXE01/symbols.txt` (published decomp main
`a2172d0`). The audit verifies SHA-1
`ff9e752ead9914af0b363ae6c831a34ccce189d2`, reads function sizes, and decodes
relative/absolute conditional and unconditional direct branches in DOL text.
No original instructions or generated game code are stored in the header.
Remove `--check` to regenerate after auditing symbol changes.

Indirect calls are not guessed: the target function range covers dispatch into
that function; direct callers also cover the call and return boundary. This is
the existing interpreter workaround, not a fix to the fallback JIT. It can cost
performance, particularly for widely used timing/audio functions. It does not
change guest code, hook bodies, registers, VI timing, audio rate, or preview
labels. Static range/callback tests cannot establish actual runtime observation
or performance; verify hook activity and native/fallback counters in game on a
supported host before claiming success.

The runtime integration in `performance.cmake` sorts and merges the configured
ranges once, then uses binary search for membership. The native burst first
rejects 64-byte pages absent from a small hashed filter; collisions still use
the exact search. Non-REL modules retain direct chunk lookup even with forced
ranges present. This preserves the exact covered addresses, including user
ranges, and avoids repeated range scans and relocation resolution. It does not
remove the interpreter workaround. See
[performance investigation](../docs/performance.md) for measured Mac results.

`camera_ranges_test.c` exercises defaults, each option, every option pair, all
options, fast/instant text, preserved user ranges, descriptor capacity, and
absence of unrelated camera ranges. Compile with the ModernGekko include path
and `-lm`, as for `enhancements_test.c`. No disc is needed for these C tests;
the separate audit needs the ignored original DOL and decomp symbol inputs.
