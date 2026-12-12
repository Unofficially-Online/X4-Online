/* Personal missions per player (reports/LOCKSTEP-UI-MISSIONS-20261101.txt section 4: C1 (i)(ii) and C5), ON BY DEFAULT
 * in sessions (native_gate_missions_per_player, tools/dev/native_gate_defaults.lua; false turns it off). Needs the pilot
 * slots, the UI replay's missions and events families and native_gate_script_rng with its MD bit, whose scopes see every
 * MD frame and its cue.
 *
 * Model (c) for slots 2..N in its first form: offers stay the session's (the generic missions manager offers around slot
 * 1's player), and whoever accepts one owns it.
 *  calls   slot k's replayed mission calls (the events family's SignalObject and AddUITriggeredEvent, the missions family's
 *          briefing, abort and active mission) run on every client inside slot k's scope (lockstep_pilot_slots.h
 *          pslot_enter: the universe's player singleton is P_k, the canonical player block holds slot k's store), so MD's
 *          player.entity, player.ship and player.sector are slot k's in every action they reach (C5). A scope that cannot
 *          be entered stops the replay (ui_replay_fail): the call never runs as slot 1's on some clients.
 *  claims  an accept by slot k (SignalObject(actor, 'accept', offer), the stock menus' form) claims the offer cue (the
 *          mission's cue: create_offer cue=, create_mission offercue=) by its runtime ID (+8) for slot k: an ownership
 *          table filled by replayed calls only, so the same on every client (C1 i). Not the cue's root instance (+0x170):
 *          a library mission's root instance can be the manager that made every offer, and a static cue's is its script.
 *          An accept of an offer another slot owns (gate.mpp_owner) is refused before its scope and call, on every client
 *          (tools/dev/native_gate_ui_replay_core.lua run_one): each player's menus list only its own and nobody's offers.
 *  frames  every MD frame whose cue is an owned cue or one of its descendants (the parent chain at +0x158, nearest owner
 *          first; the script RNG's MD scopes: a cue's actions, its timed and waiting checks, its event listeners) enters
 *          its slot's scope at the frame's start and leaves it at its end, so the mission's objectives, distances,
 *          inventory and rewards follow P_k (C1 ii). A frame already in that slot's scope continues in it (inside=); a
 *          frame of another slot's mission inside a scope is counted (conflicts=) and runs in the scope it found.
 *  active  the mission manager's active mission (+0x78 its ID, +0x80 its index in the missions vector; set by
 *          0x113b920, which raises the cue events 0x63c/0x63d) is per slot: slot k's scope (pslot_enter/pslot_leave, so
 *          slot k's replayed SetActiveMission, its accept and its missions' frames) runs on slot k's active mission and
 *          leaves the canonical one (slot 1's) as it was, the same on every client; client k's presentation scope
 *          (pres_enter/pres_leave) shows slot k's to its own HUD and menus and changes nothing. The index is found
 *          again by ID at every exchange (the vector moves when a mission ends); an ID that is gone is no active mission.
 *          One exception, client k's own guidance: a presentation scope in which X4's Guidance script ran (the map's
 *          Plot course or Remove course, which stay local; lockstep_script_rng.h counts its frames) keeps what it
 *          left as slot k's active mission in this client's presentation (a player 2..N's Plot course made a guidance
 *          that nobody saw and Shift+A had no target, 19 Nov). Its presentation only (mpp_course): the course exists
 *          on client k alone, so slot k's simulation scopes run on the simulation's own active mission of slot k, the
 *          same on every client. Manual game of 1 Dec (0.24.0, desync at 5891): player 2's course was kept as slot 2's
 *          active mission itself on client 2; the scheduled generic offers of slot 2 at 5890 ran EvaluateSectorMissions
 *          in slot 2's scope, player.hasactivemission was true on client 2 and false on client 1, and the two clients
 *          made a different number of offers. The course stays shown while the simulation keeps slot k's active
 *          mission as it was when the course was kept (an accept or a mission's end there replaces it).
 *          Player 1 the same way (mpp_a1_enter): X4's own manager value is slot 1's, and on client 1 a course of player
 *          1 is X4's active mission there alone. So every outermost MD and AI frame outside every slot scope runs on
 *          the simulation's slot 1 active mission (mpp_active[1], learnt from the manager at the first frame and moved
 *          only by what the simulation does: a frame's change, a replayed call between frames), and X4's own value
 *          between the frames is client 1's display: its course while that is valid, else the simulation's. A frame of
 *          the Guidance script outside every scope is this client's own course: it runs on the local player's display
 *          value and what it leaves becomes that player's course (client k's EndGuidance, unscoped, moved X4's slot 1
 *          value on client k alone before). Readers that saw a course: GenericMissions (player 1's offers on its sector
 *          change and every ten minutes: player.hasactivemission), the Discover mentor (x4ep1_mentor_subscription),
 *          the crisis script, conversations' "Way to". Not covered: the join and periodic saves hold the saver's own
 *          course (its Guidance MD state is in that save too).
 *          The manager's guidance timer (+0x30 on g_Ticker, flag +0x8c) stays the manager's one: slot k's guidance is
 *          refreshed where its scope runs it, not by the timer [I].
 *  lists   a client's mission menus list its own slot's missions (the probe wraps the Lua list readers by mpp_owner_of;
 *          a mission nobody claimed, e.g. a client's own guidance, stays everybody's). Slot 1's accepts claim too (owner
 *          1: no scope, the list rule only).
 *  offers  generic mission offers per slot (C4). X4's GenericMissions.Manager generates around "the player" (its sector,
 *          its relations) at the game's start, on its sector change and every ten minutes; that stays slot 1's. For slot k
 *          the probe signals our MD cue (native_gate_ui_replay.xml SlotOffers) inside slot k's scope at the same tick on
 *          every client, and the cue signals the manager's EvaluateSectorMissions instantly: the whole selection runs in the
 *          scope, so it reads slot k's sector and P_k. While that call runs (mpp_generate), and whenever a frame of a cue
 *          slot k owns is on the MD stack (mpp_depth), every root instance MD makes is claimed for slot k at its
 *          construction (mpp_create_hook on the two calls that construct root instances). The selection cue is made in
 *          the call; it instantiates the generic mission in a later frame, which runs in slot k's scope because the
 *          selection is slot k's, and so the mission's root is claimed there. The new offer's own cues (its distance and sector checks, its timeout, its briefing)
 *          then run in slot k's scope like an accepted mission's, and the offer is not removed because slot 1 is
 *          elsewhere. The same rule gives an accepted mission's helper cues to its owner. Whoever accepts an offer takes it
 *          over (the nearest owner is the accepted offer cue). A full table drops the claims of cues that are gone.
 *  story   a start's story for the player who took that start (native_gate_story; tools/dev/native_gate_session_start.py
 *          story_files). The start script's root cue is a STATIC cue and runs as X4 wrote it; only its condition is the
 *          session's own signal. gate.mpp_story(k, "<Script>.<Cue>"), inside slot k's call scope, names it: the next MD
 *          frame of the cue with that path (the script RNG's cue identity, FNV-1a of the static path) claims the cue for
 *          slot k, once, and runs as slot k's with everything below it. Not an instance of it: in an instance a name
 *          that points at a cue of a branch not started yet is the static cue's, and the signal goes nowhere (st1, 11
 *          Nov: "Signalled cue md.GS_Terran1.Ch1_2_Wingmate_Orders has no corresponding listeners").
 *  faction a mission scope of slot k (a frame of an owned cue, a replayed call) runs with g_PlayerFaction = slot k's
 *          faction, the owner of its ship (lockstep_ui_trade.h), and puts X4's back when it leaves (C3): in factions
 *          mode reward_player, player.money and faction.player inside slot k's mission are x4lan_playerk's, and a start's
 *          story moves its own player's relations. Coop: the same faction, nothing changes. Not the piloting scopes.
 * Not yet: conversations of slots 2..N (one conversation manager per process).
 * Hot join: the table at T rides the package as the probe's 'missions_per_player' state (mpp_state on the saver,
 * mpp_restore on the joiner before its first tick), in table order, so the joiner's frames and hash follow the same claims. */
#define MPP_OWNERS 512u
#define MPP_DEPTH 24u         /* parents from a frame's cue up to its owner (JOIN_CUE_DEPTH is 64 for any tree) */
#define MPP_CUE_PARENT 0x158u /* the parent cue (JOIN_CUE_PARENT) */
#define MPP_CUE_ROOT 0x170u   /* an instance's root instance (JOIN_CUE_ROOT; a static cue: 0) */
#define MPP_CUE_ID 0x8u       /* the cue's runtime ID, its key in the universe map */
typedef struct {uint64_t cue;unsigned slot;} mpp_owner_rec;
static mpp_owner_rec mpp_owners[MPP_OWNERS];
static unsigned mpp_count;
static int mpp_armed;
static volatile LONG64 mpp_claims,mpp_claim_gone,mpp_full,mpp_frames,mpp_entered,mpp_inside,mpp_conflicts,mpp_refused,
                       mpp_leave_failed,mpp_calls,mpp_call_refused,mpp_generations,mpp_generated,mpp_pruned,mpp_created;
static unsigned mpp_depth;        /* frames of the open scope's slot's own cues on the MD stack now */
static unsigned mpp_depth1;       /* frames of cues slot 1 owns on the MD stack now, outside every scope */
static unsigned mpp_generating;   /* the slot whose generic offers are being generated now (inside its scope), else 0 */
static unsigned mpp_gen1_depth;   /* frames of the generic missions manager's own generation on the MD stack (MPP_FRAME_GEN1) */
static volatile LONG64 mpp_gen1_frames,mpp_gen1_claims;
static unsigned mpp_story_slot;   /* the slot whose start story is being begun now (inside its scope), else 0 */
static uint64_t mpp_story_key;    /* ...and the path key of the static cue that begins it */
static int mpp_story_missed;      /* the last ask claimed nothing (yet) */
static volatile LONG64 mpp_story_asked,mpp_story_claimed;
/* A claim's slot is its low bits; MPP_SLOT_ONCE marks a static cue taken by the first player whose place event made it
 * fire (lockstep_pilot_death.h pvehk_place, mpp_place_fired below): that claim goes again when the cue waits again. */
#define MPP_SLOT_MASK 0x0fu
#define MPP_SLOT_ONCE 0x10u
_Static_assert(PILOT_SLOTS<=MPP_SLOT_MASK,"a claim's slot fits its low bits");

static unsigned mpp_owner_of(uint64_t cue_id) {
    for(unsigned i=0;i<mpp_count;i++) if(mpp_owners[i].cue==cue_id) return mpp_owners[i].slot&MPP_SLOT_MASK;
    return 0;
}
static unsigned mpp_first_count;
static int mpp_script_is_first(const unsigned char *cue);
/* The slot owning this MD cue (the cue or its nearest owned ancestor), 0 = none, not a cue or unreadable. The frames' path:
 * guarded copies (sample_read), no system call per parent. A cue of a plot the other slots run as copies of their own is
 * slot 1's (mpp_script_is_first below). */
static unsigned mpp_slot_of(const unsigned char *cue) {
    uintptr_t vt=0,at=(uintptr_t)cue;
    if(!cue || !sample_read(cue,&vt,8) || vt!=(uintptr_t)(X4P(SCRIPT_RNG_CUE_VT))) return 0;
    for(unsigned up=0;at && up<MPP_DEPTH;up++) {
        uint64_t id=0;uintptr_t parent=0;
        if(!sample_read((void *)(at+MPP_CUE_ID),&id,8)) return 0;
        const unsigned k=id?mpp_owner_of(id):0;
        if(k) return k;
        if(!sample_read((void *)(at+MPP_CUE_PARENT),&parent,8)) return 0;
        at=parent;
    }
    return mpp_first_count?(unsigned)mpp_script_is_first(cue):0u;
}
/* A plot that other slots run as copies of their own (tools/dev/native_gate_plot_copies.py) is player 1's own in that
 * session. gate.mpp_first("<Script>") names the stock script before the first tick; the scripts nobody owns hear every
 * player (lockstep_pilot_death.h pvehk_forward), and this one would too: player 2's scan, docking or research would
 * advance player 2's copy and player 1's plot. Its cues are left out there.
 * More than that (17 Nov, run hq26: the stock plot's mission stood in player 2's mission list too, as every mission
 * nobody owns does): the script is player 1's as a claimed cue is. mpp_slot_of answers 1 for its cues, so its frames
 * are slot 1's (what they show and say is client 1's), its missions are in client 1's lists only and its listeners
 * hear player 1 only. The answer is asked at every MD frame: a script object found to be named, or not, is remembered
 * by its address (scripts live as long as the game).
 * The same by name for another slot (gate.mpp_first("<Script>", k)): a session continued from a save
 * (src/lockstep/launcher/milestone.py) gives slot k's own plot copies back to slot k before the first tick. Their root
 * cues were claimed at their begin, by a frame that does not come again, and a load gives every cue a new runtime ID;
 * X4 gives an MD cue value to Lua as nil, so the probe cannot name the cue itself (live rk8 continue, 24 Nov). The
 * script's name is the same in the save and in the overlay, and every cue of the script is that slot's, as the claim
 * of its root cue made them. */
#define MPP_FIRST 64u   /* plot copies (two a player), the cover lines (7), the players' relays (8), Timelines (8), approaches (7) */
#define MPP_FIRST_SEEN 1024u
static uint64_t mpp_first[MPP_FIRST];
static unsigned char mpp_first_slot[MPP_FIRST],mpp_first_script_slot[MPP_FIRST];
static unsigned char mpp_first_tree[MPP_FIRST],mpp_first_script_tree[MPP_FIRST];   /* the script's frames open a place tree */
static uintptr_t mpp_first_scripts[MPP_FIRST],mpp_first_not[MPP_FIRST_SEEN];
static unsigned mpp_first_trees;   /* names given with the tree flag */
static volatile LONG64 mpp_first_kept;
/* tree: every frame of the script is the root of a place tree of slot k (mpp_frame_enter_owner): a static cue nobody owns
 * that one of its frames makes fire is slot k's until it waits again, as a cue slot k's own place event made fire. */
static int mpp_first_add_slot_tree(const char *script,unsigned k,int tree) {
    const size_t n=script?strlen(script):0;
    if(!n || n>=CUE_PATH_NAME_MAX || k<1 || k>PILOT_SLOTS) return 0;
    const uint64_t key=cue_fnv(CUE_FNV_BASIS,script,n);
    for(unsigned i=0;i<mpp_first_count;i++) if(mpp_first[i]==key) return mpp_first_slot[i]==k && mpp_first_tree[i]==(tree!=0);   /* one slot per script */
    if(mpp_first_count==MPP_FIRST) return 0;
    memset(mpp_first_not,0,sizeof(mpp_first_not));   /* a script seen before it was named is asked again */
    mpp_first_slot[mpp_first_count]=(unsigned char)k;mpp_first_tree[mpp_first_count]=tree!=0;mpp_first[mpp_first_count++]=key;
    if(tree) ++mpp_first_trees;
    return 1;
}
#define mpp_first_add_slot(script,k) mpp_first_add_slot_tree((script),(k),0)
#define mpp_first_add(script) mpp_first_add_slot((script),1u)   /* player 1's own (the tests name it so) */
/* The slot whose script this cue (an instance or a static cue) is of, by a name given to mpp_first_add_slot; 0 none.
 * *tree (when given): 1 when that name came with the tree flag. */
static int mpp_script_first(const unsigned char *cue,int *tree) {
    uintptr_t def=0,script=0;char name[CUE_PATH_NAME_MAX];uint64_t size=0;
    if(tree) *tree=0;
    if(!mpp_first_count || !cue) return 0;
    if(!sample_read(cue+CUE_PATH_DEF,&def,8) || !def) def=(uintptr_t)cue;
    if(!sample_read((const void *)(def+CUE_PATH_SCRIPT),&script,8) || !script) return 0;
    for(unsigned i=0;i<MPP_FIRST;i++) if(mpp_first_scripts[i]==script) {
        InterlockedIncrement64(&mpp_first_kept);if(tree) *tree=mpp_first_script_tree[i];return mpp_first_script_slot[i];
    }
    const unsigned seen=(unsigned)((script>>4)%MPP_FIRST_SEEN);
    if(mpp_first_not[seen]==script) return 0;
    const int n=cue_string_with(read_local,script+CUE_PATH_SCRIPT_NAME,name,sizeof(name),&size);
    if(n<=0) return 0;
    const uint64_t key=cue_fnv(CUE_FNV_BASIS,name,(size_t)n);
    for(unsigned i=0;i<mpp_first_count;i++) if(mpp_first[i]==key) {
        for(unsigned j=0;j<MPP_FIRST;j++) if(!mpp_first_scripts[j]) {
            mpp_first_scripts[j]=script;mpp_first_script_slot[j]=mpp_first_slot[i];mpp_first_script_tree[j]=mpp_first_tree[i];break;
        }
        InterlockedIncrement64(&mpp_first_kept);if(tree) *tree=mpp_first_tree[i];return mpp_first_slot[i];
    }
    mpp_first_not[seen]=script;
    return 0;
}
static int mpp_script_is_first(const unsigned char *cue) {return mpp_script_first(cue,NULL);}
/* ---- a player's own notices (native_gate_notices_per_player, a session default) ----
 * X4's notices about "the player's ship" (md/notifications.xml: docking granted, queued, too far, aborted, denied, not
 * possible; docked, with the bridge's "Successfully docked." and the station's welcome; undocked; cover; area damage;
 * md/npc_usecases.xml Triggers: the bridge's lines when the player's ship is hit) listen on the stock groups that hold
 * every player's ship (native_gate_player_groups) and on player 1's object. Their scripts belong to no player, so a
 * frame for player 2's ship ran outside every scope (the bridge was player 1's: player.room) and the lines followed the
 * same-sector rule of lockstep_speech_local.h: player 1's dock was said on both screens, player 2's on none (action
 * parity, scenario dockpair and repair, 21 Nov).
 * The rule: an event frame (SR_CUE: the cue's own record at +0x18 is the event it hears now) of a cue nobody owns in one
 * of these two scripts, whose event.object (+0x20 kind 10 = a component, +0x28 its ID) is a player's ship or that player,
 * is that player's frame, as a frame of a mission it accepted: slot k's scope and owner for k >= 2, the owner without a
 * scope for slot 1. Inside the forward of slot k's own event to player 1's listeners (lockstep_pilot_death.h: the object
 * form hears it from player 1's object) player 1's object stands for slot k. The root instance the frame makes (an
 * instantiating notice: OnDocked's instance, whose delayed actions start the bridge's use case, and its DockGreeting)
 * is claimed for that slot, so its later frames are the slot's too; with the rule on, a frame slot 1 owns claims the root
 * instances it makes for slot 1 as a frame of slot k's does for slot k (the use case the notice signals). Everything
 * else as before; the claims ride the join state with the table. Status notices=on/frames/claims/forwarded.
 * md/modes.xml (Modes) too (0.23.0 player report, 1 Dec: the host's travel drive, scan mode and long-range scan tinted
 * player 2's cockpit and HUD and played their mode sounds there, and player 2's own modes showed nothing of the kind):
 * its cues hear 'startactivity', 'stopactivity', 'activitycharged' and the room change on player.entity, which is player
 * 1's object, and only player 1's modes reach them (slot k's mode keys run X4's StartActivity in slot k's scope, which the
 * UI replay's adapter answers without MD). So a Modes frame is slot 1's: its set_cockpit_tint, play_sound and the
 * instance's later frames (Modes.Start's Start_Wait, ModeCharged, Cleanup) show on client 1 only
 * (lockstep_md_presentation.h); set_player_activity and every other action run everywhere as before.
 * Every other script too, for slots 2..N (native_gate_shared_groups, a session default; trigger audit of 4 Dec, gap 5):
 * md.Setup's player groups hold every player's ships, so a script nobody owns that listens on them (event_object_docked,
 * _undocked, _attacked, _killed_object, _incoming_missile ... with group="global.$PlayerOccupiedShipGroup" and the
 * like) heard player 2's ship, but its frame was player 1's (outside every scope: player.entity, player.occupiedship and
 * the steps it started were player 1's). Now an event frame of a cue nobody owns, in any script but the forward's
 * denied ones (mpp_script_denied: one player space or per-client state), whose event.object is the ship (or player, or
 * ship computer) of slot k >= 2, is slot k's frame by the notices' rule: slot k's scope, and the root instances it makes
 * are slot k's. Only the object names the player there (not the parameter, not the open scope); player 1's ship and
 * every frame of an owned cue are as before. Status groups=on/frames. */
#define MPP_EVENT_OBJECT_KIND 0x20u   /* the cue's event record (script RNG: SR_CUE reads it at +0x18): event.object's kind */
#define MPP_EVENT_OBJECT 0x28u        /* ...and its value: a component's ID */
#define MPP_VALUE_COMPONENT 10u
#define MPP_NOTICE_SCRIPTS 3u
static const char *const mpp_notice_names[MPP_NOTICE_SCRIPTS]={"Notifications","NPC_UseCases","Modes"};
static int mpp_notices_on;
static int mpp_groups_on;                 /* native_gate_shared_groups: the rule in every script, slots 2..N, by the object */
static volatile LONG64 mpp_group_frames;
static int mpp_script_denied(const unsigned char *cue);
static unsigned mpp_notice_open,mpp_notice_depth;   /* the slot of the notice frames on the MD stack now, and how many */
static uintptr_t mpp_notice_scripts[MPP_NOTICE_SCRIPTS],mpp_notice_not[64];
static volatile LONG64 mpp_notice_frames,mpp_notice_claims,mpp_notice_forwarded;
/* 1: this cue is of one of the notice scripts (the script object is remembered either way). */
static int mpp_notice_script(const unsigned char *cue) {
    uintptr_t def=0,script=0;char name[CUE_PATH_NAME_MAX];uint64_t size=0;
    if(!sample_read(cue+CUE_PATH_DEF,&def,8) || !def) def=(uintptr_t)cue;
    if(!sample_read((const void *)(def+CUE_PATH_SCRIPT),&script,8) || !script) return 0;
    for(unsigned i=0;i<MPP_NOTICE_SCRIPTS;i++) if(mpp_notice_scripts[i]==script) return 1;
    const unsigned seen=(unsigned)((script>>4)%64u);
    if(mpp_notice_not[seen]==script) return 0;
    const int n=cue_string_with(read_local,script+CUE_PATH_SCRIPT_NAME,name,sizeof(name),&size);
    for(unsigned i=0;n>0 && i<MPP_NOTICE_SCRIPTS;i++)
        if((size_t)n==strlen(mpp_notice_names[i]) && !memcmp(name,mpp_notice_names[i],(size_t)n)) {mpp_notice_scripts[i]=script;return 1;}
    mpp_notice_not[seen]=script;return 0;
}
/* The slot whose ship (its pilot slot's ship, or the ship it sits in), player or (native_gate_computer_forward,
 * lockstep_pilot_death.h) player's ship computer has this component ID; 0 none. */
static uint64_t mpp_id_at(const unsigned char *object) {uint64_t id=0;return object && sample_read(object+8,&id,8)?id:0;}
static unsigned mpp_slot_by_id(uint64_t id) {
    if(!id) return 0;
    for(unsigned k=1;k<=PILOT_SLOTS;k++) {
        if(pilot_slots[k-1].resolved && pilot_slots[k-1].runtime==id) return k;
        if(k>=2 && ((pslots[k].ship && mpp_id_at(pslots[k].ship)==id) || (pslots[k].player && mpp_id_at(pslots[k].player)==id))) return k;
    }
    if(pslot_p1 && mpp_id_at(pslot_p1)==id) return 1u;
    return pvehk_computer_slot_by_id(id);
}
/* The slot whose notice this frame is, 0 none (not an event frame, another script, an event about nobody's ship).
 * An event that names no player's ship or player (its object is no component, or an object of nobody's) inside slot k's
 * own scope (k = 2..N) is slot k's: the scope says whose deed it is. A player 2's shot at a criminal ship (live, 3 Dec,
 * 0.25.1: md/notifications.xml PlayerOwnedShipAttacks, the attacked pilot's line to its attacker) ran in slot 2's scope,
 * named nobody and so was nobody's: the line followed the same-sector rule (lockstep_speech_local.h) and was said on
 * player 1's client, in another sector, and on none of player 2's. Counted: notices=.../scoped. */
#define MPP_EVENT_PARAM_KIND 0x30u   /* ...the record's next typed value: event.param's kind */
#define MPP_EVENT_PARAM 0x38u        /* ...and its value */
static volatile LONG64 mpp_notice_scoped,mpp_notice_param;
/* A frame of another script than the notices': slot k >= 2 whose ship or player its event's object is, 0 none. */
static unsigned mpp_group_slot(const unsigned char *cue,uint64_t id) {
    const unsigned k=mpp_slot_by_id(id);
    if(k<2 || k>PILOT_SLOTS || mpp_script_denied(cue)) return 0;
    InterlockedIncrement64(&mpp_group_frames);return k;
}
/* Player 1's own deeds (a playtest report of 9 Dec, 0.26.4: player 1's pick-ups showed in player 2's ticker too).
 * X4 tells "the player" of what its ship collected through events posted on the universe's player, deferred,
 * with no event.object: CollectedWareEvent (a ware container, a lockbox's or a wreck's drop, inventory items, mined
 * material: CollectableWares::vfunc1069 0x3ce170, Asteroid::vfunc539 0x36e2a0), CollectedAmmoEvent (mines, missiles,
 * deployables: CollectableAmmo::vfunc1069 0x3cd040), CollectWareFailedEvent (no room: CollectableWares::vfunc1071
 * 0x3cec00) and PlayerCraftedAmmoEvent (Player::vfunc919 0x72de80). md/notifications.xml answers them with a ticker
 * line (DropCollected: the inventory item, ammo and materials notices, the rare item's sound;
 * CollectDropFailed_NoCargoStorage: the no-cargo-space notice). Slot k's (k >= 2) are posted on P_k inside its scope
 * (lockstep_pilot_collect.h, lockstep_pilot_death.h pvehk_did), delivered in its scope and forwarded: slot k's frame by
 * the scope rule below, shown on client k alone. Player 1's are delivered outside every scope and name no player, so
 * the frame was nobody's and its show_notification ran on every client: player 2 saw player 1's pick-ups in its own
 * ticker (a 0.26.4 game's log: no MPP_NOTICE row for DropCollected at player 1's collections, while player 2's notices of
 * the same session have theirs). Now a frame of a notice script nobody owns, outside every scope, while the event
 * order delivers one of these four events whose source is player 1's object (lockstep_event_order.h
 * event_order_now_source/_event), is slot 1's notice frame: shown on client 1 only, as player 2's are on client 2. The
 * same on every client (the delivery order and the slot table are). Not inside a forward of slot k's event (its frame
 * is slot k's). Part of native_gate_notices_per_player. Counted: deeds1= in the status. */
#define MPP_DEEDS1 4u
static const unsigned mpp_deed1_events[MPP_DEEDS1]={
    0x2baa230u,   /* U::CollectedWareEvent::vftable */
    0x2ba9d98u,   /* U::CollectedAmmoEvent::vftable (lockstep_pilot_death.h PVEHK_EVENT_AMMO) */
    0x2baa2d8u,   /* U::CollectWareFailedEvent::vftable */
    0x2baa348u};  /* U::PlayerCraftedAmmoEvent::vftable */
static volatile LONG64 mpp_notice_deeds1;
/* 1: the event order delivers player 1's own collect event now (outside a forward). */
static int mpp_deed1_now(void) {
    void *vt=NULL;
    if(!pslot_p1 || !event_order_now_event || event_order_now_source!=(void *)pslot_p1 || pvehk_forward_slot) return 0;
    if(!sample_read(event_order_now_event,&vt,8) || !vt) return 0;
    for(unsigned i=0;i<MPP_DEEDS1;i++) if(vt==(void *)X4P(mpp_deed1_events[i])) return 1;
    return 0;
}
static unsigned mpp_notice_slot(const unsigned char *cue) {
    const script_rng_frame *const f=script_rng_current;uint32_t kind=0;uint64_t id=0,param=0;uintptr_t vt=0;
    if(!f || f->source!=SR_CUE || !cue || !sample_read(cue,&vt,8) || vt!=(uintptr_t)(X4P(SCRIPT_RNG_CUE_VT))) return 0;
    const unsigned scope=pstk_scope_slot;
    const int named=sample_read(cue+MPP_EVENT_OBJECT_KIND,&kind,4) && kind==MPP_VALUE_COMPONENT && sample_read(cue+MPP_EVENT_OBJECT,&id,8) && id;
    uint32_t param_kind=0;
    const int by_param=sample_read(cue+MPP_EVENT_PARAM_KIND,&param_kind,4) && param_kind==MPP_VALUE_COMPONENT && sample_read(cue+MPP_EVENT_PARAM,&param,8) && param;
    const int deed1=scope<2 && mpp_notices_on && mpp_deed1_now();   /* player 1's own collect event (above) */
    if(!named && !by_param && !deed1 && (scope<2 || scope>PILOT_SLOTS)) return 0;
    if(!mpp_notices_on || !mpp_notice_script(cue)) return named && mpp_groups_on?mpp_group_slot(cue,id):0u;
    unsigned k=named?mpp_slot_by_id(id):0u;
    if(k==1 && pvehk_forward_slot>=2 && pstk_scope_slot==pvehk_forward_slot) {k=pvehk_forward_slot;InterlockedIncrement64(&mpp_notice_forwarded);}
    /* the event's object names nobody, its parameter a player's ship or player: X4's event_player_owned_attacked_object
     * (param: the attacker; live 3 Dec its frame named no player's ship as its object), player 1's outside every scope */
    if(!k && by_param && (k=mpp_slot_by_id(param))!=0) InterlockedIncrement64(&mpp_notice_param);
    if(!k && scope>=2 && scope<=PILOT_SLOTS) {k=scope;InterlockedIncrement64(&mpp_notice_scoped);}
    if(!k && deed1) {k=1u;InterlockedIncrement64(&mpp_notice_deeds1);}
    return k;
}
/* Rows: each notice frame (the tick, its slot, the open scope, the event's keyword, the cue's path), handed to the probe's
 * log by gate.mpp_notice_rows() (MPP_NOTICE rows; a ring, the oldest are lost past MPP_NOTICE_ROWS between two reads). */
#define MPP_NOTICE_ROWS 64u
static struct {uint64_t tick;unsigned slot,scope,keyword;char cue[56];} mpp_notice_rows[MPP_NOTICE_ROWS];
static unsigned mpp_notice_rows_written,mpp_notice_rows_read;
static void mpp_notice_row(const unsigned char *cue,unsigned k) {
    const unsigned at=mpp_notice_rows_written++%MPP_NOTICE_ROWS;uint32_t keyword=0;
    if(!cue || !sample_read(cue+0x18,&keyword,4)) keyword=0;
    mpp_notice_rows[at].tick=stats.issued;mpp_notice_rows[at].slot=k;mpp_notice_rows[at].scope=pstk_scope_slot;mpp_notice_rows[at].keyword=keyword;
    snprintf(mpp_notice_rows[at].cue,sizeof(mpp_notice_rows[at].cue),"%s",script_rng_current?script_rng_current->id.name:"-");
}
static int mpp_notice_rows_text(char *out,size_t capacity) {
    size_t n=0;out[0]=0;
    if(mpp_notice_rows_written-mpp_notice_rows_read>MPP_NOTICE_ROWS) mpp_notice_rows_read=mpp_notice_rows_written-MPP_NOTICE_ROWS;
    while(mpp_notice_rows_read!=mpp_notice_rows_written && n+160<capacity) {
        const unsigned at=mpp_notice_rows_read++%MPP_NOTICE_ROWS;
        const int w=snprintf(out+n,capacity-n,"MPP_NOTICE tick=%llu slot=%u scope=%u keyword=%x cue=%s\n",(unsigned long long)mpp_notice_rows[at].tick,
            mpp_notice_rows[at].slot,mpp_notice_rows[at].scope,mpp_notice_rows[at].keyword,mpp_notice_rows[at].cue[0]?mpp_notice_rows[at].cue:"-");
        if(w<=0 || (size_t)w>=capacity-n) break;
        n+=(size_t)w;
    }
    return (int)n;
}
static void mpp_notice_enter(unsigned k) {if(!mpp_notice_depth++) mpp_notice_open=k;InterlockedIncrement64(&mpp_notice_frames);}
static void mpp_notice_leave(void) {if(mpp_notice_depth && !--mpp_notice_depth) mpp_notice_open=0;}
/* A full table: the claims of cues that are gone leave it, the others keep their order (the same on every client: the cues
 * are the simulation's). Only with the engine's map at hand. Returns how many left. */
static unsigned mpp_once_count;   /* claims with MPP_SLOT_ONCE in the table */
static void mpp_once_recount(void) {mpp_once_count=0;for(unsigned i=0;i<mpp_count;i++) if(mpp_owners[i].slot&MPP_SLOT_ONCE) ++mpp_once_count;}
static unsigned mpp_prune(void) {
    unsigned kept=0;
    if(!uirep_fn.find) return 0;
    for(unsigned i=0;i<mpp_count;i++) if(uimis_cue(mpp_owners[i].cue)) mpp_owners[kept++]=mpp_owners[i];
    const unsigned gone=mpp_count-kept;
    mpp_count=kept;mpp_once_recount();InterlockedExchangeAdd64(&mpp_pruned,(LONG64)gone);return gone;
}
/* Slot k owns this cue from now on (a later claim by another slot takes it over). 1 claimed, 0 the table is full. k may
 * carry MPP_SLOT_ONCE (mpp_place_fired). */
static int mpp_claim_id(unsigned k,uint64_t cue_id) {
    for(unsigned i=0;i<mpp_count;i++) if(mpp_owners[i].cue==cue_id) {
        if(mpp_owners[i].slot&MPP_SLOT_ONCE) --mpp_once_count;
        if(k&MPP_SLOT_ONCE) ++mpp_once_count;
        mpp_owners[i].slot=k;InterlockedIncrement64(&mpp_claims);return 1;
    }
    if(mpp_count>=MPP_OWNERS && !mpp_prune()) {InterlockedIncrement64(&mpp_full);return 0;}
    mpp_owners[mpp_count].cue=cue_id;mpp_owners[mpp_count].slot=k;++mpp_count;InterlockedIncrement64(&mpp_claims);
    if(k&MPP_SLOT_ONCE) ++mpp_once_count;
    return 1;
}
/* A replayed accept: slot k claims the offer cue with this runtime ID. 1 claimed, 0 the cue is gone here (the same on every
 * client when the worlds agree) or the table is full. */
static int mpp_claim(unsigned k,uint64_t cue_id) {
    if(!mpp_armed || k<1 || k>PILOT_SLOTS) return 0;
    if(!uimis_cue(cue_id)) {InterlockedIncrement64(&mpp_claim_gone);return 0;}
    return mpp_claim_id(k,cue_id);
}
/* The claim of the cue `up` parents above this one. A continued game's owners: the saved table held a generated mission's
 * root (mpp_created_root), and Lua knows only the mission's or offer's own cue; the MD, which has the table, says how far
 * up it is. Claimed at the mission alone, the rest of its tree (a chain's next mission) would run as player 1's. */
static unsigned char *(*mpp_claim_cue)(uint64_t)=NULL;   /* tests */
static int mpp_claim_up(unsigned k,uint64_t cue_id,unsigned up) {
    if(!mpp_armed || k<1 || k>PILOT_SLOTS || up>=MPP_DEPTH) return 0;
    unsigned char *cue=mpp_claim_cue?mpp_claim_cue(cue_id):(unsigned char*)uimis_cue(cue_id);
    for(unsigned i=0;cue && i<up;i++) {
        unsigned char *parent=NULL;uintptr_t vt=0;
        if(!sample_read(cue+MPP_CUE_PARENT,&parent,8) || !parent || !sample_read(parent,&vt,8) || vt!=(uintptr_t)(X4P(SCRIPT_RNG_CUE_VT))) parent=NULL;
        cue=parent;
    }
    uint64_t id=0;
    if(!cue || !sample_read(cue+MPP_CUE_ID,&id,8) || !id) {InterlockedIncrement64(&mpp_claim_gone);return 0;}
    return mpp_claim_id(k,id);
}
/* ---- a place event's first player (lockstep_pilot_death.h pvehk_place) ----
 * The scripts nobody owns hear slot k's sector, zone and cluster changes inside slot k's scope. What such an event starts
 * is slot k's, as player 1's would be in a game of one:
 *   - the cue's own frame for that event is a frame of slot k's (mpp_frame_enter: scope and owner, so what it shows and
 *     says is client k's: lockstep_md_presentation.h, lockstep_md_media.h, lockstep_speech_local.h), and a root
 *     instance made in it is slot k's (mpp_created_root: an owned frame is on the stack);
 *   - a static cue nobody owned that the event made fire (waiting before the call, active or complete after it) is
 *     claimed for slot k with MPP_SLOT_ONCE, so its sub-cues follow slot k in their later frames: the approach a
 *     script checks with its timer, the cutscene and the lines it then starts (md/story_terran_prelude.xml: the Teladi
 *     scene after a player enters the Asteroid Belt). A one-time scene of the world is the first player's; the others
 *     do not get it again, as they would not in a game of one. The claim goes when that cue waits again (its script
 *     reset it: mpp_once_check), so a cue that the world arms again hears every player again.
 * Scripts that keep one 'player space' or per-client state are not handed a place event (mpp_place_denied): the generic
 * missions manager (its offers per slot are the 'offers' rule above; an offer's RemoveDueToDistance would drop player
 * 1's offers by player k's position), the client's own guidance (Guidance, local), and the two managers of one player
 * space (NPC_Instantiation, Signal_Leaks: player k's sector change would take player 1's sector's objects away).
 * Status place=frames/claims/released/denied (mpp_status). */
#define MPP_CUE_STATE 0x180u   /* JOIN_CUE_STATE: 1 waiting, 2 active, 3 complete */
#define MPP_STATE_WAITING 1u
#define MPP_STATE_ACTIVE 2u
#define MPP_STATE_COMPLETE 3u
static unsigned mpp_place_slot;              /* the slot whose place event the forward hands to mpp_place_cue now, else 0 */
static const unsigned char *mpp_place_cue;
static volatile LONG64 mpp_place_frames,mpp_place_claims,mpp_place_released,mpp_place_denials;
static uint32_t mpp_cue_state(const unsigned char *cue) {uint32_t s=0;return cue && sample_read(cue+MPP_CUE_STATE,&s,4)?s:0xffffffffu;}
static int mpp_is_cue(const unsigned char *cue) {uintptr_t vt=0;return cue && sample_read(cue,&vt,8) && vt==(uintptr_t)(X4P(SCRIPT_RNG_CUE_VT));}
/* An MD cue that is a static cue (its definition is itself): its runtime ID, else 0. */
static uint64_t mpp_static_id(const unsigned char *cue) {
    uintptr_t vt=0,def=0;uint64_t id=0;
    if(!cue || !sample_read(cue,&vt,8) || vt!=(uintptr_t)(X4P(SCRIPT_RNG_CUE_VT)) || !sample_read(cue+CUE_PATH_DEF,&def,8) ||
       def!=(uintptr_t)cue || !sample_read(cue+MPP_CUE_ID,&id,8)) return 0;
    return id;
}
/* The forward's call of one cue begins (k, cue) and ends (0, NULL). */
static void mpp_place_call(unsigned k,const unsigned char *cue) {mpp_place_slot=cue && k>=2 && k<=PILOT_SLOTS?k:0;mpp_place_cue=mpp_place_slot?cue:NULL;}
/* After the call: a static cue nobody owned that the event made fire is slot k's until it waits again. */
static void mpp_place_fired(unsigned k,const unsigned char *cue,uint32_t before) {
    if(!mpp_armed || k<2 || k>PILOT_SLOTS || before!=MPP_STATE_WAITING) return;
    const uint32_t after=mpp_cue_state(cue);
    if(after!=MPP_STATE_ACTIVE && after!=MPP_STATE_COMPLETE) return;
    const uint64_t id=mpp_static_id(cue);
    if(!id || mpp_slot_of(cue)) return;
    if(mpp_claim_id(k|MPP_SLOT_ONCE,id)) InterlockedIncrement64(&mpp_place_claims);
}
/* A frame of a static cue claimed so, while it waits again: the claim goes (the same frame on every client). */
static void mpp_once_check(const unsigned char *cue) {
    if(!mpp_once_count || mpp_cue_state(cue)!=MPP_STATE_WAITING) return;
    const uint64_t id=mpp_static_id(cue);
    if(!id) return;
    for(unsigned i=0;i<mpp_count;i++) if(mpp_owners[i].cue==id) {
        if(!(mpp_owners[i].slot&MPP_SLOT_ONCE)) return;
        memmove(mpp_owners+i,mpp_owners+i+1,(size_t)(mpp_count-i-1)*sizeof(*mpp_owners));--mpp_count;
        if(mpp_once_count) --mpp_once_count;
        InterlockedIncrement64(&mpp_place_released);return;
    }
}
#define MPP_PLACE_DENIED_SCRIPTS 4u
static const char *const mpp_place_denied_script[MPP_PLACE_DENIED_SCRIPTS]={"GenericMissions","Guidance","NPC_Instantiation","Signal_Leaks"};
static const char *const mpp_place_denied_cue="RemoveDueToDistance";   /* md.GenericMissions.OfferOnObject's, copied into each mission's script */
static uintptr_t mpp_place_scripts_denied[MPP_PLACE_DENIED_SCRIPTS],mpp_place_scripts_allowed[64];
/* 1: a cue of the scripts above, or the cue named above (not counted: the chains of the other events ask too,
 * lockstep_pilot_death.h pvehk_forward_from). */
static int mpp_script_denied(const unsigned char *cue) {
    uintptr_t def=0,script=0;char name[CUE_PATH_NAME_MAX];uint64_t size=0;int n;
    if(!cue) return 0;
    if(!sample_read(cue+CUE_PATH_DEF,&def,8) || !def) def=(uintptr_t)cue;
    if(sample_read((const void *)(def+CUE_PATH_SCRIPT),&script,8) && script) {
        for(unsigned i=0;i<MPP_PLACE_DENIED_SCRIPTS;i++) if(mpp_place_scripts_denied[i]==script) return 1;
        const unsigned seen=(unsigned)((script>>4)%64u);
        if(mpp_place_scripts_allowed[seen]!=script && (n=cue_string_with(read_local,script+CUE_PATH_SCRIPT_NAME,name,sizeof(name),&size))>0) {
            for(unsigned i=0;i<MPP_PLACE_DENIED_SCRIPTS;i++)
                if((size_t)n==strlen(mpp_place_denied_script[i]) && !memcmp(name,mpp_place_denied_script[i],(size_t)n)) {
                    mpp_place_scripts_denied[i]=script;return 1;
                }
            mpp_place_scripts_allowed[seen]=script;
        }
    }
    n=cue_string_with(read_local,def+CUE_PATH_NAME,name,sizeof(name),&size);
    return n>0 && (size_t)n==strlen(mpp_place_denied_cue) && !memcmp(name,mpp_place_denied_cue,(size_t)n);
}
/* 1: the forward does not hand a place event to this cue (its script or its own name above); counted. */
static int mpp_place_denied(const unsigned char *cue) {
    if(!mpp_script_denied(cue)) return 0;
    InterlockedIncrement64(&mpp_place_denials);return 1;
}
/* ---- player 1's own place events, and what a place event starts (place trees) ----
 * Player 1's sector, zone and cluster changes are X4's own posts on player 1's object (lockstep_pilot_death.h
 * pvehk_place_post: the same eight sites, the source player 1, outside every scope: pvehk_place1_open while X4's post
 * runs). They reached the scripts nobody owns directly, so nothing they started was anybody's: a world story's scene
 * shown to every player (live, 3 Dec, 0.25.1: md.Story_Hyperion's sighting starts at player 1's sector change,
 * Hyperion_Sighting_Triggers, and its ShowNoise call, the Cryptid Huntress' lines and the full-screen
 * 'OrbitIndefinitelySlower' scene were presented on player 2's client too: MD_FULLSCREEN seen=3 owned=0). Now, as a
 * forwarded place event of slot k is slot k's:
 *   - a frame of a cue nobody owns that X4's delivery of player 1's place event runs (outside every scope, not a denied
 *     script: mpp_place_denied) is slot 1's (owned, no scope), the root of a place tree of slot 1. The forwarded place
 *     frame of slot k (mpp_place_call) is the root of slot k's tree.
 *   - inside a place tree (its root and every frame it starts on the MD stack: an instant signal's, a sub-cue's waiting
 *     check), a STATIC cue nobody owns that fires (waiting when its frame starts, active or complete when it ends) is
 *     claimed for the tree's slot with MPP_SLOT_ONCE, as mpp_place_fired claims the forwarded cue itself. The sighting's
 *     trigger fires its sibling Hyperion_Sighting_Start with signal_cue_instantly; claimed so, the sub-cues that show
 *     the call and the scene later (their own frames, after the accept) are that player's by their parent. The claim
 *     goes when the cue waits again (mpp_once_check), as every first player's claim.
 * Only frames during a place delivery are touched; the same on every client (the posts and the cue states are the
 * simulation's). Status placetree=p1frames/watched/claims/full. */
#define MPP_TREE_WATCH 32u
static unsigned mpp_tree_slot,mpp_tree_roots;   /* the open place tree's slot and its root frames on the stack */
static struct {const unsigned char *cue;uint64_t id;unsigned slot,shown;} mpp_tree_watch[MPP_TREE_WATCH];
static unsigned mpp_tree_top;
/* The scene of a shared step a player reached (7 Dec, r4c on the user's save): player 2's arrival at the Boron prelude's
 * gate (md/lib_generic.xml's patch, md/x4lan_approach_p<k>.xml) fired Prelude_Boron_DND inside slot 2's approach tree,
 * which claimed it for slot 2; its check then signalled Prelude_Boron_Cutscene with signal_cue: a frame of its own after the
 * tree, nobody's, and its full-screen cutscene was everybody's (player 1, far off, saw player 2's scene for 170 s). Now a
 * claim an approach tree makes (a tree script of a first player, gate.mpp_first(name, k, 1)) marks its script as shown to
 * slot k: a frame of that script nobody owns, outside every scope, shows and says what slot k's own frames do
 * (mpp_show_slot, the speech owner) while that claim stands. The frame runs as it did (no scope, the canonical player):
 * only what it presents is slot k's. A cutscene stays in X4's cutscene list on every client, so every client's save waits
 * for it as before (X4's reason 9). Every client alike: the claims are the simulation's. Status shownscripts=records/frames. */
#define MPP_SHOWN 8u
static struct {uintptr_t script;uint64_t id;unsigned slot;} mpp_shown[MPP_SHOWN];
static unsigned mpp_shown_count,mpp_tree_first;   /* the records; the open tree is an approach tree */
static unsigned mpp_shown_slot,mpp_shown_depth;   /* the slot the nobody's frames on the stack show for, and how many */
static volatile LONG64 mpp_shown_frames;
static uintptr_t mpp_cue_script(const unsigned char *cue) {
    uintptr_t def=0,script=0;
    if(!cue) return 0;
    if(!sample_read(cue+CUE_PATH_DEF,&def,8) || !def) def=(uintptr_t)cue;
    return sample_read((const void *)(def+CUE_PATH_SCRIPT),&script,8)?script:0;
}
static void mpp_shown_add(const unsigned char *cue,uint64_t id,unsigned slot) {
    const uintptr_t script=mpp_cue_script(cue);unsigned i=0;
    if(!script || slot<1 || slot>PILOT_SLOTS) return;
    while(i<mpp_shown_count && mpp_shown[i].script!=script) ++i;
    if(i==mpp_shown_count) {
        if(mpp_shown_count==MPP_SHOWN) {memmove(mpp_shown,mpp_shown+1,(MPP_SHOWN-1)*sizeof(*mpp_shown));i=MPP_SHOWN-1;}   /* the oldest goes */
        else ++mpp_shown_count;
    }
    mpp_shown[i].script=script;mpp_shown[i].id=id;mpp_shown[i].slot=slot;
}
/* The slot a frame of this cue's script shows for, 0 none; a record whose claim went goes with it. */
static unsigned mpp_shown_of(const unsigned char *cue) {
    const uintptr_t script=mpp_shown_count?mpp_cue_script(cue):0;
    if(!script) return 0;
    for(unsigned i=0;i<mpp_shown_count;i++) if(mpp_shown[i].script==script) {
        if(mpp_owner_of(mpp_shown[i].id)==mpp_shown[i].slot) return mpp_shown[i].slot;
        memmove(mpp_shown+i,mpp_shown+i+1,(size_t)(mpp_shown_count-i-1)*sizeof(*mpp_shown));--mpp_shown_count;return 0;
    }
    return 0;
}
static volatile LONG64 mpp_place1_frames,mpp_tree_watched,mpp_tree_claims,mpp_tree_full,mpp_first_tree_frames;
/* A frame of the open tree begins: a static cue nobody owns that waits is watched. 1 watched (mpp_tree_leave_watch after). */
static int mpp_tree_enter_watch(const unsigned char *cue) {
    if(!mpp_tree_slot || mpp_cue_state(cue)!=MPP_STATE_WAITING) return 0;
    const uint64_t id=mpp_static_id(cue);
    if(!id || mpp_slot_of(cue)) return 0;
    if(mpp_tree_top>=MPP_TREE_WATCH) {InterlockedIncrement64(&mpp_tree_full);return 0;}
    mpp_tree_watch[mpp_tree_top].cue=cue;mpp_tree_watch[mpp_tree_top].id=id;mpp_tree_watch[mpp_tree_top].slot=mpp_tree_slot;
    mpp_tree_watch[mpp_tree_top].shown=mpp_tree_first;++mpp_tree_top;
    InterlockedIncrement64(&mpp_tree_watched);return 1;
}
/* ...and ends: fired and still nobody's, it is the tree's slot's until it waits again. */
static void mpp_tree_leave_watch(void) {
    if(!mpp_tree_top) return;
    --mpp_tree_top;
    const unsigned char *const cue=mpp_tree_watch[mpp_tree_top].cue;const uint32_t after=mpp_cue_state(cue);
    if((after!=MPP_STATE_ACTIVE && after!=MPP_STATE_COMPLETE) || mpp_static_id(cue)!=mpp_tree_watch[mpp_tree_top].id || mpp_slot_of(cue)) return;
    if(!mpp_claim_id(mpp_tree_watch[mpp_tree_top].slot|MPP_SLOT_ONCE,mpp_tree_watch[mpp_tree_top].id)) return;
    InterlockedIncrement64(&mpp_tree_claims);
    if(mpp_tree_watch[mpp_tree_top].shown) mpp_shown_add(cue,mpp_tree_watch[mpp_tree_top].id,mpp_tree_watch[mpp_tree_top].slot);
}
/* ---- new root instances follow their slot ---- */
/* MD::Cue's instance constructor 0x1111a40 (this, the static cue, the parent instance) has four callers; two pass no
 * parent and append the result to the static cue's +0x1a8 list: they make ROOT instances (0x111c472 in Cue_CheckConditions
 * 0x111c290, the instantiating check; 0x111cc68 its second form). Both calls go through mpp_create_hook (a jump stub on a
 * page of our own near the image; the thunk page is full). A frame's cue is the static cue while its conditions pass and its
 * actions run, so the frame rule never sees the instance being made: the constructor does. */
#define MPP_CREATE 0x1111a40u
#define MPP_CREATE_SITES 2u
static const uint32_t mpp_create_site[MPP_CREATE_SITES]={0x111c472u,0x111cc68u};
typedef void *(*mpp_create_fn)(void *self,void *model,void *parent);
static unsigned char *mpp_page;
static unsigned char mpp_site_original[MPP_CREATE_SITES][5],mpp_site_patched[MPP_CREATE_SITES][5];
static int mpp_site_installed[MPP_CREATE_SITES],mpp_hook_restored;
static const char *mpp_hook_why="-";
/* A root instance was made: while slot k's own work is running in its scope (its offers' generation, or a frame of a cue
 * it owns further up the MD stack), the new instance is slot k's. That is how a generation's selection cue, the generic
 * mission it instantiates in a later frame and an accepted mission's helper cues follow their slot. */
/* ---- the mission a replayed call starts through a world event is the caller's ----
 * Some of the player's own UI calls make X4 post a world event, and a script nobody owns makes the mission from it: the
 * map's boarding (CreateBoardingOperation, UI build family, run outside every slot scope in coop) posts the boarding
 * operation's created event, md Boarding's static cue OperationCreated makes a root instance in its own frame (nobody's:
 * no slot scope, no owned frame, no player's ship as the event's object), and when the operation starts that instance makes
 * the "boarding operation" mission for faction.player, which X4 makes the active mission at once. Live (two-player game
 * of 9 Dec, 0.26.5-pre1, the host's log): player 2 started a boarding; the instance was nobody's, so its mission was listed
 * on both clients and, made in an unscoped frame, became slot 1's simulation active mission (a1= moved to it,
 * active_refused 0): player 1's active mission was replaced by player 2's and player 1 had to set its own again.
 * The rule: slot k's replayed call of such a kind (mpp_expect_push, before the call: the event may be delivered inside
 * it) expects the next root instance that a frame of the named static cue makes; that instance is slot k's from its
 * construction (mpp_created_root), so its frames run in slot k's scope and on slot k's active mission, as player 1's
 * own run on player 1's: player k's mission is player k's active mission on client k alone and is listed for player k
 * alone; nobody else's active mission moves. Slot 1 expects too (its mission is then player 1's, not everybody's). A call
 * that made nothing drops what it expected (mpp_expect_cancel). The expectations are a FIFO in replay order, the same
 * on every client (the calls and the frames are the simulation's). Boarding operations are made by the map's boarding
 * alone in a normal game (the only script that makes one is the showcase script), so no other operation takes an
 * expectation; one that nobody expected stays nobody's as before. Not in the join state: the event is delivered in the
 * tick of the call. Status expect=pushed/claimed/dropped/pending. */
#define MPP_EXPECT_MAX 8u
static const char mpp_expect_cue[]="Boarding.OperationCreated";
static struct {unsigned slot;uint64_t seq;} mpp_expect[MPP_EXPECT_MAX];
static unsigned mpp_expect_count;
static uint64_t mpp_expect_seq;
static volatile LONG64 mpp_expect_pushed,mpp_expect_claimed,mpp_expect_dropped;
/* Slot k's replayed call of this name is about to run: its token (0 = nothing expected: another call, not armed, full). */
static uint64_t mpp_expect_push(unsigned k,const char *call) {
    if(!mpp_armed || k<1 || k>PILOT_SLOTS || !call || strcmp(call,"CreateBoardingOperation")) return 0;
    if(mpp_expect_count>=MPP_EXPECT_MAX) {InterlockedIncrement64(&mpp_expect_dropped);return 0;}
    mpp_expect[mpp_expect_count].slot=k;mpp_expect[mpp_expect_count].seq=++mpp_expect_seq;++mpp_expect_count;
    InterlockedIncrement64(&mpp_expect_pushed);return mpp_expect_seq;
}
/* ...and made nothing (it answered false, or faulted): its expectation goes if no frame took it. */
static void mpp_expect_cancel(uint64_t token) {
    for(unsigned i=0;token && i<mpp_expect_count;i++) if(mpp_expect[i].seq==token) {
        memmove(mpp_expect+i,mpp_expect+i+1,(size_t)(mpp_expect_count-i-1)*sizeof(*mpp_expect));--mpp_expect_count;
        InterlockedIncrement64(&mpp_expect_dropped);return;
    }
}
/* The slot whose expectation the root instance made now answers (the oldest, taken), 0 none: the frame is the named
 * static cue's (the script RNG's MD frame identity). */
static unsigned mpp_expect_take(void) {
    const script_rng_frame *const f=script_rng_current;
    if(!mpp_expect_count || !f || f->id.kind!=SCRIPT_RNG_MD || strcmp(f->id.name,mpp_expect_cue)) return 0;
    const unsigned k=mpp_expect[0].slot;
    memmove(mpp_expect,mpp_expect+1,(size_t)(mpp_expect_count-1)*sizeof(*mpp_expect));--mpp_expect_count;
    return k;
}
static void mpp_created_root(const unsigned char *made) {
    const unsigned scope=pstk_scope_slot;uint64_t id=0;
    if(!mpp_armed || !made || GetCurrentThreadId()!=ui_thread) return;
    {   const unsigned expected=mpp_expect_take();   /* a replayed call's world event (above) */
        if(expected) {
            if(!mpp_slot_of(made) && read_local(made+MPP_CUE_ID,&id,8) && id && !mpp_owner_of(id) && mpp_claim_id(expected,id))
                InterlockedIncrement64(&mpp_expect_claimed);
            return;
        }
    }
    /* slot 1's own work: a frame of a cue slot 1 owns (a notice of its ship among them), outside every scope */
    const unsigned k=scope?scope:(mpp_notices_on || mpp_gen1_depth) && mpp_depth1?1u:0u;
    if(k<1 || k>PILOT_SLOTS || (k>=2 && !(mpp_generating==k || mpp_depth))) return;
    InterlockedIncrement64(&mpp_created);
    if(mpp_slot_of(made)==k) return;   /* already slot k's through its parents (an instantiating sub-cue of an owned tree) */
    if(read_local(made+MPP_CUE_ID,&id,8) && id && !mpp_owner_of(id) && mpp_claim_id(k,id)) {
        InterlockedIncrement64(&mpp_generated);
        if(mpp_notice_depth && mpp_notice_open==k) InterlockedIncrement64(&mpp_notice_claims);
        if(k==1 && mpp_gen1_depth) InterlockedIncrement64(&mpp_gen1_claims);
    }
}
static __attribute__((noinline)) void *mpp_create_hook(void *self,void *model,void *parent) {
    void *made=((mpp_create_fn)(X4P(MPP_CREATE)))(self,model,parent);
    if(!parent) mpp_created_root(made);
    return made;
}
/* ---- the MD scheduler's own calls ----
 * MDScheduler_Update 0x1121f80 takes its due entries by kind: 1 the timed check of a cue (Cue_CheckConditions, a frame
 * of the script RNG's and so of an owner's scope already), 2 a cue's DELAYED ACTIONS (Cue_RunActions 0x111c5f0 at
 * 0x112207e), 3 a pending state (Cue_ApplyPendingState 0x111e0a0 at 0x1122071), 4 a forced cue (Cue_Force 0x111cbe0 at
 * 0x1122064), 5 a delayed signal (its listeners' checks are frames again). Kinds 2 to 4 were no frame of anybody: the
 * actions behind a <delay> of slot k's mission ran outside every scope, as player 1 (the mission type tests of 16 Nov:
 * the step five seconds after slot 2's accept gave its items to player 1 and measured from player 1's ship; slot 2 timed
 * out in every library), and a cue that such a call completed registered its children's player listeners on player 1.
 * The three go through mpp_frame_enter / mpp_frame_leave like every other frame of that cue.
 * How: kinds 3 and 4 by re-pointing their calls. Kind 2's call lies in the 16-byte block that the timed-check module
 * (lockstep_script_rng_md.h) exchanges for kind 1's call, so its bytes stay X4's: the branch that leads to it
 * (0x1122037 `je kind 2; sub ecx,1`, five bytes) jumps to a stub on mpp_page that runs the hook for kind 2 and does
 * the same `sub ecx,1` for the others before it goes back. Several modules pin the whole scheduler routine before they
 * arm, the timed-check module among them, so these three go in AFTER them: gate.mpp_sched(), which the probe calls
 * once the MD modules are armed (plain writes on the frame thread, MD's own, like the constructor's two calls).
 * Pinned (the dispatch block up to kind 1's call); a build that differs keeps X4's calls.
 * Status sched=installed/actions/states/forced. */
#define MPP_SCHED_SITES 3u
#define MPP_SCHED_BLOCK 0x1122020u
#define MPP_SCHED_BLOCK_SIZE 0x68u
#define MPP_SCHED_BLOCK_SHA "945b45bf7410124607adef410af9843aea1ac1893d60ab6b82b52603f549ead0"
#define MPP_SCHED_STUBS 64u    /* on mpp_page, after the constructor's stub: kind 2's 64 bytes, then 32 for each call */
#define MPP_SCHED_BRANCH 0x1122037u   /* je 0x112207b; sub ecx,1 */
#define MPP_SCHED_BRANCH_BACK 0x112203cu
#define MPP_SCHED_LOOP 0x1121fd3u     /* where every kind's case jumps when it is done */
#define MPP_SCHED_ACTIONS 0x111c5f0u  /* MD::Cue_RunActions(cue) */
static const struct {uint32_t site,target;} mpp_sched_site[MPP_SCHED_SITES]={{MPP_SCHED_BRANCH,0},{0x1122071u,0x111e0a0u},{0x1122064u,0x111cbe0u}};
static const unsigned char mpp_sched_branch[5]={0x74,0x42,0x83,0xe9,0x01};
static unsigned char mpp_sched_original[MPP_SCHED_SITES][5],mpp_sched_patched[MPP_SCHED_SITES][5];
static int mpp_sched_installed[MPP_SCHED_SITES];
static volatile LONG64 mpp_sched_calls[MPP_SCHED_SITES];
static void mpp_sched_run(unsigned i,void *cue) {
    InterlockedIncrement64(&mpp_sched_calls[i]);
    const unsigned code=mpp_frame_enter(cue);
    ((void(*)(void*))(X4P((i?mpp_sched_site[i].target:MPP_SCHED_ACTIONS))))(cue);
    mpp_frame_leave(code);   /* the cue may be gone by now: the code alone says what to leave */
}
static __attribute__((noinline)) void mpp_sched_actions(void *cue) {mpp_sched_run(0,cue);}
static __attribute__((noinline)) void mpp_sched_state(void *cue) {mpp_sched_run(1,cue);}
static __attribute__((noinline)) void mpp_sched_force(void *cue) {mpp_sched_run(2,cue);}
/* The dispatch block as X4 has it, the branch, and each call as `mov rcx,rsi; call <its routine>`. */
static int mpp_sched_pins(void) {
    static const unsigned char cue_arg[3]={0x48,0x8b,0xce};
    if(!hash_ok(X4P(MPP_SCHED_BLOCK),MPP_SCHED_BLOCK_SIZE,MPP_SCHED_BLOCK_SHA) || memcmp(X4P(MPP_SCHED_BRANCH),mpp_sched_branch,5)) return 0;
    for(unsigned i=1;i<MPP_SCHED_SITES;i++) {
        unsigned char bytes[5],before[3];int32_t rel;
        if(!read_local(X4P(mpp_sched_site[i].site),bytes,5) || bytes[0]!=0xe8 || !read_local(X4P(mpp_sched_site[i].site)-3,before,3) ||
           memcmp(before,cue_arg,3)) return 0;
        memcpy(&rel,bytes+1,4);
        if(X4REL(mpp_sched_site[i].site+5u,rel)!=mpp_sched_site[i].target) return 0;
    }
    return 1;
}
static int mpp_write5(unsigned char *at,const unsigned char *bytes) {
    DWORD old,ignored;
    if(!VirtualProtect(at,5,PAGE_EXECUTE_READWRITE,&old)) return 0;
    memcpy(at,bytes,5);VirtualProtect(at,5,old,&ignored);FlushInstructionCache(GetCurrentProcess(),at,5);return 1;
}
static void mpp_sched_uninstall(void) {
    for(unsigned i=0;i<MPP_SCHED_SITES;i++)
        if(mpp_sched_installed[i] && !memcmp(X4P(mpp_sched_site[i].site),mpp_sched_patched[i],5) &&
           mpp_write5(X4P(mpp_sched_site[i].site),mpp_sched_original[i])) mpp_sched_installed[i]=0;
}
/* Kind 2's stub: jne +29; mov rcx,rsi; mov rax,<hook>; call rax; jmp [loop]; (+31) sub ecx,1; jmp [back]. */
static void mpp_sched_branch_stub(unsigned char *at) {
    const void *hook=(void*)mpp_sched_actions;
    at[0]=0x75;at[1]=0x1d;
    at[2]=0x48;at[3]=0x8b;at[4]=0xce;
    at[5]=0x48;at[6]=0xb8;memcpy(at+7,&hook,8);
    at[15]=0xff;at[16]=0xd0;
    pview_abs_jump(at+17,X4P(MPP_SCHED_LOOP));
    at[31]=0x83;at[32]=0xe9;at[33]=0x01;
    pview_abs_jump(at+34,X4P(MPP_SCHED_BRANCH_BACK));
}
/* Kind 2's stub calls in the scheduler's frame (jumped to from the branch, no stack moved): its unwind entry; the other two
 * stubs only jump (lockstep_unwind.h). */
static int mpp_sched_unwind(void) {return unwind_stub_add("mission_owners schedule",mpp_page+MPP_SCHED_STUBS,64,MPP_SCHED_BRANCH,NULL,0)!=NULL;}
/* gate.mpp_sched(): after the MD modules armed. All three or none; the number that is in. */
static int mpp_sched_arm(void) {
    DWORD old,ignored;
    if(mpp_sched_installed[0]) return (int)MPP_SCHED_SITES;
    if(!mpp_armed || !mpp_page || GetCurrentThreadId()!=ui_thread || !mpp_sched_pins()) return 0;
    if(!VirtualProtect(mpp_page,PVIEW_PAGE,PAGE_READWRITE,&old)) return 0;
    memset(mpp_page+MPP_SCHED_STUBS,0xcc,64+32*2);
    mpp_sched_branch_stub(mpp_page+MPP_SCHED_STUBS);
    pview_abs_jump(mpp_page+MPP_SCHED_STUBS+64,(void*)mpp_sched_state);pview_abs_jump(mpp_page+MPP_SCHED_STUBS+96,(void*)mpp_sched_force);
    if(!VirtualProtect(mpp_page,PVIEW_PAGE,PAGE_EXECUTE_READ,&ignored)) return 0;
    FlushInstructionCache(GetCurrentProcess(),mpp_page,PVIEW_PAGE);
    if(!mpp_sched_unwind()) return 0;
    for(unsigned i=0;i<MPP_SCHED_SITES;i++) {
        const unsigned char *stub=mpp_page+MPP_SCHED_STUBS+(i?32u+32u*i:0u);
        const int32_t rel=(int32_t)((intptr_t)stub-(intptr_t)(X4P(mpp_sched_site[i].site)+5));
        memcpy(mpp_sched_original[i],X4P(mpp_sched_site[i].site),5);
        mpp_sched_patched[i][0]=i?0xe8:0xe9;memcpy(mpp_sched_patched[i]+1,&rel,4);
    }
    for(unsigned i=0;i<MPP_SCHED_SITES;i++) {
        if(!mpp_write5(X4P(mpp_sched_site[i].site),mpp_sched_patched[i])) {mpp_sched_uninstall();return 0;}
        mpp_sched_installed[i]=1;
    }
    return (int)MPP_SCHED_SITES;
}
/* The constructor's head (its ID comes from 0xcaab00, called at +0x65) and the two calls with no parent (xor r8d,r8d). */
static int mpp_create_pins(void) {
    static const unsigned char no_parent[3]={0x45,0x33,0xc0};
    if(!hash_ok(X4P(MPP_CREATE),101,"e8b5c180ed3f9f257feac249d4a982a0405f5ccdaca35a1fe66d986254d2bb6d")) return 0;
    for(unsigned i=0;i<MPP_CREATE_SITES;i++) {
        unsigned char bytes[5],before[9];int32_t rel;
        if(!read_local(X4P(mpp_create_site[i]),bytes,5) || bytes[0]!=0xe8 || !read_local(X4P(mpp_create_site[i])-9,before,9) ||
           memcmp(before,no_parent,3)) return 0;
        memcpy(&rel,bytes+1,4);
        if(X4REL(mpp_create_site[i]+5u,rel)!=MPP_CREATE) return 0;
    }
    return 1;
}
static int mpp_site_write(unsigned i,const unsigned char *bytes) {
    unsigned char *at=X4P(mpp_create_site[i]);DWORD old,ignored;
    if(!VirtualProtect(at,5,PAGE_EXECUTE_READWRITE,&old)) return 0;
    memcpy(at,bytes,5);VirtualProtect(at,5,old,&ignored);FlushInstructionCache(GetCurrentProcess(),at,5);return 1;
}
static int mpp_hook_uninstall(void) {
    int ok=1;
    for(unsigned i=0;i<MPP_CREATE_SITES;i++) if(mpp_site_installed[i]) {
        if(!memcmp(X4P(mpp_create_site[i]),mpp_site_patched[i],5) && mpp_site_write(i,mpp_site_original[i])) mpp_site_installed[i]=0;else ok=0;
    }
    return ok;
}
/* On the frame thread at the arming (MD runs on this thread: no call is inside the two sites now). */
static int mpp_hook_install(void) {
    DWORD old,ignored;
    if(mpp_site_installed[0] && mpp_site_installed[1]) return 1;
    if(GetCurrentThreadId()!=ui_thread) {mpp_hook_why="thread";return 0;}
    if(!mpp_create_pins()) {mpp_hook_why="pins";return 0;}
    if(!mpp_page) {
        const uintptr_t at=(uintptr_t)(X4P(MPP_CREATE))&~(uintptr_t)65535;
        for(uintptr_t distance=65536;distance<0x70000000 && !mpp_page;distance+=65536)
            for(int sign=-1;sign<=1 && !mpp_page;sign+=2) {
                unsigned char *p=VirtualAlloc((void*)(sign<0?at-distance:at+distance),PVIEW_PAGE,MEM_RESERVE|MEM_COMMIT,PAGE_READWRITE);
                if(!p) continue;
                const intptr_t d=(intptr_t)p-(intptr_t)(X4P(MPP_CREATE));
                if(d>INT32_MIN+0x1000000 && d<INT32_MAX-0x1000000) mpp_page=p;else VirtualFree(p,0,MEM_RELEASE);
            }
        if(!mpp_page) {mpp_hook_why="page";return 0;}
    }
    if(!VirtualProtect(mpp_page,PVIEW_PAGE,PAGE_READWRITE,&old)) {mpp_hook_why="page_protect";return 0;}
    memset(mpp_page,0xcc,64);pview_abs_jump(mpp_page,(void*)mpp_create_hook);
    if(!VirtualProtect(mpp_page,PVIEW_PAGE,PAGE_EXECUTE_READ,&ignored)) {mpp_hook_why="page_protect";return 0;}
    FlushInstructionCache(GetCurrentProcess(),mpp_page,PVIEW_PAGE);
    for(unsigned i=0;i<MPP_CREATE_SITES;i++) {
        const int32_t rel=(int32_t)((intptr_t)mpp_page-(intptr_t)(X4P(mpp_create_site[i])+5));
        memcpy(mpp_site_original[i],X4P(mpp_create_site[i]),5);
        mpp_site_patched[i][0]=0xe8;memcpy(mpp_site_patched[i]+1,&rel,4);
    }
    for(unsigned i=0;i<MPP_CREATE_SITES;i++) {
        if(!mpp_site_write(i,mpp_site_patched[i])) {mpp_hook_uninstall();mpp_hook_why="site_write";return 0;}
        mpp_site_installed[i]=1;
    }
    return 1;
}
static int amw_install(void);static void amw_restore(void);static int amw_status(char *out,size_t cap);   /* lockstep_mission_waypoint.h */
static int ofd_install(void);static void ofd_restore(void);static int ofd_status(char *out,size_t cap);   /* lockstep_offer_discovery.h */
/* The session's end (uirep_restore): the two calls go back; the table stays for the last status row. */
static void mpp_restore_hook(void) {
    if(!mpp_armed) return;
    mpp_sched_uninstall();
    amw_restore();
    ofd_restore();
    mpp_hook_restored=mpp_hook_uninstall();mpp_generating=0;mpp_depth=0;mpp_depth1=0;mpp_gen1_depth=0;
}
/* gate.mpp_generate(k): slot k's generic offers are generated until gate.mpp_generate(0); only inside slot k's call scope. */
static int mpp_generate(unsigned k) {
    if(!k) {mpp_generating=0;return 1;}
    if(!mpp_armed || k<2 || k>PILOT_SLOTS || pstk_scope_slot!=k) return 0;
    mpp_generating=k;InterlockedIncrement64(&mpp_generations);return 1;
}
/* ---- the mission's faction (C3) ---- */
static void *uitrade_slot_faction(unsigned slot);static void *volatile *uitrade_player_faction(void);   /* lockstep_ui_trade.h, behind this file */
static void *mpp_faction_of_native(unsigned k) {return uitrade_slot_faction(k);}
static void *volatile *mpp_faction_cell_native(void) {return pnat_base?uitrade_player_faction():NULL;}
static void *(*mpp_faction_of)(unsigned)=mpp_faction_of_native;                 /* tests replace them */
static void *volatile *(*mpp_faction_cell)(void)=mpp_faction_cell_native;
static void *mpp_faction_saved,*mpp_faction_put;static unsigned mpp_faction_open;
static volatile LONG64 mpp_faction_swaps,mpp_faction_same,mpp_faction_changed;
/* A mission scope of slot k opens: the player faction becomes slot k's. 1: this call opened it (its mpp_faction_leave
 * closes it); 0: nothing to do, or a mission scope further out holds it already. */
static int mpp_faction_enter(unsigned k) {
    void *volatile *cell=mpp_faction_cell();
    if(mpp_faction_open || !cell) return 0;
    void *faction=mpp_faction_of(k),*now=*cell;
    if(!faction || !now) return 0;
    if(faction==now) {InterlockedIncrement64(&mpp_faction_same);return 0;}
    mpp_faction_saved=now;mpp_faction_put=faction;*cell=faction;mpp_faction_open=k;InterlockedIncrement64(&mpp_faction_swaps);return 1;
}
/* ...and closes: X4's own player faction again (a change inside the scope is counted and not kept). */
static void mpp_faction_leave(unsigned k) {
    void *volatile *cell=mpp_faction_cell();
    if(!k || mpp_faction_open!=k || !cell) return;
    if(*cell!=mpp_faction_put) InterlockedIncrement64(&mpp_faction_changed);
    *cell=mpp_faction_saved;mpp_faction_open=0;mpp_faction_saved=mpp_faction_put=NULL;
}
/* The script RNG's MD scope (lockstep_script_rng.h script_rng_enter). The answer goes back to mpp_frame_leave: the slot
 * whose scope this frame entered (low byte, 0 none) and MPP_FRAME_OWNED when the frame is one of the open scope's slot's
 * own (counted in mpp_depth until it leaves). */
#define MPP_FRAME_OWNED 0x100u
#define MPP_FRAME_FACTION 0x200u   /* this frame opened its slot's faction (a mission frame inside a piloting scope does too) */
#define MPP_FRAME_OWNED1 0x400u    /* a frame of a cue slot 1 owns (no scope: the canonical player is slot 1's) */
#define MPP_FRAME_NOTICE 0x800u    /* ...that is a notice about this slot's ship (the notices above) */
#define MPP_FRAME_GEN1 0x1000u     /* ...that is the generic missions manager's own generation (player 1's offers, below) */
#define MPP_FRAME_TREE 0x4000u     /* ...that is a place tree's root (player 1's own place event, a forwarded one; above) */
#define MPP_FRAME_WATCH 0x8000u    /* ...in which a static cue nobody owns is watched (mpp_tree_enter_watch) */
/* An owned cue's frame inside another slot's scope runs in its owner's (7 Dec, testmissions tm4): player 2's click, in slot
 * 2's scope, signalled the galaxy, and every Look cue of player 1's own missions heard it there, with player.entity player
 * 2's; a game case is player 2 doing what player 1's mission listens to, and player 1's mission then acting on player 2.
 * The frame leaves that scope (slot 1's: no scope, the canonical player; slot k's: slot k's entered) and the scope it left
 * is entered again when the frame ends, as pslot_call_begin does for a controller call (lockstep_pilot_slots.h): the left
 * slot's state goes to its store and comes back unchanged. Owned cues only (claims, a first player's script): notices,
 * place trees and offers keep the rule they had. Where a switch is refused (a presentation scope, off the frame thread, no
 * live player of the owner) the frame runs where it is, as before (counted). Every client alike: the scopes open are the
 * simulation's. */
#define MPP_FRAME_SWITCH 0x20000u      /* ...that left another slot's scope (bits 24..27: that slot, entered again at the end) */
#define MPP_FRAME_SWITCH_A1 0x40000u   /* ...and, for slot 1, entered slot 1's simulation active mission (mpp_a1_enter) */
#define MPP_FRAME_OUTER_SHIFT 24u
#define MPP_FRAME_SHOWN 0x80000u       /* a nobody's frame of a script shown to a slot (mpp_shown_of above) */
static int mpp_switch_on=1;            /* 0: an owned frame runs in the scope it found (before 7 Dec) */
static volatile LONG64 mpp_switched,mpp_switch_refused,mpp_switch_back_fails;
/* Player 1's offers are player 1's (#57). X4's generic missions manager makes the session's offers around "the player"
 * at the game's start, on its sector change and every ten minutes, outside every slot scope: around player 1. A frame
 * of its cues (the static path GenericMissions.Manager.*: EvaluateSectorMissions, SelectMission and its children) outside
 * every scope and outside a slot's generation (mpp_generating) is slot 1's, so the root instances it makes (the offered
 * generic missions) are claimed for slot 1 at their construction, as slot k's are in its own generation: each client's
 * offer lists then hold its own player's offers (tools/dev/native_gate_ui_replay_core.lua K.session). Inside slot k's
 * scope (SlotOffers, a replayed accept) the manager's frames stay slot k's. Counted: offers1=frames/claims. */
#define MPP_GEN1_PREFIX "GenericMissions.Manager."
static int mpp_gen1_frame(unsigned scope) {
    const script_rng_frame *const f=script_rng_current;
    return !scope && !mpp_generating && f && !strncmp(f->id.name,MPP_GEN1_PREFIX,sizeof(MPP_GEN1_PREFIX)-1);
}
/* The player whose own cue's frame runs now, 0 none: what that frame shows and says is that player's alone
 * (lockstep_md_presentation.h, lockstep_md_media.h, lockstep_speech_local.h). Slot 1's missions too: its frames need no
 * scope, but its hints, music and calls are not the other players'. */
static unsigned mpp_ai_show_depth[PILOT_SLOTS+1];   /* AI frames of a player's own entities on the stack now, per slot (below) */
static unsigned mpp_show_slot(void) {
    const unsigned k=pstk_scope_slot;
    if(k) return k>=2 && k<=PILOT_SLOTS && (mpp_depth || mpp_ai_show_depth[k])?k:0;
    return mpp_depth1 || mpp_ai_show_depth[1]?1u:mpp_shown_depth?mpp_shown_slot:0u;
}
/* ---- a fleet ship's calls are the player's who gave it its orders (11 Dec, the 0.26.5.2 hand test) ----
 * A ship of the company asks or tells "the player" through aiscripts/player.interaction.xml (play_cutscene on the
 * target monitor: "Awaiting orders." when an order is done, "Last order could not be completed.", found an abandoned
 * ship ...). Its AI frame is the pilot's: no slot's player, not aboard a slot's seated ship, so mpp_ai_slot_of named
 * nobody and the face showed on every client. Live (the host's log of the 15:04 game): player 2 started a boarding with
 * six ships (tick 6446, slot 2) and the host's monitor showed an Argon pilot's "Awaiting orders." at 6574 and 7194;
 * player 2's five crew exchanges (9153..10343) were followed by a Teladi pilot's "Last order could not be completed."
 * at 11187, all owner 0. Now the apply of a slot's replayed call that names a ship (the order queue family, the build and
 * assets batches: boarding attackers, crew exchange, ...) notes that ship as the slot's (mpp_cmd_note, every client at the
 * same tick: the calls are the simulation's); an AI frame outside every scope whose entity is aboard a noted ship (the
 * entity or its parents up to MPP_AI_ABOARD_DEPTH) then shows its call on that slot's client (mpp_present_slot, read by
 * lockstep_md_media.h for where a picture is drawn and lockstep_md_fullscreen.h for who sees a scene). Presentation
 * only: no scope is entered, the frame runs as before, and the owner the simulation reads (mpp_show_slot: which
 * pictures end each other, the line's picture, the speaker's note) does not change. That keeps a hot joiner, whose table
 * starts empty, in step: only what its screen shows can differ. A ship noted again takes the newer slot; the table keeps
 * the newest MPP_CMD_MAX ships. Status cmd=notes/frames. */
#define MPP_CMD_MAX 64u
static struct {uint64_t id;const unsigned char *object;unsigned slot;} mpp_cmd[MPP_CMD_MAX];
static unsigned mpp_cmd_next;
static volatile LONG64 mpp_cmd_notes,mpp_cmd_frames;
static unsigned char *(*mpp_cmd_component_test)(uint64_t);   /* tests: the component of a runtime ID */
static int (*mpp_cmd_ship_test)(const unsigned char *);      /* tests: the class test */
#define MPP_CMD_SHIP_CLASS 0x70u   /* the class test X4's order location data makes of a controllable (vtable +0x11e0) */
static unsigned char *mpp_cmd_component(uint64_t id) {return mpp_cmd_component_test?mpp_cmd_component_test(id):uirep_component(id);}
static int mpp_cmd_is_ship(const unsigned char *component) {
    void **vtable=NULL;
    if(mpp_cmd_ship_test) return mpp_cmd_ship_test(component);
    if(!component || !read_local(component,&vtable,8) || !vtable) return 0;
    return ((unsigned char(*)(const void*,int))vtable[0x11e0u/8u])(component,MPP_CMD_SHIP_CLASS)!=0;
}
static void mpp_cmd_reset(void) {memset(mpp_cmd,0,sizeof(mpp_cmd));mpp_cmd_next=0;mpp_cmd_notes=mpp_cmd_frames=0;}
/* Slot `slot`'s replayed call that X4 ran names this component (runtime ID): a ship becomes the slot's to answer. */
static void mpp_cmd_note(unsigned slot,uint64_t runtime) {
    if(!mpp_armed || slot<1 || slot>PILOT_SLOTS || !runtime) return;
    const unsigned char *const object=mpp_cmd_component(runtime);
    if(!object || !mpp_cmd_is_ship(object)) return;
    unsigned at=MPP_CMD_MAX;
    for(unsigned i=0;i<MPP_CMD_MAX;i++) if(mpp_cmd[i].id==runtime) {at=i;break;}
    if(at==MPP_CMD_MAX) {at=mpp_cmd_next;mpp_cmd_next=(mpp_cmd_next+1u)%MPP_CMD_MAX;}
    mpp_cmd[at].id=runtime;mpp_cmd[at].object=object;mpp_cmd[at].slot=slot;InterlockedIncrement64(&mpp_cmd_notes);
}
static unsigned mpp_cmd_show_depth[PILOT_SLOTS+1];   /* AI frames of ships slot k commands on the stack now (presentation) */
/* Where what runs now is shown: the owner the simulation reads (mpp_show_slot), else the slot that commands the ship
 * whose AI frame runs outside every scope; 0 everybody's. */
static unsigned mpp_present_slot(void) {
    const unsigned k=mpp_show_slot();
    if(k || pstk_scope_slot) return k;
    for(unsigned j=1;j<=PILOT_SLOTS;j++) if(mpp_cmd_show_depth[j]) return j;
    return 0u;
}
/* The slot that commands this object (a noted ship still the same component), 0 none. */
static unsigned mpp_cmd_slot_of_object(uintptr_t object) {
    for(unsigned i=0;object && i<MPP_CMD_MAX;i++)
        if(mpp_cmd[i].id && (uintptr_t)mpp_cmd[i].object==object && mpp_cmd_component(mpp_cmd[i].id)==mpp_cmd[i].object) return mpp_cmd[i].slot;
    return 0;
}
/* gate.mpp_story(k, path): the static cue with this path is slot k's from its next frame on (inside slot k's call scope,
 * one cue per ask). gate.mpp_story(0): the ask is over; 1 when its cue was claimed (or nothing was asked), 0 when no
 * frame of that cue came or the cue was somebody's already. */
static int mpp_story(unsigned k,const char *path) {
    if(!k) {const int claimed=!mpp_story_missed;mpp_story_slot=0;mpp_story_key=0;mpp_story_missed=0;return claimed;}
    const size_t n=path?strlen(path):0;
    if(!mpp_armed || k<2 || k>PILOT_SLOTS || pstk_scope_slot!=k || !n || n>=CUE_PATH_TEXT) return 0;
    for(size_t i=0;i<n;i++) {
        const char c=path[i];
        if(!((c>='a' && c<='z') || (c>='A' && c<='Z') || (c>='0' && c<='9') || c=='_' || c=='.')) return 0;   /* as cue_encode leaves it */
    }
    mpp_story_key=cue_fnv(CUE_FNV_BASIS,path,n);mpp_story_slot=k;mpp_story_missed=1;InterlockedIncrement64(&mpp_story_asked);return 1;
}
/* The frame that answers an ask: this frame's cue has the asked path (script_rng_current is this frame, its identity the
 * static cue's path key) and is nobody's yet. */
static void mpp_story_frame(void *cue,unsigned scope) {
    uint64_t id=0;uintptr_t vt=0;
    if(scope!=mpp_story_slot || !script_rng_current || script_rng_current->id.owner!=mpp_story_key) return;
    if(!cue || !sample_read(cue,&vt,8) || vt!=(uintptr_t)(X4P(SCRIPT_RNG_CUE_VT)) || !sample_read((unsigned char*)cue+MPP_CUE_ID,&id,8) || !id) return;
    if(!mpp_owner_of(id) && mpp_claim_id(mpp_story_slot,id)) {mpp_story_missed=0;InterlockedIncrement64(&mpp_story_claimed);}
    mpp_story_slot=0;mpp_story_key=0;
}
#define MPP_FRAME_A1 0x2000u      /* an outermost frame outside every scope runs on slot 1's simulation active mission */
static unsigned mpp_a1_enter(int md);static void mpp_a1_leave(void);
static unsigned mpp_frame_enter_owner(void *cue);static void mpp_frame_leave_owner(unsigned code);
static unsigned mpp_frame_enter(void *cue) {const unsigned a1=mpp_a1_enter(1);return mpp_frame_enter_owner(cue)|a1;}
#define MPP_FRAME_AI_SHOW 0x10000u   /* an AI frame of a player's own entities: the slot (bits 20..23) shows what it shows
                                     * (0x4000 is MPP_FRAME_TREE, 0x8000 MPP_FRAME_WATCH) */
#define MPP_FRAME_AI_SHOW_SHIFT 20u
#define MPP_FRAME_CMD_SHOW 0x10000000u   /* an AI frame of a ship a slot commands: shown to that slot (bits 20..23, mpp_present_slot) */
static void mpp_ai_show_leave(unsigned code);
static void mpp_cmd_show_leave(unsigned code);
static void mpp_frame_leave(unsigned code) {
    if(code&MPP_FRAME_AI_SHOW) mpp_ai_show_leave(code);
    if(code&MPP_FRAME_CMD_SHOW) mpp_cmd_show_leave(code);
    mpp_frame_leave_owner(code&~(MPP_FRAME_A1|MPP_FRAME_AI_SHOW|MPP_FRAME_CMD_SHOW|(0xfu<<MPP_FRAME_AI_SHOW_SHIFT)));if(code&MPP_FRAME_A1) mpp_a1_leave();
}
/* Rows of the switches (gate.mpp_notice_rows, after the notices): each switch and each refusal with its reason, the
 * frame's name, the owner and the scope it was heard in (a ring; the oldest are lost past MPP_SWITCH_ROWS between reads). */
#define MPP_SWITCH_ROWS 32u
static struct {uint64_t tick;unsigned slot,scope;const char *why;char cue[56];} mpp_switch_rows[MPP_SWITCH_ROWS];
static unsigned mpp_switch_rows_written,mpp_switch_rows_read;
static void mpp_switch_row(unsigned k,unsigned j,const char *why) {
    const unsigned at=mpp_switch_rows_written++%MPP_SWITCH_ROWS;
    mpp_switch_rows[at].tick=stats.issued;mpp_switch_rows[at].slot=k;mpp_switch_rows[at].scope=j;mpp_switch_rows[at].why=why;
    snprintf(mpp_switch_rows[at].cue,sizeof(mpp_switch_rows[at].cue),"%s",script_rng_current?script_rng_current->id.name:"-");
}
static int mpp_switch_rows_text(char *out,size_t capacity) {
    size_t n=0;
    if(capacity) out[0]=0;
    if(mpp_switch_rows_written-mpp_switch_rows_read>MPP_SWITCH_ROWS) mpp_switch_rows_read=mpp_switch_rows_written-MPP_SWITCH_ROWS;
    while(mpp_switch_rows_read!=mpp_switch_rows_written && n+160<capacity) {
        const unsigned at=mpp_switch_rows_read++%MPP_SWITCH_ROWS;
        const int w=snprintf(out+n,capacity-n,"MPP_SWITCH tick=%llu slot=%u scope=%u result=%s cue=%s\n",(unsigned long long)mpp_switch_rows[at].tick,
            mpp_switch_rows[at].slot,mpp_switch_rows[at].scope,mpp_switch_rows[at].why,mpp_switch_rows[at].cue[0]?mpp_switch_rows[at].cue:"-");
        if(w<=0 || (size_t)w>=capacity-n) break;
        n+=(size_t)w;
    }
    return (int)n;
}
/* Leave slot j's scope for a frame of slot k's (k 1: no scope after it); 1 when left. */
static int mpp_switch_out(unsigned j,unsigned k) {
    const char *why=!mpp_switch_on?"off":j<2 || j>PILOT_SLOTS || j==k?"scope":!pslots[j].player?"scope_player":pres_open?"presentation":
                    !pslot_frame_thread()?"thread":k>=2 && (k>PILOT_SLOTS || !pslots[k].player || !pslots[k].length)?"owner_player":NULL;
    if(why) {InterlockedIncrement64(&mpp_switch_refused);mpp_switch_row(k,j,why);return 0;}
    if(!pslot_switch_leave(j)) {   /* refused, or left with a mismatch (counted there): back in j as it was */
        if(!pstk_scope_slot && !pslot_switch_enter(j)) InterlockedIncrement64(&mpp_switch_back_fails);
        InterlockedIncrement64(&mpp_switch_refused);mpp_switch_row(k,j,"leave");return 0;
    }
    InterlockedIncrement64(&mpp_switched);mpp_switch_row(k,j,"switched");
    return 1;
}
static void mpp_switch_back(unsigned code) {
    const unsigned j=(code>>MPP_FRAME_OUTER_SHIFT)&0xfu;
    if(j && !pstk_scope_slot && pslot_switch_enter(j)) return;
    InterlockedIncrement64(&mpp_switch_back_fails);
}
static unsigned mdp_signal_count;static unsigned mdp_signal_take(const unsigned char *cue);   /* lockstep_md_presentation.h */
static unsigned mpp_frame_enter_owner(void *cue) {
    if(!mpp_armed) return 0;
    const unsigned scope=pstk_scope_slot;
    if(mpp_once_count) mpp_once_check(cue);   /* a first player's static cue that waits again is nobody's again */
    if(mpp_story_slot) mpp_story_frame(cue,scope);
    unsigned k=mpp_count || mpp_first_count?mpp_slot_of(cue):0u,notice=0,tree=0;
    const int owned=k!=0;   /* claimed or a first player's script: runs in its owner's scope wherever it is heard */
    if(!k && (mpp_notices_on || mpp_groups_on) && (k=mpp_notice_slot(cue))!=0) {notice=MPP_FRAME_NOTICE;mpp_notice_row(cue,k);}   /* a notice about a player's ship */
    if(!k && mpp_place_slot && cue==mpp_place_cue && scope==mpp_place_slot) {k=scope;tree=MPP_FRAME_TREE;InterlockedIncrement64(&mpp_place_frames);}   /* slot k's place event */
    if(!k && pvehk_place1_open && !scope && !mpp_tree_slot && mpp_is_cue(cue) && !mpp_place_denied(cue)) {   /* player 1's own */
        k=1;tree=MPP_FRAME_TREE;InterlockedIncrement64(&mpp_place1_frames);
    }
    /* a frame of a slot's own tree script (gate.mpp_first(name, k, 1): md/x4lan_approach_p<k>.xml, a shared step that player
     * k reached): what it makes fire is player k's, as what player k's own place event makes fire */
    unsigned first_tree=0;
    if(k>=1 && !tree && !scope && !mpp_tree_slot && mpp_first_trees) {   /* slot 1's relay too: a scene player 1 starts is its own */
        int is_tree=0;
        if(mpp_script_first(cue,&is_tree)==(int)k && is_tree) {tree=MPP_FRAME_TREE;first_tree=1;InterlockedIncrement64(&mpp_first_tree_frames);}
    }
    if(tree && !mpp_tree_roots++) {mpp_tree_slot=k;mpp_tree_first=first_tree;}
    unsigned extra=tree;   /* the place tree's bits ride every answer: the leave closes what the enter opened */
    /* watched: a frame of nobody's inside the tree, and player 1's root (a forwarded root's own cue: mpp_place_fired) */
    if(mpp_tree_slot && (!k || (tree && !mpp_place_slot)) && mpp_tree_enter_watch(cue)) extra|=MPP_FRAME_WATCH;
    unsigned gen1=0;
    if(!k && mpp_gen1_frame(scope)) {k=1;gen1=MPP_FRAME_GEN1;++mpp_gen1_depth;InterlockedIncrement64(&mpp_gen1_frames);}   /* player 1's offers */
    if(!k) {   /* nobody's: a frame of a script shown to a slot presents for it, and so does one an owned frame signalled */
        unsigned shown=0;
        if(!scope && mdp_signal_count) shown=mdp_signal_take(cue);   /* lockstep_md_presentation.h: taken here or never */
        if(!shown && mpp_shown_count && !scope) shown=mpp_shown_of(cue);
        if(shown && (!mpp_shown_depth || mpp_shown_slot==shown)) {
            if(!mpp_shown_depth++) mpp_shown_slot=shown;
            spl_owner_enter(shown);InterlockedIncrement64(&mpp_shown_frames);
            return extra|MPP_FRAME_SHOWN;
        }
        return extra;
    }
    if(k==1) {         /* slot 1's: the canonical player as it is; what the frame shows and says is slot 1's */
        unsigned sw=0;
        if(scope) {
            if(!owned || tree || !mpp_switch_out(scope,1)) return extra;
            sw=MPP_FRAME_SWITCH|(scope<<MPP_FRAME_OUTER_SHIFT)|(mpp_a1_enter(1)?MPP_FRAME_SWITCH_A1:0u);
        }
        ++mpp_depth1;spl_owner_enter(1);
        if(notice) mpp_notice_enter(1);
        return MPP_FRAME_OWNED1|notice|gen1|extra|sw;
    }
    InterlockedIncrement64(&mpp_frames);
    /* The lines an owned frame starts are its owner's (lockstep_speech_local.h): client k hears them, the others do not. */
    if(scope==k) {
        InterlockedIncrement64(&mpp_inside);++mpp_depth;spl_owner_enter(k);
        if(notice) mpp_notice_enter(k);
        return MPP_FRAME_OWNED|notice|extra|(mpp_faction_enter(k)?MPP_FRAME_FACTION:0u);
    }
    if(scope) {
        if(!owned || notice || tree || !mpp_switch_out(scope,k)) {InterlockedIncrement64(&mpp_conflicts);return extra;}
        if(!pslot_switch_enter(k)) {   /* slot k's refused (counted): back in the scope it was heard in, as before */
            InterlockedIncrement64(&mpp_refused);mpp_switch_row(k,scope,"owner_enter");mpp_switch_back(scope<<MPP_FRAME_OUTER_SHIFT);return extra;
        }
        InterlockedIncrement64(&mpp_entered);++mpp_depth;spl_owner_enter(k);
        return k|MPP_FRAME_OWNED|MPP_FRAME_SWITCH|(scope<<MPP_FRAME_OUTER_SHIFT)|extra|(mpp_faction_enter(k)?MPP_FRAME_FACTION:0u);
    }
    /* No player of slot k yet, or one made and not seated (no store to enter): the frame runs outside every scope, as the AI
     * frames below do. The pass makes the player at take-2 (a late one's at its enrolment - 2) and seats it one step later;
     * a frame of slot k's between those two passes asked for a scope that could not open, and the session stopped (161).
     * Both are the session's ticks, so every client decides alike; a joiner makes and seats the others in one call. */
    if(!pslots[k].player || !pslots[k].length || !pslot_scope_begin(k,&pslots[k],"mission")) {InterlockedIncrement64(&mpp_refused);return extra;}
    InterlockedIncrement64(&mpp_entered);++mpp_depth;spl_owner_enter(k);
    if(notice) mpp_notice_enter(k);
    return k|MPP_FRAME_OWNED|notice|extra|(mpp_faction_enter(k)?MPP_FRAME_FACTION:0u);
}
static void mpp_frame_leave_owner(unsigned code) {
    if(code&MPP_FRAME_WATCH) mpp_tree_leave_watch();   /* a watched static cue that fired: the tree's slot's */
    if((code&MPP_FRAME_TREE) && mpp_tree_roots && !--mpp_tree_roots) {mpp_tree_slot=0;mpp_tree_first=0;}
    if(code&MPP_FRAME_SHOWN) {spl_owner_leave();if(mpp_shown_depth && !--mpp_shown_depth) mpp_shown_slot=0;}
    if(code&MPP_FRAME_NOTICE) mpp_notice_leave();
    if(code&MPP_FRAME_GEN1) {if(mpp_gen1_depth) --mpp_gen1_depth;}
    if(code&MPP_FRAME_OWNED1) {
        spl_owner_leave();if(mpp_depth1) --mpp_depth1;
        if(code&MPP_FRAME_SWITCH) {if(code&MPP_FRAME_SWITCH_A1) mpp_a1_leave();mpp_switch_back(code);}
        return;
    }
    if(code&MPP_FRAME_OWNED) spl_owner_leave();
    if((code&MPP_FRAME_OWNED) && mpp_depth) --mpp_depth;
    if(code&MPP_FRAME_FACTION) mpp_faction_leave(mpp_faction_open);
    if((code&0xffu) && !((code&MPP_FRAME_SWITCH)?pslot_switch_leave(code&0xffu):pslot_leave(code&0xffu))) InterlockedIncrement64(&mpp_leave_failed);
    if(code&MPP_FRAME_SWITCH) mpp_switch_back(code);
}
/* ---- AI frames of a slot's own entities (native_gate_missions_per_player_ai_frames, a session default) ----
 * X4 runs a few AI scripts on "the player": on the player entity itself and on its children, above all the ship computer,
 * which runs move.autopilot. Such a script asks for the player by name (player.entity, player.computer, player.age,
 * player.activemissionwaypoint, stop_player_autopilot). The start of slot k's autopilot is replayed inside slot k's scope
 * and the script's first slice runs there, but every later frame came from the AI update outside any scope, where the
 * player is slot 1's: move.autopilot's own check `$ship.pilot != player.entity` at its label start (reached again after a
 * guidance update or an invalid target) then failed with "You are not piloting this ship" for a player who was (the user's
 * report of 11 Nov, client 2 on the Terran cadet story), and its stop_player_autopilot at the end stopped slot 1's.
 * The rule: an AI frame (an execution, a range, an event's conditions and actions, a call stack's event) whose script
 * context's entity (AIScriptContext +0x120) is slot k's player P_k or a component whose parent (+0x70) is P_k, k >= 2,
 * runs in slot k's scope with slot k's faction. Inside slot k's scope already (the replayed start, slot k's flight tick):
 * as it is. Inside another slot's scope: as it is, counted. Unlike an owned MD frame it is not an owned mission frame:
 * mpp_depth stays as it is; what the script shows is its player's (mpp_ai_show_enter below, 3 Dec).
 * A scope that cannot open now (no store yet, a presentation scope, inside X4's controller update) is not asked for:
 * the frame runs as before and is counted, on every client alike.
 * The entities aboard the ship a player 2..N sits in (25 Nov, turrets per player): its defence computer runs the turret
 * script (aiscripts/fight.attack.object.medium / capital: X4's "defence" post, a computer entity of the ship), its
 * engineer computer the repairs. On player 1's ship that script reads "the player" as its own: the attack branch needs
 * `this.ship.assignedpilot` (the player in its seat), the assist mode fires at `player.target`, the mining mode and the
 * weapons the script leaves to the player go by `player.occupiedship`, and the target changes it listens for are the
 * player's (event_player_changed_target). Outside every scope a player 2..N's own ship has no pilot (it holds its player
 * only inside that player's scope, native_gate_pilot_slots_post) and `player` is player 1: that ship's turrets never
 * fired in any attack mode, and "attack my current target" would have taken player 1's target. So a frame whose entity
 * is aboard the ship slot k is seated in (an ancestor within MPP_AI_ABOARD_DEPTH parent steps is pslots[k].ship, slot k
 * seated and not walking: the ship that slot's player flies) also runs in slot k's scope, as player 1's own ship's
 * scripts run as player 1. The seat and the parent pointers are simulation state: the same answer on every client.
 * The turrets' own pick in that mode is X4's native weapon-mode update, outside every script: lockstep_turret_assist.h. */
#define MPP_AI_ENTITY 0x120u   /* AI::AIScriptContext: the entity that runs the script */
#define MPP_AI_PARENT 0x70u    /* a component's parent */
#define MPP_AI_ABOARD_DEPTH 4u /* entity -> its post's room or the ship itself -> ... -> the ship */
static int mpp_ai_on;
static volatile LONG64 mpp_ai_frames,mpp_ai_entered,mpp_ai_inside,mpp_ai_conflicts,mpp_ai_refused,mpp_ai_aboard;
/* The slot (2..N) seated in `ship` (its player flies it), else 0. */
static unsigned mpp_ai_seat_of(uintptr_t ship) {
    for(unsigned i=2;ship && i<=PILOT_SLOTS;i++)
        if(pslots[i].player && pslots[i].seated && !pslots[i].walking && (uintptr_t)pslots[i].ship==ship) return i;
    return 0;
}
/* The slot (2..N) whose player is this AI script context's entity or that entity's parent, or whose seated ship the
 * entity is aboard; 0 none. */
static unsigned mpp_ai_slot_of(uintptr_t context) {
    uintptr_t vtable=0,entity=0,parent=0;unsigned k=2;
    while(k<=PILOT_SLOTS && !pslots[k].player) k++;
    if(k>PILOT_SLOTS || !context) return 0;   /* no slot 2..N has a player: nothing is read */
    if(!script_rng_read((const void*)context,&vtable,8) || vtable!=(uintptr_t)(X4P(SCRIPT_RNG_AI_VT)) ||
       !script_rng_read((const void*)(context+MPP_AI_ENTITY),&entity,8) || !entity) return 0;
    for(unsigned i=k;i<=PILOT_SLOTS;i++) if(pslots[i].player && (uintptr_t)pslots[i].player==entity) return i;
    if(!script_rng_read((const void*)(entity+MPP_AI_PARENT),&parent,8) || !parent) return 0;
    for(unsigned i=k;i<=PILOT_SLOTS;i++) if(pslots[i].player && (uintptr_t)pslots[i].player==parent) return i;
    for(unsigned depth=1;parent && depth<=MPP_AI_ABOARD_DEPTH;depth++) {
        const unsigned seat=mpp_ai_seat_of(parent);
        if(seat) {InterlockedIncrement64(&mpp_ai_aboard);return seat;}
        uintptr_t up=0;
        if(!script_rng_read((const void*)(parent+MPP_AI_PARENT),&up,8) || up==parent) break;
        parent=up;
    }
    return 0;
}
/* ---- what a player's own AI scripts show is that player's (3 Dec, the 0.25.1 two-PC game: "if player 1 engages
 * autopilot it breaks it for player 2") ----
 * aiscripts/move.autopilot.xml tells its refusals as notifications: "This ship is docked", "You are not piloting this
 * ship", "Target is invalid. Deactivating autopilot." ({10002,923..925}). lockstep_md_presentation.h keeps an action on its
 * owner's client by mpp_show_slot, which named owned MD frames only: a show_notification of an AI frame was nobody's and
 * showed on every client. Live (the host's log of that game): at tick 24561 player 1's autopilot start failed four ticks
 * later (line 10002:925, no gate path to its target), and player 2, flying under its own autopilot, read player 1's
 * "Target is invalid. Deactivating autopilot." on its own screen while its autopilot flew on (its autopilot word, travel
 * activity and 2.2 km/s unchanged in the receipts). Now an AI frame of slot k's own entities (mpp_ai_slot_of: P_k, a child
 * of it such as its ship computer, an entity aboard its seated ship) counts for slot k in mpp_show_slot while slot k's
 * scope is open (entered for it or open already), and an AI frame whose entity is X4's own player P_1 or a child of it (its
 * ship computer: player 1's move.autopilot) counts for slot 1 outside every scope. Presentation only: every frame runs as
 * before on every client; what lockstep_md_presentation.h, lockstep_md_media.h and lockstep_speech_local.h decide by
 * mpp_show_slot is then that player's. Frame thread only (the depths are read there). Counted: ai_show=slot k's/slot 1's. */
static volatile LONG64 mpp_ai_show_frames,mpp_ai_show1_frames;
static unsigned mpp_ai_show_enter(unsigned k) {
    if(k<1 || k>PILOT_SLOTS || !pslot_frame_thread()) return 0;
    ++mpp_ai_show_depth[k];InterlockedIncrement64(k==1?&mpp_ai_show1_frames:&mpp_ai_show_frames);
    return MPP_FRAME_AI_SHOW|(k<<MPP_FRAME_AI_SHOW_SHIFT);
}
static void mpp_ai_show_leave(unsigned code) {
    const unsigned k=(code>>MPP_FRAME_AI_SHOW_SHIFT)&0xfu;
    if(k>=1 && k<=PILOT_SLOTS && mpp_ai_show_depth[k]) --mpp_ai_show_depth[k];
}
static void mpp_cmd_show_leave(unsigned code) {
    const unsigned k=(code>>MPP_FRAME_AI_SHOW_SHIFT)&0xfu;
    if(k>=1 && k<=PILOT_SLOTS && mpp_cmd_show_depth[k]) --mpp_cmd_show_depth[k];
}
/* 1: this AI script context's entity is X4's own player P_1 or a child of it (its ship computer). */
static int mpp_ai_slot1_of(uintptr_t context) {
    uintptr_t vtable=0,entity=0,parent=0;
    if(!pslot_p1 || !context || !script_rng_read((const void*)context,&vtable,8) || vtable!=(uintptr_t)(X4P(SCRIPT_RNG_AI_VT)) ||
       !script_rng_read((const void*)(context+MPP_AI_ENTITY),&entity,8) || !entity) return 0;
    if(entity==(uintptr_t)pslot_p1) return 1;
    return script_rng_read((const void*)(entity+MPP_AI_PARENT),&parent,8) && parent==(uintptr_t)pslot_p1;
}
/* The script RNG's AI scope (lockstep_script_rng.h script_rng_enter); the answer goes back to mpp_frame_leave. */
static unsigned mpp_ai_frame_enter_slot(uintptr_t context);
static unsigned mpp_ai_frame_enter(uintptr_t context) {const unsigned a1=mpp_a1_enter(0);return mpp_ai_frame_enter_slot(context)|a1;}
/* The slot that commands the ship this AI script context's entity is aboard (mpp_cmd_note), 0 none. */
static unsigned mpp_ai_cmd_of(uintptr_t context) {
    uintptr_t vtable=0,entity=0;
    if(!mpp_cmd_notes || !context || !script_rng_read((const void*)context,&vtable,8) || vtable!=(uintptr_t)(X4P(SCRIPT_RNG_AI_VT)) ||
       !script_rng_read((const void*)(context+MPP_AI_ENTITY),&entity,8) || !entity) return 0;
    for(unsigned depth=0;entity && depth<=MPP_AI_ABOARD_DEPTH;depth++) {
        const unsigned k=mpp_cmd_slot_of_object(entity);
        if(k) return k;
        uintptr_t up=0;
        if(!script_rng_read((const void*)(entity+MPP_AI_PARENT),&up,8) || up==entity) break;
        entity=up;
    }
    return 0;
}
static unsigned mpp_ai_frame_enter_slot(uintptr_t context) {
    if(!mpp_armed || !mpp_ai_on) return 0;
    const unsigned k=mpp_ai_slot_of(context);
    if(k<2) {
        if(pstk_scope_slot) return 0;
        if(mpp_ai_slot1_of(context)) return mpp_ai_show_enter(1);   /* slot 1's own: what it shows */
        const unsigned c=pslot_frame_thread()?mpp_ai_cmd_of(context):0u;   /* a ship a slot commands: where it is shown */
        if(!c) return 0;
        ++mpp_cmd_show_depth[c];InterlockedIncrement64(&mpp_cmd_frames);
        return MPP_FRAME_CMD_SHOW|(c<<MPP_FRAME_AI_SHOW_SHIFT);
    }
    InterlockedIncrement64(&mpp_ai_frames);
    const unsigned scope=pstk_scope_slot;
    if(scope==k) {InterlockedIncrement64(&mpp_ai_inside);return (mpp_faction_enter(k)?MPP_FRAME_FACTION:0u)|mpp_ai_show_enter(k);}
    if(scope) {InterlockedIncrement64(&mpp_ai_conflicts);return 0;}
    if(!pslots[k].length || pres_open || !vpl_reentry_clear(pnat_base) || !pslot_scope_begin(k,&pslots[k],"ai_frame")) {
        InterlockedIncrement64(&mpp_ai_refused);return 0;
    }
    InterlockedIncrement64(&mpp_ai_entered);return k|(mpp_faction_enter(k)?MPP_FRAME_FACTION:0u)|mpp_ai_show_enter(k);
}
/* A replayed call of slot k (C5): 1 = inside slot k's scope now (mpp_call_leave after the call), 0 = refused. */
static int mpp_call_enter(unsigned k) {
    if(!mpp_armed || k<2 || k>PILOT_SLOTS || !pslots[k].player || pstk_scope_slot || !pslot_scope_begin(k,&pslots[k],"mission_call")) {
        InterlockedIncrement64(&mpp_call_refused);return 0;
    }
    mpp_faction_enter(k);
    InterlockedIncrement64(&mpp_calls);return 1;
}
static int mpp_call_leave(unsigned k) {
    mpp_generating=0;mpp_depth=0;mpp_story_slot=0;mpp_story_key=0;mpp_story_missed=0;
    mpp_faction_leave(k);   /* the call's own; a frame's inside it closed with that frame */
    if(pstk_scope_slot!=k || !pslot_leave(k)) {InterlockedIncrement64(&mpp_leave_failed);return 0;}
    return 1;
}
/* ---- the active mission per slot ---- */
#define MPP_MGR_ACTIVE 0x78u
#define MPP_MGR_ACTIVE_INDEX 0x80u
#define MPP_MISSIONS_MAX 4096u
static uint64_t mpp_active[PILOT_SLOTS+1];   /* slot k's active mission ID while the manager holds another slot's (2..N) */
static uint64_t mpp_active_saved;            /* the canonical ID while a scope is open */
static unsigned mpp_active_open;             /* the slot whose active mission the manager holds now, 0 = canonical */
static volatile LONG64 mpp_active_swaps,mpp_active_gone,mpp_active_shown,mpp_active_shown_changed,mpp_active_guidance,
                       mpp_active_guidance_refused;
static uint64_t mpp_active_shown_id;       /* what this client's last presentation scope showed as its active mission */
static uint64_t mpp_course[PILOT_SLOTS+1];      /* client k's own course as slot k's active mission: its presentation only */
static uint64_t mpp_course_base[PILOT_SLOTS+1]; /* slot k's simulation active mission when that course was kept */
static uint64_t mpp_active_presented;           /* what the open presentation scope put in the manager */
static int mpp_active_pres;                     /* the open scope is client k's presentation (pres_enter) */
static LONG64 mpp_active_guidance_at;      /* the Guidance script's frames counted when the open scope began */
/* The manager's active mission becomes this ID with its index of now; an ID not in the vector is none. */
static void mpp_active_put(unsigned char *m,uint64_t id) {
    unsigned char *begin=NULL,*end=NULL;uint64_t index=0;int found=0;
    if(id && sample_read(m+UIMIS_MISSIONS,&begin,8) && sample_read(m+UIMIS_MISSIONS+8,&end,8) && begin && end>=begin) {
        size_t n=(size_t)(end-begin)/UIMIS_MISSION_SIZE;
        if(n>MPP_MISSIONS_MAX) n=0;
        for(size_t i=0;i<n && !found;i++) {uint64_t at=0;if(!sample_read(begin+i*UIMIS_MISSION_SIZE,&at,8)) break;if(at==id) {index=i;found=1;}}
    }
    if(id && !found) {id=0;InterlockedIncrement64(&mpp_active_gone);}
    *(volatile uint64_t*)(m+MPP_MGR_ACTIVE)=id;*(volatile uint64_t*)(m+MPP_MGR_ACTIVE_INDEX)=index;
}
/* 1: the manager's missions vector holds a mission with this ID. */
static int mpp_mission_present(unsigned char *m,uint64_t id) {
    unsigned char *begin=NULL,*end=NULL;
    if(!id || !sample_read(m+UIMIS_MISSIONS,&begin,8) || !sample_read(m+UIMIS_MISSIONS+8,&end,8) || !begin || end<begin) return 0;
    size_t n=(size_t)(end-begin)/UIMIS_MISSION_SIZE;
    if(n>MPP_MISSIONS_MAX) return 0;
    for(size_t i=0;i<n;i++) {uint64_t at=0;if(!sample_read(begin+i*UIMIS_MISSION_SIZE,&at,8)) return 0;if(at==id) return 1;}
    return 0;
}
/* 1: this MD cue is of the script module with this name (its definition's module, as uimis_cue_check reads it). */
static int mpp_cue_of_module(const unsigned char *cue,const char *module_name) {
    uintptr_t definition=0,module=0;char name[96];
    if(!cue || !read_local(cue+UIMIS_CUE_DEFINITION,&definition,8) || !definition ||
       !read_local((void*)(definition+UIMIS_DEFINITION_MODULE),&module,8) || !module ||
       !npc_string_with(uimis_read,module+UIMIS_MODULE_NAME,name,sizeof(name))) return 0;
    return !strcmp(name,module_name);
}
/* What a presentation scope in which X4's Guidance script ran may keep as slot k's active mission: none, a mission slot k
 * owns, or one of the Guidance script's own that nobody owns (this client's course). Anything else is what X4's manager
 * picked when the course ended: it makes another mission the active one, and on client k that was another player's.
 * Two-PC game of 24 Nov, client 2: player 2's course ended (EndGuidance at tick ~21776) and the manager made the only
 * other mission, player 1's Terran Cadet story, the active one; kept as player 2's, the next Shift+A flew player 2 to
 * player 1's story target. A test can answer for X4's cues (mpp_active_own_test). */
static int (*mpp_active_own_test)(unsigned k,uint64_t id);
static int mpp_active_own(unsigned k,uint64_t id) {
    if(!id) return 1;
    if(mpp_active_own_test) return mpp_active_own_test(k,id);
    const unsigned char *cue=uimis_cue(id);
    if(!cue) return 0;
    const unsigned owner=mpp_slot_of(cue);
    return owner==k || (!owner && mpp_cue_of_module(cue,"Guidance"));
}
/* ---- a course is never a slot's simulation active mission ----
 * A Plot course is a mission of X4's Guidance script that nobody owns, made and ended on one client alone (the map's Plot
 * course and Remove course stay local). A save holds the saver's course as X4's active mission (header 'active': "the join
 * and periodic saves hold the saver's own course"). A continue of such a save (0.26.5.5, a two-player game of 11 Dec: the
 * saved active mission was player 1's course of the game before) learnt it as slot 1's simulation active mission on every
 * client at the first frame (mpp_a1_enter). The course then ended on client 1 alone: a1= none there, the course's ID on
 * client 2, and one more mission in client 2's list. At player 1's next sector change GenericMissions' EvaluateSectorMissions
 * read player.hasactivemission differently and client 1 made one offer more: three shared runtime IDs (SelectMission,
 * SelectMission_Signal_GM, SelectMission_GM_Signal_Cue), split at 15533.
 * So such a mission is none for the simulation wherever it would become a slot's active mission (learnt at the first frame,
 * left by a frame or a scope, set or repaired by a continue). On the client whose player it is, it stays that player's
 * course (mpp_course), its display only. A test answers for X4's cues (mpp_course_test). */
static int (*mpp_course_test)(uint64_t id);
static volatile LONG64 mpp_active_courses;   /* a course that would have become a slot's simulation active mission */
static int mpp_is_course(uint64_t id) {
    if(!id) return 0;
    if(mpp_course_test) return mpp_course_test(id);
    const unsigned char *cue=uimis_cue(id);
    return cue && !mpp_slot_of(cue) && mpp_cue_of_module(cue,"Guidance");
}
/* ---- another player's mission is never slot k's active one ----
 * When the active mission ends (its remove_mission, a guidance course's EndGuidance), X4's manager makes the next mission of
 * its list the active one, whoever's it is. Kept as the simulation's value of the slot whose frame or scope it was, that is
 * another player's mission (a two-player game of 7 Dec, client 1: player 1's "way to the wharf" guidance ended and X4 made
 * player 2's Terran cadet story the active one, a1= moved to it; the save kept it active and after the continue client
 * 1's HUD led player 1 to player 2's satellite, whose approach is player 2's). So a change that names a
 * mission another slot owns (its cue or nearest claimed ancestor, mpp_slot_of; a first-player plot's cues are slot 1's) is
 * refused, for slot 1's frames as for slot k's scopes and replayed calls: the slot keeps what it had while that is still a
 * mission, else none (active=refused/...). Ownership is the session's table, the same on every client. A mission nobody
 * owns (an upkeep mission, a client's own guidance) is anybody's. A test answers for X4's cues (mpp_mission_owner_test). */
static unsigned (*mpp_mission_owner_test)(uint64_t id);
static volatile LONG64 mpp_active_refused,mpp_active_repaired;
static unsigned mpp_mission_owner(uint64_t id) {
    if(!id) return 0;
    if(mpp_mission_owner_test) return mpp_mission_owner_test(id);
    return mpp_count || mpp_first_count?mpp_slot_of(uimis_cue(id)):0u;
}
static int mpp_active_foreign(unsigned k,uint64_t id) {const unsigned owner=mpp_mission_owner(id);return owner!=0 && owner!=k;}
/* What slot k keeps when its frame or scope left `now` as the active mission after it had `was`. */
static uint64_t mpp_active_keep(unsigned char *m,unsigned k,uint64_t was,uint64_t now) {
    if(now==was) return now;
    if(mpp_is_course(now)) {   /* a course: what the slot had while that is still a mission (and no course), else none */
        InterlockedIncrement64(&mpp_active_courses);
        return was && mpp_mission_present(m,was) && !mpp_active_foreign(k,was) && !mpp_is_course(was)?was:0;
    }
    if(!mpp_active_foreign(k,now)) return now;
    InterlockedIncrement64(&mpp_active_refused);
    return was && mpp_mission_present(m,was) && !mpp_active_foreign(k,was)?was:0;
}
/* What slot s's player sees as its active mission on this client: its course while that is valid (the simulation's
 * slot s mission is the one it was kept over, and it is still a mission), else the simulation's. */
static uint64_t mpp_display(unsigned char *m,unsigned s) {
    if(mpp_course[s] && mpp_course_base[s]==mpp_active[s] && mpp_mission_present(m,mpp_course[s])) return mpp_course[s];
    mpp_course[s]=0;   /* the simulation moved slot s on, or the course is gone */
    return mpp_active[s];
}
/* What slot s's frame or scope left (now) instead of what it was given (put), while the Guidance script ran: kept as that
 * player's course when it is the player's own (mpp_active_own), else refused (the course stays while it is there). */
static void mpp_course_keep(unsigned char *m,unsigned s,uint64_t now) {
    if(mpp_active_own(s,now)) {mpp_course[s]=now==mpp_active[s]?0:now;mpp_course_base[s]=mpp_active[s];InterlockedIncrement64(&mpp_active_guidance);}
    else {if(!mpp_mission_present(m,mpp_course[s])) mpp_course[s]=0;InterlockedIncrement64(&mpp_active_guidance_refused);}
}
/* A scope of slot k opens (the simulation's: pslot_enter, presentation 0; client k's presentation: pres_enter, 1). The
 * simulation runs on mpp_active[k] alone; the presentation shows this client's own course instead while that is valid. */
static void mpp_active_enter(unsigned k,int presentation) {
    unsigned char *m;uint64_t now=0,id;
    if(!mpp_armed || k<2 || k>PILOT_SLOTS || mpp_active_open || !(m=uimis_manager(UIMIS_MISSION_MANAGER)) || !sample_read(m+MPP_MGR_ACTIVE,&now,8)) return;
    id=presentation?mpp_display(m,k):mpp_active[k];
    mpp_active_saved=now;mpp_active_put(m,id);mpp_active_open=k;mpp_active_pres=presentation!=0;InterlockedIncrement64(&mpp_active_swaps);
    mpp_active_presented=0;(void)sample_read(m+MPP_MGR_ACTIVE,&mpp_active_presented,8);
    mpp_active_guidance_at=script_rng_guidance_frames;
}
/* ...and closes: keep = the simulation's scope (what it left is slot k's active mission from now on); a presentation scope
 * keeps nothing (a change there is counted: the UI's SetActiveMission is captured and replayed, never run here), but
 * for this client's own guidance: a change made while the Guidance script ran in the scope is kept as this client's
 * course (header 'active'), when it is slot k's (mpp_active_own); never as mpp_active[k], which the simulation reads.
 * Another player's mission is not: the course stays while it is still there, else none (guidance=kept/refused). */
static void mpp_active_leave(unsigned k,int keep) {
    unsigned char *m;uint64_t now=0;
    if(!k || mpp_active_open!=k) return;
    mpp_active_open=0;mpp_active_pres=0;
    if(!(m=uimis_manager(UIMIS_MISSION_MANAGER)) || !sample_read(m+MPP_MGR_ACTIVE,&now,8)) return;
    const uint64_t shown=mpp_active_presented;
    if(keep) mpp_active[k]=mpp_active_keep(m,k,mpp_active[k],now);
    else if(now!=shown && script_rng_guidance_frames!=mpp_active_guidance_at) mpp_course_keep(m,k,now);
    else {mpp_active_shown_id=shown;InterlockedIncrement64(&mpp_active_shown);if(now!=shown && !(shown && !now)) InterlockedIncrement64(&mpp_active_shown_changed);}
    mpp_active_put(m,mpp_active_saved);
}
/* ---- slot 1's active mission in the simulation (header 'active', player 1) ---- */
static int mpp_a1_open;               /* an outermost frame holds what mpp_a1_enter put */
static int mpp_a1_known;              /* mpp_active[1] was learnt (the first frame after the arm) */
static int mpp_a1_guidance;           /* ...and that frame is the Guidance script's */
static uint64_t mpp_a1_put;           /* what that frame was given */
static uint64_t mpp_a1_left;          /* what X4's value was when the last such frame left (the display between frames) */
static volatile LONG64 mpp_a1_frames,mpp_a1_swaps,mpp_a1_outside,mpp_a1_moved;
static unsigned (*mpp_local_slot_test)(void);
/* This client's own player: slot k on client k, slot 1 on client 1 (and without a slot). */
static unsigned mpp_local_slot(void) {
    if(mpp_local_slot_test) return mpp_local_slot_test();
    return stats.slot>=2 && stats.slot<=PILOT_SLOTS?stats.slot:1u;
}
static int mpp_frame_is_guidance(void) {
    const script_rng_frame *const f=script_rng_current;
    return f && f->id.kind==SCRIPT_RNG_MD && !strncmp(f->id.name,"Guidance.",9);
}
/* An MD (md 1) or AI frame begins: outside every scope and every other such frame, on the frame thread, it runs on slot
 * 1's simulation value; a Guidance frame on the local player's display value. MPP_FRAME_A1 when mpp_a1_leave is owed. */
static unsigned mpp_a1_enter(int md) {
    unsigned char *m;uint64_t now=0;
    if(!mpp_armed || mpp_a1_open || pstk_scope_slot || mpp_active_open || pres_open || !pslot_frame_thread() ||
       !(m=uimis_manager(UIMIS_MISSION_MANAGER)) || !sample_read(m+MPP_MGR_ACTIVE,&now,8)) return 0;
    if(!mpp_a1_known) {
        mpp_active[1]=mpp_a1_left=now;mpp_a1_known=1;
        if(mpp_is_course(now)) {   /* the saver's course: none for the simulation, client 1's display */
            mpp_active[1]=0;InterlockedIncrement64(&mpp_active_courses);
            if(mpp_local_slot()==1) {mpp_course[1]=now;mpp_course_base[1]=0;}
        }
    }
    else if(now!=mpp_a1_left) {mpp_active[1]=mpp_active_keep(m,1,mpp_active[1],now);InterlockedIncrement64(&mpp_a1_outside);}   /* between the frames: a replayed call */
    const unsigned local=mpp_local_slot();
    mpp_a1_guidance=md && mpp_frame_is_guidance();
    const uint64_t want=mpp_a1_guidance?mpp_display(m,local):mpp_active[1];
    if(want!=now) {mpp_active_put(m,want);InterlockedIncrement64(&mpp_a1_swaps);}
    mpp_a1_put=want;(void)sample_read(m+MPP_MGR_ACTIVE,&mpp_a1_put,8);
    mpp_a1_open=1;InterlockedIncrement64(&mpp_a1_frames);
    return MPP_FRAME_A1;
}
/* ...and ends: what the frame changed is the simulation's (slot 1's, on every client alike), or for a Guidance frame
 * the local player's course; X4's value is client 1's display again (another client: slot 1's simulation value). */
static void mpp_a1_leave(void) {
    unsigned char *m;uint64_t now=0;
    if(!mpp_a1_open) return;
    mpp_a1_open=0;
    if(!(m=uimis_manager(UIMIS_MISSION_MANAGER)) || !sample_read(m+MPP_MGR_ACTIVE,&now,8)) return;
    const unsigned local=mpp_local_slot();
    if(now!=mpp_a1_put) {
        if(mpp_a1_guidance) mpp_course_keep(m,local,now);
        else {mpp_active[1]=mpp_active_keep(m,1,mpp_active[1],now);InterlockedIncrement64(&mpp_a1_moved);}
    }
    const uint64_t out=local==1?mpp_display(m,1):mpp_active[1];
    if(out!=now) mpp_active_put(m,out);
    mpp_a1_left=out;(void)sample_read(m+MPP_MGR_ACTIVE,&mpp_a1_left,8);
}
/* The claims as the rows compare them: a hash of (cue, slot) in table order. */
static uint64_t mpp_owners_hash(void) {
    uint64_t h=14695981039346656037ULL;
    for(unsigned i=0;i<mpp_count;i++) h=(h^lockstep_mix(mpp_owners[i].cue*31u+mpp_owners[i].slot))*1099511628211ULL;
    for(unsigned k=2;k<=PILOT_SLOTS;k++) if(mpp_active[k]) h=(h^lockstep_mix(mpp_active[k]*31u+k+0x100u))*1099511628211ULL;
    return h;
}
/* The table as one line for the join package: "v2|", "slot:hexid" per claim in table order, comma separated, "|", then
 * "slot:hexid" per slot 2..N with an active mission. 0 = no room. */
static int mpp_state(char *out,size_t cap) {
    int n=snprintf(out,cap,"v2|");unsigned listed=0;
    for(unsigned i=0;n>0 && (size_t)n<cap && i<mpp_count;i++)
        n+=snprintf(out+n,cap-(size_t)n,"%s%u:%llx",i?",":"",mpp_owners[i].slot,(unsigned long long)mpp_owners[i].cue);
    if(n>0 && (size_t)n<cap) n+=snprintf(out+n,cap-(size_t)n,"|");
    for(unsigned k=2;n>0 && (size_t)n<cap && k<=PILOT_SLOTS;k++) if(mpp_active[k])
        n+=snprintf(out+n,cap-(size_t)n,"%s%u:%llx",listed++?",":"",k,(unsigned long long)mpp_active[k]);
    return n>0 && (size_t)n<cap?n:0;
}
/* One "slot:hexid" list up to the text's end or a '|': the rows and their count, -1 malformed. Slots first..PILOT_SLOTS,
 * an ID never 0 and never twice; one_per_slot for the active missions. */
static int mpp_parse_list(const char *text,size_t *at,size_t length,unsigned first,int one_per_slot,mpp_owner_rec *rows,unsigned cap) {
    unsigned count=0;
    while(*at<length && text[*at]!='|') {
        unsigned slot=0;uint64_t id=0;size_t digits=0;
        while(*at<length && text[*at]>='0' && text[*at]<='9' && slot<100) {slot=slot*10u+(unsigned)(text[(*at)++]-'0');++digits;}
        const unsigned plain=one_per_slot?slot:slot&~MPP_SLOT_ONCE;   /* a claim may be a first player's (MPP_SLOT_ONCE) */
        if(!digits || plain<first || plain>PILOT_SLOTS || *at>=length || text[(*at)++]!=':') return -1;
        digits=0;
        for(;*at<length && text[*at]!=',' && text[*at]!='|';(*at)++,digits++) {
            const char c=text[*at];const unsigned v=c>='0' && c<='9'?(unsigned)(c-'0'):c>='a' && c<='f'?(unsigned)(c-'a'+10):16u;
            if(v>15 || digits>=16) return -1;
            id=id<<4|v;
        }
        if(!digits || !id || count>=cap) return -1;
        for(unsigned i=0;i<count;i++) if(rows[i].cue==id || (one_per_slot && rows[i].slot==slot)) return -1;
        if(*at<length && text[*at]==',' && (++*at==length || text[*at]=='|')) return -1;   /* a trailing comma */
        rows[count].cue=id;rows[count].slot=slot;++count;
    }
    return (int)count;
}
/* A joiner's table and active missions from the saver's line, armed and still empty: 1 restored, 0 refused (malformed, a
 * slot out of range, an ID 0 or repeated, more than the table holds; nothing is kept then). The cues need not be resolvable
 * here: the IDs are the session's (the package's runtime IDs). */
/* A joiner's admission restores the table natively (lockstep_join.h join_admit_mpp: the probe's restore comes in its first frame
 * after T+1 was issued, when step T+1's claims are already counted; the headless server proof p2, 6 Dec: the second joiner
 * refused its table with a playing first joiner's claims made at T+1). The probe's restore of that same text answers 1. */
static uint64_t mpp_admitted_hash;
static uint64_t mpp_text_hash(const char *text,size_t length) {
    uint64_t h=0xcbf29ce484222325ull;for(size_t i=0;i<length;i++) {h^=(unsigned char)text[i];h*=0x100000001b3ull;}
    return h|1u;
}
static int mpp_restore_table(const char *text,size_t length);
static int mpp_restore(const char *text,size_t length) {
    if(mpp_admitted_hash && text && mpp_text_hash(text,length)==mpp_admitted_hash) {mpp_admitted_hash=0;return 1;}
    return mpp_restore_table(text,length);
}
static int mpp_restore_table(const char *text,size_t length) {
    if(!mpp_armed || mpp_count || mpp_active_open || !text || length<4 || memcmp(text,"v2|",3)) return 0;
    for(unsigned k=2;k<=PILOT_SLOTS;k++) if(mpp_active[k]) return 0;
    static mpp_owner_rec rows[MPP_OWNERS];mpp_owner_rec active[PILOT_SLOTS];size_t at=3;
    const int count=mpp_parse_list(text,&at,length,1,0,rows,MPP_OWNERS);
    if(count<0 || at>=length || text[at++]!='|') return 0;
    const int actives=mpp_parse_list(text,&at,length,2,1,active,PILOT_SLOTS);
    if(actives<0 || at!=length) return 0;
    memcpy(mpp_owners,rows,(size_t)count*sizeof(*rows));mpp_count=(unsigned)count;mpp_once_recount();
    for(int i=0;i<actives;i++) mpp_active[active[i].slot]=active[i].cue;
    return 1;
}
/* A continued game (x4ls continue): slot k (2..N) has its saved active mission again. A save holds the manager's active
 * mission only (slot 1's), and before the first tick, where a joiner's table is restored, X4's mission list is still
 * empty (rk21's three-player continue, 27 Nov: CONTINUE_ACTIVE missions=0, players 2 and 3 had no active mission, no
 * course on the HUD and no Shift+A target). So the probe sets it at one fixed tick on every client, after the saved
 * claims are back (tools/dev/native_gate_probe.lua continue_active). 1 set, 0 refused: not armed, k outside 2..N, an ID
 * that is no mission of the manager's vector now, or another slot's mission (0, none, is always taken). A scope of slot k
 * that is open now (client k's presentation) holds the new one too, so its leave keeps it; another slot's scope is not
 * touched. Slot 1 (the save's own active mission, learnt at the first frame): outside every MD and AI frame only; X4's
 * value between the frames becomes slot 1's display (client 1: the simulation's value, its course gone; another client:
 * the simulation's value), or the value an open scope of another slot puts back at its leave. */
static int mpp_active_set(unsigned k,uint64_t id) {
    unsigned char *m=NULL;
    if(!mpp_armed || k<1 || k>PILOT_SLOTS || (k==1 && mpp_a1_open)) return 0;
    if(id && (!(m=uimis_manager(UIMIS_MISSION_MANAGER)) || !mpp_mission_present(m,id) || mpp_active_foreign(k,id))) return 0;
    if(id && mpp_is_course(id)) {   /* a course: none for the simulation; the display of the client whose player it is */
        InterlockedIncrement64(&mpp_active_courses);
        if(!mpp_active_set(k,0)) return 0;
        if(mpp_local_slot()==k) {
            mpp_course[k]=id;mpp_course_base[k]=0;
            if(k==1 && !mpp_active_open) {mpp_active_put(m,id);mpp_a1_left=id;}
        }
        return 1;
    }
    if(k==1) {
        if(!m && !(m=uimis_manager(UIMIS_MISSION_MANAGER))) return 0;
        mpp_active[1]=id;mpp_course[1]=0;mpp_a1_known=1;
        const uint64_t out=mpp_local_slot()==1?mpp_display(m,1):mpp_active[1];
        if(mpp_active_open) mpp_active_saved=out;   /* another slot's scope holds the manager now: its leave puts this back */
        else mpp_active_put(m,out);
        mpp_a1_left=out;return 1;
    }
    mpp_active[k]=id;mpp_course[k]=0;
    if(mpp_active_open==k && (m || (m=uimis_manager(UIMIS_MISSION_MANAGER)))) {mpp_active_put(m,id);if(mpp_active_pres) mpp_active_presented=id;}
    return 1;
}
/* Slot k's active mission in the simulation; slot 1's before its first frame: X4's own value, the save's (outside every scope
 * only). 1 read, 0 not armed, k out of range or that value unreadable now. */
static int mpp_active_of(unsigned k,uint64_t *id) {
    *id=0;
    if(!mpp_armed || k<1 || k>PILOT_SLOTS) return 0;
    if(k==1 && !mpp_a1_known) {
        unsigned char *m=uimis_manager(UIMIS_MISSION_MANAGER);
        return m && !mpp_active_open && !mpp_a1_open && sample_read(m+MPP_MGR_ACTIVE,id,8);
    }
    *id=mpp_active[k];return 1;
}
/* A continued game's repair (the probe's claim tick, after the saved claims are back; tools/dev/native_gate_probe.lua
 * continue_active): a slot whose active mission is another slot's has none from now on. A save made before the refusal above
 * holds such a mission as X4's own active one, which a continue gives slot 1 (a save of 7 Dec: player 2's cadet
 * story was player 1's active mission all through the next game). A course (mpp_is_course: the saver's own) is repaired the
 * same way: none for the simulation on every client. "k:hexid" per slot repaired, comma separated
 * ("-" none); 0 when it does not fit. */
static int mpp_active_repair(char *out,size_t cap) {
    char list[PILOT_SLOTS*24+2];size_t used=0;list[0]=0;
    if(mpp_armed && !mpp_a1_open) for(unsigned k=1;k<=PILOT_SLOTS;k++) {
        uint64_t id=0;
        if(!mpp_active_of(k,&id) || !id) continue;
        const int course=mpp_is_course(id);   /* a course: none for the simulation, the display of its own client */
        if((!course && !mpp_active_foreign(k,id)) || !mpp_active_set(k,course?id:0)) continue;
        InterlockedIncrement64(&mpp_active_repaired);
        const int w=snprintf(list+used,sizeof(list)-used,"%s%u:%llx",used?",":"",k,(unsigned long long)id);
        if(w>0 && (size_t)w<sizeof(list)-used) used+=(size_t)w;
    }
    const int n=snprintf(out,cap,"%s",used?list:"-");
    return n>0 && (size_t)n<cap?n:0;
}
static int mpp_arm(void) {
    if(mpp_armed) return 1;
    if(stats.issued) return 0;   /* before the first tick, as every module the probe arms */
    if(!mpp_hook_install()) return 0;
    mpp_count=0;mpp_active_courses=0;memset(mpp_active,0,sizeof(mpp_active));memset(mpp_course,0,sizeof(mpp_course));memset(mpp_course_base,0,sizeof(mpp_course_base));
    mpp_active_open=0;mpp_active_pres=0;mpp_active_presented=0;
    mpp_a1_open=mpp_a1_known=mpp_a1_guidance=0;mpp_a1_put=mpp_a1_left=0;mpp_a1_frames=mpp_a1_swaps=mpp_a1_outside=mpp_a1_moved=0;mpp_active_refused=mpp_active_repaired=0;mpp_depth=0;mpp_depth1=0;mpp_generating=0;mpp_gen1_depth=0;
    mpp_gen1_frames=mpp_gen1_claims=0;
    mpp_expect_count=0;mpp_expect_seq=0;mpp_expect_pushed=mpp_expect_claimed=mpp_expect_dropped=0;
    mpp_story_slot=0;mpp_story_key=0;mpp_story_missed=0;mpp_first_count=0;mpp_first_trees=0;mpp_first_tree_frames=0;mpp_switched=mpp_switch_refused=mpp_switch_back_fails=0;mpp_switch_rows_written=mpp_switch_rows_read=0;
    mpp_shown_count=mpp_shown_slot=mpp_shown_depth=mpp_tree_first=0;mpp_shown_frames=0;
    memset(mpp_first_scripts,0,sizeof(mpp_first_scripts));memset(mpp_first_not,0,sizeof(mpp_first_not));
    mpp_notice_open=mpp_notice_depth=0;mpp_notice_frames=mpp_notice_claims=mpp_notice_forwarded=0;
    memset(mpp_notice_scripts,0,sizeof(mpp_notice_scripts));memset(mpp_notice_not,0,sizeof(mpp_notice_not));
    mpp_ai_frames=mpp_ai_entered=mpp_ai_inside=mpp_ai_conflicts=mpp_ai_refused=mpp_ai_aboard=0;
    mpp_ai_show_frames=mpp_ai_show1_frames=0;memset(mpp_ai_show_depth,0,sizeof(mpp_ai_show_depth));
    mpp_cmd_reset();memset(mpp_cmd_show_depth,0,sizeof(mpp_cmd_show_depth));
    mpp_once_count=0;mpp_place_slot=0;mpp_place_cue=NULL;mpp_place_frames=mpp_place_claims=mpp_place_released=mpp_place_denials=0;
    mpp_tree_slot=mpp_tree_roots=mpp_tree_top=0;mpp_place1_frames=mpp_tree_watched=mpp_tree_claims=mpp_tree_full=0;mpp_notice_scoped=mpp_notice_param=mpp_notice_deeds1=0;
    memset(mpp_place_scripts_denied,0,sizeof(mpp_place_scripts_denied));memset(mpp_place_scripts_allowed,0,sizeof(mpp_place_scripts_allowed));
    mpp_armed=1;return 1;
}
static int fnot_status(char *out,size_t capacity);   /* lockstep_faction_notices.h */
static int mpp_status(char *out,size_t cap) {
    int n=snprintf(out,cap,"armed=%d owners=%u hash=%016llx claims=%lld gone=%lld full=%lld frames=%lld entered=%lld inside=%lld "
        "conflicts=%lld refused=%lld calls=%lld call_refused=%lld leave_failed=%lld active=%llx/%llx/%llx swaps=%lld active_gone=%lld "
        "shown=%lld/%lld/%llx generations=%lld generated=%lld/%lld pruned=%lld depth=%u hook=%d/%s faction=%lld/%lld/%lld story=%lld/%lld "
        "ai=%d/%lld/%lld/%lld/%lld/%lld/%lld sched=%d/%lld/%lld/%lld guidance=%lld/%lld notices=%d/%lld/%lld/%lld/%lld/%lld place=%lld/%lld/%lld/%lld offers1=%lld/%lld course=%llx/%llx/%llx/%llx a1=%llx/%lld/%lld/%lld/%lld "
        "placetree=%lld/%lld/%lld/%lld ai_show=%lld/%lld active_refused=%lld/%lld treescripts=%u/%lld switched=%lld/%lld/%lld shownscripts=%u/%lld",mpp_armed,mpp_count,(unsigned long long)mpp_owners_hash(),
        (long long)mpp_claims,(long long)mpp_claim_gone,(long long)mpp_full,(long long)mpp_frames,(long long)mpp_entered,(long long)mpp_inside,
        (long long)mpp_conflicts,(long long)mpp_refused,(long long)mpp_calls,(long long)mpp_call_refused,(long long)mpp_leave_failed,
        (unsigned long long)mpp_active[2],(unsigned long long)mpp_active[3],(unsigned long long)mpp_active[4],(long long)mpp_active_swaps,
        (long long)mpp_active_gone,(long long)mpp_active_shown,(long long)mpp_active_shown_changed,(unsigned long long)mpp_active_shown_id,(long long)mpp_generations,(long long)mpp_generated,
        (long long)mpp_created,(long long)mpp_pruned,mpp_depth,mpp_site_installed[0]+mpp_site_installed[1],mpp_hook_why,
        (long long)mpp_faction_swaps,(long long)mpp_faction_same,(long long)mpp_faction_changed,(long long)mpp_story_asked,(long long)mpp_story_claimed,
        mpp_ai_on,(long long)mpp_ai_frames,(long long)mpp_ai_entered,(long long)mpp_ai_inside,(long long)mpp_ai_conflicts,(long long)mpp_ai_refused,(long long)mpp_ai_aboard,
        mpp_sched_installed[0]+mpp_sched_installed[1]+mpp_sched_installed[2],(long long)mpp_sched_calls[0],(long long)mpp_sched_calls[1],(long long)mpp_sched_calls[2],
        (long long)mpp_active_guidance,(long long)mpp_active_guidance_refused,mpp_notices_on,(long long)mpp_notice_frames,(long long)mpp_notice_claims,(long long)mpp_notice_forwarded,(long long)mpp_notice_scoped,(long long)mpp_notice_param,
        (long long)mpp_place_frames,(long long)mpp_place_claims,(long long)mpp_place_released,(long long)mpp_place_denials,
        (long long)mpp_gen1_frames,(long long)mpp_gen1_claims,
        (unsigned long long)mpp_course[1],(unsigned long long)mpp_course[2],(unsigned long long)mpp_course[3],(unsigned long long)mpp_course[4],
        (unsigned long long)mpp_active[1],(long long)mpp_a1_frames,(long long)mpp_a1_swaps,(long long)mpp_a1_outside,(long long)mpp_a1_moved,
        (long long)mpp_place1_frames,(long long)mpp_tree_watched,(long long)mpp_tree_claims,(long long)mpp_tree_full,
        (long long)mpp_ai_show_frames,(long long)mpp_ai_show1_frames,(long long)mpp_active_refused,(long long)mpp_active_repaired,mpp_first_trees,(long long)mpp_first_tree_frames,
        (long long)mpp_switched,(long long)mpp_switch_refused,(long long)mpp_switch_back_fails,mpp_shown_count,(long long)mpp_shown_frames);
    if(n>0 && (size_t)n<cap) n+=amw_status(out+n,cap-(size_t)n);
    if(n>0 && (size_t)n<cap) n+=ofd_status(out+n,cap-(size_t)n);
    if(n>0 && (size_t)n<cap) n+=snprintf(out+n,cap-(size_t)n," chains=%d/%lld",pvehk_chains_on,(long long)pvehk_chain_calls);
    if(n>0 && (size_t)n<cap) n+=pvehk_kinds_status(out+n,cap-(size_t)n);
    if(n>0 && (size_t)n<cap) n+=fnot_status(out+n,cap-(size_t)n);
    if(n>0 && (size_t)n<cap) n+=snprintf(out+n,cap-(size_t)n," groups=%d/%lld",mpp_groups_on,(long long)mpp_group_frames);
    if(n>0 && (size_t)n<cap) n+=snprintf(out+n,cap-(size_t)n," deeds1=%lld",(long long)mpp_notice_deeds1);   /* player 1's own collect notices */
    if(n>0 && (size_t)n<cap) n+=snprintf(out+n,cap-(size_t)n," expect=%lld/%lld/%lld/%u",(long long)mpp_expect_pushed,
                                         (long long)mpp_expect_claimed,(long long)mpp_expect_dropped,mpp_expect_count);
    if(n>0 && (size_t)n<cap) n+=snprintf(out+n,cap-(size_t)n," cmd=%lld/%lld",(long long)mpp_cmd_notes,(long long)mpp_cmd_frames);
    if(n>0 && (size_t)n<cap) n+=snprintf(out+n,cap-(size_t)n," courses=%lld",(long long)mpp_active_courses);   /* mpp_is_course */
    return n;
}
#include "lockstep_mission_waypoint.h"   /* player.activemissionwaypoint from each player's simulation active mission */
#include "lockstep_offer_discovery.h"    /* mission offers discovered in lockstep, by every player */
