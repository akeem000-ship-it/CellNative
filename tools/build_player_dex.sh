#!/usr/bin/env bash
# Compile the phone app's Java (player/java, CellNative + SDL's Android glue) into player/classes.dex,
# which the converter packs into the phone app.
#
#   ANDROID_HOME=/path/to/android-sdk tools/build_player_dex.sh
#
# Needs a JDK (17 or later) and, in the SDK, platforms/android-35 and build-tools/35.0.0.
set -euo pipefail
REPO="$(cd "$(dirname "$0")/.." && pwd)"
: "${ANDROID_HOME:?set ANDROID_HOME to your Android SDK folder}"
JAR="$ANDROID_HOME/platforms/android-35/android.jar"
D8="$ANDROID_HOME/build-tools/35.0.0/d8"
TMP="$(mktemp -d)"
trap 'rm -rf "$TMP"' EXIT
mkdir -p "$TMP/classes" "$TMP/dex"
javac -nowarn -source 8 -target 8 -cp "$JAR" -d "$TMP/classes" $(find "$REPO/player/java" -name '*.java')
"$D8" --min-api 26 --lib "$JAR" --output "$TMP/dex" $(find "$TMP/classes" -name '*.class')
cp "$TMP/dex/classes.dex" "$REPO/player/classes.dex"
echo "Wrote player/classes.dex"
