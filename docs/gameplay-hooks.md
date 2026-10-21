# Gameplay option implementation

The gameplay options operate at selected XD routines and call sites. They are
not a general Action Replay interpreter or a collection of permanent executable
patches. [`gameplay.c`](../frontend/gameplay.c) is included by `camera.c`, so the
enhancement library shares address helpers, battle tracking, reporting, and one
descriptor. All gameplay options default off.

The table below describes the current transformation, not its gameplay test
status. Later-game acceptance gaps are listed in [player features](player-features.md).

| Option | Intervention | Why that boundary matters |
| --- | --- | --- |
| Catch multiplier | Changes r20 at `0x80219558` inside `WS_BALL_THROW` | Changes the computed catch value before shake-threshold calculation |
| Snag retry | Caps damage at current HP minus one in `WS_HP_DEC` | Keeps an eligible enemy Shadow Pokémon alive while balls remain |
| Purification speed | Multiplies negative delta at `pokemonAddDp` | Uses the common gauge-reduction path across several activities |
| EXP multiplier | Scales base yield at the reward call site | Leaves later distribution and other game multipliers in place |
| Shared EXP | Changes the distribution participation result | Leaves the earlier divisor calculation intact |
| HM forgetting | Clears three selected HM-check results | Covers menu, level-up, and script paths without changing field use |
| Infinite items | Skips/removes decrements only in selected use contexts | Selling, tossing, depositing, held-item transfers, and story removals remain separate |
| Keep money/coupons | Skips positive spending amounts in selected routines | Negative amounts represent additions and still run normally |
| No Poke Spot encounters | Returns from the per-step appearance routine | Suppresses that encounter roll, not every battle source |
| Walk through walls | Clears the player's wall-test result | Leaves ground height and event triggers running |

## Catching and snag retry

The game derives a shake threshold from the catch value. The hook scales that
value by 2 or 4, or sets it to `0xFF0000` for guaranteed mode, and clamps it at
that bound. It acts on the low-value branch identified in the original routine;
the Master Ball takes a different path. This is more specific than multiplying
an arbitrary species catch-rate field, and it needs tests across actual throws
and ball behavior.

Snag retry checks current HP, damage, the Shadow record's status, and whether
the player's battle-copy bag contains a ball. It then leaves one HP. Checking
the battle copy matters: ordinary save data and battle state are not the same
object. The available-ball guard also avoids deliberately making an opponent
unkillable when no capture item remains. Test no-ball, already-snagged, normal
opponent, and nonlethal-hit cases as well as a successful retry.

## Purification and EXP

`pokemonAddDp` receives a floating-point change. The hook only multiplies negative
changes, leaving additions untouched. The “open” choice uses a very large
negative multiplier on the next reduction. It still relies on the original
game's gauge handling and completion process; opening the gauge is not the
same action as finishing purification.

EXP choices scale base yield by 2, 4, or 8. The implementation's bound calculation
is tied to the game's intermediate arithmetic. Extending the multiplier menu
without revisiting those bounds could introduce overflow or different rounding.
Shared EXP changes a later eligibility result while leaving the earlier
participant-count division unchanged. It therefore isn't simply the original
award divided among more participants. Test actual recipients and totals,
including fainted/ineligible party members and interactions with other bonuses.

## Conditional function replacement

Several item/money/encounter operations use `enter_or_return()`. A skipped call
sets PC to LR; a normal call explicitly executes the verified stack prologue and
continues after it. Skipping a function can mean its return register also needs
a deliberate value: `item_remove()` sets r3 to zero on its selected battle-use
path. A callback that merely returns from C would not mean “return from the
guest function.”

The call-site filters are deliberate. Infinite field items tracks a use-count
pointer around the selected operation; scents have a separate item/range check.
Broadly suppressing every inventory decrement would also suppress sales and
story progression. If a new item path is missing, identify its ownership and
callers before widening the condition.

## Collision skipping is limited

The wall hook checks the person record before clearing a collision result.
Its live boolean can be changed through the Companion once the hook exists.
It does not provide free flight, terrain creation, or disabled map scripts.
Walking outside valid ground can drop the player below the map; event triggers
still execute. Any safer version needs terrain/caller analysis and in-game
boundary tests, rather than suppressing additional collision functions blindly.

## Verification order

First test that off/default preserves original behavior. Then prove the selected
call site is observed under the current fallback path. Only then measure the
game effect. Finally test exceptions and interactions. For example, an EXP hook
hit during the opening battle demonstrates reachability; it does not prove a
real reward was multiplied and stored correctly. Keep those claims separate
in test reports and release notes.
