"""The restart after a desync, the resync (0.26.3; docs/NETPLAY.md "Restart after a desync").

MANUAL by default (9 Dec, the owner's choice: restarts happen only when the host presses a button): when a netplay game
goes out of sync nothing restarts by itself; the game goes on, every player is told at once (the probe's
mp_menu.oos_watch) and the host's page says so; the host presses Resync when ready (the session page, Escape,
Multiplayer session): the game is saved, the session ends for everyone, the host's launcher continues that save as a new
game by itself and every other launcher joins it again by itself, and a few minutes later everyone plays the same game
again, in sync, where they were (the continue gives every player its ship, place, inventory and mission back). The
automatic restart of 0.26.4 (at the split, no click) is opt-in: X4MP_AUTO_RESTART=1 on the host's PC (auto_mode).
In every mode (the master's relay, direct, LAN).

- The host's launcher (Watch, role 'host'): the host's Resync on the session page (RESYNC; never refused, no loop guard),
  or, with the automatic mode on, the game's first desync (its client's sync view: SYNCVIEW_OUT; its own relay: DESYNC)
  when allowed (allowed(): not within RECENT_S of this launcher's previous automatic restart, at most MAX_RESTARTS in
  WINDOW_S). A press waits for a desync save made after it (the probe asks one at the press: the game continues from
  where the players are, not from the split), it tells
  the relay '1' (every page: "Resync: the game is saved and restarted for everyone, about 4 minutes."), waits for its
  own desync save (the probe asks it at the first desync and at the press, every client at one tick; X4 refusing it during a call or
  cutscene is retried there; the launcher watches the collected file, never a row), then tells the relay '2:<where>'
  (where_word: the continued game's code, the host's lobby port and addresses). Every client then ends its session
  (cause resync) and its launcher closes X4. The host's launcher waits for its relay to end (every client left), and its
  next round (next_round) continues the save: CONTINUE of desync-t<T>, the same mode, name, port, invite token and player,
  started by itself once every player of the old session is back or START_AFTER_S after the lobby opened (the missing
  ones parked).
- Every other launcher (role 'join'): its client's RESYNC_END_SEEN row says where; it closes X4 once its own desync save
  is collected (at most JOIN_SAVE_WAIT_S), and its next round joins again: a LAN game by its invite (the same token), a
  master game by the host's address (direct: its lobby answers with the code) or the code (the master keeps it for the
  continued game), waiting for the host's lobby to open.
- Automatic mode, a restart nobody pressed: no desync save within SAVE_FALLBACK_S (9 Dec: X4 refused it for 133 s while a story's comm video played line after line):
  the newest other save of this game's run (a periodic, milestone or person's save: fallback_save) is continued instead,
  the play since it lost; the page says so. After the host's press it is never taken by itself.
- The host's Cancel, a save not made within SAVE_WAIT_S and no earlier save, a relay that cannot be told (the master's relay before this
  release): the relay hears '0' (or nothing) and the game goes on as before, out of sync, the desync save kept.
- Whenever the game goes on out of sync (no restart: refused by allowed(), failed or cancelled), the host's page says so
  for as long as the session runs and what to do (advice(): Resync, or stop and continue a save; after a split soon
  after a restart or a third in 30 minutes, the newest save of the game from before a split, savedgames.in_sync_save,
  since a desync save of that line would split again), and every client's probe tells its player the same in its chat,
  again every few minutes (mp_menu.oos_watch). 9 Dec: a game continued after a desync split 6 s in, the rule of the
  time (no automatic restart in a game's first 2 minutes, counted from its lobby's start) kept it from restarting, and
  both players played on in games that differed with nothing on their screens. The loop guard now counts restarts, not
  the game's age: a fresh game that splits at once is restarted, a restarted one that splits again soon is not.
"""
import json
import os
from pathlib import Path
import re
import time

RECENT_S = 600         # no automatic restart within this long of this launcher's previous one (a restart takes about
                       # 4 minutes: a game that splits again within some 6 minutes of coming back is a loop)
WINDOW_S = 1800        # at most MAX_RESTARTS automatic restarts in this many seconds (this launcher, every round)
MAX_RESTARTS = 2
SAVE_WAIT_S = 180      # the host's desync save (X4 refuses it during a call: the probe retries it every 20 steps)
SAVE_FALLBACK_S = 60   # no desync save by then (a call or cutscene that never paused): the newest earlier save of this
                       # game restarts it instead (fallback_save), if it has one; else the wait goes on to SAVE_WAIT_S
END_WAIT_S = 40        # after '2': the host's client ends at once; its relay ends when every client left (30 s at most)
JOIN_SAVE_WAIT_S = 30  # a joiner's own desync save still being collected when its session ends
START_AFTER_S = 90     # the continued game starts without a missing player this long after its lobby opened, unless
START_HOLD_MAX_S = 300 # that player's launcher said it is on its way back (X4 restarting: nethost.start_after_due): then
                       # at most this long (a slow PC's X4 restart; the joiner itself looks for REJOIN_WAIT_S)
REJOIN_WAIT_S = 480    # a joiner looks for the continued game this long (the host prepares it, its X4 restarts: 9 Dec
                       # about 3 minutes from the joiner's round to the host's registration; a busy save takes longer).
                       # Its upload is waited for after that, on its own clock (netjoin.UPLOAD_WAIT_S)
LOAD_WAIT_S = 20       # the continued LAN game loads this long after every player is back (a first game: 30 s). A
                       # joiner is 'ready' once its X4 process is up, its page some 10-20 s later: with 10 s (rj2a) its
                       # config was written before the page (the player sees X4's own menu until the load)
SWITCH = 'X4MP_AUTO_RESTART'          # '1': the automatic restart at a split (opt-in); else MANUAL: the host's Resync only
RIG_SWITCH = 'X4LS_AUTO_RESTART'      # the same for test rigs (laptop_run passes X4LS_ only)
RECENT_SWITCH = 'X4LS_RESTART_RECENT_S'  # test rigs: another RECENT_S (laptop_run passes X4LS_ only)

SYNCVIEW_OUT = re.compile(r'SYNCVIEW_OUT first=(\d+)')
RELAY_DESYNC = re.compile(r'NATIVE_GATE DESYNC tick=(\d+) .*?first=(\d+)')
WORD = re.compile(r'RESYNC_WORD slot=(\d+) word=(\S+)')
END_SEEN = re.compile(r'RESYNC_END_SEEN slot=(\d+) where=(\S+)')
ENDED = re.compile(r'SESSION_ENDED slot=\S+ cause=resync ')
RELAY_END = re.compile(r'NATIVE_GATE RESYNC_END ')
RELAY_RESYNC = re.compile(r'NATIVE_GATE RESYNC tick=(\d+) ')   # the relay: the digests equal again after a split
MISMATCHES = re.compile(r' mismatches=(\d+)')
# The split rule's verdict in a client's log (native_gate_syncview.lua M.note_split): the host's page in a game whose relay
# is not this PC's (the master's) reads it there.
SPLIT_ROW = re.compile(r'SYNCVIEW_SPLIT kind=(checking|healed|apart) start=(\d+) last=(\d+) steps=(\S+)(?: why=(\w+))?')
# A split that comes back together (10 Dec: a conversation ended 11 steps apart on two clients, the digests differed for
# 12 steps and were equal again; the page had already said "will not come back together" and the host restarted the game
# for it). The host's page says what the in-game notice says (native_gate_probe.lua mp_menu.oos_check), by the relay's
# rows: "checking" first; apart (the Resync advice) when the relay still has the games apart CHECK_S after the split, or
# CHECK_MAX_S after it at the latest (equal at single steps only); "equal again" once the relay's RESYNC row has held HEAL_S
# without a new DESYNC row. Apart stays apart until a resync.
# 11 Dec (the owner's games: ONE step differed, 23392 and 30561, the next equal again; the second was told "will not come
# back together" for good): the split rule of native_gate_syncview.lua (X4LAN_SPLIT_JUDGE), by the relay's rows: each split
# is judged on its own (a new one after a heal is checked again, not apart at once); a healed one is in sync, a quiet line;
# apart: still apart CHECK_S on, not healed CHECK_MAX_S on, a split at a census step (CENSUS_STRIDE: the census joins the
# digest at that one step only, so its difference is one step: real at once), or FLAP_SPLITS healed ones within FLAP_STEPS.
CHECK_S = 2.0          # about 60 steps
HEAL_S = 2.0
CHECK_MAX_S = 20.0     # about 600 steps
CENSUS_STRIDE = 1800   # native_gate_world_hash_stride's default
FLAP_SPLITS = 3
FLAP_STEPS = 1800
DESYNC_SAVE = re.compile(r'desync-t(\d+)\.json$')

HISTORY = []   # time.time() of each restart this launcher made, across its rounds (allowed())
ROUNDS = [0]   # the restarts this launcher's rounds went through (the session summary's restarts; netlobby.run)

TEXT = {
    'saving': 'Resync: the game is saved and restarted for everyone, about 4 minutes. Saving...',
    'ending': 'Out of sync. The game is saved: it restarts for everyone now, X4 closes and comes back by itself.',
    'cancelled': 'The restart was cancelled: the game goes on out of sync.',
    'fallback': 'Out of sync. X4 could not save the game (a call or cutscene kept playing): it restarts for everyone from '
                'the last save ({label}, step {tick}) instead; play since then is lost.',
    'offer': "Resync: X4 has not saved the game yet (a call or cutscene keeps playing; it is tried again every second). "
             "Wait, or press 'Restart from that save' to restart from the last save ({label}, step {tick}) instead: play "
             "since then is lost.",
    'offer_news': "The resync waits for X4's save. You may restart from the last save instead ({label}, step {tick}; play "
                  "since then is lost): type /resync earlier, or Escape, Multiplayer session, Restart from that save.",
    'restarting': 'Restarting after the desync: X4 comes back into the game by itself.',
    # the host's resync of a game in sync (10 Dec, the owner: a way out of a stuck game): the same steps, no "out of sync"
    'ending_in_sync': 'The game is saved: it restarts for everyone now, X4 closes and comes back by itself.',
    'cancelled_in_sync': 'The restart was cancelled: the game goes on.',
    'back': 'Back in sync.',
    # the host's /restart -N, or the page's Restart from the last save: no save of now, every player back in the save named
    'restart': 'The host restarts the game from the save of {when}: about 3 minutes; X4 closes and comes back by itself.',
    # the host's /restart when the session cannot save any more (it ended: a stop, an error): the newest save there is
    'restart_stopped': 'The game cannot be saved any more: the host restarts it from the save of {when}: about 3 '
                       'minutes; X4 closes and comes back by itself.',
    'restart_none': 'There is no save of this game to restart from yet.',
    'restart_beyond': 'Only {n} save{s} of this game: /restart {range} ({saves}). Nothing was restarted.',
    # the host's bare /restart in a running game: the resync's steps (saved now, continued), its own words
    'saving_restart': 'Restart: the game is saved now and restarted for everyone from that save, about 4 minutes. '
                      'Saving...',
}
# A resync or restart in place (session.run, inplace.py: a gate DLL copy left in these X4s): X4 stays open.
CLOSES = ('X4 closes and comes back into the game by itself', 'X4 closes and comes back by itself')
STAYS = 'X4 stays open and loads the game again by itself'


def inplace_words(text, inplace):
    """text with 'X4 closes and comes back' said as X4 staying open, when the next game loads in place."""
    if inplace and isinstance(text, str):
        for words in CLOSES:
            text = text.replace(words, STAYS)
    return text


WHY = {'manual': 'it restarts only when the host presses Resync', 'recent': 'it split again soon after the last restart',
       'often': 'the game was restarted twice in 30 minutes already', 'master': "the server's relay cannot restart games yet",
       'save': 'the game was not saved in time', 'relay': 'the relay was not told',
       'dropin': 'a game with drop-in slots is not restarted yet', 'cancel': 'the host cancelled it',
       'server': "the server's relay cannot restart a game with drop-in slots yet (the server needs an update)"}
ECHO_S = 15   # a game with drop-in slots on the master's relay: the host's own client hears the end word back this soon


def auto_mode(environ=None):
    """True when the host's launcher restarts a game at its split by itself (X4MP_AUTO_RESTART=1, or X4LS_AUTO_RESTART=1
    for rigs): the 0.26.4 behaviour, opt-in. Off (the default): MANUAL, the host's Resync only."""
    environ = os.environ if environ is None else environ
    return any(str(environ.get(name, '')).strip() == '1' for name in (SWITCH, RIG_SWITCH))


def allowed(now, session_start, manual=False, environ=None, history=None):
    """(True, '') when this desync may restart the game; else (False, why: WHY's key). The host's Resync (manual) always may;
    without the automatic mode (auto_mode) nothing else does ('manual').
    The loop guard counts this launcher's restarts (HISTORY, across its rounds), not the game's age (session_start is
    kept for the callers): a game that splits at once is restarted, one that splits again within RECENT_S of its
    restart is not (its desync save would split again: advice() names an older save)."""
    environ = os.environ if environ is None else environ
    history = HISTORY if history is None else history
    if manual:
        return True, ''
    if not auto_mode(environ):
        return False, 'manual'
    try:
        recent = float(environ.get(RECENT_SWITCH) or RECENT_S)
    except ValueError:
        recent = RECENT_S
    if history and now - max(history) < recent:
        return False, 'recent'
    if sum(1 for t in history if now - t < WINDOW_S) >= MAX_RESTARTS:
        return False, 'often'
    return True, ''


def slot_key(slot):
    """The slot key of a player without a chat name in the round after a restart (savedgames.name_key's form): the host
    registers it for each nameless slot of the save, the joiner sends it for its old slot, so 3..8 players without names
    get their own slots back too."""
    from . import savedgames
    return savedgames.name_key(f'rejoin-slot-{int(slot)}')


# ---- where the continued game is (the relay's word '2:<where>': hex only, the sync view's characters) ----
IPV4 = re.compile(r'(\d{1,3})\.(\d{1,3})\.(\d{1,3})\.(\d{1,3})')


def where_word(code='', port=0, addresses=()):
    """'2:<code>:<port>:<addresses>': the code's ASCII in hex, the host's lobby (TCP) port in hex, its first three IPv4
    addresses in hex (8 digits each, ','), '-' for none."""
    code_hex = str(code or '').encode('ascii', 'ignore').hex()[:32] or '-'
    port_hex = f'{int(port):x}' if port and 0 < int(port) < 65536 else '-'
    ips = []
    for address in addresses or ():
        found = IPV4.fullmatch(str(address))
        if found and all(int(part) < 256 for part in found.groups()) and not str(address).startswith('127.'):
            ips.append(''.join(f'{int(part):02x}' for part in found.groups()))
    # at most 3 addresses: with 8 players' digests, round trips and waits the NGSYNC stays within the gate's 400 characters
    return f'2:{code_hex}:{port_hex}:{",".join(ips[:3]) or "-"}'


def parse_where(text):
    """where_word's fields (without its '2:'): {'code', 'port', 'addresses'}; missing parts empty."""
    parts = (str(text or '').split(':') + ['-', '-', '-'])[:3]
    out = {'code': '', 'port': 0, 'addresses': []}
    if re.fullmatch(r'(?:[0-9a-f]{2}){1,16}', parts[0]):
        code = bytes.fromhex(parts[0]).decode('ascii', 'replace')
        if re.fullmatch(r'[A-Za-z0-9-]{1,16}', code):
            out['code'] = code
    if re.fullmatch(r'[0-9a-f]{1,4}', parts[1]):
        port = int(parts[1], 16)
        out['port'] = port if 0 < port < 65536 else 0
    for item in parts[2].split(','):
        if re.fullmatch(r'[0-9a-f]{8}', item):
            out['addresses'].append('.'.join(str(int(item[i:i + 2], 16)) for i in range(0, 8, 2)))
    return out


def desync_save(run_dir):
    """The newest desync save this PC collected in this run (savedgames.entry of RUN/saves/player/desync-t<T>.json, its
    file gzipped and checked), or None."""
    from . import savedgames
    folder = Path(run_dir) / 'saves' / 'player'
    found = []
    for sidecar in folder.glob('desync-t*.json') if folder.is_dir() else ():
        e = savedgames.entry(sidecar)
        if e is not None and str(e['save']).endswith('.gz'):
            found.append(e)
    return max(found, key=lambda e: e['tick']) if found else None


def fallback_save(run_dir, upto=None):
    """The newest save of this run that is not a desync save (periodic, milestone, a person's), or None: what the restart
    continues when the desync save cannot be made (SAVE_FALLBACK_S). upto: desync saves up to that tick count too (the
    split's save, made before the host's press: the offer to the host)."""
    found = [e for e in run_saves(run_dir) if not ((m := DESYNC_SAVE.search(e['sidecar'].name))
                                                    and (upto is None or int(m.group(1)) > upto))]
    return max(found, key=save_order) if found else None


# Where a run's saves land (saves.Collector, savedgames.save_files): the periodic saves of every client in RUN/saves itself
# (c<K>-t<T>.xml.gz + c<K>-t<T>.json, the list saves.jsonl), the desync and the players' saves in RUN/saves/player, the
# milestones in RUN/saves/milestones. (10 Dec live: the restart looked only in sub-folders and never saw a periodic save.)
RUN_SAVE_PATTERNS = ('c*-t*.json', 'player/*.json', 'milestones/*.json')
CLIENT_SAVE = re.compile(r'^c(\d+)-t\d+\.json$')


def run_saves(run_dir):
    """Every save of this run that can be continued (savedgames.entry, its file gzipped and checked)."""
    return folder_saves(Path(run_dir) / 'saves')


def folder_saves(folder):
    """Every save of a folder laid out as RUN/saves (RUN_SAVE_PATTERNS; an in-place resync's RUN/saves/earlier-<n> too)
    that can be continued."""
    from . import savedgames
    folder = Path(folder)
    found = []
    for pattern in RUN_SAVE_PATTERNS if folder.is_dir() else ():
        for sidecar in sorted(folder.glob(pattern)):
            e = savedgames.entry(sidecar)
            if e is not None and str(e['save']).endswith('.gz'):
                found.append(e)
    return found


def save_order(e):
    """The newest save first: the latest step; of one step's saves (every client saves it) the host's client's (c1), then
    the one collected last."""
    client = CLIENT_SAVE.match(e['sidecar'].name)
    return (e['tick'], -int(client.group(1)) if client else 0, e.get('saved_at') or 0)


# ---- the host's restart from the newest save (/restart; 10 Dec, the owner's ask: a /restart-like command
# for the times a game breaks) ----
# The resync's steps without its save: the newest save the session has (a periodic, milestone, desync or person's save of
# this run; none yet: the save this round started from) is continued for everyone. It works when the session has STOPPED
# (a stop reason: every gate stopped, the relay gone, nothing can be saved) and when the game is stuck. A double trigger is
# ignored. RESTART_TELL_S: in a live session the relay's end word waits this long, so every client's notice is out first.
RESTART_TELL_S = 3
STOPPED = re.compile(r'NATIVE_GATE SESSION_ENDED slot=\S+ cause=(\S+)')


def newest_save(run_dir, origin=None):
    """The newest save of this run of any kind (savedgames.entry, its file gzipped and checked), else origin (the entry of
    the save this round continued), else None."""
    found = run_saves(run_dir)
    if found:
        return max(found, key=save_order)
    return origin or None


def origin_entry(save, log=None):
    """The savedgames entry of the save this round continued, or None. save: a collected save (its sidecar beside it:
    <stem>.json; a resynced round's restart_origin) or the round's snapshot: a continued session's session-save.xml.gz
    (x4ls continue, milestone.prepare) has no sidecar; its continued-from.json beside it names the save it was made from
    (a resumed one: resumed-from.json). 10 Dec live: every x4ls play of a continued game passed its snapshot, so the
    restart never had the save it started from."""
    from . import savedgames
    if not save or not isinstance(save, (str, os.PathLike)):
        return None
    save = Path(save)
    name = save.name
    for suffix in ('.xml.gz', '.gz', '.xml'):
        if name.endswith(suffix):
            name = name[:-len(suffix)]
            break
    e = savedgames.entry(save.with_name(name + '.json'), save=save)   # a renamed copy: checked by its hash
    if e is not None and Path(e['save']) == save:
        return e
    for marker, key in (('continued-from.json', 'milestone'), ('resumed-from.json', 'save')):
        try:
            made = json.loads((save.parent / marker).read_text(encoding='utf-8'))
        except (OSError, ValueError):
            continue
        source = made.get(key) if isinstance(made, dict) else None
        if not source or Path(str(source)) == save:
            continue
        e = origin_entry(Path(str(source)))
        if e is None and isinstance(made.get('sidecar'), str):   # the sidecar the continue read, and the file it continued
            e = savedgames.entry(Path(made['sidecar']), save=Path(str(source)))
        if e is None:   # a resync in place moved it aside (inplace.archive_saves: RUN/saves/earlier-<n>/)
            e = archived_entry(Path(str(source)), made.get('sha256'))
        if e is None and log is not None:
            log(f'rejoin: the save this game continued ({Path(str(source)).name}, named by {marker}) cannot be continued '
                'again (gone, or no sidecar): a /restart waits for a save of this game')
        return e
    return None


def archived_entry(save, sha=None):
    """The entry of a run's save that a resync in place moved aside (inplace.archive_saves: RUN/saves/<kind>/<name> ->
    RUN/saves/earlier-<n>/<kind>/<name>), the newest archive first; sha: the continue's sha256 (the same save, not one of
    the same name from another round). None when there is none."""
    from . import savedgames
    save = Path(save)
    root = next((p for p in save.parents if p.name == 'saves'), None)
    if root is None or not root.is_dir():
        return None
    rel = save.relative_to(root)
    if rel.parts and rel.parts[0].startswith('earlier-'):
        return None
    stem = save.name.split('.')[0]
    folders = [p for p in root.iterdir() if p.is_dir() and EARLIER.fullmatch(p.name)]
    for folder in sorted(folders, key=lambda p: int(EARLIER.fullmatch(p.name).group(1)), reverse=True):
        e = savedgames.entry(folder / rel.with_name(stem + '.json'))
        if e is not None and (not sha or e['sha256'] == sha):
            return e
    return None


# ---- the saves of this game, newest first (/restart -N; 10 Dec, the owner's ask: /restart -1 or -2 goes back
# a save) ----
# -1 is the newest save that exists (what a bare /restart took before it saved first), -2 the one before it, and so on.
# The list: this round's saves (RUN/saves: periodic, milestone, the players', the /resync and /restart saves), then the
# saves of the round this one continued up to the save it continued (the same session: their sidecars name the same
# session save), and so back while a round was the continue of a resync or restart (its session save in a resync-t<T>
# folder: rejoin.play_continue; or a save named directly: x4ls play's restart_origin); the save the game was first
# continued from is the last one. One entry per step of a round (every client saves the same step: the host's client's).
# Steps count from 0 again in a continued round, so rounds are never mixed by step: a round's saves are all newer than
# the round it continued.
EARLIER = re.compile(r'earlier-(\d+)')
RESYNC_FOLDER = re.compile(r'resync-t\d+')
CHAIN_MAX = 12          # rounds followed back at most
SHARE_SAVES = 12        # the saves every client's chat may name (the state file / the lobby state); 'count' is all


def session_snapshot(sidecar):
    """The session save the session that made this save started from (its sidecar's session.snapshot.path), or None."""
    try:
        data = json.loads(Path(sidecar).read_text(encoding='utf-8'))
    except (OSError, ValueError):
        return None
    session = data.get('session') if isinstance(data, dict) and isinstance(data.get('session'), dict) else {}
    snapshot = session.get('snapshot') if isinstance(session.get('snapshot'), dict) else {}
    path = snapshot.get('path')
    if not isinstance(path, str) or not path:
        return None
    path = Path(path)
    if not path.is_absolute() and isinstance(data.get('overlay'), str):   # a kept session names its save beside its overlay
        path = Path(data['overlay']).parent / path
    return path


def same_path(a, b):
    return a is not None and b is not None and os.path.normcase(os.path.abspath(a)) == os.path.normcase(os.path.abspath(b))


def by_restart(origin):
    """True when a round's origin (session.Options.restart_origin or its --snapshot) is a resync's or restart's continue:
    a collected save named directly, or a session save in a resync-t<T> folder (rejoin.play_continue)."""
    if not origin or not isinstance(origin, (str, os.PathLike)):
        return False
    origin = Path(origin)
    return RESYNC_FOLDER.fullmatch(origin.parent.name) is not None or origin.with_name(origin.name.split('.')[0] + '.json').is_file()


def one_per_step(saves, prefer=None):
    """Newest first, one save per step (save_order's choice; prefer: this entry at its step)."""
    best = {}
    for e in saves:
        t, now = e['tick'], best.get(e['tick'])
        if now is None or (now is not prefer and (e is prefer or save_order(e) > save_order(now))):
            best[t] = e
    return [best[t] for t in sorted(best, reverse=True)]


def game_saves(run_dir, origin=None, walk=False, log=None):
    """The saves of this game, newest first (the numbering above). origin: the entry of the save this round continued;
    walk: this round is a resync's or restart's continue (by_restart), so the round of origin is this game's too."""
    out = one_per_step(run_saves(run_dir))
    seen = {os.path.normcase(str(e['sidecar'])) for e in out}
    e = origin
    for _ in range(CHAIN_MAX):
        if e is None or os.path.normcase(str(e['sidecar'])) in seen:
            break
        if not walk:   # the save the game was first continued from: the last one
            out.append(e)
            break
        snapshot = session_snapshot(e['sidecar'])
        root = Path(e['sidecar']).parent
        root = root.parent if root.name in ('player', 'milestones') else root
        mine = [e]
        if snapshot is not None and (root.name == 'saves' or EARLIER.fullmatch(root.name)):
            mine += [x for x in folder_saves(root) if x['tick'] <= e['tick']
                     and same_path(session_snapshot(x['sidecar']), snapshot)]
        part = [x for x in one_per_step(mine, prefer=e) if os.path.normcase(str(x['sidecar'])) not in seen]
        out += part
        seen |= {os.path.normcase(str(x['sidecar'])) for x in part}
        walk = snapshot is not None and RESYNC_FOLDER.fullmatch(snapshot.parent.name) is not None
        e = origin_entry(snapshot, log) if snapshot is not None else None
    return out


def save_when(e, now=None):
    """'16:12 (step 18000, 10 minutes ago)': when the save e was made, in this PC's time of day, its step and how long
    ago."""
    now = time.time() if now is None else now
    at = float(e.get('saved_at') or 0) if isinstance(e, dict) else 0.0
    if at <= 0:
        return f"step {e.get('tick', '?')}" if isinstance(e, dict) else 'an earlier step'
    minutes = max(0, int((now - at) // 60))
    ago = 'just now' if minutes < 1 else '1 minute ago' if minutes == 1 else f'{minutes} minutes ago'
    return f"{time.strftime('%H:%M', time.localtime(at))} (step {e.get('tick', '?')}, {ago})"


def save_share(e, now=None):
    """What every client's page and chat say of the save a restart would continue: {label, tick, when, minutes}."""
    if not isinstance(e, dict):
        return None
    now = time.time() if now is None else now
    at = float(e.get('saved_at') or 0)
    return {'label': str(e.get('label') or ''), 'tick': int(e.get('tick') or 0), 'when': save_when(e, now),
            'minutes': max(0, int((now - at) // 60)) if at > 0 else -1,
            'hhmm': time.strftime('%H:%M', time.localtime(at)) if at > 0 else '', 'at': int(at)}


def saves_text(saves, now=None, n=3):
    """'19:42 (step 1998, 3 minutes ago), 19:30 (step 1640, 15 minutes ago), ...': the newest n of a list."""
    shown = [f'-{i + 1}: {save_when(e, now)}' for i, e in enumerate(saves[:n])]
    return '; '.join(shown) + ('; ...' if len(saves) > n else '')


class Watch:
    """One session's restart after a desync on this PC (the module text). role 'host' decides and tells the relay
    (tell(word) -> True when told); 'join' follows. show(phase, text, running) puts the phase on the page (the lobby
    state's resync). monitor_play feeds it every client and relay line, polls it, and ends the session when over()."""

    def __init__(self, role, run_dir, session_start, log=print, tell=None, where=None, show=None, own_relay=False,
                 clock=time.time, off=None, origin=None, share=None, origin_walk=False, echo=False):
        self.role = role
        self.run_dir = Path(run_dir)
        self.session_start = session_start
        self.log = log
        self.tell = tell
        self.where = where   # host: a function -> where_word's text (the continued game's code and addresses)
        self.show_cb = show
        self.own_relay = own_relay   # direct, LAN: this PC's relay ends the old session (its RESYNC_END row)
        self.off = off               # never restarted (WHY's key)
        self.echo = bool(echo)       # host: the relay's end word must come back to this PC's client (ECHO_S): a game with
                                     # drop-in slots on the master's relay, which a master before 11 Dec does not pass on
        self.clock = clock
        self.phase = 'play'
        self.inplace = False     # the next game loads in these X4s (session.run): the words say X4 stays open
        self.desync = None       # the first differing step seen
        self.manual = False      # the host's Resync
        self.cancel = False      # the host's Cancel
        self.why = ''
        self.since = None
        self.saved = None        # host: the desync save (savedgames entry), or the fallback save
        self.fallback = None     # host: the fallback save looked for (an entry, or False: none)
        self.offer = None        # host, after a press: the earlier save offered to the host (an entry, or False: none)
        self.seen_word = None    # the relay's word as this PC's client saw it (RESYNC_WORD)
        self.seen_where = None   # join: where the continued game is (RESYNC_END_SEEN)
        self.ended = False       # this PC's client ended its session for the restart
        self.relay_over = False
        self.advised = False     # host: the page's advice named the saves (advice(), once the desync save is here)
        self.before = None       # host: the newest desync save's tick when this restart began (-1: none); only a newer one is its save
        self.times = {}          # phase -> clock: the restart's parts for the report
        self.origin = origin     # host: the entry of the save this round continued (newest_save's last choice)
        self.origin_walk = origin_walk   # host: this round is a resync's or restart's continue (game_saves walks back)
        self.restart_now = False # host: the host's bare /restart: the resync's steps (a save now), its words
        self.share = share       # host: share(state) tells every client the newest save and a restart (x4ls play's file)
        self.restarting = False  # host: the host's /restart (no save step: self.saved is the newest save)
        self.restart_failed = False
        self.stopped = None      # a client of this PC ended its session (a stop, an error, Leave): its cause
        self.shared = None       # host: what share() was told last
        self.shared_at = None
        self.split_at = None     # host: the clock of the split's first row (heal_verdict)
        self.split_tick = None   # the step of the relay's newest DESYNC row
        self.healed_tick = None  # the step of the relay's newest RESYNC row (the digests equal again)
        self.healed_at = None
        self.verdict = None      # 'checking', 'healed' or 'apart' (heal_verdict), as the page was last told
        self.splits = 0          # the relay's DESYNC rows (one at a split, then one every 600 steps while apart)
        self.open = None         # the split being judged: {start, at, base (the relay's mismatches before it)}
        self.healed = []         # the first steps of the healed splits (FLAP_SPLITS)
        self.healed_split = None # the newest healed split {start, steps}
        self.apart = None        # the real desync {start, why}
        self.healed_count = None # the relay's mismatches at its newest RESYNC row
        self.client_split = None # the split rule's newest verdict in this PC's client log (SPLIT_ROW): no relay rows here

    # ---- input ----
    def client_line(self, k, line):
        if 'SYNCVIEW_SPLIT' in line:
            found = SPLIT_ROW.search(line)
            if found:
                steps = found.group(4)
                self.client_split = {'kind': found.group(1), 'start': int(found.group(2)),
                                     'steps': int(steps) if steps.isdigit() else 1, 'why': found.group(5) or ''}
            return
        if 'SYNCVIEW_OUT' in line:
            found = SYNCVIEW_OUT.search(line)
            if found and self.desync is None:
                self.desync = int(found.group(1))
                self.split_at = self.clock()
                self.mark('desync')
        if 'RESYNC_' not in line and 'SESSION_ENDED' not in line:
            return
        stopped = STOPPED.search(line)
        if stopped and stopped.group(1) != 'resync' and self.stopped is None:
            self.stopped = stopped.group(1)   # the session is over here: a restart needs no relay and no wait
            self.mark('stopped')
        found = WORD.search(line)
        if found:
            self.seen_word = None if found.group(2) == '-' else found.group(2)
            if self.role == 'join':
                if self.seen_word == '1':
                    self.mark('saving')
                    self.show('saving', TEXT['saving'], True)
                elif self.seen_word is None and self.phase == 'play' and 'saving' in self.times:
                    self.show('cancelled', self.text('cancelled'))
        found = END_SEEN.search(line)
        if found:
            self.seen_where = parse_where(found.group(2))
            self.ended = True
            self.mark('ended')
        if ENDED.search(line):
            self.ended = True
            self.mark('ended')

    def relay_line(self, line):
        found = RELAY_DESYNC.match(line)
        if found:
            self.split_tick = int(found.group(1))
            self.splits += 1
            if self.split_at is None:
                self.split_at = self.clock()
            if self.open is None and self.verdict != 'apart':   # a new split (an unsettled one goes on: CHECK_MAX_S)
                count = MISMATCHES.search(line)
                first = int(found.group(2))   # the session's first differing step: the first split's own
                self.open = {'start': first if not self.healed and self.healed_split is None else self.split_tick, 'at': self.clock(),
                             'base': int(count.group(1)) - 1 if count else None}
        if found and self.desync is None:
            self.desync = int(found.group(2))
            self.mark('desync')
        found = RELAY_RESYNC.match(line)
        if found:
            self.healed_tick, self.healed_at = int(found.group(1)), self.clock()
            count = MISMATCHES.search(line)
            self.healed_count = int(count.group(1)) if count else None
        if RELAY_END.match(line):
            self.relay_over = True
            self.mark('relay_end')

    def request(self, on, restart=False):
        """The host's Resync (on) or Cancel (not on). restart: the host's bare /restart (RESYNC|restart): the same steps
        (the game saved now and continued), told as a restart."""
        if self.role != 'host':
            return
        if on:
            if self.phase in ('play', 'off', 'failed', 'cancelled'):
                self.log('rejoin: the host ' + ('typed /restart: the game is saved now and restarted for everyone from that '
                                                'save' if restart else 'pressed Resync: the game is saved and restarted for everyone'))
                self.restart_now = bool(restart)
                self.manual = True
                self.phase = 'play'
                self.before = None   # a desync save from before the press (the split's) is not this restart's
                self.offer = None
        elif self.phase == 'saving':
            self.log('rejoin: the host cancelled the restart')
            self.cancel = True

    def saves(self):
        """The saves of this game, newest first (game_saves): /restart -N takes the N-th."""
        return game_saves(self.run_dir, self.origin, self.origin_walk, self.log)

    def restart(self, back=None):
        """The host's /restart -N (back N: the N-th save of game_saves, no save made now), or RESTART without a number
        (the page's Restart from the last save; the chat's /restart when the session cannot save any more): the newest
        save of the game. True when it starts; a second one while a restart or resync runs is ignored; an N beyond the
        list changes nothing and tells the host the list."""
        if self.role != 'host':
            return False
        if self.restarting or self.phase not in ('play', 'off', 'failed', 'cancelled'):
            self.log('rejoin: the host asked a restart while one is under way: ignored')
            return False
        saves = self.saves()
        if not saves:
            self.log('rejoin: the host asked a restart: this game has no save to restart from yet')
            self.show('failed', TEXT['restart_none'], news=TEXT['restart_none'])
            self.tell_clients('none', TEXT['restart_none'])
            return False
        now = self.clock()
        if back is not None and not 1 <= back <= len(saves):
            text = TEXT['restart_beyond'].format(n=len(saves), s='' if len(saves) == 1 else 's',
                                                 range='-1' if len(saves) == 1 else f'-1 .. -{len(saves)}',
                                                 saves=saves_text(saves, now))
            self.log(f'rejoin: the host asked /restart -{back}: {text}')
            self.tell_clients('none', text)
            return False
        e = saves[(back or 1) - 1]
        self.restarting, self.restart_failed, self.manual, self.cancel = True, False, True, False
        self.saved, self.offer = e, None
        self.phase, self.since = 'restart', now
        self.mark('restart')
        words = save_share(e, now)
        text = TEXT['restart_stopped' if back is None and self.stopped else 'restart'].format(when=words['when'])
        self.log(f"rejoin: the host restarts the game from {e['save'].name} (step {e['tick']}, {words['when']}"
                 + (f', /restart -{back} of {len(saves)} saves' if back is not None else '') + ')'
                 + (f'; the session had ended ({self.stopped})' if self.stopped else '') + ': every player comes back in it')
        self.show('restarting', text, True, news=text, restart=words)
        self.tell_clients('restarting', text)
        return True

    def tell_clients(self, phase, text=''):
        """share(): the newest save and the restart's phase for every client's page and chat (x4ls play's state file)."""
        if self.share is None or self.role != 'host':
            return
        now = self.clock()
        saves = self.saves()
        e = self.saved if self.restarting else (saves[0] if saves else None)
        state = {'phase': phase, 'text': inplace_words(text, self.inplace), 'save': save_share(e, now) if e else None,
                 'saves': [save_share(x, now) for x in saves[:SHARE_SAVES]], 'count': len(saves)}
        self.shared, self.shared_at = (phase, e['tick'] if e else None, len(saves)), now
        self.shared_state = state
        try:
            self.share(state)
        except Exception as error:   # noqa: BLE001 - the clients' line is never worth the restart
            self.log(f'rejoin: the clients were not told: {type(error).__name__}: {error}')

    def progress(self, step, **fields):
        """A step of the change in place for every client's page (RUN/restart-state.lua inplace={step, ...}): the last
        shared state with it."""
        if self.share is None or self.role != 'host':
            return
        state = dict(getattr(self, 'shared_state', None) or {'phase': self.phase, 'text': ''})
        state['inplace'] = {'step': step, **{k: v for k, v in fields.items() if v is not None}}
        self.shared_state = state
        try:
            self.share(state)
        except Exception as error:   # noqa: BLE001 - the clients' line is never worth the change
            self.log(f'rejoin: the clients were not told the step: {type(error).__name__}: {error}')

    def take_offer(self):
        """The host's 'Restart from that save' (RESYNC|offer): the restart continues the offered earlier save."""
        if self.role != 'host' or self.phase != 'saving' or not self.offer or self.fallback:
            return False
        self.fallback = self.offer
        self.mark('fallback')
        self.log(f"rejoin: the host chose the earlier save {self.offer['save'].name} (tick {self.offer['tick']}): the "
                 f"restart continues it")
        self.show('saving', TEXT['fallback'].format(label=self.offer['label'], tick=self.offer['tick']), True)
        return True

    # ---- the steps ----
    def mark(self, what):
        self.times.setdefault(what, self.clock())

    def text(self, key):
        """TEXT[key], or its in-sync form when no split is known or it matched again (the host's resync of a game in sync)."""
        insync = self.desync is None or self.verdict in ('healed', 'checking')
        return TEXT.get(f'{key}_in_sync', TEXT[key]) if insync else TEXT[key]

    def show(self, phase, text, running=False, **extra):
        text = inplace_words(text, self.inplace)
        if 'news' in extra:
            extra['news'] = inplace_words(extra['news'], self.inplace)
        if self.show_cb is not None:
            try:
                self.show_cb({'phase': phase, 'text': text, 'running': bool(running), **extra})
            except Exception as error:   # noqa: BLE001 - the page's line is never worth the restart
                self.log(f'rejoin: the page was not told: {type(error).__name__}: {error}')

    def told(self, word):
        if self.tell is None:
            return False
        try:
            return bool(self.tell(word))
        except Exception as error:   # noqa: BLE001 - a relay that cannot be told: no restart
            self.log(f'rejoin: the relay was not told {word[:1]}: {type(error).__name__}: {error}')
            return False

    def heal_verdict(self, now=None):
        """Where the newest split stands (the module's split rule): 'checking', 'healed' or 'apart' (sticky)."""
        now = self.clock() if now is None else now
        if self.verdict == 'apart' or self.apart is not None or self.desync is None:
            return 'apart'
        if self.splits == 0 and self.client_split is not None:   # no relay rows on this PC: its client's verdict
            c = self.client_split
            if c['kind'] == 'apart':
                self.apart = self.apart or {'start': c['start'], 'why': c['why'] or 'apart'}
                return 'apart'
            if c['kind'] == 'healed':
                self.healed_split = {'start': c['start'], 'steps': c['steps']}
                return 'healed'
            return 'apart' if self.split_at is not None and now - self.split_at >= CHECK_MAX_S else 'checking'
        o = self.open
        if o is None:
            if self.healed_split is not None:
                return 'healed'
            if self.splits == 0 and self.split_at is not None:   # only this client's word (SYNCVIEW_OUT), no verdict
                o = self.open = {'start': self.desync, 'at': self.split_at, 'base': None}
            else:
                return self.verdict or 'checking'
        if o['start'] and o['start'] % CENSUS_STRIDE == 0:
            self.apart = {'start': o['start'], 'why': 'census'}
            return 'apart'
        healed = self.healed_tick is not None and (self.split_tick is None or self.healed_tick > self.split_tick)
        if healed and now - self.healed_at >= HEAL_S:
            self.healed.append(o['start'])
            steps = self.healed_count - o['base'] if self.healed_count is not None and o['base'] is not None else 1
            self.healed_split = {'start': o['start'], 'steps': max(1, steps)}
            self.open = None
            if sum(1 for start in self.healed if o['start'] - start < FLAP_STEPS) >= FLAP_SPLITS:
                self.apart = {'start': o['start'], 'why': 'often'}
                return 'apart'
            return 'healed'
        since = now - o['at']
        if since >= CHECK_MAX_S or (since >= CHECK_S and not healed):
            self.apart = {'start': o['start'], 'why': 'flicker' if since >= CHECK_MAX_S and healed else 'stays'}
            return 'apart'
        return 'checking'

    def split_words(self):
        """'One step differed at step 577 and matched again' (the newest healed split)."""
        s = self.healed_split or {'start': self.desync, 'steps': 1}
        if s['steps'] <= 1:
            return f"One step differed at step {s['start']} and matched again"
        return f"{s['steps']} steps differed from step {s['start']} and matched again"

    def advice(self, why):
        """The host's page line while the game goes on out of sync without a restart: what happened and what to do. A
        split refused for coming soon after a restart or the third in 30 minutes is a game that splits again from its desync
        save: the newest save of the game from before a split (savedgames.in_sync_save) is the one to continue."""
        step = f' since step {self.desync}' if self.desync is not None else ''
        if why == 'server':   # said once: pressing again would do the same (never "press Resync" here)
            saved = desync_save(self.run_dir)
            name = (f"{saved['save'].name.split('.')[0]} (step {saved['tick']})" if saved is not None
                    else "this game's newest save")
            state = f'Out of sync{step}: the' if self.desync is not None else 'The'
            return (f"{state} restart did not happen: {WHY['server']}. The game goes on. To restart it: stop the game and "
                    f"host it again with Continue from {name}; the other players join it with the code.")
        if self.restart_failed:   # the host's /restart that could not end the session
            return f"The restart did not happen ({WHY.get(why, why)}): the game goes on. Try /restart again."
        if self.desync is None and self.manual:   # the host's resync of a game in sync: it goes on as it was
            if why == 'cancel':
                return TEXT['cancelled_in_sync']
            again = ' Press Resync to try again.' if why in ('save', 'relay') else ''
            return f"The resync did not happen ({WHY.get(why, why)}): the game goes on.{again}"
        saved = desync_save(self.run_dir)
        verdict = self.heal_verdict() if why == 'manual' else 'apart'
        if verdict == 'checking':
            start = (self.open or {}).get('start', self.desync)
            return f"In sync so far: checking a difference at step {start}."
        if verdict == 'healed':
            return f"{self.split_words()}: the game is in sync."
        if self.apart and self.apart.get('start'):
            step = f" since step {self.apart['start']}"
        if why == 'manual':
            text = (f"Out of sync{step}: the players' games differ and will not come back together. Nothing restarts by "
                    f"itself: press Resync when you are ready. The game is then saved and restarted for everyone, about "
                    f"4 minutes (X4 closes and comes back by itself, everyone where they are).")
            if HISTORY and self.clock() - max(HISTORY) < RECENT_S and saved is not None:
                older = None
                try:
                    from . import savedgames
                    older = savedgames.in_sync_save(self.run_dir.parent, saved['game'])
                except Exception as error:   # noqa: BLE001 - the advice without the save's name
                    self.log(f'rejoin: no older save found: {type(error).__name__}: {error}')
                if older:
                    text += (f" It split again soon after the last restart: if it splits again, stop and Continue "
                             f"'{older['label']}' (step {older['tick']}), the newest save from before the split.")
            return text
        head = f"Out of sync{step}: the players' games differ and stay apart. No restart ({WHY.get(why, why)})."
        if why in ('recent', 'often'):
            older = None
            if saved is not None:
                try:
                    from . import savedgames
                    older = savedgames.in_sync_save(self.run_dir.parent, saved['game'])
                except Exception as error:   # noqa: BLE001 - the advice without the save's name
                    self.log(f'rejoin: no older save found: {type(error).__name__}: {error}')
            what = (f"Continue '{older['label']}' (step {older['tick']}), the newest save from before the split"
                    if older else 'Continue a save from before the first split')
            return f'{head} Stop the game and host it again: {what}. Its desync save would split again.'
        name = saved['save'].name.split('.')[0] if saved is not None else 'its desync save'
        return f'{head} Press Resync, or stop the game and host it again with Continue from {name}.'

    def advise(self, phase, why):
        if why == 'manual':
            self.verdict = self.heal_verdict()
            if self.verdict in ('checking', 'healed'):
                phase = self.verdict   # not 'flagged': the page offers no Resync for it (native_gate_lobby.lua)
        text = self.advice(why)
        self.told_split = self.healed_split
        self.log(f'rejoin: told the page: {text}')
        self.show(phase, text)

    def give_up(self, why):
        self.phase = 'failed'
        self.why = why
        self.told('0')
        self.log(f'rejoin: no restart ({WHY.get(why, why)}): the game goes on out of sync, the desync save is kept')
        self.advise('failed', why)
        self.advised = desync_save(self.run_dir) is not None

    def poll(self, keeper=None):
        now = self.clock()
        if self.role == 'join':
            if self.ended and self.phase == 'play':
                self.phase, self.since = 'ending', now
                self.log('rejoin: the session ended for the restart after the desync: '
                         + ('X4 stays open: this PC joins the continued game by itself' if self.inplace else
                            'X4 closes, then this PC joins the continued game by itself'))
                self.show('restarting', self.text('ending'), True)
            if self.phase == 'ending':
                pending = bool(keeper is not None and (keeper.milestone_pending or keeper.zipping()))
                if not pending or now - self.since > JOIN_SAVE_WAIT_S:
                    self.phase = 'over'
            return
        if self.share is not None and self.phase == 'play' and (self.shared_at is None or now - self.shared_at >= 10):
            saves = self.saves()   # every client's page names the save a /restart would take, the chat the list
            if self.shared is None or self.shared[1:] != (saves[0]['tick'] if saves else None, len(saves)) \
                    or now - self.shared_at >= 60:
                self.tell_clients('play')
            else:
                self.shared_at = now
        if self.phase == 'restart':
            if self.stopped is None and now - self.since < RESTART_TELL_S:
                return   # every client's notice first
            word = self.where() if callable(self.where) else where_word()
            if not self.told(word) and self.stopped is None:
                self.restarting, self.restart_failed, self.saved = False, True, None
                self.give_up('relay')
                return
            self.phase, self.since = 'ending', now
            self.mark('told_end')
            self.log(f"rejoin: restart from {self.saved['save'].name} (save {self.saved['id']}, tick {self.saved['tick']}): "
                     + ('the session had ended: this PC continues it now' if self.stopped else
                        'every client ends its session now, then this PC continues it'))
        if self.phase == 'play' and (self.desync is not None or self.manual):
            ok, why = (False, self.off) if self.off else allowed(now, self.session_start, manual=self.manual)
            if not ok:
                self.phase, self.why = 'off', why
                self.log(f'rejoin: a step differed at {self.desync}: no automatic restart ({WHY[why]}); the split rule judges '
                         'it, the host can press Resync')
                self.advise('flagged', why)
                self.advised = desync_save(self.run_dir) is not None
                return
            if not self.told('1'):
                self.phase, self.why = 'off', 'relay' if self.tell is not None else 'master'
                self.log(f'rejoin: out of sync: no restart ({WHY[self.why]})')
                self.advise('flagged', self.why)
                self.advised = desync_save(self.run_dir) is not None
                return
            self.phase, self.since, self.cancel = 'saving', now, False
            if self.before is None:
                newest = desync_save(self.run_dir)
                self.before = newest['tick'] if newest is not None else -1
            self.mark('saving')
            self.log(f'rejoin: out of sync at step {self.desync}: the game is saved and restarted for everyone' if self.desync is not None
                     else 'rejoin: in sync, the host asked a resync: the game is saved and restarted for everyone')
            self.show('saving', TEXT['saving_restart' if self.restart_now else 'saving'], True)
        if self.phase == 'off' and self.why == 'manual' and self.desync is not None and \
                (self.heal_verdict(now) != self.verdict or self.healed_split is not getattr(self, 'told_split', None)):
            self.advise('flagged', 'manual')   # the split matched again, a new one is checked, or it is apart now
        if self.phase in ('off', 'failed', 'cancelled') and not self.advised and desync_save(self.run_dir) is not None:
            self.advised = True   # the desync save came after the line: the line again, with the saves named
            self.advise({'off': 'flagged'}.get(self.phase, self.phase), self.why)
        if self.phase == 'saving':
            if self.cancel:
                self.phase = 'cancelled'
                self.told('0')
                self.why = 'cancel'
                self.advise('cancelled', 'cancel')
                self.advised = desync_save(self.run_dir) is not None
                return
            self.saved = desync_save(self.run_dir)
            if self.saved is not None and self.before is not None and self.saved['tick'] <= self.before:
                self.saved = None   # the split's save (or an older restart's): the press waits for its own
            if self.saved is None and self.fallback is None and not self.manual and now - self.since > SAVE_FALLBACK_S:
                self.fallback = fallback_save(self.run_dir) or False
                if self.fallback:
                    self.mark('fallback')
                    self.log(f"rejoin: no desync save after {SAVE_FALLBACK_S} s (X4 refused it): the restart continues the "
                             f"newest earlier save {self.fallback['save'].name} (tick {self.fallback['tick']}) instead")
                    self.show('saving', TEXT['fallback'].format(label=self.fallback['label'], tick=self.fallback['tick']), True)
            if self.saved is None and self.manual and self.offer is None and now - self.since > SAVE_FALLBACK_S:
                # after the host's press no earlier save is taken by itself: it is offered to the host
                self.offer = fallback_save(self.run_dir, upto=self.before) or False
                if self.offer:
                    self.log(f"rejoin: no desync save after {SAVE_FALLBACK_S} s (X4 refused it): the host may restart from "
                             f"the earlier save {self.offer['save'].name} (tick {self.offer['tick']}) instead")
                    words = {'label': self.offer['label'], 'tick': self.offer['tick']}
                    self.show('saving', TEXT['offer'].format(**words), True, offer=dict(words),
                              news=TEXT['offer_news'].format(**words))
            if self.saved is None and self.fallback:
                self.saved = self.fallback
            if self.saved is None:
                if now - self.since > SAVE_WAIT_S:
                    self.give_up('save')
                return
            word = self.where() if callable(self.where) else where_word()
            if not self.told(word):
                self.give_up('relay')
                return
            self.phase, self.since = 'ending', now
            self.mark('told_end')
            self.log(f"rejoin: saved as {self.saved['save'].name} (save {self.saved['id']}, tick {self.saved['tick']}): "
                     f'every client ends its session now, then this PC continues it')
            self.show('restarting', self.text('ending'), True)
        if self.phase == 'ending':
            # a session that had ended already (a stop): no client ends for the word, its relay may be gone
            gone = self.stopped is not None and self.restarting and now - self.since >= RESTART_TELL_S
            if self.echo and not (self.ended or gone or self.stopped is not None):
                # the master's relay of a drop-in game: the word reaches every client through it, this PC's too; a
                # master before 11 Dec drops it: nobody ends, so this PC does not end alone either (the others would
                # be left in a game without their host)
                if now - self.since <= ECHO_S:
                    return
                self.log(f"rejoin: the server's relay did not pass the end word on within {ECHO_S} s (a game with drop-in "
                         f"slots on a server before 11 Dec): nothing is restarted")
                self.restarting, self.saved = False, None
                self.give_up('server')
                return
            client_done = self.ended or gone or now - self.since > 20
            relay_done = self.relay_over or not self.own_relay or gone or now - self.since > END_WAIT_S
            if client_done and relay_done:
                self.phase = 'over'
                HISTORY.append(now)

    def over(self):
        return self.phase == 'over'

    def busy(self):
        """A restart or resync told to end the session (its notice, its end): the session is held until over() (both
        phases end by themselves within seconds once the session has ended)."""
        return self.phase in ('restart', 'ending')

    def result(self):
        """What the next round needs (next_round) and the report's parts."""
        start = self.times.get('desync') or self.times.get('saving') or self.times.get('restart')
        parts = {k: round(v - start, 1) for k, v in sorted(self.times.items(), key=lambda kv: kv[1])} if start else {}
        out = {'role': self.role, 'desync': self.desync, 'manual': self.manual, 'restart': self.restarting, 'parts_s': parts,
               'restarts': len(HISTORY), 'ended_at': self.clock()}
        if self.saved is not None:
            out.update(save_id=self.saved['id'], save=str(self.saved['save']), tick=self.saved['tick'])
        if self.seen_where is not None:
            out['where'] = self.seen_where
        return out


# ---- the next round (netlobby.run) ----
def next_round(result, info):
    """The first request of the lobby round after a restart, or None: the host continues its desync save, a joiner joins
    again. result: the round's (its 'rejoin' from Watch.result); info: the job's session_info['rejoin']."""
    r = (result or {}).get('rejoin') if isinstance(result, dict) else None
    if not isinstance(r, dict) or not isinstance(info, dict):
        return None
    if r.get('role') == 'host':
        if not r.get('save_id'):
            return None
        from . import netplay
        name = netplay.clean_name(info.get('name') or '')
        slot = int(info.get('slot') or 1)
        # A game with drop-in slots continues in its own shape (10 Dec): its slot count and its open slots. A slot nobody
        # joined is no player of the save (savedgames: left out) and is open again; one a player dropped into is an
        # ordinary slot of the save, its player a returning one (nethost.continue_plan opens new players' slots only).
        opened = [int(k) for k in info.get('open') or () if str(k).isdigit()]
        shape = f"|players={int(info['players'])}|open={','.join(map(str, sorted(opened)))}" \
            if opened and int(info.get('players') or 0) > 1 else ''
        return f"CONTINUE|{1 if info.get('public') else 0}|{r['save_id']}|{name}|slot={slot}{shape}"
    where = r.get('where') or {}
    return join_text(info, where)


def join_text(info, where):
    """The JOINCODE text a joiner joins the continued game with: a LAN game's invite (the host keeps its token), a
    master game's host address in direct mode (its lobby answers with the game's code), else the code."""
    from . import lobby
    mode = info.get('mode')
    port = int(where.get('port') or info.get('tcp_port') or 0)
    addresses = [a for a in [info.get('address'), *(where.get('addresses') or ())] if a]
    addresses = list(dict.fromkeys(addresses))
    if mode == 'lan' and info.get('token') and addresses and port:
        return 'JOINCODE|' + lobby.invite(addresses[0], port - 1, info['token'])
    code = where.get('code') or info.get('code') or ''
    if mode == 'direct' and addresses and port:
        return 'JOINCODE|' + ','.join(f'{a}:{port}' for a in addresses[:4])
    if code:
        return 'JOINCODE|' + code
    if addresses and port:
        return 'JOINCODE|' + ','.join(f'{a}:{port}' for a in addresses[:4])
    return None


# ---- x4ls play: the resync of a game whose every player is on this PC (a test or a hand-test launch) ----
# 10 Dec, after a hand-test desync: no Resync button could be found. Such a game has no lobby launcher behind it:
# the host's request (the chat's /resync: the probe's X4LAN_RESYNC_UI, a '[X4LAN] LOBBY REQUEST RESYNC' row in its X4 log)
# reached nobody. x4ls play now plays the host's launcher itself (play_watch): the same Watch, its word to its own relay
# through the control file, its session's end; then x4ls play continues the save (milestone.prepare) and plays the
# continued game with the same settings (play_round). X4 closes and comes back, as in the installed app (the no-restart
# design is another piece of work). The probe names /resync in its notice when the config says so
# (native_gate_play_resync, written by session.run for such a game).
# RESYNC|restart: the host's bare /restart in a running game (the resync's steps, told as a restart); RESTART|back=N: the
# host's /restart -N (fields added to the rows of 0.26.4: RESYNC and RESTART alone keep their meaning)
PLAY_REQUEST = re.compile(r'\[X4LAN\] LOBBY REQUEST (RESYNC(?:\|cancel|\|offer|\|restart)?|RESTART(?:\|back=(\d{1,4}))?)\s*$')
PLAY_STATE = 'restart-state.lua'   # RUN/: the newest save and a restart for every client's probe (native_gate_play_restart)
PLAY_SWITCH = 'X4LS_PLAY_RESYNC'   # '0': x4ls play leaves the host's request alone (the probe then says no resync is offered)


def play_resync_on(environ=None):
    environ = os.environ if environ is None else environ
    return str(environ.get(PLAY_SWITCH, '1')).strip() != '0'


def play_watch(run_dir, control, session_start, log=print, clock=time.time, origin=None):
    """The host's Watch of an x4ls play game: its relay is this PC's (control: the relay's --control-file); origin: the
    save this round continued (the restart's save while the run has none of its own). Every client reads the newest save
    and a restart from RUN/restart-state.lua (play_state_text)."""
    def tell(word):
        with open(control, 'a', encoding='ascii') as f:
            print(f'resync {word}', file=f)
        log(f"rejoin: told this PC's relay '{word[:1]}'")
        return True
    path = Path(run_dir) / PLAY_STATE

    def share(state):
        tmp = path.with_name(path.name + '.tmp')
        tmp.write_text(play_state_text(state), encoding='utf-8')
        os.replace(tmp, path)
    return Watch('host', run_dir, session_start, log, tell=tell, own_relay=True, clock=clock,
                 origin=origin_entry(origin, log), share=share, origin_walk=by_restart(origin))


def lua_text(value):
    """A Lua string literal of value (printable ASCII only)."""
    text = ''.join(c if 32 <= ord(c) < 127 else '?' for c in str(value or ''))
    return '"' + text.replace('\\', '\\\\').replace('"', '\\"') + '"'


def play_state_text(state):
    """RUN/restart-state.lua: 'return {phase=..., text=..., save={label, tick, hhmm, at}, saves={{...}, ...}, count=N}'
    (the probe's loadfile; saves: the game's saves newest first, /restart -1 first; count: all of them)."""
    state = state or {}
    save = state.get('save') or None

    def one(e):
        return (f"{{label={lua_text(e.get('label'))},tick={int(e.get('tick') or 0)},"
                f"hhmm={lua_text(e.get('hhmm'))},at={int(e.get('at') or 0)}}}")
    fields = [f"phase={lua_text(state.get('phase') or 'play')}", f"text={lua_text(state.get('text') or '')}"]
    if save:
        fields.append(f"save={one(save)}")
    if isinstance(state.get('saves'), list):
        fields.append('saves={' + ','.join(one(e) for e in state['saves'] if isinstance(e, dict)) + '}')
        fields.append(f"count={int(state.get('count') or 0)}")
    step = state.get('inplace') or None
    if step:   # a change in place (Watch.progress): its step and the numbers the page's bar and countdown use
        parts = [f"step={lua_text(step.get('step'))}"]
        parts += [f'{k}={int(step[k])}' for k in ('since', 'expect', 'load_at', 'tick') if step.get(k) is not None]
        fields.append('inplace={' + ','.join(parts) + '}')
    return 'return {' + ','.join(fields) + '}\n'


# ---- test rigs: the host's restart after a stop (a rig's scripted chat ops do not run once the session stopped) ----
TEST_RESTART = 'X4LS_TEST_RESTART_AFTER_STOP'   # 'T:S': every gate stops at step T, the restart is asked S s later
TEST_RESTART_FORM = re.compile(r'(\d{1,7}):(\d{1,4}(?:\.\d+)?)')


def test_restart_after(text=None):
    """(T, S) of X4LS_TEST_RESTART_AFTER_STOP='T:S', or None without it."""
    text = (os.environ.get(TEST_RESTART, '') if text is None else text).strip()
    if not text:
        return None
    found = TEST_RESTART_FORM.fullmatch(text)
    if not found or int(found.group(1)) < 1:
        raise SystemExit(f"{TEST_RESTART} must be 'step:seconds' (the stop's step >= 1), not {text!r}")
    return int(found.group(1)), float(found.group(2))


class AfterStop:
    """monitor_play's test hook: S s after the first client's session ended (any cause but a resync's: the rig's
    stop at step T may end as 'error', the probe's next assert of that step) or its gate stopped, the host client's request row of a
    restart (LINE: the row the ended page's button and the chat's /restart write into the host's X4 log) goes to the
    client hook, so play_hook takes it as it takes the probe's. Until then a --close-when-over round stays open."""
    LINE = '[X4LAN] LOBBY REQUEST RESTART'

    def __init__(self, seconds, clock=time.time):
        self.seconds, self.clock = seconds, clock
        self.stopped_at = None
        self.fired = False

    @classmethod
    def from_env(cls, log=print, text=None):
        found = test_restart_after(text)
        if not found:
            return None
        log(f'test: {TEST_RESTART}: every gate stops at step {found[0]}; the host asks the restart {found[1]:g} s later')
        return cls(found[1])

    @staticmethod
    def session_over(ended, stopped):
        """monitor_play's ended (client -> SESSION_ENDED cause) and stopped (client -> stop reason or a word): the
        session ended on a client for any cause but a resync's (nr7b1 live: the rig's stop from Lua leaves its step half
        done and the probe's next assert of that step ends it as 'error'), or a gate stopped."""
        return any(c != 'resync' for c in ended.values()) or any(type(r) is int for r in stopped.values())

    def due(self, stopped):
        """True once (the request is to be made now): a stop seen at least S s ago."""
        if self.fired or not stopped:
            return False
        now = self.clock()
        if self.stopped_at is None:
            self.stopped_at = now
        if now - self.stopped_at < self.seconds:
            return False
        self.fired = True
        return True

    def held(self):
        """The round stays open: the request is not made yet."""
        return not self.fired


def play_hook(watch, host=None, then=None):
    """monitor_play's client hook for play_watch: every client's lines to the Watch, the host client's requests (Resync,
    Cancel, the earlier save) to it as the lobby launcher's dispatch does (host None: any client's, all on this PC; the
    probe lets only the host's slot ask); then: the hook before it."""
    def hook(k, line):
        try:
            watch.client_line(k, line)
            if (host is None or k == host) and ('LOBBY REQUEST RESYNC' in line or 'LOBBY REQUEST RESTART' in line):
                found = PLAY_REQUEST.search(line)
                if found and found.group(1).startswith('RESTART'):
                    watch.restart(int(found.group(2)) if found.group(2) else None)
                elif found and found.group(1) == 'RESYNC|offer':
                    watch.take_offer()
                elif found:
                    watch.request(found.group(1) != 'RESYNC|cancel', restart=found.group(1) == 'RESYNC|restart')
        finally:
            if then is not None:
                then(k, line)
    return hook


def play_relay_hook(watch, then=None):
    """monitor_play's relay hook for play_watch: the relay's DESYNC and RESYNC_END rows to the Watch; then: the hook before it."""
    def hook(line):
        try:
            watch.relay_line(line)
        finally:
            if then is not None:
                then(line)
    return hook


def play_continue(result, gate_dll, log=print, prepare=None):
    """The continued game of a resynced x4ls play round (its result's 'rejoin' names the save): a new session folder
    beside the save's run (RUN/resync-t<T>), made by the continue (milestone.prepare). Returns (overlay, snapshot)."""
    r = (result or {}).get('rejoin') if isinstance(result, dict) else None
    if not isinstance(r, dict) or not r.get('save'):
        return None
    from . import milestone
    save = Path(r['save'])
    out = Path(result.get('run_dir') or save.parent) / f"resync-t{r.get('tick')}"
    log(f'resync: continuing {save.name} (step {r.get("tick")}) in {out}')
    made = (prepare or milestone.prepare)(milestone.ContinueOptions(milestone=save, gate_dll=Path(gate_dll), out=out), log=log)
    return Path(made['overlay']), Path(made['save'])
