from pathlib import Path
import unittest

VOICE = (Path(__file__).resolve().parents[2] / 'main/voice.c').read_text()

SESSION = (Path(__file__).resolve().parents[2] / 'components/muse/muse_chat_session.cpp').read_text()

LIVE = (Path(__file__).resolve().parents[2] / 'components/muse/muse_voice_call.cpp').read_text()

class VoiceDashboardWiring(unittest.TestCase):
    def test_voice_dashboard_is_called(self):
        self.assertIn('#include "xh_dashboard.h"', VOICE)
        for stage in ('CONNECTING', 'LISTENING', 'RECORDING', 'SENDING',
                      'THINKING', 'REPLY', 'ERROR', 'ENDED'):
            self.assertIn('XH_' + stage, VOICE)

    def test_live_caption_events_are_handled(self):
        self.assertIn('case MUSE_VOICE_CALL_EV_REPLY_START:', VOICE)
        self.assertIn('case MUSE_VOICE_CALL_EV_REPLY:', VOICE)
        self.assertIn('xh_dash_caption(text + prefix, true)', VOICE)

    def test_note_has_full_snapshot_and_retraction(self):
        self.assertIn('muse_chat_xh_note_observe(dashboard_note_snapshot)', VOICE)
        self.assertIn('s_xh_note_observer(snapshot)', SESSION)
        self.assertIn('publish_xh_note();', SESSION.split('static void forget_reply_text', 1)[1].split('static void', 1)[0])
        self.assertIn('whole_chars(full, n)', SESSION)

    def test_boot_wakes_before_voice_guards_and_note_marks_completion(self):
        handler = VOICE.split('static bool on_press(bool pressed)', 1)[1]
        self.assertRegex(handler, r'if \(pressed\) \{\s*xh_dash_activity\(\);')
        note = VOICE.split('static bool reply(void)', 1)[1].split('static void run_call', 1)[0]
        self.assertIn('if (incomplete[0]) return fail(incomplete);\n    xh_dash_caption_done();', note)

    def test_live_completion_requires_server_done_caption_drain_and_playout(self):
        self.assertIn('case MUSE_VOICE_CALL_EV_REPLY_DRAINED:', VOICE)
        self.assertIn('queue_drained_since && mic_open', VOICE)
        self.assertIn('now - queue_drained_since >= CALL_SPEAKER_LAG_US + CALL_TAIL_US', VOICE)
        self.assertIn('if (reply_fifo_empty) voice_player_release_prebuffer();', VOICE)
        self.assertIn('still_buffered_caption', LIVE)
        self.assertIn('MUSE_VOICE_CALL_EV_REPLY_DRAINED', LIVE)
        self.assertIn('!xStreamBufferBytesAvailable(s_out)', LIVE)

    def test_local_cues_are_one_shot_mutable_and_not_uploaded(self):
        for cue in ('XH_CUE_CONNECTED', 'XH_CUE_RECORDING', 'XH_CUE_ERROR'):
            self.assertIn('dashboard_cue(' + cue + ')', VOICE)
        self.assertIn('if (atomic_load(&s_volume) <= 0) return false;', VOICE)
        self.assertIn('if (cue_suppressed) memset(chunk, 0, got * sizeof(*chunk));', VOICE)
        self.assertIn('&& call_player_started', VOICE)
        self.assertIn('call_cue_started && !voice_player_wait(0)', VOICE)

    def test_note_ack_and_mic_gate_are_wired(self):
        self.assertIn('case MUSE_CHAT_EV_SENT:', VOICE)
        self.assertIn('xh_dash_mic(false, 0);', VOICE)
        self.assertIn('live && !hung_up && muse_vc_gate_mic_open(&gate, now)', VOICE)
        self.assertIn('&& (!drain_hold || duplex)', VOICE)

if __name__ == '__main__':
    unittest.main()
