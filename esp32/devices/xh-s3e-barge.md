# XH-S3E-AI v8：即時通話打斷（試機）

- Muse 正在播放即時回覆時，音量 ＋／－ 同按約 0.7 秒，或說「Hey Muse」。按鍵和喚醒詞使用同一個取消操作，停的是這則回覆，不是通話。
- 等 OLED 顯示「聆聽中」再接下一句。短按 BOOT 還是掛斷；待命兩鍵回看字幕；長按 BOOT 語音記事照舊。
- 語音打斷沿用既有喚醒詞的本機開關。USB 序列主控台 `>barge` 查詢；`>barge.off` 可暫停播放中偵測，不會關掉待命喚醒；`>barge.on` 恢復。這一個開關不寫入快閃，重啟後恢復預設。
- 軟體 AEC 將 I²S 已播出的、實際音量調整後的喇叭訊號對照麥克風。處理後的資料只在板上用於喚醒詞偵測，播放中不會把該收音上傳。若 AEC 或喇叭參考不可用，不做播放中語音打斷，按鍵仍可用。
- AEC 對齊值為 20 ms 初始值，尚待實機驗證。試機依序確認：待命喚醒、按鍵打斷後換題、播放中說喚醒詞後換題、低／中／高音量、讓 Muse 自己說「Hey Muse」不應誤觸、BOOT 掛斷、喇叭靜音、字幕和燈號。

ESP-IDF 6.0.3，從 `esp32` 目錄使用獨立的 v8 編譯目錄：

```sh
export IDF_TARGET=esp32s3
idf.py -B "$PWD/build-xh-s3e-wakecall-v8" \
  -DPROJECT_VER=1.0.0+g4d8eda8a.xh-ui8 \
  -DSDKCONFIG="$PWD/build-xh-s3e-wakecall-v8/sdkconfig" \
  '-DSDKCONFIG_DEFAULTS=sdkconfig.defaults;devices/sdkconfig.xh-s3e-voice;devices/sdkconfig.muse-wakeword;devices/sdkconfig.xh-s3e-wakecall;devices/sdkconfig.xh-s3e-barge' \
  build
```

僅在確認板子和活躍 app 槽之後更新 app；不重寫分割表、NVS、配對資料或 Token。
