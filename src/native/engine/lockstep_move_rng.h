/* Determinism fix, DEFAULT OFF in the bare gate (a lockstep session's default is on): native_gate_move_rng = true.
 *
 * Seen 16/17 Nov with two clients at a station (lockstep_draw_watch.h, frame mode, run sw42): from the tick the first
 * player arrives, the frame's RNG word parts by one to four steps on many ticks (146 of 500), and comes together
 * again at the next frame's seed. The draws one client makes and the other does not, by drawer:
 *   - BodyClass's weighted pick of a body's next animation (0x374f50, inline PCG, store 0x374fcc) from
 *     BodyClass::Move 0x382015 <- NPC::Move 0x6bc420 (call returning to 0x6bc609): 58 on one client, 53 on the other,
 *     on different ticks;
 *   - a draw of NPC::Move itself (Random at 0x14ddcf0 from 0x6bc6dc): 22 / 23;
 *   - SignalLeak::Move 0x651310 (0x14ddcf0 from 0x651372): 24 on one client only.
 * When a body's animation ends is each client's own (the starts, CHARACTER_PLAY, fall on different ticks from the
 * arrival on), and a signal leak draws by what this client shows. A draw more or less moves every later draw of the
 * frame along the word: in the runs a mass-traffic ship made in such a frame got a pilot with another character
 * macro on one client (the world check then differed at the next census), in others shield values.
 * Here: the Move of U::NPC (vtable 0x2b38a48) and of U::SignalLeak (0x2af7fa8), vfunc 674, runs with the thread's
 * word TLS+0x318 keyed from (tick, the object's portable ID, the class; an object without one: its ordinal among such
 * objects of its class in the tick), and the caller's word is put back afterwards, also when an exception unwinds.
 * Their draws never reach the frame word; two clients whose bodies do the same thing at the same tick still draw the
 * same values. Data only (two vtable entries, CAS), admitted frames on the simulation thread; other threads, boot
 * frames and loading pass through.
 * What it does not do: make the bodies' animations end at the same tick on every client. What follows from an
 * animation's end (the people's scripts hear it: cue instances, their runtime IDs) can still differ.
 * Pins: the first 0x40 bytes of both functions and both entries; else nothing is installed and arming refuses.
 * No stop reason: an entry someone else changed is left as it is at the restore.
 * Status MOVE_RNG: installed, per class calls/drew/draws, objects without a portable ID, calls off the simulation
 * thread, step counts beyond the bound, exceptions.
 * Diagnostic rows (native_gate_move_rng_rows): MOVE_RNG_ROW per Move that drew: tick, class, the object's portable ID
 * (0: none) and its parent's, the number of draws; a ring of MRNG_ROWS, read by index. */
#define MRNG_ROWS 65536u
typedef struct {uint64_t tick,id,parent;uint32_t draws,site;} mrng_row_t;
static mrng_row_t *mrng_ring;
static volatile LONG64 mrng_row_cursor;
static volatile LONG mrng_rows_on;
#define MRNG_SLOT 0x1510u                 /* vfunc 674: Move */
#define MRNG_DOMAIN 0x58344c4d4f564552ULL /* "X4LMOVER" */
#define MRNG_HEAD 0x40u
#define MRNG_SITES 2u
typedef void (*mrng_fn)(void *);
typedef struct {unsigned vtable,target;const char *sha,*name;} mrng_site_t;
static const mrng_site_t mrng_sites[MRNG_SITES]={
    {0x2b38a48u,0x6bc420u,"89c1807783be566ad3b158bf48a3e73b4a630a4609b54cb5b4ad0aaf2333637a","npc"},
    {0x2af7fa8u,0x651310u,"001145f8c3df92dcd20d3a14111ba79cb6fec339d8657aaaaf85d22f404d3361","leak"},
};
static int mrng_installed,mrng_restored;
static unsigned char mrng_swapped[MRNG_SITES];
static volatile LONG mrng_active;
/* A third kind without an entry of its own: a Player's Move (lockstep_player_timer.h holds that entry and calls
 * mrng_player). A player's body picks its animations as an NPC's does (BodyClass::Move from Player::Move 0x71342d),
 * and what the animation system answers it depends on this client's camera most of all: its own player's body is
 * the one the camera sits in (run sw52: a docked player's body started motion 0x21 every 25 ticks, two ticks later
 * on the other client). */
#define MRNG_KINDS 3u
#define MRNG_PLAYER 2u
static volatile LONG64 mrng_calls[MRNG_KINDS],mrng_drew[MRNG_KINDS],mrng_draws[MRNG_KINDS],mrng_unkeyed,mrng_foreign,mrng_unknown,mrng_failures;
static uint64_t mrng_tick=UINT64_MAX;
static uint32_t mrng_ordinal[MRNG_KINDS];
static __thread uint64_t mrng_fallback;   /* the ID of an object without a portable one, when its caller has one for it */
static mrng_fn mrng_original_override; /* tests only */
static __thread uint64_t bclk_npc;       /* body clock rows (below): the NPC whose Move runs on this thread */
static __thread uint64_t bclk_alt;       /* that body's runtime key (BCLK_RUNTIME_TAG, below); 0: none */
#define BCLK_RUNTIME_TAG 0x5254000000000000ULL   /* "RT": a body keyed by its runtime ID (no portable ID yet) */
#define BCLK_RUNTIME_MASK 0x0000ffffffffffffULL
static __thread int bclk_inside;
static __thread void *bclk_self;          /* lockstep_character_play.h's near rule: that NPC (or player) object */
static __thread unsigned bclk_site;       /* its kind: 0 an NPC, MRNG_PLAYER a player */
static const char *mrng_stage="idle";
static void mrng_npc(void *self);
static void mrng_leak(void *self);
static void *mrng_wrapper(unsigned site) {return site?(void*)mrng_leak:(void*)mrng_npc;}
static int mrng_pins(void) {
    for(unsigned i=0;i<MRNG_SITES;i++) {
        void *slot=NULL;
        if(!hash_ok(X4P(mrng_sites[i].target),MRNG_HEAD,mrng_sites[i].sha) || !read_local(X4P(mrng_sites[i].vtable)+MRNG_SLOT,&slot,8)) return 0;
        if(slot!=(void*)(X4P(mrng_sites[i].target)) && !(mrng_installed && mrng_swapped[i])) return 0;
    }
    return 1;
}
/* One Move: the original with the object's own word for this tick. */
static void mrng_run(unsigned site,mrng_fn original,uint64_t *rng,void *self) {
    InterlockedIncrement64(&mrng_calls[site]);
    if(!rng || !InterlockedCompareExchange(&mrng_active,0,0) || !stats.active || boot_phase!=3 || !stats.issued) {original(self);return;}
    if(GetCurrentThreadId()!=ui_thread) {InterlockedIncrement64(&mrng_foreign);original(self);return;}
    if(mrng_tick!=stats.issued) {mrng_tick=stats.issued;memset(mrng_ordinal,0,sizeof(mrng_ordinal));}
    uint64_t runtime=0,id=0,ordinal=0;unsigned klass=0;
    if(read_local((unsigned char*)self+8,&runtime,8) && runtime) id=world_identity_key(runtime,&klass);
    if(!id && mrng_fallback) id=mrng_fallback;
    if(!id) {ordinal=++mrng_ordinal[site];InterlockedIncrement64(&mrng_unkeyed);}
    const uint64_t saved=*rng,seed=lockstep_seed(MRNG_DOMAIN,stats.issued,id,site,ordinal,klass);
    *rng=seed;
    const int body=site!=1;   /* an NPC or a player: its body's clock is the simulation's inside this Move */
    const uint64_t alt=runtime?BCLK_RUNTIME_TAG|(runtime&BCLK_RUNTIME_MASK):0;   /* a body without a portable ID: its runtime key */
    void *const outer_self=bclk_self;const unsigned outer_site=bclk_site;const uint64_t outer_alt=bclk_alt;
    if(body) {bclk_npc=id?id:alt;bclk_alt=alt;bclk_inside=1;bclk_self=self;bclk_site=site;}
    __try {original(self);}
    __finally {
        if(body) {bclk_inside=0;bclk_self=outer_self;bclk_site=outer_site;bclk_alt=outer_alt;}
        const uint64_t exit=*rng;*rng=saved;
        const uint32_t draws=actor_all_steps(seed,exit);
        if(draws==UINT32_MAX) InterlockedIncrement64(&mrng_unknown);
        else if(draws) {InterlockedIncrement64(&mrng_drew[site]);InterlockedAdd64(&mrng_draws[site],draws);}
        if(draws && mrng_ring && InterlockedCompareExchange(&mrng_rows_on,0,0)) {
            unsigned char *parent=NULL;uint64_t parent_runtime=0,parent_id=0;unsigned parent_class=0;
            if(read_local((unsigned char*)self+0x70,&parent,8) && parent && read_local(parent+8,&parent_runtime,8) && parent_runtime)
                parent_id=world_identity_key(parent_runtime,&parent_class);
            const LONG64 index=InterlockedIncrement64(&mrng_row_cursor)-1;
            mrng_ring[(uint64_t)index%MRNG_ROWS]=(mrng_row_t){stats.issued,id,parent_id,draws,site};
        }
        if(AbnormalTermination()) InterlockedIncrement64(&mrng_failures);
    }
}
static void pfppl_refresh(void);   /* lockstep_pilot_foot_people.h */
static __attribute__((noinline)) void mrng_npc(void *self) {
    pfppl_refresh();
    mrng_run(0,mrng_original_override?mrng_original_override:(mrng_fn)(X4P(mrng_sites[0].target)),actor_all_tls_rng(),self);
}
/* lockstep_player_timer.h: a Player's Move in an admitted frame. fallback: an ID for a player without a portable one
 * (a slot's player made by the gate): the same on every client. */
static void mrng_player(mrng_fn original,void *self,uint64_t fallback) {
    mrng_fallback=fallback;
    __try {mrng_run(MRNG_PLAYER,original,actor_all_tls_rng(),self);}
    __finally {mrng_fallback=0;}
}
static __attribute__((noinline)) void mrng_leak(void *self) {
    mrng_run(1,mrng_original_override?mrng_original_override:(mrng_fn)(X4P(mrng_sites[1].target)),actor_all_tls_rng(),self);
}
/* Give every entry we hold back; 1 when none is left. */
static int mrng_unswap(void) {
    int all=1;
    for(unsigned i=0;i<MRNG_SITES;i++) if(mrng_swapped[i]) {
        if(script_rng_slot_swap(mrng_sites[i].vtable+MRNG_SLOT,mrng_wrapper(i),X4P(mrng_sites[i].target))) mrng_swapped[i]=0;else all=0;
    }
    return all;
}
/* Before the first admitted frame, on the simulation thread; an identical rerun answers 1. */
static int mrng_arm(void) {
    if(mrng_installed) return stats.active;
    if(!stats.active || (boot_mode && boot_phase) || stats.issued || GetCurrentThreadId()!=ui_thread) return 0;
    if(!mrng_pins()) {mrng_stage="pins";return 0;}
    memset((void*)mrng_calls,0,sizeof(mrng_calls));memset((void*)mrng_drew,0,sizeof(mrng_drew));memset((void*)mrng_draws,0,sizeof(mrng_draws));
    mrng_unkeyed=mrng_foreign=mrng_unknown=mrng_failures=0;mrng_tick=UINT64_MAX;
    InterlockedExchange(&mrng_active,1);mrng_installed=1;
    for(unsigned i=0;i<MRNG_SITES;i++) {
        if(!script_rng_slot_swap(mrng_sites[i].vtable+MRNG_SLOT,X4P(mrng_sites[i].target),mrng_wrapper(i))) {
            InterlockedExchange(&mrng_active,0);mrng_unswap();mrng_installed=0;mrng_stage="slot";return 0;
        }
        mrng_swapped[i]=1;
    }
    mrng_restored=0;mrng_stage="armed";return 1;
}
static int mrng_rows_arm(void) {
    if(!mrng_installed) return 0;
    if(!mrng_ring) {mrng_ring=VirtualAlloc(NULL,sizeof(mrng_row_t)*MRNG_ROWS,MEM_COMMIT|MEM_RESERVE,PAGE_READWRITE);SESSION_BUFFER(mrng_ring);}
    if(!mrng_ring) return 0;
    InterlockedExchange(&mrng_rows_on,1);return 1;
}
static int mrng_row_text(uint64_t index,char *out,size_t capacity) {
    const LONG64 cursor=InterlockedCompareExchange64(&mrng_row_cursor,0,0);
    if(!mrng_ring || (LONG64)index>=cursor) return 0;
    int n;
    if(cursor>(LONG64)MRNG_ROWS && index<(uint64_t)(cursor-(LONG64)MRNG_ROWS)) n=snprintf(out,capacity,"index=%llu evicted=1",(unsigned long long)index);
    else {
        const mrng_row_t *r=&mrng_ring[index%MRNG_ROWS];
        n=snprintf(out,capacity,"index=%llu tick=%llu class=%s id=%016llx parent=%016llx draws=%u",(unsigned long long)index,
            (unsigned long long)r->tick,r->site<MRNG_SITES?mrng_sites[r->site].name:"player",(unsigned long long)r->id,(unsigned long long)r->parent,r->draws);
    }
    return n>0 && (size_t)n<capacity?n:0;
}
/* Diagnostic (native_gate_body_clock_rows): what BodyClass::Move is told about a body's running animation. It asks
 * the character animation system (the static object 0x31bf8d0, vtable XGfx::SCharacterBaseClass 0x2c90ac8) whether the
 * animation is still active (vfunc 26, 0x129ff00), for its remaining time (vfunc 27, 0x129fff0: the control's float
 * +0x54) and its elapsed time (vfunc 28, 0x12a0060: +0x44), and ends the animation by those (380dd0: not active, or
 * remaining below the sequence's lead, or elapsed above its limit), then posts CharacterAnimationFinishedEvent
 * (37b3f0) and picks the next. The three entries point at wrappers that pass through and row the answer while an
 * NPC's Move runs on the simulation thread: BODY_CLOCK_ROW tick, the NPC's portable ID, which question, the low word
 * of the motion key, the answer. Two clients' rows of the same person and tick tell whether the animation system's
 * answers part (a clock of its own) or only the times they are asked. Observation only. */
#define BCLK_VTABLE 0x2c90ac8u
#define BCLK_ROWS 262144u
typedef struct {uint64_t tick,id,value;uint32_t motion,which;} bclk_row_t;
static bclk_row_t *bclk_ring;
static volatile LONG64 bclk_cursor;
static volatile LONG bclk_on;
static int bclk_installed;
static const unsigned bclk_targets[3]={0x129ff00u,0x129fff0u,0x12a0060u};
static const char *const bclk_shas[3]={   /* the first 0x20 bytes of each */
    "797e08026fa3c0168f909f5fb9d9b39c927f6c401a3f48974278decc9577490f",
    "75989b5e2a01efea0bffc4c3597feb3b5dff4d56795488b27fedabe135e21e9e",
    "75989b5e2a01efea0bffc4c3597feb3b5dff4d56795488b27fedabe135e21e9e"};
/* The clock itself (native_gate_body_clock, a session default; needs native_gate_move_rng and the character play
 * module, which tells the plays). Seen with the rows (run sw49, two clients, both keyed alike): a person's elapsed
 * and remaining time stood still for three or four ticks on one client and then caught up (1.5000 at ticks 2022..2025,
 * 1.6333 at 2026) while the other client's moved every tick: X4 steps a body's animation less often when this
 * client's camera has little of it. BodyClass::Move ends an animation when its remaining time falls below the
 * sequence's lead, so the end fell on different ticks on the two clients, the finished event with it, and the
 * people's scripts ran ticks to seconds apart.
 * Here: when an NPC's Move starts an animation (the play, told by lockstep_character_play.h right after X4's play
 * returned), the gate notes for (that NPC, the motion) the thread's game time and the animation's whole remaining
 * time as X4 answers it at that moment (the control is new: nothing has stepped it yet, so the answer is the same on
 * every client). From then on, inside that NPC's Move, the three answers come from the simulation's time alone:
 * elapsed = now - start, remaining = whole - elapsed (not below 0), active = elapsed < whole, whatever X4's own
 * control says: it lags on a client that steps it rarely, and it can also be gone early (run sw55: a 0.8333 s
 * animation's control was gone at 0.7667 s on the client whose player had just docked). From the tick after the one
 * in which the animation was over by this clock the note is spent, and X4 answers again (an animation started some
 * other way must not meet an old note). Without a noted play (a queued play, another entry than vfunc 17, a body
 * outside an NPC's or a player's Move) X4's answers pass through.
 * Status clock=installed/plays/noted/answers. */
#define BCLK_ENTRIES 4096u
typedef struct {uint64_t id,over_tick;uint32_t motion,used;double start,whole;uint32_t observed;double seen;} bclk_entry_t;   /* over_tick: 0 running */
static bclk_entry_t bclk_entries[BCLK_ENTRIES];
static volatile LONG bclk_clock_on;
static volatile LONG64 bclk_plays,bclk_noted,bclk_answers;
static double (*bclk_now_override)(void);   /* tests only */
static uint32_t bclk_motion_key(uint64_t motion) {return (uint32_t)(motion&0xffffffu)|((uint32_t)(motion>>32&0xffu)<<24);}
static int bclk_now(double *now) {
    if(bclk_now_override) {*now=bclk_now_override();return 1;}
    uint64_t *word=actor_all_tls_rng();
    if(!word) return 0;
    memcpy(now,(unsigned char*)word-0x18,8);   /* TLS+0x300: the thread's game time; the RNG word is TLS+0x318 */
    return isfinite(*now);
}
static bclk_entry_t *bclk_entry(uint64_t id,uint32_t motion,int make) {
    const unsigned first=(unsigned)lockstep_mix(id^((uint64_t)motion*0x9e3779b97f4a7c15ULL))&(BCLK_ENTRIES-1u);
    bclk_entry_t *oldest=NULL;
    for(unsigned n=0;n<16;n++) {
        bclk_entry_t *e=&bclk_entries[(first+n)&(BCLK_ENTRIES-1u)];
        if(e->used && e->id==id && e->motion==motion) return e;
        if(make && (!oldest || !e->used || (oldest->used && e->start<oldest->start))) oldest=e;
    }
    if(!make) return NULL;
    oldest->id=id;oldest->motion=motion;oldest->used=1;oldest->start=0;oldest->whole=-1;oldest->over_tick=0;oldest->observed=0;oldest->seen=0;return oldest;
}
/* A body without a portable ID (3 Dec, the action test rooms --apart, a run on 9.00: two walking station people 'met' at
 * 2,491 on client 1 and 2,492 on client 2, the meeting's cues a tick apart, as in p2fall's hotfix run). Station people built at
 * 600 ran their first Move before their portable IDs were assigned in that tick: the Move's word was keyed by its ordinal,
 * and its body's first play (motion 0x10, CHARACTER_PLAY_ROW npc=0) was not noted, because the clock keyed its notes by the
 * portable ID only. That animation then ended by X4's own control, stepped by each client's camera: at 709 on client 1 and
 * 708 on client 2 for person 800258e538def452 (8002589e304adc38: 713 / 712), and every later pick of theirs fell on other
 * ticks (CHARACTER_PLAY_ROW, all run long). A pick draws from the Move's keyed word before NPC::Move draws the person's next
 * meet check time (+0x5d8, 0x6bc699 / 0x6bc6d7), so the meet check ran on other ticks on the two clients, and the meeting
 * with it. In another run (the same test, every play on the same tick on both clients) nothing parted.
 * Here: such a body's Move keys the clock by its runtime ID (BCLK_RUNTIME_TAG | the ID; runtime IDs are the same on every
 * client, lockstep_runtime_ids.h), so its first play is noted; in its later Moves, with a portable ID, a note it does not
 * hold under that ID is looked up under its runtime key and moved to the portable ID (bclk_find). Status
 * clock=.../runtime=plays noted under a runtime key/notes moved. */
static volatile LONG64 bclk_runtime_plays,bclk_rekeyed;
static bclk_entry_t *bclk_find(uint64_t npc,uint32_t motion) {
    bclk_entry_t *e=bclk_entry(npc,motion,0);
    if(e || !bclk_alt || bclk_alt==npc) return e;
    bclk_entry_t *old=bclk_entry(bclk_alt,motion,0);
    if(!old) return NULL;
    const bclk_entry_t copy=*old;old->used=0;
    e=bclk_entry(npc,motion,1);*e=copy;e->id=npc;e->used=1;
    InterlockedIncrement64(&bclk_rekeyed);return e;
}
static void bclk_note_for(uint64_t npc,unsigned which,uint64_t motion,uint64_t value);
static double bclk_x4(unsigned which,void *self,uint64_t character,uint64_t motion);
/* A play outside its body's Move (27 Nov, the showcase's wharf take: two one-tick mismatches at 4,257 and 4,260). A station
 * person's motion 0x28 started at 4,210 from outside the person's NPC Move (the Move had asked about the motion before it,
 * 0x27, in the same tick), so it was not noted, and its end came from X4's own control: client 1 answered elapsed 1.5333 and
 * not active at 4,256, client 2 one tick later (BODY_CLOCK_ROW, run 20261127-071419: from 4,217 its elapsed stood still for a
 * tick on client 2), the next play with it, and with that the runtime IDs of what followed. The character a Move asks about
 * names the body: the asks inside an NPC's or a player's Move record (character, that body's portable ID); a play elsewhere
 * on the simulation thread in an admitted frame, in the simulation's own scope (lockstep_character_play.h tells), is noted
 * for that body as if its Move had played it. A character asked about by two bodies is left out (ambiguous). Status
 * clock=.../outside. */
#define BCLK_CHARS 4096u
#define BCLK_AMBIGUOUS UINT64_MAX
static struct {uint32_t character,used;uint64_t npc;} bclk_chars[BCLK_CHARS];
static volatile LONG64 bclk_outside,bclk_ambiguous;
/* The character key as the motion's: the 24-bit index and the type byte (the rest of the word is not the key's). */
static uint32_t bclk_char_key(uint64_t character) {return bclk_motion_key(character);}
static void bclk_char_note(uint64_t character,uint64_t npc) {
    const uint32_t key=bclk_char_key(character);
    const unsigned first=(unsigned)lockstep_mix((uint64_t)key*0x9e3779b97f4a7c15ULL)&(BCLK_CHARS-1u);
    for(unsigned n=0;n<16;n++) {
        unsigned at=(first+n)&(BCLK_CHARS-1u);
        if(bclk_chars[at].used && bclk_chars[at].character==key) {
            if(bclk_alt && bclk_chars[at].npc==bclk_alt) bclk_chars[at].npc=npc;   /* the same body, now with its portable ID */
            if(bclk_chars[at].npc!=npc && bclk_chars[at].npc!=BCLK_AMBIGUOUS) {bclk_chars[at].npc=BCLK_AMBIGUOUS;InterlockedIncrement64(&bclk_ambiguous);}
            return;
        }
        if(!bclk_chars[at].used) {bclk_chars[at].used=1;bclk_chars[at].character=key;bclk_chars[at].npc=npc;return;}
    }
}
static uint64_t bclk_char_npc(uint64_t character) {
    const uint32_t key=bclk_char_key(character);
    const unsigned first=(unsigned)lockstep_mix((uint64_t)key*0x9e3779b97f4a7c15ULL)&(BCLK_CHARS-1u);
    for(unsigned n=0;n<16;n++) {
        unsigned at=(first+n)&(BCLK_CHARS-1u);
        if(!bclk_chars[at].used) return 0;
        if(bclk_chars[at].character==key) return bclk_chars[at].npc==BCLK_AMBIGUOUS?0:bclk_chars[at].npc;
    }
    return 0;
}
/* (No longer asked by bclk_played since 7 Dec: an outside play waits for its body, bclk_pending; kept for its tests.)
 * The body a play belongs to: the Move's own, or (sim: the play is the simulation's own scope, outside any Move) the body
 * whose Move asked about the character. 0: none. */
__attribute__((unused)) static uint64_t bclk_play_npc(uint64_t character,int sim,int *outside) {
    *outside=0;
    if(bclk_inside) return bclk_npc;
    if(!sim) return 0;
    const uint64_t npc=bclk_char_npc(character);
    *outside=npc!=0;return npc;
}
/* A play outside every body's Move, waiting for its body (7 Dec 2026, the playtest's first split, game 134224 at 4,842, its
 * journal replay with BODY_CLOCK_ROW: station person 8010eb836266bcde's motion 0x30, 2.3333 s, was started at 4,785 by a
 * play outside the person's Move (CHARACTER_PLAY_ROW npc=0, level=-1) on both clients. Client 1 gave it to the person by
 * the character (bclk_play_npc), client 2 did not: the character key is this process's asset index, and an index X4 had
 * given another person's character before was 'ambiguous' on one client only. Client 2's entry for that motion was an
 * earlier play's, spent, so neither the clock nor the observation took it, and X4's own control answered: its float
 * elapsed 2.33333325 was still below the length at 4,841, one tick after client 1's clock had ended it; the person's next
 * path step (npc_state_machines PerformPath) and its shared runtime IDs came a tick apart, 4,842 and 4,871-4,874.)
 * Such a play no longer goes by the character map: it waits here with the simulation's time of the play and X4's whole
 * length at that moment, and the first ask about that character and motion inside a body's Move (on every client the
 * same Move: the simulation's order) takes it as that body's play, noted as if the Move had played it. A play waits at
 * most BCLK_PENDING_TICKS steps. Not in the join package: a joiner that loads between such a play and its ask answers
 * that animation by its own observation (one step's window). Status clock=.../outside=<waited>/<ambiguous>, pending=
 * <taken>/<expired>. */
#define BCLK_PENDING 64u
#define BCLK_PENDING_TICKS 30u
typedef struct {uint32_t character,motion,used;uint64_t tick;double start,whole;} bclk_pending_t;
static bclk_pending_t bclk_pending[BCLK_PENDING];
static volatile LONG64 bclk_pending_taken,bclk_pending_expired;
static void bclk_pending_add(uint64_t character,uint64_t motion,double start,double whole) {
    bclk_pending_t *slot=NULL,*oldest=NULL;
    for(unsigned i=0;i<BCLK_PENDING;i++) {
        bclk_pending_t *p=&bclk_pending[i];
        if(p->used && stats.issued>p->tick+BCLK_PENDING_TICKS) {p->used=0;InterlockedIncrement64(&bclk_pending_expired);}
        if(!p->used) {if(!slot) slot=p;}
        else if(!oldest || p->tick<oldest->tick) oldest=p;
    }
    if(!slot) {slot=oldest;InterlockedIncrement64(&bclk_pending_expired);}
    *slot=(bclk_pending_t){bclk_char_key(character),bclk_motion_key(motion),1,stats.issued,start,whole};
}
/* An ask inside a body's Move: a waiting play of that character and motion becomes this body's (the oldest first). */
static void bclk_adopt(uint64_t character,uint64_t motion) {
    if(!bclk_inside || !bclk_npc || GetCurrentThreadId()!=ui_thread || !InterlockedCompareExchange(&bclk_clock_on,0,0)) return;
    const uint32_t c=bclk_char_key(character),m=bclk_motion_key(motion);
    bclk_pending_t *found=NULL;
    for(unsigned i=0;i<BCLK_PENDING;i++) {
        bclk_pending_t *p=&bclk_pending[i];
        if(!p->used || p->character!=c || p->motion!=m) continue;
        if(stats.issued>p->tick+BCLK_PENDING_TICKS) {p->used=0;InterlockedIncrement64(&bclk_pending_expired);continue;}
        if(!found || p->tick<found->tick) found=p;
    }
    if(!found) return;
    bclk_entry_t *e=bclk_entry(bclk_npc,m,1);
    e->start=found->start;e->whole=found->whole;e->over_tick=0;e->observed=0;e->seen=0;
    if(e->whole>0.0) InterlockedIncrement64(&bclk_noted);
    found->used=0;InterlockedIncrement64(&bclk_pending_taken);
}
/* lockstep_character_play.h, after X4's play (vfunc 17) answered: character and motion as the play got them; sim: the play
 * ran in the simulation's own scope. Inside a body's Move it is that body's; outside, in the simulation's scope, it waits
 * for its body's next ask (above). */
static void bclk_played(void *self,uint64_t character,uint64_t motion,int started,int sim) {
    if(!InterlockedCompareExchange(&bclk_clock_on,0,0) || GetCurrentThreadId()!=ui_thread) return;
    if(!bclk_inside) {
        if(!sim) return;
        InterlockedIncrement64(&bclk_plays);InterlockedIncrement64(&bclk_outside);
        double now=0,whole=-1;
        if(started && bclk_now(&now)) {
            const double remaining=bclk_x4(1,self,character,motion),elapsed=bclk_x4(2,self,character,motion);
            if(remaining>0.0 && elapsed>=0.0 && isfinite(remaining) && isfinite(elapsed)) whole=remaining+elapsed;
        }
        bclk_pending_add(character,motion,now,whole);   /* whole -1: a play without a control, X4's answers (as inside) */
        return;
    }
    const uint64_t npc=bclk_npc;
    if(!npc) return;
    InterlockedIncrement64(&bclk_plays);
    if((npc&~BCLK_RUNTIME_MASK)==BCLK_RUNTIME_TAG) InterlockedIncrement64(&bclk_runtime_plays);
    bclk_entry_t *e=bclk_entry(npc,bclk_motion_key(motion),1);
    double now=0;e->whole=-1;e->over_tick=0;e->observed=0;
    if(!started || !bclk_now(&now)) return;
    const double remaining=bclk_x4(1,self,character,motion);
    const double elapsed=bclk_x4(2,self,character,motion);
    {uint64_t bits;memcpy(&bits,&remaining,8);bclk_note_for(npc,3,motion,bits);memcpy(&bits,&elapsed,8);bclk_note_for(npc,4,motion,bits);}   /* rows: X4's answers at the play */
    if(!(remaining>0.0) || !(elapsed>=0.0) || !isfinite(remaining) || !isfinite(elapsed)) return;   /* no control yet: X4's answers */
    e->start=now;e->whole=remaining+elapsed;InterlockedIncrement64(&bclk_noted);
}
/* Animations without a noted play (native_gate_body_clock_observe, a session default; 3 Dec, the wharf action test crew,
 * 2 clients: a desync at player 1's hire, 3,093, in every run, with the character near rule and without it). A group of
 * station people built at 2,629 started motion 0x10 with no play through vfunc 17 (no CHARACTER_PLAY_ROW), so the clock had
 * no note and X4's own control answered: from 2,657 client 1 stepped it every fourth tick (elapsed 2.0333, 2.0333, 2.0333,
 * 2.0333, 2.1667...) while client 2 stepped it every tick, so person 800a45bac35d3af2's animation ended and the next began
 * at 2,735 on client 2 and 2,738 on client 1 (BODY_CLOCK_ROW / CHARACTER_PLAY_ROW of run crewd), and the people's
 * scripts parted from there to the hire. X4's step is exact where it happens: client 1's values at its steps equal client
 * 2's at the same ticks. Here: the first ask in a body's Move about a motion without a note takes a note from X4's answers
 * (start = now - elapsed, whole = elapsed + remaining), and every later ask whose elapsed X4 has moved forward since
 * sets start = now - elapsed again; so a client that first saw a stale value is exact from its next step on, and the
 * answers are the simulation's (as for a noted play). An observed note spent by this clock answers 'over' until a play
 * notes the motion (never X4's own state again); a noted play's note is left as it was. A joiner gets observed notes
 * with the session's start and refines none (its X4 played every animation anew at its load). Status
 * clock=.../observed/refined. */
static volatile LONG bclk_observe_on;
static volatile LONG64 bclk_observed,bclk_refined;
static double (*bclk_x4_override)(unsigned which,void *self,uint64_t character,uint64_t motion);   /* tests only: 1 remaining, 2 elapsed */
static double bclk_x4(unsigned which,void *self,uint64_t character,uint64_t motion) {
    if(bclk_x4_override) return bclk_x4_override(which,self,character,motion);
    return ((double(*)(void*,uint64_t,uint64_t))(X4P(bclk_targets[which])))(self,character,motion);
}
/* Animations X4 started at the load (native_gate_body_clock_load: true, a session default, or 'observe'; 11 Dec 2026, runs
 * R1 and R2 of the soak save, two clients on one PC: in sync 6,499 steps, but the MD cues of two air marshals on a dock,
 * NPC_State_Machines STATE_airmarshal_undock's TRANSITION_airmarshal_undock_moveup / ..._moveup_undock, which wait for
 * their NPC's character animation to finish (anim_marshal_moveup_01, a loop: each finish starts the next), woke 3 steps
 * apart in R1 (client 1: 5664, 5753, ...; client 2: 5667, 5756, ...) and 1 step apart in R2, from tick 134 on, every
 * cycle (89 steps). CHARACTER_PLAY_ROW: those two bodies (and one more person) made their first play of the session at
 * 134 on client 1 and 138 on client 2; every other body's plays were on the same ticks. Their animation until then was
 * the one X4 played anew at the load (CHARACTER_PLAY native=43, observed=43 on both), so its end came from the
 * observed note above: X4's elapsed at the first ask, then each forward step of it (refined= differs between the
 * clients from tick 80). For an animation X4 started at its load that elapsed is this client's: a client that draws the
 * body steps its control on its own frames before and around the first step (the first wait of R1 held a client 1 s
 * at tick 0), so the copy put the end, the finished event and the marshal's state cue on another step per client
 * and per run. What X4 does at a load on every client: it plays the animation anew at the load's game time. So here:
 * the session's first ask from the first step on about a motion without a noted play (in the simulation's order of
 * Moves) fixes the session's load time t0 (the game time of that ask, the same on every client); a new observed note whose X4 start (now -
 * elapsed) is at most BCLK_LOAD_SLACK after t0 is an animation of the load: start = t0, whole = X4's length rounded
 * to 1/4096 s (elapsed + remaining, sums of two floats that may part in the last bit), never refined (as a joiner's
 * notes). A note taken in the boot frames before the first step is left to X4 (with the rule on). An animation started
 * later than t0 + slack (a person built in the session, the wharf crew of 3 Dec) is noted as before. 'observe' takes the
 * same decision without applying it. Status load=mode/notes of the load/applied/boot asks left to X4/rule digest/X4
 * digest: the rule digest folds (body, motion, whole) in the order the notes are taken and is the same on every client;
 * the X4 digest folds (body, motion, X4's start to the millisecond) and parts where the clients' copies parted. */
#define BCLK_LOAD_SLACK 1.0
#define BCLK_WHOLE_GRAIN 4096.0
static volatile LONG bclk_load_mode;   /* 0 off, 1 observe, 2 on */
static double bclk_load_t0;
static int bclk_load_t0_set;
static volatile LONG64 bclk_load_notes,bclk_load_applied,bclk_load_boot;
static uint64_t bclk_load_digest,bclk_load_x4_digest;
static void bclk_load_reset(void) {
    bclk_load_t0=0;bclk_load_t0_set=0;bclk_load_notes=bclk_load_applied=bclk_load_boot=0;bclk_load_digest=bclk_load_x4_digest=0;
}
/* A new observed note (X4's start *start, X4's whole *whole): 1 when the rule replaced them (seen: never refined). */
static int bclk_load_rule(uint64_t npc,uint32_t motion,double now,double *start,double *whole) {
    const LONG mode=InterlockedCompareExchange(&bclk_load_mode,0,0);
    if(!mode || !stats.issued) return 0;
    if(!bclk_load_t0_set) {bclk_load_t0=now;bclk_load_t0_set=1;}
    if(!(*start<=bclk_load_t0+BCLK_LOAD_SLACK)) return 0;
    const double w=floor(*whole*BCLK_WHOLE_GRAIN+0.5)/BCLK_WHOLE_GRAIN;
    if(!(w>0.0)) return 0;
    uint64_t wb,ms=(uint64_t)(int64_t)llround(*start*1000.0);memcpy(&wb,&w,8);
    InterlockedIncrement64(&bclk_load_notes);
    bclk_load_digest=lockstep_mix(bclk_load_digest^lockstep_mix(npc^lockstep_mix(((uint64_t)motion<<32)^lockstep_mix(wb))));
    bclk_load_x4_digest=lockstep_mix(bclk_load_x4_digest^lockstep_mix(npc^lockstep_mix(((uint64_t)motion<<32)^lockstep_mix(ms))));
    if(mode!=2) return 0;
    *start=bclk_load_t0;*whole=w;InterlockedIncrement64(&bclk_load_applied);return 1;
}
static void bclk_observe(void *self,uint64_t character,uint64_t motion) {
    double now=0;
    if(!InterlockedCompareExchange(&bclk_observe_on,0,0) || !InterlockedCompareExchange(&bclk_clock_on,0,0) || !bclk_inside || !bclk_npc ||
       GetCurrentThreadId()!=ui_thread || !bclk_now(&now)) return;
    bclk_entry_t *e=bclk_find(bclk_npc,bclk_motion_key(motion));
    if(e && !e->observed) return;   /* a noted play (running, spent or without a control yet): as before */
    if(stats.issued && !bclk_load_t0_set && InterlockedCompareExchange(&bclk_load_mode,0,0)) {bclk_load_t0=now;bclk_load_t0_set=1;}   /* the session's first ask */
    const double elapsed=bclk_x4(2,self,character,motion);
    if(!(elapsed>=0.0) || !isfinite(elapsed)) return;
    if(e && e->whole>0.0) {
        if(!(e->over_tick && stats.issued>e->over_tick) && elapsed>e->seen) {   /* running, X4 stepped it forward: exact */
            e->start=now-elapsed;e->seen=elapsed;InterlockedIncrement64(&bclk_refined);
        }
        return;   /* spent: over until a play notes it */
    }
    const double remaining=bclk_x4(1,self,character,motion);
    if(!(remaining>0.0) || !isfinite(remaining)) return;
    if(!stats.issued && InterlockedCompareExchange(&bclk_load_mode,0,0)==2) {InterlockedIncrement64(&bclk_load_boot);return;}   /* boot frames: X4's, a note from the first step */
    double start=now-elapsed,whole=elapsed+remaining,seen=elapsed;
    if(bclk_load_rule(bclk_npc,bclk_motion_key(motion),now,&start,&whole)) seen=INFINITY;
    if(!e) e=bclk_entry(bclk_npc,bclk_motion_key(motion),1);
    e->start=start;e->whole=whole;e->seen=seen;e->observed=1;e->over_tick=0;InterlockedIncrement64(&bclk_observed);
}
/* The simulation's answer for the NPC whose Move runs: 1 with *elapsed and *whole, 0 = X4's own answers. */
static int bclk_clock(uint64_t motion,double *elapsed,double *whole) {
    double now=0;
    if(!InterlockedCompareExchange(&bclk_clock_on,0,0) || !bclk_inside || !bclk_npc || GetCurrentThreadId()!=ui_thread) return 0;
    bclk_entry_t *e=bclk_find(bclk_npc,bclk_motion_key(motion));
    if(e && e->observed && e->whole>0.0 && e->over_tick && stats.issued>e->over_tick) {   /* an observed note spent: over */
        *elapsed=*whole=e->whole;InterlockedIncrement64(&bclk_answers);return 1;
    }
    if(!e || !(e->whole>0.0) || (e->over_tick && stats.issued>e->over_tick) || !bclk_now(&now)) return 0;
    *elapsed=now>e->start?now-e->start:0.0;*whole=e->whole;
    if(*elapsed>=*whole && !e->over_tick) e->over_tick=stats.issued?stats.issued:1;
    InterlockedIncrement64(&bclk_answers);return 1;
}
static void bclk_note_for(uint64_t npc,unsigned which,uint64_t motion,uint64_t value) {
    if(!bclk_ring || !npc || !InterlockedCompareExchange(&bclk_on,0,0)) return;
    const LONG64 index=InterlockedIncrement64(&bclk_cursor)-1;
    bclk_ring[(uint64_t)index%BCLK_ROWS]=(bclk_row_t){stats.issued,npc,value,(uint32_t)motion,which};
}
static void bclk_note(unsigned which,uint64_t motion,uint64_t value) {if(bclk_inside) bclk_note_for(bclk_npc,which,motion,value);}
/* An ask inside a body's Move: the character is that body's (bclk_char_note). */
static void bclk_asked(uint64_t character) {
    if(bclk_inside && bclk_npc && GetCurrentThreadId()==ui_thread && InterlockedCompareExchange(&bclk_clock_on,0,0)) bclk_char_note(character,bclk_npc);
}
static unsigned char bclk_active(void *self,uint64_t character,uint64_t motion,unsigned char queued) {
    unsigned char r=((unsigned char(*)(void*,uint64_t,uint64_t,unsigned char))(X4P(bclk_targets[0])))(self,character,motion,queued);
    double elapsed=0,whole=0;bclk_asked(character);bclk_adopt(character,motion);bclk_observe(self,character,motion);
    if(bclk_clock(motion,&elapsed,&whole)) r=elapsed<whole;
    bclk_note(0,motion,r);return r;
}
static double bclk_remaining(void *self,uint64_t character,uint64_t motion) {
    double r=((double(*)(void*,uint64_t,uint64_t))(X4P(bclk_targets[1])))(self,character,motion);
    double elapsed=0,whole=0;bclk_asked(character);bclk_adopt(character,motion);bclk_observe(self,character,motion);
    if(bclk_clock(motion,&elapsed,&whole)) r=whole>elapsed?whole-elapsed:0.0;
    uint64_t bits;memcpy(&bits,&r,8);bclk_note(1,motion,bits);return r;
}
static double bclk_elapsed(void *self,uint64_t character,uint64_t motion) {
    double r=((double(*)(void*,uint64_t,uint64_t))(X4P(bclk_targets[2])))(self,character,motion);
    double elapsed=0,whole=0;bclk_asked(character);bclk_adopt(character,motion);bclk_observe(self,character,motion);
    if(bclk_clock(motion,&elapsed,&whole)) r=elapsed;
    uint64_t bits;memcpy(&bits,&r,8);bclk_note(2,motion,bits);return r;
}
static void *bclk_wrapper(unsigned i) {return i==0?(void*)bclk_active:i==1?(void*)bclk_remaining:(void*)bclk_elapsed;}
/* The three entries (before the first tick; the move RNG module armed). rows: the diagnostic ring; clock: the
 * simulation's answers. Either may be asked first; the entries are swapped once. */
static int bclk_arm(int rows,int clock) {
    if(!mrng_installed) return 0;
    if(!bclk_installed) {
        if(stats.issued) return 0;
        for(unsigned i=0;i<3;i++) if(*(void*volatile*)(X4P(BCLK_VTABLE)+(26u+i)*8u)!=(void*)(X4P(bclk_targets[i]))) return 0;
        for(unsigned i=0;i<3;i++) if(!hash_ok(X4P(bclk_targets[i]),0x20,bclk_shas[i])) return 0;
        for(unsigned i=0;i<3;i++) if(!script_rng_slot_swap(BCLK_VTABLE+(26u+i)*8u,X4P(bclk_targets[i]),bclk_wrapper(i))) return 0;
        bclk_installed=1;memset(bclk_entries,0,sizeof(bclk_entries));memset(bclk_chars,0,sizeof(bclk_chars));
        bclk_plays=bclk_noted=bclk_answers=bclk_outside=bclk_ambiguous=bclk_observed=bclk_refined=bclk_runtime_plays=bclk_rekeyed=0;
        memset(bclk_pending,0,sizeof(bclk_pending));bclk_pending_taken=bclk_pending_expired=0;bclk_load_reset();
    }
    if(rows) {
        if(!bclk_ring) {bclk_ring=VirtualAlloc(NULL,sizeof(bclk_row_t)*BCLK_ROWS,MEM_COMMIT|MEM_RESERVE,PAGE_READWRITE);SESSION_BUFFER(bclk_ring);}
        if(!bclk_ring) return 0;
        InterlockedExchange(&bclk_on,1);
    }
    if(clock) InterlockedExchange(&bclk_clock_on,1);
    return 1;
}
/* native_gate_body_clock_load: mode 1 observe, 2 on; needs the clock and its observed notes; a change only before the
 * first step (arming the same mode again keeps the session's t0 and counts). */
static int bclk_load_arm(int mode) {
    if((mode!=1 && mode!=2) || !bclk_installed || !InterlockedCompareExchange(&bclk_clock_on,0,0) ||
       !InterlockedCompareExchange(&bclk_observe_on,0,0)) return 0;
    if(InterlockedCompareExchange(&bclk_load_mode,0,0)==mode) return 1;
    if(stats.issued) return 0;
    bclk_load_reset();InterlockedExchange(&bclk_load_mode,mode);return 1;
}
static void bclk_restore(void) {
    InterlockedExchange(&bclk_on,0);InterlockedExchange(&bclk_clock_on,0);InterlockedExchange(&bclk_observe_on,0);InterlockedExchange(&bclk_load_mode,0);
    if(!bclk_installed) return;
    for(unsigned i=0;i<3;i++) (void)script_rng_slot_swap(BCLK_VTABLE+(26u+i)*8u,bclk_wrapper(i),X4P(bclk_targets[i]));
    bclk_installed=0;
}
static int bclk_row_text(uint64_t index,char *out,size_t capacity) {
    static const char *const names[5]={"active","remaining","elapsed","play_remaining","play_elapsed"};
    const LONG64 cursor=InterlockedCompareExchange64(&bclk_cursor,0,0);
    if(!bclk_ring || (LONG64)index>=cursor) return 0;
    int n;
    if(cursor>(LONG64)BCLK_ROWS && index<(uint64_t)(cursor-(LONG64)BCLK_ROWS)) n=snprintf(out,capacity,"index=%llu evicted=1",(unsigned long long)index);
    else {
        const bclk_row_t *r=&bclk_ring[index%BCLK_ROWS];double value;memcpy(&value,&r->value,8);
        if(r->which==0) n=snprintf(out,capacity,"index=%llu tick=%llu id=%016llx ask=active motion=%08x value=%llu",(unsigned long long)index,
            (unsigned long long)r->tick,(unsigned long long)r->id,r->motion,(unsigned long long)r->value);
        else n=snprintf(out,capacity,"index=%llu tick=%llu id=%016llx ask=%s motion=%08x value=%.4f bits=%016llx",(unsigned long long)index,
            (unsigned long long)r->tick,(unsigned long long)r->id,names[r->which<5?r->which:0],r->motion,value,(unsigned long long)r->value);
    }
    return n>0 && (size_t)n<capacity?n:0;
}
static void mrng_restore(void) {
    bclk_restore();
    InterlockedExchange(&mrng_rows_on,0);
    InterlockedExchange(&mrng_active,0);
    if(!mrng_installed) return;
    if(!mrng_unswap()) return; /* a foreign value stays */
    mrng_installed=0;mrng_restored=1;
}
static int mrng_status(char *out,size_t capacity) {
    int n=snprintf(out,capacity,"installed=%d npc=%lld/%lld/%lld leak=%lld/%lld/%lld player=%lld/%lld/%lld unkeyed=%lld foreign=%lld unknown=%lld restored=%d stage=%s failures=%lld "
        "clock=%d/%lld/%lld/%lld outside=%lld/%lld observed=%d/%lld/%lld runtime=%lld/%lld pending=%lld/%lld load=%d/%lld/%lld/%lld/%016llx/%016llx",
        mrng_installed,(long long)mrng_calls[0],(long long)mrng_drew[0],(long long)mrng_draws[0],(long long)mrng_calls[1],(long long)mrng_drew[1],
        (long long)mrng_draws[1],(long long)mrng_calls[2],(long long)mrng_drew[2],(long long)mrng_draws[2],(long long)mrng_unkeyed,(long long)mrng_foreign,(long long)mrng_unknown,mrng_restored,mrng_stage,(long long)mrng_failures,
        bclk_installed && bclk_clock_on,(long long)bclk_plays,(long long)bclk_noted,(long long)bclk_answers,(long long)bclk_outside,
        (long long)bclk_ambiguous,(int)bclk_observe_on,(long long)bclk_observed,(long long)bclk_refined,(long long)bclk_runtime_plays,(long long)bclk_rekeyed,
        (long long)bclk_pending_taken,(long long)bclk_pending_expired,(int)bclk_load_mode,(long long)bclk_load_notes,(long long)bclk_load_applied,
        (long long)bclk_load_boot,(unsigned long long)bclk_load_digest,(unsigned long long)bclk_load_x4_digest);
    return n>0 && (size_t)n<capacity?n:0;
}
