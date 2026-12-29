#!/usr/bin/env bash
set -e

# ---------------------------------------------------------------------------
# Locate the Android SDK
# ---------------------------------------------------------------------------
SDK=""
for d in /opt/android-sdk /opt/android-sdk-linux /usr/local/lib/android/sdk \
         /root/android-sdk /usr/lib/android-sdk /opt/android; do
  if [ -d "$d/platforms" ] && [ -d "$d/build-tools" ]; then
    SDK="$d"
    break
  fi
done
if [ -z "$SDK" ]; then
  echo "ERROR: Android SDK not found."
  echo "Try: find / -name android.jar 2>/dev/null"
  exit 1
fi
echo "SDK=$SDK"

# ---------------------------------------------------------------------------
# Locate build-tools and platform jar
# ---------------------------------------------------------------------------
BT=$(ls -d "$SDK"/build-tools/* | sort -V | tail -1)
if [ -z "$BT" ]; then echo "ERROR: build-tools not found"; exit 1; fi
echo "BT=$BT"

JAR=$(ls -d "$SDK"/platforms/android-* | sort -V | tail -1)/android.jar
echo "JAR=$JAR"

# ---------------------------------------------------------------------------
# Locate or download the NDK (cached on host at /ndk-cache)
# ---------------------------------------------------------------------------
NDK=""
for cand in "$SDK"/ndk/* "$SDK/ndk-bundle" /ndk-cache/*; do
  if [ -x "$cand/toolchains/llvm/prebuilt/linux-x86_64/bin/aarch64-linux-android21-clang++" ]; then
    NDK="$cand"
    break
  fi
done

if [ -z "$NDK" ]; then
  echo "NDK not found in image or /ndk-cache - downloading NDK r21e (~1 GB, one time only)"
  mkdir -p /ndk-cache
  cd /tmp
  curl -fL -o ndk.zip https://dl.google.com/android/repository/android-ndk-r21e-linux-x86_64.zip
  unzip -q ndk.zip -d /ndk-cache
  NDK="/ndk-cache/android-ndk-r21e"
  if [ ! -x "$NDK/toolchains/llvm/prebuilt/linux-x86_64/bin/aarch64-linux-android21-clang++" ]; then
    echo "ERROR: NDK extraction failed"
    ls -la /ndk-cache
    exit 1
  fi
  rm -f /tmp/ndk.zip
fi
echo "NDK=$NDK"

CC="$NDK/toolchains/llvm/prebuilt/linux-x86_64/bin/aarch64-linux-android21-clang"
CXX="$NDK/toolchains/llvm/prebuilt/linux-x86_64/bin/aarch64-linux-android21-clang++"
echo "CC=$CC"
echo "CXX=$CXX"

# ---------------------------------------------------------------------------
# Compile the native glue as C (avoids the deprecated-conversion warning)
# ---------------------------------------------------------------------------
"$CC" -O2 -fPIC -c \
  -I"$NDK/sources/android/native_app_glue" \
  "$NDK/sources/android/native_app_glue/android_native_app_glue.c" \
  -o android_native_app_glue.o

# ---------------------------------------------------------------------------
# Compile the game and link into libspiral.so
# -static-libstdc++ statically links the C++ runtime so the APK does not
# need to ship libc++_shared.so (which Android does not provide).
# ---------------------------------------------------------------------------
"$CXX" -O2 -std=c++17 -shared -fPIC \
  -I"$NDK/sources/android/native_app_glue" \
  main_android.cpp android_native_app_glue.o \
  -o libspiral.so \
  -static-libstdc++ \
  -landroid -llog -lEGL -lGLESv2 \
  -Wl,-u,ANativeActivity_onCreate

# ---------------------------------------------------------------------------
# Package resources + manifest
# ---------------------------------------------------------------------------
"$BT/aapt2" link -o base.apk \
  --manifest AndroidManifest.xml \
  -I "$JAR" \
  --min-sdk-version 21 --target-sdk-version 30

# ---------------------------------------------------------------------------
# Generate minimal classes.dex so hasCode="true" validates
# ---------------------------------------------------------------------------
cat > Dummy.java << 'EOF'
public class Dummy {}
EOF
javac -source 8 -target 8 Dummy.java
if [ -x "$BT/d8" ]; then
  "$BT/d8" --output . Dummy.class
else
  "$BT/dx" --dex --output=classes.dex Dummy.class
fi

# ---------------------------------------------------------------------------
# Add classes.dex and native library to the APK
# ---------------------------------------------------------------------------
jar uf base.apk classes.dex

mkdir -p lib/arm64-v8a
cp libspiral.so lib/arm64-v8a/
jar uf base.apk lib/arm64-v8a/libspiral.so

# ---------------------------------------------------------------------------
# Align and sign
# ---------------------------------------------------------------------------
"$BT/zipalign" 4 base.apk aligned.apk

if [ ! -f /tmp/dbg.keystore ]; then
  keytool -genkeypair -keystore /tmp/dbg.keystore \
    -storepass android -keypass android -alias dbg \
    -dname 'CN=Debug,O=Android,C=US' \
    -keyalg RSA -validity 10000 -noprompt
fi

"$BT/apksigner" sign \
  --ks /tmp/dbg.keystore \
  --ks-pass pass:android --key-pass pass:android \
  --out spiral.apk aligned.apk

echo "OK - spiral.apk built."