#!/usr/bin/env bash
# Signs the packages in a folder and lists their checksums, for a release.
# Reads the private key from SIGNING_KEY. Usage: sign.sh <folder>
set -euo pipefail

public_key=$(realpath "$(dirname "$0")/dropwell-signing-key.asc")
: "${SIGNING_KEY:?The signing key is missing}"
cd "$1"

GNUPGHOME=$(mktemp -d)
rpm_keys=$(mktemp -d)
export GNUPGHOME
trap 'gpgconf --kill all; rm -rf "$GNUPGHOME" "$rpm_keys"' EXIT
gpg --batch --quiet --import <<<"$SIGNING_KEY"
unset SIGNING_KEY

# Only the key that people are told to trust will do.
key=$(gpg --batch --with-colons --show-keys "$public_key" | awk -F: '/^fpr/ {print $10; exit}')
sign() { gpg --batch --yes --local-user "$key!" --detach-sign "$@"; }

rpmsign --define "__gpg $(command -v gpg)" --define "_gpg_name $key" --addsign ./*.rpm
for package in ./*.pkg.tar.zst; do sign "$package"; done
sha256sum -- *.deb *.rpm *.pkg.tar.zst > SHA256SUMS
sign --armor SHA256SUMS

# Check them as someone who only has the public key would.
rpmkeys --dbpath "$rpm_keys" --import "$public_key"
rpmkeys --dbpath "$rpm_keys" --checksig --define '_pkgverify_level signature' ./*.rpm
gpg --batch --yes --delete-secret-keys "$key"
for signature in ./*.sig ./*.asc; do gpg --batch --verify "$signature" "${signature%.*}"; done
