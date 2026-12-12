/* Determinism fix, DEFAULT OFF: the engine-parameter refresh of a ship is
 * rescheduled from a keyed stream (native_gate_engine_refresh_rng = true, needs
 * native_gate_world_identities).
 *
 * A ship's flight model does not read its engines continuously: the flight
 * parameter slots of its pathing agent (agent + i*0x1a0: +0x24 max speed,
 * +0x191 boost, +0x192 travel = the engine's +0x340, +0x198 travel speed) are
 * refreshed by 0xea1e80. NavigationController::OnUpdateEngineParameters
 * 0xea1d70 (the UpdateEngineParametersEvent listener) refreshes the written
 * slot and posts the next UpdateEngineParametersEvent to the ship at
 * now + 8.0 + Random::FloatRange(TLS+0x318, 2.0) (call 0xea1e3b): the delay
 * comes from the calling thread's word, which earlier consumers on that thread
 * (presentation, camera-dependent effects) leave per client. cam-B17/B18:
 * 78855's travel drive engaged at tick 421 on both clients (TravelModeStarted,
 * same time), its flight model took the travel flag and speed at the next
 * refresh, 574 on client 1 and 598 on client 2; 896ff left travel at 576 on
 * client 1 only.
 *
 * With this, the call at 0xea1e3b goes through a trampoline on a private page
 * (mov r8, rsi: the ship, which the listener holds in rsi from 0xea1e14; then
 * jmp) to erng_draw: in admitted frames the draw runs on a private state
 * seeded from (tick, ship portable key) instead of the thread's word, which is
 * left untouched. A ship without a portable key (cam-L1: 63 of 36188 draws,
 * equal on both clients) draws from (tick, its class vtable) instead, the
 * same for every such ship of that class in that tick (counted fallback=); a
 * ship whose vtable is not in the image, or a frame before the session's
 * snapshot load, draws natively (counted).
 * The load itself (boot phase 2) is keyed too (rk10, 25 Nov, a continue of the
 * periodic save c3-t18300): a save holds each ship's next refresh as a due event,
 * and one due at the save's own game time (wingman 0x33617, 1225.932) is
 * delivered in X4's boot event passes, before the first admitted frame, where
 * the draw took the thread's word: the next refresh came at tick 249 on client 1
 * and 286 on client 2, every later one apart as well, and the wingman's flight
 * model took its leader's travel flag a refresh apart (the census's lone motion
 * difference at 3600, healed or not later). Those passes run at the frozen load
 * time with the saved identities already imported, the same on every client, so
 * the draw is seeded from (tick 0, the ship's key) in a stream of its own
 * (ERNG_LOAD_STREAM; the class fallback likewise), counted load=.
 * Pins: the listener in two blocks around its refresh
 * call 0xea1d9a (the motion watch may route that one) with our displacement
 * read as the original, and Random::FloatRange 0x14ddc90. Written by CAS at
 * arm (before the first admitted frame), re-checked every gate tick (stop
 * reason 136), restored at stop.
 *
 * The chain's first event (desync-8, 12 Dec): NavigationController's attach 0xea8cf0 (a controller binds to a ship: the
 * load's vfunc54, SetOwner vfunc35, PlayerController vfunc35 when a player takes its ship) posts the first one at
 * now + 8.0 + Random::FloatRange(TLS+0x318, 2.0) (call 0xea90dc; the ship in r12 = [controller+0x28] from 0xea90ab), from
 * the thread's word as well: the 28 Nov Linux finding's Windows twin. A continue of the live test rig (L4a round 2, three
 * clients) split at step 1 on slot 1's ship, the host's own player's: the host's controller of that ship had its first
 * refresh due at 34.13 s, the joiners' at 35.31 s (NAV_CADENCE_ROW params_due). The attach draw takes the same keyed
 * stream (erng_run) through a second trampoline (mov r8, r12), and outside an admitted frame or the snapshot's load (a
 * session's boot before them: a player's take of its ship around the load) from (0, ship key) in a stream of its own
 * (ERNG_ATTACH_STREAM): every client's attach of a ship draws the same delay wherever its frame is. Optional: a site whose
 * bytes are not as pinned is left native (attach=pins in the status) and the listener's site still arms. Counted attach=. */
/* ERNG_OWN_PLATFORM (linux/gate_engine_rng.h): the domain, the counters and the status are shared; the draw site,
 * the keyed draw's form, the pins, the page and the patch are the platform's own. */
#define ERNG_DOMAIN 0x454e47524546524eULL /* "ENGREFRN" */
#ifndef ERNG_OWN_PLATFORM
#define ERNG_SITE 0xea1e3bu  /* call Random::FloatRange in OnUpdateEngineParameters */
#define ERNG_DRAW 0x14ddc90u /* Random::FloatRange(uint64_t *word, float range) */
#endif
#define ERNG_STOP_REASON 136u /* 135 is the shape order module's */
#ifndef ERNG_OWN_PLATFORM
typedef float (*erng_draw_fn)(uint64_t *,float);
#endif
static int erng_installed,erng_restored,erng_done;
static unsigned char *erng_page;
static uint64_t erng_keyed,erng_native,erng_unmapped,erng_fallback,erng_load;
static volatile LONG64 erng_failures;
static const char *erng_stage="idle";
#define ERNG_LOAD_STREAM 2u   /* the snapshot load's draws: (0, key, 2, 0, class); the fallback (0, 0, vtable, 3, none) */
#define ERNG_ATTACH_STREAM 4u /* the attach's draws outside an admitted frame or the snapshot load (a session's boot) */
#ifndef ERNG_OWN_PLATFORM
#define ERNG_ATTACH_SITE 0xea90dcu  /* call Random::FloatRange in NavigationController attach 0xea8cf0 */
#define ERNG_ATTACH_TRAMPOLINE 0x40u /* its trampoline's offset on the page */
#endif
static int erng_attach_installed,erng_attach_done;static const char *erng_attach_stage="off";
static uint64_t erng_attach_keyed;
/* The frame a keyed draw belongs to (both platforms): an admitted frame, *tick its tick and *stream 0, or the session
 * snapshot's load (boot phase 2: X4's boot event passes at the frozen load time), *tick 0 and *stream ERNG_LOAD_STREAM
 * (counted load=); 0 for any other frame (the thread's word). */
static int erng_frame(uint64_t *tick,uint64_t *stream) {
    if(stats.active && boot_phase==3) {*tick=stats.issued;*stream=0;return 1;}
    if(stats.active && boot_mode && boot_phase==2) {*tick=0;*stream=ERNG_LOAD_STREAM;++erng_load;return 1;}
    return 0;
}
#ifndef ERNG_OWN_PLATFORM
static int32_t erng_rel(const void *target) {return (int32_t)((intptr_t)target-(intptr_t)(X4P(ERNG_SITE)+5));}
/* The keyed draw (testable with any draw function). */
static float erng_run(erng_draw_fn draw,uint64_t *word,float range,const void *ship) {
    uint64_t tick=0,stream=0;
    if(!erng_frame(&tick,&stream)) {++erng_native;return draw(word,range);}
    uint64_t runtime=0,key=0;unsigned klass=WORLD_KEY_NONE;
    if(ship && read_local((const unsigned char*)ship+8,&runtime,8) && runtime) key=world_identity_key(runtime,&klass);
    if(!key) {
        void *vt=NULL;uintptr_t base=(uintptr_t)image;
        if(ship && read_local(ship,&vt,8) && (uintptr_t)vt>=base && (uintptr_t)vt<X4B(base,0x6fa9000)) {
            uint64_t state=lockstep_seed(ERNG_DOMAIN,tick,0,(uint64_t)(X4RB(base,(uintptr_t)vt)),1+stream,WORLD_KEY_NONE);++erng_fallback;
            return draw(&state,range);
        }
        ++erng_unmapped;return draw(word,range);
    }
    uint64_t state=lockstep_seed(ERNG_DOMAIN,tick,key,stream,0,klass);++erng_keyed;
    return draw(&state,range);
}
static float erng_draw(uint64_t *word,float range,void *ship) {
    return erng_run((erng_draw_fn)(void *)(X4P(ERNG_DRAW)),word,range,ship);
}
/* The attach's draw: the listener's rule in a frame it keys; in a session's boot before them (boot mode, phases 0 and 1) from
 * (0, ship key) in ERNG_ATTACH_STREAM (the class fallback likewise); else (no session) the thread's word. */
static float erng_attach_run(erng_draw_fn draw,uint64_t *word,float range,const void *ship) {
    ++erng_attach_keyed;
    if(!(stats.active && boot_mode && boot_phase<2)) return erng_run(draw,word,range,ship);   /* erng_run's frames, or none */
    uint64_t runtime=0,key=0;unsigned klass=WORLD_KEY_NONE;
    if(ship && read_local((const unsigned char*)ship+8,&runtime,8) && runtime) key=world_identity_key(runtime,&klass);
    if(!key) {
        void *vt=NULL;uintptr_t base=(uintptr_t)image;
        if(ship && read_local(ship,&vt,8) && (uintptr_t)vt>=base && (uintptr_t)vt<X4B(base,0x6fa9000)) {
            uint64_t state=lockstep_seed(ERNG_DOMAIN,0,0,(uint64_t)(X4RB(base,(uintptr_t)vt)),1+ERNG_ATTACH_STREAM,WORLD_KEY_NONE);++erng_fallback;
            return draw(&state,range);
        }
        ++erng_unmapped;return draw(word,range);
    }
    uint64_t state=lockstep_seed(ERNG_DOMAIN,0,key,ERNG_ATTACH_STREAM,0,klass);++erng_keyed;
    return draw(&state,range);
}
static float erng_attach_draw(uint64_t *word,float range,void *ship) {
    return erng_attach_run((erng_draw_fn)(void *)(X4P(ERNG_DRAW)),word,range,ship);
}
/* mov r8, rsi; jmp [rip]; abs64 erng_draw */
static void erng_write_trampoline(unsigned char *p) {
    static const unsigned char code[9]={0x4c,0x8b,0xc6,0xff,0x25,0,0,0,0};void *t=(void*)erng_draw;
    memcpy(p,code,9);memcpy(p+9,&t,8);
}
static int erng_trampoline_ok(const unsigned char *p) {
    unsigned char want[17];erng_write_trampoline(want);return p && !memcmp(p,want,17);
}
/* mov r8, r12; jmp [rip]; abs64 erng_attach_draw */
static void erng_write_attach_trampoline(unsigned char *p) {
    static const unsigned char code[9]={0x4d,0x8b,0xc4,0xff,0x25,0,0,0,0};void *t=(void*)erng_attach_draw;
    memcpy(p,code,9);memcpy(p+9,&t,8);
}
static int erng_attach_trampoline_ok(const unsigned char *p) {
    unsigned char want[17];erng_write_attach_trampoline(want);return p && !memcmp(p,want,17);
}
static int32_t erng_attach_rel(const void *target) {return (int32_t)((intptr_t)target-(intptr_t)(X4P(ERNG_ATTACH_SITE)+5));}
/* 0 original, 1 ours, -1 anything else. */
static int erng_attach_state(void) {
    unsigned char now[5];if(!read_local(X4P(ERNG_ATTACH_SITE),now,5) || now[0]!=0xe8) return -1;
    int32_t d;memcpy(&d,now+1,4);
    if(d==erng_attach_rel(X4P(ERNG_DRAW))) return 0;
    if(erng_page && d==erng_attach_rel(erng_page+ERNG_ATTACH_TRAMPOLINE)) return 1;
    return -1;
}
/* What the trampoline relies on, instruction by instruction (no rip-relative byte: the same on both builds): r12 = the
 * controller's ship (0xea90ab mov r12,[rdi+0x28]), kept to the call (only a TLS init call between: r12 is callee-saved), rcx
 * = the thread word (0xea90cc mov ecx,0x318; add rcx,r15), and after the call the game time (0xea90e1 mov eax,0x300). */
static int erng_attach_pins(void) {
    return erng_attach_state()>=0 && !memcmp(X4P(0xea90ab),"\x4c\x8b\x67\x28",4) &&
           !memcmp(X4P(0xea90cc),"\xb9\x18\x03\x00\x00\x49\x03\xcf",8) && !memcmp(X4P(0xea90e1),"\xb8\x00\x03\x00\x00",5);
}
static int erng_attach_cas(int32_t expected,int32_t value) {
    unsigned char e[4],v[4];memcpy(e,&expected,4);memcpy(v,&value,4);return view_cas_bytes(ERNG_ATTACH_SITE+1,e,v,4);
}
/* With the listener's site, on its page (optional: refused, the attach stays native). */
static int erng_attach_arm(void) {
    if(!erng_page) {erng_attach_stage="page";return 0;}
    if(!erng_attach_pins() || erng_attach_state()!=0) {erng_attach_stage="pins";return 0;}
    DWORD old,ignored;if(!VirtualProtect(erng_page,0x1000,PAGE_READWRITE,&old)) {erng_attach_stage="page";return 0;}
    erng_write_attach_trampoline(erng_page+ERNG_ATTACH_TRAMPOLINE);
    if(!VirtualProtect(erng_page,0x1000,PAGE_EXECUTE_READ,&ignored)) {erng_attach_stage="page";return 0;}
    FlushInstructionCache(GetCurrentProcess(),erng_page,0x1000);
    if(!erng_attach_cas(erng_attach_rel(X4P(ERNG_DRAW)),erng_attach_rel(erng_page+ERNG_ATTACH_TRAMPOLINE))) {erng_attach_stage="cas";return 0;}
    erng_attach_done=1;erng_attach_installed=1;erng_attach_stage="armed";return 1;
}
static int erng_attach_owned(void) {
    return !erng_attach_done || (erng_attach_state()==1 && erng_attach_trampoline_ok(erng_page+ERNG_ATTACH_TRAMPOLINE));
}
/* 0 original, 1 ours, -1 anything else. */
static int erng_state(void) {
    unsigned char now[5];if(!read_local(X4P(ERNG_SITE),now,5) || now[0]!=0xe8) return -1;
    int32_t d;memcpy(&d,now+1,4);
    if(d==erng_rel(X4P(ERNG_DRAW))) return 0;
    if(erng_page && d==erng_rel(erng_page)) return 1;
    return -1;
}
static int erng_pins(void) {
    static unsigned char copy[0xd9];
    if(erng_state()<0 || !hash_ok(X4P(0xea1d70),0x2a,"972959c3540466f2dce7bd97d07c4cfa3e74047b237c8a6b098d406062e1ade6") ||
       !read_local(X4P(0xea1d9f),copy,0xd9)) return 0;
    int32_t d=erng_rel(X4P(ERNG_DRAW));memcpy(copy+(ERNG_SITE-0xea1d9fu)+1,&d,4);
    return hash_ok(copy,0xd9,"8a7377b01030ca412452d976698b4fa071b41c8a2e7af5598e025a6bbb917f76") &&
           hash_ok(X4P(ERNG_DRAW),0x78,"584854a7bdbf956043c7756157888674152bd0ffc0a307c00f29537332e8780e");
}
static unsigned char *erng_alloc_page(void) {
    uintptr_t at=(uintptr_t)(X4P(ERNG_SITE))&~(uintptr_t)65535;
    for(uintptr_t distance=65536;distance<0x70000000;distance+=65536)
        for(int sign=-1;sign<=1;sign+=2) {
            uintptr_t candidate=sign<0?at-distance:at+distance;
            unsigned char *p=VirtualAlloc((void*)candidate,0x1000,MEM_RESERVE|MEM_COMMIT,PAGE_READWRITE);
            if(!p) continue;
            intptr_t d=(intptr_t)p-(intptr_t)(X4P(ERNG_SITE)+5);
            if(d>INT32_MIN+0x1000 && d<INT32_MAX-0x1000) return p;
            VirtualFree(p,0,MEM_RELEASE);
        }
    return NULL;
}
static int erng_cas(int32_t expected,int32_t value) {
    unsigned char e[4],v[4];memcpy(e,&expected,4);memcpy(v,&value,4);return view_cas_bytes(ERNG_SITE+1,e,v,4);
}
/* Before the first admitted frame, on the MoveWorker; needs the world identities. */
static int erng_arm(void) {
    if(erng_installed) return stats.active!=0;
    if(!stats.active || !boot_mode || boot_phase || stats.issued || GetCurrentThreadId()!=ui_thread) return 0;
    if(!world_identity_installed) {erng_stage="needs";return 0;}
    if(!erng_pins() || erng_state()!=0) {erng_stage="pins";return 0;}
    if(!erng_page) erng_page=erng_alloc_page();
    if(!erng_page) {erng_stage="page";return 0;}
    DWORD old,ignored;if(!VirtualProtect(erng_page,0x1000,PAGE_READWRITE,&old)) {erng_stage="page";return 0;}
    erng_write_trampoline(erng_page);
    if(!VirtualProtect(erng_page,0x1000,PAGE_EXECUTE_READ,&ignored)) {erng_stage="page";return 0;}
    FlushInstructionCache(GetCurrentProcess(),erng_page,0x1000);
    erng_keyed=erng_native=erng_unmapped=erng_fallback=erng_load=0;erng_failures=0;erng_restored=0;
    if(!erng_cas(erng_rel(X4P(ERNG_DRAW)),erng_rel(erng_page))) {erng_stage="cas";return 0;}
    erng_done=1;erng_installed=1;erng_stage="armed";
    erng_attach_keyed=0;(void)erng_attach_arm();
    return 1;
}
static int erng_owned(void) {return (!erng_done || (erng_state()==1 && erng_trampoline_ok(erng_page))) && erng_attach_owned();}
/* Main-thread tick check; any failure stops the gate with reason 136. */
static int erng_check(void) {
    if(InterlockedCompareExchange64(&erng_failures,0,0)) return 0;
    const char *why=!erng_owned()?"site_changed":!erng_pins()?"block_changed":erng_attach_done && !erng_attach_pins()?"attach_changed":NULL;
    if(why) {erng_stage=why;InterlockedIncrement64(&erng_failures);return 0;}
    return 1;
}
static void erng_restore(void) {
    if(erng_attach_done && erng_attach_state()==1 &&
       erng_attach_cas(erng_attach_rel(erng_page+ERNG_ATTACH_TRAMPOLINE),erng_attach_rel(X4P(ERNG_DRAW)))) {erng_attach_done=0;erng_attach_installed=0;}
    if(!erng_installed) return;
    if(erng_done && erng_state()==1 && erng_cas(erng_rel(erng_page),erng_rel(X4P(ERNG_DRAW)))) erng_done=0;
    if(!erng_done) {erng_installed=0;erng_restored=1;}
}
#endif
static int erng_status(char *out,size_t capacity) {
    int n=snprintf(out,capacity,"installed=%d frame=%llu keyed=%llu native=%llu unmapped=%llu fallback=%llu restored=%d stage=%s failures=%lld load=%llu",
        erng_installed,(unsigned long long)stats.issued,(unsigned long long)erng_keyed,(unsigned long long)erng_native,
        (unsigned long long)erng_unmapped,(unsigned long long)erng_fallback,erng_restored,erng_stage,(long long)erng_failures,
        (unsigned long long)erng_load);
    if(n>0 && (size_t)n<capacity) n+=snprintf(out+n,capacity-(size_t)n," attach=%d/%s/%llu",erng_attach_installed,erng_attach_stage,
                                              (unsigned long long)erng_attach_keyed);
    return n>0 && (size_t)n<capacity?n:0;
}
