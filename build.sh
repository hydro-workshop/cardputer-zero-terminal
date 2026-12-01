#!/bin/sh
set -eu
cd -- "$(dirname -- "$0")"
out=${1:-build}
mkdir -p -- "$out"
work=$(mktemp -d)
trap 'rm -rf -- "$work"' EXIT
trap 'exit 1' HUP INT TERM
archive=$work/libvterm.tar.gz
if [ -n "${LIBVTERM_TARBALL:-}" ]; then
    cp -- "$LIBVTERM_TARBALL" "$archive"
else
    curl --fail --silent --show-error --location --proto '=https' --proto-redir '=https' \
        https://www.leonerd.org.uk/code/libvterm/libvterm-0.3.3.tar.gz -o "$archive"
fi
printf '%s  %s\n' 09156f43dd2128bd347cbeebe50d9a571d32c64e0cf18d211197946aff7226e0 "$archive" | sha256sum --check --status
tar -xzf "$archive" -C "$work"
vendor=$work/libvterm-0.3.3
version=$(cat VERSION)
"${CC:-cc}" -std=gnu11 -O2 -Wall -Wextra -Wno-unused-parameter -Wno-missing-field-initializers \
    -D_FORTIFY_SOURCE=3 -fstack-protector-strong -fPIE -pie -Wl,-z,relro,-z,now \
    "-DAPP_VERSION=\"$version\"" -I "$vendor/include" -I "$vendor/src" \
    main.c "$vendor"/src/*.c -lutil -s -o "$out/cardputer-zero-terminal"
printf '\nCZAPP-METADATA=terminal 1 %s\n' "$version" >> "$out/cardputer-zero-terminal"
cp -- "$vendor/LICENSE" "$out/libvterm-LICENSE"
