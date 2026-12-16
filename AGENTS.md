# Instructions for AI coding agents

This file is for AI coding agents (Claude Code, Copilot, Codex and others)
working on this repository. Humans: see [CONTRIBUTING.md](CONTRIBUTING.md),
which has the same rules with more background. When the two disagree,
CONTRIBUTING.md wins; fix this file.

The firmware controls a motorcycle's starter, ignition and lights. Treat every
behaviour change as safety-relevant.

## Project

- ESP32-S3, PlatformIO, Arduino framework (arduino-esp32 3.x: LEDC API is
  `ledcAttach` / `ledcWrite` / `ledcDetach`).
- `src/main.cpp`: all firmware logic. `include/board.h`: pin map and output
  polarity per board. `include/config.h`: user settings (`CFG_*`).
  `include/config_local.h`: a rider's own settings, git-ignored; never create
  or commit it.
- Repos: this fork `stevanov/moto32-firmware` (`origin`), upstream
  `moto32/moto32-firmware` (`upstream`, read-only: never push there).

## Build

```sh
pio run -e moto32-v1 -e moto32-v1-uln
```

Both environments must build with **0 warnings**. Build both: `moto32-v1` has
active-low outputs, `moto32-v1-uln` active-high, and polarity bugs only show in
one of them. There is usually no board attached: say so when a change still
needs a bench test, don't claim it works.

## Git

- Work on the branch linked to your issue: `feature/<n>-<name>` or
  `bugfix/<n>-<name>`. Create it with
  `gh issue develop <n> --name <branch> --base develop` if it does not exist.
- Never commit to `main` or `develop`. Never merge into them, never tag, never
  force-push, unless the owner asks for that step.
- One issue per branch. Found another problem? Report it; don't fix it on the
  side.
- Commit messages: imperative subject, body says why and which behaviour
  changed, last line `Refs #<n>`. No `Closes #<n>`: issues close after the
  bench test.
- LF line endings only; never commit changes that only touch line endings.

## Code rules

- Pins only from `board.h`; handle `PIN_NC` (function not on this board).
- Read inputs only through `functionActive()`, never `digitalRead()` in
  handlers.
- New user setting: `CFG_*` in `config.h` with `#ifndef` and a compile-time
  check. Only add settings the firmware actually uses.
- Outputs: `setupOutput()` (OFF level before `pinMode`); invert PWM duty on
  active-low boards.
- Don't change the partition table without an issue: it is a breaking change.
- No product names of other manufacturers in code or logs.

## Safety rules (do not change without an issue that says why)

- Starter: only while start is held, ignition on, no kill, side stand not
  down; max 5 s per press; 500 ms delay before cranking while the engine is
  believed running.
- Kill switch follows the switch; the double-click kill clears at ignition off
  or a deliberate start press and never overrides the switch.
- Start is never N/C and never latching; horn is never latching. Kill and side
  stand may be N/C (broken wire = safe state).
- Side stand only blocks starting, it never cuts a running engine (yet).
- Brake light: on at the first read, only the release is debounced.
- Emergency-brake hazards end 3 s after braking; rider hazards are never
  switched off by brake logic.

## Issues

Use `gh` against `stevanov/moto32-firmware`.

- Edit the issue **description** for design changes, corrections and
  cross-references. Comment only for events: "Fixed on branch X (sha): what
  changed, which behaviour decisions", "Merged into develop (sha)".
- Types: Bug, Feature, Task. Statuses: Backlog, Todo, In progress, In review
  (fixed in develop, bench test left), Done. Labels: `testing` (waiting for a
  bench test), `partial` (description ends with a Status section: done / not
  done), `documentation`.
- If your task says not to touch issues, report back instead.
- When you made a behaviour decision the issue did not specify, list it in
  your report so the owner can confirm it.
