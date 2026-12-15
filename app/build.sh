#!/bin/bash
# Builds "Mac Buddy.app" into app/build/ (needs only Apple's command line tools, not Xcode).
#   ./build.sh            build
#   ./build.sh install    build and copy to ~/Applications, then open it
set -euo pipefail
cd "$(dirname "$0")"

VERSION="1.0.0"
APP="build/Mac Buddy.app"

swift build -c release
rm -rf "$APP"
mkdir -p "$APP/Contents/MacOS" "$APP/Contents/Resources"
cp "$(swift build -c release --show-bin-path)/MacBuddy" "$APP/Contents/MacOS/MacBuddy"
cat > "$APP/Contents/Info.plist" <<PLIST
<?xml version="1.0" encoding="UTF-8"?>
<!DOCTYPE plist PUBLIC "-//Apple//DTD PLIST 1.0//EN" "http://www.apple.com/DTDs/PropertyList-1.0.dtd">
<plist version="1.0">
<dict>
  <key>CFBundleName</key><string>Mac Buddy</string>
  <key>CFBundleDisplayName</key><string>Mac Buddy</string>
  <key>CFBundleIdentifier</key><string>io.github.macbuddy</string>
  <key>CFBundleExecutable</key><string>MacBuddy</string>
  <key>CFBundlePackageType</key><string>APPL</string>
  <key>CFBundleShortVersionString</key><string>${VERSION}</string>
  <key>CFBundleVersion</key><string>${VERSION}</string>
  <key>LSMinimumSystemVersion</key><string>14.0</string>
  <key>LSUIElement</key><true/>
  <key>NSHighResolutionCapable</key><true/>
  <key>NSLocationUsageDescription</key><string>Mac Buddy shows the weather where you are on the board.</string>
  <key>NSLocationWhenInUseUsageDescription</key><string>Mac Buddy shows the weather where you are on the board.</string>
  <key>NSBluetoothAlwaysUsageDescription</key><string>Mac Buddy can send to the board over Bluetooth instead of the USB cable.</string>
  <key>NSCalendarsFullAccessUsageDescription</key><string>Mac Buddy shows your next meetings and today's events on the board.</string>
  <key>NSCalendarsUsageDescription</key><string>Mac Buddy shows your next meetings and today's events on the board.</string>
  <key>NSAppleEventsUsageDescription</key><string>Mac Buddy shows the song playing in Music or Spotify on the board, and its play, pause and skip buttons control them.</string>
</dict>
</plist>
PLIST
# Firmware for the board, so the app can install it (Settings > General > Firmware).
# Needs PlatformIO (https://platformio.org); set SKIP_FIRMWARE=1 to build the app without it.
PIO="$(command -v pio || true)"
for p in ~/platformio-venv/bin/pio ~/.platformio/penv/bin/pio; do [[ -z "$PIO" && -x "$p" ]] && PIO="$p"; done
if [[ -z "${SKIP_FIRMWARE:-}" && -n "$PIO" ]]; then
  (cd .. && "$PIO" run -s)
  B=../.pio/build/esp32s3-axs15231b
  PY="$(dirname "$PIO")/python"
  [[ -x "$PY" ]] || PY=~/.platformio/penv/bin/python  # pio installed by Homebrew etc.
  [[ -x "$PY" ]] || PY=python3
  ESPTOOL=$(ls -d ~/.platformio/packages/tool-esptoolpy*/esptool.py | tail -1)
  BOOT_APP0=$(ls -d ~/.platformio/packages/framework-arduinoespressif32*/tools/partitions/boot_app0.bin | tail -1)
  # Same layout and flash settings as `pio run -t upload`, merged into one image written at 0x0
  "$PY" "$ESPTOOL" --chip esp32s3 merge_bin -o "$APP/Contents/Resources/firmware.bin" \
    --flash_mode dio --flash_freq 80m --flash_size 16MB \
    0x0 "$B/bootloader.bin" 0x8000 "$B/partitions.bin" 0xe000 "$BOOT_APP0" 0x10000 "$B/firmware.bin" >/dev/null
  sed -nE 's/^#define FW_VERSION "([^"]+)".*/\1/p' ../src/mac.h > "$APP/Contents/Resources/firmware-version.txt"
  echo "Bundled firmware $(cat "$APP/Contents/Resources/firmware-version.txt")"
else
  echo "Skipping firmware (PlatformIO not found): the app won't be able to install it"
fi

# Sign with a local certificate if there is one: the signature then stays the same across builds,
# so macOS keeps the Calendar and Music / Spotify permissions. Without it, an ad-hoc signature
# (permissions are asked again after each build). Create one with ./make-signing-cert.sh
IDENTITY="${SIGN_IDENTITY:-Mac Buddy Local Signing}"
if security find-certificate -c "$IDENTITY" >/dev/null 2>&1; then
  codesign --force --sign "$IDENTITY" "$APP"
  echo "Signed with \"$IDENTITY\""
else
  codesign --force --sign - "$APP"
  echo "Signed ad hoc (run ./make-signing-cert.sh once to keep permissions across builds)"
fi
echo "Built $APP"

if [[ "${1:-}" == "install" ]]; then
  mkdir -p ~/Applications
  pkill -x MacBuddy 2>/dev/null && sleep 1 || true
  rm -rf ~/Applications/"Mac Buddy.app"
  cp -R "$APP" ~/Applications/
  open ~/Applications/"Mac Buddy.app"
  echo "Installed to ~/Applications/Mac Buddy.app"
fi
