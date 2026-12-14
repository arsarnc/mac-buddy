#!/bin/bash
# Creates a self-signed code-signing certificate, "Mac Buddy Local Signing", in your login keychain,
# so ./build.sh signs the app the same way every time and macOS keeps its permissions (Calendar,
# Music / Spotify) across builds. It only works on this Mac and is not an Apple Developer ID.
# Remove it with: security delete-identity -c "Mac Buddy Local Signing"
set -euo pipefail
NAME="Mac Buddy Local Signing"
if security find-certificate -c "$NAME" >/dev/null 2>&1; then
  echo "\"$NAME\" already exists"
  exit 0
fi
W=$(mktemp -d)
trap 'rm -rf "$W"' EXIT
cat > "$W/cfg" <<CFG
[req]
distinguished_name = dn
x509_extensions = ext
prompt = no
[dn]
CN = $NAME
[ext]
basicConstraints = critical,CA:false
keyUsage = critical,digitalSignature
extendedKeyUsage = critical,codeSigning
CFG
# /usr/bin/openssl (LibreSSL) writes a .p12 the keychain can import
/usr/bin/openssl req -x509 -newkey rsa:2048 -nodes -keyout "$W/key.pem" -out "$W/cert.pem" -days 3650 \
  -config "$W/cfg" 2>/dev/null
P=$(/usr/bin/openssl rand -hex 16)
/usr/bin/openssl pkcs12 -export -inkey "$W/key.pem" -in "$W/cert.pem" -name "$NAME" -out "$W/id.p12" \
  -passout "pass:$P" 2>/dev/null
security import "$W/id.p12" -k ~/Library/Keychains/login.keychain-db -P "$P" -T /usr/bin/codesign
echo "Created \"$NAME\". Rebuild with ./build.sh"
