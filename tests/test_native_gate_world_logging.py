"""Production Lua logging must preserve C pages under the observed native cap."""
import copy
import hashlib
import io
import struct
import unittest

import test_native_gate_probe as probe_fixture
import test_native_gate_world_nav as nav_fixture
from native_world_evidence import DOMAINS, frames, roots


def object_row(tick, identity, record):
    hashes=' '.join(name+'='+value.hex() for name,value in zip(DOMAINS,record['hashes']))
    timing=record['timing_data'][:-16].hex() or '-'
    return (f'[X4LAN] NATIVE_GATE WORLD_OBJECT tick={tick} id={identity:016x} '
        f'type={record["type"]:x} flags={record["flags"]:x} parent={record["parent"]:016x} '
        f'{hashes} timing_fields={timing} nav_raw={record["nav_raw"]}\n')


def captures():
    footer=struct.pack('<IIQ',0,0,0)
    absent={'type':0,'flags':0,'parent':0,'hashes':tuple(hashlib.sha256(footer).digest() for _ in DOMAINS),
        'timing_data':footer,'nav_raw':'-'}
    result={}
    for tick,read,changed in ((1,0,range(1,14)),(2,1,range(1,13)),(3,1,())):
        records={i:nav_fixture.row(read) for i in range(1,13)};records[13]=absent
        rows=[object_row(tick,i,records[i]) for i in changed]
        result[tick]={
            'pages':[''.join(rows[i:i+12]) for i in range(0,len(rows),12)],
            'banks':f'tick={tick} read_before={read} write_before={1-read} read_after={read} write_after={1-read}',
            'summary':f'tick={tick} objects=13 present=12 changed={len(rows)} unknown_class=0 unknown_motion=0 unknown_references=0 '
                +f'state=WORLD_IMPORTED_2:{tick}:13:'+':'.join(roots(records)),
        }
    return result


def run_probe(captured, source=probe_fixture.SOURCE, native_payload_limit=8191, config=''):
    fixture=probe_fixture.SnapshotProbeTests();fixture.setUp();lua=fixture.lua
    lua.globals().captures=lua.table_from(captured,recursive=True)
    lua.globals().native_payload_limit=native_payload_limit
    lua.execute('''
      X4LAN_CONFIG.native_gate_world_hash_stride=1
      X4LAN_CONFIG.native_gate_world_hash_schema='WORLD_IMPORTED_2'
      local gate=package.loadlib('gate')()
      gate.world_capture_nav_v2=function(tick) captured_tick=tick;return captures[tick].summary end
      gate.world_banks=function() return captures[captured_tick].banks end
      gate.world_page=function(n)
        if n==0 then return #captures[captured_tick].pages end
        return captures[captured_tick].pages[n]
      end
      gate.world_detail=function(n) assert(n==0);return 0 end
      log_lengths={}
      DebugError=function(text)
        log_lengths[#log_lengths+1]=#text
        logs[#logs+1]=text:sub(1,native_payload_limit)
      end
      state.boot_phase=3;is_menu=false
      digest_inputs={}
      X4LAN_SHA256.digest=function(data)
        digest_inputs[#digest_inputs+1]=data
        return string.rep('a',64)
      end
    ''')
    lua.execute(config)
    lua.execute(source)
    for tick in captured:
        lua.globals().state.issued=tick;lua.execute('update()')
    return lua,list(lua.globals().logs.values())


def parse(logs):
    errors=[]
    captured=[copy.deepcopy(frame) for frame in frames(io.StringIO('\n'.join(logs)+'\n'),errors,1,
        expected_watches=set(),require_timing_fields=True,expected_schema='WORLD_IMPORTED_2')]
    return captured,errors


class WorldPageLogging(unittest.TestCase):
    def test_summary_logging_keeps_every_captured_state_in_the_relay_digest(self):
        captured = captures()
        full, full_logs = run_probe(captured)
        reduced, reduced_logs = run_probe(
            captured, config='X4LAN_CONFIG.native_gate_world_detail_rows=false')
        self.assertEqual(list(full.globals().digest_inputs.values()),
                         list(reduced.globals().digest_inputs.values()))
        self.assertEqual(reduced.globals().reports, 3)
        hashes = lambda lines: [line for line in lines if 'NATIVE_GATE WORLD_HASH ' in line]
        self.assertEqual(hashes(full_logs), hashes(reduced_logs))
        self.assertTrue(any('NATIVE_GATE WORLD_OBJECT ' in line for line in full_logs))
        self.assertFalse(any('NATIVE_GATE WORLD_OBJECT ' in line for line in reduced_logs))
        for tick in captured:
            state = captured[tick]['summary'].split(' state=')[1]
            self.assertTrue(any(state in data for data in reduced.globals().digest_inputs.values()))

    def test_invalid_detail_logging_option_fails_before_native_capture(self):
        for value in ('0', "'false'", '{}'):
            with self.subTest(value=value), self.assertRaises(probe_fixture.LuaError):
                run_probe(captures(), config=f'X4LAN_CONFIG.native_gate_world_detail_rows={value}')

    def test_full_pages_roundtrip_with_sparse_phase_updates_under_native_truncation_sink(self):
        native=captures()
        self.assertGreater(len(native[1]['pages'][0]),8191)
        # Raw World011 blocks contain 8191 LF-normalized bytes including the
        # logger's final newline. Cover both payload/newline interpretations.
        for limit in (8190,8191):
            with self.subTest(native_payload_limit=limit):
                lua,logs=run_probe(native,native_payload_limit=limit)
                self.assertEqual(lua.globals().reports,3)
                self.assertEqual(lua.globals().state.active,1)
                self.assertFalse(any('NATIVE_GATE ERROR ' in text for text in logs))
                self.assertLessEqual(max(lua.globals().log_lengths.values()),6000)
                actual=''.join(text for text in logs if text.startswith('[X4LAN] NATIVE_GATE WORLD_OBJECT '))
                expected=''.join(page for frame in native.values() for page in frame['pages'])
                self.assertEqual(actual,expected)
                observed,errors=parse(logs)
                self.assertEqual(errors,[])
                self.assertEqual([frame['tick'] for frame in observed],[1,2,3])
                self.assertTrue(all(frame['roots']==observed[0]['roots'] for frame in observed))
                self.assertNotEqual(observed[0]['objects'][1]['nav_raw'],observed[1]['objects'][1]['nav_raw'])
                self.assertEqual(observed[1]['objects'],observed[2]['objects'])

    def test_old_single_call_mutant_reproduces_incomplete_receipts(self):
        old=probe_fixture.SOURCE.replace('log_world_page(assert(gate.world_page(page)))',
                                         'DebugError(assert(gate.world_page(page)))')
        self.assertNotEqual(old,probe_fixture.SOURCE)
        lua,logs=run_probe(captures(),old)
        self.assertGreater(max(lua.globals().log_lengths.values()),8191)
        self.assertTrue(parse(logs)[1])

    def test_worst_native_formatter_width_is_lossless_but_does_not_waive_schema_errors(self):
        # Exercise the C page buffer's widest scalar/text fields. These maxima
        # deliberately exceed the semantic schema and must remain rejected.
        text=('[X4LAN] NATIVE_GATE WORLD_OBJECT tick=18446744073709551615 id=ffffffffffffffff '
            'type=ffffffff flags=ffffffff parent=ffffffffffffffff '
            +' '.join(name+'='+'f'*64 for name in DOMAINS)
            +' timing_fields='+'f'*192+' nav_raw='+'f'*198+'\n')*12
        self.assertTrue(8191<len(text)<12288)
        native={1:captures()[1]};native[1]['pages']=[text]
        lua,logs=run_probe(native)
        self.assertEqual(''.join(x for x in logs if x.startswith('[X4LAN] NATIVE_GATE WORLD_OBJECT ')),text)
        self.assertLessEqual(max(lua.globals().log_lengths.values()),6000)
        self.assertTrue(parse(logs)[1])

    def test_malformed_or_oversize_row_aborts_before_any_page_chunk_or_report(self):
        first=captures()[1]['pages'][0].splitlines(keepends=True)[0]
        for page in ('',23,first+'x'*6000+'\n',first+'unterminated',first+'\n','x'*12288):
            with self.subTest(page_type=type(page).__name__,length=len(page) if isinstance(page,str) else None):
                native={1:captures()[1]};native[1]['pages']=[page]
                lua,logs=run_probe(native)
                self.assertEqual(lua.globals().reports,0)
                self.assertEqual(lua.globals().state.active,0)
                self.assertTrue(any('NATIVE_GATE ERROR ' in text for text in logs))
                self.assertFalse(any('NATIVE_GATE WORLD_OBJECT ' in text or 'NATIVE_GATE WORLD_HASH ' in text for text in logs))

    def test_missing_sparse_row_and_corrupt_raw_bytes_still_fail_independent_parser(self):
        native=captures();_,logs=run_probe(native)
        original='\n'.join(logs)+'\n'
        missing=native[2]['pages'][0].splitlines(keepends=True)[-1]
        raw=nav_fixture.row(1)['nav_raw']
        changed=bytearray.fromhex(raw);changed[37]^=1
        for invalid in (original.replace(missing,'',1),original.replace(raw,changed.hex(),1)):
            self.assertTrue(parse([invalid])[1])


def run_health(window, rows=2, count=None, watch="{'000000000007336a','0000000000073371'}"):
    """FR28: the probe with native_gate_world_health_ticks; gate.world_health answers per watch."""
    fixture=probe_fixture.SnapshotProbeTests();fixture.setUp();lua=fixture.lua
    lua.globals().captures=lua.table_from(captures(),recursive=True)
    lua.execute(f'''
      X4LAN_CONFIG.native_gate_world_hash_stride=1
      X4LAN_CONFIG.native_gate_world_hash_schema='WORLD_IMPORTED_2'
      X4LAN_CONFIG.native_gate_world_hash_watch={watch}
      X4LAN_CONFIG.native_gate_world_health_ticks={window}
      local gate=package.loadlib('gate')()
      gate.world_watch=function(saved) return 1 end
      gate.world_capture_nav_v2=function(tick) captured_tick=tick;return captures[tick].summary end
      gate.world_banks=function() return captures[captured_tick].banks end
      gate.world_page=function(n)
        if n==0 then return #captures[captured_tick].pages end
        return captures[captured_tick].pages[n]
      end
      gate.world_detail=function(n) assert(n==0);return 0 end
      gate.world_health=function(n)
        if n==0 then return {count or rows} end
        if n>{rows} then return nil end
        return 'tick='..captured_tick..' id=row'..n..' present=1'
      end
      state.boot_phase=3;is_menu=false
    ''')
    lua.execute(probe_fixture.SOURCE)
    for tick in (1,2,3):
        lua.globals().state.issued=tick;lua.execute('update()')
    return lua,list(lua.globals().logs.values())


class WorldHealthLogging(unittest.TestCase):
    def test_rows_on_every_window_tick_after_the_capture(self):
        lua,logs=run_health('{2,3}')
        self.assertEqual(lua.globals().reports,3)
        self.assertFalse(any('NATIVE_GATE ERROR ' in text for text in logs))
        rows=[line for text in logs for line in text.split('\n') if line.startswith('[X4LAN] NATIVE_GATE WORLD_HEALTH ')]
        self.assertEqual(rows,[f'[X4LAN] NATIVE_GATE WORLD_HEALTH tick={t} id=row{i} present=1' for t in (2,3) for i in (1,2)])
        # The census frames are unchanged by the rows between them.
        observed,errors=parse(logs)
        self.assertEqual(errors,[])
        self.assertEqual([frame['tick'] for frame in observed],[1,2,3])

    def test_a_missing_row_stops_the_gate(self):
        lua,logs=run_health('{1,1}',count=3)
        self.assertEqual(lua.globals().reports,0)
        self.assertTrue(any('world health row unavailable 3' in text for text in logs))

    def test_refused_windows(self):
        for window,watch in (('{0,3}',None),('{3,2}',None),('{2}',None),("'2'",None),('{1,3}','{}')):
            with self.subTest(window=window,watch=watch):
                with self.assertRaises(Exception) as caught:
                    run_health(window,watch=watch or "{'000000000007336a'}")
                self.assertIn('native_gate_world_health_ticks must be',str(caught.exception))



def run_health_watch(window, rows=(), watch="{'000000000005e121'}"):
    """The probe with native_gate_health_watch: configured once, ticked every tick to last+1, rows drained in order."""
    fixture=probe_fixture.SnapshotProbeTests();fixture.setUp();lua=fixture.lua
    lua.globals().captures=lua.table_from(captures(),recursive=True)
    lua.globals().hw_rows=lua.table_from(list(rows))
    lua.execute(f'''
      X4LAN_CONFIG.native_gate_world_hash_stride=1
      X4LAN_CONFIG.native_gate_world_hash_schema='WORLD_IMPORTED_2'
      X4LAN_CONFIG.native_gate_world_hash_watch={watch}
      X4LAN_CONFIG.native_gate_health_watch={window}
      local gate=package.loadlib('gate')()
      gate.world_watch=function(saved) return 1 end
      gate.world_capture_nav_v2=function(tick) captured_tick=tick;return captures[tick].summary end
      gate.world_banks=function() return captures[captured_tick].banks end
      gate.world_page=function(n)
        if n==0 then return #captures[captured_tick].pages end
        return captures[captured_tick].pages[n]
      end
      gate.world_detail=function(n) assert(n==0);return 0 end
      hw_configured={{}};hw_ticks={{}}
      gate.health_watch=function(i,first,last) hw_configured[#hw_configured+1]=i..':'..first..':'..last;return 1 end
      gate.health_watch_tick=function(tick) hw_ticks[#hw_ticks+1]=tick;return 'stage=t'..tick end
      gate.health_watch_row=function(n) return hw_rows[n+1] end
      state.boot_phase=3;is_menu=false
    ''')
    lua.execute(probe_fixture.SOURCE)
    for tick in (1,2,3):
        lua.globals().state.issued=tick;lua.execute('update()')
    return lua,list(lua.globals().logs.values())


class HealthWatchLogging(unittest.TestCase):
    def test_configured_once_ticked_and_rows_drained(self):
        lua,logs=run_health_watch('{1,2}',rows=('index=0 tick=1 word=hull','index=1 tick=2 word=shield'))
        self.assertEqual(lua.globals().reports,3)
        self.assertFalse(any('NATIVE_GATE ERROR ' in text for text in logs))
        self.assertEqual(list(lua.globals().hw_configured.values()),['1:1:2'])
        self.assertEqual(list(lua.globals().hw_ticks.values()),[1,2,3])
        lines=[line for text in logs for line in text.split('\n') if 'NATIVE_GATE HEALTH_WATCH_' in line]
        rows=[line for line in lines if 'HEALTH_WATCH_ROW ' in line]
        self.assertEqual(rows,['[X4LAN] NATIVE_GATE HEALTH_WATCH_ROW index=0 tick=1 word=hull',
                               '[X4LAN] NATIVE_GATE HEALTH_WATCH_ROW index=1 tick=2 word=shield'])
        self.assertIn('[X4LAN] NATIVE_GATE HEALTH_WATCH_STATUS tick=3 stage=t3',lines)
        # The census frames are unchanged by the watch.
        observed,errors=parse(logs)
        self.assertEqual(errors,[])
        self.assertEqual([frame['tick'] for frame in observed],[1,2,3])

    def test_refused_windows(self):
        for window,watch in (('{0,3}',None),('{3,3}',None),('{1,1802}',None),('{2}',None),("'2'",None),('{1,3}','{}')):
            with self.subTest(window=window,watch=watch):
                with self.assertRaises(Exception) as caught:
                    run_health_watch(window,watch=watch or "{'000000000005e121'}")
                self.assertIn('native_gate_health_watch must be',str(caught.exception))

if __name__=='__main__':unittest.main()
