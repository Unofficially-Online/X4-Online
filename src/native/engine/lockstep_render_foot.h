/* People on foot drawn moving between the steps, and the per-frame trace of a walk (Windows gate, stop reason 234).
 * Display only.
 *   native_gate_render_foot = true ('move') | 'follow' | 'observe'
 *       move     every other player's stand-in figure (the cue actor of native_gate_foot_avatars) drawn at the world's
 *                display offset (stage 3's rdisp_s_world) along its motion of the last two steps, and this client's own
 *                walking camera moved with the walk in the frames stage 2 draws ahead (lockstep_render_display.h, "the
 *                walking camera"); needs native_gate_render_motion and native_gate_render_camera;
 *       follow   as move, and a figure whose player walks in the figure's room is drawn where the script's walk aims it,
 *                RFOOT_BACK behind its player's own place (that player's FirstPersonController pose, its motion of the
 *                last two steps at the same display offset), at the figure's own height and turn: the NPC walk's
 *                restarts (a new walk every few steps) and its lag behind the player are not drawn, its legs are X4's;
 *                and a jump: while its player is in the air the figure is drawn as high above its floor as that player is
 *                above its own (below, "the jump");
 *       carry    as follow, and the figure drawn at its player's own height: its feet RFOOT_EYE below its player's eye
 *                (where a figure on the same floor has them), whatever floor the figure's own walk is on; so a
 *                player that a ship's lift (a moving platform) carries up or down is seen going up or down with it
 *                (below, "the lift"); its jump is in that height;
 *       observe  nothing drawn differently: the samples, the status and (with the rows) the trace;
 *       cycle    test only: observe, move and follow in turn, RFOOT_CYCLE_TICKS each (by the tick: the same on every client),
 *                so one run compares them under the same load and the same walk (rows m=).
 *   native_gate_render_foot_rows = true: one RENDER_FOOT_ROW per drawn frame (below).
 *
 * Found 26 Nov (user, the showcase's two players walking on one dock: the animations look stuttery). A walking figure is
 * a U::NPC in a room (its view cache's parent: the room, a station's child), not one of the zone's children, so stage 3
 * never moved it: in a render-only frame it stood still and went a whole step at the next step frame; the camera of a
 * walking player likewise (above). Both kept their place in the render-only frames of the dock scene, which had one in 30
 * to 40 % of the gaps on this PC (p2flash run of 24 Nov, 1.3 to 1.7 frames a step while walking: RENDER_DISPLAY there
 * cam_m=0, cam_rad=0 for the whole walk).
 *
 * The figures. The probe names each slot's figure (gate.render_foot_figure(slot, id), from its X4LAN_FootAvatar event);
 * this client's own figure is skipped (it is not drawn here, lockstep_foot_figure.h). At the step frame's slot 10 entry
 * (after rdisp_sample and rshot_sample) each named figure that is live (the registry's reading, rshot_live), a U::NPC
 * (vtable 0x2b38a48) with an aligned pose block is sampled for the bank slot 10 reads: its cached parent, its block and
 * the block's first 64 bytes, matched with the previous step by object, ID and parent: its motion N-1 -> N
 * (rdisp_motion_of), more than RFOOT_SNAP_M or RDISP_SNAP_ANGLE a step drawn as simulated (a placement: X4's
 * add_actor_to_room). In every slot 10 call that draws the world at an offset (rdisp_s_world: extrapolate 0..1, interpolate
 * -1 in a step frame and about -0.5 in a render-only frame), after rshot_enter, each moving figure whose block pointer and
 * pose are still the sampled ones (else stale=) gets a private copy of the engine's 0x70 bytes with the pose advanced by s;
 * the view cache's +0x28 pointer is swapped to it by compare-and-swap and back the same way after the original (also on
 * unwind). A pointer that is not ours when it goes back stops the gate (234 why=block_foreign). X4 draws a body from that
 * block (BodyClass::QueueRenderObjects 0x382a70 through 0x3dde10: the published view caches up its parents) and its skeleton
 * from slot 8, which runs in step frames only: the limbs keep the step's pose while the body moves on.
 *
 * The jump ('follow' and the follow turn of 'cycle'; 27 Nov: a player that jumped on foot jumped in its own view only, its
 * figure stayed on the floor). What X4 does for its own player [F, pinned 9.00]: FP_JUMP (input state 0x24) is a held byte
 * of the walking bank (0x38f4e7b, d7d3b0); the FirstPersonController's update d7f8d0 asks its character controller (+0x270)
 * for a jump while it is held (its +0x15 = 1, 0xd80792; the jump sound first, Entity vfunc 1017/1018 = sound 0x43, when
 * on the ground), the controller's update moves it (libraries/parameters.xml <playerfirstperson>: jump 0.5 m, gravity
 * 9.81: about 0.64 s in the air), the FPC's pose (+0x20) follows its place, and after it the FPC keeps whether it stands:
 * +0x220 = the controller's ground state is not 3 (in the air; 0xd80c54..), with the landing sounds (vfunc 1028/1029, a
 * hard landing 1039/1040 below -7 m/s) when it lands; +0x94 is its vertical speed of that update (0xd811c9). X4 plays no
 * motion on any body for it: no character component (character_components.xml, the player's ones included) has a
 * jump, fall or landing animation or sequence, the walk only (walking, walkingslow, running); the FPC's update calls
 * the player's sound events only. So the figure gets X4's own jump: its player's height. Every slot's FPC runs on every
 * client at the same step (slot 1: X4's player's controller; slot k: pfslot_walking_fpc), so each client has each
 * player's jump at the same tick. At the step's sample (follow, the player in the figure's room): on the ground (+0x220 1)
 * and slower than RFOOT_FLOOR_SPEED vertically, the player's own height (FPC pose y, in its room) is that slot's floor;
 * in the air (+0x220 0) the lift is the player's height over that floor (0 below; more than RFOOT_LIFT_MAX: not drawn,
 * counted wild), its change from the step before (0 when there is no step before in the same room). Only the players'
 * own controllers, simulation state: the same lift on every client. Until 28 Nov the floor was the player's height
 * above its FIGURE (the eye over the feet) and the lift that height less it: the figure's own height there is this
 * client's published render pose, and wherever it lagged or sat lower than the player for a step (a stair, a
 * placement) the difference went into the lift (#107, the 4-client walk take of 2fa0a88f: on client 4 alone a figure
 * drawn 1.4 m up for a few frames at the first jumps, its torso across Kessa's view; X4's jump is 0.5 m,
 * libraries/parameters.xml <playerfirstperson>; the other clients' highest lift 0.55 m). The frame draws the figure lift + s * change higher (0..RFOOT_LIFT_MAX), as the follow draws its x and
 * z: the step's lift at the step, along its change between the steps; the landing step's lift is 0, its change from the
 * step in the air before, so an interpolated frame comes down to it. The legs stay X4's (the walk or the idle). This client's
 * own walking camera does not draw on past a landing (lockstep_render_display.h, "A landing"; rfoot_own_landing).
 * Status jump=floors/in-air samples/no floor yet/wild/frames drawn lifted/highest lift mm/own landings.
 *
 * The lift ('carry', the session default since 9 Dec 2026; asked for: the lifts that some ships have must work for
 * every player). A ship's lift (the Eclipse's Connection07, a platformcollision part) carries the
 * player who stands on it: its FirstPersonController stands on the moving platform, its own camera goes down 2.2 m with
 * it on its own client, and every client simulates that player's place the same (the census). The figure is X4's NPC
 * walk: its walk is asked for its player's place on the floor of the room's paths, so it stood at the top while its
 * player rode down, and reached the lower deck only later by walking round; 'follow' draws the figure's own height, and
 * the jump's lift above treats more than RFOOT_LIFT_MAX over the floor as wild (a ride is not a jump: on the platform
 * its player is on the ground, its floor goes down with it). 'carry' draws the figure's feet at its player's own eye
 * height less RFOOT_EYE, the player's place converted into the figure's room as the follow's x and z, along its change
 * between the steps (its vertical motion at the frame's offset, as the x and z): the rider's figure goes down and up with
 * the platform on every client, at the height the rider's own client has the rider. Its jump is in that height. Display
 * only (the published block of the figure for the frame, swapped as before); the figure's NPC, its walk, the simulation
 * and the census are as they were. Status carry=<frames drawn at the player's height>/<largest difference from the
 * figure's own height, mm>.
 *
 * The trace (diagnostic; also in 'observe'). Per drawn frame, after the original (the swaps still in place, so what was
 * drawn): the tick, step or render-only frame, the time since the arm (us), the display offsets (world, camera); the camera's
 * pose in its zone (the view bank's entry of the zone: stage 2's writes included; translation and forward axis); for up to
 * RFOOT_ROW_PEOPLE named figures (own excluded): the drawn local pose in the parent (translation, yaw about the parent's
 * y), the drawn place in the zone (the published blocks composed up the cached parents), whether this module moved it,
 * its player's true place (that slot's FirstPersonController pose in its room: slot 1 X4's player's movement controller,
 * slot k pfslot_walking_fpc) and the figure's animation as the character system holds it: each control of the body's
 * character instance (its motion data's low bits and its elapsed time, float +0x44), the current motion marked.
 * The animation is read the way X4's own getters find it (BodyClass::Move 0x380dd0, vfunc 28 0x12a0060 -> 0x12a5420),
 * by guarded reads only, no call: the body at NPC+0x4e0 (the NPC draw's lea at 0x6bee87), its state +0xc0, the
 * character's asset handle in the state's map +0xe0 under key 1 (else the default handle 0x2f53260), the motion's
 * handle +0x190; an asset handle's object from the asset manager *0x391bd78 (GetAssetIntern 0x14bab90: type = byte 4
 * of the handle, 1..15, index = the low 24 bits below the type's count at 0x297b7e0, entry = [manager + (0xad68 +
 * type) * 0x18] + index * 0x58, the object at +0); the instance's controls [[instance+0x110]+0x228] (+8 the array, +0x10
 * the count), a control's motion data +0xa8 (the motion asset's +0xc0) and elapsed +0x44. With each person whose player's
 * FPC is found: the lift drawn in that frame and the player's ground state (j<slot>=lift:ground, 1 on the ground).
 * Rows (gate.render_foot_row(cursor), ring RFOOT_ROWS, the probe drains them every tick as RENDER_FOOT_ROW).
 * Pins (the gate's first tick; 234 why=pins): rdisp's, the NPC draw entry and its body offset, BodyClass::Move's reads,
 * GetAssetIntern's table walk, the elapsed getter and the control lookup, the FPC's ground flag and vertical speed writes.
 * Status RENDER_FOOT.
 *
 * The pivot (native_gate_foot_figure_pivot = 'on', the session default since 10 Dec 2026; 'off': the follow as before). The
 * owner's hand test of 10 Dec (two players on foot on a lift ship): player 1 seemed to turn around an outside axis, in a
 * ring, not around itself; and the figures face where they move, not where their player looks. The follow drew the
 * figure RFOOT_BACK behind its player's place ALONG ITS PLAYER'S VIEW YAW (the script's aim keeps the simulation's figure
 * there, out of its own player's crosshair) but with the figure's OWN turn (its NPC walk's, which faces its path): a
 * player turning on the spot moved its figure round a circle of RFOOT_BACK about its eye while the figure kept facing
 * its walk (take ds3, client 1, slot 2's figure: a turn on the spot of -1.347 -> 0.003 rad moved it by (-489, -389) mm =
 * 0.5 m x the change of (sin, cos); 1.8 to 2.1 m of drawn travel in the turns on the spot with the player's place fixed).
 * With the pivot the follow draws the figure AT its player's own place (the eye straight above its feet) and turned to its
 * player's view yaw (the FirstPersonController's: every slot's is simulated on every client), a turn about the parent's up
 * axis of the figure's own axes (rfoot_face: its tilt and handedness kept), so a turn on the spot turns the figure in place
 * and a player that strafes or walks backwards is seen facing where it looks. Its time: ONE STEP BEHIND the newest
 * simulated step, between the last two (place, heading, a jump's lift and a ride's height along their change, at the same
 * time), at the walking view's clock when native_gate_walk_smooth draws the own eye at it (rdisp_s_time + fpred_shift - 1,
 * held within -1..0, rfoot_pivot_time): the figure moves evenly with the viewer's own eye and is never drawn ahead of what
 * the simulation has (the follow before drew it at the world's offset: with native_gate_render_motion 'extrapolate' up to
 * a step past it, so a player that stopped at a wall was drawn into it for that step). With 'interpolate' that is the
 * world's own offset. Display only: the simulation's figure, its walk and its place are as they were. Status
 * pivot=on|off/frames turned/frames whose time was held at an end/largest turn put on a figure (mrad). No X4 reads of its
 * own: nothing to pin.
 * What the pivot does not change: the figure's LEGS are the NPC walk's animation (slot 8, in the simulation's body), and a
 * figure whose player is in another room than the figure (not followed) is drawn where X4 has the NPC. The script's walk
 * (the AvatarStep cue) aims 45 steps (1.5 s) ahead of a walking player, so the NPC walks on for up to a second and a half
 * after its player stopped (the legs, and the whole body where it is not followed), and into walls where the 1.5 s lead
 * points into one until the script places it again; a figure that the lift set PLACES at every step while its player
 * stands (the carried branch, triggeranimation false) keeps the walk it had (take ds3: 289 steps of walking legs on a
 * standing figure). Those are the script's to change (its walk's aim and its stops), not the draw's. */
#define RFOOT_STOP_REASON 234u
#define RFOOT_NPC_VTABLE 0x2b38a48u      /* U::NPC */
#define RFOOT_NPC_BODY 0x4e0u            /* BodyClass inside a U::NPC (0x6bee87: lea r14,[r15+0x4e0]) */
#define RFOOT_BODY_STATE 0xc0u
#define RFOOT_STATE_MAP 0xe0u            /* map<int, asset handle>: key 1 the body's character */
#define RFOOT_STATE_MOTION 0x190u
#define RFOOT_DEFAULT_HANDLE 0x2f53260u
#define RFOOT_ASSETS 0x391bd78u
#define RFOOT_ASSET_COUNTS 0x297b7e0u
#define RFOOT_ASSET_TABLES 0xad68u
#define RFOOT_ASSET_ENTRY 0x58u
#define RFOOT_INSTANCE_CONTROLS 0x110u
#define RFOOT_CONTROLS 0x228u
#define RFOOT_CONTROL_MOTION 0xa8u
#define RFOOT_CONTROL_ELAPSED 0x44u
#define RFOOT_MOTION_DATA 0xc0u
#define RFOOT_FPC_VTABLE 0x2c3eec0u      /* U::FirstPersonController */
#define RFOOT_MOVEMENT 0x200u            /* Component: movement controller */
#define RFOOT_FPC_POSE 0x20u             /* the FPC's pose (d81ec0 copies +0x20..+0x5f) */
#define RFOOT_FPC_GROUND 0x220u          /* the FPC's on the ground: its controller's ground state != 3 (0xd80c79) */
#define RFOOT_FPC_VSPEED 0x94u           /* the FPC's vertical speed of its last update, m/s (0xd811c9) */
#define RFOOT_FLOOR_SPEED 1.0            /* m/s: a player on the ground and slower than this vertically sets its floor */
#define RFOOT_LIFT_MAX 1.0               /* m: a jump's lift higher than this is not drawn (counted wild); X4's jump is 0.5 m */
#define RFOOT_SNAP_M 2.0                 /* m per step */
#define RFOOT_CYCLE_TICKS 150u          /* 'cycle': ticks of each mode in turn */
#define RFOOT_BACK 0.5                   /* m: the figure stands this far behind its player (the script's $back) */
#define RFOOT_EYE 1.65                   /* m: a walking player's place (its FPC pose) is its eye, this high over the feet of a
                                          * figure standing on the same floor (measured 9 Dec on the Eclipse's deck: 1.62 to
                                          * 1.69 m between the player's place and its figure's at rest; the script asks 1.5
                                          * m, $drop, and X4's walk puts the figure's feet on the floor) */
#define RFOOT_ROWS 16384u
#define RFOOT_ROW_PEOPLE 3u
#define RFOOT_ANIMS 4u
#define RFOOT_CHAIN 12u
enum {RFOOT_OFF,RFOOT_MOVE,RFOOT_OBSERVE,RFOOT_FOLLOW,RFOOT_CYCLE,RFOOT_CARRY};
typedef struct {
    unsigned char *object,*block,*parent;uint64_t id,tick;
    float pose[16];double dp[3],w[3];
    unsigned char valid,motion,snap;
    unsigned char place_ok,place_motion;unsigned char *place_room;   /* its player's own place in the figure's room */
    double place[3],place_d[3];                                        /* x, z, heading at the step; the step's change */
    double place_y,place_dy;                                           /* its eye's height there; the step's change (carry) */
    signed char ground;double lift,lift_d;                             /* its player's ground (-1 unknown); the jump's lift, its change */
} rfoot_item;
typedef struct {
    uint32_t id;uint8_t ok,drawn,player_ok,anims,current;int8_t ground;
    float local[3],yaw,zone[3],player[3],player_yaw,elapsed[RFOOT_ANIMS],lift;uint16_t motion[RFOOT_ANIMS];
} rfoot_person_row;
typedef struct {
    uint64_t seq,tick;int64_t us,present_us;float s_world,s_camera;uint8_t kind,cam_ok,walking,people,mode;
    float cam[3],fwd[3];rfoot_person_row p[RFOOT_ROW_PEOPLE];uint8_t slot[RFOOT_ROW_PEOPLE];
} rfoot_row;
static int rfoot_mode,rfoot_armed,rfoot_pending,rfoot_pins_checked,rfoot_rows_on,rfoot_restored=1;
static volatile LONG rfoot_active;
static volatile LONG64 rfoot_failures;
static volatile int rfoot_open;
static volatile DWORD rfoot_open_thread;
static const char *rfoot_stage="off",*rfoot_why="-";
static volatile LONG64 rfoot_ids[PILOT_SLOTS+1];      /* each slot's figure (0: none), from the probe */
static rfoot_item rfoot_items[PILOT_SLOTS+1];
static int rfoot_window;static double rfoot_s;
static __declspec(align(64)) unsigned char rfoot_blocks[PILOT_SLOTS+1][RDISP_BLOCK_BYTES];
static rdisp_swap rfoot_swaps[PILOT_SLOTS+1];
static unsigned rfoot_swap_count;
static unsigned char rfoot_drawn[PILOT_SLOTS+1];      /* moved in the call in flight */
static float rfoot_drawn_lift[PILOT_SLOTS+1];         /* ...and the jump's lift drawn (m) */
static double rfoot_floor[PILOT_SLOTS+1];             /* each slot's floor: its player's own height on the ground (FPC pose y) */
static unsigned char *rfoot_floor_room[PILOT_SLOTS+1];/* ...in this room (NULL: none yet) */
static rfoot_row *rfoot_ring;
static volatile LONG64 rfoot_row_seq;
static int64_t rfoot_t0;
static uint64_t rfoot_samples,rfoot_sampled,rfoot_dead,rfoot_not_npc,rfoot_no_block,rfoot_first,rfoot_moved,rfoot_still,rfoot_snaps,rfoot_reparented;
static uint64_t rfoot_frames,rfoot_swapped,rfoot_restores,rfoot_stale,rfoot_foreign,rfoot_nested,rfoot_rows_n,rfoot_anim_reads,rfoot_anim_fail;
static uint64_t rfoot_places,rfoot_place_other_room,rfoot_place_snaps,rfoot_followed,rfoot_place_across;
static uint64_t rfoot_floors,rfoot_airborne,rfoot_no_floor,rfoot_lift_wild,rfoot_lifted,rfoot_landings;
static int rfoot_own_ground=-1;static uint64_t rfoot_own_ground_tick;   /* this client's own player at the last walking sample */
static double rfoot_disp_max,rfoot_lift_max;
static uint64_t rfoot_carried;static double rfoot_carry_max;   /* 'carry': frames drawn at the player's height; the most it moved a figure */
#define RFOOT_PART_FAR 30.0               /* m: a lift moves its rider less than this; a place further off is another frame's */
static uint64_t rfoot_part_fixed,rfoot_part_tries,rfoot_part_far;static double rfoot_part_max;  /* 'ride' below: places taken, largest change */
static int rfoot_pivot;                                   /* native_gate_foot_figure_pivot (above, "The pivot") */
static double rfoot_tp=-1.0;                              /* ...its time in this frame (rfoot_pivot_time), set with rfoot_s */
static uint64_t rfoot_pivot_frames,rfoot_pivot_held;static double rfoot_pivot_turn_max;
/* The ride (9 Dec, the Envoy's inclined lift, takes d1..d6): a player on a lift's platform is linked by X4 to the platform
 * PART, and so is its figure once placed there (64c916edb): both have a constant place on that node through the whole ride
 * (rows: rider 0.99/1.68/-0.02, figure 0.49/0.03/0.02). The node's published block never moves (a bone-driven mesh: d6's
 * rows put the figure at the platform's REST place from the moment it stepped on, 8 m under the top stop, for both
 * rides), and no ancestor's does either (d4..d6: no frame where X4's transform and the published one differ within 30 m);
 * only GetTransformRelativeTo of the RIDER carries the ride (the rig's gate.pilot_foot_place reads it). So the rider's
 * place in the figure's frame is taken from there: its place in the node's parent frame by pftr_relative at the game
 * time, times the inverse of the node's published block in that frame: the published chain above the figure then puts it
 * where the rider really is. A place within 2 cm of the FPC's own is left alone (every room that does not move); one
 * further than RFOOT_PART_FAR is not taken (counted far). Display only: the simulation's figure is not touched. */
static void rfoot_ride_local(const rdisp_xf *real_in_frame,const rdisp_xf *node_in_frame_inv,rdisp_xf *out) {
    rdisp_compose(real_in_frame,node_in_frame_inv,out);
}
static const struct {unsigned rva,size;const char *sha;} rfoot_pin_table[]={
    {0x6bec90u,0x40u,"81786975fb288cff97eaf4bdf0ea0795867bf0d5bf4e2d0d664c5c6a6c470e82"},   /* U::NPC's draw entry */
    {0x6bee87u,0x7u,"1732964622081cdfe0e8815904d6508cc90600be4b03e700de49d07d384dc6af"},    /* ...its body: lea r14,[r15+0x4e0] */
    {0x380e44u,0x57u,"a1078df3d0e738959ed702c7eab5c0a140e5f6435e99ae44ca6342354894cd60"},   /* BodyClass::Move: state, map, default */
    {0x381184u,0x18u,"a912efbb857c60bf713d47ca47fe41bc159ac83504a58c4ba88e42700d2ca4b1"},   /* ...the motion handle +0x190 */
    {0x14bab90u,0x80u,"4b6fe8b7ebdccfe95c09d599d4de163f457fc539783d2c6a60d27da7932e2cf4"},  /* GetAssetIntern: the table walk */
    {0x12a0060u,0x6au,"d763c2c6c5e996ed764b3bfb6e2a9a95e80187e98a10c52352d392672778d0c6"},  /* the elapsed getter (vfunc 28) */
    {0x12a5420u,0x150u,"c4a022ea842525bb7aaae81399594e1a54dee5f7523a6f37aac2107159c24814"},  /* ...its control lookup */
    {0xd80c54u,0x2bu,"164cd826a94849b9001bbc22dcec9b464597ec23efa33849b017808991bf22ca"},   /* the FPC's update: ground state -> +0x220 */
    {0xd811b7u,0x1au,"a97dfac6e270adb01091755f0cd5b986fe8a2b1d7b1f1cdc3ceac637fc6c589f"}};  /* ...its vertical speed -> +0x94 */
static int rfoot_pins(void) {
    if(!rfoot_pins_checked) {
        int ok=image!=NULL;
        for(unsigned i=0;ok && i<sizeof(rfoot_pin_table)/sizeof(*rfoot_pin_table);i++) ok=hash_ok(X4P(rfoot_pin_table[i].rva),rfoot_pin_table[i].size,rfoot_pin_table[i].sha);
        rfoot_pins_checked=ok?1:-1;
    }
    return rfoot_pins_checked==1;
}
static int rfoot_fail(const char *why) {
    if(!strcmp(rfoot_why,"-")) rfoot_why=why;
    rfoot_stage="failed";InterlockedIncrement64(&rfoot_failures);return 0;
}
static unsigned rfoot_own(void) {return pstk_capture_slot?pstk_capture_slot:1u;}
/* 'follow' and 'carry' draw a walking player's figure at its player's place. */
static int rfoot_follows(int mode) {return mode==RFOOT_FOLLOW || mode==RFOOT_CARRY;}
/* The mode in effect at this tick ('cycle': observe, move, follow in turn). */
static int rfoot_mode_now(void) {
    if(rfoot_mode!=RFOOT_CYCLE) return rfoot_mode;
    static const int order[3]={RFOOT_OBSERVE,RFOOT_MOVE,RFOOT_FOLLOW};
    return order[(stats.issued/RFOOT_CYCLE_TICKS)%3u];
}
/* ---- reading the engine (guarded reads only) ---- */
static int rfoot_is_npc(unsigned char *object) {void *vt=NULL;return sample_read(object,&vt,8) && vt==(void*)(X4P(RFOOT_NPC_VTABLE));}
/* An asset handle's object (GetAssetIntern's table walk); NULL when there is none. */
static unsigned char *rfoot_asset(uint64_t handle) {
    const unsigned type=(unsigned)((handle>>32)&0xffu);const uint64_t index=handle&0xffffffu;
    unsigned char *manager=NULL,*table=NULL,*object=NULL;uint64_t count=0;
    if(type<1u || type>15u || !sample_read(X4P(RFOOT_ASSETS),&manager,8) || !manager || !sample_read(X4P(RFOOT_ASSET_COUNTS)+8u*type,&count,8) ||
       index>=count || !sample_read(manager+(RFOOT_ASSET_TABLES+(uint64_t)type)*0x18u,&table,8) || !table ||
       !sample_read(table+index*RFOOT_ASSET_ENTRY,&object,8)) return NULL;
    return object;
}
/* The body's character handle: the state's map under key 1 (BodyClass::Move's lower bound), else the default. */
static int rfoot_character(unsigned char *state,uint64_t *handle) {
    unsigned char *header=state+RFOOT_STATE_MAP,*node=NULL,*found=header;int32_t key=0;
    if(!sample_read(header+8,&node,8)) return 0;
    for(unsigned depth=0;node && depth<64;depth++) {
        if(!sample_read(node+0x20,&key,4)) return 0;
        if(key>=1) {found=node;if(!sample_read(node+8,&node,8)) return 0;}
        else if(!sample_read(node+0x10,&node,8)) return 0;
    }
    if(found!=header && sample_read(found+0x20,&key,4) && key<=1) return sample_read(found+0x68,handle,8);
    return sample_read(X4P(RFOOT_DEFAULT_HANDLE),handle,8);
}
/* The figure's animation controls (motion data's low 16 bits, elapsed), the current motion's index or 0xff. */
static void rfoot_anims(unsigned char *npc,rfoot_person_row *r) {
    unsigned char *body=npc+RFOOT_NPC_BODY,*state=NULL,*instance=NULL,*holder=NULL,*list=NULL,*array=NULL,*motion=NULL,*current=NULL;
    uint64_t character=0,motion_handle=0;uint32_t count=0;
    r->anims=0;r->current=0xff;++rfoot_anim_reads;
    if(!sample_read(body+RFOOT_BODY_STATE,&state,8) || !state || !rfoot_character(state,&character) || ((character>>32)&0xffu)==0xffu ||
       !(instance=rfoot_asset(character)) || !sample_read(instance+RFOOT_INSTANCE_CONTROLS,&holder,8) || !holder ||
       !sample_read(holder+RFOOT_CONTROLS,&list,8) || !list || !sample_read(list+8,&array,8) || !sample_read(list+0x10,&count,4) ||
       (count && !array)) {++rfoot_anim_fail;return;}
    if(sample_read(state+RFOOT_STATE_MOTION,&motion_handle,8) && (motion=rfoot_asset(motion_handle))) (void)sample_read(motion+RFOOT_MOTION_DATA,&current,8);
    for(uint32_t i=0;i<count && r->anims<RFOOT_ANIMS;i++) {
        unsigned char *control=NULL,*data=NULL;float elapsed=0;
        if(!sample_read(array+8u*i,&control,8) || !control || !sample_read(control+RFOOT_CONTROL_MOTION,&data,8) ||
           !sample_read(control+RFOOT_CONTROL_ELAPSED,&elapsed,4)) continue;
        if(data && data==current) r->current=r->anims;
        r->motion[r->anims]=(uint16_t)((uintptr_t)data>>4);r->elapsed[r->anims]=elapsed;++r->anims;
    }
}
/* A slot's walking player's FirstPersonController (slot 1: X4's player's movement controller), NULL when it has none. */
static unsigned char *rfoot_player_fpc(unsigned slot) {
    unsigned char *fpc=NULL;void *vt=NULL;
    if(slot!=1) return pfslot_walking_fpc(slot);
    return pslot_p1 && sample_read(pslot_p1+RFOOT_MOVEMENT,&fpc,8) && fpc && sample_read(fpc,&vt,8) && vt==(void*)(X4P(RFOOT_FPC_VTABLE))?fpc:NULL;
}
/* A slot's player's own place in its room: its FirstPersonController's pose. */
static int rfoot_player_place(unsigned slot,float pose[16]) {
    unsigned char *fpc=rfoot_player_fpc(slot);
    return fpc && sample_read(fpc+RFOOT_FPC_POSE,pose,64) && rdisp_finite(pose);
}
/* Whether that player stands: 1 on the ground, 0 in the air (X4's FPC, +0x220), -1 unknown; *speed its vertical speed. */
static int rfoot_player_ground(unsigned slot,float *speed) {
    unsigned char *fpc=rfoot_player_fpc(slot),ground=2;float v=0;
    if(!fpc || !sample_read(fpc+RFOOT_FPC_GROUND,&ground,1) || ground>1 || !sample_read(fpc+RFOOT_FPC_VSPEED,&v,4) || !isfinite(v)) return -1;
    *speed=v;return ground;
}
/* The room a slot's player walks in (slot 1: X4's player's parent; slot k: where its upward pointer is). */
static unsigned char *rfoot_player_room(unsigned slot) {
    unsigned char *room=NULL;
    if(slot==1) return pslot_p1 && sample_read(pslot_p1+RSHOT_PARENT,&room,8)?room:NULL;
    return slot<=PILOT_SLOTS?pslot_at(&pslots[slot]):NULL;
}
static double rfoot_wrap(double a) {const double pi=3.14159265358979323846;while(a>pi) a-=2.0*pi;while(a<-pi) a+=2.0*pi;return a;}
/* The pivot (above): a pose turned about its parent's up axis until its forward row's x/z angle (as rfoot_yaw) is
 * `heading`; its place, its tilt and its handedness kept. The turn made (rad, 0..pi); none for a forward row along up. */
static double rfoot_face(rdisp_xf *d,double heading) {
    const double fx=d->r[6],fz=d->r[8];
    if(!(hypot(fx,fz)>1e-6) || !isfinite(heading)) return 0.0;
    const double turn=rfoot_wrap(heading-atan2(fx,fz)),c=cos(turn),sn=sin(turn);
    for(unsigned i=0;i<3;i++) {const double x=d->r[3*i],z=d->r[3*i+2];d->r[3*i]=x*c+z*sn;d->r[3*i+2]=-x*sn+z*c;}
    return fabs(turn);
}
/* The pivot's time (above): the scene's drawn time plus the eye clock's offset, one step behind the newest step, within -1..0;
 * *held set when it had to be brought into that range. */
static double rfoot_pivot_time(double s_time,double shift,int *held) {
    double t=s_time+shift-1.0;*held=0;
    if(!(t>=-1.0)) {t=-1.0;*held=1;}       /* a NaN too */
    else if(t>0.0) {t=0.0;*held=1;}
    return t;
}
/* The follow's place for a frame: x and z of its player's place at time `at` (the step's place along its change: the
 * world's offset s without the pivot, rfoot_tp with it). Pivot 0 (as before): RFOOT_BACK behind that place along the
 * player's heading at that time, with the figure's own turn. Pivot 1: AT that place, turned to that heading, `at` held
 * within -1..0. A step without motion (the first, a placement) draws the step's place (time 0). *turn the turn put on
 * it; the time used. */
static double rfoot_follow_place(const rfoot_item *it,double at,int pivot,rdisp_xf *d,double *turn) {
    double t=it->place_motion?at:0.0;
    if(pivot && !(t>=-1.0)) t=-1.0;
    if(pivot && t>0.0) t=0.0;
    const double heading=it->place[2]+t*it->place_d[2],back=pivot?0.0:RFOOT_BACK;
    d->t[0]=it->place[0]+t*it->place_d[0]-back*sin(heading);d->t[2]=it->place[1]+t*it->place_d[1]-back*cos(heading);
    *turn=pivot?rfoot_face(d,heading):0.0;
    return t;
}
/* The object's drawn place in the zone: the published blocks composed up its cached parents to the zone. */
static int rfoot_in_zone(unsigned char *object,unsigned bank,unsigned char *zone,rdisp_xf *out) {
    rdisp_xf m,p;rdisp_identity(&m);unsigned char *at=object;
    for(unsigned depth=0;at && at!=zone && depth<RFOOT_CHAIN;depth++) {
        unsigned char *vc=rdisp_vc(at,bank),*block=NULL,*parent=NULL;float f[16];
        if(!sample_read(vc,&parent,8) || !sample_read(vc+RDISP_VC_BLOCK,&block,8)) return 0;
        if(block) {if(!sample_read(block,f,64) || !rdisp_finite(f)) return 0;rdisp_xf_from(f,&p);rdisp_compose(&m,&p,&m);}
        at=parent;
    }
    if(at!=zone) return 0;
    *out=m;return 1;
}
static float rfoot_yaw(const float pose[16]) {return (float)atan2((double)pose[12],(double)pose[14]);}   /* the forward row (z) in x/z */
/* A pose in room `from` as a pose in room `to`, both composed to this frame's zone from their published blocks (#107:
 * slot 1's figure stood in another room than its player, 0x6aa84 against 0x6aa76 on the Argon wharf's pads, 1.75 m
 * apart; the follow wanted the same room and never drew that figure's walk or jump on clients 2..4). 1 converted. */
static int rfoot_across(unsigned char *from,unsigned char *to,unsigned bank,const float pose[16],float out[16]) {
    rdisp_xf a,b,binv,p,q;
    if(!from || !to || !rdisp_zone || !rfoot_in_zone(from,bank,rdisp_zone,&a) || !rfoot_in_zone(to,bank,rdisp_zone,&b) || !rdisp_inverse(&b,&binv)) return 0;
    rdisp_xf_from(pose,&p);rdisp_compose(&p,&a,&q);rdisp_compose(&q,&binv,&p);
    memcpy(out,pose,64);rdisp_xf_to(&p,out);
    return rdisp_finite(out);
}
/* This client's own player landed at this step: its FPC in the air at the walking camera's sample of the step before, on
 * the ground now (lockstep_render_display.h, "A landing"). Called once per walking step sample; armed or not, it only reads. */
static int rfoot_own_landing(void) {
    float speed=0;const int ground=rfoot_armed?rfoot_player_ground(rfoot_own(),&speed):-1;
    const int landed=ground==1 && rfoot_own_ground==0 && rfoot_own_ground_tick+1==stats.issued;
    rfoot_own_ground=ground;rfoot_own_ground_tick=stats.issued;
    if(landed) ++rfoot_landings;
    return landed;
}
/* This client's own player in the air (1), on the ground (0) or unknown (-1), as rfoot_own_landing read it at this step (the
 * own walk's prediction, lockstep_foot_predict.h: a jump's or a fall's vertical is not walked along the floor). */
static int rfoot_own_air(void) {return rfoot_own_ground==0?1:rfoot_own_ground==1?0:-1;}
/* The ride (above): the rider's place on the node `parent` taken from X4's own transform of the rider in the node's parent
 * frame; 1 when taken (there rewritten). */
static int rfoot_ride(unsigned slot,unsigned char *parent,unsigned bank,float there[16]) {
    unsigned char *player=slot==1?pslot_p1:slot<=PILOT_SLOTS?pslots[slot].player:NULL,*frame=NULL;double now=0;int ok=0;
    rdisp_xf node,node_inv,real,local,was;__attribute__((aligned(16))) float m[16];
    if(!player || !parent || !pftr_relative || !pnat_fn.time || !pnat_fn.time(&now)) return 0;
    if(!sample_read(rdisp_vc(parent,bank),&frame,8) || !frame || frame==parent || frame==rdisp_zone) return 0;
    if(!rfoot_in_zone(parent,bank,frame,&node) || !rdisp_inverse(&node,&node_inv)) return 0;
    ++rfoot_part_tries;
    memset(m,0,sizeof(m));m[4]=m[9]=m[14]=1.0f;
    __try {pftr_relative(player,m,now,frame,0);ok=1;}
    __except(GetExceptionCode()==EXCEPTION_ACCESS_VIOLATION?EXCEPTION_EXECUTE_HANDLER:EXCEPTION_CONTINUE_SEARCH) {ok=0;}
    if(!ok || !rdisp_finite(m)) return 0;
    rdisp_xf_from(m,&real);rfoot_ride_local(&real,&node_inv,&local);rdisp_xf_from(there,&was);
    const double off=hypot(hypot(local.t[0]-was.t[0],local.t[1]-was.t[1]),local.t[2]-was.t[2]);
    if(off<=0.02) return 0;
    if(off>RFOOT_PART_FAR) {++rfoot_part_far;return 0;}
    rdisp_xf_to(&local,there);++rfoot_part_fixed;if(off>rfoot_part_max) rfoot_part_max=off;
    return 1;
}
/* ---- the step's sample (step frame, slot 10 entry, after rshot_sample) ---- */
static void rfoot_sample(void) {
    rfoot_window=0;
    if(!rfoot_armed || !InterlockedCompareExchange(&rfoot_active,0,0) || !stats.active) return;
    rfoot_window=1;rfoot_s=rdisp_window?rdisp_s_world:0.0;
    {int held=0;rfoot_tp=rfoot_pivot_time(rdisp_window?rdisp_s_time:0.0,rdisp_window?fpred_shift:0.0,&held);if(held && rfoot_pivot) ++rfoot_pivot_held;}
    if(rfoot_mode==RFOOT_CYCLE) rdisp_walk_on=rfoot_mode_now()!=RFOOT_OBSERVE;
    if(InterlockedCompareExchange(&rf_frame_open,0,0)) return;     /* a render-only frame: the last step's sample */
    unsigned bank=2;
    if(!sample_read(X4P(RDISP_VIEW_INDEX),&bank,4) || bank>1) {for(unsigned k=0;k<=PILOT_SLOTS;k++) rfoot_items[k].valid=0;return;}
    ++rfoot_samples;
    const unsigned own=rfoot_own();
    for(unsigned k=1;k<=PILOT_SLOTS;k++) {
        rfoot_item *it=&rfoot_items[k];rfoot_item was=*it;
        const uint64_t id=(uint64_t)InterlockedCompareExchange64(&rfoot_ids[k],0,0);
        it->valid=it->motion=it->snap=0;
        if(!id || k==own) continue;
        unsigned char *object=rshot_live(id);
        if(!object) {++rfoot_dead;continue;}
        if(!rfoot_is_npc(object)) {++rfoot_not_npc;continue;}
        unsigned char *vc=rdisp_vc(object,bank);
        if(!sample_read(vc,&it->parent,8) || !it->parent || !sample_read(vc+RDISP_VC_BLOCK,&it->block,8) || !it->block || ((uintptr_t)it->block&15) ||
           !sample_read(it->block,it->pose,64) || !rdisp_finite(it->pose)) {++rfoot_no_block;continue;}
        it->object=object;it->id=id;it->tick=stats.issued;it->valid=1;++rfoot_sampled;
        /* its player's own place, in the figure's room only (the follow) */
        it->place_ok=it->place_motion=0;it->place_room=NULL;it->ground=-1;it->lift=it->lift_d=0;
        float place[16];
        if((rfoot_follows(rfoot_mode) || rfoot_mode==RFOOT_CYCLE) && rfoot_player_place(k,place)) {
            unsigned char *room=rfoot_player_room(k);float there[16];   /* the player's place in the figure's room */
            const int same=room && room==it->parent,across=!same && room && rfoot_across(room,it->parent,bank,place,there);
            if(same) {memcpy(there,place,64);rfoot_ride(k,it->parent,bank,there);}
            if(same || across) {
                const int consecutive=was.valid && was.place_ok && was.place_room==room && was.tick+1==stats.issued;
                if(across) ++rfoot_place_across;
                it->place_ok=1;it->place_room=room;it->place[0]=there[0];it->place[1]=there[2];it->place[2]=rfoot_yaw(there);++rfoot_places;
                it->place_y=there[1];it->place_dy=0;
                if(consecutive) {
                    it->place_d[0]=it->place[0]-was.place[0];it->place_d[1]=it->place[1]-was.place[1];it->place_d[2]=rfoot_wrap(it->place[2]-was.place[2]);
                    it->place_dy=it->place_y-was.place_y;
                    if(hypot(it->place_d[0],it->place_d[1])>RFOOT_SNAP_M || fabs(it->place_d[2])>RDISP_SNAP_ANGLE || fabs(it->place_dy)>RFOOT_SNAP_M) ++rfoot_place_snaps;
                    else it->place_motion=1;
                }
                /* the jump (above): on the ground the floor, in the air the lift over it and its change since the step before */
                float speed=0;const int ground=rfoot_player_ground(k,&speed);const double height=(double)place[1];   /* the player's own */
                it->ground=(signed char)ground;
                if(ground==1) {
                    if(fabs(speed)<RFOOT_FLOOR_SPEED) {rfoot_floor[k]=height;rfoot_floor_room[k]=room;++rfoot_floors;}
                } else if(ground==0) {
                    ++rfoot_airborne;
                    if(rfoot_floor_room[k]!=room) ++rfoot_no_floor;
                    else {const double lift=height-rfoot_floor[k];if(lift>RFOOT_LIFT_MAX) ++rfoot_lift_wild;else if(lift>0) it->lift=lift;}
                }
                if(consecutive) it->lift_d=it->lift-was.lift;
            } else ++rfoot_place_other_room;
        }
        if(!was.valid || was.object!=object || was.id!=id || was.tick+1!=stats.issued) {++rfoot_first;continue;}
        if(was.parent!=it->parent) {++rfoot_reparented;continue;}
        if(!memcmp(was.pose,it->pose,64)) {++rfoot_still;continue;}
        rdisp_xf a,b;rdisp_xf_from(was.pose,&a);rdisp_xf_from(it->pose,&b);rdisp_motion_of(&a,&b,it->dp,it->w);
        if(rdisp_norm3(it->dp)>RFOOT_SNAP_M || rdisp_norm3(it->w)>RDISP_SNAP_ANGLE) {it->snap=1;++rfoot_snaps;}
        else {it->motion=1;++rfoot_moved;}
    }
}
/* ---- slot 10's swaps (after rshot_enter, before the original) ---- */
static int rfoot_enter(void) {
    const int window=rfoot_window;rfoot_window=0;rfoot_swap_count=0;memset(rfoot_drawn,0,sizeof(rfoot_drawn));memset(rfoot_drawn_lift,0,sizeof(rfoot_drawn_lift));
    const int mode=rfoot_mode_now(),follow=rfoot_follows(mode),carry=mode==RFOOT_CARRY;
    if(!window || (mode!=RFOOT_MOVE && !follow) || !rfoot_armed || !InterlockedCompareExchange(&rfoot_active,0,0) || !stats.active || (rfoot_s==0 && !follow)) return 0;
    if(rfoot_open) {++rfoot_nested;rfoot_fail("nested");return 0;}
    const double s=rfoot_s;
    rfoot_open_thread=GetCurrentThreadId();rfoot_open=1;
    for(unsigned k=1;k<=PILOT_SLOTS;k++) {
        const rfoot_item *it=&rfoot_items[k];
        const int followed=follow && it->place_ok;
        if(!it->valid || (!(it->motion && s!=0) && !followed)) continue;
        unsigned char *vc=rdisp_vc(it->object,rdisp_bank),*block=NULL;float now[16],shown[16];
        if(rshot_live(it->id)!=it->object || !sample_read(vc+RDISP_VC_BLOCK,&block,8) || block!=it->block || !sample_read(block,now,64) ||
           memcmp(now,it->pose,64)) {++rfoot_stale;continue;}
        rdisp_xf b,d;rdisp_xf_from(it->pose,&b);
        if(it->motion) rdisp_advance(&b,it->dp,it->w,s,&d);else d=b;
        if(followed) {
            /* where the script's walk aims it: RFOOT_BACK behind its player's place at this frame's time, its own height and turn;
             * with the pivot at its player's place, turned to its player's view yaw (above, "The pivot") */
            double turn=0;const double t=rfoot_follow_place(it,rfoot_pivot?rfoot_tp:s,rfoot_pivot,&d,&turn);
            if(rfoot_pivot) {++rfoot_pivot_frames;if(turn>rfoot_pivot_turn_max) rfoot_pivot_turn_max=turn;}
            /* ...and a jump: as high above its floor as its player is above its own, the step's lift along its change (with
             * the pivot at the pivot's time, as the place) */
            double lift=it->lift+(rfoot_pivot?t:s)*it->lift_d;
            if(lift>RFOOT_LIFT_MAX) lift=RFOOT_LIFT_MAX;
            if(carry) {
                /* 'carry' (the lift, above): its feet RFOOT_EYE below its player's eye at this frame's time (a jump included) */
                const double feet=it->place_y+t*it->place_dy-RFOOT_EYE,moved=fabs(feet-d.t[1]);
                d.t[1]=feet;++rfoot_carried;if(moved>rfoot_carry_max) rfoot_carry_max=moved;
                if(lift>0) {rfoot_drawn_lift[k]=(float)lift;++rfoot_lifted;if(lift>rfoot_lift_max) rfoot_lift_max=lift;}
            } else if(lift>0) {d.t[1]+=lift;rfoot_drawn_lift[k]=(float)lift;++rfoot_lifted;if(lift>rfoot_lift_max) rfoot_lift_max=lift;}
        }
        memcpy(shown,it->pose,64);rdisp_xf_to(&d,shown);
        unsigned char *mine=rfoot_blocks[rfoot_swap_count];
        if(!sample_read(block,mine,RDISP_BLOCK_BYTES)) {++rfoot_stale;continue;}
        for(unsigned i=0;i<4;i++) memcpy(mine+16*i,shown+4*i,12);
        if(InterlockedCompareExchangePointer((void*volatile*)(vc+RDISP_VC_BLOCK),mine,block)!=block) {++rfoot_stale;continue;}
        rfoot_swaps[rfoot_swap_count].slot=vc+RDISP_VC_BLOCK;rfoot_swaps[rfoot_swap_count].engine=block;rfoot_swaps[rfoot_swap_count].mine=mine;
        ++rfoot_swap_count;++rfoot_swapped;rfoot_drawn[k]=(unsigned char)(followed?2:1);if(followed) ++rfoot_followed;
        const double moved=fabs(s)*rdisp_norm3(it->dp);if(moved>rfoot_disp_max) rfoot_disp_max=moved;
    }
    if(!rfoot_swap_count) {rfoot_open=0;return 0;}
    ++rfoot_frames;rfoot_stage="live";
    return 1;
}
/* After the original (also on unwind): every pointer back by compare-and-swap; one that is not ours stops the gate. */
static void rfoot_leave(int entered) {
    if(!entered) return;
    for(unsigned i=rfoot_swap_count;i-->0;) {
        rdisp_swap *w=&rfoot_swaps[i];
        if(InterlockedCompareExchangePointer((void*volatile*)w->slot,w->engine,w->mine)!=w->mine) {++rfoot_foreign;rfoot_fail("block_foreign");}
        else ++rfoot_restores;
    }
    rfoot_swap_count=0;rfoot_open=0;
}
/* ---- the trace: one row per drawn frame, after the original (the swaps still in place) ---- */
static void rfoot_frame(void) {
    if(!rfoot_rows_on || !rfoot_ring || !rfoot_armed || !InterlockedCompareExchange(&rfoot_active,0,0) || !stats.active) return;
    unsigned bank=2;
    if(!sample_read(X4P(RDISP_VIEW_INDEX),&bank,4) || bank>1) return;
    const uint64_t seq=(uint64_t)InterlockedIncrement64(&rfoot_row_seq)-1u;
    rfoot_row *r=&rfoot_ring[seq%RFOOT_ROWS];memset(r,0,sizeof(*r));
    r->seq=seq;r->tick=stats.issued;r->kind=(uint8_t)(InterlockedCompareExchange(&rmid_open,0,0)?2:InterlockedCompareExchange(&rf_frame_open,0,0)!=0);   /* 2: a midstep frame */
    r->us=rf_freq()>0?(rf_qpc()-rfoot_t0)*1000000/rf_freq():0;
    r->present_us=rf_freq()>0?(rdisp_present_at()-rfoot_t0)*1000000/rf_freq():0;r->mode=(uint8_t)rfoot_mode_now();
    r->s_world=(float)rdisp_s_world;r->s_camera=(float)rdisp_s_camera;r->walking=(uint8_t)rdisp_walk_own();
    /* The camera in its zone: the view bank's entry of the zone, as slot 10 drew from it. */
    unsigned char *camera,*table,*entries,*anchor,*zone=NULL;uint64_t count=0;unsigned char bytes[RDISP_CHAIN_MAX*RDISP_ENTRY];
    if(rdisp_table(bank,&camera,&table,&entries,&count,&anchor) && sample_read(entries,bytes,(size_t)count*RDISP_ENTRY)) {
        for(unsigned i=1;i<count && !zone;i++) {
            unsigned char *key=rdisp_entry_key(bytes,i);
            if(key && (key==rdisp_zone || rdisp_is_zone(key))) {
                float f[16];rdisp_entry_pose(bytes,i,f);zone=key;
                if(rdisp_finite(f)) {for(unsigned j=0;j<3;j++) {r->cam[j]=f[j];r->fwd[j]=f[12+j];}r->cam_ok=1;}
            }
        }
    }
    const unsigned own=rfoot_own();
    for(unsigned k=1;k<=PILOT_SLOTS && r->people<RFOOT_ROW_PEOPLE;k++) {
        const uint64_t id=(uint64_t)InterlockedCompareExchange64(&rfoot_ids[k],0,0);
        if(!id || k==own) continue;
        rfoot_person_row *p=&r->p[r->people];r->slot[r->people]=(uint8_t)k;++r->people;
        p->id=(uint32_t)(id&0xffffffu);p->drawn=rfoot_drawn[k];
        unsigned char *object=rshot_live(id),*block=NULL;float f[16];
        if(object && rfoot_is_npc(object) && sample_read(rdisp_vc(object,bank)+RDISP_VC_BLOCK,&block,8) && block && sample_read(block,f,64) && rdisp_finite(f)) {
            for(unsigned j=0;j<3;j++) p->local[j]=f[j];p->yaw=rfoot_yaw(f);p->ok=1;
            rdisp_xf z;if(zone && rfoot_in_zone(object,bank,zone,&z)) for(unsigned j=0;j<3;j++) p->zone[j]=(float)z.t[j];
            rfoot_anims(object,p);
        }
        float place[16],speed=0;
        if(rfoot_player_place(k,place)) {for(unsigned j=0;j<3;j++) p->player[j]=place[j];p->player_yaw=rfoot_yaw(place);p->player_ok=1;}
        p->ground=(int8_t)rfoot_player_ground(k,&speed);p->lift=rfoot_drawn_lift[k];
    }
    ++rfoot_rows_n;
}
/* ---- arming, the gate's checks, status, rows ---- */
static int rfoot_mode_of(const char *text,size_t length) {
    if(!text) return RFOOT_OFF;
    if(length==4 && !memcmp(text,"move",4)) return RFOOT_MOVE;
    if(length==7 && !memcmp(text,"observe",7)) return RFOOT_OBSERVE;
    if(length==6 && !memcmp(text,"follow",6)) return RFOOT_FOLLOW;
    if(length==5 && !memcmp(text,"cycle",5)) return RFOOT_CYCLE;
    if(length==5 && !memcmp(text,"carry",5)) return RFOOT_CARRY;
    return RFOOT_OFF;
}
static const char *rfoot_mode_name(int mode) {
    return mode==RFOOT_MOVE?"move":mode==RFOOT_FOLLOW?"follow":mode==RFOOT_CARRY?"carry":mode==RFOOT_OBSERVE?"observe":mode==RFOOT_CYCLE?"cycle":"off";
}
/* gate.render_foot(mode): 'move' or 'follow' after gate.render_motion and gate.render_camera, 'observe' after the render RNG split; before
 * the start, afterwards the same value only. Reads no engine memory; the gate's first tick checks the pins (rfoot_check). */
/* Stage 3's question (rdisp_claimed, lockstep_render_display.h): a named figure is this layer's to draw. */
static int rfoot_claims(uint64_t id) {
    if(!id) return 0;
    for(unsigned k=1;k<=PILOT_SLOTS;k++) if((uint64_t)InterlockedCompareExchange64(&rfoot_ids[k],0,0)==id) return 1;
    return 0;
}
static int rfoot_arm(int mode,int started) {
    if(mode!=RFOOT_MOVE && mode!=RFOOT_FOLLOW && mode!=RFOOT_CARRY && mode!=RFOOT_OBSERVE && mode!=RFOOT_CYCLE) return 0;
    if(started) return rfoot_armed && rfoot_mode==mode;
    if((mode!=RFOOT_OBSERVE && (!rdisp_motion_mode || !rdisp_camera_mode)) || rfoot_pins_checked<0) {rfoot_stage="refused";return 0;}
    rfoot_mode=mode;rfoot_armed=1;rfoot_pending=1;rfoot_pivot=0;rfoot_restored=1;rfoot_stage="pending";rfoot_why="-";rfoot_failures=0;   /* the pivot: rfoot_pivot_arm after this */
    memset(rfoot_items,0,sizeof(rfoot_items));memset(rfoot_floor_room,0,sizeof(rfoot_floor_room));rdisp_walk_on=mode!=RFOOT_OBSERVE;
    if(mode!=RFOOT_OBSERVE) rdisp_claimed=rfoot_claims;
    InterlockedExchange(&rfoot_active,0);return 1;
}
/* gate.foot_figure_pivot(mode): 'on' after gate.render_foot in 'follow', 'carry' or 'cycle' (above, "The pivot"); before the
 * start, afterwards the same value only. */
static int rfoot_pivot_arm(int on,int started) {
    if(!on) return 0;
    if(started) return rfoot_pivot;
    if(!rfoot_armed || (!rfoot_follows(rfoot_mode) && rfoot_mode!=RFOOT_CYCLE)) return 0;
    rfoot_pivot=1;rfoot_pivot_frames=rfoot_pivot_held=0;rfoot_pivot_turn_max=0;return 1;
}
/* gate.render_foot_rows(): the per-frame trace, after gate.render_foot. */
static int rfoot_rows_arm(int started) {
    if(!rfoot_armed) return 0;
    if(started) return rfoot_rows_on;
    if(!rfoot_ring) {rfoot_ring=VirtualAlloc(NULL,sizeof(rfoot_row)*RFOOT_ROWS,MEM_COMMIT|MEM_RESERVE,PAGE_READWRITE);SESSION_BUFFER(rfoot_ring);}
    if(!rfoot_ring) return 0;
    rfoot_rows_on=1;return 1;
}
/* gate.render_foot_figure(slot, id): that slot's stand-in figure (0: none). */
static int rfoot_figure(unsigned slot,uint64_t id) {
    if(!rfoot_armed || slot<1 || slot>PILOT_SLOTS) return 0;
    InterlockedExchange64(&rfoot_ids[slot],(LONG64)id);return 1;
}
static int rfoot_check(void) {
    if(!rfoot_armed) return 1;
    if(rfoot_pending) {
        rfoot_pending=0;
        if(!image || !rdisp_pins() || !rfoot_pins()) return rfoot_fail("pins");
        rfoot_t0=rf_qpc();rfoot_stage="armed";InterlockedExchange(&rfoot_active,1);
    }
    return !InterlockedCompareExchange64(&rfoot_failures,0,0);
}
static void rfoot_restore(void) {
    InterlockedExchange(&rfoot_active,0);rfoot_pending=0;rdisp_walk_on=0;
    if(!rfoot_armed) return;
    for(unsigned i=0;i<200 && rfoot_open && GetCurrentThreadId()!=rfoot_open_thread;i++) Sleep(1);
    rfoot_restored=!rfoot_open && !rfoot_swap_count;
    if(strcmp(rfoot_stage,"failed")) rfoot_stage="stopped";
}
static int rfoot_status(char *out,size_t capacity) {
    unsigned named=0,live=0;
    for(unsigned k=1;k<=PILOT_SLOTS;k++) {named+=rfoot_ids[k]!=0;live+=rfoot_items[k].valid;}
    int n=snprintf(out,capacity,
        "mode=%s armed=%d active=%ld stage=%s why=%s named=%u live=%u samples=%llu sampled=%llu dead=%llu not_npc=%llu no_block=%llu first=%llu "
        "moved=%llu still=%llu snaps=%llu reparented=%llu frames=%llu swapped=%llu restores=%llu stale=%llu disp_m=%.4g foreign=%llu nested=%llu "
        "failures=%lld restored=%d rows=%llu/%lld anim=%llu/%llu walk=%d/%llu/%llu follow=%llu/%llu/%llu/%llu jump=%llu/%llu/%llu/%llu/%llu/%.0f/%llu across=%llu carry=%llu/%.0f parts=%llu/%.0f/%llu/%llu pivot=%s/%llu/%llu/%.0f",
        rfoot_mode_name(rfoot_mode),rfoot_armed,rfoot_active,rfoot_stage,rfoot_why,named,live,(unsigned long long)rfoot_samples,
        (unsigned long long)rfoot_sampled,(unsigned long long)rfoot_dead,(unsigned long long)rfoot_not_npc,(unsigned long long)rfoot_no_block,
        (unsigned long long)rfoot_first,(unsigned long long)rfoot_moved,(unsigned long long)rfoot_still,(unsigned long long)rfoot_snaps,
        (unsigned long long)rfoot_reparented,(unsigned long long)rfoot_frames,(unsigned long long)rfoot_swapped,(unsigned long long)rfoot_restores,
        (unsigned long long)rfoot_stale,rfoot_disp_max,(unsigned long long)rfoot_foreign,(unsigned long long)rfoot_nested,(long long)rfoot_failures,
        rfoot_restored,(unsigned long long)rfoot_rows_n,(long long)rfoot_row_seq,(unsigned long long)rfoot_anim_reads,(unsigned long long)rfoot_anim_fail,
        rdisp_walk_on,(unsigned long long)rdisp_walk_frames,(unsigned long long)rdisp_walk_steps,(unsigned long long)rfoot_places,
        (unsigned long long)rfoot_place_other_room,(unsigned long long)rfoot_place_snaps,(unsigned long long)rfoot_followed,
        (unsigned long long)rfoot_floors,(unsigned long long)rfoot_airborne,(unsigned long long)rfoot_no_floor,(unsigned long long)rfoot_lift_wild,
        (unsigned long long)rfoot_lifted,rfoot_lift_max*1000.0,(unsigned long long)rfoot_landings,(unsigned long long)rfoot_place_across,
        (unsigned long long)rfoot_carried,rfoot_carry_max*1000.0,(unsigned long long)rfoot_part_fixed,rfoot_part_max*1000.0,(unsigned long long)rfoot_part_tries,
        (unsigned long long)rfoot_part_far,rfoot_pivot?"on":"off",(unsigned long long)rfoot_pivot_frames,(unsigned long long)rfoot_pivot_held,
        rfoot_pivot_turn_max*1000.0);
    return n>0 && (size_t)n<capacity?n:0;
}
/* Row seq (or the oldest still kept) as text; *next = the cursor after it; 0 when there is none yet. Units: mm, mrad,
 * elapsed in 0.1 ms; p<slot>=id:drawn (1 moved, 2 followed):local x,y,z:yaw:zone x,y,z:player x,y,z:yaw|-:anims (motion/elapsed,
 * * current), then j<slot>=lift drawn:ground (1 on the ground, 0 in the air) when that player's FPC is found. */
static int rfoot_row_text(uint64_t seq,char *out,size_t capacity,uint64_t *next) {
    const uint64_t total=(uint64_t)InterlockedCompareExchange64(&rfoot_row_seq,0,0);
    if(!rfoot_ring || seq>=total) return 0;
    if(total-seq>RFOOT_ROWS) seq=total-RFOOT_ROWS;
    const rfoot_row *r=&rfoot_ring[seq%RFOOT_ROWS];
    if(r->seq!=seq) return 0;   /* being written */
    int n=snprintf(out,capacity,"seq=%llu tick=%llu kind=%s us=%lld pus=%lld m=%s s=%.4f sc=%.4f walk=%d cam=%s%.0f,%.0f,%.0f,%.0f,%.0f,%.0f",
        (unsigned long long)r->seq,(unsigned long long)r->tick,r->kind==2?"mid":r->kind?"render":"step",(long long)r->us,(long long)r->present_us,rfoot_mode_name(r->mode),
        r->s_world,r->s_camera,r->walking,
        r->cam_ok?"":"-",r->cam[0]*1000.0f,r->cam[1]*1000.0f,r->cam[2]*1000.0f,r->fwd[0]*1000.0f,r->fwd[1]*1000.0f,r->fwd[2]*1000.0f);
    for(unsigned i=0;i<r->people && n>0 && (size_t)n<capacity;i++) {
        const rfoot_person_row *p=&r->p[i];
        n+=snprintf(out+n,capacity-(size_t)n," p%u=%06x:%d:",r->slot[i],p->id,p->drawn);
        if(n>0 && (size_t)n<capacity) n+=p->ok?snprintf(out+n,capacity-(size_t)n,"%.0f,%.0f,%.0f:%.0f:%.0f,%.0f,%.0f:",p->local[0]*1000.0f,p->local[1]*1000.0f,
            p->local[2]*1000.0f,p->yaw*1000.0f,p->zone[0]*1000.0f,p->zone[1]*1000.0f,p->zone[2]*1000.0f):snprintf(out+n,capacity-(size_t)n,"-:-:-:");
        if(n>0 && (size_t)n<capacity) n+=p->player_ok?snprintf(out+n,capacity-(size_t)n,"%.0f,%.0f,%.0f:%.0f:",p->player[0]*1000.0f,p->player[1]*1000.0f,
            p->player[2]*1000.0f,p->player_yaw*1000.0f):snprintf(out+n,capacity-(size_t)n,"-:-:");
        for(unsigned a=0;a<p->anims && n>0 && (size_t)n<capacity;a++)
            n+=snprintf(out+n,capacity-(size_t)n,"%s%04x/%.0f",a?",":"",p->motion[a],p->elapsed[a]*10000.0f);
        if(n>0 && (size_t)n<capacity && p->current<p->anims) n+=snprintf(out+n,capacity-(size_t)n,"*%u",p->current);
        if(n>0 && (size_t)n<capacity && p->ground>=0) n+=snprintf(out+n,capacity-(size_t)n," j%u=%.0f:%d",r->slot[i],p->lift*1000.0f,p->ground);
    }
    *next=seq+1;
    return n>0 && (size_t)n<capacity?n:0;
}
