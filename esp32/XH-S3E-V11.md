# Muse OLED for XH-S3E-AI V1.0

這是基於 [Meta Muse Gadget SDK](https://github.com/meta/muse-gadget-sdk) 的社群移植，不是 Meta 官方支援板型。最初以 SDK commit `4d8eda8a` 為基礎；此公開分支後續在 `bb879f5` 合併上游 `31cc6f6`。原 v11 的實機經驗不等於本次合併後的版本已上板驗證。v11 保留熄屏後的「Hey Muse」待命喚醒，Muse 回話時只用音量鍵組合打斷，不啟用播放中的喚醒詞偵測或自動降音。

## 已實測硬體

- **主板：** XH-S3E-AI V1.0（紫色、小智 AI Wi-Fi 版），本機樣品為 ESP32-S3、16 MB Flash、8 MB PSRAM。
- **螢幕：** 0.96 吋 SSD1306，128 × 64 單色 OLED，I²C，SDA GPIO41、SCL GPIO42。
- **I²S 麥克風：** BCLK GPIO5、WS GPIO4、DIN GPIO6。
- **I²S 功放：** BCLK GPIO15、WS GPIO16、DOUT GPIO7、EN GPIO17。
- **按鍵：** BOOT GPIO0、音量 ＋ GPIO40、音量 － GPIO39、RST 為硬體重開機。
- **板載燈：** WS2812 RGB，GPIO48。待命熄屏時同步關閉。
- **網路：** 2.4 GHz Wi-Fi，透過 Muse App 配對。

同名板可能有不同版本；請先對照 PCB 版本、螢幕控制器、記憶體容量及腳位。沒有測過的變體不列為相容。

## 使用方式

| 操作 | v11 行為 |
| --- | --- |
| 待命時說 Hey Muse | 待命喚醒開啟後，進入即時語音，熄屏也可用 |
| BOOT 短按 | 開始或結束即時語音 |
| 待命時長按 BOOT | 錄語音記事，放開送出 |
| Muse 回話時同按音量 ＋／－ 約 0.7 秒 | 停止當前回覆，不掛斷，可以接著說 |
| 待命時同按音量 ＋／－ 約 0.7 秒 | 開關上一則字幕回看；回看中用音量鍵翻頁 |
| 短按音量 ＋／－ | 調整喇叭音量，每次 5% |
| 長按音量 ＋／－ 約 0.8 秒（各自操作） | ＋ 切換 OLED 常亮／自動熄屏；－ 切換喇叭靜音／恢復，並不關麥克風 |
| USB 主控台 `>wake.on`／`>wake.off` | 開關待命喚醒；`>wake` 查狀態；RST 不會改變設定 |

OLED 顯示連線、聆聽、思考、回覆等狀態，也支援繁簡中文字幕和分頁。

## 建置與首次配對

使用 ESP-IDF 6.0.3，載入工具鏈後，從 repo 的 `esp32/` 目錄執行：

```sh
tools/board.sh xh-s3e-ai build
```

產物在 `build-xh-s3e-ai/`。入口只建置，不會燒錄，也不會讀取個人的 SDK Token 設定。裝置向 Muse 提供的能力說明另見[專用 guide](devices/guides/xh-s3e-ai.md)。

原小智板首次安裝前應先保留自己的原始 Flash 備份，並依同一次建置產生的分割表及燒錄參數安裝；只更新 App 的方式不適用空白板或原廠小智分割表。已使用本移植版的板子，更新前先確認目前的 App 槽和分割表，不要整片擦除。

每位使用者以自己的 Muse 帳號及 SDK Token 配對。待命喚醒沒有聲紋辨識；不想讓旁人喚醒時，可用 USB 的 `>wake.off` 關閉。不要把 Token、Wi-Fi 密碼或 Flash 備份放進公開 repo。上游 SDK 授權與第三方字型授權分開保留。
