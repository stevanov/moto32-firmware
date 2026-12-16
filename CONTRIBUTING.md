# Contributing to moto32 firmware

Thanks for helping out. This firmware switches a motorcycle's starter, ignition
and lights, so a mistake here is not just a bug: it can leave a bike without
brake light or start a running engine's starter. Please read the safety rules
below before you change any behaviour.

AI coding agents: read [AGENTS.md](AGENTS.md) as well.

## Fork and upstream

- `moto32/moto32-firmware` is the original project (upstream).
- `stevanov/moto32-firmware` is the fork where fixes and features are
  developed and tested together.
- Tested fixes go back upstream as **one pull request per fix**, based on
  upstream `main`. A fix only goes upstream after it has passed a bench test.

## Branches (Git Flow)

| Branch | What it is |
|---|---|
| `main` | releases only; never commit to it directly |
| `develop` | integration: everything merged here is tested together |
| `feature/<issue>-<name>` | a new feature, one issue |
| `bugfix/<issue>-<name>` | a bug fix, one issue |
| `release/<x.y.z>` | release preparation, see RELEASING.md |

- Every branch belongs to an issue and is **linked** to it, so it shows up
  under the issue's "Development" section. Create it from the issue:
  `gh issue develop <n> --name feature/<n>-<name> --base develop`.
- Branch off `develop`. Exception: a fix meant for an upstream PR branches off
  upstream `main`, so the PR contains only that fix.
- Merge into `develop` with `--no-ff`, so every feature stays visible as one
  merge in the history.
- Keep one branch to one issue. If you find a second problem on the way, file
  an issue for it instead of fixing it on the side.

## Issues

**Type**: what kind of work it is.

| Type | For |
|---|---|
| Bug | something that does not work as it should |
| Feature | new functionality |
| Task | documentation, housekeeping, anything that is not code behaviour |

**Status**: where the work stands.

| Status | Means |
|---|---|
| Backlog | known, not planned yet |
| Todo | planned as one of the next things to do |
| In progress | a branch is open, or the issue is partly built |
| In review | fixed in `develop`, waiting for a test on a real board |
| Done | tested and closed |
| Not planned / Duplicate | closed without doing it |

**Labels** add detail the status cannot give:

- `testing`: fixed in `develop`, waiting for a bench test. Removed when the
  test passes (the issue then goes to Done) or fails (write down what went
  wrong).
- `partial`: only part of the issue is built. The issue description then ends
  with a **Status** section listing what is done and what is not.
- `documentation`: about docs, not code.

Large pieces of work get a parent issue with **sub-issues**, so the parent
shows the progress.

**Description versus comments.** The issue description is the current truth:
when a design changes, a fact turns out different, or an issue gets related to
another one, **edit the description**. Comments are for events only:

- "Fixed on branch `bugfix/5-debounce-inputs` (ba790c7): ..." with what
  changed and which behaviour decisions were made;
- "Merged into `develop` (f06f80b)";
- a follow-up commit, and the closing comment.

A trail of correction comments makes it hard to see what an issue currently
says, so please don't add them.

## Code

### Build

Both board environments must build with **zero warnings**:

```sh
pio run -e moto32-v1 -e moto32-v1-uln
```

`moto32-v1` is the stock v1 board (active-low outputs), `moto32-v1-uln` the v1
with the ULN2803 rework (active-high). Always build both: polarity bugs only
show in one of them.

### Conventions

- **Pins** only come from `include/board.h`. Functions a board does not have
  are `PIN_NC`, and every helper skips `PIN_NC`.
- **Inputs** are read through `functionActive()`, never with `digitalRead()`
  in a handler. It applies the input's contact type (N/O, N/C, not fitted) and
  the debounce.
- **User settings** are `CFG_*` defaults in `include/config.h`, each with
  `#ifndef` so `config_local.h` can override it, and a compile-time check
  (`static_assert`, or an enum so a wrong value does not compile). A setting
  only goes into `config.h` once the firmware actually uses it.
- **Outputs**: write the OFF level before `pinMode(OUTPUT)` (`setupOutput()`),
  so an output never glitches on at boot. PWM duty is inverted on active-low
  boards.
- **Partition table**: the framework's standard 4 MB layout. Changing it is a
  breaking change (see VERSIONING.md).
- No product names of other manufacturers in code or log messages.

### Safety rules

These are deliberate decisions. Changing one needs an issue that explains why.

- **Starter** only runs while the start button is held, the ignition is on,
  the kill is not active and the side stand is not down, for at most 5 s per
  press. While the engine is believed running, a start press waits 500 ms
  before cranking, so the first tap of a double-click kill never turns the
  starter of a running engine.
- **Kill switch** follows the switch position. The double-click kill clears at
  ignition off or on a deliberate start press (more than 500 ms after the
  previous press). Clearing the double-click kill never overrides the switch.
- **Fail-safe inputs**: kill and side stand may be N/C, so a broken wire reads
  as "kill" or "stand down". The start button may never be N/C, because a
  broken wire would crank the engine. Start and horn are never latching.
- **Side stand** only blocks starting. It does not cut a running engine until
  there is a neutral input and a mode for it.
- **Brake light** switches on at the first read of the brake input; only the
  release is debounced. A late brake light costs distance.
- **Hazards** switched on by emergency braking end 3 s after it stops. Hazards
  the rider switched on are never switched off by the brake logic.
- The first read of an input is not debounced, so the power-on checks (horn
  held for setup mode) see the real level.

## Commits

- Subject in the imperative, about 50 characters: "Debounce inputs in
  inputActive()".
- The body explains **why** and which behaviour changed; the diff already shows
  what.
- End with the issue: `Refs #5`. Issues are closed by hand after the bench
  test, not by a commit keyword.
- Files use LF line endings. Don't commit changes that only touch line endings.

## Before you ask for a merge

- Both environments build with zero warnings.
- The fix comment on the issue says what changed and which behaviour decisions
  you made.
- Anything that touches outputs, timing or inputs gets a bench test before it
  goes to `main` or upstream.

## Bench test

Test on a real board before a release, never first on the bike. The setup:

- a 12 V bench supply with current limit;
- small lamps (or LEDs with resistors) on every output;
- switches or buttons on every input, wired like on the bike (N/O or N/C);
- the serial monitor at 115200 baud: the board prints its input configuration
  at boot.

Per function: switch the input, check the output and the serial log, and check
what happens when the wire is disconnected. Write the result on the issue.
