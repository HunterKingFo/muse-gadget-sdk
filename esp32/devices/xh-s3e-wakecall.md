# XH-S3E-AI 128×64 OLED：Hey Muse 即時通話

「Hey Muse」只在待命時辨識，與短按 BOOT 一樣從連線畫面開啟即時通話。
等到顯示「聆聽中」再說話。通話中短按 BOOT 掛斷；待命長按 BOOT 的
語音記事不變。偵測或麥克風切換時若已有 BOOT 按下，既有按鍵流程優先。
通話結束前不再呼叫喚醒辨識。

喚醒在板上完成。待命音訊不傳送，啟動即時通話前會丟棄喚醒緩衝；
原本的通話上行仍等連線就緒且連線提示音播放完成才開放。
若誤觸發並已建立即時通話，後續聲音可能會上傳，按 BOOT 可掛斷。
待命用麥克風會增加耗電。

首次使用預設關閉。USB 序列主控台：`>wake.on` 啟用、
`>wake.off` 關閉；`>wake` 查詢設定及實際聆聽狀態。
這與喇叭音量或長按減號的喇叭靜音無關。

使用 ESP-IDF 6.0.3 與 ESP32-S3，指定全新獨立編譯目錄；
從此 `esp32` 目錄執行：

```sh
export IDF_TARGET=esp32s3
idf.py -B "$PWD/build-xh-s3e-wakecall-v6" \
  -DPROJECT_VER=1.0.0+g4d8eda8a.xh-ui6 \
  -DSDKCONFIG="$PWD/build-xh-s3e-wakecall-v6/sdkconfig" \
  '-DSDKCONFIG_DEFAULTS=sdkconfig.defaults;devices/sdkconfig.xh-s3e-voice;devices/sdkconfig.muse-wakeword;devices/sdkconfig.xh-s3e-wakecall' \
  build
```

上板檢查：喚醒關閉時確認短按通話、長按記事；啟用後等 OLED 熄屏，
說「Hey Muse」，確認連線、語音和字幕；短按 BOOT 掛斷再測次回喚醒，
最後關閉並確認不再觸發。僅可更新已核對的原應用程式區，不擦整顆 Flash。
