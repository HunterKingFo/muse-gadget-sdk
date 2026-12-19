# XH-S3E-AI V1.0 Muse 語音試機版

對象：紫色 XH-S3E-AI V1.0、ESP32-S3、獨立 0.96 吋 SSD1306 I²C OLED。
此版本保留 OLED 狀態畫面，接上原板獨立 I²S 麥克風和功放，使用 Muse SDK 的半雙工即時語音路徑。
不內嵌 SDK token，不開家庭網路橋接或 OTA，不宣稱是 Meta 官方板型。原始 SDK 和先前的亮屏測試版分開保留。

## 驗收
1. 先用 USB 資料線連接 Mac，確認序列埠、晶片、Flash 容量和安全狀態。
2. 寫入前備份原小智完整 Flash，確認備份可讀且保留在本機；經所有者同意才刷。
3. 本套件的 bootloader、partition table、OTA initial data 與 app 用同一次 build 的 flash_args，不沿用小智燒錄位置。
4. 開機檢查 OLED、PSRAM 與音訊初始化；將 SDK token 經 USB 私下存入 NVS，使用 Muse App 配對及設定 2.4 GHz Wi-Fi。
5. 聯網後短按 BOOT 開啟即時通話，等提示後說一句話，確認喇叭可聽到 Muse 的回覆；再按 BOOT 結束。長按送的是語音筆記，非本次語音回覆驗收路徑。
6. 本地編譯成功不等於上述實測完成；若回覆無聲，分開查麥克風輸入、雲端會話、功放與喇叭。
