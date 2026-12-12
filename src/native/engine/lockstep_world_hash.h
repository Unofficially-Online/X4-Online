/* Read-only, same-tick census of imported UniverseIDs. This deliberately does
 * not claim coverage of new objects, arbitrary controllers, AI, cargo or MD.
 * Each object/domain has SHA-256, and sorted object hashes form domain roots.
 * Unsupported fields are reported explicitly, never hashed as raw pointers. */
#ifndef SESSION_BUFFER   /* a build without lockstep_mem_count.h (the Linux gate, standalone tests): nothing given back */
#define SESSION_BUFFER(var) ((void)0)
#define SESSION_HEAP(var) ((void)0)
#endif
#include <stdlib.h>
#include "lockstep_world_nav.h"
/* Optional created identities (lockstep_world_created.h, default off): their
 * rows follow every saved row (high bit set) and references resolve to them. */
static uint64_t world_identity_portable(uint64_t runtime);
static int created_enabled(void);
static uint32_t join_gone_keys(const uint64_t **keys);   /* lockstep_join.h: a hot joiner's rows of the session's gone objects */
static uint32_t join_row_keys(const uint64_t **keys);    /* lockstep_join.h: the created objects whose row the session held at T */
static uint64_t created_runtime_of(uint64_t id);         /* lockstep_world_created.h */
static unsigned world_hash_gone_added,world_hash_gone_dupes;   /* a joiner's GONE rows taken, and those it has rows of itself */
#define WORLD_HASH_CREATED_MAX 524288u /* CREATED_LIVE */
#define WORLD_HASH_DOMAINS 4u
#define WORLD_HASH_PAGE 12u
#define WORLD_TIMING_BYTES 96u
typedef struct {
    uint64_t runtime,saved,parent;
    unsigned type,flags;
    unsigned ctl;   /* its movement controller's vtable RVA (+0x200; 0 none): the full record's k file (run d9, 5 Dec) */
    unsigned char hash[WORLD_HASH_DOMAINS][32];
    unsigned char timing[WORLD_TIMING_BYTES],timing_length;
    unsigned char nav_raw[WORLD_NAV_RAW_BYTES],nav_raw_length;
    /* The raw health values the health hash of this capture took (log-1, 12 Dec; observe only, never hashed again): the hull
     * double's bits and the shield text's value and changed-time words (canonical when the shield canonical form is on).
     * raw: 0 none (no Destructible), 1 hull only (no shield group), 3 hull and shield. The census record prints them. */
    uint64_t raw_hull,raw_shield,raw_shield_changed;
    unsigned char raw;
} world_hash_item;
typedef struct {unsigned char data[1024];unsigned length;} world_hash_data;
#define WORLD_HASH_WATCH_MAX 64u
typedef struct {uint64_t saved,runtime;void *object;world_hash_data data[WORLD_HASH_DOMAINS];} world_hash_watch;
static world_hash_watch world_hash_watches[WORLD_HASH_WATCH_MAX];
static unsigned world_hash_watch_count;
typedef struct {uintptr_t vtable;unsigned flags;} world_class_cache;
/* Every capture read goes through world_hash_reader: the guarded copy (sample_read) by default.
 * A capture reads each of the ~522k imported objects some ten times (Nav objects some 75), and a
 * ReadProcessMemory call each made a census capture take ~3.5 s. Tests compare it with read_local. */
static int (*world_hash_reader)(const void *,void *,size_t)=sample_read;
static world_hash_item *world_hash_items,*world_hash_created;
static unsigned *world_hash_changed;
static unsigned world_hash_count,world_hash_created_count,world_hash_changes,world_hash_alive,world_hash_class_unknown;
static unsigned world_hash_motion_unknown,world_hash_parent_unknown;
static uint64_t world_hash_tick,world_hash_scans,world_hash_failures;
static uint64_t world_hash_failure_id;
static unsigned world_hash_schema=1;
static const char *world_hash_stage="not_started";
static world_class_cache world_classes[512];
static unsigned world_class_count;
/* Optional per-item observer of a capture (read-only; NULL by default): the motion watch's zone
 * membership (lockstep_motion_watch.h) sees every recorded item with its live object, in key order. */
static void (*world_hash_member_note)(uint64_t tick,const world_hash_item *item,unsigned char *object);
/* Optional per-item observer after the item's domain hashes are final (read-only; NULL by default): the
 * hybrid sectors' census split (lockstep_hybrid.h) sorts each item into the outside or the inside roots. */
static void (*world_hash_after_item)(uint64_t tick,const world_hash_item *item,unsigned char *object);
static char world_hash_summary[768],world_hash_state[384];
static BCRYPT_ALG_HANDLE world_sha_algorithm;
static BCRYPT_HASH_HANDLE world_sha_row,world_sha_roots[WORLD_HASH_DOMAINS];

/* The native bank number can differ after a different number of load/menu
 * swaps. Record it without changing either selector or any controller cursor. */
typedef struct {uint32_t read,write;} world_bank_phase;
static world_bank_phase world_banks_before,world_banks_after;
static int world_banks_read(world_bank_phase *phase) {
    return world_hash_reader(X4P(0x38f4ee4),&phase->read,4) &&
           world_hash_reader(X4P(0x2f4b6f4),&phase->write,4) &&
           phase->read<=1 && phase->write<=1 && phase->read+phase->write==1;
}

typedef struct {unsigned rva,length;const char *sha;} world_nav_pin;
static int world_nav_live_prefixes(void);
static const world_nav_pin world_nav_pins[]={
    {0xea2a20u,537u,"d301bea94b279ddce92ced403bafdd17a90ed2eb83c5cc5944cf2ae600fc4a4f"},
    {0xea35e0u,1319u,"55ee34c5ef450f0f308b7c55a920eb84e65c03d6c5f8c84b0079d914eaec691c"},
    {0xea4e90u,925u,"866c1a72a063e9f56e225683d74d234b724b7e3c696bbb1bcc4e8b90282d4f50"},
    {0xea4a00u,375u,"c55b28f9e7b1f10a740d2436077b498e29a6940031da6d5d0c04afeeb8fba117"},
    /* Existing Transition/creation hooks own only the first eight bytes.
     * world_nav_live_prefixes verifies original or exact resident thunk forms. */
    {0xea4c08u,646u,"3bb6417ac6b4c5a53fb99185b685b514f7d431f64ea1bacfd035c9957e6e9ea7"},
    {0xeac530u,582u,"7b02058e82f6d8acf92e189f5982eae449af06dc045fcb41be1d182ea374267c"},
    {0xeac380u,421u,"f2175c1111b65cb926d637d544d2ab5b3c20626de01588df983387c797935865"},
    {0xe85368u,1360u,"4ffffa48ec9049508f62919f72914d5c88149a1e4a1f291a3b9fd0433a2e2e32"},
    {0xe8f250u,10613u,"ae0d8b729a39a75f83b1c3d783585f587de1cc2e5eff846620f2f0c482504f52"},
    {0xeac170u,123u,"8487d9a8922f92b790f68759933ac3011a10746f828a634ffc5fcb68ab24bd36"}
};
/* The travel snapshot rewrites one displacement byte inside Agent_UpdatePathing;
 * pin the native layout with the original byte substituted, as world trace does. */
static int tsnap_unpatched_hash(unsigned rva,ULONG length,const char *expected);
static int world_nav_layout_pins(void) {
    if(!world_nav_live_prefixes()) return 0;
    for(unsigned i=0;i<sizeof(world_nav_pins)/sizeof(*world_nav_pins);i++)
        if(!tsnap_unpatched_hash(world_nav_pins[i].rva,world_nav_pins[i].length,world_nav_pins[i].sha)) return 0;
    return 1;
}

static int world_hash_watch_add(const char *text,size_t length) {
    if(!text || length!=16 || world_hash_scans || world_hash_watch_count==WORLD_HASH_WATCH_MAX) return 0;
    uint64_t saved=0;
    for(size_t i=0;i<length;i++) {
        unsigned digit=(unsigned)(text[i]>='0' && text[i]<='9'?text[i]-'0':text[i]>='a' && text[i]<='f'?text[i]-'a'+10:16);
        if(digit>15) return 0;saved=(saved<<4)|digit;
    }
    if(!saved) return 0;
    unsigned pos=0;while(pos<world_hash_watch_count && world_hash_watches[pos].saved<saved) ++pos;
    if(pos<world_hash_watch_count && world_hash_watches[pos].saved==saved) return 0;
    memmove(world_hash_watches+pos+1,world_hash_watches+pos,(world_hash_watch_count-pos)*sizeof(*world_hash_watches));
    memset(world_hash_watches+pos,0,sizeof(*world_hash_watches));world_hash_watches[pos].saved=saved;
    ++world_hash_watch_count;return 1;
}

static int world_hash_add(world_hash_data *b,const void *data,unsigned length) {
    if(length>sizeof(b->data)-b->length) return 0;
    memcpy(b->data+b->length,data,length);b->length+=length;return 1;
}
static int world_hash_read(world_hash_data *b,const void *source,unsigned length) {
    if(length>sizeof(b->data)-b->length || !world_hash_reader(source,b->data+b->length,length)) return 0;
    b->length+=length;return 1;
}
/* Class bitmap of a vtable: two bits per class ID (component 22, destructible
 * 36, object 73, positional 77, ...). 1 only for a verified pure stub. */
static int world_class_words(uintptr_t vtable,uint32_t words[8]) {
    uintptr_t function=0,bitmap;unsigned char code[36];int32_t relative;
    if(vtable>=(uintptr_t)image && vtable<=(uintptr_t)(X4P(0x6fa9000)-0x11e8) &&
       world_hash_reader((void*)(vtable+0x11e0),&function,8) && function>=(uintptr_t)image &&
       function<=(uintptr_t)(X4P(0x6fa9000)-sizeof(code)) && world_hash_reader((void*)function,code,sizeof(code))) {
        /* All verified pure IsRealClass stubs share this normalized body.
         * Decode its bitmap instead of invoking any engine getter. */
        memcpy(&relative,code+6,4);memset(code+6,0,4);bitmap=function+10+relative;
        if(hash_ok(code,sizeof(code),"95552e650460a140f624748f17306613061330a17be9794f9e1e1d21abfb2fa0") &&
           bitmap>=(uintptr_t)image && bitmap<=(uintptr_t)(X4P(0x6fa9000)-32))
            return world_hash_reader((void*)bitmap,words,8*sizeof(*words));
    }
    return 0;
}
static int world_class_has(const uint32_t words[8],unsigned klass) {
    return klass<128 && ((words[klass/16]>>(2*(klass%16)))&3);
}
static unsigned world_class_flags(uintptr_t vtable) {
    for(unsigned i=0;i<world_class_count;i++) if(world_classes[i].vtable==vtable) return world_classes[i].flags;
    unsigned flags=0x80000000u;uint32_t words[8];
    if(world_class_words(vtable,words)) {
        const unsigned classes[3]={36,77,73};flags=0;
        for(unsigned i=0;i<3;i++) if(world_class_has(words,classes[i])) flags|=1u<<i;
    }
    if(world_class_count<512) world_classes[world_class_count++]=(world_class_cache){vtable,flags};
    return flags;
}
static uint64_t world_hash_reference(uint64_t runtime,unsigned *flags) {
    uint64_t saved=world_identity_portable(runtime);
    if(runtime && !saved) *flags|=16;return saved;
}
static int world_hash_vectors(world_hash_data *b,const void *source,unsigned vectors) {
    uint32_t words[24];if(vectors>6 || !world_hash_reader(source,words,vectors*16)) return 0;
    for(unsigned i=0;i<vectors;i++) if(!world_hash_add(b,words+i*4,12)) return 0;
    return 1;
}
static int world_hash_motion(void *object,unsigned char *controller,world_hash_data *motion,world_hash_data *timing,unsigned *flags,world_hash_item *item) {
    world_hash_stage="controller";
    if(!controller) {unsigned zero=0;*flags|=8;return world_hash_add(motion,&zero,4);}
    uintptr_t vtable;unsigned kind;
    if(!world_hash_reader(controller,&vtable,8)) return 0;
    vtable=pslot_canonical_vtable(vtable); /* a stock slot's PlayerController is a PlayerController */
    if(vtable<(uintptr_t)image || vtable>=(uintptr_t)(X4P(0x6fa9000))) return 0;
    kind=(unsigned)(X4R(vtable));if(!world_hash_add(motion,&kind,4)) return 0;
    if(item) item->ctl=kind;
    if(kind==0x2c51158) {
        if(world_hash_schema==2) {
            world_nav_snapshot captured;unsigned char canonical[WORLD_NAV_TIMING_BYTES],movement[WORLD_NAV_MOTION_BYTES];
            world_hash_stage="nav_identity_missing";if(!item) return 0;
            if(!world_nav_capture(world_hash_reader,world_identity_portable,(uintptr_t)image,(uintptr_t)object,
                                  (uintptr_t)controller,item->runtime,&captured,&world_hash_stage)) return 0;
            world_hash_stage="nav_census_phase_changed";
            if(captured.links.read!=world_banks_before.read || captured.links.write!=world_banks_before.write) return 0;
            world_hash_stage="nav_attention_changed";
            if(timing->length!=4 || memcmp(timing->data,&captured.links.attention,4)) return 0;
            world_hash_stage="nav_object_type_changed";
            if(captured.links.object_vtable!=(uintptr_t)X4P(item->type)) return 0;
            world_nav_encode(&captured,canonical,movement,item->nav_raw,flags);item->nav_raw_length=WORLD_NAV_RAW_BYTES;
            return world_hash_add(timing,canonical+4,sizeof(canonical)-4) && world_hash_add(motion,movement+4,sizeof(movement)-4);
        }
        world_hash_stage="navigation";
        unsigned char *slots;unsigned index;
        if(!world_hash_reader(controller+0x30,&slots,8) || !slots || !world_hash_reader(X4P(0x38f4ee4),&index,4) || index>1 ||
           !world_hash_read(timing,controller+0xc0,12) || !world_hash_read(timing,controller+0xd0,9)) return 0;
        for(unsigned i=0;i<2;i++) {
            unsigned char *state=slots+(i?1-index:index)*0x1a0;uint64_t refs[2];
            if(!world_hash_vectors(motion,state,6) || !world_hash_reader(state+0xb0,refs,16)) return 0;
            for(unsigned j=0;j<2;j++) refs[j]=world_hash_reference(refs[j],flags);
            if(!world_hash_add(motion,refs,16) || !world_hash_read(motion,state+0xcc,4) ||
               !world_hash_read(motion,state+0x15b,1) || !world_hash_read(timing,state+0x150,8) ||
               !world_hash_read(timing,state+0x159,2)) return 0;
        }
        return 1;
    }
    if(kind==DOCK_CONTROLLER_VTABLE || kind==UNDOCK_CONTROLLER_VTABLE) {
        world_hash_stage="dock_controller";
        char dock[512];return dock_controller_state(controller,object,dock) && world_hash_add(motion,dock,(unsigned)strlen(dock));
    }
    uintptr_t getter;
    if(!world_hash_reader((void*)(vtable+0x30),&getter,8)) return 0;
    if(getter==(uintptr_t)(X4P(0x10ba20))) return world_hash_vectors(motion,controller+0x10,4);
    if(getter==(uintptr_t)(X4P(0x46ff70))) return world_hash_vectors(motion,controller+0x20,4);
    /* Unknown controller identity is still visible; its state is not claimed. */
    *flags|=8;return 1;
}
/* WORLD_STATIC (diagnostic, native_gate_world_static = {ticks}): at the listed ticks' captures one row per positional object
 * whose motion the census does not hash (flags 8: no controller, or one of an unknown kind; the summary's unknown_motion): its
 * saved key, type, parent key, created (key bit 63), the current view index (g_ComponentViewCacheIndex 0x38f4eb4) and the
 * published view cache pose of both views relative to it (object+0xe0+view*0x80, +0x28: the 0x40-byte transform, '-' without
 * one, 'x' unreadable). [w1z130/j1-330: hot join decisions 20..40 s after the join get a destination 1..3 ulps apart, computed
 * relative to objects nothing compared; the joiner's statics come from its load.] Also every Zone, Sector, Cluster and Highway
 * (world_static_space), and every controllable (class 73 = 0x49: ships; e8a110's agent links, Agent::SetContext's inputs): their
 * published poses are what 0x3dde10 composes with. The rows go to the sink (the crash notes,
 * set by gate.world_static) when the capture completes. */
#define WORLD_STATIC_TICKS 8u
#define WORLD_STATIC_VIEW_INDEX 0x38f4eb4u
static uint64_t world_static_ticks[WORLD_STATIC_TICKS];static unsigned world_static_nticks;
static void (*world_static_sink)(const char *,int);
static char *world_static_buffer;static size_t world_static_used,world_static_capacity;
static int world_static_now;static uint64_t world_static_tick,world_static_rows,world_static_dropped;
/* The spaces a destination is composed through (lockstep_world_hash.h WORLD_STATIC; e8a4a0 -> e8a110 -> 0x3dde10 per link): every
 * U::Zone (temp zones too), U::Sector, U::Cluster and U::Highway, whatever their controller. */
static int world_static_space(unsigned type) {return type==0x2b66080u || type==0x2b1ea48u || type==0x2aa2498u || type==0x2b091e0u;}
static int world_static_add(uint64_t tick) {
    if(!tick || world_static_nticks>=WORLD_STATIC_TICKS) return 0;
    for(unsigned i=0;i<world_static_nticks;i++) if(world_static_ticks[i]==tick) return 1;
    world_static_ticks[world_static_nticks++]=tick;return 1;
}
/* For a NavigationController's object (controller+0x30: the pathing agent's two banks, 0x1a0 apart), both banks' first
 * 0x60 bytes in memory order (the six vectors the census hashes 12 bytes of, here all 16) and the read selector:
 * ' sel=N bank0=<hex> bank1=<hex>', or '' for any other controller. [j1-335/w1z151: the ships' timed transforms differ
 * in rotation only on the joiner while their published poses and hashed bank lanes are equal.] */
#define WORLD_STATIC_NAV_VTABLE 0x2c51158u
static void world_static_banks(unsigned char *object,char *out,size_t capacity) {
    static const char digits[]="0123456789abcdef";unsigned char *controller=NULL,*slots=NULL,bank[0x60];uintptr_t vtable=0;uint32_t sel=9;
    out[0]=0;
    if(!world_hash_reader(object+0x200,&controller,8) || !controller || !world_hash_reader(controller,&vtable,8) ||
       vtable!=(uintptr_t)X4P(WORLD_STATIC_NAV_VTABLE) || !world_hash_reader(controller+0x30,&slots,8) || !slots) return;
    (void)world_hash_reader(X4P(0x38f4ee4),&sel,4);
    size_t at=(size_t)snprintf(out,capacity," sel=%u",sel);
    for(unsigned b=0;b<2u && at+8+0x60*2<capacity;b++) {
        at+=(size_t)snprintf(out+at,capacity-at," bank%u=",b);
        if(!world_hash_reader(slots+(size_t)b*0x1a0u,bank,sizeof(bank))) {out[at++]='x';out[at]=0;continue;}
        for(unsigned j=0;j<sizeof(bank);j++) {out[at++]=digits[bank[j]>>4];out[at++]=digits[bank[j]&15];}
        out[at]=0;
    }
}
static void world_static_row(const world_hash_item *item,unsigned char *object) {
    if(world_static_used+1024u>world_static_capacity) {
        size_t want=world_static_capacity?world_static_capacity*2u:(size_t)1<<22;char *grown=realloc(world_static_buffer,want);
        if(!grown) {++world_static_dropped;return;}
        world_static_buffer=grown;world_static_capacity=want;
    }
    uint32_t current=0;(void)world_hash_reader(X4P(WORLD_STATIC_VIEW_INDEX),&current,4);
    static const char digits[]="0123456789abcdef";char pose[2][0x40*2+1];
    for(unsigned rel=0;rel<2u;rel++) {
        unsigned char *published=NULL,bytes[0x40];
        if(!world_hash_reader(object+0xe0+(size_t)((current^rel)&1u)*0x80u+0x28u,&published,8) || !published) {strcpy(pose[rel],"-");continue;}
        if(!world_hash_reader(published,bytes,sizeof(bytes))) {strcpy(pose[rel],"x");continue;}
        for(unsigned j=0;j<sizeof(bytes);j++) {pose[rel][2*j]=digits[bytes[j]>>4];pose[rel][2*j+1]=digits[bytes[j]&15];}
        pose[rel][2*sizeof(bytes)]=0;
    }
    char banks[16+2*(8+0x60*2)];world_static_banks(object,banks,sizeof(banks));
    int n=snprintf(world_static_buffer+world_static_used,world_static_capacity-world_static_used,
        "[X4LAN] NATIVE_GATE WORLD_STATIC tick=%llu id=%016llx type=%x parent=%016llx created=%u view=%u pose0=%s pose1=%s%s\r\n",
        (unsigned long long)world_static_tick,(unsigned long long)item->saved,item->type,(unsigned long long)item->parent,
        (unsigned)(item->saved>>63),current,pose[0],pose[1],banks);
    if(n>0 && (size_t)n<world_static_capacity-world_static_used) {world_static_used+=(size_t)n;++world_static_rows;} else ++world_static_dropped;
}
/* A temp zone without a parent counts as gone (jsn19, 26 Nov): X4 has detached it and deletes it later (the session's four
 * temp zones of ticks ~570 were detached by 2400 and gone by 3000). It is in no save, so a hot joiner has none (its row of
 * that ID is a gone object's): the census at the join's T+1 parted on them alone until the next capture. Every client counts
 * such a zone as gone, Windows and Linux alike. */
#define WORLD_DEAD_ZONE_TYPE 0x2b66080u
static uint64_t world_hash_dead_zones;
/* Only a zone made at runtime (a created key, bit 63): X4 makes and drops temp zones as ships travel; a saved zone without a
 * parent is the census fixtures' top level, not a dead one. */
static int world_dead_zone(unsigned type,const void *parent,uint64_t saved) {return type==WORLD_DEAD_ZONE_TYPE && !parent && (saved>>63);}
/* The raw health of the bytes just hashed (the health domain: the hull double, then the shield text: 'none' or 16 hex digits of
 * the value, 16 of the changed time, ...). Reads the hash's own input, nothing of the world. */
static int world_raw_hex(const unsigned char *text,uint64_t *out) {
    uint64_t v=0;
    for(unsigned i=0;i<16u;i++) {
        const unsigned c=text[i];
        if(c>='0' && c<='9') v=v<<4|(c-'0');else if(c>='a' && c<='f') v=v<<4|(c-'a'+10u);else return 0;
    }
    *out=v;return 1;
}
static void world_raw_health(world_hash_item *item,const world_hash_data *health) {
    if(health->length<8) return;
    memcpy(&item->raw_hull,health->data,8);item->raw=1;
    if(health->length>=40 && world_raw_hex(health->data+8,&item->raw_shield) && world_raw_hex(health->data+24,&item->raw_shield_changed)) item->raw=3;
}
static int world_hash_record(world_hash_item *item,world_hash_data data[WORLD_HASH_DOMAINS],unsigned char *object) {
    world_hash_stage="topology";
    item->type=item->flags=item->ctl=0;item->parent=0;item->nav_raw_length=0;
    item->raw=0;item->raw_hull=item->raw_shield=item->raw_shield_changed=0;
    if(object) {
        uintptr_t vt=0;unsigned char *up=NULL;
        if(world_hash_reader(object,&vt,8) && vt>=(uintptr_t)image && vt<(uintptr_t)(X4P(0x6fa9000)) &&
           world_hash_reader(object+0x70,&up,8) && world_dead_zone((unsigned)(X4R(vt)),up,item->saved)) {++world_hash_dead_zones;object=NULL;}
    }
    if(object) {
        uint64_t id;uintptr_t vtable;unsigned char *parent;unsigned classes,mode;
        if(!world_hash_reader(object,&vtable,8) || vtable<(uintptr_t)image || vtable>=(uintptr_t)(X4P(0x6fa9000)) ||
           !world_hash_reader(object+8,&id,8) || id!=item->runtime || !world_hash_reader(object+0x70,&parent,8) ||
           !world_hash_reader(object+0x68,&mode,4)) return 0;
        item->type=(unsigned)(X4R(vtable));item->flags=1;classes=world_class_flags(vtable);
        if(classes&0x80000000u) {item->flags|=32;++world_hash_class_unknown;}
        if(parent) {
            uint64_t parent_id;if(!world_hash_reader(parent+8,&parent_id,8)) return 0;
            item->parent=world_hash_reference(parent_id,&item->flags);
        }
        if(!world_hash_add(&data[0],&mode,4) || !world_hash_read(&data[0],object+0xd3,1) ||
           !world_hash_read(&data[3],object+0x1ec,4)) return 0;
        if(classes&1) {
            world_hash_stage="health";
            char shield[192];item->flags|=2;
            if(!world_hash_read(&data[1],object+0x280,8) || !shield_state_at(object,shield,shield_canonical?&shield_canonical_now:NULL) ||
               !world_hash_add(&data[1],shield,(unsigned)strlen(shield))) return 0;
            world_raw_health(item,&data[1]);
        }
        if(classes&2) {
            unsigned char *controller;item->flags|=4;
            if(!world_hash_reader(object+0x200,&controller,8) || !world_hash_motion(object,controller,&data[2],&data[3],&item->flags,item)) return 0;
        }
        world_hash_stage="identity_recheck";
        if(!world_hash_reader(object+8,&id,8) || id!=item->runtime) return 0;
        ++world_hash_alive;
        if(item->flags&8) ++world_hash_motion_unknown;
        if(world_static_now && ((item->flags&8) || (classes&4u) || world_static_space(item->type))) world_static_row(item,object);   /* 4: class 73 (0x49), the controllables */
        if(item->flags&16) ++world_hash_parent_unknown;
    }
    /* Absence, class and reference coverage are part of every domain. */
    for(unsigned domain=0;domain<WORLD_HASH_DOMAINS;domain++)
        if(!world_hash_add(&data[domain],&item->type,4) || !world_hash_add(&data[domain],&item->flags,4) ||
           !world_hash_add(&data[domain],&item->parent,8)) return 0;
    return 1;
}
static int world_hash_compare(const void *a,const void *b) {
    uint64_t x=((const world_hash_item*)a)->saved,y=((const world_hash_item*)b)->saved;
    return x<y?-1:x>y;
}
static int created_take_rows(const uint64_t *keys,uint32_t nkeys,world_hash_item *items,unsigned *count,unsigned capacity);
static uint64_t world_hash_rows_taken;
static unsigned world_hash_rows_left_out;   /* a joiner's rows of the session's created objects that its join save did not hold */
static int world_hash_init(void) {
    if(!world_identities || world_identity_count<=0 || world_identity_count>WORLD_IDENTITY_CAPACITY/2 ||
       !hash_ok(X4P(0xced70),32,"de126e38d2532250fc386f851f355cdb4812bf6b4507ace0549728e27505f268") || !dock_state_pins()) return 0;
    unsigned count=(unsigned)world_identity_count;
    /* A hot joiner's rows come from the join save, the living objects it holds only; the session also keeps rows for the snapshot
     * and created objects gone since, and for objects the save left out, which the package carries (GONE, lockstep_join.h
     * join_capture_gone): runtime 0, absent. */
    const uint64_t *gone=NULL;const uint32_t ngone=join_gone_keys(&gone);unsigned gone_created=0;
    for(uint32_t i=0;i<ngone;i++) if(gone[i]>>63) ++gone_created;
    world_hash_gone_added=world_hash_gone_dupes=0;
    world_hash_items=VirtualAlloc(NULL,sizeof(*world_hash_items)*count,MEM_COMMIT|MEM_RESERVE,PAGE_READWRITE);
    if(!world_hash_items) return 0;
    SESSION_BUFFER(world_hash_items);SESSION_BUFFER(world_hash_changed);SESSION_BUFFER(world_hash_created);   /* gate.release */
    for(unsigned i=0;i<WORLD_IDENTITY_CAPACITY;i++) if(world_identities[i].runtime) {
        if(world_hash_count==count) return 0;
        world_hash_items[world_hash_count++]=(world_hash_item){.runtime=world_identities[i].runtime,.saved=world_identities[i].saved};
    }
    if(world_hash_count!=count) return 0;
    qsort(world_hash_items,count,sizeof(*world_hash_items),world_hash_compare);
    /* A row the joiner has itself stays its own (GONE carries every saved row of the session, most of them the joiner's too);
     * the table grows by the rows it lacks only. */
    unsigned missing=0;
    for(uint32_t i=0;i<ngone;i++) if(!(gone[i]>>63)) {
        const world_hash_item key={.saved=gone[i]};
        if(bsearch(&key,world_hash_items,count,sizeof(*world_hash_items),world_hash_compare)) ++world_hash_gone_dupes;else ++missing;
    }
    if(missing) {
        world_hash_item *grown=VirtualAlloc(NULL,sizeof(*grown)*(count+missing),MEM_COMMIT|MEM_RESERVE,PAGE_READWRITE);
        if(!grown) return 0;
        memcpy(grown,world_hash_items,sizeof(*grown)*count);VirtualFree(world_hash_items,0,MEM_RELEASE);world_hash_items=grown;
        for(uint32_t i=0;i<ngone;i++) if(!(gone[i]>>63)) {
            const world_hash_item key={.saved=gone[i]};
            if(bsearch(&key,world_hash_items,count,sizeof(*world_hash_items),world_hash_compare)) continue;
            world_hash_items[world_hash_count++]=(world_hash_item){.runtime=0,.saved=gone[i]};++world_hash_gone_added;
        }
    }
    world_hash_changed=VirtualAlloc(NULL,sizeof(*world_hash_changed)*(world_hash_count+WORLD_HASH_CREATED_MAX),MEM_COMMIT|MEM_RESERVE,PAGE_READWRITE);
    if(!world_hash_changed) return 0;
    world_hash_stage="gone_rows";
    if(gone_created && !created_enabled()) return 0;
    count=world_hash_count;
    qsort(world_hash_items,count,sizeof(*world_hash_items),world_hash_compare);
    for(unsigned i=1;i<count;i++) if(world_hash_items[i-1].saved==world_hash_items[i].saved) return 0;
    if(created_enabled()) {
        /* Created rows sort after every saved row: the high bit is theirs. */
        world_hash_stage="created_saved_range";
        if(world_hash_items[count-1].saved>>63) return 0;
        world_hash_created=VirtualAlloc(NULL,sizeof(*world_hash_created)*WORLD_HASH_CREATED_MAX,MEM_COMMIT|MEM_RESERVE,PAGE_READWRITE);
        if(!world_hash_created || gone_created>WORLD_HASH_CREATED_MAX) return 0;
        for(uint32_t i=0;i<ngone;i++) if(gone[i]>>63) {
            if(created_runtime_of(gone[i])) {++world_hash_gone_dupes;continue;}   /* a created object the joiner has */
            world_hash_created[world_hash_created_count++]=(world_hash_item){.runtime=0,.saved=gone[i]};++world_hash_gone_added;
        }
        /* A hot joiner: the rows of the created objects the session's census held at T, taken now, so that one that dies before this
         * process's first capture keeps its row as on the session (a capture adds only what it finds present). j1-351: four such
         * objects, the joiner's total four short at 900 and the replay digest apart from there with the census equal. */
        const uint64_t *rows=NULL;const uint32_t nrows=join_row_keys(&rows);
        world_hash_stage="joiner_rows";
        if(nrows) {
            const int taken=created_take_rows(rows,nrows,world_hash_created,&world_hash_created_count,WORLD_HASH_CREATED_MAX);
            if(taken<0) return 0;
            world_hash_rows_taken=(uint64_t)taken;
        }
        /* ...and the ones the join save left out. hq32 (17 Nov, a join 100 s into a session with a battle): the session held
         * 16 created objects at T that the joiner did not have (ATTN's missing count; the session's capture at T+1 found
         * them present, the capture 510 ticks later did not), so the joiner was 16 rows short for good and the world state
         * of the declared digest stayed apart with every common object equal. Each gets an absent row, as a gone object:
         * the session's row reads the same once its object has left the map. */
        world_hash_rows_left_out=0;
        for(uint32_t i=0;i<nrows;i++) if(rows[i] && !created_runtime_of(rows[i])) {
            if(world_hash_created_count>=WORLD_HASH_CREATED_MAX) return 0;
            world_hash_created[world_hash_created_count++]=(world_hash_item){.runtime=0,.saved=rows[i]};++world_hash_rows_left_out;
        }
        if(world_hash_created_count>1) qsort(world_hash_created,world_hash_created_count,sizeof(*world_hash_created),world_hash_compare);
    }
    if(BCryptOpenAlgorithmProvider(&world_sha_algorithm,BCRYPT_SHA256_ALGORITHM,NULL,0)<0 ||
       BCryptCreateHash(world_sha_algorithm,&world_sha_row,NULL,0,NULL,0,BCRYPT_HASH_REUSABLE_FLAG)<0) return 0;
    for(unsigned i=0;i<WORLD_HASH_DOMAINS;i++) if(BCryptCreateHash(world_sha_algorithm,&world_sha_roots[i],NULL,0,NULL,0,BCRYPT_HASH_REUSABLE_FLAG)<0) return 0;
    return 1;
}
typedef void *(*world_hash_find_fn)(void *,uint64_t,unsigned);
static int created_capture_rows(world_hash_find_fn,void *,world_hash_item *,unsigned *,unsigned);
/* Saved rows first, then created rows; both runs are sorted by ID. */
/* Nav-only hash, DEFAULT OFF (native_gate_world_nav_stride = N; schema 2 only). The census folds the navigation
 * part of every object with a NavigationController (lockstep_world_nav.h) into its motion and timing roots, but
 * only every stride ticks: seeds 2222222 and 3333333 parted at capture ticks 100,200 and 86,100 with nothing else
 * differing, so the split sat somewhere in the 300 ticks before. Every capture keeps the indices of the items whose
 * navigation part it read; every N ticks world_nav_hash reads just those again, with the same capture, checks and
 * encoding as the census (bank phase unchanged, the object's identity rechecked), and hashes per item: saved key,
 * a marker (0 gone, 1 another controller, 2 navigation), then the canonical timing and motion tuples and the
 * encoding's flags. Nothing is written and no engine function but the object find is called. */
static unsigned *world_nav_index,world_nav_index_count,world_nav_index_capacity;
static uint64_t world_nav_hashes,world_nav_gone,world_nav_moved,world_nav_last_us,world_nav_max_us;
static const char *world_nav_stage="idle";
static BCRYPT_HASH_HANDLE world_sha_nav;
static int world_nav_index_rebuild(unsigned total);
/* The index a capture builds as it reads its items (in item order, the order world_nav_index_rebuild walks them at close: the same
 * list), so the close does not walk all ~553,000 items once more (a cache line each, 1-3 ms at the publish tick). It becomes
 * world_nav_index at close; without its buffer the close rebuilds as before. */
static unsigned *world_nav_build,world_nav_build_count,world_nav_build_capacity;
static int world_nav_build_ok;
static void world_nav_build_open(unsigned total) {
    world_nav_build_ok=0;world_nav_build_count=0;
    if(total>world_nav_build_capacity) {
        if(world_nav_build) VirtualFree(world_nav_build,0,MEM_RELEASE);
        world_nav_build_capacity=total+WORLD_HASH_CREATED_MAX;
        world_nav_build=VirtualAlloc(NULL,sizeof(*world_nav_build)*world_nav_build_capacity,MEM_COMMIT|MEM_RESERVE,PAGE_READWRITE);
        if(!world_nav_build) {world_nav_build_capacity=0;return;}
        SESSION_BUFFER(world_nav_build);SESSION_BUFFER(world_nav_index);   /* gate.release */
    }
    world_nav_build_ok=world_nav_build!=NULL;
}
static void world_nav_build_publish(void) {
    unsigned *index=world_nav_index,capacity=world_nav_index_capacity;
    world_nav_index=world_nav_build;world_nav_index_capacity=world_nav_build_capacity;world_nav_index_count=world_nav_build_count;
    world_nav_build=index;world_nav_build_capacity=index?capacity:0;world_nav_build_count=0;world_nav_build_ok=0;
}
static world_hash_item *world_hash_item_at(unsigned index) {
    return world_hash_created_count && index>=world_hash_count?&world_hash_created[index-world_hash_count]:&world_hash_items[index];
}
/* A dead object is gone for the census. X4's kill ends an object in the simulation (lifecycle +0xd3 = 2 once
 * KillRecursive is through, the same tick on every client) but the object leaves the ID map only when its last handle
 * is given up, and handles are also held by a client's own UI (its target elements, its messages). Two people, 14 Nov:
 * four U::AdSign objects, dead and parentless, still in client 2's map and gone from client 1's; inputs, IDs and the
 * pilot receipt equal, the census four objects apart from tick 34200 to the end of the session and the relay calling
 * it a desync for good. So the census asks through this find: a mapped object whose lifecycle is 2 is not there (its
 * row reads absent, a created one not yet in the census is not taken up). IDs are never recycled (lockstep_runtime_ids.h),
 * so when a client frees it does not matter. */
static world_hash_find_fn world_hash_find_raw;
static uint64_t world_hash_dead_skipped;
/* X4's camera anchor belongs to each client's own view, so the census reads it, and what hangs under it, as absent.
 * The anchor is Universe+0x428, the save's <cameraanchor>: a U::Scene of camera_anchor_scene_macro with the HUD's
 * ui_screen_positions under it. The camera views connect it under what the player watches:
 * SetPlayerCameraTargetView 0x1b9230 -> 0x9faad0 passes &Universe+0x428 on (lea r8 at 0x9facc0), and 0x9f9fe0,
 * 0x9fa3f0 and 0x9fb120 do the same. So two clients that watch two ships hang it under two parents.
 * Evidence, run b6 (26 Nov): the showcase's observe battle, each player watching another ship in X4's target view. The
 * census was equal at 2,070 and parted at 2,100 in this one object: under the destroyer a3153 on client 1 (player 1
 * watched player 2's ship), under a Katana on client 2. At 2,370, after the next watch, it was under the Xenon corvette
 * and the Xenon destroyer.
 * The anchor is read at every capture part. An object is left out when it, its parent or its grandparent is the anchor.
 * Linux: the same rule at Universe+0x448 (gate_world.h). */
#define WORLD_UNIVERSE 0x3d198f8u          /* g_Universe */
#define WORLD_CAMERA_ANCHOR 0x428u         /* Universe: the camera anchor scene */
#define WORLD_VIEW_DEPTH 3u                /* the anchor, its children and theirs */
static unsigned char *world_view_anchor;   /* the capture part's camera anchor; NULL: none */
static uint64_t world_view_left;
static void world_view_anchor_read(void) {
    unsigned char *universe=NULL,*anchor=NULL;
    world_view_anchor=image && world_hash_reader(X4P(WORLD_UNIVERSE),&universe,8) && universe &&
        world_hash_reader(universe+WORLD_CAMERA_ANCHOR,&anchor,8)?anchor:NULL;
}
static int world_view_local(unsigned char *object) {
    unsigned char *at=object;
    for(unsigned depth=0;at && depth<WORLD_VIEW_DEPTH;depth++) {
        if(at==world_view_anchor) return 1;
        if(depth+1<WORLD_VIEW_DEPTH && !world_hash_reader(at+0x70,&at,8)) return 0;
    }
    return 0;
}
static void *world_hash_find_live(void *map,uint64_t id,unsigned mode) {
    unsigned char *object=world_hash_find_raw?world_hash_find_raw(map,id,mode):NULL,life=0;
    if(object && world_hash_reader(object+0xd3,&life,1) && life==2) {++world_hash_dead_skipped;return NULL;}
    if(object && world_view_anchor && world_view_local(object)) {++world_view_left;return NULL;}
    return object;
}
/* A capture runs in three phases: world_capture_open (the checks, the created rows taken up, the counters), world_capture_run
 * (items [next, end) at one tick: the bank phase, the guarded reads, the per-item hashes, the roots' input) and
 * world_capture_close (the watches, the bank phase after, the roots, the state). world_hash_capture_with runs the three at one
 * tick and gives the bytes it always gave. The spread census (below) opens at its first tick and reads a part of the items at
 * every tick up to its publish tick: the same items in the same order into the same roots. */
static world_hash_find_fn world_capture_find;   /* the open capture's find (world_hash_find_live over world_hash_find_raw) */
static unsigned world_capture_total,world_capture_next,world_capture_watch;
static uint64_t world_capture_last;             /* the tick of the open capture's latest part */
static int world_capture_is_open;
static int world_capture_shield_time(void) {
    if(!shield_canonical) return 1;
    world_hash_stage="shield_time";
    void **tls=*(void***)((unsigned char*)NtCurrentTeb()+0x58);
    return tls && tls[0] && read_local((unsigned char*)tls[0]+0x300,&shield_canonical_now,8) && isfinite(shield_canonical_now);
}
/* Discards an open capture: its roots start empty again (a reusable hash resets at its finish); the items keep the hashes of the
 * parts already read, which only the next capture's changed= count sees. */
static void world_capture_discard(void) {
    if(!world_capture_is_open) return;
    unsigned char scratch[32];
    for(unsigned d=0;d<WORLD_HASH_DOMAINS;d++) if(world_sha_roots[d]) BCryptFinishHash(world_sha_roots[d],scratch,32,0);
    world_capture_is_open=0;
}
static void world_record_join(void);   /* below: the census record's writer reads the published capture until it is done */
static int world_capture_open(uint64_t tick,unsigned schema,world_hash_find_fn find,int spread) {
    world_record_join();
    world_capture_discard();
    world_hash_find_raw=find;world_capture_find=world_hash_find_live;
    world_hash_stage="schema";
    if((schema!=1 && schema!=2) || (world_hash_scans && schema!=world_hash_schema)) return 0;
    world_static_now=0;world_static_used=0;world_static_tick=tick;
    for(unsigned i=0;i<world_static_nticks;i++) if(world_static_ticks[i]==tick) world_static_now=1;
    /* The per-item observers (motion watch zones, hybrid census) and WORLD_STATIC rows describe one tick: no spread with them. */
    if(spread && (world_static_nticks || world_hash_member_note || world_hash_after_item)) {world_hash_stage="spread_observers";return 0;}
    world_hash_schema=schema;
    if(!world_capture_shield_time()) return 0;
    world_hash_stage="nav_layout_pins";
    if(schema==2 && !world_nav_layout_pins()) return 0;
    world_hash_stage="initialization";
    if(!world_hash_items && !world_hash_init()) return 0;
    void *map=*(void**)(X4P(0x6cf1500));if(!map || world_hash_failures || (world_hash_scans && tick<=world_hash_tick)) return 0;
    world_view_anchor_read();
    if(world_hash_created) {
        world_hash_stage="created_rows";
        if(!created_capture_rows(world_capture_find,map,world_hash_created,&world_hash_created_count,WORLD_HASH_CREATED_MAX)) return 0;
    }
    world_capture_total=world_hash_count+world_hash_created_count;world_capture_next=world_capture_watch=0;world_capture_last=tick;
    world_hash_changes=world_hash_alive=world_hash_class_unknown=world_hash_motion_unknown=world_hash_parent_unknown=0;
    if(schema==2) world_nav_build_open(world_capture_total);
    world_capture_is_open=1;
    return 1;
}
/* Items [next, end) at tick. A part that is not the last checks the bank phase after itself; the last part's is close's. */
static int world_capture_run(uint64_t tick,unsigned end) {
    const world_hash_find_fn find=world_capture_find;const unsigned total=world_capture_total;
    world_hash_stage="capture_order";
    if(!world_capture_is_open || end<world_capture_next || end>total || tick<world_capture_last) return 0;
    if(tick!=world_capture_last) {   /* a later part: the shield clock of its own tick */
        if(!world_capture_shield_time()) return 0;
        world_capture_last=tick;
    }
    world_hash_stage="initialization";
    void *map=*(void**)(X4P(0x6cf1500));if(!map) return 0;
    world_view_anchor_read();
    world_hash_stage="bank_phase_before";
    if(!world_banks_read(&world_banks_before)) return 0;
    /* Aggregate buffers contain only savedID + per-domain SHA, little endian. */
    unsigned char aggregate[WORLD_HASH_DOMAINS][40960];unsigned used=0,watch=world_capture_watch;
    for(unsigned i=world_capture_next;i<end;i++) {
        world_hash_item *item=world_hash_item_at(i);unsigned char previous[WORLD_HASH_DOMAINS][32];
        unsigned char previous_raw[WORLD_NAV_RAW_BYTES],previous_raw_length=item->nav_raw_length;
        memcpy(previous_raw,item->nav_raw,sizeof(previous_raw));
        world_hash_failure_id=item->saved;
        memcpy(previous,item->hash,sizeof(previous));world_hash_data data[WORLD_HASH_DOMAINS]={0};
        unsigned char *object=item->runtime?find(map,item->runtime,4):NULL;   /* runtime 0: a joiner's row of a gone object */
        if(!world_hash_record(item,data,object)) return 0;
        if(world_hash_member_note) world_hash_member_note(tick,item,object);
        if(data[3].length<16 || data[3].length-16>WORLD_TIMING_BYTES) {world_hash_stage="timing_schema";return 0;}
        item->timing_length=(unsigned char)(data[3].length-16);
        memcpy(item->timing,data[3].data,item->timing_length);
        /* Retain the exact canonical bytes used in this scan, never a later
         * reread which could diagnose a different state than the SHA record. */
        if(watch<world_hash_watch_count && world_hash_watches[watch].saved==item->saved) {
            world_hash_watches[watch].runtime=item->runtime;world_hash_watches[watch].object=object;
            memcpy(world_hash_watches[watch].data,data,sizeof(data));++watch;
        }
        for(unsigned d=0;d<WORLD_HASH_DOMAINS;d++) {
            if(BCryptHashData(world_sha_row,data[d].data,data[d].length,0)<0 || BCryptFinishHash(world_sha_row,item->hash[d],32,0)<0) return 0;
            memcpy(aggregate[d]+used,&item->saved,8);memcpy(aggregate[d]+used+8,item->hash[d],32);
        }
        if(world_hash_after_item) world_hash_after_item(tick,item,object);
        if(world_nav_build_ok && item->nav_raw_length==WORLD_NAV_RAW_BYTES) world_nav_build[world_nav_build_count++]=i;
        used+=40;
        if(!world_hash_scans || memcmp(previous,item->hash,sizeof(previous)) || previous_raw_length!=item->nav_raw_length ||
           memcmp(previous_raw,item->nav_raw,item->nav_raw_length)) world_hash_changed[world_hash_changes++]=i;
        if(used==sizeof(aggregate[0]) || i+1==end) {
            for(unsigned d=0;d<WORLD_HASH_DOMAINS;d++) if(BCryptHashData(world_sha_roots[d],aggregate[d],used,0)<0) return 0;
            used=0;
        }
    }
    world_capture_watch=watch;world_capture_next=end;
    if(end<total) {
        world_hash_stage="bank_phase_after";
        if(!world_banks_read(&world_banks_after) || memcmp(&world_banks_before,&world_banks_after,sizeof(world_banks_before))) return 0;
    }
    return 1;
}
static int world_capture_close(uint64_t tick) {
    const unsigned total=world_capture_total,schema=world_hash_schema;
    world_hash_stage="capture_order";
    if(!world_capture_is_open || world_capture_next!=total) return 0;
    world_capture_is_open=0;
    if(world_capture_watch!=world_hash_watch_count) {world_hash_failure_id=world_hash_watches[world_capture_watch].saved;world_hash_stage="watch_identity_missing";return 0;}
    world_hash_stage="bank_phase_after";
    if(!world_banks_read(&world_banks_after) || memcmp(&world_banks_before,&world_banks_after,sizeof(world_banks_before))) return 0;
    char roots[WORLD_HASH_DOMAINS][65];unsigned char raw[32];
    for(unsigned d=0;d<WORLD_HASH_DOMAINS;d++) {if(BCryptFinishHash(world_sha_roots[d],raw,32,0)<0) return 0;hex32(raw,roots[d]);}
    world_hash_tick=tick;++world_hash_scans;world_hash_failure_id=0;world_hash_stage="complete";
    if(world_static_now && world_static_sink && world_static_used) world_static_sink(world_static_buffer,(int)world_static_used);
    world_static_now=0;world_static_used=0;
    if(schema==2) {
        if(world_nav_build_ok && world_capture_next==total) world_nav_build_publish();
        else if(!world_nav_index_rebuild(total)) return 0;
    }
    /* objects counts saved plus created rows; created= appears only when
     * created identities are enabled, so default captures are unchanged. */
    char created[32]="";if(world_hash_created) snprintf(created,sizeof(created)," created=%u",world_hash_created_count);
    snprintf(world_hash_state,sizeof(world_hash_state),"WORLD_IMPORTED_%u:%llu:%u:%s:%s:%s:%s",schema,(unsigned long long)tick,total,roots[0],roots[1],roots[2],roots[3]);
    snprintf(world_hash_summary,sizeof(world_hash_summary),"tick=%llu objects=%u present=%u changed=%u unknown_class=%u unknown_motion=%u unknown_references=%u%s state=%s",
        (unsigned long long)tick,total,world_hash_alive,world_hash_changes,world_hash_class_unknown,world_hash_motion_unknown,world_hash_parent_unknown,created,world_hash_state);
    return 1;
}
static uint64_t world_spread_cancels;   /* spread cycles dropped by a full capture or a new cycle (none in a session) */
static int world_hash_capture_with(uint64_t tick,unsigned schema,world_hash_find_fn find) {
    if(world_capture_is_open) ++world_spread_cancels;
    const int ok=world_capture_open(tick,schema,find,0) && world_capture_run(tick,world_capture_total) && world_capture_close(tick);
    if(!ok) world_capture_discard();
    return ok;
}
static int world_hash_capture(uint64_t tick,unsigned schema) {
    return world_hash_capture_with(tick,schema,(world_hash_find_fn)(X4P(0xced70)));
}
/* Spread census, ON BY DEFAULT in sessions (native_gate_world_hash_spread = K ticks; tools/dev/native_gate_defaults.lua; the probe's
 * world hash block). A stride capture reads ~553,000 objects in one step, 0.75-0.9 s on the development PC (full-G6,
 * reports/LOCKSTEP-CENSUS-20261028.txt): every client stalls every 1800 ticks (60 s), as long as the slowest PC does. With K the
 * capture published at stride tick P is read in parts over the ticks first = max(2, P-K+1) .. P: at tick t up to item
 * total*(t-first+1)/(P-first+1), in the capture's order, into the same four roots; the state (WORLD_IMPORTED_n:P:total:roots) is
 * published at P. The item list is the one the cycle opened with (created rows are taken up at first, as a full capture takes them
 * up at its tick). Each object is read at its part's tick, the same tick on every client, so every client publishes the same state;
 * it is not an instantaneous snapshot of P: a change after an object's part shows in the next cycle. Tick 1 stays a full capture.
 * finish (the probe: a hot join's save tick T, which every client of the session knows from the SAVE_AT it applied) reads the rest
 * at once and publishes at T, so the state the join package takes at T is complete; the joiner, whose first frame comes after
 * first, opens no cycle until the next one, like the session. A spread cycle refuses the per-item observers and WORLD_STATIC. */
static uint64_t world_spread_first,world_spread_publish,world_spread_cycles,world_spread_early,world_spread_parts;
static uint64_t world_spread_part_us,world_spread_part_max_us,world_spread_cycle_max_us,world_spread_sum_us,world_spread_cycle_us;
static int world_spread_step(uint64_t tick,uint64_t first,uint64_t publish,int finish,unsigned schema,world_hash_find_fn find,int *published) {
    *published=0;
    LARGE_INTEGER start;QueryPerformanceCounter(&start);
    world_hash_stage="spread_cycle";
    if(first<2 || publish<first || tick<first || tick>publish) return 0;
    if(tick==first) {
        if(world_capture_is_open) ++world_spread_cancels;
        if(!world_capture_open(tick,schema,find,1)) {world_capture_discard();return 0;}
        world_spread_first=first;world_spread_publish=publish;world_spread_sum_us=0;
    } else if(!world_capture_is_open || world_spread_first!=first || world_spread_publish!=publish || schema!=world_hash_schema) return 0;
    const uint64_t total=world_capture_total,span=publish-first+1;
    const unsigned end=finish || tick==publish?(unsigned)total:(unsigned)(total*(tick-first+1)/span);
    if(!world_capture_run(tick,end)) {world_capture_discard();return 0;}
    if(end==total) {
        if(!world_capture_close(tick)) return 0;
        *published=1;++world_spread_cycles;if(tick!=publish) ++world_spread_early;
    }
    LARGE_INTEGER stop,frequency;QueryPerformanceCounter(&stop);QueryPerformanceFrequency(&frequency);
    const uint64_t us=frequency.QuadPart?(uint64_t)((stop.QuadPart-start.QuadPart)*1000000/frequency.QuadPart):0;
    ++world_spread_parts;world_spread_part_us=us;if(us>world_spread_part_max_us) world_spread_part_max_us=us;
    world_spread_sum_us+=us;
    if(*published) {world_spread_cycle_us=world_spread_sum_us;if(world_spread_sum_us>world_spread_cycle_max_us) world_spread_cycle_max_us=world_spread_sum_us;}
    return 1;
}
/* WORLD_HASH_SPREAD: cycles published (early: at a join's save tick), parts read, the last part's and the longest part's time, the
 * last cycle's and the longest cycle's summed time (what one full capture costs this PC), the open cycle, and the rows read absent
 * as the camera anchor's (view_left, world_view_local). */
static int world_spread_status(char *out,size_t capacity) {
    return snprintf(out,capacity,"cycles=%llu early=%llu cancels=%llu parts=%llu part_us=%llu max_part_us=%llu cycle_us=%llu max_cycle_us=%llu "
        "open=%d first=%llu publish=%llu next=%u/%u view_left=%llu",
        (unsigned long long)world_spread_cycles,(unsigned long long)world_spread_early,(unsigned long long)world_spread_cancels,
        (unsigned long long)world_spread_parts,(unsigned long long)world_spread_part_us,(unsigned long long)world_spread_part_max_us,
        (unsigned long long)world_spread_cycle_us,(unsigned long long)world_spread_cycle_max_us,world_capture_is_open,
        (unsigned long long)world_spread_first,(unsigned long long)world_spread_publish,world_capture_next,world_capture_total,
        (unsigned long long)world_view_left);
}
/* Census record, ON BY DEFAULT in sessions (native_gate_world_record = N files, 1..16, default 8; tools/dev/native_gate_defaults.lua; the
 * probe's world hash block). Live game rk8 (24 Nov 2026, two PCs, two players in two sectors): the census's motion root alone
 * differed at the publications of 19800 and 21600 and agreed again at 23400, every other part of every digest equal; a play
 * session logs the four roots only, so the object could not be named, and the session could not be run again (a rerun from
 * its input journal is not the same game: the people's own UIs took shared IDs that unattended clients do not). So every
 * client writes, after each published capture but the first, the rows of the objects whose hashes changed since the capture
 * before (world_hash_changed; about 17,000 of 541,000 in that game) into one of N files beside its log,
 * <profile>/x4lan-census-<k>.txt with k = the capture's number mod N (the last N captures are kept): the header
 * "WORLD_RECORD_2 tick=T objects=O changed=C rows=R state=S", then one fixed-width row per object: saved key, type (vtable
 * RVA), flags, parent key and the first 8 bytes of each domain hash (topology, health, motion, timing), as the world pages
 * print them, then (record 2, log-1 12 Dec: desync-9's hull split showed only as a hash) the raw health the health hash took:
 * the hull double's bits, the shield value's bits and its changed time's bits ('-' x16 where the object has none).
 * Record 1 (before 12 Dec) is the same without those three fields (120 bytes a row); the readers take both. x4ls collects the files with the log; tools/dev/census_record_diff.py names, at the first capture two clients
 * disagree on, every object that differs and in which domains (one that changed on one client only differs as well: the
 * capture before agreed). Read-only: written from the hashes the capture holds, nothing of the world is read again, no draw;
 * about 2 MB once per stride (one write per 1800 ticks), made and written on a writer thread (world_record_write below). A failure
 * is counted and logged, never a stop. */
#define WORLD_RECORD_KEEP_MAX 16u
#define WORLD_RECORD_ROW 171u          /* 16+1+8+1+8+1+16+4*(1+16)+3*(1+16)+1 */
#define WORLD_RECORD_ROWS_MAX 131072u  /* a capture with more changed objects (tick 1: all of them) keeps the first rows */
static WCHAR world_record_prefix[MAX_PATH];
static unsigned world_record_keep,world_record_prefix_length;
static uint64_t world_record_writes,world_record_failures,world_record_last_rows,world_record_last_bytes,world_record_last_us,world_record_max_us;
static const char *world_record_stage="off";
/* A full record (5 Dec, run d8): the next published capture writes every object, into <prefix>f.txt instead of its slot, even a
 * client's first capture (a joiner's T+1, which the slots never hold: its rows would be every object). A join sets it on the
 * saver (its join save done) and on the joiner (its admission), so both write their T+1 census whole and census_record_diff
 * names the objects a joiner starts apart on. One file of about 64 MB per join. */
static volatile LONG world_record_full_next;
static uint64_t world_record_full_writes;
static void world_record_hex(char *out,uint64_t value,unsigned digits) {
    static const char h[]="0123456789abcdef";
    for(unsigned i=0;i<digits;i++) out[i]=h[(value>>(4*(digits-1-i)))&15u];
}
/* One object's row (WORLD_RECORD_ROW bytes, newline included). */
static void world_record_row(const world_hash_item *item,char *out) {
    static const char h[]="0123456789abcdef";
    world_record_hex(out,item->saved,16);out[16]=' ';world_record_hex(out+17,item->type,8);out[25]=' ';
    world_record_hex(out+26,item->flags,8);out[34]=' ';world_record_hex(out+35,item->parent,16);
    char *p=out+51;
    for(unsigned d=0;d<WORLD_HASH_DOMAINS;d++) {
        *p++=' ';
        for(unsigned j=0;j<8u;j++) {*p++=h[item->hash[d][j]>>4];*p++=h[item->hash[d][j]&15u];}
    }
    const uint64_t raw[3]={item->raw_hull,item->raw_shield,item->raw_shield_changed};
    for(unsigned k=0;k<3u;k++) {
        *p++=' ';
        if(item->raw&(k?2u:1u)) world_record_hex(p,raw[k],16);else memset(p,'-',16);
        p+=16;
    }
    *p='\n';
}
/* The record of the last published capture into buffer: its length, 0 when it does not fit (rows: the rows written). */
static __attribute__((unused)) size_t world_record_text(char *buffer,size_t capacity,unsigned *rows) {   /* the record as one text (tests; the writer makes the same bytes) */
    const unsigned total=world_hash_count+world_hash_created_count,n=world_hash_changes<WORLD_RECORD_ROWS_MAX?world_hash_changes:WORLD_RECORD_ROWS_MAX;
    int head=snprintf(buffer,capacity,"WORLD_RECORD_2 tick=%llu objects=%u changed=%u rows=%u state=%s\n",(unsigned long long)world_hash_tick,
        total,world_hash_changes,n,world_hash_state);
    if(head<=0 || (size_t)head+(size_t)n*WORLD_RECORD_ROW>capacity) return 0;
    for(unsigned i=0;i<n;i++) world_record_row(world_hash_item_at(world_hash_changed[i]),buffer+head+(size_t)i*WORLD_RECORD_ROW);
    *rows=n;return (size_t)head+(size_t)n*WORLD_RECORD_ROW;
}
/* gate.world_record(prefix, N): the files' path prefix (UTF-8; <prefix><k>.txt) and how many to keep. */
static int world_record_arm(const char *prefix,unsigned keep) {
    if(!prefix || !*prefix || keep<1 || keep>WORLD_RECORD_KEEP_MAX) return 0;
    int n=MultiByteToWideChar(CP_UTF8,MB_ERR_INVALID_CHARS,prefix,-1,world_record_prefix,MAX_PATH-8);
    if(n<=1) {world_record_prefix[0]=0;return 0;}
    world_record_prefix_length=(unsigned)n-1;world_record_keep=keep;world_record_stage="armed";return 1;
}
/* The rows and the file are made on a writer thread, so the publish tick (the probe's part of the MoveWorker's step) only
 * hands the record over: about 3 ms less in that step (rk18: 15,500 rows, 1.9 MB). The thread reads the published capture's
 * items and changed list, which nothing changes before the next capture opens; world_capture_open (every capture opens there)
 * first waits for an unfinished record (world_record_join), as do the next record, its status, and the gate's stop. The status
 * counts a record when it is handed over (writes, rows, bytes; stage=queued, then written), a failed file at the join after
 * it (failures, stage=file); us is the publish tick's part. */
typedef struct {char *buffer;size_t head,length;unsigned rows;int full;WCHAR path[MAX_PATH],kpath[MAX_PATH];volatile LONG ok;} world_record_job_t;
/* A full record's k file: one row per object with a movement class, "saved type ctl" (ctl: the controller's vtable RVA, 0 none):
 * d9's one object apart at T+1 was an engine whose controller the census could not name on the joiner (flag 8). */
static int world_record_kinds(const WCHAR *path,unsigned total) {
    unsigned n=0;for(unsigned i=0;i<total;i++) n+=(world_hash_item_at(i)->flags&4u)!=0;
    char *buffer=malloc((size_t)n*35u+1u);if(!buffer) return 0;
    size_t at=0;
    for(unsigned i=0;i<total;i++) {
        const world_hash_item *item=world_hash_item_at(i);if(!(item->flags&4u)) continue;
        world_record_hex(buffer+at,item->saved,16);buffer[at+16]=' ';world_record_hex(buffer+at+17,item->type,8);buffer[at+25]=' ';
        world_record_hex(buffer+at+26,item->ctl,8);buffer[at+34]='\n';at+=35;
    }
    int ok=0;HANDLE file=CreateFileW(path,GENERIC_WRITE,FILE_SHARE_READ|FILE_SHARE_DELETE,NULL,CREATE_ALWAYS,FILE_ATTRIBUTE_NORMAL,NULL);
    if(file!=INVALID_HANDLE_VALUE) {DWORD done=0;ok=WriteFile(file,buffer,(DWORD)at,&done,NULL) && done==(DWORD)at;CloseHandle(file);}
    free(buffer);return ok;
}
static world_record_job_t world_record_job;
static HANDLE world_record_thread;
static DWORD WINAPI world_record_worker(LPVOID unused) {
    (void)unused;world_record_job_t *j=&world_record_job;
    for(unsigned i=0;i<j->rows;i++) world_record_row(world_hash_item_at(j->full?i:world_hash_changed[i]),j->buffer+j->head+(size_t)i*WORLD_RECORD_ROW);
    int ok=0;
    HANDLE file=CreateFileW(j->path,GENERIC_WRITE,FILE_SHARE_READ|FILE_SHARE_DELETE,NULL,CREATE_ALWAYS,FILE_ATTRIBUTE_NORMAL,NULL);
    if(file!=INVALID_HANDLE_VALUE) {
        DWORD done=0;ok=WriteFile(file,j->buffer,(DWORD)j->length,&done,NULL) && done==(DWORD)j->length;
        CloseHandle(file);
    }
    if(ok && j->full) ok=world_record_kinds(j->kpath,j->rows);
    InterlockedExchange(&j->ok,ok);
    return 0;
}
/* The record handed over before is done: its file's result into the counters, its buffer freed. wait=0: only if it is done. */
static void world_record_settle(int wait) {
    HANDLE t=world_record_thread;
    if(!t || WaitForSingleObject(t,wait?INFINITE:0)!=WAIT_OBJECT_0) return;
    CloseHandle(t);world_record_thread=NULL;
    if(InterlockedCompareExchange(&world_record_job.ok,0,0)) world_record_stage="written";else {++world_record_failures;world_record_stage="file";}
    free(world_record_job.buffer);world_record_job.buffer=NULL;
}
static void world_record_join(void) {world_record_settle(1);}
/* After the capture published at tick (not the first: its rows are every object): the file of this capture's slot. */
static int world_record_write(uint64_t tick) {
    if(!world_record_keep || !world_record_prefix[0]) {world_record_stage="not_armed";return 0;}
    const int full=InterlockedCompareExchange(&world_record_full_next,0,0)!=0;
    if(!world_hash_scans || world_hash_failures || world_capture_is_open || world_hash_tick!=tick || (world_hash_scans<2 && !full)) {world_record_stage="no_capture";return 0;}
    world_record_join();
    if(full) InterlockedExchange(&world_record_full_next,0);
    LARGE_INTEGER start,stop,frequency;QueryPerformanceCounter(&start);
    const unsigned total=world_hash_count+world_hash_created_count,
                   n=full?total:world_hash_changes<WORLD_RECORD_ROWS_MAX?world_hash_changes:WORLD_RECORD_ROWS_MAX;
    const size_t capacity=1024+(size_t)n*WORLD_RECORD_ROW;
    world_record_job_t *j=&world_record_job;
    char *buffer=malloc(capacity);
    const int head=buffer?snprintf(buffer,1024,"WORLD_RECORD_2 tick=%llu objects=%u changed=%u rows=%u state=%s\n",(unsigned long long)world_hash_tick,
        total,world_hash_changes,n,world_hash_state):0;
    if(!buffer || head<=0 || head>=1024) {free(buffer);world_record_stage="memory";++world_record_failures;return 0;}
    const unsigned slot=(unsigned)((world_hash_scans-2)%world_record_keep);unsigned at=world_record_prefix_length;
    memcpy(j->path,world_record_prefix,sizeof(WCHAR)*at);   /* arm keeps 8 characters free: two digits and ".txt" */
    if(full) j->path[at++]=L'f';
    else {if(slot>=10) j->path[at++]=L'1';j->path[at++]=(WCHAR)(L'0'+slot%10);}
    j->path[at++]=L'.';j->path[at++]=L't';j->path[at++]=L'x';j->path[at++]=L't';j->path[at]=0;
    if(full) {memcpy(j->kpath,j->path,sizeof(j->path));j->kpath[at-5]=L'k';}   /* <prefix>k.txt beside <prefix>f.txt */
    j->buffer=buffer;j->head=(size_t)head;j->rows=n;j->full=full;j->length=(size_t)head+(size_t)n*WORLD_RECORD_ROW;j->ok=0;
    if(full) ++world_record_full_writes;
    world_record_thread=CreateThread(NULL,0,world_record_worker,NULL,0,NULL);
    if(!world_record_thread) {world_record_worker(NULL);world_record_thread=NULL;}   /* no thread: here, as before */
    ++world_record_writes;world_record_last_rows=n;world_record_last_bytes=j->length;world_record_stage="queued";
    if(!world_record_thread) {
        if(j->ok) world_record_stage="written";else {--world_record_writes;++world_record_failures;world_record_stage="file";}
        free(j->buffer);j->buffer=NULL;
    }
    QueryPerformanceCounter(&stop);QueryPerformanceFrequency(&frequency);
    world_record_last_us=frequency.QuadPart?(uint64_t)((stop.QuadPart-start.QuadPart)*1000000/frequency.QuadPart):0;
    if(world_record_last_us>world_record_max_us) world_record_max_us=world_record_last_us;
    return world_record_thread || world_record_stage[0]=='w';
}
/* The first capture whole (a continue of 11 Dec, 0.26.5.5, split at step 1: the host's load made one component more and no
 * record named it): when a session's first split is at an early step the probe asks for the census of tick 1 (the capture the
 * step-1 digest holds, still the published one while it is the first) whole, into <prefix>f.txt as a join's T+1 record, on
 * every PC that heard of the split, so census_record_diff of two such files names the object one load made and the other
 * did not. Only while the published capture is the first (scans 1, none open); about 64 MB once, on the writer thread. */
static __attribute__((unused)) int world_record_first_whole(void) {
    if(world_hash_scans!=1 || world_capture_is_open) {world_record_stage="not_first";return 0;}
    InterlockedExchange(&world_record_full_next,1);
    const int ok=world_record_write(world_hash_tick);
    if(!ok) InterlockedExchange(&world_record_full_next,0);
    return ok;
}
static int world_record_status(char *out,size_t capacity) {
    world_record_settle(0);
    return snprintf(out,capacity,"keep=%u writes=%llu failures=%llu rows=%llu bytes=%llu us=%llu max_us=%llu stage=%s full=%llu:%ld",world_record_keep,
        (unsigned long long)world_record_writes,(unsigned long long)world_record_failures,(unsigned long long)world_record_last_rows,
        (unsigned long long)world_record_last_bytes,(unsigned long long)world_record_last_us,(unsigned long long)world_record_max_us,world_record_stage,
        (unsigned long long)world_record_full_writes,(long)InterlockedCompareExchange(&world_record_full_next,0,0));
}
static int world_nav_index_rebuild(unsigned total) {
    world_hash_stage="nav_index";
    if(total>world_nav_index_capacity) {
        if(world_nav_index) VirtualFree(world_nav_index,0,MEM_RELEASE);
        world_nav_index_capacity=total+WORLD_HASH_CREATED_MAX;
        world_nav_index=VirtualAlloc(NULL,sizeof(*world_nav_index)*world_nav_index_capacity,MEM_COMMIT|MEM_RESERVE,PAGE_READWRITE);
        if(!world_nav_index) {world_nav_index_capacity=0;return 0;}
    }
    world_nav_index_count=0;
    for(unsigned i=0;i<total;i++) if(world_hash_item_at(i)->nav_raw_length==WORLD_NAV_RAW_BYTES) world_nav_index[world_nav_index_count++]=i;
    world_hash_stage="complete";return 1;
}
/* The hash over the indexed items, through find (the object lookup) and resolve (references to portable keys). */
static int world_nav_hash_core(world_hash_find_fn find,void *map,world_nav_resolver resolve,unsigned char out[32]) {
    world_nav_stage="sha";
    if(!world_sha_nav && (!world_sha_algorithm || BCryptCreateHash(world_sha_algorithm,&world_sha_nav,NULL,0,NULL,0,BCRYPT_HASH_REUSABLE_FLAG)<0)) return 0;
    world_nav_stage="bank_phase";
    world_bank_phase banks;if(!world_banks_read(&banks)) return 0;
    uint64_t gone=0,moved=0;
    for(unsigned k=0;k<world_nav_index_count;k++) {
        const world_hash_item *item=world_hash_item_at(world_nav_index[k]);
        unsigned char row[8+1+4+WORLD_NAV_TIMING_BYTES+WORLD_NAV_MOTION_BYTES];unsigned length=9;
        memcpy(row,&item->saved,8);row[8]=0;
        unsigned char *object=find(map,item->runtime,4),*controller=NULL;uint64_t id=0;uintptr_t vtable=0;
        if(object) {
            world_nav_stage="nav_object";
            if(!world_hash_reader(object+8,&id,8) || id!=item->runtime || !world_hash_reader(object+0x200,&controller,8)) return 0;
            row[8]=1;
            if(controller && world_hash_reader(controller,&vtable,8) && pslot_canonical_vtable(vtable)==(uintptr_t)(X4P(0x2c51158))) {
                world_nav_snapshot captured;unsigned char raw[WORLD_NAV_RAW_BYTES];unsigned flags=0;
                if(!world_nav_capture(world_hash_reader,resolve,(uintptr_t)image,(uintptr_t)object,(uintptr_t)controller,item->runtime,
                                      &captured,&world_nav_stage)) return 0;
                world_nav_stage="nav_phase_changed";
                if(captured.links.read!=banks.read || captured.links.write!=banks.write) return 0;
                world_nav_encode(&captured,row+13,row+13+WORLD_NAV_TIMING_BYTES,raw,&flags);
                row[8]=2;memcpy(row+9,&flags,4);length=sizeof(row);
            }
            else ++moved;
        }
        else ++gone;
        if(BCryptHashData(world_sha_nav,row,length,0)<0) {world_nav_stage="sha";return 0;}
    }
    if(BCryptFinishHash(world_sha_nav,out,32,0)<0) {world_nav_stage="sha";return 0;}
    world_nav_gone=gone;world_nav_moved=moved;world_nav_stage="complete";return 1;
}
/* After a schema-2 capture, between captures: NAV_1:tick:count:sha256 into out. */
static int world_nav_hash(uint64_t tick,char *out,size_t capacity) {
    world_nav_stage="no_capture";
    if(world_hash_schema!=2 || !world_hash_scans || world_hash_failures || tick<=world_hash_tick) return 0;
    world_nav_stage="nav_layout_pins";
    if(!world_nav_layout_pins()) return 0;
    void *map=*(void**)(X4P(0x6cf1500));
    world_nav_stage="map";if(!map) return 0;
    LARGE_INTEGER t0,t1,frequency;QueryPerformanceCounter(&t0);
    unsigned char raw[32];char hex[65];
    if(!world_nav_hash_core((world_hash_find_fn)(X4P(0xced70)),map,world_identity_portable,raw)) return 0;
    QueryPerformanceCounter(&t1);QueryPerformanceFrequency(&frequency);
    world_nav_last_us=(uint64_t)((t1.QuadPart-t0.QuadPart)*1000000/frequency.QuadPart);
    if(world_nav_last_us>world_nav_max_us) world_nav_max_us=world_nav_last_us;
    ++world_nav_hashes;hex32(raw,hex);
    int n=snprintf(out,capacity,"NAV_1:%llu:%u:%s",(unsigned long long)tick,world_nav_index_count,hex);
    return n>0 && (size_t)n<capacity;
}
static int world_nav_status(char *out,size_t capacity) {
    int n=snprintf(out,capacity,"hashes=%llu index=%u gone=%llu moved=%llu last_us=%llu max_us=%llu stage=%s",
        (unsigned long long)world_nav_hashes,world_nav_index_count,(unsigned long long)world_nav_gone,(unsigned long long)world_nav_moved,
        (unsigned long long)world_nav_last_us,(unsigned long long)world_nav_max_us,world_nav_stage);
    return n>0 && (size_t)n<capacity?n:0;
}
/* FR28, DEFAULT OFF, read-only (native_gate_world_health_ticks = {first,last}): the stored hull and
 * shield of every watched object at any tick, not only at a capture. The census hashes them every
 * stride ticks (W14 vs L7: 0x7336a's health differs at 570, not at 540, the 30 ticks between unseen).
 * The runtime ID is the one the last capture found for the watch; the object is looked up again (gone:
 * present=0) and read as the capture reads it: hull +0x280 and the shield group's stored fields as
 * shield_state prints them (never the canonical form; nothing native is called but the find, nothing
 * is written). time is the global game time's bits. linux/gate_world.h prints the same row. */
static world_hash_find_fn world_health_find; /* tests; NULL: the capture's own find */
static int world_health_row(unsigned index,uint64_t tick,char *out,size_t size) {
    if(index>=world_hash_watch_count || !world_hash_scans || world_hash_failures || !size) return 0;
    const world_hash_watch *watch=&world_hash_watches[index];
    world_hash_find_fn find=world_health_find?world_health_find:(world_hash_find_fn)(X4P(0xced70));
    uint64_t now,hull,id;char shield[192];void *map=NULL;int n;
    if(!world_hash_reader(X4P(0x6cf1500),&map,8) || !world_hash_reader(X4P(GAME_RVA),&now,8)) return 0;
    unsigned char *object=map && watch->runtime?find(map,watch->runtime,4):NULL;
    if(object && (!world_hash_reader(object+8,&id,8) || id!=watch->runtime)) object=NULL;
    if(!object) n=snprintf(out,size,"tick=%llu id=%016llx present=0 time=%016llx hull=- shield=-",
        (unsigned long long)tick,(unsigned long long)watch->saved,(unsigned long long)now);
    else {
        if(!world_hash_reader(object+0x280,&hull,8) || !shield_state(object,shield)) return 0;
        n=snprintf(out,size,"tick=%llu id=%016llx present=1 time=%016llx hull=%016llx shield=%s",(unsigned long long)tick,
            (unsigned long long)watch->saved,(unsigned long long)now,(unsigned long long)hull,shield);
    }
    return n>0 && (size_t)n<size?n:0;
}
/* Diagnostic, read-only (native_gate_world_controller_rows): watch i's movement controller as it is now, its vtable
 * (image offset) and its first 0xc0 bytes; the census decodes only the navigation controller, so a wreck's
 * (U::LinearDecelerationController, set by the ship's KillEvent listener) is otherwise invisible. Same text on the
 * Linux gate (linux/gate_world.h; its layout differs). */
static int world_controller_row(unsigned index,uint64_t tick,char *out,size_t size) {
    if(index>=world_hash_watch_count || !world_hash_scans || world_hash_failures || !size) return 0;
    const world_hash_watch *watch=&world_hash_watches[index];
    world_hash_find_fn find=world_health_find?world_health_find:(world_hash_find_fn)(X4P(0xced70));
    uint64_t id;void *map=NULL;unsigned char *controller=NULL,bytes[0xf0],*agent=NULL,extra[4+32+2*16];void *vt=NULL;int n;
    unsigned extra_length=0;
    if(!world_hash_reader(X4P(0x6cf1500),&map,8)) return 0;
    unsigned char *object=map && watch->runtime?find(map,watch->runtime,4):NULL;
    if(object && (!world_hash_reader(object+8,&id,8) || id!=watch->runtime)) object=NULL;
    if(object && (!world_hash_reader(object+0x200,&controller,8) || (controller && (!world_hash_reader(controller,&vt,8) ||
       !world_hash_reader(controller,bytes,sizeof(bytes)))))) return 0;
    /* After the controller (0xf0 bytes: the whole NavigationController): the object's attention (+0x1ec), the
     * Agent's two pending entries (+0xed0) and both banks' timing words (+0xad0 + i*0x1a0 + 0x150, 16 bytes each),
     * the census's timing preimage beside the controller's +0xc0..+0xd8. */
    if(object && controller && world_hash_reader(object+0x1ec,extra,4)) {
        extra_length=4;
        if(world_hash_reader(controller+0x40,&agent,8) && agent && !((uintptr_t)agent&7) &&
           world_hash_reader(agent+0xed0,extra+4,32) && world_hash_reader(agent+0xad0+0x150,extra+36,16) &&
           world_hash_reader(agent+0xad0+0x1a0+0x150,extra+52,16)) extra_length=sizeof(extra);
    }
    n=snprintf(out,size,"tick=%llu id=%016llx present=%d ctl=%08x bytes=",(unsigned long long)tick,(unsigned long long)watch->saved,
        object!=NULL,controller?(unsigned)(X4R((unsigned char*)vt)):0u);
    static const char digits[]="0123456789abcdef";
    if(n<0 || (size_t)n+sizeof(bytes)*2+8+sizeof(extra)*2>=size) return 0;
    for(unsigned i=0;controller && i<sizeof(bytes);i++) {out[n++]=digits[bytes[i]>>4];out[n++]=digits[bytes[i]&15];}
    if(extra_length) {memcpy(out+n," extra=",7);n+=7;}
    for(unsigned i=0;i<extra_length;i++) {out[n++]=digits[extra[i]>>4];out[n++]=digits[extra[i]&15];}
    out[n]=0;return n;
}
