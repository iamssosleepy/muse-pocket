# Muse Pocket 1.9.3 預覽版

終端與 Android 請一起更新至 1.9.3。手機沿用既有配對與權限，更新後請先解鎖並開啟一次 Muse Pocket。

- 「終端」可連線、立即同步，查看天氣地點、行程和未讀數量。左側時鐘顯示手機時間，有終端電量時外環顯示剩餘比例。
- 「同步」可調整天氣定位、行程、通知內容、保留時間與存取權。
- 「工具」可送測試卡片、停止或更換終端、檢查連線、查看行情及操作說明。

天氣頁的薄荷綠定位圖示代表使用手機位置，灰色圖示代表預設淡水區。查不到行政區時優先採用城市或縣市名稱，仍無結果時僅顯示定位圖示與溫度單位。地名過長會縮短，手機首頁保留取得的名稱。

開啟天氣跟隨手機後，Android 系統地名服務會以四捨五入至 0.01 度的大致位置查詢地名，依裝置服務可能使用網路。終端取得的預報座標仍採 0.05 度網格，行政區邊界附近可能有差異。手機不傳街道或門牌。關閉定位同步會清除終端上的手機地名。

## 工具選單

點頭像右側的四格圖示。上排是時鐘與天氣，中排是行程、晨報與通知，下排是行情與語音備忘錄。工具頁底部的四格可回選單，下箭頭直接回頭像。從頭像點鈴鐺仍可直達通知。

<img src="docs/launcher.png" alt="工具選單示意" width="210"> <img src="docs/weather.png" alt="天氣示意" width="210"> <img src="docs/brief.png" alt="晨報示意" width="210">

## 頭像互動和晨報

- 在頭像上輕點一下，會跳出薄荷綠與紫色光點。420 毫秒內再點一下，會切成粉色與金色光點。待機時保留原有呼吸動作。
- 聆聽時顯示綠色音量波形，思考時三個光點輪流浮動，說話時顯示紫色波形。保留個人頭像，沒有另外生成眨眼或嘴型。
- 點四格選單中央的太陽，或點時鐘數字，即可查看晨報。點晨報空白處返回時鐘。每天早上 6 點到 11 點前首次點四格會直接顯示晨報，重開機後重新計算。充電時自動顯示的時鐘維持不變。
- 晨報顯示當日高低溫、降雨機率、同步行程筆數、未讀數和附日期的大盤、匯率。點底部四格切換工具。開啟晨報會沿用天氣與行情快取，必要時更新行情。沒有資料時顯示短橫線，日期以資料來源為準。

## Muse 重試連線

若藍牙已連接、終端有網路但 Muse 顯示連線失敗，點「重試連線」，再手動開啟配對時使用的 Muse 或分身，保持前景約一分鐘。手機會在第 8、30、60 秒檢查，仍失敗才要求終端測試連線。連上或藍牙斷線就取消。這項操作不會代選帳號、錄音或傳送訊息。若服務持續拒絕喚醒，請先確認原帳號在 Muse 內可用。

1.8 加入台股加權指數、美元／日圓／人民幣兌新台幣每日參考匯率和終端本機語音備忘錄。

先在 Android 選擇終端，之後會記住配對。打開「連線診斷」可查看 Muse、網路路徑與天氣來源。外出中繼的測試條件及限制見[驗證紀錄](docs/驗證紀錄.md)。

Waveshare ESP32-S3-Touch-AMOLED-1.75C（SKU 33691，32 MiB）與 Android 12 以上手機的私人版本。沿用已配對的 Muse，按住說話、放開送出。支援手機藍牙網路中繼、Gemini 朗讀和本機中文備援、七天天氣、行程、通知、省電錶盤、USB 充電桌面、音樂遙控與尋找手機。

- [操作與權限](docs/使用說明.md) · [實機驗證](docs/驗證紀錄.md) · [編譯](Build.md)
- [下載預覽版](https://github.com/iamssosleepy/muse-pocket/releases/tag/v1.9.3)。保留原廠備份、簽章私鑰和帳號金鑰於本機。韌體只含應用分區，無法單獨還原整台終端。
- 搜尋清單只列出名稱符合 `MuseGadget-XXXXXX` 的裝置，連線使用已選擇的藍牙位址。配對時請核對終端上的六位數字。
- 在專案根目錄執行 `bash android.sh`。macOS 需 JDK 17、Android SDK 36 及 Build Tools 36.0.0。未提供原簽章時會建立新簽章，無法直接更新既有 App。
- 韌體以 Meta SDK 為基底，已把語音、雲端與日常功能合併至同一份 esp32 目錄。連結設定由 main/CMakeLists.txt 載入，使用 ESP-IDF 的 TCP loopback。保留 TLS 憑證驗證。

## BLE

Authenticated GATT command characteristic: pocket=TepochSeconds,timezoneMinutes, LlatE2,lonE2, D default, CYYYYMMDD resets calendar, E event, N notification, X clear. No information about card content is included in >desk? status.
Forecast source https://open-meteo.com/ under CC BY 4.0.

## 音訊測試

在已備妥 ESP-IDF 6.0.3 的 macOS 上執行以下命令。測試使用本機生成的 WAV 和 SDK 的 Base64 解碼器，不接觸手機、外部網路或金鑰。

```sh
python3 tests/test_voice.py esp32/components/muse/offline/speech.c "$IDF_PATH/components/mbedtls/mbedtls/tf-psa-crypto"
```

## 手機遙控

加密 GATT 狀態通知使用 8 位元組封包 `E3 50 4B key 01 00 00 00`。key 1 至 4 分別代表上一首、播放或暫停、下一首、尋找手機。手機回傳 `pocket=K1` 至 `K4` 表示已送出操作，K0 表示提示結束，K9 表示失敗。媒體按鍵確認無法代表播放器已換曲。

## Android 操作示意

Android 36 模擬器的初次使用畫面。

<img src="docs/android-demo.png" width="230" alt="終端"> <img src="docs/android-sync.png" width="230" alt="同步設定"> <img src="docs/android-tools.png" width="230" alt="工具">

## 本機測試

使用 JDK 17、Python 3、C 與 C++ 編譯器執行 `sh tests/check.sh`。測試涵蓋終端選擇、狀態解析、中繼順序、卡片到期與喚醒邏輯。詳見[通訊格式](docs/protocol.md)。

## 行情及備忘錄

Android 模擬器畫面，行情為測試當時的收盤及參考資料。

![大盤與匯率](docs/market.png) ![語音備忘錄操作](docs/memo.png)
