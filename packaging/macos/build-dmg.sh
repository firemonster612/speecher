#!/usr/bin/env bash
# Regenerate the background with:
# magick -size 660x400 xc:'#2b2b2b' -font Helvetica -fill white -gravity north -pointsize 28 -annotate +0+45 'Drag Speecher to Applications' -gravity northwest -stroke white -strokewidth 8 -draw 'line 275,210 370,210' -fill white -stroke none -draw 'polygon 370,190 400,210 370,230' PNG24:packaging/macos/dmg-background.png

set -euo pipefail

if [[ "$(uname -s)" != "Darwin" ]]; then
  echo "build-dmg.sh runs on macOS only." >&2
  exit 1
fi

if [[ $# -ne 1 ]]; then
  echo "Usage: $0 BUILD_DIR" >&2
  exit 1
fi

BUILD_DIR="$(cd "$1" && pwd)"
SOURCE_APP="$BUILD_DIR/speecher.app"
OUTPUT_DMG="$BUILD_DIR/speecher.dmg"
LOG="$BUILD_DIR/speecher-dmg.log"
SCRIPT_DIR="$(cd "$(dirname "${BASH_SOURCE[0]}")" && pwd)"
BACKGROUND="$SCRIPT_DIR/dmg-background.png"
# The checkout, which a copy of this script kept elsewhere is pointed at.
SOURCE_DIR="${SPEECHER_SOURCE_DIR:-$SCRIPT_DIR/../..}"
# The Qt Quick UI's own QML modules are compiled into Speecher; macdeployqt
# reads their imports from here to bundle the Qt modules they need.
QML_DIR="$SOURCE_DIR/src/frontend/quick/qml"
QT_QML_MODULES="$SOURCE_DIR/packaging/qt-qml-modules.txt"
if [[ ! -d "$QML_DIR" || ! -f "$QT_QML_MODULES" ]]; then
  echo "No Speecher checkout at $SOURCE_DIR; set SPEECHER_SOURCE_DIR to one." >&2
  exit 1
fi

if [[ ! -d "$SOURCE_APP" ]]; then
  echo "App bundle not found: $SOURCE_APP" >&2
  exit 1
fi

MACDEPLOYQT="$(command -v macdeployqt || true)"
if [[ -z "$MACDEPLOYQT" ]] && command -v brew >/dev/null 2>&1; then
  QT_PREFIX="$(brew --prefix qt 2>/dev/null || true)"
  MACDEPLOYQT="$QT_PREFIX/bin/macdeployqt"
fi
if [[ ! -x "$MACDEPLOYQT" ]]; then
  echo "macdeployqt not found; install Homebrew Qt with: brew install qt" >&2
  exit 1
fi

# The tools this script drives are loud about things that need no attention —
# macdeployqt in particular prints ERROR lines about optional Qt plugins it
# rightly skips, and about a signing pass this script redoes anyway. All of it
# goes to the log; the terminal gets one line per stage, and the log's tail
# only when a stage genuinely fails.
: > "$LOG"
STEP=0
STEPS=8
step() {
  STEP=$((STEP + 1))
  printf '[%d/%d] %s\n' "$STEP" "$STEPS" "$1"
}
run_logged() {
  local description="$1"
  shift
  if ! "$@" >> "$LOG" 2>&1; then
    echo "$description failed. Last lines of $LOG:" >&2
    tail -15 "$LOG" >&2
    exit 1
  fi
}

WORK_DIR="$(mktemp -d "${TMPDIR:-/tmp}/speecher-dmg.XXXXXX")"
STAGING_DIR="$WORK_DIR/staging"
RW_DMG="$WORK_DIR/speecher-rw.dmg"
MOUNT_POINT=""

cleanup() {
  if [[ -n "$MOUNT_POINT" ]]; then
    hdiutil detach "$MOUNT_POINT" -quiet >> "$LOG" 2>&1 || true
  fi
  rm -rf "$WORK_DIR"
}
trap cleanup EXIT

# Prints the libraries BINARY loads, leaving out its own install name. otool
# heads its output, and each architecture of a universal binary, with a line
# ending in a colon; the libraries are indented.
libraries_loaded_by() {
  local install_name
  install_name="$(otool -D "$1" | grep -v ':$' || true)"
  otool -L "$1" | awk '/^\t/ { print $1 }' | grep -v -x -F -e "$install_name" | sort -u || true
}
# Prints, NUL-separated, Speecher and every library and plugin in the staged
# bundle, Qt's frameworks included.
bundle_binaries() {
  local contents="$STAGING_DIR/speecher.app/Contents"
  printf '%s\0' "$contents/MacOS/speecher"
  find "$contents/Frameworks" "$contents/PlugIns" "$contents/Resources" -type f -name '*.dylib' -print0
  find "$contents/Frameworks" -path '*/Qt*.framework/Versions/A/Qt*' -type f -print0
}

step "Copying the app bundle"
mkdir -p "$STAGING_DIR/.background"
run_logged "Copying the app bundle" ditto "$SOURCE_APP" "$STAGING_DIR/speecher.app"

# Signing identity. The ad-hoc default ("-") makes a launchable bundle, but
# macOS keys the Accessibility grant to the signature, and an ad-hoc
# signature changes on every build — each update then silently invalidates
# the grant while System Settings keeps showing it as on. A stable identity
# (a self-signed code-signing certificate is enough) makes grants survive
# updates: SPEECHER_SIGN_IDENTITY="My Cert Name" make dmg
SIGN_IDENTITY="${SPEECHER_SIGN_IDENTITY:--}"

step "Bundling Qt into the app (the slow part)"
# Without signing the deployed binary and Qt dylibs are unsigned and macOS
# refuses to launch the copy a user drags out of the image.
run_logged "Bundling Qt" "$MACDEPLOYQT" "$STAGING_DIR/speecher.app" -always-overwrite -codesign="$SIGN_IDENTITY" \
  -qmldir="$QML_DIR"
# macdeployqt copies an imported QML module's whole directory, so QtQuick
# brings Controls and its styles, Dialogs, LocalStorage and the rest. Only
# the modules the UI loads stay: a directory goes unless it is one of them or
# holds one.
QML_ROOT="$STAGING_DIR/speecher.app/Contents/Resources/qml"
KEPT_QML="$WORK_DIR/kept-qml.txt"
grep -v '^#' "$QT_QML_MODULES" | sed "s|^|$QML_ROOT/|" > "$KEPT_QML"
find "$QML_ROOT" -mindepth 1 -type d | sort -r | while IFS= read -r dir; do
  if ! grep -q -x -F -e "$dir" "$KEPT_QML" && ! grep -q -F -e "$dir/" "$KEPT_QML"; then
    rm -rf "$dir"
  fi
done
# A module's plugin lives in PlugIns/quick, linked from the module's
# directory, so the plugins no link is left to go too.
LINKED_PLUGINS="$(find "$QML_ROOT" -type l -name '*.dylib' -exec basename {} \;)"
for plugin in "$STAGING_DIR/speecher.app/Contents/PlugIns/quick"/*.dylib; do
  if ! grep -q -x -F -e "$(basename "$plugin")" <<<"$LINKED_PLUGINS"; then
    rm -f "$plugin"
  fi
done
# Qt SQL's database drivers: History's SQLite one stays, and the others go,
# since some load client libraries from outside the bundle.
if [[ -d "$STAGING_DIR/speecher.app/Contents/PlugIns/sqldrivers" ]]; then
  find "$STAGING_DIR/speecher.app/Contents/PlugIns/sqldrivers" -type f ! -name 'libqsqlite.dylib' -delete
fi
# Then the Qt frameworks nothing left in the bundle loads, which only the
# dropped modules did. Dropping one can free another.
while :; do
  LOADED="$(bundle_binaries | while IFS= read -r -d '' binary; do libraries_loaded_by "$binary"; done)"
  UNUSED=()
  for framework in "$STAGING_DIR/speecher.app/Contents/Frameworks"/Qt*.framework; do
    if ! grep -q -F -e "/$(basename "$framework")/" <<<"$LOADED"; then
      UNUSED+=("$framework")
    fi
  done
  [[ ${#UNUSED[@]} -eq 0 ]] && break
  rm -rf "${UNUSED[@]}"
done

step "Verifying the bundled libraries"
SPEECHER_SYMBOLS="$WORK_DIR/speecher-symbols.txt"
if ! nm -U "$STAGING_DIR/speecher.app/Contents/MacOS/speecher" \
  > "$SPEECHER_SYMBOLS" 2>> "$LOG"; then
  echo "Could not inspect Speecher's symbols. Last lines of $LOG:" >&2
  tail -15 "$LOG" >&2
  exit 1
fi
if ! grep -q 'QDarwinMicrophonePermissionPlugin' "$SPEECHER_SYMBOLS"; then
  echo "Speecher does not contain Qt's macOS microphone permission plugin." >&2
  exit 1
fi
if ! grep -q 'QDarwinCameraPermissionPlugin' "$SPEECHER_SYMBOLS"; then
  echo "Speecher does not contain Qt's macOS camera permission plugin." >&2
  exit 1
fi
# macdeployqt brings it along with QtNetwork; without it Speecher can't tell
# when the Mac is offline. Newer Qt names it libqapplenetworkinformation.
if [[ ! -f "$STAGING_DIR/speecher.app/Contents/PlugIns/networkinformation/libqscnetworkreachability.dylib" \
   && ! -f "$STAGING_DIR/speecher.app/Contents/PlugIns/networkinformation/libqapplenetworkinformation.dylib" ]]; then
  echo "macdeployqt did not bundle Qt's network reachability plugin." >&2
  exit 1
fi
# History opens its database through it.
if [[ ! -f "$STAGING_DIR/speecher.app/Contents/PlugIns/sqldrivers/libqsqlite.dylib" ]]; then
  echo "macdeployqt did not bundle Qt's SQLite driver, which History needs." >&2
  exit 1
fi
# The UI draws its language flags through it.
if [[ ! -f "$STAGING_DIR/speecher.app/Contents/PlugIns/imageformats/libqsvg.dylib" ]]; then
  echo "macdeployqt did not bundle Qt's SVG image plugin." >&2
  exit 1
fi
while IFS= read -r module; do
  if [[ ! -f "$module/qmldir" ]]; then
    echo "macdeployqt did not bundle the QML module the UI loads at ${module#"$STAGING_DIR/"}." >&2
    exit 1
  fi
done < "$KEPT_QML"
# macdeployqt also copies libraries from outside Qt, such as
# webrtc-audio-processing, into Frameworks; neither Speecher nor a library or
# plugin it bundles may still load one from where the build found it.
LOADS_OUTSIDE_BUNDLE=0
while IFS= read -r -d '' binary; do
  outside="$(libraries_loaded_by "$binary" | grep -v -e '^/System/' -e '^/usr/lib/' -e '^@' || true)"
  if [[ -n "$outside" ]]; then
    printf '%s loads from outside the bundle:\n%s\n' "${binary#"$STAGING_DIR/"}" "$outside" >&2
    LOADS_OUTSIDE_BUNDLE=1
  fi
done < <(bundle_binaries)
if [[ "$LOADS_OUTSIDE_BUNDLE" -ne 0 ]]; then
  exit 1
fi

step "Signing the bundle"
run_logged "Installing the Codex app server" cmake --install "$BUILD_DIR" \
  --prefix "$STAGING_DIR" --component codex-app-server
CODEX_APP_SERVER="$STAGING_DIR/speecher.app/Contents/MacOS/codex-app-server"
if [[ -f "$CODEX_APP_SERVER" ]]; then
  # Keep OpenAI's signature and entitlements when sealing the outer bundle.
  run_logged "Verifying the Codex app server signature" codesign --verify --strict "$CODEX_APP_SERVER"
fi
SPARKLE="$STAGING_DIR/speecher.app/Contents/Frameworks/Sparkle.framework"
# Sign Sparkle's XPC services first because they are its innermost code.
run_logged "Signing Sparkle Downloader" codesign --force --sign "$SIGN_IDENTITY" \
  "$SPARKLE/Versions/B/XPCServices/Downloader.xpc"
run_logged "Signing Sparkle Installer" codesign --force --sign "$SIGN_IDENTITY" \
  "$SPARKLE/Versions/B/XPCServices/Installer.xpc"
# Sign the command-line updater nested inside the framework.
run_logged "Signing Sparkle Autoupdate" codesign --force --sign "$SIGN_IDENTITY" \
  "$SPARKLE/Versions/B/Autoupdate"
# Sign Sparkle's updater app after its own nested code.
run_logged "Signing Sparkle Updater" codesign --force --sign "$SIGN_IDENTITY" \
  "$SPARKLE/Versions/B/Updater.app"
# Seal the framework only after every nested component is signed.
run_logged "Signing Sparkle framework" codesign --force --sign "$SIGN_IDENTITY" "$SPARKLE"
# macdeployqt signs Qt's code; seal the app last without --deep.
run_logged "Signing app" codesign --force --sign "$SIGN_IDENTITY" "$STAGING_DIR/speecher.app"

step "Verifying the signature"
if ! codesign --verify --deep --strict "$STAGING_DIR/speecher.app" >> "$LOG" 2>&1; then
  echo "Signing left the bundle failing codesign --verify --deep --strict; see $LOG" >&2
  tail -15 "$LOG" >&2
  exit 1
fi
if [[ "$SIGN_IDENTITY" != "-" ]] \
  && codesign -dv --verbose=4 "$STAGING_DIR/speecher.app" 2>&1 | grep -q '^Signature=adhoc$'; then
  echo "The requested signing identity produced an ad-hoc signature." >&2
  exit 1
fi
DESIGNATED_REQUIREMENT="$BUILD_DIR/designated-requirement.txt"
codesign -d -r- "$STAGING_DIR/speecher.app" 2>/dev/null > "$DESIGNATED_REQUIREMENT"
# Ad-hoc signatures carry no designated requirement; only a real identity
# must produce one, since Sparkle pins updates to it.
if [ "$SIGN_IDENTITY" != - ] && ! grep -q '^designated =>' "$DESIGNATED_REQUIREMENT"; then
  echo "codesign did not produce a designated requirement." >&2
  exit 1
fi

step "Creating the disk image"
ln -s /Applications "$STAGING_DIR/Applications"
cp "$BACKGROUND" "$STAGING_DIR/.background/dmg-background.png"
run_logged "Creating the disk image" hdiutil create -volname Speecher \
  -srcfolder "$STAGING_DIR" -fs HFS+ -format UDRW -ov "$RW_DMG"
# Mount under /Volumes: Finder only addresses a disk by name when the system
# picked the mount point, so a custom -mountpoint would break the layout pass.
ATTACH_OUT="$(hdiutil attach "$RW_DMG" -readwrite -noverify -noautoopen 2>> "$LOG")"
MOUNT_POINT="$(sed -n 's|.*\(/Volumes/.*\)$|\1|p' <<<"$ATTACH_OUT" | head -1)"
VOLUME_NAME="$(basename "$MOUNT_POINT")"

step "Arranging the Finder window"
if osascript - "$VOLUME_NAME" >> "$LOG" 2>&1 <<'APPLESCRIPT'
on run argv
tell application "Finder"
  tell disk (item 1 of argv)
    open
    set current view of container window to icon view
    set toolbar visible of container window to false
    set statusbar visible of container window to false
    set sidebar width of container window to 0
    set bounds of container window to {100, 100, 760, 500}

    set viewOptions to the icon view options of container window
    set arrangement of viewOptions to not arranged
    set icon size of viewOptions to 96
    set text size of viewOptions to 14
    set background picture of viewOptions to file ".background:dmg-background.png"

    set position of item "speecher.app" to {180, 210}
    set position of item "Applications" to {480, 210}
    update without registering applications
    delay 2
    close
  end tell
end tell
end run
APPLESCRIPT
then
  sync
else
  echo "      Finder was not scriptable here, so the window keeps its default layout; the DMG is still complete."
  # A layout pass that died mid-script can leave a partial .DS_Store that
  # positions icons outside the window; no layout beats half a layout.
  rm -f "$MOUNT_POINT/.DS_Store"
fi

step "Compressing the image"
if ! hdiutil detach "$MOUNT_POINT" -quiet >> "$LOG" 2>&1; then
  hdiutil detach "$MOUNT_POINT" -force -quiet >> "$LOG" 2>&1
fi
MOUNT_POINT=""
run_logged "Compressing the image" hdiutil convert "$RW_DMG" -format UDZO \
  -imagekey zlib-level=9 -ov -o "$OUTPUT_DMG"

echo "Created $OUTPUT_DMG (full tool output: $LOG)"
