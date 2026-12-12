/* Determinism fix, DEFAULT OFF: attention from a deterministic simulation
 * viewpoint set instead of each client's camera (native_gate_view_points).
 * Attention (+0x1ec, 1..11) gates physics bodies, per-frame Move work, bullet
 * tests, nav upkeep and the views of AI and MD. Its only computation is the
 * vtable slot 703 (+0x15f8) that U::Component::SetAttention 0x3d5660 calls at
 * 0x3d567d (the single call site of the slot). The viewer-dependent
 * implementations read the local player object g_Universe+0x230 and the camera
 * list g_Universe+0x2c0 (count +0x3c0, player camera +0x3d0):
 *   Positional 0x753350 (interior containing the player -> 10), Object
 *   0x6d20b0 (player or camera within the nearby radius -> 9), Ship 0x7d5110
 *   (ship carrying the player -> 9), Controllable 0x4640e0, Room 0x76e520,
 *   Zone 0x843b20 (player or camera zone -> 8, within size + 50 km -> 7, else
 *   6), Sector 0x78d6a0, Cluster 0x3bb7f0, WalkableModule 0x80e590,
 *   CutsceneAnchor 0x4b9cc0 and the camera-anchor ancestry test 0x3e50e0.
 * The cameras differ per client (in multiplayer each follows its own ship), so
 * native attention differs per client. This module:
 * - points the 20 g_Universe loads of those functions (mov r64,[rip+d32]) at a
 *   pointer slot on a private page near the image; outside an evaluation the
 *   slot holds the live g_Universe, during one it holds a shadow universe whose
 *   player object is the viewpoint and whose camera list is empty;
 * - rewrites the slot-703 call in SetAttention (ff 90 f8 15 00 00) into a call
 *   through the page (ff 15 d32) to view_attention, which evaluates the
 *   object's own slot-703 implementation once per viewpoint and returns the
 *   highest level (the native rules combine viewers by maximum).
 * Viewpoints, latched each admitted frame in slot 6 (gate.view_points_frame):
 * the resolved pilot slot ships in slot order (native_gate_pilot_slots; a dead slot 2..N seated in its own
 * spacesuit: that suit, view_dead_suit), else
 * the local player object (identical on all clients of a same-save census;
 * per client in real multiplayer, so use slots there). Until the first latch
 * the live player object is used. A changed set or viewpoint zone recomputes
 * (SetAttention(x,1), only where +0xd1 marks own attention) every ancestor of
 * the old and new viewpoints, so zones not recomputed by Zone::Move (attention
 * <= 5) follow a viewpoint deterministically. Rendering keeps the camera.
 * 'players' applies this; 'observe' evaluates both and returns the native
 * (camera) result, counting where they differ. Pins: the 11 functions and
 * SetAttention's first chunk (SHA-256 with our bytes read as the originals),
 * every site's opcode and original target. Patches are CAS of the aligned 16
 * bytes holding them, at arm before load; every gate tick re-checks them and
 * the page (stop reason 97); stop restores by CAS and leaves a foreign value
 * marked. One recursive lock serializes evaluations and the latch (the page is
 * shared); evaluations off the MoveWorker are counted (foreign=). No thunk. */
#define VIEW_UNIVERSE 0x3d198f8u
#define VIEW_SET_ATTENTION 0x3d5660u
#define VIEW_CALL 0x3d567du
#define VIEW_SITES 20u
#define VIEW_FUNCS 12u
#define VIEW_MAX 8u   /* one view point per pilot slot (PILOT_SLOTS) */
#define VIEW_PAGE_SIZE 0x10000u
#define VIEW_PAGE_CALL 0x0u     /* view_attention pointer read by the rewritten call */
#define VIEW_PAGE_UNIVERSE 0x8u /* universe pointer read by the rewritten loads */
#define VIEW_PAGE_SHADOW 0x1000u
#define VIEW_SHADOW_SIZE 0x400u
#define VIEW_LEVELS 12u
enum {VIEW_OFF,VIEW_PLAYERS,VIEW_OBSERVE};
static const struct {unsigned rva;unsigned char reg;} view_sites[VIEW_SITES]={
    {0x753387u,0x05},{0x6d2194u,0x05},{0x6d230cu,0x3d},{0x6d2361u,0x05},{0x7d51fdu,0x05},{0x4640f6u,0x05},{0x76e572u,0x05},
    {0x843b83u,0x05},{0x843c70u,0x05},{0x843d86u,0x3d},{0x843db0u,0x05},{0x78d6afu,0x05},{0x78d71cu,0x05},{0x3bb7fau,0x05},
    {0x3e50fau,0x1d},{0x3e5137u,0x05},{0x80e5d9u,0x1d},{0x80e67fu,0x3d},{0x80e709u,0x05},{0x4b9ccau,0x05}};
static const struct {unsigned rva,size;const char *sha;} view_funcs[VIEW_FUNCS]={
    {0x753350u,0x127u,"a95dac8c3bf705530eb7892fac20ee67ed612d1d5e0fc5bb60f9eb84864a82d5"},
    {0x6d20b0u,0x46eu,"9ab119383352cb4b29bc05993a4663eda0f6511aa5b9edaa8a8b950a957b8966"},
    {0x7d5110u,0x15eu,"f77821b926165edbf624dd73550b7b5aad739efda149f619fc75b9e19ea852be"},
    {0x4640e0u,0x76u,"09455658525a263330642a0bbe5ae9688f31548f3e1d6b9cdef07453d0f3588c"},
    {0x76e520u,0x180u,"61ccd72154b8d25d246bb3832ae056b500c6c40ed942ed9e44db05b8841df146"},
    {0x843b20u,0x4a8u,"b92e75128f6a0849de28ef5c913cd2e3c4d724c37edd30c87e25fd9afe099516"},
    {0x78d6a0u,0x92u,"9819542918daad8a1c37ac3a4ce2c817c3ee7d7c6db7ea4e131cbc6c240ab3de"},
    {0x3bb7f0u,0x95u,"0ea6b0eeacb40fec7cd0e8ae0afd7fd480c399a63e95ed8bc03b7ccbadce9324"},
    {0x3e50e0u,0xceu,"c47f943736e0c6a8c1e188bee513ee2757fa2faefed1a6d6f0da199a2a6e4e45"},
    {0x80e590u,0x209u,"4c05a45b34784429976b691519fca6929d80a458de0955c54a3a89c878fb2893"},
    {0x4b9cc0u,0x83u,"2a311784726ca10a6ec90e989db2f0cf3b1ebc874849b833b92451f1585974b0"},
    {VIEW_SET_ATTENTION,0x64u,"8e948a0788bbacca91415cb51e228e73bc416c608d2398b07f05312fb19b56eb"}};
static const unsigned char view_call_original[6]={0xff,0x90,0xf8,0x15,0x00,0x00};
typedef int (*view_attention_fn)(void *);
typedef void (*view_set_attention_fn)(void *,int);
static int view_mode,view_installed,view_restored,view_patched;
static volatile LONG view_active;
static unsigned char *view_page;
static unsigned char view_sites_done[VIEW_SITES],view_call_done;
static void *view_points[VIEW_MAX],*view_previous[VIEW_MAX],*view_previous_zone[VIEW_MAX];
/* A view point that changed sector (17 Nov; lockstep_view_scenes.h sets the function when its group is armed).
 * The latch's refresh makes X4 create the physics bodies of everything whose attention rises around the view point's
 * new place, and X4 asks the zone for its physics scene at that moment. The scenes' table followed the latch one
 * call later (the probe calls the region camera's frame after this one), so the new sector had no scene yet: the
 * objects near the arrival got their level and no body, and nothing asks again while the level stays (seen live: a
 * mine 120 m ahead of player 2's ship in a sector only that player had entered, level 9, no body: no bullet hit
 * it and its sensor never saw the ship; the same mine went off 1.9 s after player 1's ship arrived). With the
 * function set, the table is brought up to the new latch first, and the zone the view point left is refreshed
 * too, so the sector it left drops in this frame as X4's own player's does (its chain is no longer the view
 * point's; zones recompute themselves only up to a second later). Counted: sector_moves=. */
static void (*view_before_refresh)(uint64_t tick);
/* The latch's refresh held (4 Dec; lockstep_view_scenes.h sets the function when its group is armed): 1 while the scenes'
 * zone slot is not ours yet. The group goes in at the gate's join point after the first admitted frame, whose latch
 * ran inside that frame: its refresh raised everything around players 2..N, each object asked X4's own slot for its
 * scene, got none (not X4's player's sector) and made no body, and kept none for as long as its level stayed. After a
 * continue that leaves players 2..N away from player 1 (live s1/s2: the cadet's satellites in cluster_101 took no hit
 * from the suits' repair lasers in six and in eight minutes, even with player 1 beside them from 6000 on; the scenes'
 * pre: count 0 until long after). Held, the refresh is owed and the first latch that finds the slot ours makes it,
 * with the first latch's own refresh of the live player object (refresh_holds= in the scenes' status). */
static int (*view_refresh_hold)(void);
static unsigned view_refresh_owed;   /* 1: a refresh owed; 2: the first latch's own part with it */
static uint64_t view_refresh_holds;
static uint64_t view_previous_zone_id[VIEW_MAX],view_sector_moves;
static unsigned view_count,view_previous_count,view_latched,view_source; /* source: 0 none, 1 slots, 2 player object, 3 occupied ship */
static unsigned view_suits;   /* dead slots' spacesuits in the latched set (view_dead_suit) */
static uint64_t view_ids[VIEW_MAX],view_previous_ids[VIEW_MAX];
/* Phantom players (native_gate_phantom_players, a measurement switch; the module is further down): the ships that stand in
 * for players who are not connected, latched with the view points and evaluated after them. */
#define VIEW_EXTRA_MAX 16u
#define VIEW_EXTRA_STOPS 8u
static void *view_extra_points[VIEW_EXTRA_MAX];
static uint64_t view_extra_ids[VIEW_EXTRA_MAX];
static unsigned view_extra_count;
static uint64_t view_tick=UINT64_MAX,view_frame_calls,view_frame_evaluations,view_frame_differ,view_frame_levels[VIEW_LEVELS];
static uint64_t view_calls,view_evaluations,view_differ,view_first_differ,view_refreshes,view_latches,view_unreadable;
static unsigned view_depth;
static volatile LONG64 view_foreign,view_failures;
static view_set_attention_fn view_set_attention_override; /* tests only; NULL calls the native SetAttention */
/* A view point's chain connected to a new parent (28 Nov, the helm agent's p2transit and crisis5): X4's own rule for its
 * player, widened to every view point. U::Component::ConnectTo 0x3d6e50 re-parents the object (slot 624), then, when
 * the object is in the live player object's +0x70 chain (the ship carrying the player, a carrier carrying that ship),
 * recomputes the NEW PARENT first (SetAttention(parent, 1) at 0x3d6fa8..0x3d6fb0) and only then the object itself
 * (SetAttention(object, 1), the call at 0x3d6fbd). The object's level decides whether it stays active
 * (IsActiveAtAttention 0x3e6a10: level 7 or more and the parent active), and Positional slot 701 0x753480 -> 0x754770
 * releases an inactive object's part animations and bodies (Component +0x208) and builds them anew when it is active
 * again. X4's own player's ship never goes inactive at a re-parent: its new zone is raised before it. A slot ship is not
 * in the live player's chain, so its new zone kept the level it had (6 for a zone nobody is near) until the next latch:
 * take p2transit (28 Nov, run 20261128-035119): slot 2's heavy fighter jumped through Argon Prime's gate 731 into The
 * Reach at tick 729, went inactive at its ConnectTo and was rebuilt in the same tick by the latch's chain refresh
 * (27 new animation listeners, functionregained, its chair back in the default pose: client 2 saw its cockpit from
 * behind the pilot's chair until the end). The same in crisis5's far warp and at a highway entry.
 * Here the call at 0x3d6fbd goes through view_connect_attention: when the object is in the +0x70 chain of a latched
 * view point (every slot's ship, slot 1's too, and the phantom players' ships), the new parent's chain is recomputed
 * first, top-down (each ancestor with its own attention, +0xd1, as the latch's refresh does), then X4 recomputes the
 * object as before. The latched list is the same on every client, so is every raise. 'players' mode only. Counted:
 * connect=installed/raises/calls. */
#define VIEW_CONNECT 0x3d6e50u             /* U::Component::ConnectTo */
#define VIEW_CONNECT_SIZE 0x1beu
#define VIEW_CONNECT_SHA "af2ef64cf720c9b5d9f2220fb3d34052c78e8fa76c5f174cdb51a7fa9d5253f1"
#define VIEW_CONNECT_CALL 0x3d6fbdu        /* mov edx,1; mov rcx,rdi; here: call SetAttention */
#define VIEW_STUB_SIZE 0x1000u
static int view_connect_on=1;              /* 0: X4's rule for its own player only, as before 28 Nov (tests) */
static int view_connect_done;
static unsigned char *view_stub_page;      /* near the image, executable: the jump to view_connect_attention */
static volatile LONG64 view_connect_calls,view_connect_raises;
static int view_connect_pinned(void);
static void view_connect_bytes(int patched,unsigned char out[5]);
static int view_connect_state(void);
static unsigned char *view_stub_near(void);
static const char *view_stage="idle";
static int32_t view_disp_to(unsigned rva,unsigned length,const unsigned char *target) {
    return (int32_t)((intptr_t)target-(intptr_t)(X4P(rva)+length));
}
static int view_disp_fits(unsigned rva,unsigned length,const unsigned char *target) {
    intptr_t d=(intptr_t)target-(intptr_t)(X4P(rva)+length);return d>=INT32_MIN && d<=INT32_MAX;
}
/* Write n bytes at rva through CAS of each aligned 16-byte block they touch;
 * every touched byte must hold 'expected' first. Blocks already rewritten are
 * put back when a later block fails. Bytes across two blocks are no single write: another thread can run the
 * code between the two CASes (4 Dec: a call's displacement torn at the nav mesh's restore; lockstep_nav_mesh.h
 * nmesh_split_cas writes such a call safely). A span inside one page is made writable once, so the blocks at
 * least follow back to back. */
static int view_cas_bytes(unsigned rva,const unsigned char *expected,const unsigned char *value,unsigned n) {
    unsigned first=rva&~15u,last=(rva+n-1)&~15u,done=0;
    DWORD span_old=0,span_ignored;
    const int span=last!=first && ((uintptr_t)X4P(first)>>12)==((uintptr_t)X4P(last)>>12) &&
                   VirtualProtect(X4P(first),last+16-first,PAGE_EXECUTE_READWRITE,&span_old)!=0;
    for(unsigned block=first;block<=last;block+=16) {
        unsigned char *p=X4P(block);DWORD old=PAGE_EXECUTE_READWRITE,ignored;
        int ok=span || VirtualProtect(p,16,PAGE_EXECUTE_READWRITE,&old)!=0;
        if(ok) {
            unsigned __int128 current,desired;memcpy(&current,(const void*)p,16);desired=current;
            for(unsigned i=0;i<16;i++) {
                unsigned at=block+i;if(at<rva || at>=rva+n) continue;
                if(((unsigned char*)&current)[i]!=expected[at-rva]) ok=0;
                ((unsigned char*)&desired)[i]=value[at-rva];
            }
            if(ok) ok=__sync_val_compare_and_swap((unsigned __int128*)p,current,desired)==current;
            if(!span) {VirtualProtect(p,16,old,&ignored);FlushInstructionCache(GetCurrentProcess(),p,16);}
        }
        if(!ok) {
            for(unsigned back=first;back<block;back+=16) {
                unsigned char *q=X4P(back);DWORD o2,i2;if(!VirtualProtect(q,16,PAGE_EXECUTE_READWRITE,&o2)) continue;
                unsigned __int128 c2,d2;memcpy(&c2,(const void*)q,16);d2=c2;
                for(unsigned i=0;i<16;i++) {unsigned at=back+i;if(at>=rva && at<rva+n) ((unsigned char*)&d2)[i]=expected[at-rva];}
                __sync_val_compare_and_swap((unsigned __int128*)q,c2,d2);
                VirtualProtect(q,16,o2,&i2);FlushInstructionCache(GetCurrentProcess(),q,16);
            }
            if(span) {VirtualProtect(X4P(first),last+16-first,span_old,&span_ignored);FlushInstructionCache(GetCurrentProcess(),X4P(first),last+16-first);}
            return 0;
        }
        ++done;
    }
    if(span) {VirtualProtect(X4P(first),last+16-first,span_old,&span_ignored);FlushInstructionCache(GetCurrentProcess(),X4P(first),last+16-first);}
    return done==((last-first)/16+1);
}
static void view_site_bytes(unsigned i,int patched,unsigned char out[4]) {
    int32_t d=patched?view_disp_to(view_sites[i].rva,7,view_page+VIEW_PAGE_UNIVERSE):view_disp_to(view_sites[i].rva,7,X4P(VIEW_UNIVERSE));
    memcpy(out,&d,4);
}
static void view_call_bytes(int patched,unsigned char out[6]) {
    if(!patched) {memcpy(out,view_call_original,6);return;}
    int32_t d=view_disp_to(VIEW_CALL,6,view_page+VIEW_PAGE_CALL);out[0]=0xff;out[1]=0x15;memcpy(out+2,&d,4);
}
/* Each site's opcode and its original target or our page; returns 0 original, 1 ours, -1 other. */
static int view_site_state(unsigned i) {
    unsigned char head[3],disp[4],mine[4],orig[4];
    if(!read_local(X4P(view_sites[i].rva),head,3) || !read_local(X4P(view_sites[i].rva)+3,disp,4)) return -1;
    if(head[0]!=0x48 || head[1]!=0x8b || head[2]!=view_sites[i].reg) return -1;
    view_site_bytes(i,0,orig);if(!memcmp(disp,orig,4)) return 0;
    if(view_page) {view_site_bytes(i,1,mine);if(!memcmp(disp,mine,4)) return 1;}
    return -1;
}
static int view_call_state(void) {
    unsigned char now[6],mine[6];if(!read_local(X4P(VIEW_CALL),now,6)) return -1;
    if(!memcmp(now,view_call_original,6)) return 0;
    if(view_page) {view_call_bytes(1,mine);if(!memcmp(now,mine,6)) return 1;}
    return -1;
}
/* Pins with every site and the call read as the originals. */
static int view_pins(void) {
    static unsigned char copy[0x4b0];
    for(unsigned f=0;f<VIEW_FUNCS;f++) {
        unsigned rva=view_funcs[f].rva,size=view_funcs[f].size;
        if(size>sizeof(copy) || !read_local(X4P(rva),copy,size)) return 0;
        lkey_unpatch_rva(rva,copy,size);   /* lockstep_load_keys.h: its entry patch read as X4's bytes (if it armed first) */
        for(unsigned i=0;i<VIEW_SITES;i++) {
            unsigned at=view_sites[i].rva;if(at<rva || at+7>rva+size) continue;
            if(view_site_state(i)<0) return 0;
            unsigned char orig[4];view_site_bytes(i,0,orig);memcpy(copy+(at-rva)+3,orig,4);
        }
        if(VIEW_CALL>=rva && VIEW_CALL+6<=rva+size) {
            if(view_call_state()<0) return 0;
            memcpy(copy+(VIEW_CALL-rva),view_call_original,6);
        }
        if(!hash_ok(copy,size,view_funcs[f].sha)) return 0;
    }
    return !view_connect_on || view_connect_pinned();
}
/* lockstep_pilot_room_attention.h: X4's bytes of [rva, rva+size) at base into copy, with each of this module's sites in
 * the range read as its original (the original, or exactly this module's patch); 0 when a site holds anything else. The
 * displacements are image-relative, the same for any base holding X4's bytes. */
static int view_as_original(const unsigned char *base,unsigned rva,unsigned size,unsigned char *copy) {
    if(!base || !read_local(X4B(base,rva),copy,size)) return 0;
    if(base==image) lkey_unpatch_rva(rva,copy,size);   /* lockstep_load_keys.h: its entry patches as X4's bytes */
    for(unsigned i=0;i<VIEW_SITES;i++) {
        const unsigned at=view_sites[i].rva;
        unsigned char orig[4],mine[4];
        if(at<rva || at+7>rva+size) continue;
        view_site_bytes(i,0,orig);
        if(!memcmp(copy+(at-rva)+3,orig,4)) continue;
        if(!view_page) return 0;
        view_site_bytes(i,1,mine);
        if(memcmp(copy+(at-rva)+3,mine,4)) return 0;
        memcpy(copy+(at-rva)+3,orig,4);
    }
    if(VIEW_CALL>=rva && VIEW_CALL+6<=rva+size && memcmp(copy+(VIEW_CALL-rva),view_call_original,6)) {
        unsigned char mine[6];
        if(!view_page) return 0;
        view_call_bytes(1,mine);
        if(memcmp(copy+(VIEW_CALL-rva),mine,6)) return 0;
        memcpy(copy+(VIEW_CALL-rva),view_call_original,6);
    }
    if(VIEW_CONNECT_CALL>=rva && VIEW_CONNECT_CALL+5<=rva+size) {
        unsigned char orig[5],mine[5];view_connect_bytes(0,orig);
        if(memcmp(copy+(VIEW_CONNECT_CALL-rva),orig,5)) {
            if(!view_stub_page) return 0;
            view_connect_bytes(1,mine);
            if(memcmp(copy+(VIEW_CONNECT_CALL-rva),mine,5)) return 0;
            memcpy(copy+(VIEW_CONNECT_CALL-rva),orig,5);
        }
    }
    return 1;
}
static unsigned char *view_page_near(void) {
    uintptr_t at=(uintptr_t)(X4P(VIEW_SET_ATTENTION))&~(uintptr_t)65535;
    for(uintptr_t distance=65536;distance<0x70000000;distance+=65536)
        for(int sign=-1;sign<=1;sign+=2) {
            uintptr_t candidate=sign<0?at-distance:at+distance;
            unsigned char *p=VirtualAlloc((void*)candidate,VIEW_PAGE_SIZE,MEM_RESERVE|MEM_COMMIT,PAGE_READWRITE);
            if(!p) continue;
            int fits=view_disp_fits(VIEW_CALL,6,p+VIEW_PAGE_CALL);
            for(unsigned i=0;fits && i<VIEW_SITES;i++) fits=view_disp_fits(view_sites[i].rva,7,p+VIEW_PAGE_UNIVERSE);
            if(fits) return p;
            VirtualFree(p,0,MEM_RELEASE);
        }
    return NULL;
}
static void view_roll(void) {
    if(view_tick==stats.issued) return;
    view_tick=stats.issued;view_frame_calls=view_frame_evaluations=view_frame_differ=0;
    memset(view_frame_levels,0,sizeof(view_frame_levels));
}
static CRITICAL_SECTION view_lock;
static int view_lock_ready;
#include "lockstep_view_cameras.h"   /* the simulation's own cutscene cameras as viewers */
/* Hybrid sectors (lockstep_hybrid.h, native_gate_hybrid, default off): which latched points count for an
 * object, which slots this client leaves out of the latch, where its own owned point is. */
static int hyb_point_counts(unsigned i,const void *object);
static int hyb_latch_skip(unsigned slot_index);
static int hyb_latch_own(unsigned slot_index);
static int hyb_latch_begin(uint64_t tick);
static void hyb_latch_check(void);
static void hyb_view_index_set(int index);
/* One object's attention from the viewpoint set; the native implementation runs
 * with the shadow universe, once per viewpoint (none: once without a viewer).
 * With hybrid sectors a client's own owned point counts only inside its sector;
 * no counting point at all is the evaluation without a viewer.
 * A view point itself evaluates at least VIEW_POINT_FLOOR (9), as X4's own player's ship does: Ship::ComputeAttention
 * 0x7d5110 returns 9 for the ship the player object's +0x70 chain passes through, at any time. With the view point as the
 * shadow player that chain starts at the ship's parent, so the ship came out by distance (Object 0x6d20b0: 9 at distance
 * 0), and that rule returns the level of an ancestor (Positional 0x753350) while the ship's zone is not active
 * (IsActiveAtAttention 0x3e6a10 below 7): the moment a slot ship is connected into a zone nobody has raised yet. Seen on
 * every client alike (in sync, a visible fault): take hv2 (27 Nov, the helm agent's p4dock in two slots), slot 2's heavy
 * fighter a7949 under X4's docking autopilot entered a temporary zone at tick 1080, its ConnectTo (0x3d6fc2) evaluated
 * it to 5, so it went inactive (Positional slot 701: its part animations, 27 listeners, and its bodies released), and the
 * latch's refresh of its chain raised it to 9 in the same tick (180 animation units and 10 bodies made again; the chair
 * came back swivelled, the walk mesh was generated again). Player 1's own ship never dropped. Counted: point_floor=. */
#define VIEW_POINT_FLOOR 9
static uint64_t view_point_floors;
static int view_evaluate(view_attention_fn native,void *object) {
    volatile uint64_t *slot=(volatile uint64_t *)(view_page+VIEW_PAGE_UNIVERSE);
    void **player=(void**)(view_page+VIEW_PAGE_SHADOW+0x230);
    uint64_t saved_slot=*slot;void *saved_player=*player;
    void *points[VIEW_MAX];unsigned n=0;
    if(view_latched) {n=view_count;memcpy(points,view_points,sizeof(points));}
    else {
        unsigned char *universe=*(unsigned char*volatile*)(X4P(VIEW_UNIVERSE));void *p=NULL;
        if(universe && read_local(universe+0x230,&p,8) && p) {points[0]=p;n=1;}
    }
    int best=0;unsigned counted=0;++view_depth;
    if(vcam_shown) vcam_anchors();   /* the stand-in cameras' anchors, found again by their IDs */
    *slot=(uint64_t)(uintptr_t)(view_page+VIEW_PAGE_SHADOW);
    for(unsigned i=0;i<n;i++) {
        if(!hyb_point_counts(i,object)) continue;
        *player=points[i];*slot=(uint64_t)(uintptr_t)(view_page+VIEW_PAGE_SHADOW);
        int r=native(object);++view_evaluations;++view_frame_evaluations;++counted;
        if(points[i]==object && r<VIEW_POINT_FLOOR) {r=VIEW_POINT_FLOOR;++view_point_floors;}
        if(r>best) best=r;
    }
    for(unsigned i=0;view_latched && i<view_extra_count;i++) { /* the phantom players' ships, each a viewer like a player's */
        uint64_t id=0;
        if(!read_local((unsigned char*)view_extra_points[i]+8,&id,8) || id!=view_extra_ids[i]) continue; /* gone since the latch */
        *player=view_extra_points[i];*slot=(uint64_t)(uintptr_t)(view_page+VIEW_PAGE_SHADOW);
        int r=native(object);++view_evaluations;++view_frame_evaluations;++counted;
        if(view_extra_points[i]==object && r<VIEW_POINT_FLOOR) {r=VIEW_POINT_FLOOR;++view_point_floors;}
        if(r>best) best=r;
    }
    if(!counted) {*player=NULL;*slot=(uint64_t)(uintptr_t)(view_page+VIEW_PAGE_SHADOW);best=native(object);++view_evaluations;++view_frame_evaluations;}
    --view_depth;*player=saved_player;*slot=saved_slot;
    return best;
}
/* Diagnostic rows, DEFAULT OFF (native_gate_view_rows): one row whenever an
 * object's evaluated level (and in 'observe' the camera level) differs from its
 * previous evaluation: tick, portable key (saved or created ID, 0 unmapped),
 * class, the vtable RVA (which slot-703 implementation ran) and the levels.
 * Comparing two clients' rows names the objects whose attention still depends
 * on something per-client, and the implementation that computed it. Rows start
 * with the first admitted frame (loading evaluations are not recorded) and name
 * the trigger: the first image return address above SetAttention 0x3d5660 on
 * the stack (which caller asked for the evaluation: a camera enter/leave
 * handler, a container's Move, the parent propagation 0x3d5880, ...).
 * cam-B4: client 2's fixtures drop from 9 to 8 at ticks 47..63 while client
 * 1's stay at 9, so evaluations or their triggers still differ per client. */
/* A diagnostic build may keep more rows and deeper chains (-DVIEW_ROW_RING=65536u -DVIEW_ROW_CHAIN=12u). */
#ifndef VIEW_ROW_RING
#define VIEW_ROW_RING 8192u
#endif
#ifndef VIEW_ROW_CHAIN
#define VIEW_ROW_CHAIN 4u
#endif
#define VIEW_ROW_SEEN 262144u
/* A row's search of the seen table stops after this many slots (log-1: the rows run in every game with
 * native_gate_desync_rings; a table near full in a long game must not cost a full scan per evaluation): counted as full. */
#define VIEW_ROW_PROBES 1024u
typedef struct {uint64_t tick,key;uint32_t vtable,trigger,chain[VIEW_ROW_CHAIN];int level,camera;unsigned char klass;} view_row_t;
static view_row_t view_row_ring[VIEW_ROW_RING];
static struct {const void *object;int level,camera;} view_row_seen[VIEW_ROW_SEEN];
static volatile LONG64 view_rows;
static int view_rows_armed,view_rows_started;
static uint64_t view_row_full;
/* The caller of SetAttention: the first image frame outside 0x3d5660..0x3d5880. */
/* The first image return address above SetAttention and, when chain is given,
 * the next four image return addresses above it (who asked the caller: e.g. the
 * creator of a component whose ConnectTo evaluated it); 0xffffffff when absent. */
static uint32_t view_row_trigger_depth(uint32_t *chain,unsigned depth) {
    void *frames[24+VIEW_ROW_CHAIN];USHORT n=unwind_capture(1,24+VIEW_ROW_CHAIN,frames,NULL);uint32_t trigger=0xffffffffu;unsigned k=0;
    if(chain) for(unsigned i=0;i<depth;i++) chain[i]=0xffffffffu;
    for(USHORT i=0;i<n;i++) {
        unsigned char *p=frames[i];if(p<image || p>=X4P(0x6fa9000)) continue;
        uint32_t rva=(uint32_t)(X4R(p));if(rva>=0x3d5660u && rva<0x3d5880u) continue;
        if(trigger==0xffffffffu) {trigger=rva;if(!chain) break;continue;}
        if(k<depth) chain[k++]=rva;else break;
    }
    return trigger;
}
static uint32_t view_row_trigger_chain(uint32_t *chain) {return view_row_trigger_depth(chain,4);}
static uint32_t view_row_trigger(void) {return view_row_trigger_chain(NULL);}
/* Camera-triggered evaluations, DEFAULT OFF (native_gate_view_triggers =
 * 'block' | 'observe'). Camera::0x97dff0 posts CameraEnteredEvent/CameraLeftEvent
 * to the components of the camera's old and new context whenever the camera's
 * context changes, so per client. Their handlers re-evaluate attention:
 * Ship OnCameraEntered/Left (slots 366/367, 0x7cddc0/0x7cde70: itself), the Zone
 * and Highway handler 0x83a3d0 (its class-6 children, then itself) and Cluster
 * OnCameraLeft 0x3ba8b0 (itself). With view points the result no longer depends
 * on the camera, but when it is computed still does: a value refreshed on one
 * client stays stale on the other (cam-B4: client 2's fixtures 9 -> 8 at 47..63,
 * client 1's stay 9). Cutscene shots (the cockpit's target and comm monitors,
 * conversations) are per-client presentation too and re-evaluate directly: the
 * shot end 0x10d5f00 (SetAttention(shot target, 1), from Cutscenes::Shot
 * slot 2 and 0x10d5e50), the shot camera update 0x10d5f90 (re-anchors a
 * cutscene camera, posts 0x97dff0's camera events for it and re-evaluates the
 * new anchor; from ShotCamera::vfunc2 0x10d7f60 and CameraAnimated::vfunc2
 * 0x10e22f0) and those two slot-2 functions themselves. st3-P15L (3 clients,
 * clients 2 and 3 anchored in other sectors): client 1, in the cockpit, ran one
 * evaluation more than clients 2 and 3 (whose counts stayed equal) at ticks 35,
 * 35, 36, 156, ..., 691, and fighters near its camera took collision damage
 * there alone by the 900 capture. 'block' returns the object's current attention
 * for an evaluation whose SetAttention caller is one of these nine call sites
 * (no change, no propagation); 'observe' only counts them (status: triggers=
 * the five camera handlers, cutscene= the four shot sites). Other triggers
 * (viewpoint changes, container and zone Moves, the parent propagation,
 * ConnectTo) are untouched. */
#define VIEW_TRIGGERS 9u
#define VIEW_TRIGGER_CAMERA 5u /* the first five sites: camera enter/leave handlers; then cutscene shots */
enum {VIEW_TRIGGER_OFF,VIEW_TRIGGER_BLOCK,VIEW_TRIGGER_OBSERVE};
static const uint32_t view_trigger_sites[VIEW_TRIGGERS]={0x7cdde0u,0x7cde90u,0x83a47bu,0x83a49cu,0x3baabeu,
    0x10d5f5bu,0x10d686bu,0x10d831au,0x10e2b00u};
static int view_trigger_mode;
static uint64_t view_trigger_counts[VIEW_TRIGGERS],view_trigger_blocked;
/* Each site is a 5-byte call to SetAttention ending at the listed return address. */
static int view_trigger_sites_ok(void) {
    for(unsigned i=0;i<VIEW_TRIGGERS;i++) {
        unsigned char call[5];int32_t rel;
        if(!read_local(X4P(view_trigger_sites[i])-5,call,5) || call[0]!=0xe8) return 0;
        memcpy(&rel,call+1,4);if(view_trigger_sites[i]+(uint32_t)rel!=VIEW_SET_ATTENTION) return 0;
    }
    return 1;
}
/* Index of a camera-handler call site, or -1. */
static int view_trigger_match(uint32_t trigger) {
    for(unsigned i=0;i<VIEW_TRIGGERS;i++) if(trigger==view_trigger_sites[i]) return (int)i;
    return -1;
}
/* 1 when the evaluation is replaced by the object's current level (*result). */
static int view_trigger_apply(void *object,int index,int *result) {
    if(index<0) return 0;
    ++view_trigger_counts[index];
    if(view_trigger_mode!=VIEW_TRIGGER_BLOCK) return 0;
    vcam_note(view_trigger_sites[index]);   /* a simulation cutscene's camera shot: a viewer from the next latch on */
    int current=0;if(!read_local((unsigned char*)object+0x1ec,&current,4)) {++view_unreadable;return 0;}
    ++view_trigger_blocked;*result=current;return 1;
}
static int view_triggers_arm(int mode) {
    /* An identical re-arm (the UI reloads after the snapshot load) is accepted even after the first tick. */
    if(view_trigger_mode) return view_trigger_mode==mode;
    if((mode!=VIEW_TRIGGER_BLOCK && mode!=VIEW_TRIGGER_OBSERVE) || !view_installed || stats.issued || GetCurrentThreadId()!=ui_thread) return 0;
    if(!view_trigger_sites_ok()) {view_stage="trigger_sites";return 0;}
    memset(view_trigger_counts,0,sizeof(view_trigger_counts));view_trigger_blocked=0;view_trigger_mode=mode;return 1;
}
/* Evaluations a client's own UI asks for, DEFAULT OFF (native_gate_view_ui =
 * 'block' | 'observe'). p4-long2 (4 own cockpits, build133): one input action on
 * client 4 alone (PILOT_INPUTS dispatch 0/0/2 -> 1/0/12, a SPACE edge, uihold
 * from 14731 to the end) opened the map: AddHoloMap 0x22c270 builds U::HoloMap
 * in "the player's room" (in client 4's presentation scope that is slot 4's
 * cockpit room) from UI::CUIController::Move. In that UI frame client 4 ran
 * about 185 evaluations more than the others, two stations of sector 729
 * changed level (MD ObjectChangedAttention, signal_leaks.xml, its cue instances
 * created inside the scope: route=ui), and by the 15000 capture 614 objects of
 * tempzone 2e2ce, the canonical player 11e12 among them, held other levels.
 * None of the nine trigger sites above is on that path. With view points the
 * level an evaluation computes no longer depends on the camera, but whether it
 * runs does, and inside a presentation scope the canonical player wears slot
 * k's identity (its parent is slot k's room), so what it computes for the player
 * and its ancestors is per client too. So an evaluation on the frame thread
 * inside a client-local scope is presentation, not simulation:
 *   present  a presentation scope is open (lockstep_pilot_present.h: slot 6,
 *            slot 10, the slot-4 dispatch of presentation ids, refill, pick);
 *   view     a call this client makes alone for its own view (rid_scope);
 *   dispatch the stock slot-4 dispatch of a presentation id (any client);
 *   render   VBI slot 10, GameRender::Move (render_rng_in_slot; else its body
 *            on the stack);
 *   ui       VBI slot 6, UI::CUIController::Move (the UI replay's depth, else
 *            its body on the stack), except the probe's own frame
 *            (gate.runtime_ids_probe) and the gate's own viewpoint refresh.
 * 'block' returns such an evaluation's current level (no change, no
 * propagation, no event) unless the object is the client's own: its runtime ID
 * comes from a local list (native_gate_runtime_ids_local, blocks 30/31: the
 * HoloMap, UI elements, effects), which the UI needs evaluated as stock does
 * (ui_local=). Without the local lists every object counts as shared, so the
 * probe asks for them with 'block'. 'observe' only counts.
 *
 * camera: p4-long4 (presses: OPEN_MAP on client 4 at 3000, on client 1, which
 * presents nothing, at 9000) parted both clients although the five camera
 * handlers and all of the above were blocked. Two ticks after AddHoloMap (3001,
 * 9001) a U::Camera died on that client: the deleting destructor 0x978fd0 ->
 * ~Camera 0x9794a0 -> 0x97dff0(camera, its anchor, NULL), which posts
 * CameraLeftEvent at once (PostEvent 0x99a3f0, dispatch 0x99c5b0) to the
 * anchor's ancestors. Two of their handlers are none of the nine trigger
 * sites: 0x6b8540 (if the target is the listener: SetAttention(it, 1) by
 * tail call, so the evaluation's trigger is the dispatch 0x99c5b0 that every
 * event shares) re-evaluated the canonical player's cockpit ae79f to 9 (it
 * still held its loaded level on the other clients), and Room::vfunc701
 * 0x76e6a0 re-evaluated its children through 0x3d597a. The player 11e12, its
 * computer 11e13, its camera anchor scene ae7b8 and that scene's ui positions
 * 11e14 followed by propagation: the census differs in exactly these five
 * objects (attention only) at 3600 on client 4 and from 9600 on client 1. The
 * frame thread was in no scope above (no flag; no UI::CUIController::Move or
 * GameRender::Move frame on the captured stack), so view_ui let them through.
 * 0x97dff0 is the only function that builds CameraLeftEvent/CameraEnteredEvent
 * (all ten references to their vtables are in its body); it runs when a camera
 * is anchored, re-anchored, re-parented with its anchor or destroyed, so on the
 * clients whose camera did that. So the sixth scope:
 *   camera   a return address in 0x97dff0's body (0x97dff0..0x97ee40) on the
 *            stack: any evaluation a camera event's handler asks for, whatever
 *            the handler and however it reaches SetAttention, and whatever
 *            called the camera (UI, render, the probe's frame, the simulation;
 *            region_camera's context stub, which posts the same events on every
 *            client, then keeps them out on every client alike).
 * It is tested before the probe's-frame exemption and the slot-6/slot-10 stack
 * search. Arming checks 0x97dff0's entry and the destructor's call into it.
 * Status: ui=mode:present/view/dispatch/render/ui/camera ui_blocked= ui_local=. */
enum {VIEW_UI_OFF,VIEW_UI_BLOCK,VIEW_UI_OBSERVE};
enum {VIEW_UI_NONE,VIEW_UI_PRESENT,VIEW_UI_VIEW,VIEW_UI_DISPATCH,VIEW_UI_RENDER,VIEW_UI_SLOT6,VIEW_UI_CAMERA,VIEW_UI_SCOPES};
#define VIEW_UI_MOVE_LO 0xb3bad0u   /* UI::CUIController::Move */
#define VIEW_UI_MOVE_HI 0xb3bb9eu
#define VIEW_RENDER_LO 0x121c1f0u   /* GameRender::Move */
#define VIEW_RENDER_HI 0x121c25au
#define VIEW_CAMERA_LO 0x97dff0u    /* Camera 0x97dff0: posts CameraLeftEvent / CameraEnteredEvent (.pdata 0x97dff0..0x97ee40) */
#define VIEW_CAMERA_HI 0x97ee40u
#define VIEW_CAMERA_DTOR_CALL 0x9794d2u /* ~Camera 0x9794a0: call 0x97dff0 (camera, anchor +0x770, NULL) */
#define VIEW_UI_STACK 62u
static int view_ui_mode;
static unsigned view_refreshing; /* the gate's own SetAttention calls (view_refresh_chain) */
static uint64_t view_ui_counts[VIEW_UI_SCOPES],view_ui_blocked,view_ui_local;
/* Tests only: the image return addresses of the evaluation's stack, innermost first. */
static unsigned (*view_ui_stack_override)(uint32_t *frames,unsigned capacity);
static unsigned view_ui_rvas(void *const *raw,USHORT got,uint32_t *frames) {
    unsigned n=0;
    for(USHORT i=0;i<got;i++) {
        unsigned char *p=raw[i];if(p<image || p>=X4P(0x6fa9000)) continue;
        frames[n++]=(uint32_t)(X4R(p));
    }
    return n;
}
/* Through the gate's stub pages (lockstep_unwind.h): RtlCaptureStackBackTrace stopped at the first one. */
static unsigned view_ui_stack(uint32_t *frames,unsigned capacity) {
    if(view_ui_stack_override) return view_ui_stack_override(frames,capacity);
    void *raw[VIEW_UI_STACK];
    const USHORT got=unwind_capture(1,capacity<VIEW_UI_STACK?capacity:VIEW_UI_STACK,raw,NULL);
    return view_ui_rvas(raw,got,frames);
}
/* The stack's part of the scope. */
static unsigned view_ui_scope_of(const uint32_t *frames,unsigned n) {
    for(unsigned i=0;i<n;i++) if(frames[i]>=VIEW_CAMERA_LO && frames[i]<VIEW_CAMERA_HI) return VIEW_UI_CAMERA; /* a camera event */
    if(InterlockedCompareExchange(&rid_probe_frame,0,0)) return VIEW_UI_NONE; /* the probe's frame: canonical gate work */
    if(InterlockedCompareExchange(&uirep_ui_depth,0,0)>0) return VIEW_UI_SLOT6;
    for(unsigned i=0;i<n;i++) {
        if(frames[i]>=VIEW_UI_MOVE_LO && frames[i]<VIEW_UI_MOVE_HI) return VIEW_UI_SLOT6;
        if(frames[i]>=VIEW_RENDER_LO && frames[i]<VIEW_RENDER_HI) return VIEW_UI_RENDER;
    }
    return VIEW_UI_NONE;
}
/* lockstep_scope_flags.h: 1 when the frame thread is in no camera event, not in the render's Move and the UI's Move has
 * its count, so the walk below could find none of the three bodies; 2: the same, and this walk is made and compared. */
static unsigned scf_quick(unsigned query);
static void scf_compare(unsigned query,unsigned walk,unsigned flags);
/* Which client-local scope the frame thread is in (VIEW_UI_NONE: the simulation's own). */
static unsigned view_ui_scope(void) {
    if(GetCurrentThreadId()!=ui_thread || view_refreshing) return VIEW_UI_NONE;
    if(InterlockedCompareExchange(&pres_open,0,0)) return VIEW_UI_PRESENT;
    if(rid_scope_thread && rid_scope_thread==GetCurrentThreadId()) return VIEW_UI_VIEW;
    if(InterlockedCompareExchange(&uirep_dispatch_depth,0,0)>0) return VIEW_UI_DISPATCH;
    if(InterlockedCompareExchange(&render_rng_in_slot,0,0)) return VIEW_UI_RENDER;
    const unsigned quick=view_ui_stack_override?0u:scf_quick(0u);   /* SCF_Q_VIEW */
    if(quick==1u) return view_ui_scope_of(NULL,0);                  /* a stack with none of the bodies: the flags' part alone */
    uint32_t frames[VIEW_UI_STACK];const unsigned n=view_ui_stack(frames,VIEW_UI_STACK);
    const unsigned scope=view_ui_scope_of(frames,n);
    if(quick==2u) scf_compare(0u,scope,view_ui_scope_of(NULL,0));
    if(InterlockedCompareExchange(&unwind_compare_on,0,0) && !view_ui_stack_override) {   /* native_gate_unwind_compare */
        void *raw[VIEW_UI_STACK];uint32_t old[VIEW_UI_STACK];
        const unsigned m=view_ui_rvas(raw,RtlCaptureStackBackTrace(0,VIEW_UI_STACK,raw,NULL),old);
        unwind_compare_note(UNWIND_TEST_VIEW_UI,n>m,view_ui_scope_of(old,m),scope,stats.issued);
    }
    return scope;
}
/* 1 when the evaluation is replaced by the object's current level (*result). */
static int view_ui_apply(void *object,int *result) {
    const unsigned scope=view_ui_scope();
    if(scope==VIEW_UI_NONE) return 0;
    ++view_ui_counts[scope];
    uint64_t runtime=0;
    if(read_local((unsigned char*)object+8,&runtime,8) && rid_local_of((uint32_t)runtime&0x1ffffffu)) {++view_ui_local;return 0;}
    if(view_ui_mode!=VIEW_UI_BLOCK) return 0;
    int current=0;if(!read_local((unsigned char*)object+0x1ec,&current,4)) {++view_unreadable;return 0;}
    ++view_ui_blocked;*result=current;return 1;
}
/* The camera scope's range: 0x97dff0's entry (it spills rdx and rcx), the ret that ends its body at
 * 0x97ee3f, and ~Camera's call into it. */
static int view_ui_camera_ok(void) {
    static const unsigned char entry[10]={0x48,0x89,0x54,0x24,0x10,0x48,0x89,0x4c,0x24,0x08};
    unsigned char head[10],last=0,call[5];int32_t rel;
    if(!read_local(X4P(VIEW_CAMERA_LO),head,10) || memcmp(head,entry,10) || !read_local(X4P(VIEW_CAMERA_HI)-1,&last,1) || last!=0xc3) return 0;
    if(!read_local(X4P(VIEW_CAMERA_DTOR_CALL),call,5) || call[0]!=0xe8) return 0;
    memcpy(&rel,call+1,4);return X4REL(VIEW_CAMERA_DTOR_CALL+5u,rel)==VIEW_CAMERA_LO;
}
/* Before the first admitted frame, on the frame thread, with view points installed. */
static int view_ui_arm(int mode) {
    if(view_ui_mode) return view_ui_mode==mode; /* identical re-arm after a UI reload */
    if((mode!=VIEW_UI_BLOCK && mode!=VIEW_UI_OBSERVE) || !view_installed || stats.issued || GetCurrentThreadId()!=ui_thread) return 0;
    if(!view_ui_camera_ok()) {view_stage="ui_camera";return 0;}
    memset(view_ui_counts,0,sizeof(view_ui_counts));view_ui_blocked=view_ui_local=0;view_ui_mode=mode;return 1;
}
static void view_row_note(void *object,int level,int camera) {
    if(boot_mode && boot_phase!=3) return; /* loading evaluations are not compared */
    if(!view_rows_started) {memset(view_row_seen,0,sizeof(view_row_seen));view_rows_started=1;}
    unsigned h=(unsigned)(((uintptr_t)object*0x9e3779b97f4a7c15ULL)>>46)&(VIEW_ROW_SEEN-1),n=0;
    for(;n<VIEW_ROW_PROBES;n++,h=(h+1)&(VIEW_ROW_SEEN-1)) if(!view_row_seen[h].object || view_row_seen[h].object==object) break;
    if(n==VIEW_ROW_PROBES) {++view_row_full;return;}
    if(view_row_seen[h].object==object && view_row_seen[h].level==level && view_row_seen[h].camera==camera) return;
    view_row_seen[h].object=object;view_row_seen[h].level=level;view_row_seen[h].camera=camera;
    view_row_t r;memset(&r,0,sizeof(r));r.tick=stats.issued;r.level=level;r.camera=camera;r.vtable=0xffffffffu;r.trigger=view_row_trigger_depth(r.chain,VIEW_ROW_CHAIN);
    void *vt=NULL;uint64_t runtime=0;unsigned klass=WORLD_KEY_NONE;
    if(read_local(object,&vt,8) && (unsigned char*)vt>=image && (unsigned char*)vt<X4P(0x6fa9000)) r.vtable=(uint32_t)(X4R((unsigned char*)vt));
    if(read_local((unsigned char*)object+8,&runtime,8) && runtime) r.key=world_identity_key(runtime,&klass);
    r.klass=(unsigned char)klass;
    LONG64 index=InterlockedIncrement64(&view_rows)-1;view_row_ring[(uint64_t)index%VIEW_ROW_RING]=r;
}
static int view_row(uint64_t index,char *out,size_t cap) {
    LONG64 count=InterlockedCompareExchange64(&view_rows,0,0);int n;
    if((LONG64)index>=count) return 0;
    if(count>(LONG64)VIEW_ROW_RING && index<(uint64_t)(count-(LONG64)VIEW_ROW_RING))
        return (n=snprintf(out,cap,"index=%llu evicted=1",(unsigned long long)index))>0 && (size_t)n<cap?n:0;
    const view_row_t *r=&view_row_ring[index%VIEW_ROW_RING];
    n=snprintf(out,cap,"index=%llu tick=%llu key=%016llx klass=%u vtable=%08x level=%d camera=%d trigger=%08x chain=%08x,%08x,%08x,%08x",
        (unsigned long long)index,(unsigned long long)r->tick,(unsigned long long)r->key,(unsigned)r->klass,r->vtable,r->level,r->camera,r->trigger,
        r->chain[0],r->chain[1],r->chain[2],r->chain[3]);
    for(unsigned i=4;i<VIEW_ROW_CHAIN && n>0 && (size_t)n<cap;i++) n+=snprintf(out+n,cap-(size_t)n,",%08x",r->chain[i]);
    return n>0 && (size_t)n<cap?n:0;
}
/* Evaluation callers (diagnostic, with native_gate_view_rows): every admitted
 * evaluation counted by its trigger (the first image return address above
 * SetAttention) and the trigger's own caller (chain[0]), so two clients' tables
 * name the source of an evaluation one of them ran alone even when it changed
 * no level (st3-P15L: total_calls parted by one on client 1 at irregular ticks
 * while the levels stayed equal). Status: callers= sorted trigger/caller:count,
 * at most VIEW_CALLERS pairs; later new pairs are counted as callers_other=. */
#define VIEW_CALLERS 24u
static struct {uint32_t trigger,caller;uint64_t count;} view_callers[VIEW_CALLERS];
static unsigned view_caller_count;
static uint64_t view_caller_other;
static void view_caller_add(uint32_t trigger,uint32_t caller) {
    unsigned i=0;
    while(i<view_caller_count && (view_callers[i].trigger<trigger || (view_callers[i].trigger==trigger && view_callers[i].caller<caller))) ++i;
    if(i<view_caller_count && view_callers[i].trigger==trigger && view_callers[i].caller==caller) {++view_callers[i].count;return;}
    if(view_caller_count==VIEW_CALLERS) {++view_caller_other;return;}
    memmove(view_callers+i+1,view_callers+i,(view_caller_count-i)*sizeof(*view_callers));
    view_callers[i].trigger=trigger;view_callers[i].caller=caller;view_callers[i].count=1;++view_caller_count;
}
static void view_caller_note(void) {
    if(boot_mode && boot_phase!=3) return; /* loading evaluations are not compared */
    uint32_t chain[4];const uint32_t trigger=view_row_trigger_chain(chain);view_caller_add(trigger,chain[0]);
}
/* The callers table as text (at least "-"); stops before a pair that would not fit. */
static void view_callers_text(char *out,size_t cap) {
    size_t k=0;out[0]='-';out[1]=0;
    for(unsigned i=0;i<view_caller_count;i++) {
        char item[48];int n=snprintf(item,sizeof(item),"%s%x/%x:%llu",k?",":"",view_callers[i].trigger,view_callers[i].caller,
                                     (unsigned long long)view_callers[i].count);
        if(n<=0 || k+(size_t)n+1>cap) break;
        memcpy(out+k,item,(size_t)n+1);k+=(size_t)n;
    }
}
static int view_rows_arm(void) {
    if(!view_installed || GetCurrentThreadId()!=ui_thread) return 0;
    if(!view_rows_armed) {
        memset(view_row_seen,0,sizeof(view_row_seen));view_rows=0;view_row_full=0;view_rows_started=0;
        view_caller_count=0;view_caller_other=0;view_rows_armed=1;
    }
    return 1;
}
static int view_attention_locked(view_attention_fn native,void *object) {
    unsigned char *universe=*(unsigned char*volatile*)(X4P(VIEW_UNIVERSE));
    volatile uint64_t *slot=(volatile uint64_t *)(view_page+VIEW_PAGE_UNIVERSE);
    if(!view_depth) *slot=(uint64_t)(uintptr_t)universe; /* the live universe between evaluations */
    if(!InterlockedCompareExchange(&view_active,0,0)) return native(object);
    view_roll();++view_calls;++view_frame_calls;
    if(view_rows_armed) view_caller_note();
    if(view_trigger_mode && (!boot_mode || boot_phase==3)) {
        int kept;if(view_trigger_apply(object,view_trigger_match(view_row_trigger()),&kept)) return kept;
    }
    if(view_ui_mode && (!boot_mode || boot_phase==3)) {
        int kept;if(view_ui_apply(object,&kept)) return kept;
    }
    int result=view_evaluate(native,object),camera=-1,evaluated=result;
    if(view_mode==VIEW_OBSERVE) {
        uint64_t saved=*slot;*slot=(uint64_t)(uintptr_t)universe;
        camera=native(object);*slot=saved;
        if(camera!=result) {++view_differ;++view_frame_differ;if(!view_first_differ) view_first_differ=stats.issued;}
        result=camera;
    }
    if(view_rows_armed) view_row_note(object,evaluated,camera);
    ++view_frame_levels[result>=0 && result<(int)VIEW_LEVELS?result:0];
    return result;
}
/* The rewritten slot-703 call. One recursive lock serializes every evaluation
 * (the page slot and the shadow player are shared); calls off the MoveWorker
 * are counted (loading may compute attention elsewhere) but evaluated alike. */
static int view_attention(void *object) {
    view_attention_fn native=(view_attention_fn)(*(void***)object)[703];
    int result=0;
    EnterCriticalSection(&view_lock);
    __try {
        if(GetCurrentThreadId()!=ui_thread) InterlockedIncrement64(&view_foreign);
        result=view_attention_locked(native,object);
    } __finally {
        LeaveCriticalSection(&view_lock);
    }
    return result;
}
static int view_install_patches(void) {
    unsigned char orig[6],mine[6];
    for(unsigned i=0;i<VIEW_SITES;i++) {
        view_site_bytes(i,0,orig);view_site_bytes(i,1,mine);
        if(!view_cas_bytes(view_sites[i].rva+3,orig,mine,4)) return 0;
        view_sites_done[i]=1;
    }
    view_call_bytes(0,orig);view_call_bytes(1,mine);
    if(!view_cas_bytes(VIEW_CALL,orig,mine,6)) return 0;
    view_call_done=1;
    if(view_mode==VIEW_PLAYERS && view_connect_on) {   /* ConnectTo's SetAttention of the object (players only) */
        if(!view_stub_page) view_stub_page=view_stub_near();
        if(!view_stub_page) return 0;
        view_connect_bytes(0,orig);view_connect_bytes(1,mine);
        if(!view_cas_bytes(VIEW_CONNECT_CALL,orig,mine,5)) return 0;
        view_connect_done=1;
    }
    return 1;
}
/* Restore every site still holding our bytes; returns 1 when none is left patched. */
static int view_remove_patches(void) {
    unsigned char orig[6],mine[6];int all=1;
    if(view_connect_done) {
        view_connect_bytes(0,orig);view_connect_bytes(1,mine);
        if(view_connect_state()==1 && view_cas_bytes(VIEW_CONNECT_CALL,mine,orig,5)) view_connect_done=0;
        else if(view_connect_state()==0) view_connect_done=0;
        else all=0;
    }
    if(view_call_done) {
        view_call_bytes(0,orig);view_call_bytes(1,mine);
        if(view_call_state()==1 && view_cas_bytes(VIEW_CALL,mine,orig,6)) view_call_done=0;
        else if(view_call_state()==0) view_call_done=0;
        else all=0;
    }
    for(unsigned i=0;i<VIEW_SITES;i++) if(view_sites_done[i]) {
        view_site_bytes(i,0,orig);view_site_bytes(i,1,mine);
        if(view_site_state(i)==1 && view_cas_bytes(view_sites[i].rva+3,mine,orig,4)) view_sites_done[i]=0;
        else if(view_site_state(i)==0) view_sites_done[i]=0;
        else all=0;
    }
    return all;
}
static int view_arm(int mode) {
    if(view_installed) return stats.active && mode==view_mode; /* Identical rerun after a loading-UI reload. */
    if((mode!=VIEW_PLAYERS && mode!=VIEW_OBSERVE) || !stats.active || !boot_mode || boot_phase || stats.issued ||
       GetCurrentThreadId()!=ui_thread) return 0;
    if(GetModuleHandleW(L"x4lan_fixedtick_64.dll")) {view_stage="foreign_module";return 0;}
    if(!view_pins()) {view_stage="pins";return 0;}
    if(view_call_state()!=0) {view_stage="site";return 0;}
    if(mode==VIEW_PLAYERS && view_connect_on && view_connect_state()!=0) {view_stage="site";return 0;}
    for(unsigned i=0;i<VIEW_SITES;i++) if(view_site_state(i)!=0) {view_stage="site";return 0;}
    if(!view_lock_ready) {InitializeCriticalSection(&view_lock);view_lock_ready=1;}
    if(!view_page) view_page=view_page_near();
    if(!view_page) {view_stage="page";return 0;}
    memset(view_page,0,VIEW_PAGE_SHADOW+VIEW_SHADOW_SIZE);
    void *entry=(void*)view_attention;memcpy(view_page+VIEW_PAGE_CALL,&entry,8);
    unsigned char *universe=*(unsigned char*volatile*)(X4P(VIEW_UNIVERSE));
    *(volatile uint64_t *)(view_page+VIEW_PAGE_UNIVERSE)=(uint64_t)(uintptr_t)universe;
    view_tick=UINT64_MAX;view_calls=view_evaluations=view_differ=view_first_differ=view_refreshes=view_latches=view_unreadable=0;
    view_latched=view_count=view_previous_count=view_source=0;view_suits=0;view_restored=0;view_foreign=0;view_depth=0;
    memset(view_points,0,sizeof(view_points));memset(view_previous,0,sizeof(view_previous));memset(view_previous_zone,0,sizeof(view_previous_zone));
    memset(view_previous_zone_id,0,sizeof(view_previous_zone_id));view_sector_moves=0;view_point_floors=0;
    view_connect_calls=view_connect_raises=0;view_refresh_owed=0;view_refresh_holds=0;
    view_mode=mode;InterlockedExchange(&view_active,1);
    if(!view_install_patches()) {InterlockedExchange(&view_active,0);view_remove_patches();view_stage="cas";return 0;}
    view_patched=1;view_installed=1;view_stage="armed";return 1;
}
static int view_owned(void) {
    if(!view_patched) return 1;
    if(view_call_state()!=1) return 0;
    if(view_connect_done && view_connect_state()!=1) return 0;
    for(unsigned i=0;i<VIEW_SITES;i++) if(view_site_state(i)!=1) return 0;
    void *entry=NULL;memcpy(&entry,view_page+VIEW_PAGE_CALL,8);return entry==(void*)view_attention;
}
/* Main-thread tick check; any failure stops the gate with reason 97. */
static int view_check(void) {
    if(InterlockedCompareExchange64(&view_failures,0,0)) return 0;
    const char *why=GetModuleHandleW(L"x4lan_fixedtick_64.dll")?"foreign_module":!view_owned()?"site_changed":
        !view_pins()?"block_changed":NULL;
    if(why) {view_stage=why;InterlockedIncrement64(&view_failures);return 0;}
    return 1;
}
static void view_restore(void) {
    InterlockedExchange(&view_active,0);
    vcam_stop();
    if(!view_installed) return;
    if(view_patched) {
        if(!view_remove_patches()) return;
        view_patched=0;
    }
    view_restored=1;view_installed=0;
}
/* The component itself or its first ancestor of a class (0x6d zone, 0x58 sector); NULL when none. */
static void *view_class_of(void *object,int klass) {
    unsigned char *p=object;
    for(unsigned depth=0;p && depth<16;depth++) {
        void **vtable=NULL;if(!read_local(p,&vtable,8) || !vtable) return NULL;
        int (*is_a)(void *,int)=NULL;if(!read_local((unsigned char*)vtable+0x11e8,&is_a,8) || !is_a) return NULL;
        if(is_a(p,klass)) return p;
        if(!read_local(p+0x70,&p,8)) return NULL;
    }
    return NULL;
}
/* Zone (class 0x6d) of a component, for the latch's change test; NULL when none. */
static void *view_zone_of(void *object) {return view_class_of(object,0x6d);}
/* Recompute the attention of the viewpoint and every ancestor that keeps its
 * own attention (+0xd1; SetAttention(x,1) would otherwise set level 1). */
static void view_refresh_chain(void *object) {
    unsigned char *p=object;
    for(unsigned depth=0;p && depth<17;depth++) {
        unsigned char own=0;if(!read_local(p+0xd1,&own,1)) return;
        if(own) {
            ++view_refreshing; /* the gate's own refresh: never a client-local scope (native_gate_view_ui) */
            (view_set_attention_override?view_set_attention_override:(view_set_attention_fn)(X4P(VIEW_SET_ATTENTION)))(p,1);
            --view_refreshing;++view_refreshes;
        }
        if(!read_local(p+0x70,&p,8)) return;
    }
}
/* 1 when object is a latched view point or one of its ancestors (its +0x70 chain), as X4 asks of its player. */
static int view_point_chain_has(const void *object) {
    void *points[VIEW_MAX+VIEW_EXTRA_MAX];unsigned n=0;
    EnterCriticalSection(&view_lock);
    if(view_latched) {
        for(unsigned i=0;i<view_count && i<VIEW_MAX;i++) points[n++]=view_points[i];
        for(unsigned i=0;i<view_extra_count && i<VIEW_EXTRA_MAX;i++) {
            uint64_t id=0;if(read_local((unsigned char*)view_extra_points[i]+8,&id,8) && id==view_extra_ids[i]) points[n++]=view_extra_points[i];
        }
    }
    LeaveCriticalSection(&view_lock);
    for(unsigned i=0;i<n;i++) {
        unsigned char *p=points[i];
        for(unsigned depth=0;p && depth<17;depth++) {
            if(p==object) return 1;
            if(!read_local(p+0x70,&p,8)) break;
        }
    }
    return 0;
}
/* The new parent's chain, top-down: each ancestor with its own attention recomputed before the ones below it. */
static void view_raise_chain(unsigned char *parent) {
    unsigned char *chain[17];unsigned n=0;
    for(unsigned char *p=parent;p && n<17;) {chain[n++]=p;if(!read_local(p+0x70,&p,8)) break;}
    view_set_attention_fn set=view_set_attention_override?view_set_attention_override:(view_set_attention_fn)(X4P(VIEW_SET_ATTENTION));
    while(n) {
        unsigned char *p=chain[--n],own=0;
        if(!read_local(p+0xd1,&own,1) || !own) continue;
        ++view_refreshing;set(p,1);--view_refreshing;
    }
}
/* The rewritten call at 0x3d6fbd: SetAttention(object, level) inside ConnectTo, after the re-parent. */
/* After X4's recompute of a view point's ship at its re-parent (lockstep_faction_present.h sets it in a factions
 * session: what X4 makes known to the player faction when a ship of its enters a zone, made known to the ship's own
 * player faction). NULL: nothing. */
static void (*view_after_connect)(void *object);
static void view_connect_attention(void *object,int level) {
    InterlockedIncrement64(&view_connect_calls);
    if(level==1 && view_connect_on && view_mode==VIEW_PLAYERS && InterlockedCompareExchange(&view_active,0,0) && object &&
       view_point_chain_has(object)) {
        unsigned char *parent=NULL;
        if(read_local((unsigned char*)object+0x70,&parent,8) && parent) {view_raise_chain(parent);InterlockedIncrement64(&view_connect_raises);}
    }
    (view_set_attention_override?view_set_attention_override:(view_set_attention_fn)(X4P(VIEW_SET_ATTENTION)))(object,level);
    if(level==1 && view_after_connect && view_connect_on && view_mode==VIEW_PLAYERS && InterlockedCompareExchange(&view_active,0,0) && object &&
       view_point_chain_has(object)) view_after_connect(object);
}
/* The site's bytes: call SetAttention (0) or call the stub (1); its state 0 original, 1 ours, -1 other. */
static void view_connect_bytes(int patched,unsigned char out[5]) {
    const unsigned char *target=patched?view_stub_page:X4P(VIEW_SET_ATTENTION);
    int32_t d=view_disp_to(VIEW_CONNECT_CALL,5,target);out[0]=0xe8;memcpy(out+1,&d,4);
}
static int view_connect_state(void) {
    unsigned char now[5],mine[5];if(!read_local(X4P(VIEW_CONNECT_CALL),now,5)) return -1;
    view_connect_bytes(0,mine);if(!memcmp(now,mine,5)) return 0;
    if(view_stub_page) {view_connect_bytes(1,mine);if(!memcmp(now,mine,5)) return 1;}
    return -1;
}
/* ConnectTo as X4 shipped it, the site read as the original. */
static int view_connect_pinned(void) {
    static const unsigned char before[8]={0xba,1,0,0,0,0x48,0x8b,0xcf};   /* mov edx,1; mov rcx,rdi */
    static unsigned char copy[VIEW_CONNECT_SIZE];
    if(view_connect_state()<0 || !read_local(X4P(VIEW_CONNECT),copy,VIEW_CONNECT_SIZE)) return 0;
    view_connect_bytes(0,copy+(VIEW_CONNECT_CALL-VIEW_CONNECT));
    return !memcmp(copy+(VIEW_CONNECT_CALL-VIEW_CONNECT)-8,before,8) && hash_ok(copy,VIEW_CONNECT_SIZE,VIEW_CONNECT_SHA);
}
/* The stub page: within reach of the site, executable, holding jmp [rip+0] and the hook's address. */
static unsigned char *view_stub_near(void) {
    uintptr_t at=(uintptr_t)(X4P(VIEW_CONNECT_CALL))&~(uintptr_t)65535;
    for(uintptr_t distance=65536;distance<0x70000000;distance+=65536)
        for(int sign=-1;sign<=1;sign+=2) {
            uintptr_t candidate=sign<0?at-distance:at+distance;
            unsigned char *p=VirtualAlloc((void*)candidate,VIEW_STUB_SIZE,MEM_RESERVE|MEM_COMMIT,PAGE_READWRITE);
            if(!p) continue;
            if(view_disp_fits(VIEW_CONNECT_CALL,5,p)) {
                const unsigned char jump[6]={0xff,0x25,0,0,0,0};void *target=(void*)view_connect_attention;DWORD old;
                memcpy(p,jump,6);memcpy(p+6,&target,8);
                if(VirtualProtect(p,VIEW_STUB_SIZE,PAGE_EXECUTE_READ,&old)) {FlushInstructionCache(GetCurrentProcess(),p,VIEW_STUB_SIZE);return p;}
            }
            VirtualFree(p,0,MEM_RELEASE);
        }
    return NULL;
}
/* Viewpoint source without pilot slots, DEFAULT 'player'
 * (native_gate_view_points_source): 'ship' latches the container the local
 * player occupies instead of the player object g_Universe+0x230. The player
 * object is not simulation-only: with client 2's camera held 70 km off its
 * anchor (cam-B5, cam-B6) the Zone implementation 0x843b20 already evaluated
 * zones 13e764/157b4d/157b53/157b59 to 6 instead of 7 at tick 2 and
 * 13e758/13e75e at tick 3 on that client alone (Zone::Move trigger 0x83497c),
 * although under view points its only per-client input is the player object's
 * position relative to the zone (0x3db8a0 through the object's +0x200 movement
 * controller), so that position follows the camera. The occupied container is
 * resolved as U::GetPlayerOccupiedShip 0x9f7a40 / Entity 0x55b150 do, read-only:
 * the first non-null entry of player+0x308..+0x310 that is also an ancestor
 * (+0x70 chain) of the player. Its position is simulation state. Trade-off,
 * identical on every client: the player's own interior (Positional 0x753350,
 * level 10) and the "ship carrying the player" rule (Ship 0x7d5110) no longer
 * see the player inside, so that ship evaluates by distance (level 9 at
 * distance 0) and its rooms follow it. No container (player outside a ship or
 * station): the player object is used and counted (ship_misses=). */
enum {VIEW_SOURCE_PLAYER,VIEW_SOURCE_SHIP};
static int view_source_mode,view_source_armed;
static uint64_t view_ship_misses;
#define VIEW_OCCUPIED_SCAN 64u
static unsigned char *view_occupied(unsigned char *player) {
    unsigned char *begin=NULL,*end=NULL,*entry=NULL,*a=NULL;
    if(!player || !read_local(player+0x308,&begin,8) || !read_local(player+0x310,&end,8) || !begin || end<begin) return NULL;
    for(unsigned i=0;!entry && i<VIEW_OCCUPIED_SCAN && begin+i*8<end;i++) if(!read_local(begin+i*8,&entry,8)) return NULL;
    if(!entry || !read_local(player+0x70,&a,8)) return NULL;
    for(unsigned depth=0;a && depth<17;depth++) {
        if(a==entry) return entry;
        if(!read_local(a+0x70,&a,8)) return NULL;
    }
    return NULL;
}
/* Before the first admitted frame, on the MoveWorker. */
static int view_source_arm(const char *name) {
    int mode=!name?-1:!strcmp(name,"player")?VIEW_SOURCE_PLAYER:!strcmp(name,"ship")?VIEW_SOURCE_SHIP:-1;
    if(mode<0) return 0;
    /* After the first tick or from the reloaded UI, only an identical re-arm is accepted. */
    if(stats.issued || GetCurrentThreadId()!=ui_thread) return view_source_armed && view_source_mode==mode;
    view_source_mode=mode;view_source_armed=1;
    view_ship_misses=0;return 1;
}
/* Measurement knob, DEFAULT OFF (native_gate_view_points_mask = 0..255, attention
 * study C9, reports/LOCKSTEP-ATTENTION-STUDY-20261101.txt): which pilot slots count
 * as view points, bit k-1 = slot k (without pilot slots bit 0 = the player object
 * or its ship). A masked slot is left out of the latched list on every client
 * alike, so its surroundings take the attention they would have without that
 * player (low attention away from the other view points: no physics scene, the
 * linear flight model, scripted combat), and every module that follows the latched
 * list (scenes, stand-in cameras, policy) follows the reduced list. The universe
 * stays identical between clients; it is a different universe than the unmasked
 * run, which is the point: the A/B difference in frame time is the price of that
 * slot's high-attention bubble. Mask 0: no view point, every evaluation runs
 * without a viewer. At the first latch the live player object, which answered
 * the evaluations before it, has its chain recomputed (as a former view point
 * would). Not a play mode: a masked player's ship flies the low-attention model
 * and cannot fire (shoot_at needs 'visible'). players mode only; before the first
 * admitted frame, on the MoveWorker. Status: mask= masked= (slots left out, summed
 * over latches). */
/* Every pilot slot (29 Nov: 0xf until then, from when there were four slots; since 953b1303 'Up to 8 players' slots 5..8
 * were masked by default: no view point, their surroundings at low attention). */
#define VIEW_MASK_ALL ((1u<<PILOT_SLOTS)-1u)
static unsigned view_slot_mask=VIEW_MASK_ALL;
static uint64_t view_masked;
/* A slot nobody is at is no view point (native_gate_view_present, a session default; the rule and its reasons:
 * lockstep_pilot_inputs.h pilot_slot_someone). The latch leaves such a slot out as it leaves a masked or a dead one out,
 * so everything that follows the list (the attention, the scenes, the field stores, the bodies, the stand-in cameras)
 * follows it; the latch that first leaves it out recomputes its ship's chain as a former view point's (the sector it was
 * alone in falls to the low universe), and the latch that takes it in again (a handover) raises it as a new one's.
 * players mode only; before the first admitted frame, on the MoveWorker; 1 'left' (the dropped slots only) or 2 'all'
 * (the open slots too). Status: present= (the option's mode) nobody=<mask of the slots left out at the last
 * latch>/<slots left out, summed over latches>. */
static uint64_t view_nobody;
static unsigned view_nobody_mask;
static unsigned char view_slots[VIEW_MAX];   /* the pilot slot of each latched view point (1: also X4's player object without slots) */
static int view_present_arm(double mode) {
    if(!view_installed || view_mode!=VIEW_PLAYERS || stats.issued || GetCurrentThreadId()!=ui_thread || (mode!=0 && mode!=1 && mode!=2)) return 0;
    pilot_view_present=(int)mode;view_nobody=0;view_nobody_mask=0;return 1;
}
/* The latched view point of pilot slot `slot` as an index of the list, -1 none: a slot left out (dead, masked, nobody
 * at it) moves the later ones up, so an index is not a slot. */
static int view_index_of_slot(unsigned slot) {
    for(unsigned i=0;view_latched && i<view_count && i<VIEW_MAX;i++) if(view_slots[i]==slot) return (int)i;
    return -1;
}
static int view_mask_arm(double mask) {
    if(!view_installed || view_mode!=VIEW_PLAYERS || stats.issued || GetCurrentThreadId()!=ui_thread ||
       !isfinite(mask) || mask<0 || mask>VIEW_MASK_ALL || floor(mask)!=mask) return 0;
    view_slot_mask=(unsigned)mask;view_masked=0;return 1;
}
/* Phantom players, a measurement switch, DEFAULT OFF (native_gate_phantom_players = {hop=, stagger=, routes={{ids},..}};
 * 17 Nov, the user: "simulate say 12 players moving in and out of sectors with varying level of attention"). A session
 * of N connected clients gets up to 16 more view points: each phantom player rides one object of its route (saved IDs:
 * ships that fly, or stations) and moves to the route's next stop every `hop` ticks, phantom player k `k * stagger`
 * ticks ahead of the first, as a player who teleports would. A view point is all a phantom player is: around its ship
 * the universe takes the attention a player's presence gives (the ship 9, its zone 8, the zones within reach 7, its
 * sector and cluster), follows the ship as it flies and drops behind it when it hops away; no input, no camera, no
 * physics scene of its own, no HUD. The other modules that follow the latched list (scenes, stand-in cameras, policy)
 * keep the connected players alone. Identical on every client: the routes are saved IDs, the stop is a function of the
 * tick, and whether a ship still exists is simulation state. A stop whose object is gone falls to the route's next one
 * (counted gone= when none is left). The latch recomputes the chains of the ships left and reached, as it does for a
 * player's ship. players mode only; armed before the first admitted frame, on the MoveWorker.
 * Status phantoms=<latched>/<players> moves= (latches with another set or zone) gone=. */
typedef struct {uint64_t saved[VIEW_EXTRA_STOPS],runtime[VIEW_EXTRA_STOPS];unsigned stops;} view_extra_route_t;
static view_extra_route_t view_extra_routes[VIEW_EXTRA_MAX];
static unsigned view_extra_players,view_extra_hop,view_extra_stagger;
static void *view_extra_zone[VIEW_EXTRA_MAX];
static uint64_t view_extra_moves,view_extra_gone;
typedef void *(*view_extra_lookup_fn)(uint64_t saved,uint64_t *runtime);
/* The live object of a saved ID through the component registry (as pilot_resolve asks), its runtime ID checked. */
static void *view_extra_engine_lookup(uint64_t saved,uint64_t *runtime) {
    void *map=NULL;uint64_t id=0;
    if(!*runtime) *runtime=pilot_reverse(saved);
    if(!*runtime || !read_local(X4P(0x6cf1500),&map,8) || !map) return NULL;
    unsigned char *object=((pilot_find_fn)(void*)(X4P(0xced70)))(map,*runtime,4);
    return object && read_local(object+8,&id,8) && id==*runtime?object:NULL;
}
static view_extra_lookup_fn view_extra_lookup=view_extra_engine_lookup;
/* gate.view_phantoms(hop, stagger), then gate.view_phantom_route("id,id,..") once per phantom player. */
static int view_extra_arm(double hop,double stagger) {
    if(!view_installed || view_mode!=VIEW_PLAYERS || stats.issued || GetCurrentThreadId()!=ui_thread ||
       !isfinite(hop) || hop<1 || hop>1000000 || floor(hop)!=hop || !isfinite(stagger) || stagger<0 || stagger>1000000 || floor(stagger)!=stagger) return 0;
    memset(view_extra_routes,0,sizeof(view_extra_routes));memset(view_extra_points,0,sizeof(view_extra_points));
    view_extra_players=view_extra_count=0;view_extra_moves=view_extra_gone=0;
    view_extra_hop=(unsigned)hop;view_extra_stagger=(unsigned)stagger;return 1;
}
static int view_extra_route(const uint64_t *saved,unsigned stops) {
    if(!view_extra_hop || stats.issued || GetCurrentThreadId()!=ui_thread || !stops || stops>VIEW_EXTRA_STOPS || view_extra_players>=VIEW_EXTRA_MAX) return 0;
    for(unsigned i=0;i<stops;i++) if(!saved[i]) return 0;
    view_extra_route_t *r=&view_extra_routes[view_extra_players];
    memset(r,0,sizeof(*r));memcpy(r->saved,saved,stops*sizeof(*saved));r->stops=stops;++view_extra_players;return 1;
}
/* The phantom players' ships of this tick. 1: another set or zone than the last latch; the former set goes to prev. */
static int view_extra_latch(uint64_t tick,void **prev,uint64_t *prev_ids,unsigned *prev_n) {
    void *points[VIEW_EXTRA_MAX],*zones[VIEW_EXTRA_MAX];uint64_t ids[VIEW_EXTRA_MAX];unsigned n=0;
    for(unsigned k=0;k<view_extra_players;k++) {
        view_extra_route_t *r=&view_extra_routes[k];void *object=NULL;uint64_t id=0;
        const unsigned stop=(unsigned)(((tick+(uint64_t)k*view_extra_stagger)/view_extra_hop)%r->stops);
        for(unsigned tries=0;tries<r->stops && !object;tries++) {const unsigned at=(stop+tries)%r->stops;object=view_extra_lookup(r->saved[at],&r->runtime[at]);}
        if(!object || !read_local((unsigned char*)object+8,&id,8)) {++view_extra_gone;continue;}
        points[n]=object;ids[n]=id;zones[n]=view_zone_of(object);++n;
    }
    int changed=n!=view_extra_count;
    for(unsigned i=0;i<n && !changed;i++) changed=points[i]!=view_extra_points[i] || zones[i]!=view_extra_zone[i];
    *prev_n=0;
    if(changed) {
        memcpy(prev,view_extra_points,sizeof(view_extra_points));memcpy(prev_ids,view_extra_ids,sizeof(view_extra_ids));*prev_n=view_extra_count;
        ++view_extra_moves;
    }
    memcpy(view_extra_points,points,n*sizeof(*points));memcpy(view_extra_ids,ids,n*sizeof(*ids));memcpy(view_extra_zone,zones,n*sizeof(*zones));
    view_extra_count=n;return changed;
}
/* Slot 6 of every admitted frame: latch the viewpoints for the next frames. */
static int view_frame_locked(uint64_t tick);
static int view_frame_latch(uint64_t tick,int refresh);
static int view_frame(uint64_t tick) {
    if(!view_installed || !view_lock_ready || !stats.active || GetCurrentThreadId()!=ui_thread || tick!=stats.issued) {view_stage="frame_guard";InterlockedIncrement64(&view_failures);return 0;}
    int ok=0;EnterCriticalSection(&view_lock);
    __try {ok=view_frame_locked(tick);} __finally {LeaveCriticalSection(&view_lock);}
    return ok;
}
/* #111 (29 Nov): a dead slot 2..N seated in its own spacesuit (lockstep_pilot_death.h pdeath_suit_pass) has that suit as
 * its view point, as a living slot has its ship. Until then a dead slot was none (reports/LOCKSTEP-SUIT-VIEW-20261101.txt
 * left a seated suit's view point open), so a suit in a sector without another view point had nothing around it at the
 * attention that brings its zone's objects and scene: the film's tide4, Tobi's window empty and black for the 10 s until
 * his respawn. The death state and the seat change on every client in the same tick, and a hot join refuses a T with a
 * dead slot (pjoin 'death_at_T'), so the set stays the same everywhere. Slot 1's suit is X4's own player's. */
static unsigned char *view_dead_suit(unsigned k,uint64_t *runtime) {
    if(!pdeath_armed || k<2 || k>PILOT_SLOTS) return NULL;
    const pdeath_slot *d=&pdeath_slots[k-1];const pslot_slot *x=&pslots[k];
    if(d->state!=PDEATH_DEAD || !d->in_suit || !x->seated || !x->ship || !x->runtime) return NULL;
    *runtime=x->runtime;return x->ship;
}
/* refresh 0 (lockstep_join_passes.h: a joiner's latch at its admission, the main thread with the MoveWorker parked): the latch
 * without the attention refresh a change brings, which the session made long before; the latch at T+1 then finds the same
 * view points, as the session's does. */
static int view_frame_latch(uint64_t tick,int refresh) {
    void *points[VIEW_MAX];uint64_t ids[VIEW_MAX];unsigned n=0,source=0,suits=0,nobody=0;const int first=!view_latched;
    unsigned char slots[VIEW_MAX];memset(slots,0,sizeof(slots));
    /* Hybrid sectors: the split starts at this latch (every client alike); another client's owned slot is
     * no view point here, this client's own owned slot is, and evaluates only inside its sector. */
    const int hybrid_start=hyb_latch_begin(tick);int own_index=-1;
    if(pilot_slot_count) {
        source=1;
        for(unsigned i=0;i<pilot_slot_count && i<VIEW_MAX;i++) {
            pilot_slot *s=&pilot_slots[i];uint64_t id=0,want=s->runtime;unsigned char *object=s->resolved?s->object:NULL,*suit=NULL;
            if(!pilot_slot_someone(i+1,tick)) {++view_nobody;nobody|=1u<<i;continue;}   /* native_gate_view_present */
            if(!object && !(object=suit=view_dead_suit(i+1,&want))) continue;
            if(!((view_slot_mask>>i)&1u)) {++view_masked;continue;}
            if(hyb_latch_skip(i)) continue;
            if(!read_local(object+8,&id,8) || id!=want) {++view_unreadable;continue;}
            if(hyb_latch_own(i)) own_index=(int)n;
            points[n]=object;ids[n]=id;slots[n]=(unsigned char)(i+1);++n;suits+=suit!=NULL;
        }
    } else {
        unsigned char *universe=*(unsigned char*volatile*)(X4P(VIEW_UNIVERSE));void *p=NULL;uint64_t id=0;
        source=2;
        if(universe && read_local(universe+0x230,&p,8) && p && view_source_mode==VIEW_SOURCE_SHIP) {
            unsigned char *ship=view_occupied(p);
            if(ship) {p=ship;source=3;} else ++view_ship_misses;
        }
        if(p && !(view_slot_mask&1u)) {++view_masked;p=NULL;}
        if(p && read_local((unsigned char*)p+8,&id,8)) {points[0]=p;ids[0]=id;slots[0]=1;n=1;}
    }
    int changed=!view_latched || n!=view_count || hybrid_start;
    void *zones[VIEW_MAX],*left[VIEW_MAX];uint64_t zone_ids[VIEW_MAX];
    memset(zones,0,sizeof(zones));memset(left,0,sizeof(left));memset(zone_ids,0,sizeof(zone_ids));
    for(unsigned i=0;i<n;i++) {
        zones[i]=view_zone_of(points[i]);if(zones[i]) read_local((unsigned char*)zones[i]+8,&zone_ids[i],8);
        /* The same view point in another sector than at the last latch: the zone it left, when that still lives. */
        if(view_latched && i<view_count && points[i]==view_points[i] && ids[i]==view_ids[i] && zones[i] && view_previous_zone[i] &&
           zones[i]!=view_previous_zone[i]) {
            uint64_t was=0;void *const old=view_previous_zone[i];
            if(read_local((unsigned char*)old+8,&was,8) && was && was==view_previous_zone_id[i] && view_class_of(old,0x58)!=view_class_of(zones[i],0x58)) left[i]=old;
        }
        if(!changed && (points[i]!=view_points[i] || zones[i]!=view_previous_zone[i])) changed=1;
    }
    if(changed) {
        for(unsigned i=0;i<view_count;i++) {view_previous[i]=view_points[i];view_previous_ids[i]=view_ids[i];}
        view_previous_count=view_count;
    }
    memcpy(view_points,points,sizeof(points));memcpy(view_ids,ids,sizeof(ids));view_count=n;view_source=source;view_suits=suits;
    memcpy(view_slots,slots,sizeof(slots));view_nobody_mask=nobody;
    memcpy(view_previous_zone,zones,sizeof(zones));memcpy(view_previous_zone_id,zone_ids,sizeof(zone_ids));view_latched=1;++view_latches;
    hyb_view_index_set(own_index); /* before the refreshes: they evaluate with the split */
    const unsigned owed=view_refresh_owed;
    if(refresh && (changed || owed) && view_mode==VIEW_PLAYERS && view_refresh_hold && view_refresh_hold()) {
        view_refresh_owed=1u|(first?2u:owed&2u);++view_refresh_holds;
    } else if(refresh && (changed || owed) && view_mode==VIEW_PLAYERS) {
        view_refresh_owed=0;
        if(view_before_refresh) { /* the scenes' table first, then the sectors the view points left */
            view_before_refresh(tick);
            for(unsigned i=0;i<n;i++) if(left[i]) {++view_sector_moves;view_refresh_chain(left[i]);}
        }
        if((first || (owed&2u)) && view_slot_mask!=VIEW_MASK_ALL) { /* the live player object answered before this latch */
            unsigned char *universe=*(unsigned char*volatile*)(X4P(VIEW_UNIVERSE));void *p=NULL;
            if(universe && read_local(universe+0x230,&p,8) && p) view_refresh_chain(p);
        }
        for(unsigned i=0;i<view_previous_count;i++) { /* only a still-live former viewpoint */
            uint64_t id=0;if(read_local((unsigned char*)view_previous[i]+8,&id,8) && id==view_previous_ids[i]) view_refresh_chain(view_previous[i]);
        }
        for(unsigned i=0;i<n;i++) view_refresh_chain(points[i]);
    }
    if(view_extra_players) { /* the phantom players: the chains of the ships they left and the ships they are on now */
        void *former[VIEW_EXTRA_MAX];uint64_t former_ids[VIEW_EXTRA_MAX];unsigned former_n=0;
        if(view_extra_latch(tick,former,former_ids,&former_n) && refresh && view_mode==VIEW_PLAYERS) {
            for(unsigned i=0;i<former_n;i++) {
                uint64_t id=0;if(read_local((unsigned char*)former[i]+8,&id,8) && id==former_ids[i]) view_refresh_chain(former[i]);
            }
            for(unsigned i=0;i<view_extra_count;i++) view_refresh_chain(view_extra_points[i]);
        }
    }
    vcam_latch(); /* cutscene camera shots noted or ended since the last latch */
    hyb_latch_check(); /* the H1 boundary: owners inside their sectors, nobody else in them */
    return 1;
}
static int view_frame_locked(uint64_t tick) {return view_frame_latch(tick,1);}
static int view_status(char *out,size_t capacity) {
    int fresh=view_tick==stats.issued;char ids[VIEW_MAX*18+2]="-";int k=0;
    char callers[640];view_callers_text(callers,sizeof(callers));
    for(unsigned i=0;i<view_count && i<VIEW_MAX;i++) k+=snprintf(ids+k,sizeof(ids)-(size_t)k,"%s%llx",i?",":"",(unsigned long long)view_ids[i]);
    char levels[VIEW_LEVELS*21+1];int m=0;
    for(unsigned i=1;i<VIEW_LEVELS;i++) m+=snprintf(levels+m,sizeof(levels)-(size_t)m,"%s%llu",i>1?"/":"",(unsigned long long)(fresh?view_frame_levels[i]:0));
    int n=snprintf(out,capacity,"mode=%s armed=%ld installed=%d frame=%llu source=%s viewpoints=%u ids=%s calls=%llu evaluations=%llu "
        "levels=%s differ=%llu total_calls=%llu total_evaluations=%llu total_differ=%llu first_differ=%llu refreshes=%llu latches=%llu "
        "unreadable=%llu foreign=%lld restored=%d stage=%s failures=%lld triggers=%s:%llu/%llu/%llu/%llu/%llu blocked=%llu "
        "source_mode=%s ship_misses=%llu cutscene=%llu/%llu/%llu/%llu callers=%s callers_other=%llu ui=%s:%llu/%llu/%llu/%llu/%llu/%llu ui_blocked=%llu ui_local=%llu mask=%x masked=%llu sector_moves=%llu phantoms=%u/%u moves=%llu gone=%llu point_floor=%llu connect=%d/%lld/%lld suits=%u present=%d nobody=%x/%llu",
        view_mode==VIEW_PLAYERS?"players":view_mode==VIEW_OBSERVE?"observe":"off",view_active,view_installed,
        (unsigned long long)(view_tick==UINT64_MAX?0:view_tick),view_source==1?"slots":view_source==2?"player":view_source==3?"ship":"none",view_count,
        view_count?ids:"-",(unsigned long long)(fresh?view_frame_calls:0),(unsigned long long)(fresh?view_frame_evaluations:0),levels,
        (unsigned long long)(fresh?view_frame_differ:0),(unsigned long long)view_calls,(unsigned long long)view_evaluations,
        (unsigned long long)view_differ,(unsigned long long)view_first_differ,(unsigned long long)view_refreshes,
        (unsigned long long)view_latches,(unsigned long long)view_unreadable,(long long)view_foreign,view_restored,view_stage,(long long)view_failures,
        view_trigger_mode==VIEW_TRIGGER_BLOCK?"block":view_trigger_mode==VIEW_TRIGGER_OBSERVE?"observe":"off",
        (unsigned long long)view_trigger_counts[0],(unsigned long long)view_trigger_counts[1],(unsigned long long)view_trigger_counts[2],
        (unsigned long long)view_trigger_counts[3],(unsigned long long)view_trigger_counts[4],(unsigned long long)view_trigger_blocked,
        view_source_mode==VIEW_SOURCE_SHIP?"ship":"player",(unsigned long long)view_ship_misses,
        (unsigned long long)view_trigger_counts[5],(unsigned long long)view_trigger_counts[6],(unsigned long long)view_trigger_counts[7],
        (unsigned long long)view_trigger_counts[8],view_rows_armed?callers:"-",(unsigned long long)view_caller_other,
        view_ui_mode==VIEW_UI_BLOCK?"block":view_ui_mode==VIEW_UI_OBSERVE?"observe":"off",
        (unsigned long long)view_ui_counts[VIEW_UI_PRESENT],(unsigned long long)view_ui_counts[VIEW_UI_VIEW],(unsigned long long)view_ui_counts[VIEW_UI_DISPATCH],
        (unsigned long long)view_ui_counts[VIEW_UI_RENDER],(unsigned long long)view_ui_counts[VIEW_UI_SLOT6],(unsigned long long)view_ui_counts[VIEW_UI_CAMERA],
        (unsigned long long)view_ui_blocked,(unsigned long long)view_ui_local,view_slot_mask,(unsigned long long)view_masked,(unsigned long long)view_sector_moves,
        view_extra_count,view_extra_players,(unsigned long long)view_extra_moves,(unsigned long long)view_extra_gone,(unsigned long long)view_point_floors,
        view_connect_done,(long long)view_connect_raises,(long long)view_connect_calls,view_suits,
        pilot_view_present,view_nobody_mask,(unsigned long long)view_nobody);
    return n>0 && (size_t)n<capacity?n:0;
}
