/* X4's own ID maps besides the components' made canonical at every load (norestart-13, 12 Dec 2026; a session default,
 * native_gate_id_maps).
 *
 * The hole (the owner's game g8-6857, 12 Dec: round 4 of the host's X4 process after three in-place resyncs against a
 * joiner's X4 with fewer loads): slot 1 confirmed a refit at a wharf, both clients ran the same batch with the same
 * arguments, and AddBuildTask6 answered 548648 on the host and 537644 on the joiner (gen 2 slot 24360 against gen 2 slot
 * 13356). That answer is a BuildTaskID out of one of X4's process-wide ID maps.
 *
 * X4.exe 9.00, read in the binary. GameClient::Init 0x1223ce0 makes fourteen XLib::AutoIDMap once per process; a load never
 * makes them again (GameClass::Load 0x9ee7a0 tears the world down with 0x9ec1d0 and goes on). The components' map (0x6cf1500)
 * is lockstep_runtime_ids.h's. Two more hand out IDs the simulation keeps and the save exports (ExportableIDBase):
 *   orders   image+0x6cf1750, AutoIDMap<U::OrderIDBase> (vtable 0x2c8a908): AI orders, trades, build tasks, fleet units,
 *            diplomacy and boarding operations; an order's script value holds the ID (lockstep_order_drag.h). AssignNewID
 *            0x34dde0.
 *   accounts image+0x6cf1760, AutoIDMap<U::AccountClass> (vtable 0x2c8aac8): a container's account handle (+0x700, the
 *            hot join's ACCT section copies the host's handle onto the joiner, so it needs the same IDs on both). 0x474450.
 * Both share one layout and one EnsureFreeSlots 0x47d1c0 and Remove 0x47ac00: a critical section at +0x10, inserts +0x38
 * (u64), live +0x40, free +0x44, peak +0x48, highest generation +0x4c, head +0x50, tail +0x54, eight banks at +0x58 of
 * 0x8000 slots (the last 0x7fff), each 0x55560 bytes; a slot (1-based) is entry (slot-1)&0x7fff of bank (slot-1)>>15,
 * three entries in a 32-byte group: an entry is the object or, free, prev | next<<32; the 16-bit generations of entries 0
 * and 1 at +0x18, of entry 2 in the low half of +0x1c, whose bit 16+4*entry says used. An ID is generation<<18 | slot.
 * AssignNewID takes the head; Remove (generation and used bit must match) bumps the generation and appends the slot at the
 * tail; EnsureFreeSlots appends the next empty bank at the tail when free < 0x2000. So the next ID depends on everything
 * that process allocated and freed before: a process that played more rounds hands out other IDs for the same save.
 * The others are the view's (Notification, InteractionDescriptor, UI::Widget::UIObject, UI::ICom::Message,
 * DetailmonitorCutscene, XGfx::RenderStateRequester, the two XSfx sound instances), or not studied yet (MassTrafficID,
 * POI::POI, Regions::Field: their layouts differ; not touched).
 *
 * The cure. GameClass::Load's first act is the world's reset (call 0x9ec1d0 at 0x9ee81b, the start menu's world goes); the
 * save's objects come after it. That call goes through a near stub into idm_world_reset: X4's reset, then, armed (once per
 * load, by gate.id_maps() before LoadGame), each map under its own lock is put in the state of a fresh process's first
 * EnsureFreeSlots, whatever this process did before: bank 0 links its unused slots in slot order (head the lowest, every
 * unused slot generation 1: an ID of generation 0 in bank 0 names nothing, as in a fresh process whose start menu's world
 * used those slots first; the account handle 1, X4's default for a loaded container on another's account (lockstep_join_world.h
 * ACCT), resolves through 0x3178a0 to an account only while slot 1's own first object lives), banks 1..7 leave the table (EnsureFreeSlots makes new ones in the same order; the old ones,
 * 350 KB each, stay allocated: dropped=), free and live counted again, the counters (inserts, peak, highest generation) 0.
 * A slot still used (an object of the process's life, or one the teardown left) keeps its object, its generation and
 * its place; nothing is evicted, so a later Remove of it is X4's own. With the same used slots on every client (rows
 * IDMAPS: used= and the used digest) every client's load and play hand out the same IDs. Refused, nothing changed (a row
 * says why): a used slot in bank 1..7 (its bank cannot leave), a map whose vtable or fields are not as above.
 * A hot joiner's load is made canonical too, but the session's host does not load at a join, so a joiner's new order IDs
 * still differ from the host's (as they always did; the join keys trades by their parties): not this module's.
 * Risk accepted as rid_again's: an ID of generation 1 of the last round still held somewhere may name an object of this
 * one; in a fresh X4 it would name nothing. */
#pragma once
#define IDM_LOAD_CALL 0x9ee81bu      /* GameClass::Load: xor r8d,r8d; xor edx,edx; call 0x9ec1d0 (the world's reset) */
#define IDM_WORLD_RESET 0x9ec1d0u
#define IDM_MAPS 2u
#define IDM_BANKS 8u
#define IDM_BANK_SLOTS 0x8000u
#define IDM_BANK_BYTES 0x55560u
#define IDM_F_INSERTS 0x38u
#define IDM_F_LIVE 0x40u
#define IDM_F_FREE 0x44u
#define IDM_F_PEAK 0x48u
#define IDM_F_GENERATION 0x4cu
#define IDM_F_HEAD 0x50u
#define IDM_F_TAIL 0x54u
#define IDM_F_BANKS 0x58u
#define IDM_PAGE 0x1000u
#define IDM_GENERATION 1u   /* of every unused slot of bank 0 after the canon (see the head comment) */
static const uint32_t idm_map_rva[IDM_MAPS]={0x6cf1750u,0x6cf1760u};
static const uint32_t idm_vtable_rva[IDM_MAPS]={0x2c8a908u,0x2c8aac8u};
static const char *const idm_names[IDM_MAPS]={"orders","accounts"};
/* The site as X4 has it: the two argument clears, then the call. */
static const unsigned char idm_site_head[5]={0x45,0x33,0xc0,0x33,0xd2};
typedef void (*idm_reset_fn)(uint64_t,uint64_t,uint64_t,uint64_t);
typedef struct {
    uint32_t done,why_bank,used,unused,dropped,live_before,free_before,head_before,tail_before;
    uint64_t next_before,next_after,used_digest;const char *why;
} idm_result_t;
static idm_result_t idm_result[IDM_MAPS];
static unsigned char *idm_map_test[IDM_MAPS];   /* tests: synthetic maps */
static idm_reset_fn idm_original;
static unsigned char *idm_page;
static int idm_installed;
static volatile LONG idm_armed;
static volatile LONG64 idm_loads,idm_resets,idm_refusals;
static const char *idm_stage="idle";
static unsigned char *idm_map(unsigned k) {
    if(idm_map_test[k]) return idm_map_test[k];
    unsigned char *m=NULL;return image && read_local(X4P(idm_map_rva[k]),&m,8)?m:NULL;
}
static unsigned char *idm_bank(unsigned char *map,unsigned b) {return *(unsigned char *volatile *)(map+IDM_F_BANKS+b*8u);}
static uint32_t idm_bank_slots(unsigned b) {return b==IDM_BANKS-1u?IDM_BANK_SLOTS-1u:IDM_BANK_SLOTS;}
/* Entry e (0..2) of the group of a bank-relative index i. */
static unsigned char *idm_group(unsigned char *bank,uint32_t i,unsigned *e) {*e=i%3u;return bank+(size_t)(i/3u)*0x20u;}
static int idm_used(unsigned char *bank,uint32_t i) {unsigned e;unsigned char *g=idm_group(bank,i,&e);return (*(volatile uint32_t *)(g+0x1c)>>(16u+4u*e))&1u;}
static uint32_t idm_generation(unsigned char *bank,uint32_t i) {
    unsigned e;unsigned char *g=idm_group(bank,i,&e);return (*(volatile uint32_t *)(g+0x18u+(e>>1)*4u)>>((e&1u)*16u))&0xffffu;
}
/* The ID the next AssignNewID hands out (no bank due: free stays at 0x2000 or above), 0 none. */
static uint64_t idm_next(unsigned char *map) {
    const uint32_t head=*(volatile uint32_t *)(map+IDM_F_HEAD);if(!head || ((head-1u)>>15)>=IDM_BANKS) return 0;
    unsigned char *bank=idm_bank(map,(head-1u)>>15);
    return bank?((uint64_t)idm_generation(bank,(head-1u)&0x7fffu)<<18)|head:0;
}
/* Under the map's lock. 1 made canonical (or nothing to do: no bank yet, as GameClient::Init left it), 0 refused (r->why). */
static int idm_canon(unsigned char *map,idm_result_t *r) {
    memset(r,0,sizeof(*r));
    r->live_before=*(volatile uint32_t *)(map+IDM_F_LIVE);r->free_before=*(volatile uint32_t *)(map+IDM_F_FREE);
    r->head_before=*(volatile uint32_t *)(map+IDM_F_HEAD);r->tail_before=*(volatile uint32_t *)(map+IDM_F_TAIL);
    r->next_before=idm_next(map);
    unsigned char *bank0=idm_bank(map,0);
    if(!bank0) {
        for(unsigned b=1;b<IDM_BANKS;b++) if(idm_bank(map,b)) {r->why="bank_gap";return 0;}
        if(r->live_before || r->free_before || r->head_before || r->tail_before) {r->why="fields";return 0;}
        r->why="fresh";r->done=1;return 1;
    }
    for(unsigned b=1;b<IDM_BANKS;b++) {
        unsigned char *bank=idm_bank(map,b);if(!bank) continue;
        for(uint32_t i=0;i<idm_bank_slots(b);i++) if(idm_used(bank,i)) {r->why="used_above";r->why_bank=b;return 0;}
    }
    /* Bank 0: the used slots stay; the unused ones, generation 0, linked in slot order. */
    uint64_t digest=0xcbf29ce484222325ULL;uint32_t prev=0,used=0,unused=0;
    for(uint32_t i=0;i<IDM_BANK_SLOTS;i++) {
        unsigned e;unsigned char *g=idm_group(bank0,i,&e);const uint32_t slot=i+1u;
        if(idm_used(bank0,i)) {
            ++used;const uint64_t id=((uint64_t)idm_generation(bank0,i)<<18)|slot;
            for(unsigned k=0;k<8;k++) {digest^=(id>>(8u*k))&0xffu;digest*=0x100000001b3ULL;}
            continue;
        }
        volatile uint32_t *gen=(volatile uint32_t *)(g+0x18u+(e>>1)*4u);*gen=(*gen&~(0xffffu<<((e&1u)*16u)))|(IDM_GENERATION<<((e&1u)*16u));
        *(volatile uint32_t *)(g+0x1c)&=~(0xfu<<(16u+4u*e));
        *(volatile uint64_t *)(g+(size_t)e*8u)=prev;   /* next filled by the slot after it */
        if(prev) {
            unsigned pe;unsigned char *pg=idm_group(bank0,prev-1u,&pe);volatile uint64_t *p=(volatile uint64_t *)(pg+(size_t)pe*8u);
            *p=(*p&0xffffffffULL)|((uint64_t)slot<<32);
        } else *(volatile uint32_t *)(map+IDM_F_HEAD)=slot;
        prev=slot;++unused;
    }
    if(!unused) *(volatile uint32_t *)(map+IDM_F_HEAD)=0;
    *(volatile uint32_t *)(map+IDM_F_TAIL)=prev;
    for(unsigned b=1;b<IDM_BANKS;b++) if(idm_bank(map,b)) {void *none=NULL;memcpy(map+IDM_F_BANKS+b*8u,&none,8);++r->dropped;}
    *(volatile uint64_t *)(map+IDM_F_INSERTS)=0;*(volatile uint32_t *)(map+IDM_F_LIVE)=used;*(volatile uint32_t *)(map+IDM_F_FREE)=unused;
    *(volatile uint32_t *)(map+IDM_F_PEAK)=used;*(volatile uint32_t *)(map+IDM_F_GENERATION)=0;
    r->used=used;r->unused=unused;r->used_digest=used?digest:0;r->next_after=idm_next(map);r->why="canonical";r->done=1;return 1;
}
/* Each map: its vtable as GameClient::Init made it, then idm_canon under its lock. */
static void idm_canon_all(void) {
    for(unsigned k=0;k<IDM_MAPS;k++) {
        unsigned char *map=idm_map(k);uintptr_t vt=0;
        if(!map) {memset(&idm_result[k],0,sizeof(idm_result[k]));idm_result[k].why="no_map";InterlockedIncrement64(&idm_refusals);continue;}
        if(!idm_map_test[k] && (!read_local(map,&vt,8) || vt!=(uintptr_t)X4P(idm_vtable_rva[k]))) {
            memset(&idm_result[k],0,sizeof(idm_result[k]));idm_result[k].why="vtable";InterlockedIncrement64(&idm_refusals);continue;
        }
        CRITICAL_SECTION *lock=(CRITICAL_SECTION*)(map+0x10);EnterCriticalSection(lock);
        const int ok=idm_canon(map,&idm_result[k]);
        LeaveCriticalSection(lock);
        InterlockedIncrement64(ok?&idm_resets:&idm_refusals);
    }
}
/* GameClass::Load's call to the world's reset, through the stub (the thread that loads). */
static void idm_world_reset(uint64_t a,uint64_t b,uint64_t c,uint64_t d) {
    idm_original(a,b,c,d);
    InterlockedIncrement64(&idm_loads);
    if(InterlockedExchange(&idm_armed,0)) idm_canon_all();
}
static int32_t idm_rel_to(const void *target) {return (int32_t)((intptr_t)target-(intptr_t)(X4P(IDM_LOAD_CALL)+5));}
/* 0 X4's call, 1 ours (this copy's stub), -1 anything else. */
static int idm_site_state(void) {
    unsigned char now[10];
    if(!image || !read_local(X4P(IDM_LOAD_CALL)-5u,now,sizeof(now)) || memcmp(now,idm_site_head,5) || now[5]!=0xe8) return -1;
    int32_t d;memcpy(&d,now+6,4);
    if(d==idm_rel_to(X4P(IDM_WORLD_RESET))) return 0;
    return idm_page && d==idm_rel_to(idm_page)?1:-1;
}
/* The rel32 by one 16-byte CAS of its aligned block. */
static int idm_cas(int32_t expected,int32_t value) {
    unsigned char *at=X4P(IDM_LOAD_CALL)+1,*block=(unsigned char*)((uintptr_t)at&~(uintptr_t)15);const unsigned off=(unsigned)(at-block);
    DWORD old,ignored;
    if(off>12u || !VirtualProtect(block,16,PAGE_EXECUTE_READWRITE,&old)) return 0;
    unsigned __int128 current,desired;memcpy(&current,(const void*)block,16);desired=current;
    int ok=!memcmp((unsigned char*)&current+off,&expected,4);
    if(ok) {memcpy((unsigned char*)&desired+off,&value,4);ok=__sync_val_compare_and_swap((unsigned __int128*)block,current,desired)==current;}
    VirtualProtect(block,16,old,&ignored);FlushInstructionCache(GetCurrentProcess(),block,16);
    return ok;
}
static unsigned char *idm_alloc_near(void) {
    const uintptr_t at=(uintptr_t)(X4P(IDM_LOAD_CALL))&~(uintptr_t)65535;
    for(uintptr_t distance=65536;distance<0x70000000;distance+=65536)
        for(int sign=-1;sign<=1;sign+=2) {
            unsigned char *p=VirtualAlloc((void*)(sign<0?at-distance:at+distance),IDM_PAGE,MEM_RESERVE|MEM_COMMIT,PAGE_READWRITE);
            if(!p) continue;
            const intptr_t lo=(intptr_t)p-(intptr_t)(X4P(IDM_LOAD_CALL)+5),hi=(intptr_t)(p+IDM_PAGE)-(intptr_t)(X4P(IDM_LOAD_CALL)+5);
            if(lo>=INT32_MIN && hi<=INT32_MAX) return p;
            VirtualFree(p,0,MEM_RELEASE);
        }
    return NULL;
}
/* The stub: jmp [rip+0] to idm_world_reset (the return address stays GameClass::Load's). */
static int idm_write_stub(void) {
    DWORD old,ignored;if(!VirtualProtect(idm_page,IDM_PAGE,PAGE_READWRITE,&old)) return 0;
    static const unsigned char jump[6]={0xff,0x25,0,0,0,0};void *target=(void*)idm_world_reset;
    memset(idm_page,0xcc,32);memcpy(idm_page,jump,6);memcpy(idm_page+6,&target,8);
    const int ok=VirtualProtect(idm_page,IDM_PAGE,PAGE_EXECUTE_READ,&ignored)!=0;
    FlushInstructionCache(GetCurrentProcess(),idm_page,IDM_PAGE);return ok;
}
/* Tests only: X4's call again. */
static __attribute__((unused)) int idm_remove(void) {
    const int state=idm_site_state();
    if(state==1 && !idm_cas(idm_rel_to(idm_page),idm_rel_to(X4P(IDM_WORLD_RESET)))) return 0;
    if(state<0) return 0;
    idm_installed=0;idm_stage="removed";return 1;
}
/* gate.id_maps(): before LoadGame (UI thread). Installs the site once per copy (image_restore takes it back with the
 * copy's other patches at the session's end) and arms the next load. 1 armed. */
static int idm_arm(void) {
    if(!image) {idm_stage="image";return 0;}
    if(!idm_installed) {
        if(idm_site_state()!=0) {idm_stage="site";return 0;}
        for(unsigned k=0;k<IDM_MAPS;k++) {
            unsigned char *map=idm_map(k);uintptr_t vt=0;
            if(!map || !read_local(map,&vt,8) || vt!=(uintptr_t)X4P(idm_vtable_rva[k])) {idm_stage="vtable";return 0;}
        }
        if(!idm_page && !(idm_page=idm_alloc_near())) {idm_stage="page";return 0;}
        idm_original=(idm_reset_fn)(void*)X4P(IDM_WORLD_RESET);
        if(!idm_write_stub()) {idm_stage="stub";return 0;}
        if(!idm_cas(idm_rel_to(X4P(IDM_WORLD_RESET)),idm_rel_to(idm_page))) {idm_stage="cas";return 0;}
        idm_installed=1;
    }
    InterlockedExchange(&idm_armed,1);idm_stage="armed";return 1;
}
/* IDMAPS status: per map what the last load found and did; next= the ID the map hands out now. */
static int idm_status(char *out,size_t capacity) {
    int n=snprintf(out,capacity,"installed=%d site=%d armed=%ld stage=%s loads=%lld resets=%lld refusals=%lld",idm_installed,idm_site_state(),
        (long)InterlockedCompareExchange(&idm_armed,0,0),idm_stage,(long long)InterlockedCompareExchange64(&idm_loads,0,0),
        (long long)InterlockedCompareExchange64(&idm_resets,0,0),(long long)InterlockedCompareExchange64(&idm_refusals,0,0));
    for(unsigned k=0;k<IDM_MAPS && n>0 && (size_t)n<capacity;k++) {
        const idm_result_t *r=&idm_result[k];unsigned char *map=idm_map(k);
        n+=snprintf(out+n,capacity-(size_t)n," %s=%s:%s/used:%u/digest:%016llx/unused:%u/dropped:%u/bank:%u/before:live%u,free%u,head%u,tail%u,next%llx/after:%llx/next=%llx",
            idm_names[k],r->done?"done":"no",r->why?r->why:"-",r->used,(unsigned long long)r->used_digest,r->unused,r->dropped,r->why_bank,r->live_before,
            r->free_before,r->head_before,r->tail_before,(unsigned long long)r->next_before,(unsigned long long)r->next_after,
            (unsigned long long)(map?idm_next(map):0));
    }
    return n>0 && (size_t)n<capacity?n:0;
}
