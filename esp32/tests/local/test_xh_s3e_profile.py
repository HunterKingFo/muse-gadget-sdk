from pathlib import Path
r=Path(__file__).resolve().parents[2]
p=r/'devices/sdkconfig.xh-s3e-voice'
assert p.exists(), 'Missing XH-S3E voice profile'
s=set(p.read_text().splitlines())
for opt in ['CONFIG_IDF_TARGET="esp32s3"','CONFIG_HOMEHUB_LED_BACKEND_XH_S3E_SSD1306=y','CONFIG_HOMEHUB_VOICE=y','CONFIG_HOMEHUB_VOICE_BOARD_XH_S3E_AI=y','CONFIG_MUSE_REALTIME_VOICE=y','CONFIG_HOMEHUB_BUTTON_GPIO=0','CONFIG_HOMEHUB_TUNNEL=n','CONFIG_HOMEHUB_OTA_ENABLED=n']:
    assert opt in s,opt
assert not any('GADGET_SDK_TOKEN=' in x for x in s)
d=(r/'main/voice_board_xh_s3e_ai.c').read_text()
for field in ['MIC_BCLK GPIO_NUM_5','MIC_WS GPIO_NUM_4','MIC_DIN GPIO_NUM_6','SPK_BCLK GPIO_NUM_15','SPK_WS GPIO_NUM_16','SPK_DOUT GPIO_NUM_7','SPK_EN GPIO_NUM_17']:
    assert field in d,field
