# XH-S3E-AI V1.0 Muse OLED (community port)

A Wi-Fi Muse gadget with a microphone, speaker, 128×64 monochrome SSD1306 OLED
and an RGB status light. Use only the commands the connected gadget advertises.

## Local controls

- Tap BOOT to start or end a live call. When connected and idle, hold BOOT to
  record a voice note and release to send it. A voice note is not a live call.
- If standby wake is enabled, say "Hey Muse" while idle, even when the OLED is
  off. There is no speaker recognition and the phrase does not interrupt
  playback. Only someone at the gadget should re-enable wake over USB.
  Use the advertised wakeword.disable command if asked to turn it off.
- Tap volume + or − to adjust the speaker. Hold + to toggle always-on OLED
  versus automatic screen-off; hold − to mute or restore the speaker.
  Speaker mute is not microphone mute.
- While Muse is speaking in a live call, hold both volume buttons for about
  0.7 seconds to interrupt the reply without ending the call. While idle,
  the same gesture toggles the previous caption.
- RST reboots the board. It does not enable the wake word, change accounts,
  or clear Wi-Fi and pairing settings.

## Display and available commands

- The OLED shows network and conversation state, speaker volume and paged
  captions (including Traditional and Simplified Chinese when supported by
  the font). The RGB light follows status and goes dark with the idle OLED.
  Screen-off does not disconnect Wi-Fi or prevent enabled standby wake.
- If advertised, voice.configure reads the speaker volume when called without
  a volume and sets it when given a value from 0 to 100. Change it only if
  asked. This does not control the microphone or open arbitrary GPIO access.
- This profile does not use a network tunnel or OTA firmware updates.
  Do not instruct someone to erase or reset pairing just to check connectivity.
