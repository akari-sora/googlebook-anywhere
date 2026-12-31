#!/bin/zsh
# Build boundary Java services (dex jar for the guest's ORIGINAL ART). Output: $1 (jar path)
set -e; cd "${0:A:h}"; SDK=${ANDROID_HOME:-$HOME/Library/Android/sdk}; BT=$SDK/build-tools/35.0.0; O=${1:?out jar}
rm -rf out; mkdir -p out/cc out/c out/dex
javac --release 11 -classpath $SDK/platforms/android-35/android.jar -d out/cc $(find compileonly -name '*.java') 2>&1 | grep -v warning || true
javac --release 11 -classpath $SDK/platforms/android-35/android.jar:out/cc -d out/c $(find src -name '*.java') 2>&1 | grep -v warning || true
$BT/d8 --min-api 33 --lib $SDK/platforms/android-35/android.jar --classpath out/cc --output out/dex $(find out/c -name '*.class')
# a fixed time in the jar: every build of one commit gives the same file
rm -f $O; (export TZ=UTC; cd out/dex && touch -t 200001010000 classes.dex && zip -q -X ${O:A} classes.dex); ls -la $O
