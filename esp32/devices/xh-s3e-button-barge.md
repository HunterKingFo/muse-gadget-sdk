# Muse XH-S3E-AI v11：只用音量鍵打斷

- 待命（包括 OLED 熄屏）：已啟用的「Hey Muse」一樣可喚醒並開啟語音對話。
- Muse 正在播放回覆：同時按住音量 ＋／－ 約 0.7 秒，停止當前回覆，不掛斷；回到聆聽後可以接著說。
- 回覆播放時不偵測「Hey Muse」，也不會因外部聲音自動降低音量。單獨按 ＋ 或 － 的原功能不變。
- BOOT 短按掛斷、待命長按錄語音記事、待命雙鍵回看字幕照舊。
- 韌體不含 SDK Token；更新既有板子時只刷已確認的 App 槽，不擦除配對、Wi-Fi 或 Token。
  本包只有 App，不能用來為空白板做第一次完整安裝。

組態：在 `sdkconfig.defaults;devices/sdkconfig.xh-s3e-voice;devices/sdkconfig.muse-wakeword;devices/sdkconfig.xh-s3e-wakecall` 之後載入 `devices/sdkconfig.xh-s3e-button-barge`，不要加舊的播放中語音打斷 overlays。

上板驗收：等熄屏後喊「Hey Muse」應啟動；Muse 播放長回覆時再喊一次，不應停播或降音；雙鍵同按約 0.7 秒應停播，並可接著說下一句。
