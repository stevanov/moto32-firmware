# Versioning

The firmware uses [semantic versioning](https://semver.org): `MAJOR.MINOR.PATCH`.

We stay on `0.x` until the first release that has been tested on the road.
Until then a minor bump (`0.1` to `0.2`) may contain breaking changes;
after `1.0.0` a breaking change means a new major version.

## What counts as breaking

Anything that can make a bike behave differently after an update without the
rider changing anything:

- a setting or an input that changes meaning (e.g. a switch that now does
  something else, a value in another unit),
- a setting that is removed,
- a changed partition layout (`default_littlefs_4MB.csv`), because flashing it
  wipes the stored settings and files.

New features that leave existing behaviour alone are a minor bump, fixes are a
patch bump.

## Tags

Releases are tagged `vX.Y.Z` on `main`, e.g. `v0.1.0`.

## The version string

`scripts/version.py` runs before every build (`extra_scripts` in
`platformio.ini`) and asks git which version this is:

| Situation                              | Version string              |
|----------------------------------------|-----------------------------|
| exactly on tag `v0.2.0`                | `0.2.0`                     |
| 12 commits after `v0.2.0`              | `0.2.0-12-g8a82f83`         |
| no tag yet (base version from VERSION) | `0.1.0-dev+g8a82f83`        |
| uncommitted changes                    | `-dirty` appended, e.g. `0.2.0-12-g8a82f83-dirty` |
| no git (e.g. built from a source zip)  | `0.1.0+unknown`             |

`g8a82f83` is the short commit hash. Files ignored by git (like
`include/config_local.h`) don't make a build dirty.

The build never fails because of git: without git you just get the
`+unknown` form.

## Where you see it

- At boot, on the serial console, together with the build environment
  (board variant):

  ```
  moto32 firmware 0.1.0-dev+g8a82f83 (moto32-v1-uln)
  ```

- Later also in `GET /api/info` (#16) and in the web app (#13).

In the code it is `FIRMWARE_VERSION` and `FIRMWARE_ENV`.

## Settings have their own version

The stored settings carry a schema version of their own (#12). When the layout
of the stored settings changes, that number goes up and old settings are
migrated or reset. It is independent of the firmware version: many firmware
releases will not touch the settings schema.

## Bumping the version

The base version lives in one place: the `VERSION` file in the repo root. It
is only used while no `vX.Y.Z` tag is reachable (or without git); once tags
exist, `git describe` decides.

To release:

1. Set `VERSION` to the new version (e.g. `0.2.0`) and commit.
2. Tag that commit `v0.2.0` and push the tag.

Keep `VERSION` and the latest tag in step, so a build from a source zip still
shows the right base version.
