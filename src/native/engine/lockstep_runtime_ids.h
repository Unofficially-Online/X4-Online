/* Determinism fix, DEFAULT OFF: the same runtime component IDs on every client
 * (native_gate_runtime_ids = a slot number, true for the default, or 'observe').
 *
 * The allocator. Every XLib::IDBase<U::UniverseID> takes its ID from one
 * AutoIDMap (g_UniverseIDMap 0x6cf1500, built by the GameClient constructor):
 * AssignNewID 0xcc220 pops the head of a FIFO free list, under the map's critical
 * section (+0x10), on whatever thread constructs the object. An ID is
 * generation16<<25 | slot (1-based, 25 bits). Slots live in blocks of 2^20 (32
 * pointers at +0x58, 3 slots per 32-byte bucket: free slot = prev | next<<32,
 * used slot = the object; +0x18 the 16-bit generations, +0x1c bit 16+4*i used).
 * Map fields: +0x38 inserts, +0x40 live, +0x44 free, +0x48 peak, +0x4c highest
 * generation, +0x50 head, +0x54 tail. EnsureFreeSlots 0xcc670 appends the next
 * block at the tail when free < 0x19000. Remove 0xcbe70 bumps the slot's
 * generation and appends it at the tail, so slots come back only after the list
 * in front of them is used up: head is a plain counter until block 0 runs out,
 * then the slots freed so far, then block 1.
 *
 * Why IDs differ. Components are not alone: event listeners and sources,
 * connections, junctions, physics shapes, movement controllers, animation
 * listeners, UI message sources and Lua notifications all take IDs from this
 * map (96 direct callers). Allocations before the gate arms vary per process;
 * from the arming on their count is equal (created identities: calls equal at
 * tick 1 in every run). So every saved object sits at one per-client offset
 * (st3-P15M: 77 objects, runtime 0x39af..0x7f974, offsets +5 and -23). Objects
 * made after the load have offset 0 while the simulation is in step
 * (sc-highway94a, full-G8 to its divergence): the slots freed before the load are
 * reused before block 1, which cancels the same pre-load count. Anything seeded,
 * hashed or ordered by +8 therefore parts on saved objects.
 *
 * Set mode, called on the UI thread right before LoadGame. Under the critical
 * section, after checking that the free list has the shape EnsureFreeSlots builds
 * (head to the end of block 0 consecutive, unused, generation 0):
 *  - the head moves forward to the agreed slot; the skipped slots stay unused;
 *  - the list is cut after block 0's last slot, so the slots freed so far, whose
 *    numbers and count are per process, never come back.
 * Remove's entry is wrapped: every slot of this list goes off the tail again as
 * soon as it is freed. Nothing is ever recycled, so the head is a plain counter
 * over the blocks EnsureFreeSlots appends in order: neither a per-process slot from
 * before this call nor the order objects die in (frees land on different ticks in
 * the first ticks, sc-rtid99a/b) can reach a later ID. Together: every slot this
 * list can hand out is the same on every client, in the same order, as long as
 * allocations are. No client's objects from before the call change. The price is
 * 11 MB per 2^20 allocations and a limit: the head passing rid_limit (block 29's start
 * by default) stops the gate (ids_exhausted), while EnsureFreeSlots still has room, so
 * the limit fails loud instead of an allocation failing inside X4.
 *
 * The session's length (ids-1, 9 Dec 2026, from the RUNTIME_IDS rows of two-player hand-test games of busy saves): the
 * load takes 1.4 to 1.6 million slots (a save's objects), play 25 to 35 a step in quiet flight, 40 to 50 in ordinary
 * play, 60 to 75 averaged over a busy session and up to 260 for minutes in a fight or a cutscene. With some 28.8 million
 * slots left after the load, at 25 to 30 steps a second, that is about 9 to 11 hours of quiet flight, 6 to 7 hours of
 * ordinary play and 3.5 to 4.5 hours of a busy game; SETA shortens it by its factor. The 29 blocks are what the table
 * holds: an ID is generation16<<25 | slot, so 32 blocks of 2^20 slots, EnsureFreeSlots fills the first empty one
 * (index below 32), and blocks 29, 30 and 31 are the hot joiner's load list and the two local lists. At the limit the
 * shared list uses 29 blocks, 325 MB. A load starts a new list (a Continue or the host's Resync: a new X4 process).
 * rid_limit: native_gate_runtime_ids_limit = N (a test: the limit N slots past the head at the seal, so the probe's
 * long-session notices and the stop come within minutes).
 * The probe reads head= and limit= of the status row and tells every player well before the end (mp_menu.ids_watch),
 * saves the game for everyone at 98 % and names that save on the ended page. Local lists recycle: their peak live counts
 * in the same games were 5,515 (ui) and 10,816 (view) of a block each, so local_exhausted is not a matter of time. The
 * real cure, deterministic recycling of the shared slots, is not written: frees are not trusted to land on the same
 * tick on every client (below), so a slot may come back only once every client has confirmed the same set of frees.
 * frees= fepoch= fdigest= of the status row (rid_free_note) measure that: two clients' rows of a step agree while every
 * 600-step epoch so far freed the same shared slots on both.
 *
 * What it cannot do. A creation on one client only moves every later ID on that
 * client for good; two threads allocating in a different order swap IDs without
 * moving the head. Nothing here repairs that, it reports it: at each gate boundary
 * (MoveWorker and passes joined) the ID the next allocation would get is read
 * (status next=, gate.runtime_ids_word; with native_gate_runtime_ids_barrier it
 * joins the declared state, so the relay's mismatches are the ticks it differs)
 * and folds into a rolling digest that keeps any difference for good (digest=).
 * Only that ID counts: what happened before the load (inserts, skipped,
 * head_before) differs per process by design, and frees (tail, free, live) do not
 * move it. IDs of live objects are compared through the saved map digest at the
 * seal and the census.
 *
 * Local allocations, native_gate_runtime_ids_local (set mode, created identities
 * hook). play23-soak, client 2 camera_anchor 'own': the next ID parts from tick 36
 * on, and of 179 play-phase stacks exactly one differs: U::UIElement through
 * GetNewUIElement, CreateInstance 0xaf0ec0, the factory 0x8e0250 and its constructor
 * 0x80d420 (47 against 21 at tick 6000). A view object takes a shared slot and moves
 * every later simulation ID. So after the seal two more lists hand out what only
 * the view asks for, from blocks that are the map's own:
 *   block 31, ui:   U::UIElement, U::HoloMap, U::CutsceneAnchor, the Lua::NotifyOn*
 *                   listeners, the cockpit animation listeners, Modules::StartMenu;
 *                   whatever slot 6 (UI::CUIController::Move, except the probe's own
 *                   frame, gate.runtime_ids_probe) and slot 10 (GameRender::Move: its
 *                   render walk spawns effects by what the camera sees) make; everything
 *                   inside a presentation scope, whose state the simulation never sees
 *                   (lockstep_pilot_present.h), and inside a call this client makes alone
 *                   for its own view (rid_scope: the stock target view of
 *                   native_gate_pilot_camera_follow, 5429 transient IDs on client 2 at
 *                   tick 30 in stock-J2c), and the stock dispatch of a presentation id this
 *                   client's own input asked for (lockstep_pilot_stock.h pstk_local_run: slot 4
 *                   is not a site above, and a client that presents no other slot has no scope).
 *                   How many depends on the client.
 *   block 30, view: U::EffectObject, EffectObjectCreator, FogVolume, LensFlare,
 *                   Stardust; UI::ICom messages, sources and listeners with what the
 *                   message start makes (0xada7a0: U::Action on the speaker). What the
 *                   simulation's own events ask for, equal in play23-soak on every
 *                   capture: its IDs stay in step between clients as long as the events
 *                   do, and if one does depend on the client only this list moves.
 * With native_gate_guidance_local the ui list also takes what a client's own guidance runs in the
 * simulation (md.Guidance's cues and what they make, the guidance route; lockstep_guidance_local.h).
 * ui wins over view: a stack that matches both is the camera's. A stack is the X4
 * return addresses of the allocation, up to 62 frames, matched exactly for a call
 * and by range for a function's body. AssignNewID and Remove only know the map's
 * head, tail and free fields, so under the critical section those three are swapped
 * for the list's around the original, which then works as native on any list (free
 * is biased by EnsureFreeSlots' threshold, so no block is due). The slots live in
 * the map's table, so Find, the generations and the destructor need nothing. Local
 * lists recycle FIFO, their IDs are nobody's business but this client's. allocs=
 * counts the shared list only; local= has allocs/frees/free per list.
 *
 * The barrier stays what it was. It reads the shared head: a simulation allocation
 * the table calls local on one client only, or a local allocation it does not know,
 * still moves the next ID and shows in the relay's mismatches; the route= column of
 * RUNTIME_IDS_CALLER names the stack that did it, and the table can grow. An empty
 * local list falls back on the shared one and stops the gate (local_exhausted).
 *
 * Rows. At the seal: count, sum digest, range and generation count of the saved
 * map and of the load-created identities, plus 48 digests by saved ID
 * (RUNTIME_IDS_MAP), so two clients' rows name the range that differs. A set-mode
 * seal also walks the whole list and stops the gate if a slot below the agreed
 * one is on it. With the created identities hook: a table of who allocates
 * (phase, thread class, the X4 return addresses; load: direct caller only), so
 * clients' tables name what leaks (RUNTIME_IDS_CALLER).
 *
 * 'observe' sets nothing and patches nothing: same rows, for a run that shows the
 * offsets first. Stop reason 130. */
/* The Linux gate (linux/gate_runtime_ids.h) defines these for its executable, and its own patch. */
#ifndef RID_OWN_PLATFORM
#define RID_MAP 0x6cf1500u
#define RID_REMOVE_ENTRY 0xcbe70u
#define RID_REMOVE_THUNK 192u
#define RID_F_INSERTS 0x38
#define RID_F_LIVE 0x40
#define RID_F_FREE 0x44
#define RID_F_GENERATION 0x4c
#define RID_F_HEAD 0x50
#define RID_F_TAIL 0x54
#define RID_F_BLOCKS 0x58
#define RID_F_BLOCK1 0x60
#endif
#define RID_STOP_REASON 130u
#define RID_DEFAULT_BASE 0x10000u
#define RID_BASE_MAX 0x80000u
#define RID_BLOCK_LAST 0x100000u /* the last slot of block 0 */
#define RID_FREE_MIN 0x19000u    /* EnsureFreeSlots appends a block below this */
/* A diagnostic build may take deeper stacks and a larger table (-DRID_FRAMES=16u -DRID_CALLERS=8192u). */
#ifndef RID_CALLERS
#define RID_CALLERS 2048u
#endif
#ifndef RID_FRAMES
#define RID_FRAMES 8u
#endif
#define RID_STACK 62u
#define RID_BUCKETS 48u
#define RID_BLOCK_BYTES 0xaaaac0u  /* EnsureFreeSlots' block */
#define RID_BLOCK_LIMIT 29u        /* the head entering this block stops the gate */
#define RID_LIMIT_MAX (RID_BLOCK_LIMIT*RID_BLOCK_LAST) /* the last slot the shared list may hand out */
#define RID_ALLOCATE 0x14b7140u    /* SMem::Allocate(size, -, -, -, alignment): what the map's destructor frees */
#define RID_LOCAL_UI_BLOCK 31u
#define RID_LOCAL_VIEW_BLOCK 30u
#define RID_LOCAL_MIN 1024u
enum {RID_OFF,RID_OBSERVE,RID_SET};
enum {RID_ROUTE_SHARED,RID_ROUTE_UI,RID_ROUTE_VIEW,RID_ROUTES};
typedef uint64_t (*rid_remove_fn)(void *,uint64_t);
/* An MD cue instance's ID (ScriptEventHandler's constructor called from MD::Cue_CreateInstance) carries
 * the static cue's name: rows of different cues on the same stack are counted apart (cue=...). RID_CUE holds a
 * name of up to 95 bytes: X4 9.00's longest is 76, and while it was 48 the 651 names of 48 or more read as unnamed
 * (30 Nov, issue 120: the cap4 split's key 4a708afd, a kill heard through a group, had no cue=). */
#define RID_CUE 96u
#define RID_CUE_SANE 512u             /* a name this long or longer is not a name (CUE_PATH_NAME_MAX) */
#define RID_CUE_HANDLER 0xcaab18u     /* AssignNewID returns here, in the ScriptEventHandler constructor */
#define RID_CUE_CREATE 0x1111aaau     /* the constructor returns here, in MD::Cue_CreateInstance; rdi = the static cue */
#define RID_CUE_NAME 0xc8u            /* the static cue's name, std::string (copied to the instance at +0xc8) */
/* An AI script context's ID (the same constructor called from AI::AIScriptContext's constructor 0x10631b0: a script
 * launched or pushed on an entity) carries the AI script's name, "ai.<name>" (30 Nov, issue 117: client 4's extra
 * contexts under AIDirector::Move for 42 pirate fighters, one key for every script). */
#define RID_AI_CREATE 0x106321au      /* the constructor returns here, in AIScriptContext's constructor; rsi = the AI script */
#define RID_AI_NAME 0x10u             /* the AI script's name, std::string (ai_script_with: the context's +0xd8 is the script) */
typedef struct {uint64_t hash,count;uint32_t frames[RID_FRAMES];unsigned char phase,thread,route;char cue[RID_CUE];} rid_caller_t;
typedef struct {uint64_t inserts;uint32_t live,free,head,tail,generation;} rid_counts_t;
typedef struct {uint64_t allocs,frees;uint32_t head,tail,free;} rid_local_t;
typedef struct {uint32_t head,tail,free;} rid_fields_t;
typedef struct {uint32_t lo,hi,target;unsigned char route,ui_move;} rid_site_t; /* return addresses lo..hi; target: the call that returns to lo */
static int rid_mode,rid_installed,rid_restored,rid_sealed;
static uint32_t rid_base,rid_head_before,rid_cut,rid_skipped,rid_below_base;
static uint32_t rid_limit=RID_LIMIT_MAX;   /* the head past this stops the gate (ids_exhausted); rid_limit_set lowers it for a test */
static uint32_t rid_limit_after;           /* a test's limit: this many slots past the head at the seal (0: none) */
static rid_counts_t rid_before,rid_now;
static uint64_t rid_original_word,rid_patched_word,rid_digest,rid_frames_done,rid_next_id;
static uint64_t rid_map_sum,rid_map_min,rid_map_max,rid_load_sum;
static uint32_t rid_map_count,rid_map_generations,rid_load_count,rid_buckets[RID_BUCKETS];
static volatile LONG64 rid_failures,rid_dropped,rid_caller_overflow;
static volatile LONG rid_active;
static const char *rid_stage="idle";
static rid_remove_fn rid_remove_native; /* tests only: replaces the thunk's original */
#ifndef RID_OWN_PLATFORM
static created_assign_fn rid_assign_native; /* tests only: the same for AssignNewID */
#endif
static void *(*rid_allocate_native)(size_t); /* tests only: replaces SMem::Allocate */
static volatile LONG pres_open;   /* lockstep_pilot_present.h: its scope is open, on the UI thread */
#ifndef RID_OWN_PLATFORM
static volatile LONG uirep_dispatch_depth; /* lockstep_pilot_inputs.h: the stock dispatch of this client's presentation ids */
#endif
static volatile LONG rid_local_on,rid_probe_frame;
static volatile DWORD rid_scope_thread; /* the thread in a client-only view call, 0 none */
/* Inside an effect call before the first admitted frame (lockstep_present_rng.h brackets X4's SpawnEffect 0xd73e00 outside
 * admitted frames): the load's effects. Seen 4-5 Dec 2026, a friend's busy 38-hour save: the load's component walk restores
 * damage effects (0x51aa10 -> 0x5227a0 -> SpawnEffect), and how many EffectObjects an effect makes depends on the client
 * (its effect manager's budget and timers, its camera): one, two or three per client, so the shared head after the load
 * parted by up to two in two of six runs (allocs 1925242/1925244, the RUNTIME_IDS digest apart from tick 1; the caller rows
 * of a full-stack diagnostic named 3d2431 <- 0x7429c0 <- 0x8e1b44 <- 0x95bb77 <- SpawnEffect). Before the seal an allocation
 * in such a call takes its full stack, and one the table routes to the view list after the seal (0x8e1b44 -> 0x7429c0, the
 * EffectObject) takes this client's own ID already; every other load allocation stays on the shared list. */
static _Thread_local unsigned rid_load_effect_depth;
static int rid_local_built;
static rid_local_t rid_local[RID_ROUTES],rid_local_now[RID_ROUTES];
/* native_gate_join_attn_states: this thread's shared allocations take the joiner's load list (join_ids_route) during the admission's
 * native SetAttention calls, so the per-level state they rebuild (animation units) leaves the session's next ID where it is. */
static __thread int join_ids_admit_load __attribute__((unused));
#ifndef RID_OWN_PLATFORM
/* lockstep_join_ids.h (native_gate_join_ids): a hot joiner's load list, block 29, and the route of its load's shared allocations. */
#define RID_JOIN_BLOCK 29u
static int join_ids_built;
static rid_local_t join_ids_list;
static volatile LONG join_ids_active;
static created_assign_fn join_ids_route(created_assign_fn shared,uint32_t caller);
#define RID_JOIN_ALLOCS ((unsigned long long)join_ids_list.allocs)
#else
#define RID_JOIN_ALLOCS 0ULL
#endif
#ifndef RID_OWN_PLATFORM
#define RID_CALL(ret,target,route) {ret,ret,target,route,0}
#define RID_BODY(start,end,route,ui_move) {start,(end)-1u,0,route,ui_move}
static const rid_site_t rid_sites[]={
    /* U::UIElement: both constructors' Positional calls, and the instance factory with what it makes. */
    RID_CALL(0x80d42eu,0x7429c0u,RID_ROUTE_UI),RID_CALL(0x80d1c7u,0x7426d0u,RID_ROUTE_UI),RID_BODY(0xaf0ec0u,0xaf10a0u,RID_ROUTE_UI,0),
    /* U::HoloMap's constructors; U::CutsceneAnchor in the factories 0x8e0250 and 0x8e2ec0. */
    RID_BODY(0xe186c0u,0xe18902u,RID_ROUTE_UI,0),RID_BODY(0xe189d0u,0xe18c12u,RID_ROUTE_UI,0),RID_CALL(0x8e167eu,0x7792f0u,RID_ROUTE_UI),RID_CALL(0x8e43d8u,0x7791c0u,RID_ROUTE_UI),
    /* Lua::NotifyOn*: the UI's event listeners. */
    RID_CALL(0xb0ebf8u,0xcc220u,RID_ROUTE_UI),RID_CALL(0xb0edd8u,0xcc220u,RID_ROUTE_UI),RID_CALL(0xb0efe9u,0xcc220u,RID_ROUTE_UI),RID_CALL(0xb0f1f9u,0xcc220u,RID_ROUTE_UI),
    RID_CALL(0xb0f3d8u,0xcc220u,RID_ROUTE_UI),RID_CALL(0xb0f6b8u,0xcc220u,RID_ROUTE_UI),RID_CALL(0xb0f868u,0xcc220u,RID_ROUTE_UI),RID_CALL(0xb0fa18u,0xcc220u,RID_ROUTE_UI),
    RID_CALL(0xb0fbf8u,0xcc220u,RID_ROUTE_UI),RID_CALL(0xb0fdd8u,0xcc220u,RID_ROUTE_UI),RID_CALL(0xb0ffb8u,0xcc220u,RID_ROUTE_UI),RID_CALL(0xb10168u,0xcc220u,RID_ROUTE_UI),
    RID_CALL(0xb10318u,0xcc220u,RID_ROUTE_UI),RID_CALL(0xb104c8u,0xcc220u,RID_ROUTE_UI),RID_CALL(0xb10678u,0xcc220u,RID_ROUTE_UI),RID_CALL(0xb114c8u,0xcc220u,RID_ROUTE_UI),
    RID_CALL(0xb1eaa8u,0xcc220u,RID_ROUTE_UI),RID_CALL(0xb1ec88u,0xcc220u,RID_ROUTE_UI),RID_CALL(0xb1ee38u,0xcc220u,RID_ROUTE_UI),RID_CALL(0xb1efe8u,0xcc220u,RID_ROUTE_UI),
    RID_CALL(0xb1f198u,0xcc220u,RID_ROUTE_UI),RID_CALL(0xb1f348u,0xcc220u,RID_ROUTE_UI),RID_CALL(0xb1f528u,0xcc220u,RID_ROUTE_UI),RID_CALL(0xb1f708u,0xcc220u,RID_ROUTE_UI),
    RID_CALL(0xb1f8c8u,0xcc220u,RID_ROUTE_UI),RID_CALL(0xb1fab8u,0xcc220u,RID_ROUTE_UI),RID_CALL(0xb1fc98u,0xcc220u,RID_ROUTE_UI),RID_CALL(0xb1feabu,0xcc220u,RID_ROUTE_UI),
    /* The cockpit animation listeners; Modules::StartMenu. */
    RID_CALL(0x116e158u,0xcc220u,RID_ROUTE_UI),RID_CALL(0x116e538u,0xcc220u,RID_ROUTE_UI),RID_CALL(0x116e608u,0xcc220u,RID_ROUTE_UI),RID_CALL(0xac472du,0xcc220u,RID_ROUTE_UI),
    /* Slot 6 (not the probe's frame) and slot 10. */
    RID_BODY(0xb3bad0u,0xb3bb9eu,RID_ROUTE_UI,1),RID_BODY(0x121c1f0u,0x121c25au,RID_ROUTE_UI,0),
    /* UI::ICom: a message and what its start makes, CMessageManager::CreateSource, the message config listener. */
    RID_CALL(0xaddb73u,0xcc220u,RID_ROUTE_VIEW),RID_BODY(0xada7a0u,0xada9e8u,RID_ROUTE_VIEW,0),RID_BODY(0xae9050u,0xae9568u,RID_ROUTE_VIEW,0),RID_CALL(0xae885au,0xcc220u,RID_ROUTE_VIEW),
    /* CMessageManager's listener of U::POIAddedEvent (0xadacb0; the event from 0xa38bc0 in the simulation's own step): for a
     * point of interest on an object this client's manager has messages for it asks the object for its action container
     * (0x7d84d0 -> 0x350ecb: one ID per action). How often depends on what this client's UI has registered. Two people,
     * 12 Nov: slot 1 out into its suit at 2125, this stack 9 times on client 1 and 13 on client 2 by tick 2400, the next
     * shared ID four apart from 2144 on and every digest after it. The manager's other two ways to the same container
     * (0xada7a0, 0xae9050) are the view's already. */
    RID_BODY(0xadacb0u,0xadb00bu,RID_ROUTE_VIEW,0),
    /* The manager's fourth way to that container: 0xad8610 (under 0xad8820 / 0xad8a20, from the event queue), when the
     * player comes into a ship: what this client's manager lists there differs per client. Scripted, two clients, 15
     * Nov: slot 1 docked back in from its suit at 4527 (the first time that ran through), four IDs on client 2 and
     * none on client 1 on the stack 350ecb,7c7f9e,7da1c1,ad86f7,ad8872,ad8a83,99c5b0; the digest part rid apart from
     * that tick on. */
    RID_BODY(0xad8610u,0xad8813u,RID_ROUTE_VIEW,0),
    /* A fifth way: 0xad96d0, from UI::CUIController::vfunc72 0xb3f7c0 when a script sets a player's target (MD's
     * set_player_target 0x1135bc0). The container is made the first time anything asks for it, so the script's call made
     * it on the client whose own UI had not looked at that ship yet. Scripted, two clients, 17 Nov (the mission matrix's
     * spot type; the same on the gate of the day before): a ship 40 km above player 2 became player 2's target at tick
     * 915, one ID on client 1 and none on client 2 on the stack 350ecb,7c7f9e,7da1c1,ad97a5,b3f810,1135ea6; the digest
     * part rid apart from 916 on. */
    RID_BODY(0xad96d0u,0xad9882u,RID_ROUTE_VIEW,0),
    /* The sixth and last caller of the container's slot (component vtable +0x1338; read from the image, 17 Nov: 0xad86f1,
     * 0xad979f, 0xad9aa5, 0xada8cf and no other): UI::ICom::MissionObjectiveScanner::AddMessage 0xad9960, when a mission
     * names an object for the scanner. Not seen to part a run; it is here because it asks the same first-time question
     * as the five above from a script's call. */
    RID_BODY(0xad9960u,0xad9e0cu,RID_ROUTE_VIEW,0),
    /* EffectObject, FogVolume, LensFlare, Stardust: the two constructors' Positional calls; EffectObjectCreator. */
    RID_CALL(0x8e1b44u,0x7429c0u,RID_ROUTE_VIEW),RID_CALL(0x8e48a6u,0x7426d0u,RID_ROUTE_VIEW),RID_CALL(0xd9d312u,0x7429c0u,RID_ROUTE_VIEW),RID_CALL(0x8e4bbeu,0x7426d0u,RID_ROUTE_VIEW),
    RID_CALL(0xe233feu,0x7429c0u,RID_ROUTE_VIEW),RID_CALL(0xe233aeu,0x7426d0u,RID_ROUTE_VIEW),RID_CALL(0xe417aeu,0x7429c0u,RID_ROUTE_VIEW),RID_CALL(0xe4175eu,0x7426d0u,RID_ROUTE_VIEW),
    RID_CALL(0xd7313cu,0xcc220u,RID_ROUTE_VIEW),RID_CALL(0xd70c1bu,0xcc220u,RID_ROUTE_VIEW),
    /* AI::NavSplineCalculator's sweep test 0xecc6f0 (from its vfunc1, a pathing job on a worker thread): the query sphere
     * from 0xb82d0 (a JPH::SphereShape in an IDBase wrapper), swept with 0x841500/0x841620 and deleted (vfunc 0) before it
     * returns. Its shared ID raced the frame thread's allocations: h1h3, client 2 one more at 3903 (on-foot report 15m). */
    RID_CALL(0xecc728u,0xb82d0u,RID_ROUTE_VIEW),
    /* The same pathing job's query box (0xec0cb0, the calculator thread's request routine: a JPH::BoxShape in an IDBase
     * wrapper from 0xb83b0, made at its start and deleted, vfunc 0, on each of its three ways out). Shared, its ID was
     * taken at the tick the worker happened to start the request: 17 Nov, a two-client station run on a busy PC, one
     * client at tick 3347 and the other at 3348 (RUNTIME_IDS_ROW keys, stack c0039,b84ee,ec0db8,1099771), the digest
     * part rid apart for good from there and the world census at 3600. Not seen while the PC was idle. */
    RID_CALL(0xec0db8u,0xb83b0u,RID_ROUTE_VIEW),
    /* The player entity's two query spheres (U::Player::vfunc674 0x7113e0: +0x8a520 and +0x8a528 from 0xb82d0, made the first
     * time its scan deadline +0x8a4d0 comes due, 10 s after the client's start or load, and kept): the local player's own, one per
     * client. Shared, they moved every later ID on a hot joiner, whose load leaves them null: j1-230, the session at tick 300, the
     * joiner at 934 (T+300), the first mismatch there (the digest part rid). */
    RID_CALL(0x711ab6u,0xb82d0u,RID_ROUTE_VIEW),RID_CALL(0x711bf9u,0xb82d0u,RID_ROUTE_VIEW),
    /* The player camera's collision sphere (U::Player +0x6bd8, a JPH::SphereShape in an IDBase wrapper from 0xb82d0): made when
     * this client's own camera leaves the cockpit and deleted when it comes back. U::Player::vfunc217 0x706120, the handler of
     * U::PlayerCameraModeChangedEvent (its dispatch 0x86f850), makes it for the camera modes 2..5 (X4's external and target
     * views; Camera +0x868); vfunc212 0x706040, the handler of U::CutsceneStartedEvent (0x9a1690), when the active camera is not
     * the player's. Both events come from this client's own camera, delivered on the MoveWorker. Shared, its ID moved every later
     * one on that client alone: take cap0 (27 Nov), player 2's external view aboard her destroyer at tick 360, client 2 one ID
     * more from there (stack c0039,b839a,706261,99c5b0,99c3d6,9fdf8b), the clients apart from 362 for good. */
    RID_CALL(0x706261u,0xb82d0u,RID_ROUTE_VIEW),RID_CALL(0x70608eu,0xb82d0u,RID_ROUTE_VIEW)};
#define RID_SITES (sizeof(rid_sites)/sizeof(*rid_sites))
static const struct {unsigned rva,size;const char *sha;} rid_local_bodies[]={
    {0xaf0ec0u,0x1e0u,"ae79899a9a827afd1c6fe4f3e073e52cb9afb281834e1f6fdebbfb8b79d33678"},
    {0xe186c0u,0x242u,"cde2f87692a83176598cf57485e827c792d09e80bb73847a835620e7a5d39198"},
    {0xe189d0u,0x242u,"d90d3e7d011e4eb2f6e97fc1a34f793d9dbea88a610ede13909650902f40e32c"},
    {0xada7a0u,0x248u,"cc73ccaee5d464051845bbf7d696ff7d5b3afc2622e4e19b78d465dd9c729d39"},
    {0xadacb0u,0x35bu,"09cf2c62308b1447c09b0d5ba608f9793dc80ee230941592027cfb9e2f9a13e8"},
    {0xad8610u,0x203u,"35a8a4b8e80566ec602b3a2f6b13e1b5ea93d05d1ca84685ccdfceff2cda0d6d"},
    {0xad96d0u,0x1b2u,"8d8bb816cd9a7d6912cd7f7a74bfd4ac3c0d584da5ff9b4a6b53265e844da81b"},
    {0xad9960u,0x4acu,"6c1c64ff427dba202da69181342c946ece5cb281bac29dde0b8461e1c2da4dda"},
    {0xae9050u,0x518u,"e82ea5ab07935a100dfdd738182a37ee5ddb73468bd31f570bab71657831c59b"},
    {0xb3bad0u,0xceu,"87a23ed23ef4be0fdf493a983342282860054eb3eb14f2388e134abc88762261"},
    {0x121c1f0u,0x6au,"5d20ad384ae9ce74bb15625b923fd33638ad20d3f9e553c5d9cb7d264b20ed6f"},
    {RID_ALLOCATE,0x161u,"3c6bc6a1e9200a38f67b8fb5b258ed984750257f9f8cd54996491b7e04defea1"}};
#define RID_LOCAL_BODIES (sizeof(rid_local_bodies)/sizeof(*rid_local_bodies))
#endif
static rid_caller_t rid_callers[RID_CALLERS];
static SRWLOCK rid_callers_lock=SRWLOCK_INIT;
static unsigned rid_caller_count;
/* Late callers. The table takes RID_CALLERS/2 stacks and then only counts (caller_overflow=): in the soak of 11 Dec (two PCs,
 * a continued busy save) it was full after about 3,100 steps on one PC and 4,100 on the other, and the split at 185,990 (the rid
 * part alone: two shared allocations at step 185,989 on one PC and at 186,005 on the other) came from a stack first seen after
 * that on one PC (U::Junction from the galaxy route search of an AI script's get_global_path, key 61976b06): no row named it
 * there. Stacks that miss the full table go to this small table instead, one entry per hash bucket, the newest stack of a
 * bucket replacing the one before (a ui or view stack never replaces a shared one: the shared ones name a split) (caller_late=<entries>/<replaced>); its rows follow the table's, carry key= and end in late=1,
 * so a RUNTIME_IDS_ROW key of a late stack has its stack. caller_overflow= still counts every allocation outside the table. */
#define RID_CALLERS_LATE 256u
static rid_caller_t rid_callers_late[RID_CALLERS_LATE];
static unsigned rid_caller_late_count;
static uint64_t rid_caller_late_replaced;
static int rid_fail(const char *why) {rid_stage=why;InterlockedIncrement64(&rid_failures);return 0;}
static unsigned char *rid_map(void) {return *(unsigned char *volatile *)(X4P(RID_MAP));}
/* The bucket of a 1-based slot and its index in it; NULL when the slot's block does not exist. */
static unsigned char *rid_bucket(unsigned char *map,uint32_t slot,unsigned *entry) {
    if(!slot) return NULL;
    const uint32_t index=slot-1u,block=index>>20;if(block>=32u) return NULL;
    unsigned char *base=*(unsigned char *volatile *)(map+RID_F_BLOCKS+block*8u);if(!base) return NULL;
    const uint32_t low=index&0xfffffu;*entry=low%3u;return base+(uint64_t)(low/3u)*0x20u;
}
static volatile uint64_t *rid_slot(unsigned char *map,uint32_t slot) {
    unsigned entry;unsigned char *b=rid_bucket(map,slot,&entry);return b?(volatile uint64_t *)(b+entry*8u):NULL;
}
static int rid_slot_used(unsigned char *map,uint32_t slot) {
    unsigned entry;unsigned char *b=rid_bucket(map,slot,&entry);
    return !b || ((*(volatile uint32_t *)(b+0x1c)>>(entry*4u+16u))&1u);
}
static uint32_t rid_slot_generation(unsigned char *map,uint32_t slot) {
    unsigned entry;unsigned char *b=rid_bucket(map,slot,&entry);if(!b) return 0xffffffffu;
    return (*(volatile uint32_t *)(b+0x18+(entry>>1)*4u)>>((entry&1u)*16u))&0xffffu;
}
static rid_counts_t rid_counts(unsigned char *map) {
    rid_counts_t c;memset(&c,0,sizeof(c));c.inserts=*(volatile uint64_t *)(map+RID_F_INSERTS);c.live=*(volatile uint32_t *)(map+RID_F_LIVE);c.free=*(volatile uint32_t *)(map+RID_F_FREE);
    c.generation=*(volatile uint32_t *)(map+RID_F_GENERATION);c.head=*(volatile uint32_t *)(map+RID_F_HEAD);c.tail=*(volatile uint32_t *)(map+RID_F_TAIL);return c;
}
/* Under the critical section: the ID the next allocation gets (AssignNewID, unless a new block is due first; free stays far above that). */
static uint64_t rid_next(unsigned char *map) {
    const uint32_t head=*(volatile uint32_t *)(map+RID_F_HEAD);
    return head?((uint64_t)(rid_slot_generation(map,head)&0xffffu)<<25)|head:0;
}
/* Under the critical section: head and tail end up identical on every client. 0 with rid_stage set: nothing changed. */
/* A second session in the same X4 (native_gate_again, test only, default off). The table outlives X4's main menu; rid_apply
 * wants a fresh one. rid_give_low, at the stop of a session: the slots the set skipped (head_before..base-1, never used) come
 * first in the list again, so what X4 makes until the next load, its start menu's world, lies below the agreed slot.
 * rid_again, at the next set: once nothing is alive from the agreed slot on, block 0 from the head is made fresh (in order,
 * generation 0) and the later blocks leave the table (EnsureFreeSlots then makes new ones in the same order; the old ones,
 * 11 MB each, stay allocated: again= kept). Something still alive there refuses (again_used, again= used): its slot would be
 * skipped on this client alone. An ID of the first session kept somewhere may name an object of the second: in a fresh X4 it
 * would name nothing. */
static int rid_again_on;
static uint32_t rid_low_given,rid_again_used,rid_again_blocks;
/* Test only (native_gate_again_evict, E1a 10 Dec): what the first session left alive from the agreed slot on (measured:
 * player 2's U::Player, a small ship, a satellite, a resource probe and animation state listeners, 8 on one client and 17
 * on the other) is taken out of the table instead of refusing: the slot is free again (its flags cleared, in the rebuilt
 * list), the object keeps its old ID. Safe only while nothing destroys such an object later (its Remove would hit the
 * generation of the slot's new owner). An experiment to see what else a second session meets, not a fix. */
static int rid_again_evict;
static uint32_t rid_again_evicted;
static int rid_give_low(unsigned char *map) {
    if(!rid_again_on || rid_mode!=RID_SET || !rid_skipped || rid_low_given) return 0;
    const uint32_t low=rid_head_before,high=rid_base-1u,head=*(volatile uint32_t *)(map+RID_F_HEAD);
    volatile uint64_t *l=rid_slot(map,low),*h=rid_slot(map,high),*n=head>high?rid_slot(map,head):NULL;
    if(!l || !h || !n || rid_slot_used(map,low) || rid_slot_used(map,high) || (uint32_t)*l || (uint32_t)(*h>>32)!=rid_base || (uint32_t)*n) return 0;
    *h=(*h&0xffffffffULL)|((uint64_t)head<<32);*n=(*n&0xffffffff00000000ULL)|high;
    *(volatile uint32_t *)(map+RID_F_HEAD)=low;*(volatile uint32_t *)(map+RID_F_FREE)+=rid_skipped;
    rid_low_given=rid_skipped;return 1;
}
static int rid_again(unsigned char *map,uint32_t base) {
    const rid_counts_t c=rid_counts(map);const uint32_t last=RID_BLOCK_LAST;
    rid_stage="again_head";if(!c.head || c.head>base || !rid_slot(map,c.head)) return 0;
    rid_stage="again_used";rid_again_used=rid_again_blocks=0;
    for(uint32_t slot=c.head;slot<=last;slot++) if(rid_slot_used(map,slot)) ++rid_again_used;
    for(unsigned b=1;b<32u;b++) {
        const unsigned char *at=*(unsigned char *volatile *)(map+RID_F_BLOCKS+b*8u);if(!at) continue;
        ++rid_again_blocks;
        for(uint32_t k=0;k<RID_BLOCK_BYTES/0x20u;k++) {const uint32_t f=*(const volatile uint32_t *)(at+k*0x20u+0x1cu)>>16;rid_again_used+=(f&1u)+((f>>4)&1u)+((f>>8)&1u);}
    }
    if(rid_again_used && !rid_again_evict) return 0;
    if(rid_again_used) {
        for(uint32_t slot=c.head;slot<=last;slot++) if(rid_slot_used(map,slot)) {
            unsigned entry;unsigned char *b=rid_bucket(map,slot,&entry);*(volatile uint32_t *)(b+0x1c)&=~(0xfu<<(entry*4u+16u));
        }
        *(volatile uint32_t *)(map+RID_F_LIVE)-=rid_again_used;rid_again_evicted=rid_again_used;rid_stage="again_evicted";
    }
    void *none=NULL;for(unsigned b=1;b<32u;b++) memcpy(map+RID_F_BLOCKS+b*8u,&none,8);
    for(uint32_t slot=c.head;slot<=last;slot++) {
        unsigned entry;unsigned char *b=rid_bucket(map,slot,&entry);
        *(uint64_t *)(b+entry*8u)=(slot==c.head?0ULL:(uint64_t)(slot-1u))|((uint64_t)(slot<last?slot+1u:0u)<<32);
        *(volatile uint32_t *)(b+0x18+(entry>>1)*4u)&=~(0xffffu<<((entry&1u)*16u));   /* the generation */
    }
    *(volatile uint32_t *)(map+RID_F_TAIL)=last;*(volatile uint32_t *)(map+RID_F_FREE)=last-c.head+1u;return 1;
}
static int rid_apply(unsigned char *map,uint32_t base) {
    if(rid_again_on && *(void *volatile *)(map+RID_F_BLOCKS) && *(void *volatile *)(map+RID_F_BLOCK1) && !rid_again(map,base)) return 0;
    const rid_counts_t c=rid_counts(map);const uint32_t last=RID_BLOCK_LAST;
    rid_stage="head_past_base";if(!c.head || c.head>base) return 0;
    rid_stage="block_layout";if(!*(void *volatile *)(map+RID_F_BLOCKS) || *(void *volatile *)(map+RID_F_BLOCK1)) return 0;
    rid_stage="free_count";
    if(c.free<last-c.head+1u) return 0;
    const uint32_t freed=c.free-(last-c.head+1u);
    /* The fresh run: every slot unused, generation 0, linked to its neighbours. */
    rid_stage="fresh_run";
    for(uint32_t slot=c.head;slot<=last;slot++) {
        const volatile uint64_t *p=rid_slot(map,slot);if(!p || rid_slot_used(map,slot) || rid_slot_generation(map,slot)) return 0;
        const uint64_t v=*p;const uint32_t prev=(uint32_t)v,next=(uint32_t)(v>>32);
        if(prev!=(slot==c.head?0u:slot-1u)) return 0;
        if(slot<last?next!=slot+1u:(freed?!next:next!=0u)) return 0;
    }
    /* Behind it: exactly the slots freed so far. */
    rid_stage="freed_run";
    if(freed?c.tail==last:c.tail!=last) return 0;
    uint32_t at=(uint32_t)(*rid_slot(map,last)>>32),seen=0;
    for(;at && seen<=freed;seen++) {
        const volatile uint64_t *p=rid_slot(map,at);if(!p || rid_slot_used(map,at)) return 0;
        if(!(uint32_t)(*p>>32) && at!=c.tail) return 0;
        at=(uint32_t)(*p>>32);
    }
    if(seen!=freed) return 0;
    volatile uint64_t *first=rid_slot(map,base),*end=rid_slot(map,last);
    *first&=0xffffffff00000000ULL; /* no previous slot */
    *end&=0xffffffffULL;           /* no next slot */
    *(volatile uint32_t *)(map+RID_F_HEAD)=base;*(volatile uint32_t *)(map+RID_F_TAIL)=last;*(volatile uint32_t *)(map+RID_F_FREE)=last-base+1u;
    rid_head_before=c.head;rid_cut=freed;rid_skipped=base-c.head;rid_stage="set";return 1;
}
/* Under the critical section: AssignNewID and Remove work on this list until rid_local_out. */
static void rid_local_in(unsigned char *map,const rid_local_t *list,rid_fields_t *shared) {
    shared->head=*(volatile uint32_t *)(map+RID_F_HEAD);shared->tail=*(volatile uint32_t *)(map+RID_F_TAIL);shared->free=*(volatile uint32_t *)(map+RID_F_FREE);
    *(volatile uint32_t *)(map+RID_F_HEAD)=list->head;*(volatile uint32_t *)(map+RID_F_TAIL)=list->tail;*(volatile uint32_t *)(map+RID_F_FREE)=list->free+RID_FREE_MIN;
}
static void rid_local_out(unsigned char *map,rid_local_t *list,const rid_fields_t *shared) {
    list->head=*(volatile uint32_t *)(map+RID_F_HEAD);list->tail=*(volatile uint32_t *)(map+RID_F_TAIL);list->free=*(volatile uint32_t *)(map+RID_F_FREE)-RID_FREE_MIN;
    *(volatile uint32_t *)(map+RID_F_HEAD)=shared->head;*(volatile uint32_t *)(map+RID_F_TAIL)=shared->tail;*(volatile uint32_t *)(map+RID_F_FREE)=shared->free;
}
static rid_local_t *rid_local_of(uint32_t slot) {
    if(!slot) return NULL;
    const uint32_t block=(slot-1u)>>20;
#ifndef RID_OWN_PLATFORM
    if(join_ids_built && block==RID_JOIN_BLOCK) return &join_ids_list;
#endif
    if(!rid_local_built) return NULL;
    return block==RID_LOCAL_UI_BLOCK?&rid_local[RID_ROUTE_UI]:block==RID_LOCAL_VIEW_BLOCK?&rid_local[RID_ROUTE_VIEW]:NULL;
}
/* Saved objects' removals, DEFAULT OFF (native_gate_runtime_ids_removes, a diagnostic; both gates, the same text):
 *   RUNTIME_IDS_REMOVE index= tick= saved= seq= thread=ui|main|other frames=
 * one row per Remove of an object that has a saved ID, after the seal, with the gate tick it ran in, its
 * place among this tick's removals of every object (seq), and the X4 return addresses (innermost first;
 * Windows RVAs, Linux VA - 0x400000). 22 Nov: a killed ship's crew left the object table one tick later on
 * Linux than on Windows, with the kill events delivered at the same tick on both; these rows name the
 * delete on each build. Read on the UI thread from a ring; writers take one slot each. */
#define RID_REMOVE_RING 1024u
typedef struct {uint64_t tick,saved;uint32_t seq,count;uint32_t frames[RID_FRAMES];unsigned char thread;} rid_remove_row_t;
static rid_remove_row_t rid_remove_ring[RID_REMOVE_RING];
static volatile LONG64 rid_remove_rows;
static volatile LONG rid_removes_on;
static volatile LONG64 rid_remove_seq;
static uint64_t rid_remove_tick;
static uint64_t world_identity_lookup(uint64_t runtime);
static unsigned rid_frames_of(void *caller,uint32_t *frames);
static void rid_remove_note(uint64_t id,void *caller) {
    const uint32_t seq=(uint32_t)InterlockedIncrement64(&rid_remove_seq);
    const uint64_t saved=world_identity_lookup(id);
    if(!saved) return;
    uint32_t frames[RID_STACK];const unsigned count=rid_frames_of(caller,frames);
    const DWORD thread=GetCurrentThreadId();
    const LONG64 index=InterlockedIncrement64(&rid_remove_rows)-1;
    rid_remove_row_t *r=&rid_remove_ring[(uint64_t)index%RID_REMOVE_RING];
    r->tick=rid_remove_tick;r->saved=saved;r->seq=seq;r->count=count;r->thread=(unsigned char)(thread==ui_thread?0u:thread==main_thread?1u:2u);
    memset(r->frames,0,sizeof(r->frames));memcpy(r->frames,frames,(count<RID_FRAMES?count:RID_FRAMES)*sizeof(*frames));
}
/* The gate boundary: the tick that the next removals belong to, their sequence from 0. */
__attribute__((unused)) static void rid_remove_frame(uint64_t tick) {rid_remove_tick=tick;InterlockedExchange64(&rid_remove_seq,0);}
__attribute__((unused)) static int rid_removes_arm(void) {
    if(!rid_mode || !rid_installed) return 0;
    InterlockedExchange(&rid_removes_on,1);return 1;
}
__attribute__((unused)) static int rid_remove_row(uint64_t index,char *out,size_t capacity) {
    const LONG64 count=InterlockedCompareExchange64(&rid_remove_rows,0,0);int n;
    if((LONG64)index>=count) return 0;
    if(count>(LONG64)RID_REMOVE_RING && index<(uint64_t)(count-(LONG64)RID_REMOVE_RING))
        return (n=snprintf(out,capacity,"index=%llu evicted=1",(unsigned long long)index))>0 && (size_t)n<capacity?n:0;
    const rid_remove_row_t *r=&rid_remove_ring[index%RID_REMOVE_RING];
    static const char *const threads[3]={"ui","main","other"};
    n=snprintf(out,capacity,"index=%llu tick=%llu saved=%016llx seq=%u thread=%s frames=",(unsigned long long)index,(unsigned long long)r->tick,
        (unsigned long long)r->saved,r->seq,threads[r->thread<3?r->thread:2]);
    for(unsigned i=0;n>0 && (size_t)n<capacity && i<RID_FRAMES;i++) n+=snprintf(out+n,capacity-(size_t)n,"%s%x",i?",":"",r->frames[i]);
    return n>0 && (size_t)n<capacity?n:0;
}
/* Do the clients free the same shared slots in the same span of steps? The question deterministic recycling stands on (a slot
 * may come back only if every client freed it before the same step). A diagnostic of the status row, on with set mode, that
 * changes nothing: every dropped shared slot at or above the agreed base adds (slot, its new generation) to an order-free sum;
 * every RID_FREE_EPOCH steps rid_frame folds the epoch's count and sum into fdigest=, a rolling digest like digest=. Two
 * clients' rows of the same step with the same fdigest= freed the same slots in every epoch so far; the first row that differs
 * names the epoch (fepoch=<index>:<frees in it>). Frees between boundaries count to the next step (rid_remove_frame).
 * Under the map's critical section. */
#define RID_FREE_EPOCH 600u
static uint64_t rid_free_total,rid_free_sum,rid_free_digest,rid_free_epoch;
static uint32_t rid_free_count,rid_free_last;
static void rid_free_note(unsigned char *map,uint32_t slot) {
    if(slot<rid_base) return;   /* a process's own object from before the arm */
    rid_free_sum+=lockstep_mix(((uint64_t)rid_slot_generation(map,slot)<<25)|slot);++rid_free_count;++rid_free_total;
}
static void rid_free_close(uint64_t tick) {
    if(tick%RID_FREE_EPOCH) return;
    rid_free_digest=lockstep_mix(lockstep_mix(rid_free_digest^tick)^rid_free_sum^((uint64_t)rid_free_count<<40));
    rid_free_epoch=tick/RID_FREE_EPOCH;rid_free_last=rid_free_count;rid_free_sum=0;rid_free_count=0;
}
/* Recycling of the shared slots, DEFAULT OFF (native_gate_runtime_ids_recycle; set mode, the protocol 3 input wire).
 *
 * Why. Set mode hands every shared slot out once, so a session ends when the head reaches the limit (above: 3.5 to 11 hours).
 * A freed slot cannot simply come back: frees do not land at the same step on every client (in one game a batch of about 480
 * came 1,500 to 2,000 steps later on one client than on the other; X4 deletes some objects late, from what holds a reference
 * to them), so a slot reused at the step it was freed would part the clients at its next allocation. A slot may come back only
 * when every client has freed it, and every client must put it back at the same step, at the same place of the list.
 *
 * How. Every shared slot at or above the agreed base that Remove drops (the wrapper below) goes into this client's pending pool
 * with its new generation. Rounds of RRC_ROUND steps:
 *  - Freeze, at the gate boundary of a multiple of RRC_ROUND while no round is open: every pending (slot, generation) that is
 *    offered this round (below) goes into this client's table, an invertible Bloom table (RRC_GROUPS groups of RRC_CELLS cells;
 *    a cell holds a count, the XOR of the keys and the XOR of a 48-bit check of the keys; each key in one cell of each third of
 *    its group; the group of a key changes with the round, so keys that failed together are split up the next time).
 *  - Exchange: the table rides this client's input blob, a few cells a step (section 'ids', kind 0x49, offered after every
 *    input of the simulation; lockstep_hit_claims.h INPUT_KIND_IDS). The relays carry blobs unread: no relay or server change.
 *  - Decide, at the admission (every client the identical blobs) at which every slot that plays (the relay's stand-ins for a
 *    dropped or absent slot excepted: noct_silent_slots) has sent its whole table: for each group, the table of the lowest
 *    playing slot minus each other playing slot's table is peeled into the keys that differ. A group whose peels all come out
 *    empty is agreed; the union U of the keys that differ is known. Every client decides the same from the same cells.
 *  - Link, at the boundary RRC_LINK_DELAY steps later: every frozen pending key of an agreed group that is not in U goes back on
 *    the shared list in front of its head, in slot order. That set is the intersection of every playing client's frozen pending set (x in
 *    one client's set and not in U is in the lowest slot's set, hence in every set), so it is the same on every client, linked
 *    at the same boundary in the same order: the list, every later ID and every generation stay equal.
 * What does not agree stays pending (a late free joins a later round), a group whose difference is too large to peel waits for
 * a later round: the session only loses slots, it never parts.
 * Run A (9 Dec, two clients, 150 ms) released nothing with every pending key in every table: at its steps 47-49 client 2 alone
 * freed 768 shared slots of the load that client 1 freed only in part, and later; those strays were offered in every round and
 * left every group more differences than it peels, for good. The per-epoch free counts otherwise differed by 0-22 of ~22,000.
 * So (every rule the same on every client: it follows from the decisions, which are the same):
 *  - Disputes: every key a decision finds in U is set aside on every client (rrc dispute list): not offered for RRC_AGE rounds,
 *    then again (a straggler has been freed everywhere by then and goes through), after a second difference for twice as long,
 *    after RRC_STRIKES differences for good (a client that holds it drops it from its pool; one that frees it later never
 *    offers it). A stray costs one cell in one round instead of every round. Ageing the whole pool would not help: a key
 *    freed late on one client straddles exactly one round's cut whatever the age.
 *  - Load level: when more than a quarter of a decision's groups fail, the next rounds offer only the keys of one residue of
 *    2^level by a hash of the key (rotating with the round, so every key gets its turn), level up to RRC_LEVEL_MAX; a round
 *    whose groups all agree lowers it again. A batch of any size drains in a few rounds; a smaller table never stalls.
 * Neither rule touches the proof (what is linked is a frozen offered key of an agreed group not in U: the intersection), so a
 * client whose list or level differed would only hold slots back. A slot comes back with the generation Remove gave it, so a stale ID of its last object is no longer found (Find checks
 * the generation, as in single player). Nothing below the base (a process's own objects from before the arm) is recycled.
 * The head takes the slots linked back first (they go in front of it) and fresh slots only while too few came back; a new block
 * comes only when fewer than RID_FREE_MIN are free, so the highest slot ever handed out (status high=; the limit's test) stays
 * near what the session holds (its live objects and what is pending) and stops climbing while rounds agree. Status: high= and recycle=round:phase:released:pending:kept:failed in RUNTIME_IDS, the whole state in
 * RUNTIME_IDS_RECYCLE; the receipt RIDS_1|round|phase|agreed groups|keys that differ|decided tick joins the declared state.
 * Hot join: a round is not frozen while a join is under way (rrc hold_until), and the join package carries the state
 * (lockstep_join_ids.h). Memory: 12 bytes a pending slot, at most RRC_POOL_MAX (a free past it is dropped, as before); 16 bytes a
 * disputed key, at most RRC_DISPUTE_MAX. Wire: RRC_TOTAL cells of RRC_CELL_BYTES a round (21.5 KB), RRC_PER_STEP a step at most
 * (120 bytes of the 240-byte blob, for about 200 steps of each 600; the multiplexer gives the cells only the room left). */
#define RRC_ROUND 600u
#define RRC_GROUPS 16u
#define RRC_SUB 32u                         /* cells in each third of a group: a group peels about 65 differing keys */
#define RRC_CELLS (3u*RRC_SUB)              /* per group */
#define RRC_TOTAL (RRC_GROUPS*RRC_CELLS)    /* a client's table */
#define RRC_CELL_BYTES 14u                  /* count u16, key 48 bits, check 48 bits; little endian */
#define RRC_HEAD_BYTES 8u                   /* version, round u32, first cell u16, cells u8 */
#define RRC_VERSION 1u
#define RRC_PER_STEP 8u                     /* cells in one step's section at most */
#define RRC_LINK_DELAY 2u
#define RRC_RESEND 32u                      /* steps after the last proposal before a cell not admitted is sent again */
#define RRC_CLIENTS 8u
#define RRC_UNION_MAX (RRC_CLIENTS*RRC_TOTAL)
#define RRC_POOL_MAX (1u<<22)
/* Rounds a freed key waits before its first offer. Agreed keys go back in front of the head, so the slots that cycle are the ones
 * in flight: a slot comes back every (its object's life + RRC_WAIT + about 1.5 rounds), whatever the pace, and its 16-bit
 * generation wraps after 65,536 of those (as in single player: Remove counts generations modulo 2^16; a stale ID then finds the
 * slot's new object). With 0 that was ~900 steps a turn: the first wrap after ~59 M steps = ~550 hours at 30 steps/s; with 4,
 * 65,536 x 600 x 5.5 steps = ~2,000 hours (the owner's target, 10 Dec: a 1000-hour game). Cost: the pool holds 4 more rounds of
 * frees (12 bytes each: 15 MB at 234 a step) and high= rises by as many slots (~100 k at 43 a step, ~560 k at 234). Every
 * client counts it from its own free; a client that freed later offers later: a difference like any late free (disputes). */
#define RRC_WAIT 4u
#define RRC_FORGET 64u                      /* rounds a key stays pending before this client forgets it (a backstop: disputes do it) */
#define RRC_AGE 4u                          /* rounds a disputed key is not offered; twice as long after its second difference */
#define RRC_STRIKES 3u                      /* differences after which a key is set aside for good */
#define RRC_DISPUTE_KEEP 16u                /* rounds a dispute is remembered after its age ran out */
#define RRC_DISPUTE_MAX (1u<<20)
#define RRC_BANNED 0xffffffffu
#define RRC_LEVEL_MAX 4u                    /* the most a load level divides the offered keys: by 16 */
#define RRC_OFFERED 1u
#define RRC_MASK48 0xffffffffffffULL
enum {RRC_IDLE,RRC_SENDING,RRC_DECIDED};
typedef struct {uint16_t count;uint64_t key,check;} rrc_cell;
typedef struct {uint32_t slot,round;uint16_t gen,flags;} rrc_item;   /* round: the first round whose freeze may hold it; flags: RRC_OFFERED */
typedef struct {uint64_t key;uint32_t until;uint16_t strikes,pad;} rrc_dispute;   /* until: the first round it is offered again (RRC_BANNED: never) */
typedef struct {
    int on;unsigned own_slot;                       /* this client's wire slot, 1-based */
    uint32_t round,phase,cursor,last_first,last_count,ok_mask,uni_n,pool_n,pool_cap,take_cap,forget,wait;  /* wait: RRC_WAIT */
    uint64_t frozen_tick,sent_tick,last_tick,decided_tick,link_at,hold_until;
    uint64_t join_t,join_end;uint32_t join_open;    /* a hot join under way: no freeze after its save step join_t (rrc_join_open) */
    rrc_cell own[RRC_TOTAL],recv[RRC_CLIENTS][RRC_TOTAL];
    unsigned char have[RRC_CLIENTS][RRC_TOTAL];uint32_t got[RRC_CLIENTS];
    uint64_t uni[RRC_UNION_MAX];
    rrc_item *pool,*take;
    uint64_t frees,released,kept,overflow,late,rounds,decisions,groups_ok,groups_failed,pool_peak,forgotten;
    rrc_dispute *disp;uint32_t disp_n,disp_cap,banned,level;  /* the dispute list (by key) and the load level: the same on every client */
    uint32_t offered,last_ok;                                 /* keys in this client's table of the round frozen last; agreed groups of the last decision */
    uint32_t link_round,link_offered,linked,held;             /* the round linked last: its keys offered, linked back, held (offered, not linked) */
    uint64_t disputes,dropped;                                /* keys set aside so far; pool keys dropped for good */
    const char *stage;
} rrc_t;
static rrc_t rrc_main;
static rrc_t *rrc=&rrc_main;     /* tests point it at a simulated client's */
static uint32_t rid_high;        /* the highest shared slot the head has stood on at a boundary */
static uint64_t rrc_key(uint32_t slot,uint32_t gen) {return ((uint64_t)(gen&0xffffu)<<25)|(slot&0x1ffffffu);}
static uint64_t rrc_check(uint64_t key) {return lockstep_mix(key^0x5249445343484bULL)&RRC_MASK48;}
static unsigned rrc_group(uint64_t key,uint32_t round) {return (unsigned)(lockstep_mix(key*0x9e3779b97f4a7c15ULL^0x52494447ULL^(uint64_t)round*0xc2b2ae3d27d4eb4fULL)%RRC_GROUPS);}
/* Offered in round under the load level: every key at level 0, else the keys of this round's residue of 2^level. */
static int rrc_share(uint64_t key,uint32_t round,uint32_t level) {
    const uint32_t mask=(1u<<(level<RRC_LEVEL_MAX?level:RRC_LEVEL_MAX))-1u;
    return ((uint32_t)lockstep_mix(key^0x5249444c564cULL)&mask)==(round&mask);
}
/* The dispute of key, or NULL (the list is sorted by key). */
static rrc_dispute *rrc_dispute_of(const rrc_t *r,uint64_t key) {
    uint32_t lo=0,hi=r->disp_n;
    while(lo<hi) {const uint32_t mid=lo+(hi-lo)/2u;if(r->disp[mid].key<key) lo=mid+1u;else hi=mid;}
    return lo<r->disp_n && r->disp[lo].key==key?&r->disp[lo]:NULL;
}
static unsigned rrc_cell_of(uint64_t key,unsigned third) {return third*RRC_SUB+(unsigned)(lockstep_mix(key^(0x5249444300ULL+third))%RRC_SUB);}
/* A key into (sign 1) or out of (-1) one group's cells. */
static void rrc_toggle(rrc_cell *cells,uint64_t key,int sign) {
    const uint64_t check=rrc_check(key);
    for(unsigned i=0;i<3u;i++) {rrc_cell *c=&cells[rrc_cell_of(key,i)];c->count=(uint16_t)(c->count+sign);c->key^=key;c->check^=check;}
}
/* Group g of table a minus table b, peeled: every key in one and not the other appended to out (at most cap). 1 when the
 * difference peels to empty (agreed); 0 when it does not or out is full. The same cells give the same answer on every client. */
static int rrc_decode(const rrc_cell *a,const rrc_cell *b,unsigned g,uint32_t round,uint64_t *out,uint32_t *n,uint32_t cap) {
    rrc_cell d[RRC_CELLS];
    for(unsigned i=0;i<RRC_CELLS;i++) {d[i].count=(uint16_t)(a[i].count-b[i].count);d[i].key=a[i].key^b[i].key;d[i].check=a[i].check^b[i].check;}
    for(int progress=1;progress;) {
        progress=0;
        for(unsigned i=0;i<RRC_CELLS;i++) {
            const int16_t count=(int16_t)d[i].count;const uint64_t key=d[i].key;
            if((count!=1 && count!=-1) || !key || key>>41 || !(key&0x1ffffffu) || d[i].check!=rrc_check(key) || rrc_group(key,round)!=g) continue;
            unsigned third=0;while(third<3u && rrc_cell_of(key,third)!=i) ++third;
            if(third==3u) continue;                 /* not one of its own cells: a mixed cell that only looks pure */
            if(*n>=cap) return 0;
            out[(*n)++]=key;rrc_toggle(d,key,-count);progress=1;
        }
    }
    for(unsigned i=0;i<RRC_CELLS;i++) if(d[i].count || d[i].key || d[i].check) return 0;
    return 1;
}
static int rrc_u64_order(const void *a,const void *b) {const uint64_t x=*(const uint64_t*)a,y=*(const uint64_t*)b;return x<y?-1:x>y;}
static int rrc_slot_order(const void *a,const void *b) {const uint32_t x=((const rrc_item*)a)->slot,y=((const rrc_item*)b)->slot;return x<y?-1:x>y;}
/* Under the map's critical section (Remove's wrapper): a dropped shared slot into the pending pool. */
static void rrc_note(rrc_t *r,unsigned char *map,uint32_t slot) {
    if(!r->on || slot<rid_base) return;
    ++r->frees;
    if(r->pool_n==r->pool_cap) {
        uint32_t cap=r->pool_cap?r->pool_cap*2u:65536u;if(cap>RRC_POOL_MAX) cap=RRC_POOL_MAX;
        rrc_item *grown=cap>r->pool_cap?(rrc_item*)realloc(r->pool,(size_t)cap*sizeof(*grown)):NULL;
        if(!grown) {++r->overflow;return;}
        r->pool=grown;r->pool_cap=cap;
    }
    r->pool[r->pool_n].slot=slot;r->pool[r->pool_n].round=r->round+1u;r->pool[r->pool_n].gen=(uint16_t)(rid_slot_generation(map,slot)&0xffffu);r->pool[r->pool_n].flags=0;
    if(++r->pool_n>r->pool_peak) r->pool_peak=r->pool_n;
}
/* At a boundary, no round open: every pending key offered this round into this client's table (not one set aside, and of the
 * load level's share); a key set aside for good leaves the pool. */
static void rrc_freeze(rrc_t *r,uint64_t tick) {
    ++r->round;++r->rounds;memset(r->own,0,sizeof(r->own));
    /* Forget what has waited RRC_FORGET rounds: a removal from one client's set keeps the release the intersection, so this needs
     * no agreement. A backstop only: a key that differs is set aside by its dispute long before. */
    uint32_t keep=0,offered=0;
    for(uint32_t i=0;i<r->pool_n;i++) {
        rrc_item it=r->pool[i];const uint64_t key=rrc_key(it.slot,it.gen);
        if(r->forget && it.round+r->forget<=r->round) {++r->forgotten;continue;}
        const rrc_dispute *d=r->disp_n?rrc_dispute_of(r,key):NULL;
        if(d && d->until==RRC_BANNED) {++r->dropped;continue;}
        it.flags=0;
        if(it.round+r->wait<=r->round && (!d || d->until<=r->round) && rrc_share(key,r->round,r->level)) {rrc_toggle(r->own+rrc_group(key,r->round)*RRC_CELLS,key,1);it.flags=RRC_OFFERED;++offered;}
        r->pool[keep++]=it;
    }
    r->pool_n=keep;r->offered=offered;
    memset(r->recv,0,sizeof(r->recv));memset(r->have,0,sizeof(r->have));memset(r->got,0,sizeof(r->got));
    r->cursor=r->last_first=r->last_count=0;r->sent_tick=r->last_tick=0;r->ok_mask=0;r->uni_n=0;
    r->frozen_tick=tick;r->phase=RRC_SENDING;
}
/* At the boundary link_at: the decided round's agreed keys onto the shared list in front of the head, in slot order; the rest
 * stays pending. */
static int rrc_link(rrc_t *r,unsigned char *map) {
    uint32_t keep=0,take=0;
    if(r->take_cap<r->pool_n) {
        rrc_item *grown=(rrc_item*)realloc(r->take,(size_t)(r->pool_n?r->pool_n:1u)*sizeof(*grown));
        if(!grown) {r->stage="recycle_memory";return 0;}
        r->take=grown;r->take_cap=r->pool_n;
    }
    for(uint32_t i=0;i<r->pool_n;i++) {
        rrc_item it=r->pool[i];const uint64_t key=rrc_key(it.slot,it.gen);
        const int offered=(it.flags&RRC_OFFERED)!=0,agreed=offered && (r->ok_mask>>rrc_group(key,r->round)&1u);
        it.flags=0;
        if(agreed && !(r->uni_n && bsearch(&key,r->uni,r->uni_n,sizeof(*r->uni),rrc_u64_order))) r->take[take++]=it;
        else {if(agreed) ++r->kept;r->pool[keep++]=it;}
    }
    r->pool_n=keep;r->link_round=r->round;r->link_offered=r->offered;r->linked=take;r->held=r->offered>take?r->offered-take:0u;
    qsort(r->take,take,sizeof(*r->take),rrc_slot_order);
    /* In front of the head, in slot order: the next allocations take slots linked back before any fresh slot, so the highest slot
     * the head stands on (high=, the limit's measure) stays near what the session really holds instead of running to the end of
     * its block first (the tail, behind every fresh slot, did that: 0.5-0.7 M slots past a 1.5 M load). */
    const uint32_t head=*(volatile uint32_t *)(map+RID_F_HEAD);volatile uint64_t *h=head?rid_slot(map,head):NULL;
    if(take && head && !h) {r->stage="recycle_slot";return 0;}
    for(uint32_t i=0;i<take;i++) {
        const uint32_t slot=r->take[i].slot;volatile uint64_t *p=rid_slot(map,slot);
        /* Off every list since its free: unused, of its generation. Anything else is a broken model: stop, never guess. */
        if(!p || rid_slot_used(map,slot) || rid_slot_generation(map,slot)!=r->take[i].gen) {r->stage="recycle_slot";return 0;}
    }
    for(uint32_t i=0;i<take;i++) {
        const uint32_t slot=r->take[i].slot,prev=i?r->take[i-1].slot:0u,next=i+1u<take?r->take[i+1].slot:head;
        *rid_slot(map,slot)=(uint64_t)prev|((uint64_t)next<<32);
        ++r->released;
    }
    if(take) {
        const uint32_t first=r->take[0].slot,last=r->take[take-1].slot;
        if(h) *h=(*h&0xffffffff00000000ULL)|last;else *(volatile uint32_t *)(map+RID_F_TAIL)=last;   /* an empty list: the run is all of it */
        *(volatile uint32_t *)(map+RID_F_HEAD)=first;*(volatile uint32_t *)(map+RID_F_FREE)+=take;
    }
    return 1;
}
/* Under the map's critical section at the gate boundary of tick (rid_frame): link a decided round, then freeze the next. */
static int rrc_frame(rrc_t *r,unsigned char *map,uint64_t tick) {
    if(!r->on) return 1;
    if(r->phase==RRC_DECIDED && tick>=r->link_at) {if(!rrc_link(r,map)) return 0;r->phase=RRC_IDLE;}
    const int joining=r->join_open && tick>r->join_t && tick<r->join_end;
    if(r->phase==RRC_IDLE && tick && !(tick%RRC_ROUND) && tick>=r->hold_until && !joining) rrc_freeze(r,tick);
    return 1;
}
__attribute__((unused)) static int rrc_hex(const char *h,size_t bytes,unsigned char *out) {
    for(size_t i=0;i<bytes;i++) {
        unsigned v=0;
        for(unsigned k=0;k<2u;k++) {const char c=h[2*i+k];const unsigned d=c>='0'&&c<='9'?(unsigned)(c-'0'):c>='a'&&c<='f'?(unsigned)(c-'a'+10):16u;if(d>15u) return 0;v=v<<4|d;}
        out[i]=(unsigned char)v;
    }
    return 1;
}
__attribute__((unused)) static void rrc_cell_put(unsigned char *b,const rrc_cell *c) {
    b[0]=(unsigned char)c->count;b[1]=(unsigned char)(c->count>>8);
    for(unsigned i=0;i<6u;i++) {b[2+i]=(unsigned char)(c->key>>(8*i));b[8+i]=(unsigned char)(c->check>>(8*i));}
}
__attribute__((unused)) static void rrc_cell_get(const unsigned char *b,rrc_cell *c) {
    c->count=(uint16_t)(b[0]|b[1]<<8);c->key=c->check=0;
    for(unsigned i=0;i<6u;i++) {c->key|=(uint64_t)b[2+i]<<(8*i);c->check|=(uint64_t)b[8+i]<<(8*i);}
}
/* This client's section for the proposal of tick, within budget hex characters: the next cells of its frozen table (after the
 * last one sent; once all are sent, the first one not yet admitted, every RRC_RESEND steps). 0: nothing to send. */
__attribute__((unused)) static int rrc_report_text(rrc_t *r,unsigned char *map,uint64_t tick,size_t budget,char *out,size_t cap) {
    if(!r->on || !r->own_slot || r->own_slot>RRC_CLIENTS || !map) return 0;
    CRITICAL_SECTION *lock=(CRITICAL_SECTION*)(map+0x10);EnterCriticalSection(lock);
    int n=0;
    if(r->phase==RRC_SENDING) {
        const unsigned own=r->own_slot-1u;uint32_t first=r->cursor;int go=1;
        if(first>=RRC_TOTAL) {
            first=0;while(first<RRC_TOTAL && r->have[own][first]) ++first;
            go=first<RRC_TOTAL && tick>=r->sent_tick+RRC_RESEND;
        }
        const size_t room=budget/2u>RRC_HEAD_BYTES?(budget/2u-RRC_HEAD_BYTES)/RRC_CELL_BYTES:0u;
        uint32_t count=RRC_TOTAL-first<RRC_PER_STEP?RRC_TOTAL-first:RRC_PER_STEP;if(count>room) count=(uint32_t)room;
        if(go && count && cap>2u*(RRC_HEAD_BYTES+count*RRC_CELL_BYTES)) {
            unsigned char b[RRC_HEAD_BYTES+RRC_PER_STEP*RRC_CELL_BYTES];
            b[0]=RRC_VERSION;for(unsigned i=0;i<4u;i++) b[1+i]=(unsigned char)(r->round>>(8*i));
            b[5]=(unsigned char)first;b[6]=(unsigned char)(first>>8);b[7]=(unsigned char)count;
            for(uint32_t i=0;i<count;i++) rrc_cell_put(b+RRC_HEAD_BYTES+i*RRC_CELL_BYTES,&r->own[first+i]);
            const size_t bytes=RRC_HEAD_BYTES+count*RRC_CELL_BYTES;
            for(size_t i=0;i<bytes;i++) snprintf(out+2*i,3,"%02x",b[i]);
            n=(int)(2u*bytes);
            r->last_first=first;r->last_count=count;r->last_tick=tick;r->sent_tick=tick;
            if(first+count>r->cursor) r->cursor=first+count;
        }
    }
    LeaveCriticalSection(lock);return n;
}
/* The multiplexer dropped the proposal of tick (the blob was full): its cells go again. */
__attribute__((unused)) static void rrc_refused(rrc_t *r,uint64_t tick) {
    if(r->on && tick==r->last_tick && r->last_count && r->last_first<r->cursor) r->cursor=r->last_first;
}
/* After a decision, from U (the same on every client): each key that differed set aside for RRC_AGE rounds, twice that after its
 * second difference, for good after RRC_STRIKES; a dispute whose age ran out RRC_DISPUTE_KEEP rounds ago is forgotten (it went
 * through, or its slot is gone). Out of memory or full: the keys stay offered (only slower). */
static void rrc_disputes(rrc_t *r) {
    if(!r->uni_n && !r->disp_n) return;
    const uint32_t want=r->disp_n+r->uni_n;
    rrc_dispute *out=want?(rrc_dispute*)malloc((size_t)want*sizeof(*out)):NULL;
    if(!out) return;
    uint32_t n=0,i=0,j=0,banned=0;
    while(i<r->disp_n || j<r->uni_n) {
        rrc_dispute d;
        if(j>=r->uni_n || (i<r->disp_n && r->disp[i].key<r->uni[j])) {
            d=r->disp[i++];
            if(d.until!=RRC_BANNED && d.until+RRC_DISPUTE_KEEP<r->round) continue;
        } else {
            if(i<r->disp_n && r->disp[i].key==r->uni[j]) d=r->disp[i++];
            else {if(n>=RRC_DISPUTE_MAX) {++j;continue;} d.key=r->uni[j];d.strikes=0;d.pad=0;}
            ++j;++d.strikes;++r->disputes;
            d.until=d.strikes>=RRC_STRIKES?RRC_BANNED:r->round+(RRC_AGE<<(d.strikes-1u));
        }
        banned+=d.until==RRC_BANNED;out[n++]=d;
    }
    free(r->disp);r->disp=out;r->disp_n=n;r->disp_cap=want;r->banned=banned;
}
/* Every client decides the same from the same cells: the union of what differs, the agreed groups. */
__attribute__((unused)) static void rrc_decide(rrc_t *r,unsigned playing,uint64_t tick) {
    unsigned ref=0;while(!(playing>>ref&1u)) ++ref;
    r->uni_n=0;r->ok_mask=0;
    for(unsigned g=0;g<RRC_GROUPS;g++) {
        const uint32_t start=r->uni_n;int ok=1;
        for(unsigned j=0;j<RRC_CLIENTS && ok;j++) if(j!=ref && (playing>>j&1u))
            ok=rrc_decode(r->recv[ref]+g*RRC_CELLS,r->recv[j]+g*RRC_CELLS,g,r->round,r->uni,&r->uni_n,RRC_UNION_MAX);
        if(ok) {r->ok_mask|=1u<<g;++r->groups_ok;} else {r->uni_n=start;++r->groups_failed;}
    }
    qsort(r->uni,r->uni_n,sizeof(*r->uni),rrc_u64_order);
    uint32_t w=0;for(uint32_t i=0;i<r->uni_n;i++) if(!w || r->uni[w-1]!=r->uni[i]) r->uni[w++]=r->uni[i];
    r->uni_n=w;r->decided_tick=tick;r->link_at=tick+RRC_LINK_DELAY;r->phase=RRC_DECIDED;++r->decisions;
    unsigned ok=0;for(unsigned g=0;g<RRC_GROUPS;g++) ok+=r->ok_mask>>g&1u;
    r->last_ok=ok;
    if((RRC_GROUPS-ok)*4u>RRC_GROUPS) {if(r->level<RRC_LEVEL_MAX) ++r->level;}
    else if(ok==RRC_GROUPS && r->level) --r->level;
    rrc_disputes(r);
}
/* The admission of tick (every client the identical blobs): payloads are the slots' 'ids' sections, comma separated ('' none);
 * silent: bit k-1 for a slot that does not play (noct_silent_slots). The receipt joins the declared state; 0 refuses a payload
 * that is not one (the same on every client). */
__attribute__((unused)) static int rrc_agree_text(rrc_t *r,unsigned char *map,uint64_t tick,unsigned clients,const char *payloads,unsigned silent,char *out,size_t cap) {
    if(!r->on || !map || !payloads || clients<1 || clients>RRC_CLIENTS) return 0;
    CRITICAL_SECTION *lock=(CRITICAL_SECTION*)(map+0x10);EnterCriticalSection(lock);
    const char *at=payloads;int ok=1;
    for(unsigned k=0;k<clients && ok;k++) {
        const size_t n=strcspn(at,",");
        if(n) {
            unsigned char b[RRC_HEAD_BYTES+255u];
            ok=!(n%2u) && n/2u>=RRC_HEAD_BYTES && n/2u<=sizeof(b) && rrc_hex(at,n/2u,b) && b[0]==RRC_VERSION;
            const uint32_t round=ok?(uint32_t)b[1]|(uint32_t)b[2]<<8|(uint32_t)b[3]<<16|(uint32_t)b[4]<<24:0u,first=ok?(uint32_t)(b[5]|b[6]<<8):0u,count=ok?b[7]:0u;
            ok=ok && count && n/2u==RRC_HEAD_BYTES+count*RRC_CELL_BYTES && first+count<=RRC_TOTAL;
            if(ok && (round!=r->round || r->phase!=RRC_SENDING)) ++r->late;   /* a round already decided: nothing to add */
            else if(ok) for(uint32_t i=0;i<count;i++) if(!r->have[k][first+i]) {
                rrc_cell_get(b+RRC_HEAD_BYTES+i*RRC_CELL_BYTES,&r->recv[k][first+i]);r->have[k][first+i]=1;++r->got[k];
            }
        }
        at+=n;
        if(ok && k+1<clients) {if(*at!=',') ok=0;else ++at;}
    }
    if(ok && *at) ok=0;
    if(ok && r->phase==RRC_SENDING) {
        const unsigned playing=~silent&((1u<<clients)-1u);int all=playing!=0;
        for(unsigned k=0;k<clients && all;k++) if(playing>>k&1u) all=r->got[k]==RRC_TOTAL;
        if(all) rrc_decide(r,playing,tick);
    }
    int n=0;
    if(ok) {
        uint64_t h=0;for(uint32_t i=0;i<r->uni_n;i++) h=lockstep_mix(h^r->uni[i]);
        n=snprintf(out,cap,"RIDS_1|%u|%u|%x|%u|%llu|%016llx",r->round,r->phase,r->ok_mask,r->uni_n,(unsigned long long)r->decided_tick,(unsigned long long)h);
    }
    LeaveCriticalSection(lock);
    return n>0 && (size_t)n<cap?n:0;
}
/* gate.runtime_ids_recycle(slot): set mode, before the seal. */
__attribute__((unused)) static int rrc_arm(rrc_t *r,unsigned own_slot) {
    if(r->on) return r->own_slot==own_slot;
    if(rid_mode!=RID_SET || rid_sealed || !own_slot || own_slot>RRC_CLIENTS) {r->stage="recycle_phase";return 0;}
    r->own_slot=own_slot;r->forget=RRC_FORGET;r->wait=RRC_WAIT;r->stage="on";r->on=1;return 1;
}
/* A new session in this process (a second load): nothing pending carries over. */
__attribute__((unused)) static void rrc_reset(rrc_t *r) {
    free(r->pool);free(r->take);free(r->disp);memset(r,0,sizeof(*r));r->stage="off";
}
/* Hot join. A joiner must come out of its admission with the session's shared list (the same slots in the same order, with
 * their generations), a pending pool and the round's state, or its next IDs and its later releases part. rrc_join_export, on a
 * session client right after the boundary of the join's step T (join_boundary runs after rid_frame): the round's state (its own
 * frozen table, every slot's admitted cells, a decision not yet linked), this client's pending pool, and the list from head to
 * tail with every slot's generation. rrc_join_import, on the joiner at its admission (its saved objects already at their slots,
 * every block up to `blocks` appended): the pool and the list rebuilt in that order on slots its load left unused, the
 * generations written, the state taken over; its own slot's table is the saver's (the same frozen set), sent again from cell 0
 * if the round is still open. A round frozen between T and the joiner's handover would hold frees the joiner has not seen (an
 * object the save leaves out, which the session frees and the joiner never had; a straggler of the joiner's): while its slot
 * does not play, its table is not compared, and it would link other slots than the session. So no round freezes after T until
 * the handover H (rrc_join_open at the SAVE_AT, rrc_join_close at the HANDOVER with H+1 or at the ABORT: records every client
 * applies at the same tick, the joiner too in its catch-up; the joiner takes the open hold over with this state). A round open
 * at T may still decide while the joiner is silent: its frozen set is the saver's, imported here, so it links the same slots.
 * A hold not closed within RRC_JOIN_HOLD steps of T (a join that died without its ABORT) ends by itself on every client.
 * The dispute list and the load level come along (the joiner offers what the others offer).
 * Format, little endian: "RRC2" | round, phase, ok_mask, uni_n u32 | frozen, decided, link_at, hold_until, join_t, join_end u64 |
 * join_open u32 | released, rounds,
 * decisions, groups agreed, groups failed u64 (the same on every client) | high, blocks u32 | level, offered u32 |
 * own table | per slot: got u32, have bits (RRC_TOTAL/8 bytes), table | uni_n keys u64 | dispute count u32, (key u64, until u32,
 * strikes u16) each | pool count u32, (slot u32, round u32, gen u16, flags u16) each | list count u32, (slot u32, gen u16) each.
 * A table is RRC_TOTAL cells of RRC_CELL_BYTES. */
typedef struct {unsigned char *b;size_t n,cap;int failed;} rrc_buf;
__attribute__((unused)) static void rrc_put(rrc_buf *o,const void *p,size_t n) {
    if(o->failed) return;
    if(o->n+n>o->cap) {size_t cap=o->cap?o->cap:4096u;while(cap<o->n+n) cap*=2u;unsigned char *grown=(unsigned char*)realloc(o->b,cap);if(!grown) {o->failed=1;return;}o->b=grown;o->cap=cap;}
    memcpy(o->b+o->n,p,n);o->n+=n;
}
__attribute__((unused)) static void rrc_put32(rrc_buf *o,uint32_t v) {unsigned char b[4]={(unsigned char)v,(unsigned char)(v>>8),(unsigned char)(v>>16),(unsigned char)(v>>24)};rrc_put(o,b,4);}
__attribute__((unused)) static void rrc_put64(rrc_buf *o,uint64_t v) {rrc_put32(o,(uint32_t)v);rrc_put32(o,(uint32_t)(v>>32));}
__attribute__((unused)) static void rrc_put16(rrc_buf *o,uint32_t v) {unsigned char b[2]={(unsigned char)v,(unsigned char)(v>>8)};rrc_put(o,b,2);}
__attribute__((unused)) static void rrc_put_table(rrc_buf *o,const rrc_cell *t) {unsigned char b[RRC_CELL_BYTES];for(unsigned i=0;i<RRC_TOTAL;i++) {rrc_cell_put(b,&t[i]);rrc_put(o,b,sizeof(b));}}
typedef struct {const unsigned char *b;size_t n,at;int bad;} rrc_in;
__attribute__((unused)) static const unsigned char *rrc_get(rrc_in *in,size_t n) {if(in->bad || in->n-in->at<n) {in->bad=1;return NULL;}const unsigned char *p=in->b+in->at;in->at+=n;return p;}
__attribute__((unused)) static uint32_t rrc_get32(rrc_in *in) {const unsigned char *p=rrc_get(in,4);return p?(uint32_t)p[0]|(uint32_t)p[1]<<8|(uint32_t)p[2]<<16|(uint32_t)p[3]<<24:0u;}
__attribute__((unused)) static uint64_t rrc_get64(rrc_in *in) {const uint64_t lo=rrc_get32(in);return lo|(uint64_t)rrc_get32(in)<<32;}
__attribute__((unused)) static uint32_t rrc_get16(rrc_in *in) {const unsigned char *p=rrc_get(in,2);return p?(uint32_t)(p[0]|p[1]<<8):0u;}
__attribute__((unused)) static void rrc_get_table(rrc_in *in,rrc_cell *t) {for(unsigned i=0;i<RRC_TOTAL;i++) {const unsigned char *p=rrc_get(in,RRC_CELL_BYTES);if(!p) return;rrc_cell_get(p,&t[i]);}}
__attribute__((unused)) static void rid_slot_set_generation(unsigned char *map,uint32_t slot,uint32_t gen) {
    unsigned entry;unsigned char *b=rid_bucket(map,slot,&entry);if(!b) return;
    volatile uint32_t *w=(volatile uint32_t *)(b+0x18+(entry>>1)*4u);const unsigned shift=(entry&1u)*16u;
    *w=(*w&~(0xffffu<<shift))|((gen&0xffffu)<<shift);
}
/* The shared blocks: one past the highest block index the shared list uses (below the join, view and ui blocks). */
__attribute__((unused)) static uint32_t rrc_blocks(unsigned char *map) {
    uint32_t blocks=0;for(uint32_t b=0;b<RID_BLOCK_LIMIT;b++) if(*(void *volatile *)(map+RID_F_BLOCKS+b*8u)) blocks=b+1u;
    return blocks;
}
/* Under the map's critical section, at the join's boundary. The caller frees out->b. 0: out of memory or a list that does not end. */
__attribute__((unused)) static int rrc_join_export(const rrc_t *r,unsigned char *map,rrc_buf *out) {
    memset(out,0,sizeof(*out));
    rrc_put(out,"RRC2",4);rrc_put32(out,r->round);rrc_put32(out,r->phase);rrc_put32(out,r->ok_mask);rrc_put32(out,r->uni_n);
    rrc_put64(out,r->frozen_tick);rrc_put64(out,r->decided_tick);rrc_put64(out,r->link_at);rrc_put64(out,r->hold_until);
    rrc_put64(out,r->join_t);rrc_put64(out,r->join_end);rrc_put32(out,r->join_open);
    rrc_put64(out,r->released);rrc_put64(out,r->rounds);rrc_put64(out,r->decisions);rrc_put64(out,r->groups_ok);rrc_put64(out,r->groups_failed);
    rrc_put32(out,rid_high);rrc_put32(out,rrc_blocks(map));rrc_put32(out,r->level);rrc_put32(out,r->offered);
    rrc_put_table(out,r->own);
    for(unsigned k=0;k<RRC_CLIENTS;k++) {
        unsigned char bits[RRC_TOTAL/8u];memset(bits,0,sizeof(bits));
        for(unsigned i=0;i<RRC_TOTAL;i++) if(r->have[k][i]) bits[i/8u]|=(unsigned char)(1u<<(i%8u));
        rrc_put32(out,r->got[k]);rrc_put(out,bits,sizeof(bits));rrc_put_table(out,r->recv[k]);
    }
    for(uint32_t i=0;i<r->uni_n;i++) rrc_put64(out,r->uni[i]);
    rrc_put32(out,r->disp_n);
    for(uint32_t i=0;i<r->disp_n;i++) {rrc_put64(out,r->disp[i].key);rrc_put32(out,r->disp[i].until);rrc_put16(out,r->disp[i].strikes);}
    rrc_put32(out,r->pool_n);
    for(uint32_t i=0;i<r->pool_n;i++) {rrc_put32(out,r->pool[i].slot);rrc_put32(out,r->pool[i].round);rrc_put16(out,r->pool[i].gen);rrc_put16(out,r->pool[i].flags);}
    const uint32_t free_count=*(volatile uint32_t *)(map+RID_F_FREE);uint32_t seen=0;rrc_put32(out,free_count);
    for(uint32_t at=*(volatile uint32_t *)(map+RID_F_HEAD);at && seen<=free_count;seen++) {
        const volatile uint64_t *p=rid_slot(map,at);if(!p) {out->failed=1;break;}
        rrc_put32(out,at);rrc_put16(out,rid_slot_generation(map,at));at=(uint32_t)(*p>>32);
    }
    return !out->failed && seen==free_count;
}
/* Under the map's critical section, at the joiner's admission. 0 with r->stage: the joiner's map refused, nothing taken over
 * (the list may be half rebuilt: the join fails, as a refused ID skip does). */
__attribute__((unused)) static int rrc_join_import(rrc_t *r,unsigned char *map,const unsigned char *bytes,size_t length,unsigned own_slot) {
    rrc_in in={bytes,length,0,0};rrc_t *t=(rrc_t*)calloc(1,sizeof(rrc_t));
    if(!t) {r->stage="join_memory";return 0;}
    const unsigned char *magic=rrc_get(&in,4);
    if(!magic || memcmp(magic,"RRC2",4) || !own_slot || own_slot>RRC_CLIENTS) {free(t);r->stage="join_format";return 0;}
    t->round=rrc_get32(&in);t->phase=rrc_get32(&in);t->ok_mask=rrc_get32(&in);t->uni_n=rrc_get32(&in);
    t->frozen_tick=rrc_get64(&in);t->decided_tick=rrc_get64(&in);t->link_at=rrc_get64(&in);t->hold_until=rrc_get64(&in);
    t->join_t=rrc_get64(&in);t->join_end=rrc_get64(&in);t->join_open=rrc_get32(&in);
    t->released=rrc_get64(&in);t->rounds=rrc_get64(&in);t->decisions=rrc_get64(&in);t->groups_ok=rrc_get64(&in);t->groups_failed=rrc_get64(&in);
    const uint32_t high=rrc_get32(&in),blocks=rrc_get32(&in);t->level=rrc_get32(&in);t->offered=rrc_get32(&in);
    rrc_get_table(&in,t->own);
    for(unsigned k=0;k<RRC_CLIENTS && !in.bad;k++) {
        t->got[k]=rrc_get32(&in);const unsigned char *bits=rrc_get(&in,RRC_TOTAL/8u);
        for(unsigned i=0;bits && i<RRC_TOTAL;i++) t->have[k][i]=(unsigned char)(bits[i/8u]>>(i%8u)&1u);
        rrc_get_table(&in,t->recv[k]);
    }
    const char *why=NULL;
    if(in.bad || t->phase>RRC_DECIDED || t->join_open>1u || t->uni_n>RRC_UNION_MAX || blocks>RID_BLOCK_LIMIT || rrc_blocks(map)<blocks ||
       t->level>RRC_LEVEL_MAX) why="join_format";
    for(uint32_t i=0;!why && i<t->uni_n;i++) t->uni[i]=rrc_get64(&in);
    const uint32_t disp_n=why?0u:rrc_get32(&in);
    if(!why && (disp_n>RRC_DISPUTE_MAX || length-in.at<(size_t)disp_n*14u)) why="join_format";
    if(!why && disp_n) {t->disp=(rrc_dispute*)malloc((size_t)disp_n*sizeof(*t->disp));if(!t->disp) why="join_memory";else t->disp_cap=disp_n;}
    for(uint32_t i=0;!why && i<disp_n;i++) {
        rrc_dispute d;d.key=rrc_get64(&in);d.until=rrc_get32(&in);d.strikes=(uint16_t)rrc_get16(&in);d.pad=0;
        if(in.bad || (i && d.key<=t->disp[i-1].key)) {why="join_format";break;}   /* sorted, each once */
        t->disp[t->disp_n++]=d;t->banned+=d.until==RRC_BANNED;
    }
    const uint32_t pool_n=why?0u:rrc_get32(&in);
    if(!why && (pool_n>RRC_POOL_MAX || length-in.at<(size_t)pool_n*12u)) why="join_format";
    if(!why && pool_n) {t->pool=(rrc_item*)malloc((size_t)pool_n*sizeof(*t->pool));if(!t->pool) why="join_memory";else t->pool_cap=pool_n;}
    for(uint32_t i=0;!why && i<pool_n;i++) {
        rrc_item it;it.slot=rrc_get32(&in);it.round=rrc_get32(&in);it.gen=(uint16_t)rrc_get16(&in);it.flags=(uint16_t)rrc_get16(&in);
        if(in.bad || it.flags>RRC_OFFERED || !it.slot || it.slot<rid_base || it.slot>blocks*RID_BLOCK_LAST || rid_slot_used(map,it.slot)) {why="join_pool";break;}
        t->pool[t->pool_n++]=it;
    }
    const uint32_t count=why?0u:rrc_get32(&in);
    if(!why && (!count || length-in.at!=(size_t)count*6u)) why="join_list";
    /* Every list slot unused here (the load left it so), then linked in the session's order with its generation. */
    for(size_t at=in.at;!why && at<length;at+=6u) {
        const uint32_t slot=(uint32_t)bytes[at]|(uint32_t)bytes[at+1]<<8|(uint32_t)bytes[at+2]<<16|(uint32_t)bytes[at+3]<<24;
        if(!slot || slot>blocks*RID_BLOCK_LAST || !rid_slot(map,slot) || rid_slot_used(map,slot)) why="join_list";
    }
    if(why) {free(t->pool);free(t->disp);free(t);r->stage=why;return 0;}
    for(uint32_t i=0;i<t->pool_n;i++) rid_slot_set_generation(map,t->pool[i].slot,t->pool[i].gen);
    uint32_t prev=0;
    for(size_t at=in.at;at<length;at+=6u) {
        const uint32_t slot=(uint32_t)bytes[at]|(uint32_t)bytes[at+1]<<8|(uint32_t)bytes[at+2]<<16|(uint32_t)bytes[at+3]<<24,gen=(uint32_t)(bytes[at+4]|bytes[at+5]<<8);
        rid_slot_set_generation(map,slot,gen);
        *rid_slot(map,slot)=(uint64_t)prev;   /* previous; its next follows with the next slot */
        if(prev) {volatile uint64_t *q=rid_slot(map,prev);*q=(*q&0xffffffffULL)|((uint64_t)slot<<32);}
        else *(volatile uint32_t *)(map+RID_F_HEAD)=slot;
        prev=slot;
    }
    *(volatile uint32_t *)(map+RID_F_TAIL)=prev;*(volatile uint32_t *)(map+RID_F_FREE)=count;
    rrc_reset(r);memcpy(r,t,sizeof(*r));free(t);
    r->on=1;r->own_slot=own_slot;r->forget=RRC_FORGET;r->wait=RRC_WAIT;r->stage="joined";r->cursor=0;r->sent_tick=r->last_tick=0;r->last_first=r->last_count=0;
    if(r->pool_n>r->pool_peak) r->pool_peak=r->pool_n;
    if(high>rid_high) rid_high=high;
    return 1;
}
/* No round freezes before tick (a join under way: from its save's step until its handover, on every client alike). */
__attribute__((unused)) static void rrc_hold(rrc_t *r,uint64_t until) {if(until>r->hold_until) r->hold_until=until;}
/* A hot join's SAVE_AT (save step T) applied on every session client at the same tick: no round freezes after T until the
 * join's HANDOVER or ABORT (or RRC_JOIN_HOLD steps after T). A second SAVE_AT while one is open widens the window. */
#define RRC_JOIN_HOLD 18000u   /* steps: 10 minutes at 30 a second; a join takes about one */
__attribute__((unused)) static void rrc_join_open(rrc_t *r,uint64_t t) {
    if(!r->on || !t) return;
    if(!r->join_open || t<r->join_t) r->join_t=t;
    if(!r->join_open || t+RRC_JOIN_HOLD>r->join_end) r->join_end=t+RRC_JOIN_HOLD;
    r->join_open=1;
}
/* The join's HANDOVER at H (until = H+1: the first freeze may be after H, when the joiner's slot plays) or its ABORT (until 0). */
__attribute__((unused)) static void rrc_join_close(rrc_t *r,uint64_t until) {
    if(!r->on) return;
    if(r->join_open && until) rrc_hold(r,until);
    r->join_open=0;
}
/* The gate's join records (SAVE_AT: open at T; HANDOVER: close until H+1; ABORT: close, until 0), on the UI thread under the map's
 * critical section: the boundary's rrc_frame reads the hold there. */
__attribute__((unused)) static void rrc_join_signal(int open,uint64_t tick) {
    unsigned char *map=rid_map();if(!rrc->on || !map) return;
    CRITICAL_SECTION *lock=(CRITICAL_SECTION*)(map+0x10);EnterCriticalSection(lock);
    if(open) rrc_join_open(rrc,tick);else rrc_join_close(rrc,tick);
    LeaveCriticalSection(lock);
}
/* A join package's recycling state: its blocks and highest slot without taking it over (the joiner before its load). */
__attribute__((unused)) static int rrc_join_peek(const unsigned char *bytes,size_t length,uint32_t *blocks,uint32_t *high) {
    rrc_in in={bytes,length,0,0};const unsigned char *magic=rrc_get(&in,4);
    if(!magic || memcmp(magic,"RRC2",4)) return 0;
    rrc_get(&in,4u*4u+6u*8u+4u+5u*8u);*high=rrc_get32(&in);*blocks=rrc_get32(&in);
    return !in.bad && *blocks>=1u && *blocks<=RID_BLOCK_LIMIT;
}
static const char *rrc_phase_name(uint32_t phase) {return phase==RRC_SENDING?"sending":phase==RRC_DECIDED?"decided":"idle";}
__attribute__((unused)) static int rrc_status_text(const rrc_t *r,char *out,size_t cap) {
    int n=snprintf(out,cap,"on=%d slot=%u stage=%s round=%u phase=%s frozen=%llu decided=%llu link=%llu hold=%llu join=%llu cursor=%u agreed=%x differ=%u "
        "released=%llu pending=%u peak=%llu kept=%llu forgotten=%llu frees=%llu overflow=%llu late=%llu rounds=%llu decisions=%llu groups=%llu/%llu high=%u "
        "last=%u:%u:%u:%u ok=%u/%u offer=%u disputed=%u banned=%u disputes=%llu dropped=%llu level=%u got=",
        r->on,r->own_slot,r->stage?r->stage:"off",r->round,rrc_phase_name(r->phase),(unsigned long long)r->frozen_tick,(unsigned long long)r->decided_tick,
        (unsigned long long)r->link_at,(unsigned long long)r->hold_until,(unsigned long long)(r->join_open?r->join_t:0u),r->cursor,r->ok_mask,r->uni_n,(unsigned long long)r->released,r->pool_n,
        (unsigned long long)r->pool_peak,(unsigned long long)r->kept,(unsigned long long)r->forgotten,(unsigned long long)r->frees,(unsigned long long)r->overflow,(unsigned long long)r->late,
        (unsigned long long)r->rounds,(unsigned long long)r->decisions,(unsigned long long)r->groups_ok,(unsigned long long)r->groups_failed,rid_high,
        r->link_round,r->link_offered,r->linked,r->held,r->last_ok,RRC_GROUPS,r->offered,r->disp_n-r->banned,r->banned,(unsigned long long)r->disputes,(unsigned long long)r->dropped,r->level);
    for(unsigned k=0;n>0 && (size_t)n<cap && k<RRC_CLIENTS;k++) n+=snprintf(out+n,cap-(size_t)n,"%s%u",k?",":"",r->got[k]);
    return n>0 && (size_t)n<cap?n:0;
}
/* Remove's entry. A local slot goes back on its list; a shared one comes off the tail again, nothing recycles. Recursive critical section. */
static uint64_t rid_remove_call(rid_remove_fn original,void *map,uint64_t id) {
    const uint32_t slot=(uint32_t)id&0x1ffffffu;
    if(InterlockedCompareExchange(&rid_removes_on,0,0) && rid_sealed && slot && map==(void*)rid_map()) rid_remove_note(id,__builtin_return_address(0));
    if(!InterlockedCompareExchange(&rid_active,0,0) || !slot || map!=(void*)rid_map()) return original(map,id);
    CRITICAL_SECTION *lock=(CRITICAL_SECTION*)((unsigned char*)map+0x10);EnterCriticalSection(lock);
    rid_local_t *list=rid_local_of(slot);uint64_t removed;
    if(list) {
        rid_fields_t shared;rid_local_in(map,list,&shared);
        removed=original(map,id);
        rid_local_out(map,list,&shared);
        if(removed&0xffu) ++list->frees;
    } else {
        removed=original(map,id);
        if((removed&0xffu) && *(volatile uint32_t *)((unsigned char*)map+RID_F_TAIL)==slot) {
            volatile uint64_t *p=rid_slot(map,slot);const uint32_t prev=p?(uint32_t)*p:0u;
            volatile uint64_t *q=prev?rid_slot(map,prev):NULL;
            if(q) {*q&=0xffffffffULL;*(volatile uint32_t *)((unsigned char*)map+RID_F_TAIL)=prev;*(volatile uint32_t *)((unsigned char*)map+RID_F_FREE)-=1u;InterlockedIncrement64(&rid_dropped);
                   rid_free_note((unsigned char*)map,slot);rrc_note(rrc,(unsigned char*)map,slot);}
            else rid_fail("remove_tail");
        }
        else if(removed&0xffu) rid_fail("remove_not_tail");
    }
    LeaveCriticalSection(lock);return removed;
}
static uint64_t rid_remove(void *map,uint64_t id) {
    return rid_remove_call(rid_remove_native?rid_remove_native:(rid_remove_fn)(void *)(thunk+RID_REMOVE_THUNK),map,id);
}
#ifdef RID_OWN_PLATFORM
static int rid_pins(void);
static int rid_swap(uint64_t expected,uint64_t value);
static int rid_install(void);
#else
static int rid_pins(void) {
    return hash_ok(X4P(0xcc228),260,"160c9a5f794275df134c21359996420b316e8f1eee68a5cf794451fd71c172b9") && /* AssignNewID past the entry word */
           hash_ok(X4P(0xcc500),353,"b512d37e15c7d8d1e3deba7ae50e18cf3b94e93805668bea8a7834fb8eee22e3") && /* InsertAtSlot */
           hash_ok(X4P(0xcc670),468,"dd29f1a7637f7948e8c774d39713a2482966e268cf370eab106036f5e6d771c5") && /* EnsureFreeSlots */
           hash_ok(X4P(0xced70),184,"3209f7be0616de6d0ecc20ce3cfd82fd16d0524c09635d86995210598b0a5f36");    /* Find */
}
static int rid_swap(uint64_t expected,uint64_t value) {
    DWORD old,ignored;if(!VirtualProtect(X4P(RID_REMOVE_ENTRY),8,PAGE_EXECUTE_READWRITE,&old)) return 0;
    uint64_t actual=(uint64_t)InterlockedCompareExchange64((volatile LONG64*)(X4P(RID_REMOVE_ENTRY)),(LONG64)value,(LONG64)expected);
    VirtualProtect(X4P(RID_REMOVE_ENTRY),8,old,&ignored);FlushInstructionCache(GetCurrentProcess(),X4P(RID_REMOVE_ENTRY),8);return actual==expected;
}
static int rid_install(void) {
    static const unsigned char native[8]={0x48,0x89,0x5c,0x24,0x08,0x48,0x89,0x6c};
    if(!thunk || !thunk_slot_ready(RID_REMOVE_THUNK)) {rid_stage="thunk";return 0;}
    if(!hash_ok(X4P(RID_REMOVE_ENTRY),414,"2ace935f514d696f4be0acbcb538baa81c82ebd95c2839d0f3906a73b340a921")) {rid_stage="pins";return 0;}
    intptr_t distance=(intptr_t)(thunk+RID_REMOVE_THUNK+32)-(intptr_t)(X4P(RID_REMOVE_ENTRY)+5);
    if(distance<INT32_MIN || distance>INT32_MAX) {rid_stage="distance";return 0;}
    memcpy(&rid_original_word,X4P(RID_REMOVE_ENTRY),8);if(memcmp(&rid_original_word,native,8)) {rid_stage="entry";return 0;}
    rid_patched_word=rid_original_word;
    unsigned char *patch=(unsigned char*)&rid_patched_word;patch[0]=0xe9;int32_t rel=(int32_t)distance;memcpy(patch+1,&rel,4);
    if(!rid_swap(rid_original_word,rid_patched_word)) {rid_stage="swap";return 0;}
    rid_installed=1;return 1;
}
#endif
/* Right before LoadGame (UI thread, boot phase 0). base 0: observe. A rerun after a loading-UI reload is accepted. */
static int rid_arm(uint32_t base) {
    if(rid_mode) return stats.active && rid_base==base && rid_mode==(base?RID_SET:RID_OBSERVE);
    if(!stats.active || !boot_mode || boot_phase || stats.issued || GetCurrentThreadId()!=ui_thread) {rid_stage="phase";return 0;}
    if(!world_identity_installed || !world_identities) {rid_stage="identities";return 0;}
    if(base>RID_BASE_MAX) {rid_stage="base_range";return 0;}
    if(!rid_pins()) {rid_stage="pins";return 0;}
    unsigned char *map=rid_map();if(!map) {rid_stage="map";return 0;}
    CRITICAL_SECTION *lock=(CRITICAL_SECTION*)(map+0x10);
    if(base && !rid_install()) return 0;
    EnterCriticalSection(lock);
    rid_before=rid_counts(map);rid_head_before=rid_before.head;
    int ok=!base || rid_apply(map,base);
    if(ok) {rid_base=base;rid_now=rid_counts(map);rid_mode=base?RID_SET:RID_OBSERVE;if(!base) rid_stage="observe";InterlockedExchange(&rid_active,base?1:0);}
    LeaveCriticalSection(lock);
    if(!ok && rid_installed && rid_swap(rid_patched_word,rid_original_word)) rid_installed=0;
    return ok;
}
#ifndef RID_OWN_PLATFORM
/* Every call to a shape checked: the table's return addresses are this build's. */
static int rid_local_pins(void) {
    for(unsigned i=0;i<RID_SITES;i++) {
        const rid_site_t *s=&rid_sites[i];if(!s->target) continue;
        int32_t rel;memcpy(&rel,X4P(s->lo)-4u,4);
        if(X4P(s->lo-5u)[0]!=0xe8 || X4REL(s->lo,rel)!=s->target) return 0;
    }
    for(unsigned i=0;i<RID_LOCAL_BODIES;i++) if(!hash_ok(X4P(rid_local_bodies[i].rva),rid_local_bodies[i].size,rid_local_bodies[i].sha)) return 0;
    return 1;
}
static void *rid_allocate(size_t size) {
    typedef void *(*allocate_fn)(size_t,uint64_t,uint64_t,uint64_t,uint32_t);
    return rid_allocate_native?rid_allocate_native(size):((allocate_fn)(void *)(X4P(RID_ALLOCATE)))(size,0,0,0,0x10);
}
#endif
/* Block in the map's table, every slot free, the list in slot order: what EnsureFreeSlots builds. Under the critical section. */
static void rid_local_link(unsigned char *map,rid_local_t *list,unsigned block,void *base) {
    memcpy(map+RID_F_BLOCKS+block*8u,&base,8);
    const uint32_t first=block*0x100000u+1u,last=block==31u?0x1ffffffu:block*0x100000u+0x100000u;
    for(uint32_t slot=first;slot<=last;slot++) *rid_slot(map,slot)=(slot==first?0ULL:(uint64_t)(slot-1u))|((uint64_t)(slot<last?slot+1u:0u)<<32);
    memset(list,0,sizeof(*list));list->head=first;list->tail=last;list->free=last-first+1u;
}
static int rid_local_build(unsigned char *map) {
    if(*(void *volatile *)(map+RID_F_BLOCKS+RID_LOCAL_UI_BLOCK*8u) || *(void *volatile *)(map+RID_F_BLOCKS+RID_LOCAL_VIEW_BLOCK*8u)) {rid_stage="local_blocks";return 0;}
    void *ui=rid_allocate(RID_BLOCK_BYTES),*view=rid_allocate(RID_BLOCK_BYTES);
    if(!ui || !view) {rid_stage="local_allocate";return 0;}
    memset(ui,0,RID_BLOCK_BYTES);memset(view,0,RID_BLOCK_BYTES);
    CRITICAL_SECTION *lock=(CRITICAL_SECTION*)(map+0x10);EnterCriticalSection(lock);
    rid_local_link(map,&rid_local[RID_ROUTE_UI],RID_LOCAL_UI_BLOCK,ui);
    rid_local_link(map,&rid_local[RID_ROUTE_VIEW],RID_LOCAL_VIEW_BLOCK,view);
    rid_local_built=1;memcpy(rid_local_now,rid_local,sizeof(rid_local_now));
    LeaveCriticalSection(lock);return 1;
}
/* Right after a set rid_arm, before the load. A rerun after a loading-UI reload is accepted. */
static int rid_local_arm(void) {
    if(rid_local_on) return rid_mode==RID_SET;
    if(rid_mode!=RID_SET || !stats.active || rid_sealed || GetCurrentThreadId()!=ui_thread) {rid_stage="local_phase";return 0;}
    if(!created_installed) {rid_stage="local_hook";return 0;}
    if(!rid_local_pins()) {rid_stage="local_pins";return 0;}
    unsigned char *map=rid_map();if(!map) {rid_stage="map";return 0;}
    if(!rid_local_build(map)) return 0;
    InterlockedExchange(&rid_local_on,1);return 1;
}
#ifndef RID_OWN_PLATFORM
/* Around an engine call this client makes alone for its own view. */
static void rid_scope(int open) {rid_scope_thread=open?GetCurrentThreadId():0;}
/* A client's guidance, what X4 runs for it in the simulation (native_gate_guidance_local, default off). */
#include "lockstep_guidance_local.h"
/* Which list a stack belongs to: the presentation scope, a view call, then the table, ui over view. */
/* native_gate_runtime_ids_ui_elements (ca2/ca3, 9 Nov; default off, with runtime_ids_local): what a U::UIElement's own attention
 * change makes takes local IDs. A hot joiner builds its UI and cockpit elements after its load and connects them at T+1 (ca2 JOIN_BP
 * at InitPartAnimations: ConnectTo 0x3d5bb0 from the HoloMap code 0xe22b70/0xe203b2 under the animation sequences 0xd73060/
 * 0xd73e00); ConnectTo calls SetAttention(level 1), whose handler (call [r10+0x15e8] at 0x3d5740) runs Positional::
 * InitPartAnimations 0x755110 on the MoveWorker: two IDs per element (caller key dd7c7c80), on the shared list, where a session
 * client made its own elements' at its start. ca3 (T=725): the joiner's view point levels at T+1 had 7 evaluations more, all
 * U::UIElement (vtable 0x2b6cc38, no portable key: 6 at level 9, 1 at 11); ca2 (T=733) and hj23 (T=720): the digest's rid part
 * from T+2. The site table cannot tell the element (the UI code sits above the recorded frames and varies), the object can: for
 * an allocation whose stack holds SetAttention's handler return (0x3d5747), the stack is unwound (RtlVirtualUnwind) to that frame,
 * whose rsi is SetAttention's object (mov rsi,rcx at 0x3d5669, kept to the call; pinned), and a U::UIElement there routes it UI.
 * The elements themselves already take UI IDs (the site table's constructors); their animation units are no component the census
 * or IDS reads. Status ui_elements=on:allocations:unwind_failures. */
#define RID_SETATT_HANDLER_RET 0x3d5747u
#define RID_UI_ELEMENT_VT 0x2b6cc38u
static int rid_ui_elements_on;
static volatile LONG64 rid_ui_element_allocs,rid_ui_element_misses;
static void *rid_frame_register(uint32_t return_rva,int which) {
    CONTEXT c;RtlCaptureContext(&c);
    const DWORD64 want=(DWORD64)(uintptr_t)(X4P(return_rva));
    __try {
        for(unsigned depth=0;depth<RID_STACK;depth++) {
            DWORD64 base=0;PRUNTIME_FUNCTION f=RtlLookupFunctionEntry(c.Rip,&base,NULL);
            if(f) {PVOID data=NULL;DWORD64 establisher=0;RtlVirtualUnwind(UNW_FLAG_NHANDLER,base,c.Rip,f,&c,&data,&establisher,NULL);}
            else {DWORD64 next=0;if(!read_local((const void*)(uintptr_t)c.Rsp,&next,8)) return NULL;c.Rip=next;c.Rsp+=8;}   /* a leaf */
            if(!c.Rip) return NULL;
            if(c.Rip==want) return (void*)(uintptr_t)(which==2?c.Rdi:which?c.R15:c.Rsi);
        }
    } __except(EXCEPTION_EXECUTE_HANDLER) {return NULL;}
    return NULL;
}
static void *rid_setatt_object_native(void) {return rid_frame_register(RID_SETATT_HANDLER_RET,0);}
static void *(*rid_setatt_object)(void)=rid_setatt_object_native;   /* tests replace it */
static int rid_ui_element_route(const uint32_t *frames,unsigned count) {
    if(!rid_ui_elements_on) return 0;
    unsigned i=0;while(i<count && frames[i]!=RID_SETATT_HANDLER_RET) ++i;
    if(i==count) return 0;
    unsigned char *object=(unsigned char*)rid_setatt_object();uintptr_t vt=0;uint64_t id=0;
    if(!object || !read_local(object,&vt,8)) {InterlockedIncrement64(&rid_ui_element_misses);return 0;}
    /* ca18 (T=722): the same for any object whose own ID is a local one. Six U::EffectObjects (vtable 0x2c39778, view IDs) made
     * at T+1 on the joiner by an ActivateEffectEvent (0x9a2192 -> EffectObjectCreator 0xd777e9): two of them with part animations,
     * four shared IDs the session did not make there, the digest's rid part from T+2. The owner's list is the route. */
    unsigned route=vt==(uintptr_t)(X4P(RID_UI_ELEMENT_VT))?RID_ROUTE_UI:0u;
    if(!route && read_local(object+8,&id,8) && ((uint32_t)id&0x1ffffffu)) {
        const uint32_t block=(((uint32_t)id&0x1ffffffu)-1u)>>20;
        route=block==RID_LOCAL_UI_BLOCK?RID_ROUTE_UI:block==RID_LOCAL_VIEW_BLOCK?RID_ROUTE_VIEW:0u;
    }
    if(route) InterlockedIncrement64(&rid_ui_element_allocs);
    return (int)route;
}
/* native_gate_join_body_make (lockstep_join_body.h; hjs1c, 10 Nov): a joiner's object whose physics bodies the session has and
 * its own load left out makes them in its first Move after the admission: U::Destructible::vfunc904 0x51bb90 calls the maker
 * 0x51b730 once per XPhys record (+0x260 returning to 0x51bc31, +0x268 to 0x51bc65; the object in rdi), one ID each. The
 * session took those IDs when it made the bodies, so on the joiner they go to its view list: the admission names the
 * objects (rid_body_pending), an allocation whose stack holds one of the two returns is unwound to that frame for its rdi,
 * and a pending object's record takes the route once. Status body_make=on:objects:routed:misses. */
#define RID_BODY_RET_A 0x51bc31u
#define RID_BODY_RET_B 0x51bc65u
#define RID_BODY_PENDING 64u
static void *volatile rid_body_pending[RID_BODY_PENDING];static volatile LONG rid_body_mask[RID_BODY_PENDING],rid_body_pending_n;
static volatile LONG64 rid_body_routed,rid_body_misses;
static void *rid_body_owner_native(uint32_t ret) {return rid_frame_register(ret,2);}
static void *(*rid_body_owner)(uint32_t)=rid_body_owner_native;   /* tests replace it */
static int rid_body_add(void *object) {   /* 1 pending now (or already), 0 full */
    for(unsigned k=0;k<RID_BODY_PENDING;k++) if(rid_body_pending[k]==object) return 1;
    for(unsigned k=0;k<RID_BODY_PENDING;k++) if(!rid_body_pending[k]) {
        InterlockedExchange(&rid_body_mask[k],0);rid_body_pending[k]=object;InterlockedIncrement(&rid_body_pending_n);return 1;
    }
    return 0;
}
static void rid_body_clear(void) {
    for(unsigned k=0;k<RID_BODY_PENDING;k++) {rid_body_pending[k]=NULL;InterlockedExchange(&rid_body_mask[k],0);}
    InterlockedExchange(&rid_body_pending_n,0);
}
static int rid_body_route(const uint32_t *frames,unsigned count) {
    if(!InterlockedCompareExchange(&rid_body_pending_n,0,0)) return 0;
    for(unsigned i=0;i<count;i++) {
        if(frames[i]!=RID_BODY_RET_A && frames[i]!=RID_BODY_RET_B) continue;
        void *owner=rid_body_owner(frames[i]);const LONG bit=frames[i]==RID_BODY_RET_A?1:2;
        if(!owner) {InterlockedIncrement64(&rid_body_misses);return 0;}
        for(unsigned k=0;k<RID_BODY_PENDING;k++) {
            if(rid_body_pending[k]!=owner) continue;
            const LONG before=InterlockedOr(&rid_body_mask[k],bit);
            if(before&bit) return 0;                       /* that record once: a body made again later is the session's too */
            if((before|bit)==3) {rid_body_pending[k]=NULL;InterlockedDecrement(&rid_body_pending_n);}
            InterlockedIncrement64(&rid_body_routed);return (int)RID_ROUTE_VIEW;
        }
        return 0;
    }
    return 0;
}
/* SetAttention's prologue up to the slot-703 call (view points rewrite that call) and its body from after it through the handler
 * call: the object in rsi from 0x3d5669 to 0x3d5747. */
static int rid_ui_element_pins(void) {
    return hash_ok(X4P(0x3d5660u),29,"d293dd29f6dac300cc28273913ea1a5c041b86d1a810dd31bdc0edf76b96ae46") &&
           hash_ok(X4P(0x3d5683u),196,"36e0df3a5311e974ebe9699bab5ea358ca2e147b95c814ffed22d91f35fed895");
}
static int rid_ui_elements_arm(void) {
    if(!rid_local_on) {rid_stage="ui_elements_local";return 0;}
    if(!rid_ui_element_pins()) {rid_stage="ui_elements_pins";return 0;}
    rid_ui_elements_on=1;return 1;
}
/* The site table's route of a stack (UI over any other; the last other found). */
static unsigned rid_site_route(const uint32_t *frames,unsigned count,int probe) {
    unsigned route=RID_ROUTE_SHARED;
    for(unsigned i=0;i<count;i++) for(unsigned s=0;s<RID_SITES;s++) {
        const rid_site_t *site=&rid_sites[s];
        if(frames[i]<site->lo || frames[i]>site->hi || (site->ui_move && probe)) continue;
        if(site->route==RID_ROUTE_UI) return RID_ROUTE_UI;
        route=site->route;
    }
    return route;
}
/* native_gate_unwind_compare: the site table's route on RtlCaptureStackBackTrace's walk beside unwind_capture's. */
static void rid_compare_route(const uint32_t *frames,unsigned count) {
    void *stack[RID_STACK];const USHORT got=RtlCaptureStackBackTrace(0,RID_STACK,stack,NULL);uint32_t old[RID_STACK];unsigned m=0;
    for(USHORT i=0;i<got;i++) if((unsigned char*)stack[i]>=image && (unsigned char*)stack[i]<X4P(0x6fa9000u)) old[m++]=(uint32_t)(X4R((unsigned char*)stack[i]));
    const int probe=InterlockedCompareExchange(&rid_probe_frame,0,0)!=0;
    unwind_compare_note(UNWIND_TEST_RID,count>m,rid_site_route(old,m,probe),rid_site_route(frames,count,probe),stats.issued);
}
static unsigned rid_route_of(const uint32_t *frames,unsigned count) {
    if(!InterlockedCompareExchange(&rid_local_on,0,0)) return RID_ROUTE_SHARED;
    /* the load: a load effect's view object (rid_load_effect_depth), and an allocation whose direct caller (the load keeps that
     * one frame) is a view call site itself: the HUD's ICom message (RID_CALL 0xaddb73), which the load makes for the objects
     * around X4's player as this client's UI asks (a continue of 12 Dec, live-29: 1662 such on the host, 1661 on the joiner,
     * the shared head one apart from step 1, the rid part split at 1). Every other load allocation stays shared. */
    if(!rid_sealed) {
        if(rid_load_effect_depth && rid_site_route(frames,count,0)==RID_ROUTE_VIEW) return RID_ROUTE_VIEW;
        if(count==1) for(unsigned s=0;s<RID_SITES;s++)
            if(rid_sites[s].target && rid_sites[s].lo==frames[0] && rid_sites[s].hi==frames[0] && rid_sites[s].route==RID_ROUTE_VIEW) return RID_ROUTE_VIEW;
        return RID_ROUTE_SHARED;
    }
    if(InterlockedCompareExchange(&pres_open,0,0) && GetCurrentThreadId()==ui_thread) return RID_ROUTE_UI;
    /* A presentation id this client dispatched (camera, menus, map): its own, presenting or not. */
    if(InterlockedCompareExchange(&uirep_dispatch_depth,0,0)>0 && GetCurrentThreadId()==ui_thread) return RID_ROUTE_UI;
    if(rid_scope_thread && rid_scope_thread==GetCurrentThreadId()) return RID_ROUTE_UI;
    const int probe=InterlockedCompareExchange(&rid_probe_frame,0,0)!=0;unsigned route=rid_site_route(frames,count,probe);
    if(route==RID_ROUTE_UI) return RID_ROUTE_UI;
    /* What the table calls shared but this client's guidance alone asked for (lockstep_guidance_local.h). */
    if(route==RID_ROUTE_SHARED && glocal_route_of(frames,count)) return RID_ROUTE_UI;
    if(route==RID_ROUTE_SHARED) {const int own=rid_ui_element_route(frames,count);if(own) return (unsigned)own;}   /* native_gate_runtime_ids_ui_elements */
    if(route==RID_ROUTE_SHARED) {const int own=rid_body_route(frames,count);if(own) return (unsigned)own;}         /* native_gate_join_body_make */
    return route;
}
static created_assign_fn rid_assign_original(void) {return rid_assign_native?rid_assign_native:(created_assign_fn)(void *)(thunk+CREATED_THUNK);}
#endif
/* AssignNewID on a local list, the shared fields untouched afterwards. A list near its end: the shared one, and the gate stops at the boundary. */
static uint64_t rid_local_assign(rid_local_t *list,void *object) {
    const created_assign_fn original=rid_assign_original();unsigned char *map=rid_map();
    if(!map) return original(object);
    CRITICAL_SECTION *lock=(CRITICAL_SECTION*)(map+0x10);EnterCriticalSection(lock);
    uint64_t result;
    if(list->free<RID_LOCAL_MIN) {rid_fail("local_exhausted");result=original(object);}
    else {
        const uint64_t before=*(volatile uint64_t *)(map+RID_F_INSERTS);rid_fields_t shared;
        rid_local_in(map,list,&shared);
        result=original(object);
        rid_local_out(map,list,&shared);
        list->allocs+=*(volatile uint64_t *)(map+RID_F_INSERTS)-before;
    }
    LeaveCriticalSection(lock);return result;
}
static uint64_t rid_assign_ui(void *object) {return rid_local_assign(&rid_local[RID_ROUTE_UI],object);}
static uint64_t rid_assign_view(void *object) {return rid_local_assign(&rid_local[RID_ROUTE_VIEW],object);}
/* A caller row's key: (phase, thread class, route, X4 return addresses[, cue]); its low 32 bits are the
 * key= of RUNTIME_IDS_CALLER and of RUNTIME_IDS_ROW. */
static uint64_t rid_caller_hash(const uint32_t *frames,unsigned phase,unsigned thread,unsigned route,const char *cue) {
    uint64_t hash=lockstep_mix(((uint64_t)phase<<16)|((uint64_t)route<<8)|thread);
    for(unsigned i=0;i<RID_FRAMES;i++) hash=lockstep_mix(hash^frames[i]);
    for(unsigned i=0;cue && cue[i] && i<RID_CUE;i++) hash=lockstep_mix(hash^(uint64_t)(unsigned char)cue[i]^((uint64_t)(i+1)<<40));
    return hash;
}
/* One table entry per (phase, thread class, route, X4 return addresses[, cue]); load phase: the direct caller only. */
static void rid_caller_add_cue(const uint32_t *frames,unsigned phase,unsigned thread,unsigned route,const char *cue) {
    const uint64_t hash=rid_caller_hash(frames,phase,thread,route,cue);
    AcquireSRWLockExclusive(&rid_callers_lock);
    unsigned at=(unsigned)hash&(RID_CALLERS-1u);
    for(unsigned probe=0;probe<RID_CALLERS;probe++,at=(at+1u)&(RID_CALLERS-1u)) {
        rid_caller_t *c=&rid_callers[at];
        if(!c->count) {
            if(rid_caller_count>=RID_CALLERS/2u) break;
            c->hash=hash;c->phase=(unsigned char)phase;c->thread=(unsigned char)thread;c->route=(unsigned char)route;memcpy(c->frames,frames,sizeof(c->frames));c->count=1;++rid_caller_count;
            c->cue[0]=0;if(cue) {strncpy(c->cue,cue,RID_CUE-1);c->cue[RID_CUE-1]=0;}
            ReleaseSRWLockExclusive(&rid_callers_lock);return;
        }
        if(c->hash==hash) {++c->count;ReleaseSRWLockExclusive(&rid_callers_lock);return;}
    }
    rid_caller_t *late=&rid_callers_late[(unsigned)(hash>>32)&(RID_CALLERS_LATE-1u)];   /* other bits than the table's start */
    if(late->count && late->hash==hash) ++late->count;
    else if(late->count && late->route==RID_ROUTE_SHARED && route!=RID_ROUTE_SHARED) {}   /* a local stack never replaces a shared one */
    else {
        if(late->count) ++rid_caller_late_replaced;else ++rid_caller_late_count;
        late->hash=hash;late->phase=(unsigned char)phase;late->thread=(unsigned char)thread;late->route=(unsigned char)route;memcpy(late->frames,frames,sizeof(late->frames));late->count=1;
        late->cue[0]=0;if(cue) {strncpy(late->cue,cue,RID_CUE-1);late->cue[RID_CUE-1]=0;}
    }
    ReleaseSRWLockExclusive(&rid_callers_lock);InterlockedIncrement64(&rid_caller_overflow);
}
__attribute__((unused)) static void rid_caller_add(const uint32_t *frames,unsigned phase,unsigned thread,unsigned route) {rid_caller_add_cue(frames,phase,thread,route,NULL);}
/* The name of a static MD cue (an std::string at +0xc8), read without trusting it: letters, digits, _ . $ only; a
 * name of RID_CUE bytes or more keeps its first RID_CUE-1 (a prefix still tells the cue; never lost as unnamed). */
static void rid_name_at(const unsigned char *string,char *out,size_t capacity) {
    unsigned char text[24];uint64_t size=0,cap=0;const unsigned char *at=NULL;
    out[0]=0;
    if(!string || capacity<2 || !read_local(string,text,16) || !read_local(string+0x10,&size,8) || !read_local(string+0x18,&cap,8) ||
       !size || size>=RID_CUE_SANE || size>cap) return;
    if(size>=capacity) size=capacity-1u;
    if(cap>15) {if(!read_local(string,&at,8) || !at || !read_local(at,out,(size_t)size)) {out[0]=0;return;}}
    else memcpy(out,text,(size_t)size);
    out[size]=0;
    for(uint64_t i=0;i<size;i++) {
        char c=out[i];
        if(!((c>='a' && c<='z') || (c>='A' && c<='Z') || (c>='0' && c<='9') || c=='_' || c=='.' || c=='$')) {out[0]=0;return;}
    }
}
static void rid_cue_of_static(const unsigned char *cue,char out[RID_CUE]) {rid_name_at(cue?cue+RID_CUE_NAME:NULL,out,RID_CUE);}
/* An AI script's name as "ai.<name>" (the same rules; the prefix tells it from an MD cue's). */
__attribute__((unused)) static void rid_ai_of_script(const unsigned char *script,char out[RID_CUE]) {
    out[0]=0;
    if(!script) return;
    rid_name_at(script+RID_AI_NAME,out+3,RID_CUE-3u);
    if(out[3]) memcpy(out,"ai.",3);else out[0]=0;
}
#ifndef RID_OWN_PLATFORM
/* Pins of the cue path: Cue_CreateInstance keeps the static cue in rdi up to the constructor's call. */
static int rid_cue_pins_checked;
static int rid_cue_pins(void) {
    if(!rid_cue_pins_checked) rid_cue_pins_checked=
        hash_ok(X4P(0x1111a40),0x6a,"f7f334b8b83a479853ba30780c92e3534051bed88d1711fa66d3786f59e90bc6") &&
        X4P(0xcaab13)[0]==0xe8?1:-1;
    return rid_cue_pins_checked==1;
}
/* ...and of the AI path: AIScriptContext's constructor keeps the AI script (its second argument) in rsi up to the call. */
static int rid_ai_pins_checked;
static int rid_ai_pins(void) {
    if(!rid_ai_pins_checked) rid_ai_pins_checked=
        hash_ok(X4P(0x10631b0),0x6a,"d5af58d3afae5dab7a78dd9a9b978b83fb8ee8816ecc793d0c531bcfc59440c4") &&
        X4P(0xcaab13)[0]==0xe8?1:-1;
    return rid_ai_pins_checked==1;
}
/* From inside the allocation: unwind to the frame that returns to want; 1 with that frame's registers in *c. */
static int rid_frame_at(DWORD64 want,CONTEXT *c) {
    RtlCaptureContext(c);
    for(unsigned depth=0;depth<RID_STACK && c->Rip;depth++) {
        if(c->Rip==want) return 1;
        DWORD64 base=0;PRUNTIME_FUNCTION fn=RtlLookupFunctionEntry(c->Rip,&base,NULL);
        if(fn) {PVOID handler=NULL;DWORD64 frame=0;RtlVirtualUnwind(UNW_FLAG_NHANDLER,base,c->Rip,fn,c,&handler,&frame,NULL);}
        else {DWORD64 back=0;if(!read_local((const void*)(uintptr_t)c->Rsp,&back,8)) return 0;c->Rip=back;c->Rsp+=8;}
    }
    return 0;
}
/* Cue_CreateInstance's frame: its rdi. */
static void rid_cue_name(char out[RID_CUE]) {
    CONTEXT c;out[0]=0;
    if(rid_cue_pins() && rid_frame_at((DWORD64)(uintptr_t)(X4P(RID_CUE_CREATE)),&c)) rid_cue_of_static((const unsigned char*)(uintptr_t)c.Rdi,out);
}
/* AIScriptContext's constructor's frame: its rsi. */
static void rid_ai_name(char out[RID_CUE]) {
    CONTEXT c;out[0]=0;
    if(rid_ai_pins() && rid_frame_at((DWORD64)(uintptr_t)(X4P(RID_AI_CREATE)),&c)) rid_ai_of_script((const unsigned char*)(uintptr_t)c.Rsi,out);
}
#endif
#ifndef RID_OWN_PLATFORM
/* The X4 return addresses of an allocation, innermost first (AssignNewID's caller is its return address); before the seal, a million of them, only that one.
 * But for the load's components (RID_LOAD_STACK_RVA, Component::Component's call; about 550 in a load of the owner's save): their
 * full stack, observe-only (a load allocation stays on the shared list whatever its frames, rid_route_of). A continue of 11 Dec
 * (0.26.5.5) split at step 1: the host's load made one component more (that key, 545 against 544), and its one frame could not
 * say which. An unwind that finds no X4 frame (a test's own stack) keeps the caller alone. */
#define RID_LOAD_STACK_RVA 0x3d2431u
static unsigned rid_frames_of(void *caller,uint32_t *frames) {
    const uintptr_t low=(uintptr_t)image,high=low+0x6fa9000u;unsigned n=0;
    const int in_image=(uintptr_t)caller>=low && (uintptr_t)caller<high;
    if(rid_sealed || rid_load_effect_depth || (in_image && (uint32_t)(X4R(caller))==RID_LOAD_STACK_RVA)) {
        void *stack[RID_STACK];const USHORT got=unwind_capture(0,RID_STACK,stack,NULL);
        for(USHORT i=0;i<got;i++) if((uintptr_t)stack[i]>=low && (uintptr_t)stack[i]<high) frames[n++]=(uint32_t)(X4R(stack[i]));   /* 9.00 RVAs */
        if(!n && !rid_sealed && !rid_load_effect_depth) frames[n++]=(uint32_t)(X4R(caller));
    } else if(in_image) frames[n++]=(uint32_t)(X4R(caller));
    return n;
}
#endif
/* Shared allocations per tick, DEFAULT OFF (native_gate_runtime_ids_rows, set mode). p4-long3 (4
 * clients): the relay's digest parted at 12689 alone, from the runtime IDs word: client 3's next ID
 * at that boundary was not the others', at 12660/12720/12780 it was, and the caller tables every 10
 * ticks were identical; so one shared allocation landed a tick apart (12689 on one side, 12690 on the
 * other). The window held docking work (a U::Animation::DockDoorStateListener from
 * Container::vfunc674, MoveDocking and RequestDocking scripts). The table only counts; these rows
 * name the tick. Every shared allocation after the seal adds its caller key (rid_caller_hash, low 32
 * bits) to the open row; the gate boundary (rid_frame) closes it with the tick and the next ID:
 *   RUNTIME_IDS_ROW index= tick= next= count= first= last= (slots) threads=moveworker/main/other
 *   seq= (the keys in allocation order) sum= (their set) keys=key:count,... sorted by key, at most
 *   RID_ROW_KEYS (keys_other= the allocations past them; then also head= and tail=, the first and the last
 *   RID_ROW_ENDS keys in allocation order: 18 Nov, a tick of 3,067 allocations on one client and 3,069 on the
 *   other, 374 and 372 in the next, the same 32 keys listed on both: the two that changed tick were past the table)
 * A tick without a shared allocation has no row. Two clients' rows part at the tick and name the
 * key; RUNTIME_IDS_CALLER key= is its stack. Play allocates about 16 a tick: about one row a tick. */
#define RID_ROW_KEYS 32u
#define RID_ROW_RING 1024u
#define RID_ROW_ENDS 4u
typedef struct {uint64_t tick,next,seq,sum;uint32_t count,first,last,keys,other,threads[3];uint32_t key[RID_ROW_KEYS],key_count[RID_ROW_KEYS];
    uint32_t head[RID_ROW_ENDS],tail[RID_ROW_ENDS];} rid_row_t;
static int rid_rows_on;
static rid_row_t rid_row_open,rid_row_ring[RID_ROW_RING];
static volatile LONG64 rid_rows;
/* Under rid_callers_lock: one shared allocation into the open row. */
static void rid_row_add(rid_row_t *r,uint32_t key,unsigned thread,uint32_t slot) {
    if(!r->count) r->first=slot;
    r->last=slot;++r->count;++r->threads[thread<3u?thread:2u];
    if(r->count<=RID_ROW_ENDS) r->head[r->count-1u]=key;
    r->tail[(r->count-1u)%RID_ROW_ENDS]=key;
    r->seq=lockstep_mix(r->seq^key);r->sum+=lockstep_mix(key);
    for(unsigned i=0;i<r->keys;i++) if(r->key[i]==key) {++r->key_count[i];return;}
    if(r->keys<RID_ROW_KEYS) {r->key[r->keys]=key;r->key_count[r->keys]=1;++r->keys;}
    else ++r->other;
}
__attribute__((unused)) static void rid_row_note(uint64_t hash,unsigned thread,unsigned route,uint64_t id) {
    if(!rid_rows_on || !rid_sealed || route!=RID_ROUTE_SHARED) return;
    AcquireSRWLockExclusive(&rid_callers_lock);
    rid_row_add(&rid_row_open,(uint32_t)hash,thread,(uint32_t)id&0x1ffffffu);
    ReleaseSRWLockExclusive(&rid_callers_lock);
}
/* At the gate boundary: the open row, if any, goes to the ring with the tick and the next ID. */
static void rid_row_close(uint64_t tick,uint64_t next) {
    if(!rid_rows_on) return;
    AcquireSRWLockExclusive(&rid_callers_lock);
    rid_row_t r=rid_row_open;memset(&rid_row_open,0,sizeof(rid_row_open));
    ReleaseSRWLockExclusive(&rid_callers_lock);
    if(!r.count) return;
    r.tick=tick;r.next=next;
    for(unsigned i=1;i<r.keys;i++) for(unsigned j=i;j>0 && r.key[j-1]>r.key[j];j--) { /* by key */
        uint32_t k=r.key[j];r.key[j]=r.key[j-1];r.key[j-1]=k;k=r.key_count[j];r.key_count[j]=r.key_count[j-1];r.key_count[j-1]=k;
    }
    const LONG64 index=InterlockedIncrement64(&rid_rows)-1;rid_row_ring[(uint64_t)index%RID_ROW_RING]=r;
}
/* With set mode, before the seal. */
__attribute__((unused)) static int rid_rows_arm(void) {
    if(rid_rows_on) return 1;
    if(rid_mode!=RID_SET || rid_sealed) return 0;
    memset(&rid_row_open,0,sizeof(rid_row_open));rid_rows=0;rid_rows_on=1;return 1;
}
__attribute__((unused)) static int rid_row(uint64_t index,char *out,size_t capacity) {
    const LONG64 count=InterlockedCompareExchange64(&rid_rows,0,0);int n;
    if((LONG64)index>=count) return 0;
    if(count>(LONG64)RID_ROW_RING && index<(uint64_t)(count-(LONG64)RID_ROW_RING))
        return (n=snprintf(out,capacity,"index=%llu evicted=1",(unsigned long long)index))>0 && (size_t)n<capacity?n:0;
    const rid_row_t *r=&rid_row_ring[index%RID_ROW_RING];
    n=snprintf(out,capacity,"index=%llu tick=%llu next=%016llx count=%u first=%x last=%x threads=%u/%u/%u seq=%016llx sum=%016llx keys=",
        (unsigned long long)index,(unsigned long long)r->tick,(unsigned long long)r->next,r->count,r->first,r->last,r->threads[0],r->threads[1],r->threads[2],
        (unsigned long long)r->seq,(unsigned long long)r->sum);
    for(unsigned i=0;n>0 && (size_t)n<capacity && i<r->keys;i++) n+=snprintf(out+n,capacity-(size_t)n,"%s%08x:%u",i?",":"",r->key[i],r->key_count[i]);
    if(n>0 && (size_t)n<capacity && r->other) {
        const unsigned ends=r->count<RID_ROW_ENDS?r->count:RID_ROW_ENDS;
        n+=snprintf(out+n,capacity-(size_t)n," keys_other=%u head=",r->other);
        for(unsigned i=0;n>0 && (size_t)n<capacity && i<ends;i++) n+=snprintf(out+n,capacity-(size_t)n,"%s%08x",i?",":"",r->head[i]);
        if(n>0 && (size_t)n<capacity) n+=snprintf(out+n,capacity-(size_t)n," tail=");
        for(unsigned i=0;n>0 && (size_t)n<capacity && i<ends;i++) n+=snprintf(out+n,capacity-(size_t)n,"%s%08x",i?",":"",r->tail[(r->count-ends+i)%RID_ROW_ENDS]);
    }
    return n>0 && (size_t)n<capacity?n:0;
}
static uint64_t rid_note_caller_cue(const uint32_t *frames,unsigned count,unsigned route,unsigned thread,const char *cue) {
    uint32_t row[RID_FRAMES];memset(row,0,sizeof(row));
    memcpy(row,frames,(count<RID_FRAMES?count:RID_FRAMES)*sizeof(*row));
    rid_caller_add_cue(row,rid_sealed?1u:0u,thread,route,cue);
    return rid_caller_hash(row,rid_sealed?1u:0u,thread,route,cue);
}
__attribute__((unused)) static void rid_note_caller(const uint32_t *frames,unsigned count,unsigned route,unsigned thread) {(void)rid_note_caller_cue(frames,count,route,thread,NULL);}
#ifdef RID_SETATT_CUE
/* A diagnostic build (-DRID_SETATT_CUE): an allocation under SetAttention's handler is counted apart by the class (vtable RVA)
 * and the new level of the object whose attention changed (cue=att_<vtable>_<level>). */
static void rid_setatt_cue(const uint32_t *frames,unsigned count,char *cue) {
    unsigned i=0;while(i<count && frames[i]!=RID_SETATT_HANDLER_RET) ++i;
    if(i==count) return;
    unsigned char *object=(unsigned char*)rid_setatt_object();uintptr_t vt=0;int level=-1;
    if(!object || !read_local(object,&vt,8)) return;
    if(!read_local(object+0x1ec,&level,4)) level=-1;
    snprintf(cue,RID_CUE,"att_%x_%d",(unsigned)(X4R(vt)),level);
}
#endif
/* A stack that creates an MD cue instance (the first two frames). */
static int rid_is_cue(const uint32_t *frames,unsigned count) {return count>=2 && frames[0]==RID_CUE_HANDLER && frames[1]==RID_CUE_CREATE;}
/* ...an AI script context. */
__attribute__((unused)) static int rid_is_ai(const uint32_t *frames,unsigned count) {return count>=2 && frames[0]==RID_CUE_HANDLER && frames[1]==RID_AI_CREATE;}
#ifndef RID_OWN_PLATFORM
/* The created identities hook with this module on: the stack, the route, the original once, the note. */
/* An observer of every assignment's route and ID (lockstep_present_rng.h: the IDs an effect's call takes). */
static void (*rid_assign_observer)(unsigned route,uint64_t id);
static uint64_t rid_assign(void *object,void *caller) {
    const DWORD error=GetLastError();
    uint32_t frames[RID_STACK];
    const unsigned count=rid_frames_of(caller,frames),thread=created_thread_class(),route=rid_route_of(frames,count);
    if(rid_sealed && InterlockedCompareExchange(&unwind_compare_on,0,0)) rid_compare_route(frames,count);
    char cue[RID_CUE];cue[0]=0;
    if(rid_sealed && rid_is_cue(frames,count)) rid_cue_name(cue);
    else if(rid_sealed && rid_is_ai(frames,count)) rid_ai_name(cue);
#ifdef RID_SETATT_CUE
    if(rid_sealed && !cue[0]) rid_setatt_cue(frames,count,cue);
#endif
    SetLastError(error);
    created_assign_fn assign=route==RID_ROUTE_UI?rid_assign_ui:route==RID_ROUTE_VIEW?rid_assign_view:rid_assign_original();
    if(route==RID_ROUTE_SHARED) assign=join_ids_route(assign,count?frames[0]:0u);   /* a hot joiner's load (lockstep_join_ids.h) */
    const uint64_t result=created_assign_execute(assign,object);
    const DWORD after=GetLastError();
    const uint64_t key=rid_note_caller_cue(frames,count,route,thread,cue[0]?cue:NULL);
    rid_row_note(key,thread,route,result);
    if(rid_assign_observer) rid_assign_observer(route,result);
    SetLastError(after);
    return result;
}
#endif
/* The saved map and the load-created identities: order-independent, so table layout does not count. */
static void rid_map_fold(void) {
    rid_map_sum=rid_load_sum=0;rid_map_min=UINT64_MAX;rid_map_max=0;rid_map_count=rid_map_generations=rid_load_count=0;memset(rid_buckets,0,sizeof(rid_buckets));
    for(unsigned i=0;world_identities && i<WORLD_IDENTITY_CAPACITY;i++) {
        const uint64_t runtime=world_identities[i].runtime,saved=world_identities[i].saved;if(!runtime) continue;
        const uint64_t h=lockstep_mix(saved*0x9e3779b97f4a7c15ULL^runtime);rid_map_sum+=h;++rid_map_count;
        rid_buckets[(saved>>15)%RID_BUCKETS]+=(uint32_t)h;
        if(runtime<rid_map_min) rid_map_min=runtime;
        if(runtime>rid_map_max) rid_map_max=runtime;
        if(runtime>>25) ++rid_map_generations;
    }
#ifndef RID_OWN_PLATFORM
    for(unsigned i=0;created_live && i<created_live_count;i++) {
        rid_load_sum+=lockstep_mix(created_live[i].created*0x9e3779b97f4a7c15ULL^created_live[i].runtime);++rid_load_count;
    }
#endif
}
/* At the seal: a test's limit (rid_limit_set) from the head there, never past the table's. */
static void rid_limit_seal(uint32_t head) {
    if(rid_limit_after) rid_limit=head<RID_LIMIT_MAX && rid_limit_after<RID_LIMIT_MAX-head?head+rid_limit_after:RID_LIMIT_MAX;
}
/* The list holds no slot below the agreed one and as many slots as the map says. */
static int rid_walk(unsigned char *map) {
    const rid_counts_t c=rid_counts(map);uint32_t at=c.head,seen=0;rid_below_base=0;
    for(;at && seen<=c.free;seen++) {
        const volatile uint64_t *p=rid_slot(map,at);if(!p) return rid_fail("walk_slot");
        if(at<rid_base) ++rid_below_base;
        at=(uint32_t)(*p>>32);
    }
    if(seen!=c.free) return rid_fail("walk_count");
    return rid_below_base?rid_fail("below_base"):1;
}
/* First live frame, main thread, after the identities are complete. */
static int rid_seal(void) {
    if(!rid_mode) return 1;
    rid_map_fold();int ok=!InterlockedCompareExchange64(&rid_failures,0,0);
    unsigned char *map=rid_map();
    if(map) {
        CRITICAL_SECTION *lock=(CRITICAL_SECTION*)(map+0x10);EnterCriticalSection(lock);
        rid_now=rid_counts(map);rid_next_id=rid_next(map);memcpy(rid_local_now,rid_local,sizeof(rid_local_now));if(rid_mode==RID_SET && ok) ok=rid_walk(map);
        /* with recycling a joiner's high= may come first, from the session (rrc_join_import): the seal only raises it */
        if(rid_mode==RID_SET) {rid_limit_seal(rid_now.head);if(!rrc->on || rid_now.head>rid_high) rid_high=rid_now.head;}
        LeaveCriticalSection(lock);
    } else ok=rid_fail("map");
    rid_sealed=1;return ok;
}
/* Gate boundary (MoveWorker and passes joined): the ID the next allocation would get, the one thing clients must share. */
static int rid_frame(uint64_t tick) {
    if(!rid_mode) return 1;
    unsigned char *map=rid_map();if(!map) return rid_fail("map");
    CRITICAL_SECTION *lock=(CRITICAL_SECTION*)(map+0x10);EnterCriticalSection(lock);
    /* Recycling first (a decided round's slots back on the list, the next round frozen): the next ID read below follows it. */
    if(rid_mode==RID_SET) {rid_free_close(tick);if(!rrc_frame(rrc,map,tick)) rid_fail(rrc->stage);}
    rid_now=rid_counts(map);rid_next_id=rid_next(map);memcpy(rid_local_now,rid_local,sizeof(rid_local_now));
    if(rid_now.head>rid_high) rid_high=rid_now.head;
    LeaveCriticalSection(lock);
    rid_digest=lockstep_mix(lockstep_mix(rid_digest^tick)^rid_next_id);++rid_frames_done;
    rid_row_close(tick,rid_next_id);
    rid_remove_frame(tick+1u);
#ifndef RID_OWN_PLATFORM
    if(!glocal_frame()) rid_fail(glocal_stage);
#endif
    /* The highest slot, not the head: with recycling the head goes back to slots linked again, while a new block still counts. */
    if(rid_mode==RID_SET && rid_high && rid_high>rid_limit) rid_fail("ids_exhausted");
    return !InterlockedCompareExchange64(&rid_failures,0,0);
}
/* native_gate_runtime_ids_limit (a test, default absent: RID_LIMIT_MAX): the limit this many slots past the head at the seal
 * (the load's size differs per save, the head at the seal is the same on every client), so the long-session notices and the
 * stop come within minutes of a load. Set mode, before the seal; rid_seal applies it, at most RID_LIMIT_MAX. */
__attribute__((unused)) static int rid_limit_set(uint32_t after) {
    if(rid_mode!=RID_SET || rid_sealed || !after || after>RID_LIMIT_MAX) return 0;
    rid_limit_after=after;return 1;
}
static void rid_restore(void) {
    if(rid_again_on && rid_mode==RID_SET && rid_map()) {
        unsigned char *map=rid_map();CRITICAL_SECTION *lock=(CRITICAL_SECTION*)(map+0x10);
        EnterCriticalSection(lock);rid_give_low(map);LeaveCriticalSection(lock);
    }
    InterlockedExchange(&rid_active,0);
    if(rid_installed && rid_swap(rid_patched_word,rid_original_word)) {rid_installed=0;rid_restored=1;}
}
static int rid_status(char *out,size_t capacity) {
    /* recycle=off, or round:phase letter (i idle, s sending, d decided):released:pending:kept:failed groups (rrc_status_text has the rest) */
    char recycle[96];
    if(!rrc->on) snprintf(recycle,sizeof(recycle),"off");
    else snprintf(recycle,sizeof(recycle),"%u:%c:%llu:%u:%llu:%llu",rrc->round,rrc_phase_name(rrc->phase)[0],(unsigned long long)rrc->released,rrc->pool_n,
                  (unsigned long long)rrc->kept,(unsigned long long)rrc->groups_failed);
    int n=snprintf(out,capacity,"mode=%s base=%u installed=%d restored=%d stage=%s failures=%lld frame=%llu head_before=%u cut=%u skipped=%u "
        "next=%016llx allocs=%llu head=%u tail=%u free=%u live=%u inserts=%llu generation=%u dropped=%lld digest=%016llx map=%u,%016llx,%llx,%llx,gen:%u load=%u,%016llx below_base=%u callers=%u caller_overflow=%lld "
        "local=%d,ui:%llu/%llu/%u,view:%llu/%llu/%u limit=%u frees=%llu fepoch=%llu:%u fdigest=%016llx high=%u recycle=%s again=%d/low:%u/used:%u/kept:%u/evicted:%u",
        rid_mode==RID_SET?"set":rid_mode==RID_OBSERVE?"observe":"off",rid_base,rid_installed,rid_restored,rid_stage,(long long)rid_failures,(unsigned long long)rid_frames_done,
        rid_head_before,rid_cut,rid_skipped,(unsigned long long)rid_next_id,(unsigned long long)(rid_mode?rid_now.inserts-rid_before.inserts-rid_local_now[RID_ROUTE_UI].allocs-rid_local_now[RID_ROUTE_VIEW].allocs-RID_JOIN_ALLOCS:0),rid_now.head,rid_now.tail,rid_now.free,rid_now.live,(unsigned long long)rid_now.inserts,rid_now.generation,(long long)rid_dropped,
        (unsigned long long)rid_digest,rid_map_count,(unsigned long long)rid_map_sum,(unsigned long long)(rid_map_count?rid_map_min:0),(unsigned long long)rid_map_max,rid_map_generations,
        rid_load_count,(unsigned long long)rid_load_sum,rid_below_base,rid_caller_count,(long long)rid_caller_overflow,(int)rid_local_on,
        (unsigned long long)rid_local_now[RID_ROUTE_UI].allocs,(unsigned long long)rid_local_now[RID_ROUTE_UI].frees,rid_local_now[RID_ROUTE_UI].free,
        (unsigned long long)rid_local_now[RID_ROUTE_VIEW].allocs,(unsigned long long)rid_local_now[RID_ROUTE_VIEW].frees,rid_local_now[RID_ROUTE_VIEW].free,
        rid_mode==RID_SET?rid_limit:0u,    /* limit=: the last shared slot (0: no limit, not set mode); head/limit is the share used */
        (unsigned long long)rid_free_total,(unsigned long long)rid_free_epoch,rid_free_last,(unsigned long long)rid_free_digest,
        rid_mode==RID_SET?rid_high:0u,recycle,rid_again_on,rid_low_given,rid_again_used,rid_again_blocks,rid_again_evicted);   /* high=: the highest shared slot the head stood on; the probe's share used is high/limit */
#ifndef RID_OWN_PLATFORM
    /* the late callers (Windows: the Lua buffer of this row is 1,200 bytes; the Linux gate's 900 stay as they were) */
    if(n>0 && (size_t)n<capacity) n+=snprintf(out+n,capacity-(size_t)n," caller_late=%u/%llu",rid_caller_late_count,(unsigned long long)rid_caller_late_replaced);
#endif
    return n>0 && (size_t)n<capacity?n:0;
}
static int rid_map_row(char *out,size_t capacity) {
    if(!rid_sealed) return 0;
    int n=snprintf(out,capacity,"count=%u sum=%016llx buckets=",rid_map_count,(unsigned long long)rid_map_sum);
    for(unsigned i=0;n>0 && (size_t)n<capacity && i<RID_BUCKETS;i++) n+=snprintf(out+n,capacity-(size_t)n,"%s%08x",i?",":"",rid_buckets[i]);
    return n>0 && (size_t)n<capacity?n:0;
}
/* The index-th used entry, in table order; 0 past the last. */
/* The table as the probe lists it, row 0, 1, 2, ... in one pass (every 300 ticks, ~1,000 rows): row 0 copies the used
 * entries in table order under one shared lock, and the following rows of that pass come from the copy, instead of a scan
 * of the table from its start under the lock for every row (n^2/2 entry reads, the allocating threads held off each time).
 * Any other order of calls reads the live table as before. */
/* The late callers' entries come after the table's (rid_caller_snap_late: the first late index of the pass). */
static rid_caller_t rid_caller_snap[RID_CALLERS+RID_CALLERS_LATE];
static unsigned rid_caller_snap_count,rid_caller_snap_late,rid_caller_snap_next=UINT32_MAX;
static int rid_caller_row(unsigned index,char *out,size_t capacity) {
    const rid_caller_t *found=NULL;rid_caller_t copy;int late=0;
    if(index==0) {
        AcquireSRWLockShared(&rid_callers_lock);
        unsigned n=0;
        for(unsigned i=0;i<RID_CALLERS;i++) if(rid_callers[i].count) rid_caller_snap[n++]=rid_callers[i];
        rid_caller_snap_late=n;
        for(unsigned i=0;i<RID_CALLERS_LATE;i++) if(rid_callers_late[i].count) rid_caller_snap[n++]=rid_callers_late[i];
        ReleaseSRWLockShared(&rid_callers_lock);
        rid_caller_snap_count=n;rid_caller_snap_next=0;
    }
    if(index==rid_caller_snap_next) {
        if(index<rid_caller_snap_count) {copy=rid_caller_snap[index];found=&copy;late=index>=rid_caller_snap_late;rid_caller_snap_next=index+1;}
        else rid_caller_snap_next=UINT32_MAX;
    } else {
        rid_caller_snap_next=UINT32_MAX;unsigned seen=0;
        AcquireSRWLockShared(&rid_callers_lock);
        for(unsigned i=0;i<RID_CALLERS;i++) if(rid_callers[i].count && seen++==index) {copy=rid_callers[i];found=&copy;break;}
        for(unsigned i=0;!found && i<RID_CALLERS_LATE;i++) if(rid_callers_late[i].count && seen++==index) {copy=rid_callers_late[i];found=&copy;late=1;}
        ReleaseSRWLockShared(&rid_callers_lock);
    }
    if(!found) return 0;
    static const char *const threads[3]={"moveworker","main","other"},*const phases[2]={"load","play"},*const routes[RID_ROUTES]={"shared","ui","view"};
    int n=snprintf(out,capacity,"phase=%s thread=%s route=%s count=%llu frames=",phases[found->phase&1u],found->thread<3u?threads[found->thread]:"?",found->route<RID_ROUTES?routes[found->route]:"?",(unsigned long long)found->count);
    for(unsigned i=0;n>0 && (size_t)n<capacity && i<RID_FRAMES;i++) n+=snprintf(out+n,capacity-(size_t)n,"%s%x",i?",":"",found->frames[i]);
    if(n>0 && (size_t)n<capacity && found->cue[0]) n+=snprintf(out+n,capacity-(size_t)n," cue=%s",found->cue);
    if(n>0 && (size_t)n<capacity && rid_rows_on) n+=snprintf(out+n,capacity-(size_t)n," key=%08x",(uint32_t)found->hash);
    if(n>0 && (size_t)n<capacity && late) n+=snprintf(out+n,capacity-(size_t)n," late=1");   /* last: the readers' patterns end at key= */
    return n>0 && (size_t)n<capacity?n:0;
}
