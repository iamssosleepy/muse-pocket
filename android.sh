set -eu
export JAVA_HOME=/opt/homebrew/opt/openjdk@17
export PATH="$JAVA_HOME/bin:$PATH"
sdk="$HOME/Library/Android/sdk"
bt="$sdk/build-tools/36.0.0"
jar="$sdk/platforms/android-36/android.jar"
mkdir -p classes dex
"$bt/aapt2" compile --dir mobile/res -o res.zip
"$bt/aapt2" link --java gen -I "$jar" --manifest mobile/AndroidManifest.xml -o base.apk res.zip
javac -encoding UTF-8 -source 11 -target 11 -classpath "$jar" -d classes mobile/*.java gen/tw/eric/musepocket/R.java
"$bt/d8" --lib "$jar" --min-api 31 --output dex classes/tw/eric/musepocket/*.class
(cd dex; zip -q -j ../base.apk classes.dex)
"$bt/zipalign" -f 4 base.apk aligned.apk
umask 077
if [ ! -f signing.p12 ];then
  openssl rand -hex 24 >.sign
  keytool -genkeypair -keystore signing.p12 -storepass:file .sign -alias muse -keyalg RSA -keysize 3072 -validity 7300 -dname "CN=Muse Pocket local"
fi
"$bt/apksigner" sign --ks signing.p12 --ks-pass file:.sign --out Muse-Pocket.apk aligned.apk
"$bt/apksigner" verify --verbose Muse-Pocket.apk |head -6
