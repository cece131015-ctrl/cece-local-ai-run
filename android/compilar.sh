#!/usr/bin/env bash
# Builds Cece for Android (build/cece.apk) with the Android SDK command-line tools — no Gradle, no libraries: just
# aapt2, javac, d8, zipalign and apksigner.  Android 8.0+ (API 26).
#
#   ANDROID_HOME=/path/to/sdk ./compilar.sh
#
# Signing: CECE_APK_KEYSTORE (a .jks file) and CECE_APK_CLAVE (its password).  Without them a key is made in
# build/ (then an update needs the old app uninstalled first).
set -euo pipefail
cd "$(dirname "$0")"
sdk="${ANDROID_HOME:-${ANDROID_SDK_ROOT:-}}"
[[ -n "$sdk" && -d "$sdk" ]] || { echo "✗ Missing the Android SDK (ANDROID_HOME)"; exit 1; }
bt="$(find "$sdk/build-tools" -mindepth 1 -maxdepth 1 -type d | sort -V | tail -n 1)"
plataforma="$(find "$sdk/platforms" -mindepth 1 -maxdepth 1 -type d -name 'android-*' | sort -V | tail -n 1)"
jar="$plataforma/android.jar"
[[ -x "$bt/aapt2" && -f "$jar" ]] || { echo "✗ Missing build-tools or a platform in $sdk"; exit 1; }
echo "Android SDK: $(basename "$bt") · $(basename "$plataforma")"
version="${CECE_VERSION:-4.10.0}"
codigo="${CECE_VERSION_CODIGO:-$(echo "$version" | awk -F. '{print $1 * 10000 + $2 * 100 + $3}')}"

out=build
rm -rf "$out"
mkdir -p "$out/clases" "$out/dex" "$out/gen"
"$bt/aapt2" compile --dir res -o "$out/res.zip"
"$bt/aapt2" link -o "$out/sin-codigo.apk" -I "$jar" --manifest AndroidManifest.xml --min-sdk-version 26 --target-sdk-version 35 \
  --version-code "$codigo" --version-name "$version" --java "$out/gen" "$out/res.zip"
mapfile -t fuentes < <(find src "$out/gen" -name '*.java')
javac -encoding UTF-8 -source 8 -target 8 -nowarn -Xlint:-options -bootclasspath "$jar" -d "$out/clases" "${fuentes[@]}"
mapfile -t clases < <(find "$out/clases" -name '*.class')
"$bt/d8" --release --min-api 26 --lib "$jar" --output "$out/dex" "${clases[@]}"
cp "$out/sin-codigo.apk" "$out/sin-firmar.apk"
(cd "$out/dex" && zip -q -j ../sin-firmar.apk classes.dex)
"$bt/zipalign" -f -p 4 "$out/sin-firmar.apk" "$out/alineado.apk"

ks="${CECE_APK_KEYSTORE:-}"
clave="${CECE_APK_CLAVE:-cece-local-ai-run}"
if [[ -z "$ks" || ! -f "$ks" ]]; then
  ks="$out/clave.jks"
  keytool -genkeypair -keystore "$ks" -storepass "$clave" -keypass "$clave" -alias cece -keyalg RSA -keysize 3072 \
    -validity 10000 -dname "CN=cece-local-ai-run" >/dev/null 2>&1
  echo "  (new signing key in $ks: to update over an older Cece app, uninstall it first)"
fi
alias_ks="$(keytool -list -keystore "$ks" -storepass "$clave" 2>/dev/null | awk -F, '/PrivateKeyEntry/ {print $1; exit}')"
"$bt/apksigner" sign --ks "$ks" --ks-pass "pass:$clave" --key-pass "pass:$clave" --ks-key-alias "${alias_ks:-cece}" \
  --out "$out/cece.apk" "$out/alineado.apk"
"$bt/apksigner" verify "$out/cece.apk"
echo "✓ $out/cece.apk ($(du -h "$out/cece.apk" | cut -f1), version $version)"
