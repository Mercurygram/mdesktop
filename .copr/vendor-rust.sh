#!/bin/sh
# Builds the rust.tar.gz Copr source: the crates of the tdesktop_rust part
# (tlottie, wallet-engine, tinyasr, tinylid, tmath, tmarkdown) at the pins of
# the release's snap/snapcraft.yaml, joined into the tdesktop_rust crate with
# the manifest and lockfile upstream keeps in desktop-app/patches, with every
# crates.io dependency vendored (plus the C++ bindgen's) so the Copr build
# itself can run cargo offline.
# The crates of the widget helper's cargo workspace, found in the source tree,
# go into the same vendor directory: cmake builds it with cargo too.
#
# Usage: vendor-rust.sh <snapcraft.yaml> <output.tar.gz> <source tree>
set -eu

snap=$(realpath "$1")
out=$(realpath -m "$2")
helper=$(realpath "$3/Telegram/ThirdParty/twidget/rust/Cargo.toml")
work=$(mktemp -d)
trap 'rm -rf "$work"' EXIT
mkdir "$work/rust"
cd "$work/rust"

pin() { # snapcraft part -> source-commit, or the sha its override-pull fetches
	awk -v part="  $1:" '$0 == part { found = 1; next }
		found && /^  [^ ]/ { exit }
		found && /source-commit:/ { print $2; exit }
		found && /git fetch .* origin [0-9a-f]+$/ { print $NF; exit }' "$snap"
}

fetch() { # snapcraft part, url, [directories to check out, as snapcraft does]
	sha=$(pin "$1")
	test -n "$sha" || { echo "no source-commit for $1" >&2; exit 1; }
	git init -q "$1"
	if [ $# -gt 2 ]; then
		part=$1 url=$2
		shift 2
		git -C "$part" sparse-checkout set --cone "$@"
		git -C "$part" fetch -q --depth=1 --filter=blob:none "$url" "$sha"
		set -- "$part"
	else
		git -C "$1" fetch -q --depth=1 "$2" "$sha"
	fi
	# wallet-engine keeps example assets in LFS; the build does not need them.
	git -C "$1" -c filter.lfs.process= -c filter.lfs.smudge=cat \
		-c filter.lfs.required=false checkout -q FETCH_HEAD
}

fetch patches https://github.com/desktop-app/patches.git
fetch tlottie https://github.com/dkaraush/tlottie.git
fetch wallet-engine https://github.com/i582/wallet-engine.git
# Only the crate: the repository also carries the speech models.
fetch tinyasr https://github.com/dkaraush/tinyasr.git include src
fetch tinylid https://github.com/dkaraush/tinylid.git
fetch tmath https://github.com/desktop-app/tmath.git
fetch tmarkdown https://github.com/desktop-app/tmarkdown.git
git -C wallet-engine apply ../patches/wallet-engine.patch

# The manifest's path dependencies are siblings ("../tlottie"), which is this
# layout already, so it is used unchanged, with upstream's lockfile.
cargo new -q --lib --vcs none tdesktop_rust
cp patches/tdesktop_rust/Cargo.toml patches/tdesktop_rust/Cargo.lock \
	tdesktop_rust/
printf 'pub use ::%s;\n' tlottie wallet_engine tinyasr tinylid tmath_c \
	tmarkdown_c > tdesktop_rust/src/lib.rs
rm -rf patches */.git

mkdir .cargo
cargo vendor --locked --manifest-path tdesktop_rust/Cargo.toml \
	--sync wallet-engine/bindgen/cpp/Cargo.toml \
	--sync "$helper" vendor > .cargo/config.toml

cd "$work"
tar -czf "$out" rust
