#!/bin/sh
# Apply the MPC changes to the DPF submodule: copy in the new files from mpc/dpf/ and apply
# mpc/patches/dpf.patch. Safe to run more than once.
# usage: sh mpc/prepare.sh   (from the repository root, after the submodules are checked out)
set -e
ROOT=$(cd "$(dirname "$0")/.." && pwd)

cp -R "$ROOT/mpc/dpf/." "$ROOT/dpf/"

if git -C "$ROOT/dpf" apply --check "$ROOT/mpc/patches/dpf.patch" 2>/dev/null; then
	git -C "$ROOT/dpf" apply "$ROOT/mpc/patches/dpf.patch"
	echo "mpc/prepare.sh: dpf.patch applied"
elif git -C "$ROOT/dpf" apply --reverse --check "$ROOT/mpc/patches/dpf.patch" 2>/dev/null; then
	echo "mpc/prepare.sh: dpf.patch already applied"
else
	echo "mpc/prepare.sh: dpf.patch does not apply to this DPF version" >&2
	exit 1
fi
