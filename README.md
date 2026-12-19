# Muse Pocket 1.5.2

Waveshare ESP32-S3-Touch-AMOLED-1.75C（SKU 33691，32 MiB）與 Android 12 以上手機的私人版本。沿用已配對的 Muse，按住說話、放開送出。支援手機藍牙網路中繼、Gemini 朗讀和本機中文備援、七天天氣、行程、通知及省電錶盤。

- [操作與權限](docs/使用說明.md) · [實機驗證](docs/驗證紀錄.md) · [編譯](Build.md)
- [下載已驗證版本](https://github.com/iamssosleepy/muse-pocket/releases/tag/v1.5.2)。保留原廠備份、簽章私鑰和帳號金鑰於本機。韌體只含應用分區，無法單獨還原整台圓錶。
- 手機端以 `mobile/Bridge.java` 的 DEVICE 比對這台圓錶的廣播名稱。換機需調整並重新配對。藍牙名稱僅供搜尋，連線仍須完成加密配對。
- 在專案根目錄執行 `bash android.sh`。macOS 需 JDK 17、Android SDK 36 及 Build Tools 36.0.0。未提供原簽章時會建立新簽章，無法直接更新既有 App。
- 韌體以 Meta SDK 為基底，已把語音、雲端與日常功能合併至同一份 esp32 目錄。連結設定由 main/CMakeLists.txt 載入，使用 ESP-IDF 的 TCP loopback。保留 TLS 憑證驗證。

## BLE

Authenticated GATT command characteristic: pocket=TepochSeconds,timezoneMinutes, LlatE2,lonE2, D default, CYYYYMMDD resets calendar, E event, N notification, X clear. No information about card content is included in >desk? status.
Forecast source https://open-meteo.com/ under CC BY 4.0.
