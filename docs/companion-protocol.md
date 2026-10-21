# Companion protocol and gameplay edits

The Companion is a page in the settings process. It does not attach a debugger
or map guest RAM into the launcher. The XD mod reads game state on the game side
and exchanges small text files with the launcher under the dedicated user
directory. The protocol is local, unversioned, and designed for one launcher and
one game process.

Implementation: [`gameplay.c`](../frontend/gameplay.c), from the “Live companion”
section onward, and `send_request()`/Companion UI in
[`main.cpp`](../frontend/main.cpp).

## Two different command channels

Do not confuse the Companion with runtime automation. They have different
owners and purposes:

| Channel | Producer/consumer | Purpose |
| --- | --- | --- |
| `Live/state.txt`, `request.txt`, `result.txt` | XD mod and launcher | Party/battle views and guarded gameplay actions |
| Automation directory `commands/*.txt` | Launcher/test tools and runtime | Screenshots, memory inspection, pad input, save states |

The launcher exports `XD_LIVE_DIR` before spawning the game. The mod registers
`live_tick` on XD's per-frame anti-Action-Replay task at `0x8005C914`. Every
twentieth callback, it consumes a request if present and publishes state. This
is a count of callbacks, not a guaranteed wall-clock polling interval.

## Request lifecycle

The launcher checks whether `request.txt` already exists. If it does, it refuses
another request and reports that the game is still handling the previous one.
Otherwise it writes `request.tmp`, then renames it to `request.txt`.

On its next eligible tick the mod reads up to 2047 bytes, closes and removes
`request.txt`, and dispatches the request. A human-readable response is written
to `result.txt`. It then writes a new state snapshot to `state.txt.tmp` and
renames it to `state.txt` after a successful close. The launcher reads that state
for display.

This avoids exposing a half-written request/state file during the intended
same-filesystem flow. It is not a transactional RPC system: there are no request
IDs, durable queue, structured error codes, or exactly-once guarantee. A malformed
request can return without a new result, and a crash after consuming a request
can lose it. `result.txt` is not a correlated acknowledgement. Don't build a
multi-client editor on these assumptions without extending the protocol.

The normal launcher launch path removes stale `state.txt`, `request.txt`, and
`result.txt` first. The move-name file has a separate lifecycle. Direct
`./xd run` setup and external tools should not assume all launcher housekeeping
has run.

## State files

`state.txt` uses INI sections and `key=value` lines. Several values contain
pipe-delimited fields. There is no general escaping scheme for delimiters.
Names come from the game's message tables; the launcher does not ship a second
Pokémon/move-name database.

| Section/key | Fields or meaning |
| --- | --- |
| `[Game] ready` | Active Hero/first-party lookup passed the current readiness check |
| `battle` | Current battle predicate |
| `walls`, `walls_available` | Live switch and whether its hook was enabled at launch |
| `money`, `coupons` | Current Hero values |
| `[Party] partyN` | Species name, nickname, level, HP, max HP, nature, shiny, ability slot, heart gauge; then six IVs, six EVs, four `id:name` moves |
| `[Battle] fighterN` | Side label, species name, level, HP, max HP, Shadow flag, Shadow status |
| `[Battle] moveN` | Name, type, power, accuracy, category, current PP, base PP, effectiveness |
| `[Shadows] shadowN` | Species name, status, heart gauge, deck worth value, Miror B. marker |

Party fields use HP, Attack, Defense, Sp. Atk, Sp. Def, Speed order for IVs/EVs.
Empty or invalid slots are omitted, so keys need not be contiguous. Negative
heart-gauge values are used where the normal gauge display is not applicable.
Shadow status is decoded as unseen, seen, lost to Miror B., snagged, or purified.

The battle writer chooses the first valid player active slot and first valid
opponent for its move-effectiveness view. This is not a full targeting simulator
for every doubles action. Ordinary effectiveness uses current type fields;
Shadow moves use their special Shadow/non-Shadow relationship. It does not
promise to model every ability, immunity, field condition, or move exception.

`moves.txt` is a separate `[Moves]` ID/name table, published after sufficient
message data is available. The writer omits the special move range used by its
editor restrictions. Treat it as runtime-derived display data, not a stable
wire-format specification for all game versions.

## Supported requests

Requests are newline-separated key/value text, without an INI section header:

```text
command=walls
value=0
```

`walls` is a live runtime switch and is handled before the save-edit battle
guard. It only enables collision skipping if the wall hook was made available
at launch. Turning this switch on cannot dynamically register a missing hook.

`max_money` sets both money and coupons to 9,999,999. `purify_party` opens eligible
party heart gauges; it does not complete the Relic Stone process and excludes
the special Shadow record handled by the implementation. Both require an active
Hero and no active battle.

`edit` requires all of the following fields:

| Key | Meaning |
| --- | --- |
| `slot` | Zero-based party slot, 0–5 |
| `nature` | Nature index, 0–24 |
| `shiny` | Zero or nonzero request |
| `ability` | First or second ability slot |
| `ivs` | Six comma-separated integers, each 0–31 |
| `evs` | Six comma-separated integers, each 0–255, total at most 510 |
| `moves` | Four move IDs; empty entries use zero |

These are implementation details for contributors, not an invitation to bypass
the launcher. Use a backup and the intended UI. The parser is small, has no
schema/version negotiation, and is not hardened as an interface for untrusted
remote input.

## What the editor verifies before writing

Save edits are refused during battle because the battle subsystem uses its own
copies of Hero/Pokémon data and later copies results back. Writing the ordinary
party at that time can be overwritten or conflict with battle state.

For a party edit, the mod checks the slot, species lookup, flags, and current
stored stats. It recalculates the six stats using species base stats, level,
IVs, EVs, and nature. If any stored stat disagrees, it refuses the edit before
changing the record. This is a useful check that the layout/formula agree with
the current object; it is not comprehensive save legality or provenance checking.

The calculation preserves Gen III integer rounding. For each stat, the core is
`floor((2*base + IV + floor(EV/4))*level/100)`. HP adds level and 10, with the
base-HP-one special case. Other stats add 5 and then apply the nature multiplier.
Nature indexing uses a different stat order from the stored six-stat array;
the mapping in `calculate_stats()` handles that explicitly.

The editor rejects duplicate nonzero moves, a set containing no move, invalid
move records, excluded special moves, unavailable second abilities, and
unpurified Shadow Pokémon. Changed moves receive base PP and zero PP boosts.
Unchanged moves retain their existing PP data.

Nature is personality modulo 25. Shininess depends on the trainer ID and
personality halves. `reroll_personality()` searches for a matching value while
preserving the low personality byte used for gender. This is a potentially
substantial synchronous search, not a background operation. Recalculation then
updates stats and adjusts current HP by the max-HP difference, keeping a fainted
Pokémon fainted and clamping living HP to the new range.

The result is a live memory edit. The player must save normally to persist it.
There is no automatic disk-save transaction or per-edit rollback log.

## Record layouts and future exchange

The party stride is `0xC4`; the active Hero starts at save base `+0x140`, and
party data starts at Hero `+0x30`. The game stores multi-byte fields big-endian.
Battle wrapper records have different layouts and must not be exported as party
records. Bounds-checked endian helpers are required even on a 64-bit host.

PKHeX-compatible `.xk3` export/import is planned, not implemented by this text
protocol. The shared decomp layouts remove much offset-discovery work, but an
import still needs a pinned external format, validation, preview/apply behavior,
and recovery rules. Raw host structs and pointers are not a file format.
