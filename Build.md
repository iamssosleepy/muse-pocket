Base https://github.com/facebookincubator/muse-gadget-sdk/commit/1ac9c405169f719d8cea52755c2105275df2a38e
ESP-IDF 6.0.3. Apply the esp32 subtree as an overlay on a clean checkout of the above commit. The changed files enable offline Mandarin synthesis and native-size TC glyphs. No SDK token is embedded. Copy extras/ next to esp32/ in the SDK checkout. The prebuilt assets are extras/tc.bin and extras/esp_tts_voice_data_xiaole.dat. On this 32 MiB board only, they occupy 0x1400000 and 0x1c00000 respectively, outside the stock partition map. Verify the original 1.75C partition table and the free areas first. The app alone is built as follows, from esp32/.

```
idf.py -B build-talk -DIDF_TARGET=esp32s3 -DPROJECT_VER=1.0.0+g1ac9c405.talk -DSDKCONFIG=build-talk/sdkconfig -DSDKCONFIG_DEFAULTS="sdkconfig.defaults;devices/sdkconfig.muse;devices/sdkconfig.muse-waveshare-s3-175c;$PWD/../extras/talk.defaults" build
```

Font from Google Fonts Noto Sans TC Medium under OFL. Synthesis uses Espressif esp-sr esp-tts esp32s3 binaries under the included Espressif MIT license. Mandarin normalization uses OpenCC TSCharacters (Apache 2.0). Changes are for the user's Waveshare 1.75C, including USB diagnostics >tw? and >tw.test (a fixed local sentence).

## 1.8 extensions

The TWSE client uses the TWCA CYBER Root CA and TWCA Global Root CA public trust anchors from ESP-IDF 6.0.3 `components/mbedtls/esp_crt_bundle/cacrt_all.pem`. TAIFEX uses the configured ESP certificate bundle. The companion adds only these two API hosts to the HTTPS relay list.

On this 1.75C configuration, the SDK BLE audio queue and wake word are off. Three 512 KiB slots use the otherwise unused `mg_queue` data partition at 0xE30000. The code checks the partition geometry and refuses unrecognized data. Do not enable the SDK BLE audio queue or repurpose this partition while memos are present. Owner reset or reflashing storage may erase recordings. The local ADPCM data is not encrypted.

After fetching SDK dependencies, run `python3 tests/test_features.py /path/to/muse-gadget-sdk/esp32` from the repository root. Optional arguments are the deployed muse component path, a TWSE JSON file and a TAIFEX JSON file, in that order. The host test uses a synthetic signal, in-memory flash, SDK ADPCM and cJSON.
