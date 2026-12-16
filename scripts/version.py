# PlatformIO pre-build script: compiles the firmware version and the build
# environment into the firmware. See VERSIONING.md.
#
#   tagged commit:    git describe output without the "v": 0.1.0, 0.1.0-12-g8a82f83
#   no tag reachable: base version from VERSION + git hash: 0.1.0-dev+g8a82f83
#   uncommitted work: "-dirty" appended
#   no git at all:    base version + "+unknown" (e.g. built from a source zip)
#
# The defines (FIRMWARE_VERSION, FIRMWARE_ENV) go to the project sources only,
# so a new commit rebuilds src/ and not the whole Arduino core.

import os
import subprocess

Import("env")  # noqa: F821 (provided by PlatformIO/SCons)

project_dir = env.subst("$PROJECT_DIR")
pioenv = env.subst("$PIOENV")


def read_base_version():
    try:
        with open(os.path.join(project_dir, "VERSION"), encoding="utf-8") as f:
            return f.read().strip() or "0.0.0"
    except OSError:
        return "0.0.0"


def git_describe():
    # --always: falls back to the short hash when no v* tag is reachable.
    try:
        out = subprocess.run(
            ["git", "describe", "--tags", "--match", "v[0-9]*", "--always",
             "--dirty", "--abbrev=7"],
            cwd=project_dir, capture_output=True, text=True, timeout=10,
        )
    except (OSError, subprocess.SubprocessError):
        return None
    if out.returncode != 0:
        return None
    return out.stdout.strip() or None


def firmware_version():
    base = read_base_version()
    described = git_describe()
    if described is None:
        return base + "+unknown"
    if described.startswith("v"):
        return described[1:]
    # No tag: "8a82f83" or "8a82f83-dirty"
    sha, dirty, _ = described.partition("-dirty")
    return "%s-dev+g%s%s" % (base, sha, dirty)


version = firmware_version()
print("Firmware version: %s (%s)" % (version, pioenv))

flags = env.get("SRC_BUILD_FLAGS") or []
if not isinstance(flags, list):
    flags = [flags]
env.Replace(SRC_BUILD_FLAGS=flags + [
    '-DFIRMWARE_VERSION=\\"%s\\"' % version,
    '-DFIRMWARE_ENV=\\"%s\\"' % pioenv,
])
