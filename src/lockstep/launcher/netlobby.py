"""x4ls lobby with netplay: this PC's X4 opens on the Multiplayer page and the game is hosted or joined there, at the
master server or on the LAN (docs/NETPLAY.md; the requests and the state table are netplay.py's).

Every kit but one with a server (x4ls serve: lobby.lobby_run, as it always was) comes here: a release kit, a playtest
kit, this checkout. The launcher's X4 runs in its lane's view and disposable profile, as x4ls lobby's always did:
- At its start it runs the kit's own session in lobby form (a playtest kit: its overlay installed, the snapshot
  staged), a host session the kit keeps (a release ships some) in lobby form, or the Multiplayer page alone.
- X4 reads md/, aiscripts/ and libraries/ again at every load (reports/INPLACE-STUDY-20261126.txt 2.1); what it fixes
  at its start is the set of enabled extensions with their load order and every patch path it has found missing.
  The -seed: of its command line it reads at every load too, and this launcher tells it another one
  (x4mem.force_seed). So an X4 that waits with one session takes any other of the same release in place
  (LobbyGame.take: every file of the overlay copied in, the previous form's own files out, the seed told, the save
  staged): no restart. Only a patch path it had not got at its start (an AI or library patch, a story's patches of
  other extensions), a story session's load order, a seed it cannot be told (another build) start X4 again.
- Hosting a game the kit has no session for yet: x4ls new-session makes it beside this X4, whose page shows the
  progress (the capture is a second X4 in the capture profile; this X4's instance mutex is free since its start
  menu). Too little memory free for a second X4, or a capture beside that failed: X4 closes while the session is made.
  No X4 yet (x4ls host, the Steam helper's hand-over): the session is made before X4 starts. The session is kept in
  the kit's sessions/ for the next game of that many players.
- Joining: the session's files are downloaded and the overlay built here; X4 takes it (in place, or starting again
  once). Then READY.
- A first request that hosts or joins (the Steam helper's hand-over, x4ls host, x4ls join) starts no X4 before its
  job installs the session: the one start goes straight into the game. Every X4 the player looked at that closes for
  another is a netkit.RESTART_MARK row of the run's launcher.log (netkit.count_restarts).
- The start: this launcher writes the session into the extension's config.lua, the page runs the overlay's files, and
  from here on it is the session x4ls play and x4ls join make (session.monitor_play), with the relay on this PC in
  direct and LAN modes. The state keeps being written for the probe's "Multiplayer session" page.

A pump thread carries the page's requests (rows of the game's log) to the flow and the flow's state to
lobby/state.lua (and to --state-mirror, which the Steam helper answers its pipe with)."""
from dataclasses import dataclass
import filecmp
import dataclasses
import json
import re
import sys
import os
from pathlib import Path
import re
import shutil
import subprocess
import sys
import threading
import time

from . import ownsettings
from . import extension, game, hoststarts, instance, loadview, lobby, netkit, netplay, netprep, priority, profile, progress, rejoin, session, steam, timelines

PUMP_S = 0.2
START_MENU_WAIT_S = 240
LATE_OFFER_WAIT_S = 780   # a drop-in joiner: the files go from the saver's PC to the master first (as lobby.join_running)
# The X4 log rows of the extension's first UI state: the page file ran with the page's config (READY), or with the
# session's (SESSION_FILES: that state has no page). play_session waits for one before it writes the session's config.
PAGE_ROWS = (b'[X4LAN] LOBBY READY', b'[X4LAN] LOBBY SESSION_FILES')
PAGE_WAIT_MARGIN_S = 5    # the page then hears 'session' and runs the session's files before the load second

# The resync / restart IN PLACE (0.26.5.2, 0.26.5.3 and again from 0.26.5.6: on by default; 0.26.5.4 / 0.26.5.5: off).
# A gate DLL plays one session per X4 process, so every session of the release names INPLACE_COPIES byte copies of it
# (native/x4lan_gate_64_<n>.dll, n = 2..INPLACE_COPIES+1, made by this launcher beside the extension's DLL) and the
# kit's three switches (native_gate_again, its evict and release of the first session's players: the 10 Dec in-place
# runs); the same lines on every PC of a game, whether its X4 is kept or new. When a round ends for a resync or a
# restart (rejoin.py), the lobby's X4 is kept: the page's config back, x4lan-menu-now.txt makes the probe leave for X4's
# start menu as Exit to main menu does, the next round takes the continued session in place (LobbyGame.take) and the
# probe there loads the next copy, which loads at the round's own common second (x4lan-arm-again.txt). Anything not
# certain (no copy left, too little free memory, X4 not at its start menu in time, a take refused, any error) falls back
# to the restart of before, said on the player's page and in the launcher's log. X4MP_INPLACE=0: always the restart.
# 0.26.5.3: a kept X4's page requests count from its start menu on (request_start: never the ended game's LEAVE), and a
# kept X4's round whose host or join ends without a start, or brings none in time, falls back too (InPlaceGuard).
INPLACE_SWITCH = 'X4MP_INPLACE'
INPLACE_COPIES = 8            # the probe's native_gate_again allows 1..8
INPLACE_FREE_GIB = 3          # each game kept in an X4 holds about 1.2 GB more (10 Dec: 9.5, 10.9, 12.0 GB)
# The memory safety net (norestart-14): before a round in place, this PC's X4 is restarted for that round instead (the
# restart of before, on this PC only; the others stay kept) when the next load would likely not fit. Measured 12 Dec
# (B1c, rc4, three clients, the gate's MEMORY rows): each in-place load added 1.43..1.61 GB of private bytes per X4
# (11.6 -> 14.8 GB after two loads); the gate's gate.release gives most of its part back from the next kit on, but the
# margin stays the measured growth until a live run shows the new one.
INPLACE_GROWTH_GIB = 1.7      # private bytes one more load in place may add to this X4
INPLACE_COMMIT_SPARE_GIB = 1  # beyond that: the load's own peak (peak_ws runs ~0.35 GB over ws), the rest of the PC
INPLACE_RAM_SHARE = 0.9       # this X4's private bytes after the next load at most this share of the PC's RAM
MEMORY_RESTART_TEXT = 'X4 restarts once on this PC to free memory.'
INPLACE_MENU_WAIT_S = 120     # from the menu word to X4's start menu
INPLACE_ROUND_WAIT_S = 900    # a kept X4's round: its start within this, else the restart of before (InPlaceGuard)
INPLACE_GONE_S = 3            # a kept X4's round without a live host or join job this long: the restart of before
AGAIN_FAR = 4000000000        # the files' second field (gate.arm_early's 'arm second' of these files)
MENU_NOW_FILE, ARM_AGAIN_FILE = 'x4lan-menu-now.txt', 'x4lan-arm-again.txt'
HANDED = [None]               # the LobbyGame kept for the next round (hand_over -> run_rounds)
INPLACE_PAGE_STATE = ("return {phase = 'starting', lines = {'Resync: the continued game loads in this X4: it stays "
                      "open.'}}\n")


def inplace_on(environ=None):
    # On unless X4MP_INPLACE=0. 0.26.5.4 / 0.26.5.5 had it off (a kept joiner's X4 crashed in its first save of the next
    # round: the first session's script groups in X4's process-wide list; the gate detaches them at the take since
    # 0.26.5.5, lockstep_again_values.h). 0.26.5.6 rc2 / rc3 had it off again (after resyncs in place the PCs' X4 numbered
    # build tasks differently: a cancel found its task on one PC only); rc4: on again, the order and account ID maps made
    # the same at every load and CancelConstruction naming its task by place (lockstep_id_maps.h, proven live with a
    # control, 12 Dec). Off: a resync closes this PC's X4 and brings it back; its session's config still names the kit's
    # switches (inplace_lines: the same on every PC of a game, whatever one PC's switch says).
    return str((os.environ if environ is None else environ).get(INPLACE_SWITCH, '1')).strip() != '0'


def inplace_lines(left):
    """The session config's in-place lines: the kit's three switches (every session of the release, the same on every
    PC, X4MP_INPLACE=0 or not: the gate's ID table work at a session's start and stop follows them, so one PC without
    them would play a different session) and the words' count of continued games left in this X4
    (native_gate_inplace_left: words only; 0 while in place is off on this PC: inplace_prepare)."""
    return (f'X4LAN_CONFIG.native_gate_again = {INPLACE_COPIES}\n'
            'X4LAN_CONFIG.native_gate_again_evict = true\n'
            'X4LAN_CONFIG.native_gate_again_release_players = true\n'
            + (f'X4LAN_CONFIG.native_gate_inplace_left = {int(left)}\n' if left > 0 else ''))


def copy_name(n):
    return f'x4lan_gate_64_{n}.dll'


def make_copies(target, log=print):
    """The gate DLL's copies beside it in the extension `target` (the missing ones; one X4 has loaded may not be
    written). True when every copy is there."""
    native = Path(target) / 'native'
    dll = native / 'x4lan_gate_64.dll'
    if not dll.is_file():
        return False
    made = 0
    for n in range(2, INPLACE_COPIES + 2):
        copy = native / copy_name(n)
        if copy.is_file() and copy.stat().st_size == dll.stat().st_size:
            continue
        part = copy.with_name(copy.name + '.part')
        shutil.copyfile(dll, part)
        part.replace(copy)
        made += 1
    if made:
        log(f'lobby: {made} gate DLL copies made for the resyncs in place ({INPLACE_COPIES} in all)')
    return all((native / copy_name(n)).is_file() for n in range(2, INPLACE_COPIES + 2))


def log_size(path):
    try:
        return Path(path).stat().st_size
    except OSError:
        return 0


def log_has(path, text, start=0):
    """True when the log at `path` has `text` after byte `start`."""
    return log_find(path, text, start) is not None


def log_find(path, text, start=0):
    """The byte offset just after the first `text` in the log at `path` after byte `start`, or None."""
    try:
        with open(path, 'rb') as f:
            f.seek(start)
            data = f.read()
    except OSError:
        return None
    at = data.find(text.encode())
    return None if at < 0 else start + at + len(text.encode())


@dataclass(frozen=True)
class Form:
    """What this lane's X4 runs: the Multiplayer page alone (overlay None), or a session's overlay in lobby form with its
    save staged."""
    overlay: Path | None = None
    snapshot: Path | None = None
    clients: int = 0

    def same(self, other):
        if other is None:
            return False
        return (resolved(self.overlay), resolved(self.snapshot)) == (resolved(other.overlay), resolved(other.snapshot))

    def seed(self):
        return session.snapshot_seed(self.snapshot) if self.snapshot else session.SESSION_SEED


def resolved(path):
    return str(Path(path).resolve()).lower() if path else ''


# What an overlay installed in lobby form has that X4 reads when the session starts, not when X4 starts: the page runs
# the overlay's ui files from the extension folder (loadfile), the probe loads the gate DLL (package.loadlib) and the
# staged save (LoadGame save_009), config.lua is written then, and the launcher's own files are not X4's. md/,
# aiscripts/ and libraries/ X4 reads again at every load too (reports/INPLACE-STUDY-20261126.txt 2.1); what it fixes
# at its start is the extension set with its load order and the patch paths it has found missing (LobbyGame.refusal).
RUNTIME_PREFIXES = ('ui/', 'native/')
LAUNCHER_FILES = frozenset(('play-recipe.json', 'session.json', 'player-identity-plan.json', 'ui.xml.files',
                            'x4lane-manifest.json'))
NOT_COPIED = frozenset(('x4lane-manifest.json', 'ui.xml.files', 'ui/config.lua.append'))   # as extension.compose


PLOT_COPY_PREFIX = 'md/x4lan_plot_'   # the per-player copies of stock plots (extension.plot_copies) a form writes
PLACEHOLDER = '<?xml version="1.0" encoding="utf-8"?>\n<diff/>\n'   # a patch that changes nothing
ROOT_TAG = re.compile(rb'<([A-Za-z_][\w.-]*)')


def overlay_install_files(overlay):
    """The overlay's files as compose installs them (relative paths), but the launcher's own and the ui file list."""
    overlay = Path(overlay)
    return {path.relative_to(overlay).as_posix() for path in overlay.rglob('*')
            if path.is_file() and path.relative_to(overlay).as_posix() not in NOT_COPIED}


def root_tag(path):
    """The first element of an XML file (comments and the declaration skipped), or ''."""
    head = Path(path).read_bytes()[:8192]
    head = re.sub(rb'<\?.*?\?>|<!--.*?-->', b'', head, flags=re.S)
    match = ROOT_TAG.search(head)
    return match.group(1).decode('ascii', 'replace') if match else ''


def starts_late_ok(name, path):
    """A file X4 finds when it is put into the extension after X4 started: anything X4 reads only when the session
    starts (ui/, native/, the launcher's files), an MD script or MD patch (md/: listed live, the patch path not cached
    before the first game load), a new AI script (aiscripts/, not a <diff>: listed live). Not: a patch of an AI script, a
    library, or another extension's file (their paths are looked up, and a missing one is remembered)."""
    if name.startswith(RUNTIME_PREFIXES) or name in LAUNCHER_FILES or '/' not in name and not name.endswith('.xml'):
        return True
    parts = name.split('/')
    if parts[0] == 'md' and len(parts) == 2:
        return True
    if parts[0] == 'aiscripts' and len(parts) == 2:
        try:
            return root_tag(path) != 'diff'
        except OSError:
            return False
    return False


LAST_FORM = 'last-played.json'   # in the kit's sessions folder: the game this kit played last (LobbyBackend.note_played)


def story_overlay(overlay):
    """True for a story session's overlay: X4 loads its extension after the DLCs (extension.CONTENT_STORY)."""
    return bool(overlay) and (Path(overlay) / extension.STORY_MD).is_file()


def release_patch_paths():
    """The patch paths of this release's sessions that X4 must find when it starts (starts_late_ok says no): the session
    defaults' patches of stock AI scripts (tools/dev/native_gate_defaults.py MD_PATCHES; its MD patches may come late).
    LobbyGame.launch puts an empty <diff/> at each one the extension lacks before X4 starts, so that an X4 started without
    a session's files (a new install's page) takes any session of the release in place. 9 Dec: a fresh kit's first Host
    and Continue each started X4 again for aiscripts/build.shiptrader.xml."""
    dev = str(session.ROOT / 'tools/dev')
    if dev not in sys.path:
        sys.path.insert(0, dev)
    import native_gate_defaults
    return tuple(sorted(name for name, source in native_gate_defaults.MD_PATCHES.items()
                        if not starts_late_ok(name, Path(dev) / source)))


def add_placeholders(target, names=None):
    """An empty <diff/> (PLACEHOLDER: changes nothing) at every release patch path the extension `target` lacks; the
    names written. X4 then knows the path exists, and a session's patch put there later is read at its load
    (reports/INPLACE-STUDY-20261126.txt 2.1: measured with libraries/wares.xml)."""
    added = []
    for name in release_patch_paths() if names is None else names:
        path = Path(target) / name
        if path.exists():
            continue
        path.parent.mkdir(parents=True, exist_ok=True)
        path.write_text(PLACEHOLDER, encoding='utf-8')
        added.append(name)
    return added


def install_page_only(extensions, show=False, single=False, pipe=None):
    """The extension of an X4 that waits on the Multiplayer page without a session (a release kit): the base files,
    the page and an empty lobby config."""
    target = Path(extensions) / extension.EXTENSION_ID
    if target.exists():
        raise SystemExit(f'{target} already exists')
    shutil.copytree(extension.BASE, target)
    shutil.copyfile(lobby.LOBBY_LUA, target / lobby.LOBBY_UI)
    (target / 'content.xml').write_text(extension.CONTENT)
    (target / 'ui.xml').write_text(extension.ui_xml([*extension.BASE_UI, lobby.LOBBY_UI]))
    (target / 'ui' / 'config.lua').write_text(lobby.lobby_config([], show, netplay=True, single=single, pipe=pipe))
    (target / 'lobby').mkdir()
    return target, []


class LobbyGame:
    """This lane's X4 (see the module text): started in its view and profile, started again with another session."""
    hosted_rows = False   # a release's launcher: its games have the thinner log (session.log_rows_line)

    def __init__(self, o, install, view, lane, run_dir, record, save_record, log):
        self.o = o
        self.install = install
        self.view = view
        self.lane = lane
        self.profile_id = profile.PROFILES[lane - 1]
        self.log_name = f'x4ls-c{lane}.log'
        self.run_dir = run_dir
        self.record = record
        self.save_record = save_record
        self.log = log
        self.lock = threading.RLock()
        self.proc = None
        self.form = None
        self.target = None
        self.files = []
        self.generation = 0
        self.started_at = None     # when the X4 of this generation was started (its log is read from then: lobby.Request)
        self.busy = False      # stopped or starting on purpose: its exit is not the player closing X4
        self.started_once = False
        self.start_files = set()   # the extension's files when X4 started (note_start)
        self.form_files = set()    # the files of the form it runs now (its overlay's, its plot copies)
        self.story = False
        self.seed = session.SESSION_SEED
        self.leave = ()            # the installed DLCs this X4's view leaves out (its form's save was made without them)
        self.played = 0            # the sessions this X4 process played (one gate DLL or copy each)
        self.again = False         # kept from the last round (hand_over): its next session takes the next DLL copy
        self.log_from = None       # (generation, byte offset): this X4's log is read from there (a kept X4)
        self.requests_from = None  # (generation, byte offset): the page's requests count from there (a kept X4: its menu)

    def leave_out(self, form):
        """The installed DLCs X4 leaves out for this form: the ones its save was made without (game.leave_out_for). A save
        that uses a DLC this PC does not run leaves out nothing here: the join's DLC check says that to a joiner."""
        try:
            return game.leave_out_for(form.snapshot, self.install, lambda text: self.log(f'lobby: {text}')) if form.snapshot else ()
        except SystemExit as error:
            self.log(f'lobby: {error}')
            return ()

    @property
    def log_path(self):
        return profile.profile_dir(self.profile_id) / self.log_name

    def runs(self, form):
        with self.lock:
            return self.proc is not None and self.proc.poll() is None and form.same(self.form)

    def exited(self):
        with self.lock:
            return self.proc is not None and self.proc.poll() is not None and not self.busy

    def single(self):
        """Steam's Play started this X4 through X4 Online: its page offers Single-player."""
        return bool(getattr(self.o, 'single_player_mark', None))

    def open(self):
        """True while this lane's X4 runs (the player looks at it)."""
        with self.lock:
            return self.proc is not None and self.proc.poll() is None

    def hold(self):
        """Close X4 for a while (a session is being made); start() brings it back."""
        with self.lock:
            self.busy = True
            self.stop_process('it is held while a session is made')

    def take(self, form):
        """The running X4 takes another session without a restart: every file of its overlay into the installed extension
        (md/, aiscripts/ and libraries/ too: X4 reads them again at every load, reports/INPLACE-STUDY-20261126.txt 2.1),
        the previous form's own files out again, its file list into the lobby config, its seed (force_seed) and its save
        staged. Refused (and X4 starts again) only for what X4 does fix at its start: a patch path it had not got then
        (refusal), the extension's load order (a story session's content.xml), a seed it cannot be told. True when done."""
        with self.lock:
            if self.proc is None or self.proc.poll() is not None or self.target is None or form.overlay is None:
                return False
            overlay = Path(form.overlay)
            why = self.take_refusal(form)
            if why is not None:
                self.log(f'lobby: X4 starts again for the session {overlay.name}: {why}')
                return False
            try:
                files = self.install_in_place(overlay, form.seed())
                lobby.write_atomic(self.target / 'ui' / 'config.lua',
                                   lobby.lobby_config(files, self.o.show, False, netplay=True, single=self.single()))
                if form.snapshot:
                    self.stage(form.snapshot)
            except Exception as error:   # noqa: BLE001 - a file X4 holds open (a loaded DLL), a seed not taken, any other
                self.log(f'lobby: X4 starts again for the session {overlay.name}: {type(error).__name__}: {error}')
                return False
            self.files = files
            self.form = form
            self.log(f'lobby: X4 pid {self.proc.pid} takes the session {overlay.name} in place: no restart')
            return True

    def take_refusal(self, form):
        """Why the running X4 cannot take this form in place (take: X4 then starts again with it), or None. Reads only:
        what the page says before such a restart (restart_why) is what take decides."""
        try:
            why = self.refusal(Path(form.overlay), form.seed())
            if why is None and self.leave_out(form) != self.leave:   # the DLCs X4 runs are fixed at its start
                why = 'the session\'s save was made with other DLCs than this X4 runs'
        except Exception as error:   # noqa: BLE001 - any failure: X4 starts again with the session, said
            why = f'the session could not be read ({type(error).__name__}: {error})'
        return why

    def restart_why(self, form):
        """Why X4 must close and start again for this form, or None (it runs it already, it takes it in place, or no X4
        runs here: then X4 only starts)."""
        with self.lock:
            if self.proc is None or self.proc.poll() is not None or form.overlay is None or form.same(self.form):
                return None
            if self.target is None:
                return 'this X4 cannot take a session in place'
            return self.take_refusal(form)

    def refusal(self, overlay, seed):
        """Why this X4 cannot take the overlay in place, or None. X4 fixes at its start only the set of enabled
        extensions with their load order (content.xml) and the patch paths it found missing (its negative existence
        cache, INPLACE-STUDY 2.1): a file of the overlay this X4 did not have when it started is fine as a new MD script or
        an MD patch (MD is listed live at every load; an MD patch path is not cached by the start menu's game, measured)
        and as a new AI script, not as a patch elsewhere (aiscripts/, libraries/, a story's patches of other
        extensions). The seed is told (force_seed) when it differs."""
        story = (overlay / extension.STORY_MD).is_file()
        if story != self.story:
            return ('a story session needs X4 to load this extension after the DLCs (content.xml, read at its start)'
                    if story else 'this X4 started with a story session\'s load order')
        for name in sorted(overlay_install_files(overlay)):
            if name not in self.start_files and not starts_late_ok(name, overlay / name):
                return f'{name} is a patch path this X4 did not have when it started'
        if int(seed) != self.seed and not self.can_force_seed():
            return 'the session has another seed, and this X4 cannot be told it'
        return None

    def install_in_place(self, overlay, seed):
        """The overlay's files (and its plot copies) into the extension, the previous form's own ones out (a patch path X4
        had at its start becomes a placeholder <diff/>: X4 knows it exists), the seed told. The overlay's ui files."""
        if int(seed) != self.seed:
            self.force_seed(int(seed))
            self.seed = int(seed)
        wanted = overlay_install_files(overlay)
        for name in sorted(wanted):
            source, installed = overlay / name, self.target / name
            if installed.is_file() and filecmp.cmp(source, installed, shallow=False):
                continue
            installed.parent.mkdir(parents=True, exist_ok=True)
            shutil.copyfile(source, installed)
        # The running form's plot copies out before the new ones are written (copies.write never writes over a file): two
        # story sessions one after the other have the same copy names, so without this every take between them (the
        # host's and a joiner's resync in place, a Continue after a story game) was refused and X4 started again (11 Dec,
        # the owner's Continue: 25 s). An MD file is listed live at every load (starts_late_ok).
        for name in sorted(self.form_files):
            if name.startswith(PLOT_COPY_PREFIX) and name not in wanted:
                (self.target / name).unlink(missing_ok=True)
        # extension.plot_copies names its files relative to the extension (copies.write): resolved, they were the
        # launcher's working folder's (a ValueError out of take, hidden until now behind the refusal above)
        generated = {(Path(path).resolve().relative_to(self.target.resolve()) if Path(path).is_absolute() else Path(path)).as_posix()
                     for path in extension.plot_copies(overlay, self.target, self.view) or ()}
        new_form = wanted | generated
        for name in sorted(self.form_files - new_form):
            path = self.target / name
            if not path.is_file():
                continue
            if (extension.BASE / name).is_file():   # the base's own file, which the previous overlay had replaced
                shutil.copyfile(extension.BASE / name, path)
            elif name in self.start_files and not starts_late_ok(name, path):
                path.write_text(PLACEHOLDER, encoding='utf-8')   # X4 knows this path: it stays, and does nothing
            else:
                path.unlink()
        self.form_files = new_form
        return lobby.overlay_files(overlay)

    def can_force_seed(self):
        return sys.platform == 'win32'

    def force_seed(self, seed):
        """This X4 loads the session with this seed, as -seed: gives (x4mem.force_seed: pinned build only)."""
        from . import x4mem
        try:
            x4mem.force_seed(self.proc.pid, self.view / 'X4.exe', seed, log=self.log)
        except x4mem.Refused as error:
            raise SystemExit(f'its seed cannot be told ({error})') from None

    def take_join(self, overlay, slot, port, token, clients, relay_host, seed, window=None):
        """A drop-in join played by this X4 without a restart (session.join_running): the early joiner's overlay (its
        save comes later, staged by hotjoin.EarlyJoin) as take() takes a session, the session's config (slot, relay, no arm
        time). The page runs them when the flow says 'session'. False, with nothing changed, when it cannot."""
        with self.lock:
            if self.proc is None or self.proc.poll() is not None or self.target is None:
                return False
            overlay = Path(overlay)
            try:
                why = self.refusal(overlay, seed)
            except Exception as error:   # noqa: BLE001 - any failure: the hot join's own X4, said
                why = f'the joiner\'s overlay could not be read ({type(error).__name__}: {error})'
            if why is not None:
                self.log(f'lobby: the drop-in join starts X4 again: {why}')
                return False
            try:
                files = self.install_in_place(overlay, seed)
                config = lobby.session_config(overlay, files, slot, port, token, clients, self.profile_id, None, relay_host,
                                              adaptive=False, window=window,   # a drop-in join: protocol 4 (hot join)
                                              chat_name=player_name(self.o, self.profile_id)[0] or None,
                                              timelines=timelines.own_line(self.log), hosted_rows=self.hosted_rows)
                lobby.write_atomic(self.target / 'ui' / 'config.lua', config)
            except Exception as error:   # noqa: BLE001 - any failure: the hot join's own X4, said
                self.log(f'lobby: the drop-in join starts X4 again: {type(error).__name__}: {error}')
                return False
            self.files = files
            self.form = Form(overlay, None, clients)
            self.log(f'lobby: X4 pid {self.proc.pid} plays the drop-in slot {slot} in place: no restart')
            return True

    def start(self, form):
        """X4 with this form: the view made again, the extension installed, the profile wiped and staged."""
        with self.lock:
            self.busy = True
            try:
                what = f'the session {Path(form.overlay).name}' if form.overlay else 'the Multiplayer page'
                self.stop_process(f'it starts again with {what}')
                self.started_at = time.time()
                self.played, self.again, self.log_from = 0, False, None   # a new X4 process: its own DLL first
                self.requests_from = None
                self.proc = self.launch(form)
                self.record['pids'].append(self.proc.pid)
                lobby.stamp_pid(self.record, self.proc.pid)
                self.save_record()
                self.note_start(form)
                self.form = form
                self.generation += 1
                self.started_once = True
                self.log(f'lobby: X4 pid {self.proc.pid}, profile {self.profile_id}, view {self.view}: {what}')
                progress.event('x4_started', pid=self.proc.pid)
            except BaseException:
                self.busy = False
                raise
        self.wait_start_menu()
        progress.event('x4_menu')
        with self.lock:
            self.busy = False

    def note_start(self, form):
        """What X4 found when it started: the extension's files (its patch paths), its load order (a story session's
        content.xml), its seed; and which files are the form's own (taken out again when another form comes)."""
        self.start_files = {path.relative_to(self.target).as_posix() for path in self.target.rglob('*') if path.is_file()}
        self.story = bool(form.overlay) and (Path(form.overlay) / extension.STORY_MD).is_file()
        try:
            self.seed = form.seed()
        except (OSError, ValueError, SystemExit):   # a save without a readable header: unknown, told before a take
            self.seed = None
        own = overlay_install_files(form.overlay) if form.overlay else set()
        plots = {name for name in self.start_files if name.startswith(PLOT_COPY_PREFIX)}
        self.form_files = own | plots

    def launch(self, form):
        """The view made again, the extension installed (self.target, self.files), the profile wiped and staged, X4
        started: its process."""
        if self.view.exists():
            holders = game.view_holders(self.view)
            if holders:   # another session's live game on this lane's view (a hot join of the same PC): never removed
                raise SystemExit(f'{self.view} is in use by a running X4 (pid {", ".join(map(str, holders))}) of another '
                                 'session on this PC: start this lobby on another lane (--lane)')
            game.remove_view(self.view)
        self.leave = self.leave_out(form)
        game.create_view(self.install, self.view, leave_out=self.leave)
        if str(self.view) not in self.record['views']:
            self.record['views'].append(str(self.view))
        extensions = self.view / 'extensions'
        if form.overlay:
            self.target, self.files = lobby.install_lobby(form.overlay, extensions, form.clients, self.profile_id,
                                                          self.o.show, False, netplay=True, single=self.single())
        else:
            self.target, self.files = install_page_only(extensions, self.o.show, single=self.single(),
                                                        pipe=PREVIEW_PIPE if getattr(self.o, 'preview_pipe', False) else None)
        placed = add_placeholders(self.target)   # before X4 starts: any session of the release is then taken in place
        if placed:
            self.log(f'lobby: {len(placed)} empty patch file(s) for the sessions to come: {", ".join(placed)}')
        profile.prepare(self.profile_id, [*game.dlc_ids(self.view), extension.EXTENSION_ID], self.o.width,
                        self.o.height, form.snapshot, own=lobby.own_settings(self.o),
                        game=self.view)   # the player's own settings (ownsettings.py)
        if profile.last_note:
            self.log(f'lobby: {profile.last_note}')
        preview = bool(getattr(self.o, 'page_preview', None))
        # as before a play client's start: another session's launcher client may hold X4's instance mutex (one started
        # a moment ago, or one whose launcher keeps it), and X4 would then say "Game is already running" and quit (3 Dec:
        # a page preview beside other sessions' clients)
        session.release_beside({self.proc.pid} if getattr(self, 'proc', None) is not None else set(), self.log)
        proc = subprocess.Popen(session.client_command(self.view, self.profile_id, self.lane, form.seed()),
                                cwd=self.view, env=steam.client_environment(),
                                startupinfo=session.no_activate_startup() if preview else None)
        session.full_speed(proc)
        if getattr(self.o, 'display', None) or preview:
            place_window(proc, self.o, keep_focus_away=preview)
        return proc

    def wait_start_menu(self):
        session.wait_for_log(self.log_path, 'Entering startmenu', self.proc, getattr(self, 'start_wait', START_MENU_WAIT_S))
        self.log(f'lobby: released {instance.release_instance_mutex(self.proc.pid)} instance mutex handle(s)')

    def stage(self, snapshot):
        profile.stage(self.profile_id, snapshot)

    def stop_process(self, why=''):
        """End X4 (if it runs) and keep its log: a restart wipes the profile. An X4 that still runs is one the player
        looks at: its end is a restart (netkit.RESTART_MARK, counted by netkit.count_restarts)."""
        if self.proc is None:
            return
        if self.proc.poll() is None:
            self.log(f'{netkit.RESTART_MARK}: lobby X4 pid {self.proc.pid} closes: {why or "it starts again"}')
        self.end_process()

    def end_process(self):
        if self.proc.poll() is None:
            session.kill(self.proc.pid)
            try:
                self.proc.wait(30)
            except subprocess.TimeoutExpired:
                pass
        time.sleep(2)
        out = self.run_dir / f'client{self.lane}-start{self.generation}'
        profile.collect(self.profile_id, self.log_name, out)
        profile.unstage(self.profile_id)
        self.proc = None


PLACE_S = 60   # --display: the window is put on its monitor this long after X4 starts (it opens on the primary one)


def place_window(proc, o, keep_focus_away=False):
    """--display: X4's window goes to that monitor once it exists (session.tile, as x4ls play's placer). keep_focus_away
    (--page-preview, a test X4 beside a person at work): the window also gives the keyboard focus back for as long as it
    runs (session.yield_focus), so X4 never takes the cursor."""
    def loop():
        end = time.time() + PLACE_S
        while proc.poll() is None and (keep_focus_away or time.time() < end):
            try:
                if o.display and time.time() < end:
                    session.tile([proc.pid], o.width, o.height, 1, o.display)
                if keep_focus_away:
                    session.yield_focus({proc.pid})
            except Exception:   # noqa: BLE001 - a window that went away between two calls, or no Windows here
                pass
            time.sleep(0.05 if keep_focus_away else 0.2)
    thread = threading.Thread(target=loop, name='lobby-window', daemon=True)
    thread.start()
    return thread


# --page-preview (a test switch): the page alone, the states of a file in turn, a picture of the window per state.
PREVIEW_HOLD_S = 4.0       # a state stays this long before its picture (the page reads the state a few times a second)
PREVIEW_OPEN_S = 8.0       # ... and the first one this much longer: the page opens by itself then (lobby.show)
PREVIEW_START_WAIT_S = 900   # a preview X4 below normal priority beside busy test clients: its start menu may take minutes
BELOW_NORMAL_PRIORITY = 0x4000
PREVIEW_PIPE = 'x4mp-preview'   # --preview-pipe: the page's pipe prefix (not a release's: no real helper answers it)
PREVIEW_KEYS = ('name', 'phase', 'lines', 'hold')


def preview_states(path):
    """--page-preview's file: a JSON list of states, each {name, phase, lines, hold (seconds, optional), ...the state
    table's fields}; as [(name, phase, lines, fields, hold)]. 'session' cannot be shown in the launcher's X4 (the page
    runs the session's config on it), so it is refused here; 'starting' shows only after the page has opened once."""
    try:
        rows = json.loads(Path(path).read_text(encoding='utf-8'))
    except (OSError, ValueError) as error:
        raise SystemExit(f'--page-preview {path}: {error}') from None
    if not isinstance(rows, list) or not rows:
        raise SystemExit(f'--page-preview {path}: a JSON list of states is needed')
    states = []
    for index, row in enumerate(rows, 1):
        phase = row.get('phase') if isinstance(row, dict) else None
        if not isinstance(phase, str) or not phase:
            raise SystemExit(f'--page-preview {path}: state {index} has no phase')
        if phase == 'session':
            raise SystemExit(f'--page-preview {path}: state {index}: the page runs the session on phase session')
        lines = row.get('lines') or []
        if not isinstance(lines, list):
            raise SystemExit(f'--page-preview {path}: state {index}: lines must be a list')
        name = re.sub(r'[^A-Za-z0-9_-]+', '-', str(row.get('name') or phase)).strip('-') or f'state{index}'
        fields = {key: value for key, value in row.items() if key not in PREVIEW_KEYS}
        states.append((name, phase, [str(line) for line in lines], fields, float(row.get('hold') or PREVIEW_HOLD_S)))
    if states[0][1] == 'starting':
        raise SystemExit(f'--page-preview {path}: the first state opens the page, which waits while it is starting')
    return states


def window_shot():
    """A picture of a process's window (PrintWindow; tools/dev/station_walk_test.window_shot)."""
    sys.path.insert(0, str(session.ROOT / 'tools/dev'))
    from station_walk_test import window_shot as shot
    return shot


class PreviewPipes:
    """--preview-pipe: the preview's states through named pipes, as the Steam helper answers a Steam-started page
    (steamplay.TextPipes, the same names), and the page's requests (spelled, or by their old pipe names) logged."""

    def __init__(self, log, pipes=None):
        from . import steamplay
        self.log = log
        self.text = lobby.state_text(0, 'starting', [])
        self.requests = []
        self.spelled = steamplay.TextRequests(log)
        self.text_names = steamplay.TEXT_NAMES
        names = tuple(dict.fromkeys(('state', *steamplay.TEXT_NAMES, *steamplay.LEGACY_NAMES)))
        self.pipes = pipes(self.answer, names) if pipes else steamplay.TextPipes(PREVIEW_PIPE, self.answer, names)

    def answer(self, name):
        if name in self.text_names:
            text = self.spelled.open(name)
            if text is not None:
                self.requests.append(text)
                self.log(f'lobby: preview request {text[:80]}')
        elif name != 'state':
            self.requests.append(name.upper())
            self.log(f'lobby: preview request {name.upper()} (its own pipe)')
        return self.text

    def close(self):
        close = getattr(self.pipes, 'close', None)
        if callable(close):
            close()


def run_preview(o, lobby_game, log, shoot=None, wait=time.sleep, pipes=None):
    """--page-preview: X4 with the page alone, opened by itself, below normal priority; every state of the file written
    to lobby/state.lua in turn (stamps 1, 2, ...), or with --preview-pipe answered through named pipes, held, and with
    --shots pictured (NN-name.png). No flow, no network, no request is answered (a pipe preview logs them)."""
    states = preview_states(o.page_preview)
    served = PreviewPipes(log, pipes) if getattr(o, 'preview_pipe', False) else None
    try:
        return preview_loop(o, lobby_game, log, states, served, shoot, wait)
    finally:
        if served is not None:
            served.close()


def preview_loop(o, lobby_game, log, states, served, shoot, wait):
    shots = Path(o.shots) if o.shots else None
    if shots is not None:
        shots.mkdir(parents=True, exist_ok=True)
        shoot = shoot or window_shot()
    o.show = True
    lobby_game.start_wait = PREVIEW_START_WAIT_S
    lobby_game.start(Form())
    pid = lobby_game.proc.pid
    from . import hotjoin
    log(f'lobby: preview X4 pid {pid}, below normal: {hotjoin.set_priority(pid, BELOW_NORMAL_PRIORITY)}')
    taken = []
    for index, (name, phase, lines, fields, hold) in enumerate(states, 1):
        if lobby_game.exited():
            return {'outcome': 'closed', 'ended': 'X4 was closed during the preview', 'shots': taken}
        text = lobby.state_text(index, phase, lines, **fields)
        lobby.write_atomic(lobby_game.target / 'lobby' / 'state.lua', text)
        if served is not None:
            served.text = text
        wait(hold + (PREVIEW_OPEN_S if index == 1 else 0))
        if shots is None:
            log(f'lobby: preview {index}/{len(states)} {name} ({phase})')
            continue
        path = shots / f'{index:02d}-{name}.png'
        shot = shoot(pid, path)
        log(f'lobby: preview {index}/{len(states)} {name} ({phase}): ' + (str(path) if shot else 'no picture'))
        if shot:
            taken.append(str(path))
    result = {'outcome': 'preview', 'states': len(states), 'shots': taken}
    if served is not None:
        result['requests'] = list(served.requests)
    return result


def start_machine_facts(local, kit, install, log):
    """The PC's facts for problem reports (machine.json), collected now in the background at the lowest priority
    when the cache in .local is a day old or made for another X4 or release (machine.refresh_soon)."""
    from . import machine
    try:
        machine.refresh_soon(Path(local), install, kit.release, kit.gate_dll, log)
    except (Exception, SystemExit) as error:   # noqa: BLE001 - reports go out without the PC's facts
        log(f'report: the PC facts for reports not started ({type(error).__name__})')


def player_name(o, profile_id):
    """(name, source) of this lobby's player (playername.resolve): the Steam name only in the player's own lobby, not on
    a test lane (--lane K), so that the lanes of one PC keep their own names."""
    from . import playername, savedgames
    try:
        kept = savedgames.profile_chat_name(profile.profile_dir(profile_id))
    except (OSError, ValueError, SystemExit):
        kept = ''
    return playername.resolve(getattr(o, 'chat_name', None) or '', kept, own_lobby=getattr(o, 'own_lobby', not getattr(o, 'lane', 0)))


class LobbyBackend(netplay.Backend):
    """netplay's backend in x4ls lobby: sessions are made and installed here, in this lane's X4."""

    def __init__(self, o, kit, lobby_game, run_dir, log):
        self.o = o
        self.kit = kit
        self.game = lobby_game
        self.run_dir = run_dir
        self.log = log
        self.own = None
        self.flow = None              # the flow this backend serves (run_once): the page's lines for a session made alone
        self.notice = None            # a test's stand-in for steamplay.Notice
        self.close_notice_s = None    # how long the page says why X4 closes (steamplay.CLOSE_NOTICE_S)
        self.started_at = time.time()   # census records older than this lobby belong to an earlier game (report_sources)

    def kit_session(self):
        if self.own is None:
            self.own = self.kit.own_session()
        return self.own

    # saved games (savedgames.py): the page's "Continue a game"
    def saved_games_folder(self):
        return Path(self.o.runs)

    def chat_name(self):
        """This player's name (playername.resolve): --chat-name, the page's, a /name of its profile, its Steam name."""
        return self.player_name()[0]

    def player_name(self):
        return player_name(self.o, self.game.profile_id)

    def continue_session(self, saved, progress, cancelled, players=None, new_start=None, open_slots=()):
        """The session of a game continued from a save of this PC (netkit.milestone_session: x4ls continue, kept in the
        kit's sessions folder; no X4 runs for it). players: more than the save has (new players, who start with
        new_start, one start or {slot: start}; default the game's own start); open_slots: the new players who join while
        the game runs."""
        self.log(f"lobby: the game continues from {saved['save']}" + (f' with {players} players' if players else '')
                 + (f" (slot(s) {', '.join(map(str, open_slots))} join while it runs)" if open_slots else ''))
        return netkit.milestone_session(self.kit, saved['save'], players or saved['players'], tuple(open_slots), progress,
                                        self.log, new_start=new_start, game=getattr(self.game, 'install', None))

    def installed_dlcs(self):
        return game.installed_dlcs(self.game.install)

    def default_form(self):
        """What this X4 starts with before a game is chosen: the kit's own session (a playtest kit), else a host session
        the kit keeps (a release ships them; netkit.host_sessions) in lobby form, so that a game hosted or joined later
        is taken in place (LobbyGame.take: the same start-time files), else the Multiplayer page alone."""
        own = self.kit_session()
        if own is not None:
            return Form(own.overlay, own.snapshot, own.players)
        kept = self.kept_session()
        if kept is not None:
            return Form(kept.overlay, kept.snapshot, kept.players)
        return Form()

    def kept_session(self):
        """The kit's kept session this X4 waits with, so that a game hosted or joined later is taken in place.
        The game this kit played last (LAST_FORM, written by install_session) when it is still kept, else one of its kind
        (a story session or not: X4 fixes the extension's load order at its start, LobbyGame.refusal); without a record,
        a host session (the default start's and mode's first, the fewest players, no drop-in slots first), else a game this
        kit joined or continued before (any session of the release has the same start-time files); None without one.
        9 Dec: a player of a story start waited with the default start's session, and every story game started X4 again."""
        try:
            found = list(netkit.host_sessions(self.kit).values())
            joined = list(netkit.joined_sessions(self.kit).values())
            continued = list(netkit.continued_sessions(self.kit).values())
        except (OSError, SystemExit, ValueError) as error:
            self.log(f'lobby: the kept sessions could not be read: {error}')
            return None
        start = self.o.base_start or netkit.HOST_SESSION_START
        mode = self.o.mode or netkit.HOST_SESSION_MODE
        found.sort(key=lambda files: ((files.recipe.get('session') or {}).get('base_start') != start,
                                      files.recipe.get('mode') != mode, bool(files.recipe.get('open')), files.players))
        usable = found + joined + continued
        last = self.last_form()
        if last is not None:
            same = [files for files in usable if Path(files.overlay).parent.name == last.get('folder')]
            if same:
                return same[0]
            usable.sort(key=lambda files: story_overlay(files.overlay) != bool(last.get('story')))   # stable: the order above
        return usable[0] if usable else None

    def last_form(self):
        """{'folder': the kept session's folder name, 'story': bool} of the game this kit played last, or None."""
        try:
            data = json.loads((self.kit.sessions / LAST_FORM).read_text(encoding='utf-8'))
        except (OSError, ValueError):
            return None
        return data if isinstance(data, dict) and isinstance(data.get('story'), bool) else None

    def note_played(self, files):
        """Remember the session X4 runs now (LAST_FORM): the next X4 of this kit waits with it or one of its kind."""
        folder = Path(files.overlay).parent
        record = {'folder': folder.name if folder.parent.resolve() == self.kit.sessions.resolve() else '',
                  'story': story_overlay(files.overlay)}
        try:
            self.kit.sessions.mkdir(parents=True, exist_ok=True)
            lobby.write_atomic(self.kit.sessions / LAST_FORM, json.dumps(record, sort_keys=True) + '\n')
        except OSError as error:
            self.log(f'lobby: the game played last could not be noted: {error}')

    def work_folder(self):
        folder = self.run_dir / 'netplay'
        folder.mkdir(parents=True, exist_ok=True)
        return folder

    def report_sources(self):
        """Send report: the checkout's .local (the helper's logs), the runs, this lobby's game folder first, and while
        X4 runs its log, its crash note and its census records as they are now (profile.collect copies them only at the
        end): a report sent during the game names the objects of a split (census_record_diff.py) only with both players'
        records of the captures around it (3 Dec, R-MKM7/R-XDV7 had none). report.collect picks them by step
        (Sources.census: around the desync step when there is one, else the newest)."""
        from . import report
        live, census, live_from = [], [], ()
        game_ = self.game
        try:   # machine.json's settings: this lane's disposable profile (its config.xml)
            machine = {'profile': profile.profile_dir(game_.profile_id)}
        except (SystemExit, OSError):
            machine = {}
        if game_.proc is not None and game_.proc.poll() is None:
            folder = profile.profile_dir(game_.profile_id)
            live = [(f'client{game_.lane}/engine-output.log', game_.log_path),
                    (f'client{game_.lane}/x4lan-crash.txt', folder / 'x4lan-crash.txt')]
            live += [(f'client{game_.lane}/{name}', folder / name) for name in report.RING_FILES]   # the desync rings
            census = [(f'client{game_.lane}', folder, self.started_at)]
            machine['log'] = game_.log_path
            if log_start(game_):   # an X4 kept from the last round: this round's rows start there (the desync window)
                live_from = ((f'client{game_.lane}/engine-output.log', log_start(game_)),)
        # .local is the runs folder's parent (repo/.local/runs in a release, where helper.log is; a test's own folder)
        runs = Path(self.o.runs)
        return report.Sources(local=runs.parent, runs=runs, current=self.run_dir, live=tuple(live), census=tuple(census),
                              machine=machine, live_from=live_from)

    def idle_lines(self):
        own = self.kit_session()
        lines = []
        if own is not None:
            recipe = own.recipe
            lines.append(f'{own.players} players, {recipe.get("mode", "coop")}{session.length_text(recipe)}.')
        lines.append(netplay.IDLE_LINES[0])
        held = ownsettings.held_notice()
        if held:
            lines.append(held)
        if not self.o.master_url:
            lines.append('No master server for this kit: games on the LAN, by invite code or by address.')
        return lines

    def host_starts(self, mode):
        """The starts a game hosted here may have, from this PC's game data (the X4 this lobby runs)."""
        return hoststarts.load(self.game.install, mode=mode, log=self.log)

    def host_session(self, players, progress, cancelled, open_slots=(), base_start='', story=None, mode=''):
        if getattr(self.o, 'milestone', None):   # x4ls host --milestone: the game goes on from that save (no X4 needed for it)
            self.log(f'lobby: the game continues from {self.o.milestone}')
            return netkit.milestone_session(self.kit, self.o.milestone, players, open_slots, progress, self.log,
                                            session=getattr(self.o, 'milestone_session', None),
                                            overlay=getattr(self.o, 'milestone_overlay', None),
                                            keep_flight=bool(getattr(self.o, 'milestone_keep_flight', False)),
                                            game=getattr(self.game, 'install', None))
        mode = mode or self.o.mode or netkit.HOST_SESSION_MODE
        base_start = base_start or self.o.base_start or netkit.HOST_SESSION_START
        cached = netkit.cached_session(self.kit, players, mode, base_start, open_slots, story)
        if cached is not None:
            return netkit.current_session(self.kit, cached, self.log)   # an older release's: built by this one
        opened = f' (drop-in slots {", ".join(map(str, open_slots))})' if open_slots else ''
        if base_start != netkit.HOST_SESSION_START:
            opened += f' at the start {base_start}'

        def make(beside):
            return netkit.make_session(self.kit, players, mode, base_start, progress, self.log, cancelled,
                                       steam_fix=self.o.steam_fix, open_slots=open_slots,
                                       game=self.o.game or getattr(self.game, 'install', None),   # the X4 this lobby found
                                       lanes=self.o.lanes, beside=beside, story=story)
        notice = None
        if self.game.open():
            if netkit.beside_fits():   # the page stays and shows the progress; the capture is a second X4 beside it
                self.log(f'lobby: no session for {players} players{opened} yet: x4ls new-session makes one beside this X4')
                job = self.flow.job if self.flow is not None else None
                if job is not None:   # said before the second X4 starts (docs/NETPLAY.md "Second X4 and restart notices")
                    from . import nethost
                    what = nethost.counts_text(players, tuple(sorted(open_slots)))
                    job.show('preparing', netkit.second_x4_text(f'a new game for {what}'),
                             'It closes itself when the game is saved; this X4 stays here and hosts it then.',
                             'Cancel stops it.', progress={'what': 'session', 'done': 0.0})
                try:
                    return make(beside=True)
                except netkit.KitError as error:
                    if cancelled is not None and cancelled.is_set():
                        raise
                    self.log(f'lobby: the session could not be made beside this X4 ({error}): once more with X4 closed')
                    why = 'preparing it beside X4 did not work'
            else:
                self.log(f'lobby: less than {netkit.BESIDE_FREE_GIB} GB of memory free for a second X4')
                why = f'this PC has less than {netkit.BESIDE_FREE_GIB} GB of memory free for a second X4'
            self.log(f'lobby: no session for {players} players{opened} yet: X4 closes while x4ls new-session makes one')
            notice = self.say_alone(players, open_slots, why, cancelled)
            self.game.hold()
        else:   # no X4 runs yet (x4ls host, or the Steam helper's hand-over when it could not make the session)
            self.log(f'lobby: no session for {players} players{opened} yet: x4ls new-session makes one before X4 starts')
        try:
            return make(beside=False)
        except BaseException:
            self.game.start(self.default_form())   # back to the page, which says why
            raise
        finally:
            if notice is not None:
                notice.close()

    def say_alone(self, players, open_slots, why, cancelled=None):
        """Before X4 closes for a session made without it (too little memory for a second X4): the page says why, how
        long, and that X4 comes back by itself (steamplay.CLOSE_NOTICE_S), then a small window of Windows' own stands in
        while no X4 is open (steamplay.Notice). Returns the notice (closed by the caller)."""
        from . import nethost, steamplay
        what = nethost.counts_text(players, tuple(sorted(open_slots)))
        job = self.flow.job if self.flow is not None else None
        if job is not None:
            job.show('preparing', f'X4 will restart into the multiplayer profile to host a new game for {what}.',
                     *steamplay.alone_lines(what, why), progress={'what': 'session', 'done': 0.0})
            wait = steamplay.CLOSE_NOTICE_S if self.close_notice_s is None else self.close_notice_s
            if cancelled is not None and cancelled.wait(wait):
                raise netkit.KitError('cancelled')
        if progress.showing():   # the launcher's own progress window says it, with the steps (progress.py)
            return None
        notice = (self.notice or steamplay.Notice)(steamplay.RELEASE.title, steamplay.alone_notice_text(what))
        notice.show()
        return notice

    def save_folder(self):
        return profile.profile_dir(self.game.profile_id) / 'save'

    # how this PC's Steam starts X4 (steamlib.SteamSetup: the helper writes Steam's files once Steam is closed)
    def steam_setup(self):
        from . import steamlib
        return steamlib.SteamSetup(self.kit.root, log=self.log) if self.kit.root else None

    def steam_view(self):
        setup = self.steam_setup()
        return setup.view() if setup is not None and setup.installed() else None

    def steam_play(self, on):
        setup = self.steam_setup()
        if setup is None or not setup.installed():
            return 'Only an installed X4 Online changes how Steam starts X4.'
        setup.want_play(on)
        return ('It takes effect once Steam is closed (the helper writes it then; Steam keeps that setting while it '
                'runs).')

    def single_player(self):
        """Single-player: this lobby ends, and helper.pyw --steam-play starts X4 with Steam's own command line."""
        mark = getattr(self.o, 'single_player_mark', None)
        if not mark:
            return 'Single-player is for an X4 that Steam\'s Play started: start X4 from Steam for that.'
        Path(mark).write_text('single-player\n', encoding='utf-8')
        self.single = True
        return 'X4 starts again in your own profile, for single-player.'

    def restart_why(self, files):
        """Why X4 closes and starts again for this session (install_session), or None: the page says it first."""
        return self.game.restart_why(Form(files.overlay, files.snapshot, files.players))

    def runs_story(self):
        return bool(self.game.open() and self.game.story)

    def install_session(self, files, progress, check=None):
        """X4 runs this session: it does already, it takes it in place (LobbyGame.take: no restart), or it starts with
        it (the first start of this lobby, or a restart when the start-time files or the seed differ). check: the job's
        (netplay.Job.wanted), called right before X4 takes the session and again right before a restart: a cancelled
        job never closes, restarts or changes X4 (lobbyfix-1, 11 Dec: a Continue cancelled at once closed X4 30 s
        later, for its story overlay)."""
        form = Form(files.overlay, files.snapshot, files.players)
        if self.game.runs(form):
            self.note_played(files)
            return
        extension.verify_overlay(files.overlay)
        progress(0.1)
        if check is not None:
            check()
        if not self.game.take(form):
            if check is not None:
                check()
            self.game.start(form)
        self.note_played(files)
        progress(1.0)

    def page_up(self, wait_s, check=None):
        """This lane's X4 built its first UI state with the page (PAGE_ROWS' READY row in its log), waiting at most
        wait_s: what a player's ready says from 9 Dec on (netplay.LOAD_LEAD_S)."""
        return page_up(self.game, wait_s, self.log, check)


class Pump:
    """The page and the flow, every 0.2 s: requests from the game's log to the flow, the state to lobby/state.lua."""

    def __init__(self, lobby_game, flow, mirror, log, kit=None):
        self.game = lobby_game
        self.flow = flow
        self.mirror = Path(mirror) if mirror else None
        self.log = log
        # a release kit's launcher: its phase is marked for the background preparation (netprep: never while a game is
        # hosted, joined or played), and the idle page shows that preparation while it runs
        self.kit = kit if kit is not None and kit.kind == 'release' else None
        self.busy = netprep.BusyMark(self.kit) if self.kit is not None else None
        self.stopped = threading.Event()
        self.left = False   # the page asked LEAVE or CANCEL in this round (wait_for_start: no in-place fallback then)
        self.thread = threading.Thread(target=self.run, name='netplay-pump', daemon=True)

    def start(self):
        self.thread.start()
        return self

    def stop(self):
        self.stopped.set()
        self.thread.join(5)
        if self.busy is not None:
            self.busy.clear()

    def background(self):
        """The busy mark of this launcher's phase, and the background preparation's lines on the idle page."""
        if self.busy is None:
            return
        try:
            self.busy.update(self.flow.state.phase)
            self.flow.background(*netprep.page_view(self.kit))
        except Exception as error:   # noqa: BLE001 - the page goes on without them
            self.log(f'lobby: background preparation view: {type(error).__name__}: {error}')

    def run(self):
        reader = None
        generation = None
        written = None
        observed = None
        rounds = 0
        while not self.stopped.wait(PUMP_S):
            rounds += 1
            if rounds % 5 == 1:   # once a second
                self.background()
            target = self.game.target
            # The log of an X4 this launcher started (generation 1 on), from that start on. Not before: the target is
            # set inside launch(), before the profile is wiped and X4 starts, and the log there then is another X4's
            # (29 Nov, #112: its LEAVE made a joiner leave the new game). lobby.Request also skips a log whose first
            # line names an earlier X4 start.
            if self.game.generation != generation and target is not None and self.game.generation > 0:
                generation = self.game.generation
                reader = lobby.Request(self.game.log_path, started_after=getattr(self.game, 'started_at', None))
                kept = request_start(self.game)
                if kept is not None:   # an X4 kept from the last round: its earlier requests are done
                    reader.offset, reader.checked = kept, True
                written = None
            text = reader.poll() if reader is not None else None
            if text:
                if text.split('|', 1)[0].strip().upper() in ('LEAVE', 'CANCEL'):
                    self.left = True   # the player's own leave: a kept X4's round that ends so is not a stuck one
                self.log(f'lobby: the page asks {text[:80]}')
                progress.request(text)
                self.flow.request(text)
            stamp, phase, lines, fields = self.flow.state.view()
            if stamp != observed:   # the progress window follows the page's phases (progress.py)
                observed = stamp
                progress.phase(phase, lines, fields)
            if stamp != written and target is not None:
                written = stamp
                self.write(target / 'lobby' / 'state.lua', self.flow.state.text())

    def write(self, path, text):
        for destination in (path, self.mirror):
            if destination is None:
                continue
            try:
                lobby.write_atomic(destination, text)
            except OSError:   # the view is being made again (a restart): the next stamp writes it
                pass


def auto_request(auto):
    """--auto (an older test switch) as a request: host, join (the clipboard), or an invite code."""
    if not auto:
        return ''
    if auto == 'host':
        return 'HOST'
    if auto == 'join':
        return 'JOIN'
    return 'JOINCODE|' + auto


def master_url(o, kit):
    """--master, else the kit's (masterclient.master_url: X4MP_MASTER, else master.json beside the kit); None with
    --no-master or without package 2's client."""
    if o.no_master:
        return None
    if o.master:
        return o.master
    module = netplay.Network().get('masterclient')
    finder = getattr(module, 'master_url', None) if module else None
    if not callable(finder):
        return None
    return finder(kit.root)


def run(o, log=print):
    """x4ls lobby for every kit without a server: see the module text. With --player-closes, a session whose player
    chose Back to the Multiplayer page on its ended page (the result's to_page) starts X4 again on the page: a new
    lobby run without the first request (an X4 that ran a session holds its gate DLL, so a new game needs a new X4).
    A session that ended for the restart after a desync (rejoin.py; the result's rejoin) goes on in a new round by itself:
    the host continues the desync save, every other PC joins it again. The progress window (progress.py) follows every
    round; an unfinished wait it shows ends with why when the run ends."""
    result = None
    try:
        return run_rounds(o, log)
    except BaseException as error:   # the window says it (progress.Feed.end: a failure with the reason)
        result = {'ended': str(error) or type(error).__name__, 'error': not isinstance(error, KeyboardInterrupt)}
        raise
    finally:
        feed = progress.FEED
        if feed is not None:
            progress.end(result if result is not None else getattr(feed, 'last_result', None))


def run_rounds(o, log=print):
    kept = None
    try:
        while True:
            result = run_once(o, log) if kept is None else run_once(o, log, kept=kept)
            kept, HANDED[0] = HANDED[0], None   # this round's X4, kept open for the next round (hand_over)
            o = next_round_options(o, result, log)
            if o is None:
                return result
    finally:
        if kept is not None and kept.proc is not None and kept.proc.poll() is None:   # no round took it: closed
            log(f'{netkit.RESTART_MARK}: lobby X4 pid {kept.proc.pid} kept for a next round that did not come: closed')
            session.kill(kept.proc.pid)


def next_round_options(o, result, log=print):
    """The options of the next lobby round (the restart after a desync, Back to the Multiplayer page), or None: the run
    is over."""
    if progress.FEED is not None:
        progress.FEED.last_result = result
    again = rejoin.next_round(result, result.get('rejoin_info') if isinstance(result, dict) else None)
    if again:
        rejoin.ROUNDS[0] += 1
        info = dict(result['rejoin_info'])
        host = result['rejoin'].get('role') == 'host'
        log(f"lobby: the restart after a desync ({'host' if host else 'joiner'}): a new round with {again[:60]}")
        progress.event('round', host=host)
        for name in ('X4LS_TEST_DESYNC', 'X4LS_TEST_SCRIPT'):   # a test's forced desync and script: the first session only
            if os.environ.get(name) and not os.environ.get('X4LS_TEST_DESYNC_KEEP'):
                os.environ.pop(name)
                log(f'lobby: {name} applies to the first session only (X4LS_TEST_DESYNC_KEEP=1 keeps it)')
        return dataclasses.replace(o, request=again, auto='', page_first=False, restarted='',
                                   rejoin=info, auto_start=True if host else getattr(o, 'auto_start', False),
                                   start_after=rejoin.START_AFTER_S if host else getattr(o, 'start_after', 0),
                                   load_wait=min(int(getattr(o, 'load_wait', 30) or 30), rejoin.LOAD_WAIT_S))
    if not (getattr(o, 'player_closes', False) and isinstance(result, dict) and result.get('to_page')):
        return None
    log('lobby: back to the Multiplayer page: X4 starts again on the page')
    progress.begin('page')   # no X4 window until it is back on the page: the window says so
    return dataclasses.replace(o, request='', auto='', page_first=False, restarted='')


def run_once(o, log=print, kept=None):
    """One lobby: the page, a game, its session (run's loop starts the next one). kept: the last round's X4, open at its
    start menu for this round (hand_over: the resync in place)."""
    if getattr(o, 'shots', None) and not getattr(o, 'page_preview', None):
        raise SystemExit('--shots needs --page-preview')
    if getattr(o, 'preview_pipe', False) and not getattr(o, 'page_preview', None):
        raise SystemExit('--preview-pipe needs --page-preview')
    if getattr(o, 'page_preview', None):
        preview_states(o.page_preview)   # a bad file stops here, before X4 starts
    kit = netkit.Kit(o.kit or netkit.kit_root_of_checkout(), overlay=o.overlay, snapshot=o.snapshot)
    own = kit.own_session()
    if own is not None:
        extension.verify_overlay(own.overlay)
    if not 0 <= o.lane <= len(profile.PROFILES):
        raise SystemExit(f'--lane must be 1..{len(profile.PROFILES)} (0: the first free one)')
    ok, message = steam.status()
    if not ok and not o.steam_fix:
        raise SystemExit(message)
    install = Path(o.game) if o.game else game.find_install()
    game.verify_exe(install)
    lanes = Path(o.lanes) if o.lanes else Path(os.path.splitdrive(str(install))[0] + '\\x4ls-lanes')
    if not hasattr(o, 'own_lobby'):
        o.own_lobby = not o.lane   # the player's own lobby (no --lane): it takes the Steam name (player_name)
    if kept is not None:   # this lane's own X4, kept open by the last round (its record names it)
        pass
    elif not o.lane:
        o.lane = lobby.free_lane(o.state, lanes, log)
    elif lobby.lane_in_use(o.state, o.lane, log):
        raise SystemExit(f'lane {o.lane} is in use: its X4 window is still open')
    o.master_url = master_url(o, kit)
    run_dir = o.runs / (time.strftime('%Y%m%d-%H%M%S') + f'-lobby{o.lane}')
    run_dir.mkdir(parents=True)
    log = run_log(run_dir, log)
    o.state.mkdir(parents=True, exist_ok=True)
    if not getattr(o, 'page_preview', None):   # the launcher's progress window (progress.py), one feed for every round
        progress.feed_for(o.state / f'progress-{o.lane}.json', log=log, lane=o.lane, log_path=run_dir / 'launcher.log')
        log = progress.logger(log)
        # the X4 Online icon's wait (its first stage began it at the click) goes on here: X4's profile, X4, its menu
        progress.go_on(o.request or auto_request(o.auto))
    state_file = o.state / f'lobby-{o.lane}.json'
    record = lobby.launcher_record(run_dir)   # the pid with its stamp: a reused pid is not this launcher (12 Dec)

    def save_record():
        state_file.write_text(json.dumps(record, indent=2) + '\n')
    if kept is not None:
        lobby_game = kept
        lobby_game.o, lobby_game.run_dir, lobby_game.record, lobby_game.save_record, lobby_game.log = (
            o, run_dir, record, save_record, log)
        record['views'].append(str(lobby_game.view))
        record['pids'].append(lobby_game.proc.pid)
        lobby.stamp_pid(record, lobby_game.proc.pid)
        log(f'resync in place: this round plays in X4 pid {lobby_game.proc.pid} (kept open, session '
            f'{lobby_game.played + 1} of this X4)')
    else:
        lobby_game = LobbyGame(o, install, lanes / f'c{o.lane}', o.lane, run_dir, record, save_record, log)
    save_record()
    if getattr(o, 'page_preview', None):
        result = {'outcome': 'failed'}
        if o.steam_fix:
            steam.fix(o.state / 'steam-fix.json')
        try:
            result = run_preview(o, lobby_game, log)
        finally:
            finish(o, lobby_game, run_dir, state_file, result, log)
        return result
    lobby_game.hosted_rows = kit.kind == 'release'
    if kit.kind == 'release':   # an upgrade's installer set the sessions of the release before aside (host-*.kept)
        netkit.restore_kept_sessions(kit, log)
    backend = LobbyBackend(o, kit, lobby_game, run_dir, log)
    start_machine_facts(Path(o.runs).parent, kit, install, log)
    config = netplay.FlowConfig(kit=kit, release=kit.release, master_url=o.master_url, port=o.port, advertise=o.bind,
                                load_wait=o.load_wait, mode=o.mode or netkit.HOST_SESSION_MODE,
                                base_start=o.base_start or netkit.HOST_SESSION_START,
                                auto_start=bool(getattr(o, 'auto', '') or getattr(o, 'auto_start', False)),
                                start_after=int(getattr(o, 'start_after', 0) or 0), rejoin=getattr(o, 'rejoin', None),
                                lane=int(getattr(o, 'lane', 0) or 0),
                                relay_only=bool(getattr(o, 'relay_only', False)),
                                dropin_direct=bool(getattr(o, 'dropin_direct', False)))
    flow = netplay.Flow(config, backend, log=log)
    backend.flow = flow
    restarted = str(getattr(o, 'restarted', '') or '').strip()
    if restarted:   # the Steam helper started this X4 for a game: its page says so in every phase
        flow.state.stick(restarted=f'Restarted into the multiplayer profile for {restarted}'[:netplay.LINE_MAX_CHARS])
    log(f'lobby: kit {kit.kind} {kit.root or session.ROOT}, release {kit.release}, master '
        f'{"none (LAN only)" if not o.master_url else "configured"}')
    pump = Pump(lobby_game, flow, o.state_mirror, log, kit=kit)
    relay = None
    relay_log = None
    result = {'outcome': 'failed'}
    start = None
    if o.steam_fix:
        steam.fix(o.state / 'steam-fix.json')
    try:
        pump.start()
        result, start = wait_for_start(o, flow, lobby_game, backend, log, pump=pump)
        if start is not None and start.late:
            result = late_join(o, flow, lobby_game, start, log)
        elif start is not None:
            relay, relay_log = start_relay(o, start, run_dir, record, save_record, log)
            result = play_session(o, flow, lobby_game, start, relay, run_dir, log)
    finally:
        flow.end_session(result)
        pump.stop()
        if relay is not None and relay.poll() is None:
            session.kill(relay.pid)
        if relay_log is not None:
            relay_log.close()
        handed = start is not None and not start.late and hand_over(o, flow, lobby_game, result, log)
        finish(o, lobby_game, run_dir, state_file, result, log, keep=handed)
        if start is not None:   # a game was played: its automatic report (sent once nobody plays; report.py)
            flow.game_over(result, run_dir)
    return result


def run_log(run_dir, printer):
    """The launcher's own lines are part of the run folder."""
    def log(text):
        printer(text)
        try:
            with (run_dir / 'launcher.log').open('a', encoding='utf-8') as out:
                out.write(f'{time.strftime("%H:%M:%S")} {text}\n')
        except OSError:
            pass
    return log


def wait_for_start(o, flow, lobby_game, backend, log, pump=None):
    """The menu: X4 started (unless the first request hosts: its job starts X4 with the session), the requests, until
    a session starts or X4 is closed. (result, SessionStart or None). A round in an X4 kept from the last one (resync in
    place) whose host or join ends without a start, or brings none within INPLACE_ROUND_WAIT_S, falls back once to the
    restart of before (InPlaceGuard): never a player left at 'Joining the game'."""
    first = o.request or auto_request(o.auto)
    first_request = netplay.parse_request(first) if first else None
    kept = first and getattr(lobby_game, 'again', False) is True   # an X4 kept from the last round (hand_over)
    guard = InPlaceGuard(flow, lobby_game, first, log, pump) if kept else None
    # A first host, continue or join (the Steam helper's hand-over, x4ls host, x4ls join, the round after a restart after
    # a desync: rejoin.py) starts no X4 of its own here: its job
    # starts X4 with the session, so the player's one restart goes straight into the game. (A first join used to start
    # the page first and then X4 again with the session: two X4s for one join.) If the job fails before that, the page
    # is started below to say why.
    if first_request is None or not (first_request.kind in ('HOST', 'CONTINUE') or first_request.joins) or getattr(o, 'page_first', False):
        lobby_game.start(backend.default_form())
    if first:
        log(f'lobby: first request {first[:80]}')
        progress.request(first)
        flow.request(first)
    started = time.time()
    while True:
        time.sleep(PUMP_S)
        start = flow.take_start()
        if start is not None:
            return {'outcome': 'failed'}, start
        if lobby_game.exited():
            return {'outcome': 'closed', 'ended': 'X4 was closed in the menu'}, None
        if getattr(backend, 'single', False):   # Single-player (helper.pyw --steam-play starts X4 for it)
            return {'outcome': 'closed', 'ended': 'single-player'}, None
        if guard is not None:
            guard.check(backend)
        if not lobby_game.started_once and not lobby_game.busy and flow.state.phase in ('idle', 'error'):
            lobby_game.start(backend.default_form())   # the first host failed before X4 was started: show why
        if o.lobby_timeout and time.time() - started > o.lobby_timeout:
            return {'outcome': 'failed', 'ended': f'no game within {o.lobby_timeout} s'}, None


class InPlaceGuard:
    """A round in an X4 kept from the last round (hand_over): when its host or join job ends without a start (and the
    player did not ask LEAVE or CANCEL), or no start comes within INPLACE_ROUND_WAIT_S, the round falls back once to the
    restart of before: said on the page and in the log, the job cancelled, the kept X4 closed, the round's first request
    asked again (its job starts a new X4 with the session, as in 0.26.5.1). Live 11 Dec (0.26.5.2): a joiner's round
    whose join had ended stood at 'Joining the game' with X4 at its start menu until the player closed it."""

    def __init__(self, flow, lobby_game, first, log, pump=None, wait_s=None, gone_s=None):
        self.flow, self.game, self.first, self.log, self.pump = flow, lobby_game, first, log, pump
        self.began = time.time()
        self.wait_s = INPLACE_ROUND_WAIT_S if wait_s is None else wait_s
        self.gone_s = INPLACE_GONE_S if gone_s is None else gone_s
        self.gone_since = None
        self.fell_back = False
        self.page_shown = False

    def job_alive(self):
        job = getattr(self.flow, 'job', None)
        try:
            return job is not None and bool(job.alive())
        except Exception:   # noqa: BLE001 - a job that cannot say counts as gone
            return False

    def check(self, backend=None):
        if self.fell_back:
            # the restarted round's job failed before its X4 started: the page shows why (as a first host's failure does)
            if (not self.page_shown and backend is not None and getattr(self.game, 'proc', None) is None
                    and not self.job_alive() and self.flow.state.phase in ('idle', 'error')):
                self.page_shown = True
                self.game.start(backend.default_form())
            return
        if self.pump is not None and getattr(self.pump, 'left', False):
            return   # the player left on the page: the page stays, as in any round
        now = time.time()
        if self.job_alive():
            self.gone_since = None
        elif self.gone_since is None:
            self.gone_since = now
        if self.gone_since is not None and now - self.gone_since >= self.gone_s:
            self.fall_back(f'its {"host" if self.first.upper().startswith(("HOST", "CONTINUE")) else "join"} ended '
                           f'without a start (phase {self.flow.state.phase})')
        elif now - self.began >= self.wait_s:
            self.fall_back(f'no start within {self.wait_s:.0f} s')

    def fall_back(self, why):
        self.fell_back = True
        self.log(f'{netkit.RESTART_MARK}: resync in place: this round {why}: X4 closes and comes back by itself with the '
                 'continued game')
        try:
            text = f'X4 closes this time and comes back by itself with the continued game ({why}).'
            self.flow.state.stick(resync={'phase': 'restarting', 'text': text[:netplay.LINE_MAX_CHARS], 'running': True,
                                          'news': text[:netplay.LINE_MAX_CHARS]})
        except Exception as error:   # noqa: BLE001 - the words are never worth more than the restart
            self.log(f'resync in place: the page was not told: {type(error).__name__}: {error}')
        job = getattr(self.flow, 'job', None)
        if job is not None:
            try:
                job.cancel()
            except Exception as error:   # noqa: BLE001
                self.log(f'resync in place: the job was not cancelled: {type(error).__name__}: {error}')
        with self.game.lock:   # X4 closed (its log kept); the request's job starts a new one with the session
            self.game.busy = True
            try:
                self.game.stop_process('the resync in place falls back to the restart')
            finally:
                self.game.busy = False
            self.game.again, self.game.log_from, self.game.requests_from = False, None, None
        progress.request(self.first)
        self.flow.request(self.first)


def start_relay(o, start, run_dir, record, save_record, log):
    """Direct and LAN modes: the relay on this PC, on every interface, allowing what the host's lobby saw."""
    if start.relay is None:
        return None, None
    plan = start.relay
    play = play_options(o, start)
    # every slot but this PC's (1, or in a continued game the player who continued it here: hostslot, 7 Dec)
    # and the drop-in slots: those join while the game runs (11 Dec: the join path on this PC's relay, --join --absent,
    # this PC the saver; nethost.serve_drop_ins serves the join files)
    play.open_slots = tuple(sorted(getattr(start, 'open_slots', ()) or ()))
    # a slot is a slot (hotjoin-1): a session built with rejoin slots (build_play_overlay --rejoin) runs them as such on
    # this PC's relay; the ones nobody took at the Start are dropped from tick 0 and joined while the game runs
    play.rejoin_slots = tuple(sorted(recipe_rejoin(start.overlay)))
    play.gone_at_start = tuple(sorted(k for k in (getattr(start, 'gone_at_start', ()) or ()) if k in play.rejoin_slots))
    play.remote_slots = tuple(k for k in range(1, start.clients + 1) if k != start.slot and k not in play.open_slots)
    play.host_slot = start.slot
    play.bind = '0.0.0.0'
    play.allow_from = tuple(dict.fromkeys(('127.0.0.1', *plan.allow_from)))
    play.stand_in = tuple(getattr(start, 'stand_in', ()) or ())   # a continued game's missing players: their ships stay parked
    play.net_delay_ms = session.explicit_net_delay_ms()   # a test rig's emulated round trip only (X4LS_NET_DELAY_MS)
    play.host_left_s = session.HOST_LEFT_S   # the game ends with its host, after the others saved it
    play.control_file = run_dir / session.RELAY_CONTROL   # the host's kick (nethost.kick writes 'kick K')
    play.control_file.write_text('', encoding='ascii')
    command = session.relay_command(play, plan.port, plan.token, run_dir) + ['--allow-file', str(plan.allow_file)]
    if '--stall-drop-ms' in command and '--adaptive' in command:   # this release's DLLs wait 900 s for the first permit
        command += ['--load-alive-drop-ms', str(session.OWN_RELAY_LOAD_ALIVE_MS)]
    relay_log = (run_dir / 'relay.log').open('w')
    priority.raise_own(log=log)   # the host's launcher and relay ahead of other programs on its PC (priority.py)
    relay = subprocess.Popen(command, cwd=session.ROOT, stdout=relay_log, stderr=subprocess.STDOUT,
                             creationflags=priority.relay_flags())
    record['relay_pid'] = relay.pid
    save_record()
    log(f'lobby: relay pid {relay.pid} on UDP {plan.port} (every interface), allowed {", ".join(play.allow_from)}')
    return relay, relay_log


def recipe_rejoin(overlay):
    """The rejoin slots of a play overlay's recipe (build_play_overlay --rejoin; a slot is a slot), () for none or an older
    overlay."""
    try:
        recipe = json.loads((Path(overlay) / 'play-recipe.json').read_text(encoding='utf-8'))
    except (OSError, ValueError, TypeError):
        return ()
    slots = recipe.get('rejoin') if isinstance(recipe, dict) else None
    return tuple(k for k in slots if type(k) is int and 2 <= k <= 8) if isinstance(slots, list) else ()


def play_options(o, start):
    lookahead, tick_hz, last = session.play_settings(start.overlay, start.clients)
    if not last or not lookahead:
        raise SystemExit('the overlay has no pilot window or no lookahead: build it with tools/build_play_overlay.py')
    return session.Options(clients=start.clients, overlay=start.overlay, snapshot=start.snapshot,
                           ticks=last + session.PLAY_TAIL_TICKS, tick_hz=tick_hz, lookahead=lookahead, timeout=o.timeout,
                           width=o.width, height=o.height, play=True, stall_drop_ms=1000 * o.stall_drop,
                           close_when_over=o.close_when_over, ended_waits=getattr(o, 'player_closes', False), port=start.port,
                           adaptive=start.adaptive, window=start.window, own_window=lobby.own_settings(o) is not None)


def log_start(lobby_game):
    """Where this lane's X4 log is read from: 0, or for an X4 kept from the last round the end of that round's rows."""
    kept = getattr(lobby_game, 'log_from', None)
    return kept[1] if kept and kept[0] == getattr(lobby_game, 'generation', None) else 0


def request_start(lobby_game):
    """Where the page's requests of a kept X4 count from (Pump), or None (an X4 of this round: lobby.Request's own rule).
    After X4's 'Entering startmenu' of the menu step, never before: the ended game's page writes its LEAVE when the game
    ends (native_gate_probe.lua mp_menu_end), and that row can come after the launcher's menu word (live 11 Dec, 0.26.5.2:
    a joiner's round ended for the resync a moment before its X4 ended the game; the next round read that LEAVE as the
    player's and left the continued game it had just joined)."""
    generation = getattr(lobby_game, 'generation', None)
    for name in ('requests_from', 'log_from'):
        kept = getattr(lobby_game, name, None)
        if kept and kept[0] == generation:
            return kept[1]
    return None


def page_ran(log_path, limit=64 << 20, start=0):
    """The page row of X4's first UI state in its log (PAGE_ROWS), or None: read from the start (the row is among its
    first ones; a kept X4: from `start`, its start menu after the last round), at most `limit` bytes."""
    try:
        with open(log_path, 'rb') as f:
            f.seek(start)
            done, tail = 0, b''
            while done < limit:
                chunk = f.read(1 << 20)
                if not chunk:
                    return None
                text = tail + chunk
                for row in PAGE_ROWS:
                    if row in text:
                        return row.decode()
                tail, done = text[-64:], done + len(chunk)
    except OSError:
        return None
    return None


def wait_for_page(lobby_game, deadline, log, poll_s=0.5):
    """Until this lane's X4 has built its first UI state with the extension (PAGE_ROWS), at most until `deadline`.
    Live 3 Dec 2026 (0.25.2): an X4 started again for a story session's load order, and a joiner's first X4 when the
    join was quick, came up after the session's config was in place: that UI state had no page, and the player saw X4's
    main menu until the load instead of the Multiplayer page with the join's state. Written once the page is there,
    the config is read when the page hears 'session' (its --show opens it then). True when the page ran."""
    proc, path = getattr(lobby_game, 'proc', None), getattr(lobby_game, 'log_path', None)
    if proc is None or path is None:
        return False
    waited = time.time()
    while True:
        row = page_ran(path, start=log_start(lobby_game))
        if row is not None:
            if time.time() - waited >= 1:
                log(f'lobby: X4 built its menu ({row.split()[-1]}) {time.time() - waited:.0f} s after the start: '
                    'the session\'s config now')
            return row.endswith('READY')
        if proc.poll() is not None or time.time() >= deadline:
            log('lobby: no menu of this X4 yet: the session\'s config now (its first UI state has no page)')
            return False
        time.sleep(poll_s)


def page_up(lobby_game, wait_s, log, check=None, poll_s=0.5):
    """True once this lane's X4 has run the page (its READY row), within wait_s; False when it did not (X4 gone, no
    X4, the row of an X4 that started with the session's files, the time up). check() between looks (a cancel)."""
    proc, path = getattr(lobby_game, 'proc', None), getattr(lobby_game, 'log_path', None)
    if proc is None or path is None:
        return False
    began = time.time()
    while True:
        row = page_ran(path, start=log_start(lobby_game))
        if row is not None:
            if time.time() - began >= 1:
                log(f'lobby: the page is up {time.time() - began:.0f} s after X4\'s start menu')
            return row.endswith('READY')
        if proc.poll() is not None or time.time() - began >= wait_s:
            if wait_s > 0:
                log(f'lobby: no page of this X4 within {wait_s:.0f} s: the load keeps the long wait')
            return False
        if check is not None:
            check()
        time.sleep(poll_s)


def play_session(o, flow, lobby_game, start, relay, run_dir, log):
    """The start: the session into config.lua (once X4's first UI state has the page, before the page hears 'session'),
    then x4ls play's monitor."""
    if not Form(start.overlay, start.snapshot, start.clients).same(lobby_game.form):
        raise SystemExit('the session to load is not the one this X4 runs (the flow installs it before the start)')
    wait_for_page(lobby_game, start.arm_at - PAGE_WAIT_MARGIN_S, log)
    text = lobby.session_config(start.overlay, lobby_game.files, start.slot, start.port, start.token, start.clients,
                                lobby_game.profile_id, start.arm_at, start.relay_host, adaptive=start.adaptive,
                                window=start.window, chat_name=player_name(o, lobby_game.profile_id)[0] or None,
                                timelines=timelines.own_line(log), hosted_rows=getattr(lobby_game, 'hosted_rows', False),
                                host_slot=getattr(start, 'host_slot', 1) or 1)
    again = bool(getattr(lobby_game, 'again', False))
    log_from = log_size(lobby_game.log_path) if again else None   # a kept X4: the last round's rows are read already
    left = inplace_prepare(lobby_game, start, again, log)
    text += inplace_lines(left)
    lobby.write_atomic(lobby_game.target / 'ui/config.lua', text)
    installed = run_dir / f'client{o.lane}' / 'installed'
    installed.mkdir(parents=True, exist_ok=True)
    shutil.copyfile(lobby_game.target / 'ui/config.lua', installed / 'x4_lan_lab-config.lua')
    status_file = run_dir / 'desync-status.json'
    flow.session_running(run_dir=run_dir, tick=lambda: relay_tick(status_file))
    log(f'lobby: player {start.slot} of {start.clients}, {start.mode}, relay {start.relay_host}:{start.port}, '
        f'loads in {start.arm_at - int(time.time())} s')
    play = play_options(o, start)
    # its saves' sidecars name the game, and this PC's player in it (a joiner's Continue says it plays player 1)
    play.saved_game = {'name': str(flow.session_info.get('game_name') or ''), 'slot': int(start.slot)}
    # a desync seen by this client (its sync view's row) or by this PC's relay: the desync report at once
    play.client_hook = flow.client_line
    play.relay_hook = flow.relay_line
    flow.relay_control = None
    if relay is not None:   # this PC's relay (direct, LAN): it serves the others after the host's X4 closed, while they save
        play.host_left_s = session.HOST_LEFT_S
        flow.relay_control = run_dir / session.RELAY_CONTROL   # the host's kick reaches it there (nethost.kick)
    info = flow.session_info.get('rejoin')
    watch = rejoin_watch(flow, start, relay, run_dir, log, info)
    if watch is not None:   # the restart after a desync (rejoin.py): it hears every line too
        play.client_hook = both(flow.client_line, watch.client_line)
        play.relay_hook = both(flow.relay_line, watch.relay_line)
        play.rejoin = watch
        watch.inplace = left > 0   # its words: X4 stays open (rejoin.inplace_words)
        flow.session_info['rejoin_watch'] = watch
    play.client_hook = both(play.client_hook, progress.client_line)   # the load's passes, the first steps (progress.py)
    play.relay_hook = both(play.relay_hook, progress.relay_line)
    if not getattr(start, 'late', False):   # every player's load, shown to every player (loadview: until the first steps)
        loadview.begin(start.slot, start.clients, start.arm_at)
        play.client_hook = both(play.client_hook, loadview.client_line)
        play.relay_hook = both(play.relay_hook, loadview.relay_line)
    if getattr(o, 'rejoin', None):   # this round restarted the game after a desync: back in sync
        flow.state.stick(resync={'phase': 'back', 'text': rejoin.TEXT['back'], 'running': False,
                                 'news': 'Back in sync: the game was restarted after the desync, everyone where they were.'})
    # busy is not gone: while this PC's X4 lives its launcher says so to the relay (session.Alive), which then waits for a
    # long step (a cold disk after the load, a save) instead of dropping this player after 15 s
    play.alive_to = (start.relay_host, start.port, start.token, {o.lane: start.slot})
    kept = {} if log_from is None else {'log_from': {o.lane: log_from}}
    try:
        result = session.monitor_play(play, run_dir, relay, [(o.lane, lobby_game.profile_id, lobby_game.proc)], log, **kept)
    finally:
        loadview.end()
    result.update(slot=start.slot, relay=f'{start.relay_host}:{start.port}', mode=start.mode)
    if isinstance(result.get('rejoin'), dict) and isinstance(info, dict):   # what the next round needs (run)
        result['rejoin_info'] = {k: v for k, v in info.items() if not callable(v)}
    result['restarts'] = rejoin.ROUNDS[0]
    return result


def inplace_prepare(lobby_game, start, again, log):
    """Before a session's config is written: this X4's sessions counted, a kept X4's load second for its next DLL copy
    (x4lan-arm-again.txt: the copy waits for it, not for the config's), the copies made. Returns the continued games this
    X4 can still take in place after this one (0: none, or in place off on this PC)."""
    lobby_game.played = int(getattr(lobby_game, 'played', 0) or 0) + 1
    lobby_game.again = False
    try:
        if again:   # only a kept X4's profile is written (to_start_menu cleared both files there)
            folder = profile.profile_dir(lobby_game.profile_id)
            (folder / MENU_NOW_FILE).unlink(missing_ok=True)
            at = int(start.arm_at or time.time() + 20)
            part = folder / (ARM_AGAIN_FILE + '.part')
            part.write_text(f'{at} {AGAIN_FAR}\n', encoding='ascii')
            part.replace(folder / ARM_AGAIN_FILE)
            log(f'resync in place: X4 pid {lobby_game.proc.pid} plays its session {lobby_game.played} with gate DLL copy '
                f'{lobby_game.played}, loading at {time.strftime("%H:%M:%S", time.localtime(at))}')
    except OSError as error:
        log(f'resync in place: the load files could not be written: {error}')
    if not inplace_on():
        return 0
    try:
        ok = make_copies(lobby_game.target, log)
    except OSError as error:
        log(f'resync in place: the gate DLL copies could not be made: {error}')
        ok = False
    return max(0, INPLACE_COPIES + 1 - lobby_game.played) if ok else 0


def hand_over(o, flow, lobby_game, result, log):
    """A round that ended for a resync or restart (its result's rejoin, and a next round to come): this X4 stays open
    for that round (module text, INPLACE_SWITCH). True when it waits at its start menu with the page; False when it
    closes as before (said on the page and in the log: never a silent restart)."""
    try:
        if not isinstance(result, dict) or not isinstance(result.get('rejoin'), dict):
            return False
        if not rejoin.next_round(result, result.get('rejoin_info')):
            return False
        if not inplace_on():   # X4MP_INPLACE=0: the restart of 0.26.5.1, with its own words (no 'this time')
            return False
        why = inplace_refusal(lobby_game)
        if why is None:
            why = to_start_menu(o, lobby_game, log)
        if why is None:
            HANDED[0] = lobby_game
            return True
    except Exception as error:   # noqa: BLE001 - every failure falls back to the restart of before
        why = f'{type(error).__name__}: {error}'
    log(f'{netkit.RESTART_MARK}: resync in place not possible this time ({why}): X4 closes and comes back by itself')
    try:
        text = (f'{MEMORY_RESTART_TEXT} It comes back by itself with the continued game.' if memory_refusal(why) else
                f'X4 closes this time and comes back by itself with the continued game ({why}).')
        flow.state.stick(resync={'phase': 'restarting', 'text': text[:netplay.LINE_MAX_CHARS], 'running': True,
                                 'news': text[:netplay.LINE_MAX_CHARS]})
        if lobby_game.target is not None:
            lobby.write_atomic(lobby_game.target / 'lobby' / 'state.lua', flow.state.text())
            time.sleep(3)   # the page and the chat read it before X4 closes
    except Exception as error:   # noqa: BLE001 - the words are never worth more than the restart
        log(f'resync in place: the page was not told: {type(error).__name__}: {error}')
    return False


def inplace_refusal(lobby_game):
    """Why this X4 cannot take the next round in place, or None."""
    if not inplace_on():
        return f'{INPLACE_SWITCH}=0'
    if not lobby_game.open() or lobby_game.target is None:
        return 'X4 is not running'
    left = INPLACE_COPIES + 1 - int(getattr(lobby_game, 'played', 0) or 0)
    if left < 1:
        return f'all {INPLACE_COPIES} gate DLL copies of this X4 are used: a new X4 has {INPLACE_COPIES} again'
    native = Path(lobby_game.target) / 'native'
    if not all((native / copy_name(n)).is_file() for n in range(2, INPLACE_COPIES + 2)):
        return 'the gate DLL copies are missing'
    if not netkit.beside_fits(INPLACE_FREE_GIB):
        return f'less than {INPLACE_FREE_GIB} GB of memory free'
    return inplace_memory_refusal(getattr(getattr(lobby_game, 'proc', None), 'pid', None))


def inplace_memory_refusal(pid, status=None, x4=None):
    """Why the next load in place would likely not fit in this PC's memory, or None: Windows' commit left (RAM + page
    file not yet promised) below INPLACE_GROWTH_GIB + INPLACE_COMMIT_SPARE_GIB, or this X4's private bytes plus
    INPLACE_GROWTH_GIB above INPLACE_RAM_SHARE of the RAM. status / x4: tests' stand-ins for netkit.memory_status() and
    netkit.process_memory(pid). Unknown figures (off Windows, X4 not readable): None (the load is tried as before)."""
    status = netkit.memory_status() if status is None else status
    x4 = netkit.process_memory(pid) if x4 is None else x4
    gib = 1 << 30
    if status:
        need = (INPLACE_GROWTH_GIB + INPLACE_COMMIT_SPARE_GIB) * gib
        if status.get('commit_available') is not None and status['commit_available'] < need:
            return (f'memory: {status["commit_available"] / gib:.1f} GB of commit left, a load in place needs '
                    f'{need / gib:.1f} GB')
        if x4 and x4.get('private') is not None and status.get('total'):
            after = x4['private'] + INPLACE_GROWTH_GIB * gib
            if after > INPLACE_RAM_SHARE * status['total']:
                return (f'memory: X4 holds {x4["private"] / gib:.1f} GB, {after / gib:.1f} GB after another load in place '
                        f'(this PC has {status["total"] / gib:.1f} GB of RAM)')
    return None


def memory_refusal(why):
    """True for a refusal for want of memory (the page says MEMORY_RESTART_TEXT)."""
    return isinstance(why, str) and (why.startswith('memory: ') or why.endswith('GB of memory free'))


def to_start_menu(o, lobby_game, log, wait_s=None, poll_s=0.5):
    """The page's config back, the menu word to the probe: X4 leaves the ended game for its start menu (Exit to main
    menu). None when it got there, else why not."""
    wait_s = INPLACE_MENU_WAIT_S if wait_s is None else wait_s
    folder = profile.profile_dir(lobby_game.profile_id)
    path = lobby_game.log_path
    with lobby_game.lock:
        start = log_size(path)
        # the page at the start menu: never the ended round's state (its 'session' phase would make the page run the
        # session's files with the page's config: refused, and not tried again in that UI state); the next round's
        # pump writes the new one
        lobby.write_atomic(lobby_game.target / 'lobby' / 'state.lua', INPLACE_PAGE_STATE)
        lobby.write_atomic(lobby_game.target / 'ui' / 'config.lua',
                           lobby.lobby_config(lobby_game.files, o.show, False, netplay=True, single=lobby_game.single()))
        (folder / ARM_AGAIN_FILE).unlink(missing_ok=True)
        part = folder / (MENU_NOW_FILE + '.part')
        part.write_text(f'{int(time.time())} {AGAIN_FAR}\n', encoding='ascii')
        part.replace(folder / MENU_NOW_FILE)
    log(f'resync in place: X4 pid {lobby_game.proc.pid} leaves the game for its start menu and stays open')
    end = time.time() + wait_s
    try:
        while True:
            menu = log_find(path, 'Entering startmenu', start)
            if menu is not None:
                break
            if lobby_game.proc.poll() is not None:
                return 'X4 exited on its way to the start menu'
            if time.time() > end:
                return f'X4 was not at its start menu after {wait_s} s'
            time.sleep(poll_s)
    finally:
        (folder / MENU_NOW_FILE).unlink(missing_ok=True)
    lobby_game.again = True
    lobby_game.log_from = (lobby_game.generation, start)
    lobby_game.requests_from = (lobby_game.generation, menu)   # the ended game's LEAVE is before it (request_start)
    log(f'resync in place: X4 pid {lobby_game.proc.pid} is at its start menu: the next round takes the continued game '
        'in place')
    return None


def both(first, second):
    """A line hook that hands each line to two (the second never stops the first)."""
    def hook(*args):
        try:
            first(*args)
        finally:
            second(*args)
    return hook


def control_teller(control, log):
    """The restart's word for this PC's relay: one 'resync W' line in its control file (read once a second)."""
    def tell(word):
        with open(control, 'a', encoding='ascii') as f:
            print(f'resync {word}', file=f)
        log(f"rejoin: told this PC's relay '{word[:1]}'")
        return True
    return tell


def also_tell(first, second, log):
    """The restart's word to this PC's relay (first: its answer is the restart's) and to the master (second: the game's
    code kept for the continued game; a master that does not take it changes nothing here)."""
    def tell(word):
        told = first(word)
        try:
            second(word)
        except Exception as error:   # noqa: BLE001 - the master's copy of the word is never worth the restart
            log(f'rejoin: the master was not told {word[:1]}: {type(error).__name__}: {error}')
        return told
    return tell


def rejoin_watch(flow, start, relay, run_dir, log, info):
    """The session's restart after a desync (rejoin.Watch): this PC hosts (its slot is the host's) or joins. The host
    tells its own relay through the control file (direct, LAN), the master's relay through the master (info's tell, when
    that master can); None without the job's info (a drop-in join, a test's session)."""
    if not isinstance(info, dict):
        return None
    role = 'host' if start.slot == (getattr(start, 'host_slot', 1) or 1) else 'join'
    tell = info.get('tell')
    if role == 'host' and relay is not None and not info.get('off'):
        tell = control_teller(run_dir / session.RELAY_CONTROL, log)
        if callable(info.get('master_tell')):   # a master game in direct mode: the master keeps the game's code too
            tell = also_tell(tell, info['master_tell'], log)
    def show(value):
        flow.state.stick(resync=value)
        progress.rejoin(role, value, info)   # the progress window: the restart's steps on this PC
    def share(state):   # the newest save a /restart would take, and a restart under way: the page and the chat read it
        flow.state.stick(restart=state)
    # the save this game was continued from: a /restart takes it while the run has no save of its own
    origin = rejoin.origin_entry(getattr(start, 'snapshot', None), log) if role == 'host' else None
    return rejoin.Watch(role, run_dir, start.arm_at, log, tell=tell, where=info.get('where'),
                        show=show, own_relay=relay is not None, off=info.get('off'), share=share, origin=origin,
                        echo=role == 'host' and bool(info.get('echo')),
                        origin_walk=role == 'host' and rejoin.by_restart(getattr(start, 'snapshot', None)))


class InPlaceJoin:
    """session.join_running's view of this lane's X4 (late_join): it plays a drop-in slot without a restart."""

    def __init__(self, lobby_game, flow):
        self.game = lobby_game
        self.flow = flow
        self.view = lobby_game.view
        self.profile_id = lobby_game.profile_id
        self.proc = lobby_game.proc
        self.lane = lobby_game.lane

    def take(self, overlay, slot, port, token, clients, relay_host, seed, window=None):
        return self.game.take_join(overlay, slot, port, token, clients, relay_host, seed, window=window)

    def started(self):   # the page runs the session's config and files (the probe waits in the start menu)
        self.flow.session_running(run_dir=None, tick=lambda: 0)


def others_running(lobby_game):
    """Another X4 on this PC than this lane's (another player's second window)."""
    own = lobby_game.proc.pid if lobby_game.proc is not None else None
    return any(pid != own for pid, _client in session.other_clients())


def late_join(o, flow, lobby_game, start, log):
    """A drop-in slot: hotjoin.hot_join plays it in the running game, with the overlay this PC built from the host's
    recipe. The join files come from the relay's file service (the master's relay keeps them for the joiner); X4 starts
    early, while the session saves. This lane's X4, when it runs with a session of the release (the page in the
    multiplayer profile), plays the slot itself, no restart (InPlaceJoin, session.join_running); else it closes and the
    hot join starts its own X4 (lane, view and profile c<slot>)."""
    from . import hotjoin
    if getattr(lobby_game, 'again', False) and lobby_game.open():   # a kept X4 (hand_over): no drop-in join in it yet
        log('lobby: the drop-in join is not played by the X4 kept from the last round: it closes and starts again')
        lobby_game.hold()
    running = InPlaceJoin(lobby_game, flow) if lobby_game.open() else None
    if running is None:
        lobby_game.hold()
    log(f'lobby: player {start.slot} of {start.clients} joins the running game at the relay {start.relay_host}:{start.port}')

    def options(in_place):
        same_pc = others_running(lobby_game) if in_place else session.x4_running()   # another player's X4 on this PC
        files_port = int(getattr(start, 'files_port', 0) or 0)   # a host's own relay: its join files from its lobby port
        return hotjoin.HotJoinOptions(relay=f'{start.relay_host}:{start.port}', token=start.token, slot=start.slot,
                                      window=start.window,
                                      files=f'{start.relay_host}:{files_port}' if files_port else None,
                                      overlay=Path(start.overlay).resolve(), offer_wait=LATE_OFFER_WAIT_S, width=o.width,
                                      height=o.height, game=o.game, lanes=o.lanes, runs=o.runs,
                                      state=session.ROOT / '.local/x4ls-join' if same_pc else o.state,
                                      steam_fix=o.steam_fix, timeout=o.timeout, close_when_over=o.close_when_over,
                                      player_closes=getattr(o, 'player_closes', False),
                                      same_pc=same_pc, running=running if in_place else None,
                                      client_hook=flow.client_line, own_settings=lobby.own_settings(o))
    try:
        if running is not None:
            try:
                result = hotjoin.hot_join(options(True), log)
            except session.NotInPlace as error:   # nothing was asked or changed: an X4 of the hot join's own
                log(f'lobby: the drop-in join is not played by this X4 ({error})')
                running = None
                lobby_game.hold()
        if running is None:
            flow.session_running(run_dir=None, tick=lambda: 0)
            result = hotjoin.hot_join(options(False), log)
    except SystemExit as error:   # the join's own refusals carry the reason as text
        log(f'lobby: the drop-in join failed: {error}')
        result = {'outcome': 'failed', 'ended': f'the drop-in join failed: {error}'}
    if not isinstance(result, dict):
        result = {'outcome': 'failed', 'ended': str(result)}
    result.update(slot=start.slot, relay=f'{start.relay_host}:{start.port}', mode=start.mode, late=True)
    return result


def relay_tick(status_file):
    try:
        return int(json.loads(Path(status_file).read_text()).get('tick') or 0)
    except (OSError, ValueError, TypeError):
        return 0


def finish(o, lobby_game, run_dir, state_file, result, log, keep=False):
    """X4 closed, its log kept, its view and staged save removed, the lane free again. keep: this X4 stays open for the
    next round (hand_over): its log copied so far, nothing closed or removed."""
    if keep:
        try:
            out = run_dir / f'client{o.lane}'
            out.mkdir(parents=True, exist_ok=True)
            shutil.copy2(lobby_game.log_path, out / 'engine-output.log')
        except OSError as error:
            log(f'lobby: the log was not copied: {error}')
        if o.steam_fix and (o.state / 'steam-fix.json').exists():
            steam.restore(o.state / 'steam-fix.json')   # as at every round's end: the next round fixes it again
        result.update(overlay=str(lobby_game.form.overlay if lobby_game.form else ''), run_dir=str(run_dir), inplace=True)
        (run_dir / 'summary.json').write_text(json.dumps(result, indent=2, default=str) + '\n')
        log(f"{result['outcome']}: {run_dir} (X4 pid {lobby_game.proc.pid} stays open for the continued game)")
        return
    with lobby_game.lock:
        lobby_game.busy = True
        if lobby_game.proc is not None and lobby_game.proc.poll() is None:
            session.kill(lobby_game.proc.pid)
        time.sleep(2)
        progress.event('x4_closed')
        try:
            profile.collect(lobby_game.profile_id, lobby_game.log_name, run_dir / f'client{o.lane}')
            profile.unstage(lobby_game.profile_id)
        except SystemExit as error:
            log(f'lobby: the profile was not collected: {error}')
        if lobby_game.view.exists():
            game.remove_view_unless_held(lobby_game.view, log)
        from . import hotjoin   # a drop-in game's join saves (about 200 MB each) are the master's now
        hotjoin.remove_join_files({o.lane: profile.profile_dir(lobby_game.profile_id) / 'save'})
    state_file.unlink(missing_ok=True)
    if o.steam_fix and (o.state / 'steam-fix.json').exists():
        steam.restore(o.state / 'steam-fix.json')
    result.update(overlay=str(lobby_game.form.overlay if lobby_game.form else ''), run_dir=str(run_dir))
    (run_dir / 'summary.json').write_text(json.dumps(result, indent=2, default=str) + '\n')
    log(f"{result['outcome']}: {run_dir}")
