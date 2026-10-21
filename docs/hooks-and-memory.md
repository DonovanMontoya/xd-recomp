# Hooks and guest memory

The XD mod intercepts selected guest addresses. Most enhancements change a
function argument, its result, or game data in RAM, then let the original code
continue. A few use replacement callbacks. None of these mechanisms requires
writing a branch instruction into the retail executable.

The descriptor is returned by `moderngekko_get_mod()` in
[`camera.c`](../frontend/camera.c). Its identity is `xd.widescreen`, version
`0.3.0`, for `GXXE01`. The historical identifier is retained because the loader
integration uses that exact identity. It is separate from Settings version 0.6.0.
Changing it without updating the loader policy changes how callbacks behave.

## Three interception mechanisms

| Mechanism | Use | Control-flow responsibility |
| --- | --- | --- |
| Entry/instruction hook | Inspect or adjust state before the selected guest instruction | Runtime resumes original execution |
| Return hook | Adjust state after a hooked function returns | Loader tracks the return boundary |
| Function replacement | Supply behavior instead of the original entry | Callback must leave a valid next PC/state |

The names come from [`mod_abi.h`](../lib/ModernGekko/include/moderngekko/mod_abi.h).
A hook address can be inside a function, not just at its first instruction.
That is useful when the right value exists in a caller's register only after
a particular call. It also makes instruction boundaries and register lifetimes
part of the hook's contract.

For example, the catch hook changes r20 inside `WS_BALL_THROW`, after the game
has calculated a catch value and before it derives the shake threshold. A generic
function-entry argument description would not explain r20 there. The EXP hook
adjusts a base-yield result at the reward call site, preserving later game-side
distribution and multipliers.

## Register preservation is explicit

The upstream loader restores saved CPU state around ordinary hooks. A callback
that writes an argument register can therefore appear to run successfully while
its change is discarded.

The local [`hooks.cmake`](../frontend/hooks.cmake) builds a modified loader copy.
For the exact XD descriptor above, [`xd_restore_hook`](../frontend/hook_registers.hpp)
restores the saved state, then copies these changed fields back:

- Integer registers r3–r10, used for arguments/results.
- Integer registers r14–r31, needed for caller locals at instruction hooks.
- Floating-point registers f1–f8 and their corresponding `ps1` values.

Stack, small-data bases r2/r13, control/status fields, and the remaining saved
CPU fields retain runtime ownership under this hook restoration policy. It is
not permission for an ordinary hook to redirect PC or LR. Non-XD mods retain
the upstream restoration behavior. Guest memory writes persist independently
of register restoration; restoring `CPUState` does not undo bytes written to RAM.

This hook policy is distinct from function replacement. For example, a small
replacement time getter writes its result and sets `pc = lr`. Conditional
replacements in gameplay use `enter_or_return()`: on a skip they return to LR;
otherwise they emulate the original `stwu r1,-N(r1)` stack-frame instruction and
continue at `pc + 4`. The helper checks that exact prologue form and aborts on
an unexpected instruction. It cannot safely stand in for arbitrary functions.

## Why registering a hook is insufficient

The fallback JIT can execute a block containing a hook address without returning
to the dispatch point at that instruction. This was observed with item-use
hooks. Changing a hook's C body cannot repair a call that never happens.

The current workaround requests interpreter execution for selected original
function ranges and callers. The interpreter exposes instruction boundaries.
The mod assembles `STATICRECOMP_FALLBACK_RANGES` before core startup, preserving
any user-supplied ranges. The core reads it during initialization; it is not a
live settings channel.

[`gameplay_hooks()`](../frontend/gameplay.c) adds gameplay-specific ranges.
[`camera_interpret()`](../frontend/camera.c) examines the final descriptor and
selects corresponding rows from [`camera_ranges.h`](../frontend/camera_ranges.h).
Selecting from the descriptor avoids a second set of option guards that could
drift away from the actual registered callbacks. The range buffer has an
explicit capacity check, and the environment merge allocates enough space for
existing and newly selected ranges.

There is a performance cost. A shared timing helper can have dozens of callers;
requesting instruction stepping for those callers can affect much more work
than a single callback. Range selection is conditional, but it is not free.
Enabling an enhancement can increase fallback execution even if it adds very
little host-side arithmetic.

## Reproducing the range list

[`camera_ranges_audit.py`](../tests/camera_ranges_audit.py) reads the verified DOL
and decomp symbol extents. It decodes direct conditional and unconditional
branches in executable sections and associates branch sites with their owning
functions. It emits the hooked function's range plus directly branching callers.

```sh
python3 tests/camera_ranges_audit.py /path/to/input-checkout --check
```

The input checkout currently must contain both
`extracted/GXXE01/sys/main.dol` and
`.cache/review-xd-decomp/config/GXXE01/symbols.txt`. These private/research inputs
are not supplied by a plain clone. The header records addresses and extents,
not copies of original instructions.

The audit does not discover every indirect caller or prove runtime hook hits.
An indirect VI callback is especially important for the retrace hook. Treat
the generated list as a reproducible direct-call analysis, then measure the
relevant callback in the running game. The unit test checks defaults, options,
pairs, all-options capacity, and preserved user ranges; that is policy coverage,
not a substitute for execution evidence.

## Guest addresses are not host pointers

The local `guest()` helper accepts addresses in the expected cached main-RAM
region, masks the offset, and checks the requested size against `ram_size` before
returning `cpu->ram + offset`. It is a narrow helper for known XD RAM data,
not a general guest MMU implementation. Do not send MMIO, arbitrary aliases, or
EXRAM through it and assume equivalent behavior.

`read32`, `read16`, `store32`, and `write16` decode/encode big-endian bytes.
`read_float` and `write_float` move the bit representation through an integer
with `memcpy`. Casting a guest address to a host pointer would skip mapping and
bounds checks. Casting guest bytes to a native C++ struct can also introduce
wrong byte order, pointer width, padding, alignment, and bitfield layout.

For example, `Hero + 0x30 + slot * 0xC4` locates a party record in guest RAM.
That arithmetic is only useful after the active save/Hero base and slot have
been validated. A plausible species ID is not sufficient evidence that an
arbitrary address is a writable party record.

## Adding a hook

1. Identify the retail function or instruction and its caller context. Record
   the address, expected register values, and why that boundary owns the behavior.
2. Check the original bytes and decomp evidence. Confirm the input DOL identity;
   don't transfer addresses from another region or revision.
3. Choose a hook or replacement based on control flow. Use a return hook only
   after checking the loader's PC/register convention at return.
4. Add narrowly bounded pointer/value checks and original/off behavior. Preserve
   status, stack, pause, elapsed-time, and unrelated callers as appropriate.
5. Add interpreter coverage and update the range audit where needed. A source
   call graph alone cannot establish JIT observability.
6. Test the transformation, then run the actual feature and compare with the
   original option. Record hook activity, frames, and native/fallback counters.

If the feature works only because a code chunk was rejected, record that too.
“The callback ran” and “the callback caused the intended game behavior” are two
different observations.
