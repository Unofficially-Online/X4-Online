/* The damage ring (log-1, 12 Dec 2026; native_gate_damage_ring = true, ON BY DEFAULT in sessions; observe only).
 *
 * Why: desync-9 (the owner's game 4, 0.26.5.5): one ShipSmall's hull came out different on one PC after 17 ticks of engine
 * exhaust damage (an AreaDamageSensor's handler 0x87c380 -> ApplyDamage 0x51f7f0 -> the hull store 0x51d570); the census
 * showed it 1650 steps later as a hash, and no PC kept the inputs. With this ring every PC keeps its last hull and shield
 * changes and, for the area damage path, the inputs of the amount, and writes them beside its log only when a desync is
 * reported (the probe's desync record: x4lan-damage-ring.txt), so the next split in a real game names the input.
 *
 * How: every call of Destructible::ApplyDamage 0x51f7f0 (victim, source, kind, time, &hull_hit, &shield_hit) goes through
 * its CALL SITE (the 13 sites of the 9.00 image, the same 13 on the hotfix through the build map), not its entry: each
 * site's rel32 is pointed at one stub on a page near the image (jmp [rip] -> dring_entry). dring_entry keeps the caller's
 * r15, xmm6 and xmm7 (the area damage handler's sensor and its two computed factors at 0x87cd20, as health_watch's exec mode
 * reads them), passes the six arguments unchanged and calls dring_hook, which reads the victim's hull (+0x280) and shield
 * group value / changed time (+0x290 -> +0x68 / +0x70), calls X4's ApplyDamage ONCE with the same arguments, reads them again
 * and keeps an entry when one of them changed. Nothing is written to the game, nothing native is called but the original
 * once, the reads are guarded copies, no lock is taken and nothing is allocated after the arm (the rings are static). The
 * area path's entries (site 0x87cd20) also keep the sensor's vtable and ID, its owner's (+0x120), the sensor fields health
 * watch reads (+0xa8 .. +0x230: radius, falloff, duration, amounts), xmm6 / xmm7 and the thread's game time now and before
 * (TLS +0x300 / +0x328), into a second ring of their own so that a fight's hits do not push them out.
 *
 * Entries go in from any thread (the MoveWorker's, the UI's): a slot is claimed by an interlocked counter (ring order =
 * claim order), its seq word is 0 while it is written and the claim number + 1 once complete (a dump skips a slot whose seq
 * moved while it copied it). DRING_ENTRIES / DRING_AREAS entries, the oldest overwritten.
 *
 * Pins: each site is `call ApplyDamage` (e8 + rel32 reaching X4P(0x51f7f0)) in the running image, or the whole ring stays
 * off with stage=pins (fail closed, a status row says so); installed with every other thread suspended and none inside a
 * site's bytes; the pins of other modules read X4's bytes (dring_overlaps / dring_unpatch_copy in the gate's view); a site
 * someone else changes is counted (stage=site_changed), never a stop (nothing simulated depends on the ring); X4's calls
 * back at the gate's stop. Dump: dring_dump (UI thread, at the first desync; and gate.damage_ring_dump()).
 *
 * The kill ring (desync-13, 12 Dec 2026): the owner's round 3 (g7-307) parted when one PC alone delivered a KillEvent to an
 * XS craft (Destructible slot 8: wreck drift, death explosion, two body IDs) with no hull row, no shot and no row that named
 * who killed it: U::Component::Kill 0x3e51b0 (vfunc 681 of 119 classes: victim, reason, killer, time) only posts the event
 * deferred, so the dispatch's stack shows the event queue, not the decision. Its ENTRY is hooked here (its first instruction
 * `mov [rsp+8],rbx`, 5 bytes, pinned, moved to a trampoline on the same page; a jmp at the entry to a stub -> dring_kill_hook)
 * and every call keeps one row: tick, thread, victim (runtime ID, key, class vtable, hull bits), reason, killer (ID, class),
 * the time argument, the thread's game time and the caller's return address plus the in-image frames of the stack (the
 * decision: damage, mass traffic 0x8be450, a script, a dock's store listener, the gate's own suit kills). Both PCs' K rows of
 * the split step name the caller that ran on one PC only. Same pins, view, freeze, check and restore as the sites. */
#define DRING_NATIVE 0x51f7f0u      /* U::Destructible::ApplyDamage */
#define DRING_SITES 13u
#define DRING_ENTRIES 4096u         /* power of two: every kind's hull/shield change (~270 bytes a row dumped) */
#define DRING_AREAS 1024u           /* power of two: the area damage path's entries with their inputs (~560 bytes a row) */
#define DRING_FILE_MAX (2u<<20)     /* the dump stays under the desync report's per-file budget (report.DESYNC_FILE_MAX) */
#define DRING_FIELDS 16u
#define DRING_PAGE 0x1000u
#define KRING_NATIVE 0x3e51b0u      /* U::Component::Kill (9.00; the hotfix through the build map) */
#define KRING_HEAD 5u               /* mov [rsp+8],rbx: moved to the trampoline as it is (no rip-relative operand) */
#define KRING_ENTRIES 512u          /* power of two (~260 bytes a row dumped) */
#define KRING_FRAMES 6u
#define KRING_STUB 0x40u            /* page offsets: the entry's jmp lands at +0x40 (jmp [rip] -> dring_kill_hook) */
#define KRING_TRAMPOLINE 0x60u      /* X4's first instruction, then jmp [rip] -> the entry + 5 */
#define DRING_POINTS (DRING_SITES+1u)   /* the 13 call sites and Kill's entry */
static const unsigned char kring_head[KRING_HEAD]={0x48,0x89,0x5c,0x24,0x08};
enum {DRING_DEFENSIBLE=1,DRING_DESTRUCTIBLE,DRING_COLLISION,DRING_ATTACK,DRING_APPLY2,DRING_AREA,DRING_HIT,DRING_FIELD,DRING_KINDS};
static const char *const dring_kind_names[DRING_KINDS]={"?","defensible","destructible","collision","attack","apply2","area","hit","field"};
/* The callers (9.00 RVAs): Defensible slots 943 (two) and 944, Destructible slot 30, Destructible slot 539 (the collision
 * event's damage), 0x5209c0 (the script's apply_attackstrength), 0x520cc0, the AreaDamageSensor handler 0x87c380, ApplyHit
 * 0xd528f0 (bullets), FixedDamageSource 0xee1a50 (region damage fields). */
static const struct {uint32_t site;uint8_t kind;} dring_sites[DRING_SITES]={
    {0x4f5f89u,DRING_DEFENSIBLE},{0x4f6092u,DRING_DEFENSIBLE},{0x4f6574u,DRING_DEFENSIBLE},{0x517fd3u,DRING_DESTRUCTIBLE},
    {0x519f7cu,DRING_COLLISION},{0x520b51u,DRING_ATTACK},{0x520c50u,DRING_ATTACK},{0x520e29u,DRING_APPLY2},{0x520f3bu,DRING_APPLY2},
    {0x87cd20u,DRING_AREA},{0xd52fd5u,DRING_HIT},{0xd53004u,DRING_HIT},{0xee1f51u,DRING_FIELD}};
static const unsigned dring_area_offsets[DRING_FIELDS]={0xa8,0xc0,0x128,0x138,0x140,0x148,0x150,0x160,0x168,0x170,0x178,0x188,0x190,0x1b0,0x1f8,0x230};
typedef struct {
    volatile LONG64 seq;
    uint64_t tick,victim,kind_arg,time,hull[2],shield[2],changed[2];
    uint32_t source_vt;
    uint32_t site,thread;uint8_t kind,shielded;
} dring_entry;
typedef struct {
    volatile LONG64 seq;
    uint64_t tick,victim,time,hull[2],shield[2],x6,x7,now,prev,sensor_id,owner_id,fields[DRING_FIELDS];
    uint32_t sensor_vt,owner_vt,thread;
} dring_area;
static dring_entry dring_ring[DRING_ENTRIES];
static dring_area dring_areas[DRING_AREAS];
static volatile LONG64 dring_claimed,dring_area_claimed,dring_calls,dring_unread,dring_kept_kind[DRING_KINDS];
typedef void (*dring_fn)(void *,void *,uint64_t,double,void *,void *);
static dring_fn dring_native;          /* X4's ApplyDamage (tests: a stand-in) */
static unsigned char *dring_page;      /* near the image: the stub (+0) and its target word (+8) */
static unsigned char dring_original[DRING_POINTS][5],dring_patched[DRING_POINTS][5];
static uint32_t dring_point(unsigned i) {return i<DRING_SITES?dring_sites[i].site:KRING_NATIVE;}
typedef struct {
    volatile LONG64 seq;
    uint64_t tick,victim,killer,time,hull,now;
    uint32_t victim_vt,killer_vt,thread,caller,frames[KRING_FRAMES];
    int32_t reason;
} kring_entry;
static kring_entry kring_ring[KRING_ENTRIES];
static volatile LONG64 kring_claimed;
typedef void (*kring_fn)(void *,int,void *,double);
static kring_fn kring_native;          /* tests: X4's Kill stood in (NULL: the trampoline) */
static USHORT (*kring_capture_test)(void **,unsigned);
static const unsigned char *dring_return[DRING_SITES];   /* each site + 5: the return address dring_hook sees */
static volatile LONG dring_any;        /* the sites hold our rel32 (the view's fast test) */
static volatile LONG dring_live;       /* entries are kept */
static int dring_installed,dring_intact,dring_restored;
static unsigned dring_busy;static uint64_t dring_failures,dring_dumps;
static const char *dring_stage="off";
static WCHAR dring_path[MAX_PATH];
static uint64_t *dring_test_tls;       /* tests only: the thread's game time block (NULL: the real one) */
/* ---- The original-byte view (other modules' pins read X4's bytes) ---- */
static int dring_overlaps(const void *source,size_t bytes) {
    if(!*(volatile LONG*)&dring_any || !image || !source || !bytes) return 0;
    const unsigned char *p=source;
    for(unsigned i=0;i<DRING_POINTS;i++) {const unsigned char *at=X4P(dring_point(i));if(p<at+5 && p+bytes>at) return 1;}
    return 0;
}
static void dring_unpatch_copy(const void *source,void *copy,size_t bytes) {
    if(!*(volatile LONG*)&dring_any || !image || !source || !bytes) return;
    const unsigned char *p=source;
    for(unsigned i=0;i<DRING_POINTS;i++) {
        const unsigned char *at=X4P(dring_point(i));
        if(!(p<at+5 && p+bytes>at)) continue;
        const size_t lo=at<p?(size_t)(p-at):0,hi=at+5>p+bytes?(size_t)(p+bytes-at):5;
        unsigned char *c=(unsigned char*)copy+(at+lo-p);
        if(!memcmp(c,dring_patched[i]+lo,hi-lo)) memcpy(c,dring_original[i]+lo,hi-lo);
    }
}
/* ---- The capture ---- */
static int dring_read(const void *source,void *dest,size_t bytes) {
    if(sample_read(source,dest,bytes)) return 1;
    memset(dest,0,bytes);InterlockedIncrement64(&dring_unread);return 0;
}
static const unsigned char *dring_tls(void) {
    if(dring_test_tls) return (const unsigned char*)dring_test_tls;
    void **slots=*(void***)((unsigned char*)NtCurrentTeb()+0x58);void *block=NULL;
    if(!slots || !sample_read(slots,&block,8)) return NULL;
    return block;
}
static unsigned dring_site_of(const unsigned char *ret) {
    for(unsigned i=0;i<DRING_SITES;i++) if(dring_return[i]==ret) return i+1;
    return 0;
}
/* hull, shield value, shield changed time (bits); shielded: a shield group is there */
static void dring_health(const unsigned char *victim,uint64_t *hull,uint64_t *shield,uint64_t *changed,uint8_t *shielded) {
    const unsigned char *group=NULL;
    dring_read(victim+0x280,hull,8);
    if(sample_read(victim+0x290,&group,8) && group) {*shielded=1;dring_read(group+0x68,shield,8);dring_read(group+0x70,changed,8);}
    else {*shielded=0;*shield=*changed=0;}
}
static uint32_t dring_rva(uintptr_t vt) {return vt>=(uintptr_t)image && vt<(uintptr_t)(X4P(0x6fa9000))?(uint32_t)(X4R(vt)):0xffffffffu;}
static void dring_object(const unsigned char *o,uint32_t *vt,uint64_t *id) {
    uintptr_t v=0;*vt=0;*id=0;
    if(!o) return;
    if(dring_read(o,&v,8)) *vt=v?dring_rva(v):0;
    dring_read(o+8,id,8);
}
/* regs: the caller's r15, xmm6 (low 8 bytes), xmm7 (low 8 bytes), as dring_entry kept them; ret: the site + 5. */
static void dring_hook(void *victim,void *source,uint64_t kind,double time,void *hull_hit,void *shield_hit,const uint64_t *regs,
                       const unsigned char *ret) {
    if(!InterlockedCompareExchange(&dring_live,0,0) || !victim) {dring_native(victim,source,kind,time,hull_hit,shield_hit);return;}
    InterlockedIncrement64(&dring_calls);
    const unsigned site=dring_site_of(ret);const unsigned kind_of=site?dring_sites[site-1].kind:0;
    const unsigned char *v=(const unsigned char*)victim;
    uint64_t hull[2],shield[2],changed[2],tb;uint8_t shielded=0,after_shielded=0;
    dring_health(v,&hull[0],&shield[0],&changed[0],&shielded);
    uint64_t now=0,prev=0;
    if(kind_of==DRING_AREA) {const unsigned char *tls=dring_tls();if(tls) {dring_read(tls+0x300,&now,8);dring_read(tls+0x328,&prev,8);}}
    dring_native(victim,source,kind,time,hull_hit,shield_hit);
    dring_health(v,&hull[1],&shield[1],&changed[1],&after_shielded);
    if(hull[0]==hull[1] && shield[0]==shield[1] && changed[0]==changed[1] && shielded==after_shielded) return;
    uint64_t id=0;dring_read(v+8,&id,8);memcpy(&tb,&time,8);
    const uint32_t thread=GetCurrentThreadId();const uint64_t tick=stats.issued;
    InterlockedIncrement64(&dring_kept_kind[kind_of<DRING_KINDS?kind_of:0]);
    {   const LONG64 n=InterlockedIncrement64(&dring_claimed);dring_entry *e=&dring_ring[(uint64_t)(n-1)&(DRING_ENTRIES-1u)];
        InterlockedExchange64(&e->seq,0);
        e->tick=tick;e->victim=id;e->kind_arg=kind&0xffffffffu;e->time=tb;e->site=site?dring_sites[site-1].site:0;e->thread=thread;
        e->kind=(uint8_t)kind_of;e->shielded=(uint8_t)(shielded|after_shielded<<1);
        uintptr_t svt=0;e->source_vt=source && sample_read(source,&svt,8) && svt?dring_rva(svt):0;
        memcpy(e->hull,hull,16);memcpy(e->shield,shield,16);memcpy(e->changed,changed,16);
        InterlockedExchange64(&e->seq,n);
    }
    if(kind_of!=DRING_AREA || !regs) return;
    {   const LONG64 n=InterlockedIncrement64(&dring_area_claimed);dring_area *a=&dring_areas[(uint64_t)(n-1)&(DRING_AREAS-1u)];
        InterlockedExchange64(&a->seq,0);
        a->tick=tick;a->victim=id;a->time=tb;a->thread=thread;memcpy(a->hull,hull,16);memcpy(a->shield,shield,16);
        a->x6=regs[1];a->x7=regs[2];a->now=now;a->prev=prev;
        const unsigned char *sensor=(const unsigned char*)(uintptr_t)regs[0],*owner=NULL;
        dring_object(sensor,&a->sensor_vt,&a->sensor_id);
        if(sensor) dring_read(sensor+0x120,&owner,8);
        dring_object(owner,&a->owner_vt,&a->owner_id);
        for(unsigned j=0;j<DRING_FIELDS;j++) {if(sensor) dring_read(sensor+dring_area_offsets[j],&a->fields[j],8);else a->fields[j]=0;}
        InterlockedExchange64(&a->seq,n);
    }
}
/* The sites' common entry (the stub's jmp lands here; [rsp] = the site + 5, the 5th and 6th arguments at rsp+0x28/+0x30):
 * a 0x68 frame (rsp 16-aligned at the call), r15/xmm6/xmm7 kept at +0x48/+0x50/+0x58, the stack arguments copied to the
 * call's own slots, &kept and the return address as the 7th and 8th; rcx, rdx, r8 and xmm3 (the four register arguments)
 * untouched. Unwind information (.seh_proc) lets a stack walk or an exception pass through to X4's caller. */
static void *const dring_hook_ref __attribute__((used))=(void*)dring_hook;
__asm__(".text\n.p2align 4\n.def dring_call_entry; .scl 3; .type 32; .endef\n.seh_proc dring_call_entry\ndring_call_entry:\n"
        " subq $0x68,%rsp\n .seh_stackalloc 0x68\n .seh_endprologue\n"
        " movq %r15,0x48(%rsp)\n movsd %xmm6,0x50(%rsp)\n movsd %xmm7,0x58(%rsp)\n"
        " movq 0x90(%rsp),%rax\n movq %rax,0x20(%rsp)\n movq 0x98(%rsp),%rax\n movq %rax,0x28(%rsp)\n"
        " leaq 0x48(%rsp),%rax\n movq %rax,0x30(%rsp)\n movq 0x68(%rsp),%rax\n movq %rax,0x38(%rsp)\n"
        " call *dring_hook_ref(%rip)\n"
        " addq $0x68,%rsp\n ret\n.seh_endproc\n");
extern char dring_call_entry[];
/* Kill's entry (the stub jumps here with X4's caller's return address on the stack): one row, then X4's Kill unchanged. */
static uint32_t kring_rva(const void *p) {
    const uintptr_t a=(uintptr_t)p;return image && a>=(uintptr_t)image && a<(uintptr_t)X4P(0x6fa9000u)?(uint32_t)X4R(a):0u;
}
static __attribute__((noinline)) void dring_kill_hook(void *victim,int reason,void *killer,double time) {
    if(InterlockedCompareExchange(&dring_live,0,0) && victim) {
        const LONG64 n=InterlockedIncrement64(&kring_claimed);kring_entry *k=&kring_ring[(uint64_t)(n-1)&(KRING_ENTRIES-1u)];
        InterlockedExchange64(&k->seq,0);
        k->tick=stats.issued;k->thread=GetCurrentThreadId();k->reason=reason;memcpy(&k->time,&time,8);
        dring_object(victim,&k->victim_vt,&k->victim);dring_object(killer,&k->killer_vt,&k->killer);
        dring_read((const unsigned char*)victim+0x280,&k->hull,8);
        k->now=0;{const unsigned char *tls=dring_tls();if(tls) dring_read(tls+0x300,&k->now,8);}
        k->caller=kring_rva(__builtin_return_address(0));
        void *frames[KRING_FRAMES+8];
        const USHORT got=kring_capture_test?kring_capture_test(frames,KRING_FRAMES+8):RtlCaptureStackBackTrace(0,KRING_FRAMES+8,frames,NULL);
        unsigned kept=0;
        for(unsigned i=0;i<got && kept<KRING_FRAMES;i++) {const uint32_t r=kring_rva(frames[i]);if(r) k->frames[kept++]=r;}
        while(kept<KRING_FRAMES) k->frames[kept++]=0;
        InterlockedExchange64(&k->seq,n);
    }
    (kring_native?kring_native:(kring_fn)(void*)(dring_page+KRING_TRAMPOLINE))(victim,reason,killer,time);
}
/* ---- Install ---- */
static int dring_site_native(unsigned i) {   /* e8 + rel32 reaching ApplyDamage in the running image */
    const unsigned char *at=X4P(dring_sites[i].site);int32_t d;
    if(at[0]!=0xe8) return 0;
    memcpy(&d,at+1,4);return at+5+d==X4P(DRING_NATIVE);
}
static unsigned char *dring_alloc(void) {
    const uintptr_t base=(uintptr_t)(X4P(dring_sites[0].site))&~(uintptr_t)65535;
    for(uintptr_t distance=65536;distance<0x70000000;distance+=65536)
        for(int sign=-1;sign<=1;sign+=2) {
            unsigned char *p=VirtualAlloc((void*)(sign<0?base-distance:base+distance),DRING_PAGE,MEM_RESERVE|MEM_COMMIT,PAGE_READWRITE);
            if(!p) continue;
            int reachable=1;
            for(unsigned i=0;i<DRING_POINTS;i++) {
                const intptr_t d=(intptr_t)p-(intptr_t)(X4P(dring_point(i))+5);
                if(d<=INT32_MIN+0x10000 || d>=INT32_MAX-0x10000) reachable=0;
            }
            if(reachable) return p;
            VirtualFree(p,0,MEM_RELEASE);
        }
    return NULL;
}
/* Every site that holds `from` to `to` (each must hold one of them) with every other thread suspended and none inside a
 * site's bytes 1..4; all or none. */
static int dring_switch(unsigned char from[][5],unsigned char to[][5]) {
    for(unsigned attempt=0;attempt<200;attempt++) {
        if(!pmath_freeze()) return 0;
        int clear=1;
        for(unsigned t=0;t<pmath_frozen_count && clear;t++) {
            CONTEXT c;memset(&c,0,sizeof(c));c.ContextFlags=CONTEXT_CONTROL;
            if(!GetThreadContext(pmath_frozen[t],&c)) {clear=0;break;}
            for(unsigned i=0;i<DRING_POINTS;i++) {const uintptr_t at=(uintptr_t)X4P(dring_point(i));if(c.Rip>at && c.Rip<at+5) clear=0;}
        }
        if(!clear) {pmath_thaw();++dring_busy;Sleep(1);continue;}
        int ok=1;unsigned char moved[DRING_POINTS]={0};
        for(unsigned i=0;i<DRING_POINTS;i++) if(memcmp(X4P(dring_point(i)),from[i],5) && memcmp(X4P(dring_point(i)),to[i],5)) ok=0;
        for(unsigned i=0;ok && i<DRING_POINTS;i++) {
            unsigned char *at=X4P(dring_point(i));DWORD old,ignored;
            if(memcmp(at,from[i],5)) continue;
            moved[i]=1;
            if(!VirtualProtect(at,5,PAGE_EXECUTE_READWRITE,&old)) {ok=0;break;}
            memcpy(at,to[i],5);
            VirtualProtect(at,5,old,&ignored);FlushInstructionCache(GetCurrentProcess(),at,5);
        }
        if(!ok) for(unsigned i=0;i<DRING_POINTS;i++) if(moved[i] && !memcmp(X4P(dring_point(i)),to[i],5)) {   /* back: all or none */
            unsigned char *at=X4P(dring_point(i));DWORD old,ignored;
            if(VirtualProtect(at,5,PAGE_EXECUTE_READWRITE,&old)) {memcpy(at,from[i],5);VirtualProtect(at,5,old,&ignored);FlushInstructionCache(GetCurrentProcess(),at,5);}
        }
        pmath_thaw();return ok;
    }
    return 0;
}
/* gate.damage_ring(path): UI thread, a session running; path = the dump file (UTF-8). */
static int dring_arm(const char *path) {
    if(dring_installed) return 1;
    if(!stats.active || !image || GetCurrentThreadId()!=ui_thread) {dring_stage="state";return 0;}
    if(!path || !*path || MultiByteToWideChar(CP_UTF8,MB_ERR_INVALID_CHARS,path,-1,dring_path,MAX_PATH)<=1) {dring_path[0]=0;dring_stage="path";return 0;}
    DeleteFileW(dring_path);   /* an earlier game's dump in this profile: never sent as this game's */
    {   /* and its siblings, the desync rings' dumps (lockstep_desync_rings.h) */
        static const WCHAR *const siblings[]={L"x4lan-event-ring.txt",L"x4lan-view-ring.txt"};WCHAR other[MAX_PATH];
        const WCHAR *slash=wcsrchr(dring_path,L'/'),*back=wcsrchr(dring_path,L'\\');if(back>slash) slash=back;
        const size_t dir=slash?(size_t)(slash-dring_path)+1:0;
        for(unsigned i=0;i<2u;i++) if(dir+wcslen(siblings[i])<MAX_PATH) {memcpy(other,dring_path,dir*sizeof(WCHAR));wcscpy(other+dir,siblings[i]);DeleteFileW(other);}
    }
    for(unsigned i=0;i<DRING_SITES;i++) if(!dring_site_native(i)) {pin_failed_rva=dring_sites[i].site;dring_stage="pins";return 0;}
    if(memcmp(X4P(KRING_NATIVE),kring_head,KRING_HEAD)) {pin_failed_rva=KRING_NATIVE;dring_stage="pins";return 0;}
    if(!dring_page && !(dring_page=dring_alloc())) {dring_stage="page";return 0;}
    DWORD old;
    if(!VirtualProtect(dring_page,DRING_PAGE,PAGE_READWRITE,&old)) {dring_stage="page";return 0;}
    memset(dring_page,0xcc,0x40);
    dring_page[0]=0xff;dring_page[1]=0x25;memset(dring_page+2,0,4);   /* jmp [rip+0] -> the word behind it */
    {void *target=(void*)dring_call_entry;memcpy(dring_page+6,&target,8);}
    memset(dring_page+KRING_STUB,0xcc,0x40);
    dring_page[KRING_STUB]=0xff;dring_page[KRING_STUB+1]=0x25;memset(dring_page+KRING_STUB+2,0,4);   /* jmp [rip+0] -> dring_kill_hook */
    {void *target=(void*)dring_kill_hook;memcpy(dring_page+KRING_STUB+6,&target,8);}
    {   unsigned char *t=dring_page+KRING_TRAMPOLINE;const void *back=X4P(KRING_NATIVE)+KRING_HEAD;   /* X4's first instruction, back */
        memcpy(t,kring_head,KRING_HEAD);t+=KRING_HEAD;t[0]=0xff;t[1]=0x25;memset(t+2,0,4);memcpy(t+6,&back,8);}
    if(!VirtualProtect(dring_page,DRING_PAGE,PAGE_EXECUTE_READ,&old)) {dring_stage="page";return 0;}
    FlushInstructionCache(GetCurrentProcess(),dring_page,DRING_PAGE);
    if(!dring_native) dring_native=(dring_fn)(void*)(X4P(DRING_NATIVE));
    for(unsigned i=0;i<DRING_SITES;i++) {
        unsigned char *at=X4P(dring_sites[i].site);const int32_t d=(int32_t)(dring_page-(at+5));
        memcpy(dring_original[i],at,5);dring_patched[i][0]=0xe8;memcpy(dring_patched[i]+1,&d,4);dring_return[i]=at+5;
    }
    {   unsigned char *at=X4P(KRING_NATIVE);const int32_t d=(int32_t)(dring_page+KRING_STUB-(at+5));
        memcpy(dring_original[DRING_SITES],at,5);dring_patched[DRING_SITES][0]=0xe9;memcpy(dring_patched[DRING_SITES]+1,&d,4);}
    dring_failures=0;dring_restored=0;InterlockedExchange(&dring_live,1);InterlockedExchange(&dring_any,1);
    if(!dring_switch(dring_original,dring_patched)) {
        InterlockedExchange(&dring_any,0);dring_stage="busy";return 0;
    }
    dring_installed=dring_intact=1;dring_stage="armed";return 1;
}
/* Every gate tick: a site that is no longer ours is counted once; its calls are whoever's they are. */
static void dring_check(void) {
    if(!dring_installed || !dring_intact) return;
    for(unsigned i=0;i<DRING_POINTS;i++) if(memcmp(X4P(dring_point(i)),dring_patched[i],5)) {dring_intact=0;dring_stage="site_changed";++dring_failures;return;}
}
/* The stop: X4's calls back. The page stays: a thread may stand in the stub or in the hook. */
static void dring_restore(void) {
    if(!dring_installed) return;
    InterlockedExchange(&dring_live,0);
    for(unsigned i=0;i<DRING_POINTS;i++)
        if(memcmp(X4P(dring_point(i)),dring_patched[i],5) && memcmp(X4P(dring_point(i)),dring_original[i],5)) {dring_intact=0;dring_stage="restore_foreign";return;}
    if(!dring_switch(dring_patched,dring_original)) {dring_stage="restore_busy";return;}
    InterlockedExchange(&dring_any,0);dring_installed=0;dring_restored=1;dring_stage="restored";
}
static int dring_status(char *out,size_t capacity) {
    const LONG64 claimed=InterlockedCompareExchange64(&dring_claimed,0,0),areas=InterlockedCompareExchange64(&dring_area_claimed,0,0);
    int n=snprintf(out,capacity,"installed=%d intact=%d stage=%s sites=%u calls=%lld kept=%lld areas=%lld kills=%lld unread=%lld failures=%llu busy=%u dumps=%llu restored=%d kinds=",
        dring_installed,dring_intact,dring_stage,DRING_SITES,(long long)InterlockedCompareExchange64(&dring_calls,0,0),(long long)claimed,(long long)areas,
        (long long)InterlockedCompareExchange64(&kring_claimed,0,0),
        (long long)InterlockedCompareExchange64(&dring_unread,0,0),(unsigned long long)dring_failures,dring_busy,(unsigned long long)dring_dumps,dring_restored);
    for(unsigned k=1;k<DRING_KINDS && n>0 && (size_t)n<capacity;k++)
        n+=snprintf(out+n,capacity-(size_t)n,"%s%s:%lld",k>1?",":"",dring_kind_names[k],(long long)InterlockedCompareExchange64(&dring_kept_kind[k],0,0));
    return n>0 && (size_t)n<capacity?n:0;
}
/* ---- The dump ---- */
static char *dring_key(char *out,uint64_t runtime) {   /* the saved key (or created key) of a runtime ID, else r<runtime> */
    unsigned klass=WORLD_KEY_NONE;const uint64_t k=runtime && world_identity_installed?world_identity_key(runtime,&klass):0;
    if(k && klass==WORLD_KEY_SAVED) snprintf(out,24,"%016llx",(unsigned long long)k);
    else if(k && klass==WORLD_KEY_CREATED) snprintf(out,24,"c%llx",(unsigned long long)k);
    else snprintf(out,24,"r%llx",(unsigned long long)runtime);
    return out;
}
static int dring_entry_text(const dring_entry *e,uint64_t seq,char *out,size_t cap) {
    char key[24];
    return snprintf(out,cap,"D seq=%llu tick=%llu kind=%s site=%x thread=%x victim=%s rt=%llx source=%x arg=%llx time=%016llx hull=%016llx>%016llx"
        " shield=%016llx>%016llx changed=%016llx>%016llx shielded=%u\n",(unsigned long long)seq,(unsigned long long)e->tick,
        dring_kind_names[e->kind<DRING_KINDS?e->kind:0],e->site,e->thread,dring_key(key,e->victim),(unsigned long long)e->victim,e->source_vt,
        (unsigned long long)e->kind_arg,(unsigned long long)e->time,(unsigned long long)e->hull[0],(unsigned long long)e->hull[1],
        (unsigned long long)e->shield[0],(unsigned long long)e->shield[1],(unsigned long long)e->changed[0],(unsigned long long)e->changed[1],e->shielded);
}
static int dring_area_text(const dring_area *a,uint64_t seq,char *out,size_t cap) {
    char key[3][24];
    int n=snprintf(out,cap,"A seq=%llu tick=%llu thread=%x victim=%s rt=%llx time=%016llx hull=%016llx>%016llx shield=%016llx>%016llx"
        " xmm6=%016llx xmm7=%016llx now=%016llx prev=%016llx sensor=%x:%s owner=%x:%s fields=",(unsigned long long)seq,(unsigned long long)a->tick,
        a->thread,dring_key(key[0],a->victim),(unsigned long long)a->victim,(unsigned long long)a->time,(unsigned long long)a->hull[0],
        (unsigned long long)a->hull[1],(unsigned long long)a->shield[0],(unsigned long long)a->shield[1],(unsigned long long)a->x6,
        (unsigned long long)a->x7,(unsigned long long)a->now,(unsigned long long)a->prev,a->sensor_vt,dring_key(key[1],a->sensor_id),
        a->owner_vt,dring_key(key[2],a->owner_id));
    for(unsigned j=0;j<DRING_FIELDS && n>0 && (size_t)n<cap;j++) n+=snprintf(out+n,cap-(size_t)n,"%s%llx",j?",":"",(unsigned long long)a->fields[j]);
    if(n>0 && (size_t)n+1<cap) {out[n++]='\n';out[n]=0;}
    return n;
}
static int kring_entry_text(const kring_entry *k,uint64_t seq,char *out,size_t cap) {
    char key[2][24];
    int n=snprintf(out,cap,"K seq=%llu tick=%llu thread=%x victim=%s rt=%llx vt=%x reason=%d killer=%s krt=%llx kvt=%x time=%016llx hull=%016llx now=%016llx"
        " caller=%x frames=",(unsigned long long)seq,(unsigned long long)k->tick,k->thread,dring_key(key[0],k->victim),(unsigned long long)k->victim,
        k->victim_vt,k->reason,k->killer?dring_key(key[1],k->killer):"-",(unsigned long long)k->killer,k->killer_vt,(unsigned long long)k->time,
        (unsigned long long)k->hull,(unsigned long long)k->now,k->caller);
    for(unsigned j=0;j<KRING_FRAMES && n>0 && (size_t)n<cap;j++) n+=snprintf(out+n,cap-(size_t)n,"%s%x",j?",":"",k->frames[j]);
    if(n>0 && (size_t)n+1<cap) {out[n++]='\n';out[n]=0;}
    return n;
}
typedef struct {HANDLE file;char buffer[65536];size_t used,total;unsigned cut;int ok;} dring_out;
static void dring_put(dring_out *o,const char *text,int n) {
    if(n<=0 || !o->ok) return;
    if(o->total+(size_t)n>DRING_FILE_MAX-256u) {++o->cut;return;}   /* bounded: the END row always fits */
    o->total+=(size_t)n;
    if(o->used+(size_t)n>sizeof(o->buffer)) {
        DWORD done=0;if(o->file && (!WriteFile(o->file,o->buffer,(DWORD)o->used,&done,NULL) || done!=(DWORD)o->used)) o->ok=0;
        o->used=0;
    }
    if((size_t)n<=sizeof(o->buffer)) {memcpy(o->buffer+o->used,text,(size_t)n);o->used+=(size_t)n;}
}
/* The two rings, oldest first, into `file` (a test passes NULL: only counted); a slot rewritten while copied is skipped
 * (counted torn). rows: the rows written. */
static dring_out dring_out_buffer;
static int dring_write(HANDLE file,uint64_t tick,unsigned *rows,unsigned *torn) {
    dring_out *o=&dring_out_buffer;o->file=file;o->used=o->total=0;o->cut=0;o->ok=1;*rows=*torn=0;
    char line[1024];
    const LONG64 claimed=InterlockedCompareExchange64(&dring_claimed,0,0),areas=InterlockedCompareExchange64(&dring_area_claimed,0,0),
                 kills=InterlockedCompareExchange64(&kring_claimed,0,0);
    int n=snprintf(line,sizeof(line),"DAMAGE_RING_1 tick=%llu entries=%lld kept=%u areas=%lld kept_areas=%u kills=%lld kept_kills=%u\n",(unsigned long long)tick,(long long)claimed,
        (unsigned)(claimed<(LONG64)DRING_ENTRIES?claimed:(LONG64)DRING_ENTRIES),(long long)areas,(unsigned)(areas<(LONG64)DRING_AREAS?areas:(LONG64)DRING_AREAS),
        (long long)kills,(unsigned)(kills<(LONG64)KRING_ENTRIES?kills:(LONG64)KRING_ENTRIES));
    dring_put(o,line,n);
    n=dring_status(line,sizeof(line));if(n>0) {dring_put(o,"STATUS ",7);dring_put(o,line,n);dring_put(o,"\n",1);}
    for(LONG64 s=kills>(LONG64)KRING_ENTRIES?kills-(LONG64)KRING_ENTRIES+1:1;s<=kills;s++) {   /* first: never cut by the bound */
        const kring_entry *slot=&kring_ring[(uint64_t)(s-1)&(KRING_ENTRIES-1u)];kring_entry copy;
        if(InterlockedCompareExchange64((volatile LONG64*)&slot->seq,0,0)!=s) {++*torn;continue;}
        memcpy(&copy,(const void*)slot,sizeof(copy));
        if(InterlockedCompareExchange64((volatile LONG64*)&slot->seq,0,0)!=s) {++*torn;continue;}
        const unsigned cut=o->cut;dring_put(o,line,kring_entry_text(&copy,(uint64_t)s,line,sizeof(line)));*rows+=o->cut==cut;
    }
    for(LONG64 s=claimed>(LONG64)DRING_ENTRIES?claimed-(LONG64)DRING_ENTRIES+1:1;s<=claimed;s++) {
        const dring_entry *slot=&dring_ring[(uint64_t)(s-1)&(DRING_ENTRIES-1u)];dring_entry copy;
        if(InterlockedCompareExchange64((volatile LONG64*)&slot->seq,0,0)!=s) {++*torn;continue;}
        memcpy(&copy,(const void*)slot,sizeof(copy));
        if(InterlockedCompareExchange64((volatile LONG64*)&slot->seq,0,0)!=s) {++*torn;continue;}
        const unsigned cut=o->cut;dring_put(o,line,dring_entry_text(&copy,(uint64_t)s,line,sizeof(line)));*rows+=o->cut==cut;
    }
    for(LONG64 s=areas>(LONG64)DRING_AREAS?areas-(LONG64)DRING_AREAS+1:1;s<=areas;s++) {
        const dring_area *slot=&dring_areas[(uint64_t)(s-1)&(DRING_AREAS-1u)];dring_area copy;
        if(InterlockedCompareExchange64((volatile LONG64*)&slot->seq,0,0)!=s) {++*torn;continue;}
        memcpy(&copy,(const void*)slot,sizeof(copy));
        if(InterlockedCompareExchange64((volatile LONG64*)&slot->seq,0,0)!=s) {++*torn;continue;}
        const unsigned cut=o->cut;dring_put(o,line,dring_area_text(&copy,(uint64_t)s,line,sizeof(line)));*rows+=o->cut==cut;
    }
    n=snprintf(line,sizeof(line),"END rows=%u torn=%u cut=%u\n",*rows,*torn,o->cut);o->total=0;dring_put(o,line,n);
    DWORD done=0;
    if(o->used && file && (!WriteFile(file,o->buffer,(DWORD)o->used,&done,NULL) || done!=(DWORD)o->used)) o->ok=0;
    return o->ok;
}
/* gate.damage_ring_dump(): the rings into the arm's file (UI thread). A summary row, or NULL with why. */
static int dring_dump(char *out,size_t cap) {
    if(!dring_path[0]) {snprintf(out,cap,"refused=not_armed");return 0;}
    if(GetCurrentThreadId()!=ui_thread) {snprintf(out,cap,"refused=thread");return 0;}
    HANDLE file=CreateFileW(dring_path,GENERIC_WRITE,FILE_SHARE_READ|FILE_SHARE_DELETE,NULL,CREATE_ALWAYS,FILE_ATTRIBUTE_NORMAL,NULL);
    if(file==INVALID_HANDLE_VALUE) {snprintf(out,cap,"refused=file");return 0;}
    unsigned rows=0,torn=0;const int ok=dring_write(file,stats.issued,&rows,&torn);CloseHandle(file);
    ++dring_dumps;
    snprintf(out,cap,"ok=%d rows=%u torn=%u file=x4lan-damage-ring.txt",ok,rows,torn);
    return ok;
}
