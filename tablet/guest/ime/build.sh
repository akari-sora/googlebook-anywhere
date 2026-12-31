#!/bin/zsh
# Build the guest pass-through IME APK dev.iml1s.rehost.ime (guest switch ro.rh.ime=rh). Output: $1 (apk path).
# Key: $RHIME_KS (created on first use, outside git). Needs SDK build-tools 35 and platform 35.
set -e
D=${0:A:h}; O=${1:?out apk}
SDK=${ANDROID_HOME:-$HOME/Library/Android/sdk}; BT=$SDK/build-tools/35.0.0; JAR=$SDK/platforms/android-35/android.jar
KS=${RHIME_KS:-$HOME/googlebook/rterm-data/keys/rhime.jks}
W=$(mktemp -d); trap 'rm -rf $W' EXIT
mkdir -p $W/classes $W/res
javac --release 17 -classpath $JAR -d $W/classes $(find $D/src -name '*.java')
$BT/d8 --min-api 33 --lib $JAR --output $W $(find $W/classes -name '*.class')
$BT/aapt2 compile --dir $D/res -o $W/res/res.zip
$BT/aapt2 link -o $W/base.apk -I $JAR --manifest $D/AndroidManifest.xml $W/res/res.zip
(cd $W && zip -q -X base.apk classes.dex)
$BT/zipalign -f -P 16 4 $W/base.apk $W/aligned.apk
if [[ ! -f $KS ]]; then
    mkdir -p ${KS:h}
    keytool -genkeypair -keystore $KS -storepass rhime1 -keypass rhime1 -alias rhime \
        -keyalg RSA -keysize 2048 -validity 3650 -dname "CN=rehost ime" >/dev/null 2>&1
fi
$BT/apksigner sign --ks $KS --ks-pass pass:rhime1 --key-pass pass:rhime1 --out $O $W/aligned.apk
ls -la $O
