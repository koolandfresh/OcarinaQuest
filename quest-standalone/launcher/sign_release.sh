#!/bin/bash
# Run from a trusted Linux build host. The password is read from stdin by
# apksigner. Keep private signing material outside all source and output trees.
set -euo pipefail
if [[ $# != 2 || "$1" != *-unsigned.apk || "$2" != *.apk || -e "$2" ]]; then
    echo "Usage: sign_release.sh input-unsigned.apk new-output.apk" >&2
    exit 2
fi
tools="${ANDROID_HOME:?Set ANDROID_HOME}/build-tools/35.0.0"
expected="${OQ_CERT_SHA256:?Set the expected certificate SHA-256 fingerprint}"
expected="${expected//:/}"
[[ "$expected" =~ ^[[:xdigit:]]{64}$ ]]
badging=$("$tools/aapt2" dump badging "$1")
grep -q "^package: name='org.ocarinaquest.release'" <<<"$badging"
if grep -q 'application-debuggable' <<<"$badging"; then exit 1; fi
"$tools/zipalign" -c -P 16 4 "$1"
temp=$(mktemp -d "$(dirname "$2")/.signing.XXXXXXXX")
"$tools/apksigner" sign --ks "${OQ_KEYSTORE:?Set OQ_KEYSTORE}" \
    --ks-key-alias "${OQ_KEY_ALIAS:-ocarinaquest}" --ks-pass stdin \
    --v2-signing-enabled true --v3-signing-enabled true --v4-signing-enabled false \
    --out "$temp/verified.apk" "$1"
# API 29+ selects v3. Include API 24 in this additional verification pass
# so apksigner also validates the v2 block. The manifest still requires 29.
"$tools/apksigner" verify "$temp/verified.apk"
report=$("$tools/apksigner" verify --min-sdk-version 24 --verbose --print-certs "$temp/verified.apk")
fingerprint=$(awk '/^Signer #1 certificate SHA-256 digest:/{print $NF}' <<<"$report")
[[ "${fingerprint,,}" == "${expected,,}" ]]
grep -q '^Verified using v2 scheme .*: true' <<<"$report"
grep -q '^Verified using v3 scheme .*: true' <<<"$report"
grep -q '^Number of signers: 1$' <<<"$report"
mv -n "$temp/verified.apk" "$2"
rmdir "$temp"
echo "Verified signing certificate $fingerprint"
sha256sum "$2"
