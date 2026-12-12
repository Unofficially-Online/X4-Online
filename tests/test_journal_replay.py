"""tools/dev/journal_replay.py prepare: the recorded plan, the journal's shape, the overlay copy with its manifest (no game)."""
import json
from pathlib import Path
import sys
import tempfile
import unittest

ROOT = Path(__file__).resolve().parents[1]
sys.path.insert(0, str(ROOT / 'tools/dev'))
sys.path.insert(0, str(ROOT / 'src'))
import journal_replay  # noqa: E402
from lockstep.launcher import extension  # noqa: E402


class PrepareTests(unittest.TestCase):
    def setUp(self):
        self.tmp = tempfile.TemporaryDirectory()
        root = Path(self.tmp.name)
        self.run, self.session = root / 'run', root / 'session'
        (self.run).mkdir()
        (self.run / 'relay.log').write_text('NATIVE_GATE RELAY READY\nNATIVE_GATE PLAN epoch=1 k=6 lag=7 pilot_delay=9 rtt_p90_ms=185\n')
        rows = [{'tick': t, 'rows': {'1': {'blob': '', 'digest': 'a' * 64}, '2': {'blob': '', 'digest': 'a' * 64}}} for t in range(5)]
        (self.run / 'native-inputs.jsonl').write_text(''.join(json.dumps(r) + '\n' for r in rows), encoding='ascii')
        overlay = self.session / 'overlay'
        for name, text in (('ui/config.lua.append', 'X4LAN_CONFIG.port = @X4LANE_PORT@\n'), ('ui.xml.files', 'ui/x.lua\n'),
                           ('native/x4lan_gate_64.dll', 'kit gate')):
            (overlay / name).parent.mkdir(parents=True, exist_ok=True)
            (overlay / name).write_text(text)
        journal_replay.write_manifest(overlay)
        (self.session / 'session-save.xml.gz').write_bytes(b'save')
        self.dll = root / 'gate.dll'
        self.dll.write_text('replay gate')

    def tearDown(self):
        self.tmp.cleanup()

    def test_prepare_copies_swaps_and_signs(self):
        out = Path(self.tmp.name) / 'out'
        info = journal_replay.prepare(self.run, self.session, out, self.dll, ['X4LAN_CONFIG.native_gate_trace_window = {1,2}'])
        self.assertEqual((info['plan'], info['players'], info['last_tick']), ('6:9', 2, 4))
        self.assertEqual((out / 'overlay/native/x4lan_gate_64.dll').read_text(), 'replay gate')
        self.assertTrue((out / 'overlay/ui/config.lua.append').read_text().endswith('native_gate_trace_window = {1,2}\n'))
        self.assertEqual(len(extension.verify_overlay(out / 'overlay')), 3)
        self.assertEqual((self.session / 'overlay/native/x4lan_gate_64.dll').read_text(), 'kit gate')   # the original stays
        line = journal_replay.play_line(out, info, 3)
        self.assertIn('--replay-plan 6:9', line)
        self.assertIn('--ticks 3', line)
        self.assertTrue(line.startswith('X4LAN_REPLAY_INPUTS=1 '))
        with self.assertRaises(SystemExit):
            journal_replay.prepare(self.run, self.session, out)   # never into an existing folder

    def test_a_newer_ui_file_goes_over_the_overlays_before_the_manifest(self):
        newer = Path(self.tmp.name) / 'config.lua.append'
        newer.write_text('X4LAN_CONFIG.port = 1' + chr(10))
        out = Path(self.tmp.name) / 'out_ui'
        info = journal_replay.prepare(self.run, self.session, out, None, ['X4LAN_CONFIG.native_gate_ctl_flip_script = {{1,220,1}}'], [newer])
        self.assertTrue((out / 'overlay/ui/config.lua.append').read_text().startswith('X4LAN_CONFIG.port = 1' + chr(10)))
        self.assertEqual(len(extension.verify_overlay(out / 'overlay')), 3)
        self.assertEqual(info['ui'], [str(newer)])
        stray = Path(self.tmp.name) / 'nothing_like_it.lua'
        stray.write_text('')
        with self.assertRaises(SystemExit):
            journal_replay.prepare(self.run, self.session, Path(self.tmp.name) / 'out_stray', None, (), [stray])

    def test_absent_slots_start_no_client(self):
        from lockstep.launcher import session
        self.assertEqual(session.replay_absent(['--replay-journal', 'j', '--replay-absent', '2']), {2})
        self.assertEqual(session.replay_absent(['--replay-absent=1,3']), {1, 3})
        self.assertEqual(session.replay_absent(['--replay-plan', '6:9']), set())

    def stood_in_game(self):
        """The run of a continued 3-player game played by two (slot 3 stood in), continued from a session folder that the
        launcher made as NAME.new-N and renamed to NAME; the host left at 3."""
        (self.run / 'relay.log').write_text('NATIVE_GATE RELAY STAND_IN slots=3 from=0 played=1,2 protocol=5\nNATIVE_GATE RELAY READY\n'
                                            'NATIVE_GATE PLAN epoch=1 k=4 lag=5 pilot_delay=5 rtt_p90_ms=212 early=1 follow=1\n'
                                            'NATIVE_GATE DROP slot=1 tick=3 waited_ms=0 remaining=2 at=x\n')
        (self.session / 'overlay/play-recipe.json').write_text(json.dumps({'kind': 'x4ls-play-recipe', 'players': 3}))
        journal_replay.write_manifest(self.session / 'overlay')
        (self.run / 'launcher.log').write_text(f'12:00:00 continued session {self.session}.new-123: from a save; slot 1 flies a ship\n')

    def test_a_stood_in_slot_is_replayed_as_a_stand_in(self):
        self.stood_in_game()
        out = Path(self.tmp.name) / 'out3'
        info = journal_replay.main(['prepare', str(self.run), str(out)])   # the session from launcher.log
        self.assertEqual(info, 0)
        info = json.loads((out / 'replay.json').read_text())
        self.assertEqual((info['players'], info['stand_in'], info['drops'], info['session']), (3, [3], [[1, 3]], str(self.session)))
        line = journal_replay.play_line(out, info, 3700, 150)
        self.assertIn('--clients 3 --net-delay 150 --ticks 3700 --', line)
        self.assertTrue(line.endswith('--replay-plan 4:5 --stand-in 3'))
        # a folder prepared before stand-ins were kept: read from its recorded relay log and overlay
        legacy = json.loads((out / 'replay.json').read_text())
        for key in ('stand_in', 'drops'):
            del legacy[key]
        legacy['players'] = 2
        (out / 'replay.json').write_text(json.dumps(legacy))
        self.assertEqual({k: journal_replay.prepared_info(out)[k] for k in ('players', 'stand_in', 'drops')},
                         {'players': 3, 'stand_in': [3], 'drops': [[1, 3]]})

    def test_x4ls_starts_no_client_for_a_stand_in_and_sets_the_replay_inputs(self):
        from unittest import mock
        from lockstep.launcher import session
        self.assertEqual(session.replay_absent(['--replay-journal', 'j', '--stand-in', '3']), {3})
        self.assertEqual(session.replay_absent(['--stand-in=3', '--replay-absent', '3']), {3})
        with mock.patch.dict('os.environ', {'X4LAN_REPLAY_INPUTS': ''}):
            self.assertTrue(session.replay_inputs_env(['--replay-journal', 'j', '--stand-in', '3']))
            import os
            self.assertEqual(os.environ['X4LAN_REPLAY_INPUTS'], '1')
        with mock.patch.dict('os.environ', {}, clear=False):
            self.assertFalse(session.replay_inputs_env(['--stand-in', '3']))

    def test_compare_names_the_first_step_that_left_the_recording(self):
        recorded, replayed = Path(self.tmp.name) / 'rec.jsonl', Path(self.tmp.name) / 'rep.jsonl'
        def write(path, digests):
            path.write_text(''.join(json.dumps({'tick': t, 'rows': {str(s): {'digest': d} for s, d in row.items()}}) + '\n'
                                    for t, row in enumerate(digests)), encoding='ascii')
        write(recorded, [{1: 'x', 2: 'x'}, {1: 'a', 2: 'a'}, {1: 'b', 2: 'b'}, {1: 'c', 2: 'c'}])
        write(replayed, [{1: 'y', 2: 'y'}, {1: 'a', 2: 'a'}, {1: 'b', 2: 'B'}, {1: 'c', 2: 'c'}])   # step 0: another DLL
        self.assertEqual(journal_replay.compare(recorded, replayed), {1: (None, 3, 3), 2: (2, 3, 3)})

    def test_a_game_without_a_plan_is_refused(self):
        (self.run / 'relay.log').write_text('NATIVE_GATE RELAY READY\n')
        with self.assertRaises(SystemExit):
            journal_replay.prepare(self.run, self.session, Path(self.tmp.name) / 'out2')


if __name__ == '__main__':
    unittest.main()
