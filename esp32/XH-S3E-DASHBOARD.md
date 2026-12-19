# Muse OLED Dashboard v3 ｜ XH-S3E-AI V1.0
版本 1.0.0+g4d8eda8a.xh-ui3，僅適用本系列 Muse 分割表且目前由 ota_0 開機的板子。
- OLED 顯示台灣 24 小時制。Wi-Fi 取得 IP 後自動網路校時，斷線重連再校；未同步前顯示 --:--。此時間只用於 OLED，不改系統認證用時鐘。
- 音量＋／－短按調 5%。長按－約 0.8 秒切換喇叭靜音，解除後恢復之前音量，不影響麥克風；長按＋約 0.8 秒切換常亮與 60 秒熄屏。兩個設定均可儲存。
- 待命同時按住＋／－約 0.7 秒回看；回看中 ＋ 下一頁、－ 上一頁，再按組合鍵退出。
- BOOT 短按即時通話／掛斷；待命長按錄音、放開送出。接通、錄音開始和出錯有不同提示音；喇叭靜音時不會響。錄音可等短音後再開口。
- 保留 v2 字幕清除、上則回看和待命熄屏。沒有新增任何 GPIO 遠端控制或替使用者核准第三方授權。
- 只更新 app 到 0x20000。不要擦除整顆 Flash，不要改寫配對區、啟動資訊或分割表。

## 重建已驗證的版本
上游 Meta Muse Gadget SDK 基於 `4d8eda8a`，工具鏈為 ESP-IDF v6.0.3。先在新終端載入已安裝的 ESP-IDF 環境，再從此目錄執行：

```sh
export IDF_TARGET=esp32s3
build="$PWD/build-xh-s3e-dashboard"
idf.py -B "$build" "-DSDKCONFIG=$build/sdkconfig" \
  '-DSDKCONFIG_DEFAULTS=sdkconfig.defaults;devices/sdkconfig.xh-s3e-voice' \
  '-DPROJECT_VER=1.0.0+g4d8eda8a.xh-ui3' build
```

本機基礎測試：`python3 -m unittest discover -s tests/local -p 'test_*.py'`。OLED 模擬另可用 `python3 tests/local/render_xh_dashboard.py output.png`（需 Pillow）。
GNU Unifont 字型來源及授權見 `components/muse/fonts/LICENSE-unifont.txt`；可用 `tools/gen_xh_dashboard_font.py` 由專案附帶原始資料再生成。原始 SDK 與本專案改動維持其各自授權。
