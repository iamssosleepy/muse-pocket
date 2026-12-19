#!/usr/bin/env bash
set -euo pipefail
cd "$(dirname "$0")"
umask 077
if [[ -z "${JAVA_HOME:-}" && -d /opt/homebrew/opt/openjdk@17 ]]; then
  JAVA_HOME=/opt/homebrew/opt/openjdk@17
fi
if [[ -n "${JAVA_HOME:-}" ]]; then export JAVA_HOME PATH="$JAVA_HOME/bin:$PATH"; fi
sdk="${ANDROID_HOME:-${ANDROID_SDK_ROOT:-$HOME/Library/Android/sdk}}"
bt="$sdk/build-tools/36.0.0"
jar="$sdk/platforms/android-36/android.jar"
[[ -x "$bt/aapt2" && -f "$jar" ]] || { echo 'Set ANDROID_HOME to an SDK with platform 36 and build-tools 36.0.0.' >&2; exit 1; }
out=$(mktemp -d "${TMPDIR:-/tmp}/pocket-build.XXXXXXXX")
trap 'rm -rf "$out"' EXIT
mkdir -p "$out/classes" "$out/dex" "$out/gen"
"$bt/aapt2" compile --dir mobile/res -o "$out/res.zip"
"$bt/aapt2" link --java "$out/gen" -I "$jar" --manifest mobile/AndroidManifest.xml -o "$out/base.apk" "$out/res.zip"
javac -encoding UTF-8 --release 11 -classpath "$jar" -d "$out/classes" mobile/*.java "$out/gen/tw/eric/musepocket/R.java"
"$bt/d8" --lib "$jar" --min-api 31 --output "$out/dex" "$out"/classes/tw/eric/musepocket/*.class
zip -q -j "$out/base.apk" "$out/dex/classes.dex"
"$bt/zipalign" -f 4 "$out/base.apk" "$out/aligned.apk"
if [[ ! -e signing.p12 && ! -e .sign ]]; then
  openssl rand -hex 24 >.sign
  keytool -genkeypair -keystore signing.p12 -storepass:file .sign -alias muse -keyalg RSA -keysize 3072 -validity 7300 -dname "CN=Muse Pocket local"
elif [[ ! -s signing.p12 || ! -s .sign ]]; then
  echo 'Incomplete signing identity. Restore the matching signing.p12 and .sign first.' >&2
  exit 1
fi
"$bt/apksigner" sign --ks signing.p12 --ks-pass file:.sign --out "$out/Muse-Pocket.apk" "$out/aligned.apk"
"$bt/apksigner" verify --verbose "$out/Muse-Pocket.apk"
cp "$out/Muse-Pocket.apk" Muse-Pocket.apk
