"""Journal replay of a played game (docs/LAUNCHER.md "Journal replay of a live game"): the files and the command line.

    python tools/dev/journal_replay.py prepare RUN [SESSION] OUT [--session SESSION] [--dll DLL] [--ui FILE ...] [--set 'X4LAN_CONFIG.key = value' ...]
    python tools/dev/journal_replay.py line OUT [--ticks T] [--net-delay MS]
    python tools/dev/journal_replay.py compare RECORDED REPLAYED

RUN is the game's run folder (relay.log with its PLAN line, native-inputs.jsonl), SESSION the kit's session folder the game
was hosted or continued from (overlay/, session-save.xml.gz); without it, the one launcher.log names ('continued session
..'; a '.new-N' folder the launcher renamed afterwards is found under its final name). OUT gets a copy of the overlay (the
gate DLL swapped with --dll, each --ui file put over the overlay's ui/ file of its name (a newer probe or defaults: a test op
of a later tree), the --set lines appended to ui/config.lua.append, x4lane-manifest.json written again), the snapshot, the
journal and replay.json (the recorded plan, the session's players, the recorded stand-ins and drops, the last tick). It
prints the x4ls play line (x4ls sets X4LAN_REPLAY_INPUTS=1 for X4 itself when the relay arguments hold --replay-journal).

A continued game without some of its saved players (relay.log 'RELAY STAND_IN slots=..'; the journal has no rows of theirs)
is replayed with the session's own player count and the same stand-ins: `--stand-in K` after `--`, so the relay stands in
for them again from tick 0 with the drop mask and x4ls starts no client for them (their ships stay parked, as live).

`line OUT` prints the play line again for a prepared folder (also one prepared before stand-ins were known: they are read
from OUT/recorded-relay.log). `compare` names, per slot, the first step whose digest in the replay's journal
(the replay run's native-inputs.jsonl) differs from the recorded journal's. The originals are only read."""
import argparse
import hashlib
import json
from pathlib import Path
import re
import shutil
import sys

sys.path.insert(0, str(Path(__file__).resolve().parent))
from native_gate_adaptive import recorded_slots  # noqa: E402

PLAN = re.compile(r'NATIVE_GATE PLAN epoch=1 k=(\d+) lag=\d+ pilot_delay=(\d+)')
CONTINUED = re.compile(r'continued session (.+?): from ')
RENAMED = re.compile(r'\.new-\d+$')


def recorded_plan(relay_log):
    """(k, pilot) of the game's first plan, from its relay log."""
    for line in Path(relay_log).read_text(encoding='utf-8', errors='replace').splitlines():
        m = PLAN.search(line)
        if m:
            return int(m.group(1)), int(m.group(2))
    raise SystemExit(f'{relay_log}: no PLAN line (not a protocol 5 game)')


def journal_shape(journal):
    """(players, last tick) of an input journal: players is its highest slot (a stood-in slot has no rows)."""
    players, last = 0, -1
    with open(journal, encoding='ascii') as lines:
        for line in lines:
            if line.strip():
                row = json.loads(line)
                players = max(players, max(int(k) for k in row['rows']))
                last = max(last, int(row['tick']))
    return players, last


def journal_digests(journal):
    """tick -> {slot: digest} of an input journal."""
    out = {}
    with open(journal, encoding='ascii') as lines:
        for line in lines:
            if line.strip():
                row = json.loads(line)
                out[int(row['tick'])] = {int(s): r.get('digest', '') for s, r in row['rows'].items()}
    return out


def session_of_run(run):
    """The session folder a game was continued from, as its launcher.log names it ('continued session PATH: from ..'); the
    launcher writes it as PATH.new-N and renames it to PATH once made, so PATH is taken when PATH.new-N is gone."""
    log = Path(run) / 'launcher.log'
    if not log.exists():
        raise SystemExit(f'{log} missing: give the session folder')
    for line in log.read_text(encoding='utf-8', errors='replace').splitlines():
        m = CONTINUED.search(line)
        if m:
            path = Path(m.group(1).strip())
            if not path.exists() and RENAMED.search(path.name):
                path = path.with_name(RENAMED.sub('', path.name))
            return path
    raise SystemExit(f'{log}: no continued session named: give the session folder')


def session_players(session, journal_players):
    """The session's player count: its overlay's play recipe ('players'), else the journal's highest slot."""
    recipe = Path(session) / 'overlay' / 'play-recipe.json'
    if recipe.exists():
        players = json.loads(recipe.read_text(encoding='utf-8')).get('players')
        if isinstance(players, int) and players >= journal_players:
            return players
    return journal_players


def write_manifest(overlay):
    manifest = {p.relative_to(overlay).as_posix(): hashlib.sha256(p.read_bytes()).hexdigest()
                for p in sorted(Path(overlay).rglob('*')) if p.is_file() and p.name != 'x4lane-manifest.json'}
    (Path(overlay) / 'x4lane-manifest.json').write_text(json.dumps(manifest, indent=1, sort_keys=True))
    return manifest


def recorded_slot_info(relay_log, players):
    """(stand_in, drops) of the recorded game, checked against its player count."""
    stand_in, drops = recorded_slots(Path(relay_log).read_text(encoding='utf-8', errors='replace'))
    if any(not 1 <= s <= players for s in stand_in) or len(stand_in) >= players:
        raise SystemExit(f'{relay_log}: stand-ins {stand_in} do not fit a session of {players} players')
    return stand_in, drops


def prepare(run, session, out, dll=None, sets=(), ui=()):
    run, out = Path(run), Path(out)
    session = Path(session) if session else session_of_run(run)
    for need in (run / 'relay.log', run / 'native-inputs.jsonl', session / 'overlay', session / 'session-save.xml.gz'):
        if not need.exists():
            raise SystemExit(f'{need} missing')
    if out.exists():
        raise SystemExit(f'{out} exists')
    k, pilot = recorded_plan(run / 'relay.log')
    journal_players, last = journal_shape(run / 'native-inputs.jsonl')
    players = session_players(session, journal_players)
    stand_in, drops = recorded_slot_info(run / 'relay.log', players)
    out.mkdir(parents=True)
    shutil.copytree(session / 'overlay', out / 'overlay')
    shutil.copy2(session / 'session-save.xml.gz', out / 'session-save.xml.gz')
    shutil.copy2(run / 'native-inputs.jsonl', out / 'journal.jsonl')
    shutil.copy2(run / 'relay.log', out / 'recorded-relay.log')
    if dll:
        shutil.copy2(dll, out / 'overlay' / 'native' / 'x4lan_gate_64.dll')
    for path in ui:
        target = out / 'overlay' / 'ui' / Path(path).name
        if not target.exists():
            raise SystemExit(f'{target}: the overlay has no ui file of that name')
        shutil.copy2(path, target)
    if sets:
        config = out / 'overlay' / 'ui' / 'config.lua.append'
        text = config.read_text(encoding='utf-8')
        text += ('' if text.endswith('\n') else '\n') + '-- journal replay\n' + ''.join(line + '\n' for line in sets)
        config.write_text(text, encoding='utf-8', newline='\n')
    write_manifest(out / 'overlay')
    info = {'plan': f'{k}:{pilot}', 'players': players, 'stand_in': stand_in, 'drops': [list(d) for d in drops],
            'last_tick': last, 'run': str(run), 'session': str(session),
            'dll': str(dll) if dll else None, 'sets': list(sets), 'ui': [str(p) for p in ui]}
    (out / 'replay.json').write_text(json.dumps(info, indent=1))
    return info


def prepared_info(out):
    """replay.json of a prepared folder, with the session's players and the recorded stand-ins and drops filled in when it
    was written before they were kept (read from its overlay and recorded-relay.log)."""
    out = Path(out)
    info = json.loads((out / 'replay.json').read_text(encoding='utf-8'))
    if 'stand_in' not in info:
        recipe = out / 'overlay' / 'play-recipe.json'
        players = json.loads(recipe.read_text(encoding='utf-8')).get('players') if recipe.exists() else None
        info['players'] = max(info['players'], players if isinstance(players, int) else 0)
        stand_in, drops = recorded_slot_info(out / 'recorded-relay.log', info['players'])
        info['stand_in'], info['drops'] = stand_in, [list(d) for d in drops]
    return info


def play_line(out, info, ticks=None, net_delay=0):
    out = Path(out)
    stand_in = info.get('stand_in') or []
    return (f'X4LAN_REPLAY_INPUTS=1 python tools/x4ls.py play --overlay "{out / "overlay"}" --snapshot "{out / "session-save.xml.gz"}" '
            f'--clients {info["players"]} --net-delay {net_delay:g} --ticks {ticks or info["last_tick"]} -- '
            f'--replay-journal "{out / "journal.jsonl"}" --replay-log "{out / "recorded-relay.log"}" --replay-plan {info["plan"]}'
            + (f' --stand-in {",".join(map(str, stand_in))}' if stand_in else ''))


def compare(recorded, replayed):
    """Per slot of the replay: (first tick whose digest differs from the recording's or None, ticks compared, last tick
    compared). Step 0 is left out (the gate's own boot digest: another DLL may differ there)."""
    a, b = journal_digests(recorded), journal_digests(replayed)
    out = {}
    for tick in sorted(set(a) & set(b)):
        if not tick:
            continue
        for s, digest in b[tick].items():
            if s not in a[tick] or not digest:
                continue
            first, count, last = out.get(s, (None, 0, -1))
            if first is None and digest != a[tick][s]:
                first = tick
            out[s] = (first, count+1, tick)
    return out


def main(argv=None):
    p = argparse.ArgumentParser(description=__doc__.splitlines()[0])
    sub = p.add_subparsers(dest='command', required=True)
    pr = sub.add_parser('prepare')
    pr.add_argument('paths', nargs='+', type=Path, metavar='RUN [SESSION] OUT')
    pr.add_argument('--session', type=Path, help="the kit's session folder (default: the one the run's launcher.log names)")
    pr.add_argument('--dll', type=Path, help='the gate to replay with (default: the kit overlay\'s own)')
    pr.add_argument('--ui', action='append', default=[], type=Path, metavar='FILE',
                    help="a Lua file put over the overlay's ui/ file of the same name (repeatable)")
    pr.add_argument('--set', dest='sets', action='append', default=[], metavar='LINE', help='a config line to append (repeatable)')
    pr.add_argument('--ticks', type=int, help='where the replay ends (default: the journal\'s last tick)')
    pr.add_argument('--net-delay', type=float, default=0, metavar='MS', help='the play line\'s emulated round trip (default 0)')
    li = sub.add_parser('line')
    li.add_argument('out', type=Path)
    li.add_argument('--ticks', type=int)
    li.add_argument('--net-delay', type=float, default=0, metavar='MS')
    co = sub.add_parser('compare')
    co.add_argument('recorded', type=Path)
    co.add_argument('replayed', type=Path)
    args = p.parse_args(argv)
    if args.command == 'prepare':
        if len(args.paths) not in (2, 3) or (len(args.paths) == 3 and args.session):
            p.error('prepare RUN [SESSION] OUT (or RUN OUT --session SESSION)')
        run, out = args.paths[0], args.paths[-1]
        session = args.paths[1] if len(args.paths) == 3 else args.session
        info = prepare(run, session, out, args.dll, args.sets, args.ui)
    elif args.command == 'line':
        out, info = args.out, prepared_info(args.out)
    else:
        result = compare(args.recorded, args.replayed)
        for s, (first, count, last) in sorted(result.items()):
            print(f'slot {s}: ' + (f'FIRST DIFFERS tick={first}' if first is not None else 'equal') + f' (compared {count}, to {last})')
        return 1 if any(first is not None for first, _, _ in result.values()) else 0
    print(f'plan {info["plan"]}, {info["players"]} players'
          + (f', stood in: {",".join(map(str, info["stand_in"]))}' if info.get('stand_in') else '')
          + (f', recorded drops: {",".join(f"{s}@{t}" for s, t in info["drops"])}' if info.get('drops') else '')
          + f', journal to tick {info["last_tick"]}')
    print(play_line(out, info, args.ticks, args.net_delay))
    return 0


if __name__ == '__main__':
    sys.exit(main())
