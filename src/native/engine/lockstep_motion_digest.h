/* Motion part of the per-step digest, ON BY DEFAULT in sessions (native_gate_motion_digest = true; Windows gate; read only).
 *
 * Why. The declared digest hashed no NPC ship's motion between census steps: 'sample' is the session save's fixture ships
 * (none in a no-fixture session), 'pilot' the slot ships, and the census ('world') reads every object's navigation state but
 * is published only every 1800 steps. Take d7b (9 Dec, RESHAPE/state/rid-2.md): an NPC ship near the players ran ahead on
 * one client; the first per-step sign was the runtime-ID part at 4323 (the same scripts two steps later on the other PC),
 * the census showed three fighters in the players' zone apart only at 5400. A motion split could stay hidden ~1800 steps
 * and then surface as something misleading.
 *
 * What. Every step, a 64-bit hash of the motion state of
 *   - NEAR: every ship (U::Ship XS/S/M/L/XL) that is a live child of a space (U::Zone or U::Highway) holding a slot ship
 *     (the slot ship's first such ancestor, up to 8 levels: a docked ship through its bay, module and station);
 *   - SLICE: the spaces of the step's sectors: the sectors of the galaxy and the cluster-level highways, sorted by portable
 *     key, those whose index is the step mod MDG_PERIOD (64): every ship flying anywhere is in the digest every 64 steps.
 * A ship's row: its portable key, its space's portable key, its class (9.00 vtable RVA), its movement controller's kind and
 * the exact bits of what the census's motion root reads of it: a NavigationController's current pathing bank (position,
 * three basis vectors, linear and angular velocity, the x/y/z lanes; the bank the step produced, g_PathingStateBufferIndex:
 * the double buffer's parity is per process, the current bank is not), a dock or undock controller's state (lockstep_dock.h),
 * a PlayerController's four vectors (the census's getter forms). Rows sorted by (key, row hash), spaces by (key, block hash):
 * no dependence on the order of X4's containers, of this client's walk, of what it draws or of its history.
 *
 * Membership is the simulation's: the children containers +0xa0/+0xa8 (the ones X4's KillRecursive 0x3e5240 and
 * U::Component::Move walk: blocks +0x08/+0x10 of 0x20 bytes, each {vector begin, end}, count +0x20; lockstep_nav_mesh.h
 * nmesh_live_children), never the published view caches (+0xe0 + view*0x80: per process, j1-65). A dead child (+0xd3 = 2)
 * is left out as the census leaves it out. Slot ships: pilot_slots[] (the receipt's slots). Keys: world_identity_portable
 * (saved, or created IDs). Nothing of this process's own enters: no pointer, runtime ID, view, camera or timing.
 *
 * DOCKED (pb1, 9 Dec, RESHAPE/state/rid-4.md): the restock split of 4588/4593 is the end of a job ship's UNDOCK flight from
 * a build module's bay (event_object_arrived_at_waypoint for M ship 717db, five steps earlier on one PC), and a ship on its
 * undock path, or parked on a bay's platform, is a child of the bay, not of the zone: the near rows above never held it. So
 * in a near space each U::Station and each L/XL ship is walked down to its docking bays (U::DockingBay, directly or under a
 * module of a class that holds bays: dock area, build module, build storage and the two module classes the 9 Dec census
 * shows holding bays), and every ship in a bay is a row too (flag MDG_FLAG_DOCKED): its key, the BAY's key as its space,
 * its controller's words as above, and aux= a hash of the bay's animated platform (the IK chains 0x544cc0 -> 0xe224f0
 * moves: [bay+0x208]+0x48, chains {begin, end} at +0x10, 0x680-byte joints, the value +0x18 and the angle +0x08 of each).
 * The walk reads the simulation's containers only and stops at MDG_DOCK_CHILDREN children a space (the space's row is then
 * its marker: count 0xfffffffb), so its rows and cost are the same on every client.
 *
 * A hot joiner: the part is a function of the step's simulated state and the step number alone (the slice list is rebuilt
 * at every period start and on the first call; sectors and cluster highways are fixed map objects), so the joiner computes
 * the session's value from its first step.
 *
 * Bounds (the same on every client, never order dependent): a space with over MDG_SPACE_CHILDREN children or MDG_SPACE_SHIPS
 * ships is hashed as a marker row (its key, counts) without its ships; the step keeps at most MDG_STEP_ROWS rows, spaces
 * taken in key order. Status MOTION_DIGEST: us= the step's cost (QueryPerformanceCounter), max_us=, avg_us=.
 *
 * Desync record: a ring of the last MDG_RING_STEPS steps' rows (MDG_RING_ROWS rows); gate.motion_digest_rows(from, to,
 * raw_from, raw_to) gives MOTION_STEP / MOTION_HASHES (each row's key and hash) / MOTION_SHIP (raw words) lines, which
 * the probe writes at the first desync (ticklog.motion_record) and tools/dev/desync_explain.py reads: the ship, its class,
 * the field and the first step, and when the other PC reaches the same state later, by how many steps it is ahead. */
#define MDG_ZONE 0x2b66080u                /* U::Zone */
#define MDG_SECTOR 0x2b1ea48u              /* U::Sector */
#define MDG_CLUSTER 0x2aa2498u             /* U::Cluster */
#define MDG_HIGHWAY 0x2b091e0u             /* U::Highway */
#define MDG_NAV_VTABLE 0x2c51158u          /* U::NavigationController */
#define MDG_BANK_INDEX 0x38f4ee4u          /* g_PathingStateBufferIndex: the pathing bank the step produced */
#define MDG_FIND 0xced70u                  /* the component lookup (map, runtime ID, 4) */
#define MDG_MAP 0x6cf1500u                 /* its map */
#define MDG_PERIOD 64u
#define MDG_DEPTH 8u
#define MDG_ENTRIES_MAX 2048u              /* sectors and cluster highways */
#define MDG_SPACES_MAX 1024u               /* spaces a step hashes */
#define MDG_SPACE_CHILDREN 32768u
#define MDG_SPACE_SHIPS 2048u
#define MDG_STEP_ROWS 16384u
#define MDG_RING_STEPS 256u
#define MDG_RING_ROWS 131072u
#define MDG_FLAG_NEAR 1u
#define MDG_FLAG_SLICE 2u
#define MDG_FLAG_NOKEY 4u                  /* no portable key */
#define MDG_FLAG_UNREAD 8u                 /* its controller's state unreadable */
#define MDG_FLAG_UNKNOWN 16u               /* a controller of a kind the census does not read either */
#define MDG_FLAG_CAPPED 32u                /* a marker row: the space held too many children or ships */
#define MDG_FLAG_DOCKED 64u                /* a ship in a docking bay of a near space (space = the bay) */
#define MDG_CTL_NONE 0u
#define MDG_STATION 0x2b764d8u             /* U::Station */
#define MDG_BAY 0x2ad9ca0u                 /* U::DockingBay (ANIMC_DOCK_VT) */
#define MDG_DOCK_CHILDREN 65536u           /* children a near space's docked walk reads at most a step */
#define MDG_DOCK_DEPTH 4u                  /* station or L/XL ship -> holder (-> holder) -> bay -> ship */
#define MDG_PLATFORM 0x208u                /* [bay+0x208]: its animations; +0x48 the IK system 0x544cc0 moves */
#define MDG_PLATFORM_IK 0x48u
#define MDG_PLATFORM_JOINT 0x680u
#define MDG_PLATFORM_MAX 8u                /* chains, and joints a chain, read at most */
/* Classes whose children hold docking bays (the 9 Dec census: every bay's parent): U::DockArea, U::BuildModule,
 * U::BuildStorage and two station module classes (0x2b518c8, 0x2b57900). */
static const uint32_t mdg_bay_holders[5]={0x2adbdc0u,0x2aa89d8u,0x2aaca18u,0x2b518c8u,0x2b57900u};
static const uint32_t mdg_ship_types[5]={0x2b7d738u,0x2b7feb8u,0x2b82440u,0x2b9bff8u,0x2b99a88u}; /* Ship XS, S, M, L, XL */
typedef struct {
    uint64_t key,space;       /* portable keys (0: none) */
    uint32_t type,ctl,flags,count;   /* count: a marker row's children */
    uint32_t words[18];       /* six vectors' x/y/z bits; a dock controller: its state's 64-bit hash in words[0..1] */
    uint64_t aux;             /* a docked row: its bay's platform hash (0 otherwise) */
    uint64_t hash;
} mdg_row;
typedef struct {uint64_t key,hash;uint32_t first,count,flags;} mdg_block;
typedef struct {uint64_t tick,hash,first;uint32_t count,near_rows,slice_rows,spaces;} mdg_step;
typedef struct {uint64_t key,runtime;} mdg_entry;
typedef int (*mdg_read_fn)(const void *,void *,size_t);
typedef unsigned char *(*mdg_find_fn)(uint64_t runtime);
typedef uint64_t (*mdg_key_fn)(uint64_t runtime);
static unsigned char *mdg_find_native(uint64_t runtime);
static mdg_read_fn mdg_read=sample_read;
static mdg_find_fn mdg_find=mdg_find_native;
static mdg_key_fn mdg_key=world_identity_portable;
static int mdg_armed;
static mdg_row *mdg_rows;                  /* this step's rows */
static mdg_block mdg_blocks[MDG_SPACES_MAX];
static unsigned mdg_nrows,mdg_nblocks;
static mdg_entry mdg_entries[MDG_ENTRIES_MAX];
static unsigned mdg_nentries,mdg_entries_full;
static uint64_t mdg_entries_tick;          /* the step the slice list was built at (0: never) */
static mdg_row *mdg_ring;                  /* MDG_RING_ROWS rows */
static mdg_step mdg_steps[MDG_RING_STEPS];
static uint64_t mdg_ring_written;          /* rows written to the ring since the start */
static uint64_t mdg_calls,mdg_us,mdg_max_us,mdg_sum_us,mdg_last_tick,mdg_last_hash,mdg_capped,mdg_nokey,mdg_unread,mdg_unknown;
static unsigned mdg_last_near,mdg_last_slice,mdg_last_spaces,mdg_last_children,mdg_galaxy_missing;
static const char *mdg_stage="not_started";

static uint64_t mdg_mix(uint64_t h,uint64_t v) {return lockstep_mix(h^v^0x6d6f74696f6e3121ULL);}
static unsigned char *mdg_find_native(uint64_t runtime) {
    void *map=NULL;
    if(!runtime || !mdg_read(X4P(MDG_MAP),&map,8) || !map) return NULL;
    unsigned char *object=((world_hash_find_fn)(X4P(MDG_FIND)))(map,runtime,4);
    return object;
}
/* A live object of this runtime ID (not dead: +0xd3 = 2 is absent for the census too), its 9.00 class. */
static unsigned char *mdg_live(unsigned char *object,uint64_t *runtime,uint32_t *type) {
    uintptr_t vtable=0;uint64_t id=0;unsigned char life=0;
    if(!object || !mdg_read(object,&vtable,8) || vtable<(uintptr_t)image || vtable>=(uintptr_t)X4P(0x6fa9000u) ||
       !mdg_read(object+8,&id,8) || !id || !mdg_read(object+0xd3,&life,1) || life==2) return NULL;
    if(runtime) *runtime=id;
    if(type) *type=(uint32_t)(X4R(vtable));
    return object;
}
static int mdg_is_ship(uint32_t type) {
    for(unsigned i=0;i<sizeof(mdg_ship_types)/sizeof(*mdg_ship_types);i++) if(mdg_ship_types[i]==type) return 1;
    return 0;
}
static int mdg_is_space(uint32_t type) {return type==MDG_ZONE || type==MDG_HIGHWAY;}
/* Every live child of a component's two containers, in X4's order (the caller sorts): visit(child) returning 0 stops the
 * walk. -1 unreadable, else the number of children visited. */
typedef int (*mdg_visit_fn)(unsigned char *child,void *context);
static int mdg_children(const unsigned char *component,mdg_visit_fn visit,void *context) {
    int n=0;
    for(unsigned b=0;b<2;b++) {
        unsigned char *blocks=NULL;uint32_t count=0;uint64_t first=0,last=0;
        if(!mdg_read(component+(b?0xa8:0xa0),&blocks,8)) return -1;
        if(!blocks) continue;
        if(!mdg_read(blocks+0x20,&count,4)) return -1;
        if(!count) continue;
        if(!mdg_read(blocks+8,&first,8) || !mdg_read(blocks+0x10,&last,8) || last<first || last-first>0x100000u) return -1;
        for(uint64_t at=first;at<last;at+=0x20) {
            uint64_t vb=0,ve=0;
            if(!mdg_read((const void*)(uintptr_t)at,&vb,8) || !mdg_read((const void*)(uintptr_t)(at+8),&ve,8) || ve<vb || ve-vb>0x100000u) return -1;
            for(uint64_t e=vb;e<ve;e+=8) {
                uint64_t c=0;
                if(!mdg_read((const void*)(uintptr_t)e,&c,8)) return -1;
                if(!c) continue;
                ++n;
                if(!visit((unsigned char*)(uintptr_t)c,context)) return n;
            }
        }
    }
    return n;
}
static uint64_t mdg_text_hash(const char *text) {
    uint64_t h=0xcbf29ce484222325ULL;
    for(;*text;text++) {h^=(unsigned char)*text;h*=0x100000001b3ULL;}
    return h;
}
/* The census's motion forms (lockstep_world_hash.h world_hash_motion), current bank only. */
static void mdg_motion(unsigned char *object,mdg_row *r) {
    unsigned char *controller=NULL;uintptr_t vtable=0;
    if(!mdg_read(object+0x200,&controller,8)) {r->flags|=MDG_FLAG_UNREAD;return;}
    if(!controller) {r->ctl=MDG_CTL_NONE;return;}
    if(!mdg_read(controller,&vtable,8)) {r->flags|=MDG_FLAG_UNREAD;return;}
    vtable=pslot_canonical_vtable(vtable);   /* a stock slot's PlayerController is a PlayerController */
    if(vtable<(uintptr_t)image || vtable>=(uintptr_t)X4P(0x6fa9000u)) {r->flags|=MDG_FLAG_UNREAD;return;}
    r->ctl=(uint32_t)(X4R(vtable));
    uint32_t words[24];
    if(r->ctl==MDG_NAV_VTABLE) {
        unsigned char *slots=NULL;uint32_t index=9;
        if(!mdg_read(controller+0x30,&slots,8) || !slots || !mdg_read(X4P(MDG_BANK_INDEX),&index,4) || index>1 ||
           !mdg_read(slots+(size_t)index*0x1a0u,words,6*16)) {r->flags|=MDG_FLAG_UNREAD;return;}
        for(unsigned i=0;i<6;i++) memcpy(r->words+3*i,words+4*i,12);
        return;
    }
    if(r->ctl==DOCK_CONTROLLER_VTABLE || r->ctl==UNDOCK_CONTROLLER_VTABLE) {
        char dock[512];
        if(!dock_controller_state(controller,object,dock)) {r->flags|=MDG_FLAG_UNREAD;return;}
        const uint64_t h=mdg_text_hash(dock);memcpy(r->words,&h,8);
        return;
    }
    uintptr_t getter=0;
    if(!mdg_read((void*)(vtable+0x30),&getter,8)) {r->flags|=MDG_FLAG_UNREAD;return;}
    const unsigned offset=getter==(uintptr_t)X4P(0x10ba20)?0x10u:getter==(uintptr_t)X4P(0x46ff70)?0x20u:0u;
    if(!offset) {r->flags|=MDG_FLAG_UNKNOWN;return;}
    if(!mdg_read(controller+offset,words,4*16)) {r->flags|=MDG_FLAG_UNREAD;return;}
    for(unsigned i=0;i<4;i++) memcpy(r->words+3*i,words+4*i,12);
}
static uint64_t mdg_row_hash(const mdg_row *r) {
    uint64_t h=mdg_mix(0,r->key);h=mdg_mix(h,r->space);
    h=mdg_mix(h,(uint64_t)r->type|(uint64_t)r->ctl<<32);h=mdg_mix(h,(uint64_t)(r->flags&~(MDG_FLAG_NEAR|MDG_FLAG_SLICE))|(uint64_t)r->count<<32);
    for(unsigned i=0;i<18;i+=2) h=mdg_mix(h,(uint64_t)r->words[i]|(uint64_t)r->words[i+1]<<32);
    if(r->flags&MDG_FLAG_DOCKED) h=mdg_mix(h,r->aux);
    return h;
}
/* A bay's platform: the IK chains its frame update moves (0x544cc0 -> 0xe224f0), each joint's value (+0x18) and angle
 * (+0x08) bits. 1: unreadable; a bay without animations or IK hashes as such. */
static uint64_t mdg_platform(const unsigned char *bay) {
    unsigned char *animations=NULL,*ik=NULL;uint64_t h=mdg_mix(0x504c4154464f524dULL,0);
    if(!mdg_read(bay+MDG_PLATFORM,&animations,8)) return 1;
    if(!animations) return h;
    if(!mdg_read(animations+MDG_PLATFORM_IK,&ik,8)) return 1;
    if(!ik) return mdg_mix(h,1);
    uint64_t chains[2]={0};
    if(!mdg_read(ik+0x10,chains,16) || chains[1]<chains[0] || (chains[1]-chains[0])%0x18u) return 1;
    const uint64_t nchains=(chains[1]-chains[0])/0x18u;
    h=mdg_mix(h,nchains);
    for(uint64_t c=0;c<nchains && c<MDG_PLATFORM_MAX;c++) {
        uint64_t joints[2]={0};
        if(!mdg_read((const void*)(uintptr_t)(chains[0]+c*0x18u),joints,16) || joints[1]<joints[0] ||
           (joints[1]-joints[0])%MDG_PLATFORM_JOINT) return 1;
        const uint64_t n=(joints[1]-joints[0])/MDG_PLATFORM_JOINT;
        h=mdg_mix(h,n);
        for(uint64_t j=0;j<n && j<MDG_PLATFORM_MAX;j++) {
            uint32_t angle=0,value=0;const uint64_t at=joints[0]+j*MDG_PLATFORM_JOINT;
            if(!mdg_read((const void*)(uintptr_t)(at+0x08),&angle,4) || !mdg_read((const void*)(uintptr_t)(at+0x18),&value,4)) return 1;
            h=mdg_mix(h,(uint64_t)value|(uint64_t)angle<<32);
        }
    }
    return h;
}
static int mdg_row_order(const void *x,const void *y) {
    const mdg_row *a=x,*b=y;
    if(a->key!=b->key) return a->key<b->key?-1:1;
    return a->hash<b->hash?-1:a->hash>b->hash;
}
static int mdg_block_order(const void *x,const void *y) {
    const mdg_block *a=x,*b=y;
    if(a->key!=b->key) return a->key<b->key?-1:1;
    return a->hash<b->hash?-1:a->hash>b->hash;
}
/* One space's ships into this step's rows (a block). A step whose rows or spaces do not fit (mdg_overflow) keeps walking and
 * counting: its hash is then the overflow marker and the counts (each space's ships, or its cap), which no order changes. */
typedef struct {uint64_t space;unsigned flags,children,ships,dock_children,dock_capped;} mdg_space_walk;
static int mdg_overflow;
static uint64_t mdg_tally,mdg_overflows,mdg_docked_rows,mdg_dock_capped;
static unsigned mdg_last_docked;
/* One ship's row: space is the near space's key, or a docked ship's bay key (with its platform hash). */
static int mdg_ship_row(mdg_space_walk *w,unsigned char *ship,uint64_t runtime,uint32_t type,uint64_t space,unsigned flags,uint64_t aux) {
    if(++w->ships>MDG_SPACE_SHIPS) return 0;
    if(mdg_overflow || mdg_nrows>=MDG_STEP_ROWS) {mdg_overflow=1;return 1;}
    mdg_row *r=&mdg_rows[mdg_nrows++];memset(r,0,sizeof(*r));
    r->key=mdg_key(runtime);r->space=space;r->type=type;r->flags=flags;r->aux=aux;
    if(!r->key) {r->flags|=MDG_FLAG_NOKEY;++mdg_nokey;}
    mdg_motion(ship,r);
    if(r->flags&MDG_FLAG_UNREAD) ++mdg_unread;
    if(r->flags&MDG_FLAG_UNKNOWN) ++mdg_unknown;
    if(flags&MDG_FLAG_DOCKED) ++mdg_docked_rows;
    r->hash=mdg_row_hash(r);
    return 1;
}
static int mdg_bay_holder(uint32_t type) {
    for(unsigned i=0;i<sizeof(mdg_bay_holders)/sizeof(*mdg_bay_holders);i++) if(mdg_bay_holders[i]==type) return 1;
    return 0;
}
/* The docked walk below a station or an L/XL ship of a near space: holders -> bays -> the ships in them. */
typedef struct {mdg_space_walk *w;unsigned char *bay;uint64_t bay_key,aux;unsigned depth;} mdg_dock_walk;
static int mdg_dock_tree(mdg_space_walk *w,unsigned char *node,unsigned depth,unsigned char *bay);
static int mdg_visit_docked(unsigned char *child,void *context) {
    mdg_dock_walk *d=context;mdg_space_walk *w=d->w;uintptr_t vtable=0;uint64_t runtime=0;uint32_t type=0;
    if(++w->dock_children>MDG_DOCK_CHILDREN) {w->dock_capped=1;return 0;}
    if(!mdg_read(child,&vtable,8) || vtable<(uintptr_t)image || vtable>=(uintptr_t)X4P(0x6fa9000u)) return 1;
    type=(uint32_t)(X4R(vtable));
    if(d->bay) {
        if(!mdg_is_ship(type) || !mdg_live(child,&runtime,&type)) return 1;
        return mdg_ship_row(w,child,runtime,type,d->bay_key,w->flags|MDG_FLAG_DOCKED,d->aux);
    }
    if(d->depth+1>=MDG_DOCK_DEPTH || !(type==MDG_BAY || mdg_bay_holder(type)) || !mdg_live(child,&runtime,NULL)) return 1;
    return mdg_dock_tree(w,child,d->depth+1,type==MDG_BAY?child:NULL);
}
/* 0: the walk must stop (a cap); 1: go on. An unreadable container counts as the cap (the space's marker row). */
static int mdg_dock_tree(mdg_space_walk *w,unsigned char *node,unsigned depth,unsigned char *bay) {
    mdg_dock_walk d={.w=w,.bay=bay,.depth=depth};
    if(bay) {uint64_t runtime=0;(void)mdg_live(bay,&runtime,NULL);d.bay_key=mdg_key(runtime);d.aux=mdg_platform(bay);}
    if(mdg_children(node,mdg_visit_docked,&d)<0 && !w->dock_capped) w->dock_capped=2;
    return !w->dock_capped && w->ships<=MDG_SPACE_SHIPS;
}
static int mdg_visit_ship(unsigned char *child,void *context) {
    mdg_space_walk *w=context;uint64_t runtime=0;uint32_t type=0;uintptr_t vtable=0;
    if(++w->children>MDG_SPACE_CHILDREN) return 0;
    /* the class first: one read for the many children that are no ship (stations, asteroids, lockboxes, wrecks) */
    if(!mdg_read(child,&vtable,8) || vtable<(uintptr_t)image || vtable>=(uintptr_t)X4P(0x6fa9000u)) return 1;
    const uint32_t klass=(uint32_t)(X4R(vtable));
    const int in_near=(w->flags&MDG_FLAG_NEAR)!=0;
    if(!mdg_is_ship(klass)) {
        if(in_near && klass==MDG_STATION && mdg_live(child,NULL,NULL)) return mdg_dock_tree(w,child,0,NULL);
        return 1;
    }
    if(!mdg_live(child,&runtime,&type) || !mdg_is_ship(type)) return 1;
    if(!mdg_ship_row(w,child,runtime,type,w->space,w->flags,0)) return 0;
    /* an L/XL ship of a near space: the ships in its bays (a carrier's) */
    if(in_near && (type==0x2b9bff8u || type==0x2b99a88u)) return mdg_dock_tree(w,child,0,NULL);
    return 1;
}
static void mdg_space(unsigned char *space,uint64_t runtime,unsigned flags) {
    const unsigned first=mdg_nrows;
    mdg_space_walk w={.space=mdg_key(runtime),.flags=flags};
    const int n=mdg_children(space,mdg_visit_ship,&w);
    mdg_last_children+=w.children;
    /* the space's count: its ships, or its cap's marker (a walk stopped early counts what its order met first) */
    const uint32_t count=n<0?0xffffffffu:w.children>MDG_SPACE_CHILDREN?0xfffffffeu:w.ships>MDG_SPACE_SHIPS?0xfffffffdu:
        w.dock_capped?0xfffffffbu-(w.dock_capped-1u):w.ships;   /* 0xfffffffb: the docked walk's cap, 0xfffffffa: unreadable */
    if(w.dock_capped) ++mdg_dock_capped;
    mdg_tally+=mdg_mix(mdg_mix(flags,w.space),count);   /* a sum: free of the spaces' order */
    if(mdg_overflow || mdg_nblocks>=MDG_SPACES_MAX) {mdg_overflow=1;mdg_nrows=first;return;}
    mdg_block *b=&mdg_blocks[mdg_nblocks];memset(b,0,sizeof(*b));
    b->key=w.space;b->flags=flags;
    if(count!=w.ships) {
        /* all or nothing: a marker row of the counts that do not depend on the container's order */
        mdg_nrows=first;
        if(mdg_nrows>=MDG_STEP_ROWS) {mdg_overflow=1;return;}
        mdg_row *r=&mdg_rows[mdg_nrows++];memset(r,0,sizeof(*r));
        r->space=w.space;r->flags=flags|MDG_FLAG_CAPPED|(n<0?MDG_FLAG_UNREAD:0u);r->count=count;
        r->hash=mdg_row_hash(r);++mdg_capped;
    }
    b->first=first;b->count=mdg_nrows-first;
    qsort(mdg_rows+first,b->count,sizeof(*mdg_rows),mdg_row_order);
    uint64_t h=mdg_mix(0x5350414345ULL,b->key);h=mdg_mix(h,b->count);
    for(unsigned i=0;i<b->count;i++) h=mdg_mix(h,mdg_rows[first+i].hash);
    b->hash=h;++mdg_nblocks;
}
/* The first space up a slot ship's parent chain (itself excluded). */
static unsigned char *mdg_space_of(unsigned char *object,uint64_t *runtime) {
    unsigned char *at=object;
    for(unsigned depth=0;depth<MDG_DEPTH;depth++) {
        unsigned char *parent=NULL;uint32_t type=0;
        if(!mdg_read(at+0x70,&parent,8) || !mdg_live(parent,runtime,&type)) return NULL;
        if(mdg_is_space(type)) return parent;
        at=parent;
    }
    return NULL;
}
/* The slice list: the galaxy's sectors and cluster-level highways, sorted by key (the galaxy: the parent of the first
 * cluster up a slot ship's chain). */
typedef struct {unsigned want_highways;} mdg_list_walk;
static int mdg_list_add(unsigned char *child,void *context) {
    const unsigned want_highways=context?((mdg_list_walk*)context)->want_highways:0u;
    uint64_t runtime=0;uint32_t type=0;
    if(!mdg_live(child,&runtime,&type) || !(type==MDG_SECTOR || (want_highways && type==MDG_HIGHWAY))) return 1;
    if(mdg_nentries>=MDG_ENTRIES_MAX) {mdg_entries_full=1;return 0;}
    mdg_entries[mdg_nentries++]=(mdg_entry){mdg_key(runtime),runtime};
    return 1;
}
static int mdg_list_cluster(unsigned char *child,void *context) {
    (void)context;uint32_t type=0;
    if(!mdg_live(child,NULL,&type) || type!=MDG_CLUSTER) return 1;
    mdg_list_walk walk={1};
    return mdg_children(child,mdg_list_add,&walk)>=0 && !mdg_entries_full;
}
static int mdg_entry_order(const void *x,const void *y) {
    const mdg_entry *a=x,*b=y;
    return a->key<b->key?-1:a->key>b->key;
}
static unsigned char *mdg_galaxy(unsigned char *ship) {
    unsigned char *at=ship;
    for(unsigned depth=0;at && depth<MDG_DEPTH;depth++) {
        unsigned char *parent=NULL;uint32_t type=0;
        if(!mdg_read(at+0x70,&parent,8) || !mdg_live(parent,NULL,&type)) return NULL;
        if(type==MDG_CLUSTER) {
            unsigned char *galaxy=NULL;
            return mdg_read(parent+0x70,&galaxy,8)?mdg_live(galaxy,NULL,NULL):NULL;
        }
        at=parent;
    }
    return NULL;
}
static void mdg_list_build(unsigned char *galaxy,uint64_t tick) {
    mdg_nentries=0;mdg_entries_full=0;mdg_entries_tick=tick;
    if(!galaxy || mdg_children(galaxy,mdg_list_cluster,NULL)<0) {mdg_nentries=0;++mdg_galaxy_missing;return;}
    qsort(mdg_entries,mdg_nentries,sizeof(*mdg_entries),mdg_entry_order);
}
static int mdg_slice_space(unsigned char *child,void *context) {
    (void)context;uint64_t runtime=0;uint32_t type=0;
    if(!mdg_live(child,&runtime,&type) || !mdg_is_space(type)) return 1;
    mdg_space(child,runtime,MDG_FLAG_SLICE);
    return 1;
}
static int mdg_alloc(void) {
    if(!mdg_rows) {mdg_rows=VirtualAlloc(NULL,sizeof(*mdg_rows)*MDG_STEP_ROWS,MEM_COMMIT|MEM_RESERVE,PAGE_READWRITE);SESSION_BUFFER(mdg_rows);}
    if(!mdg_ring) {mdg_ring=VirtualAlloc(NULL,sizeof(*mdg_ring)*MDG_RING_ROWS,MEM_COMMIT|MEM_RESERVE,PAGE_READWRITE);SESSION_BUFFER(mdg_ring);}
    return mdg_rows && mdg_ring;
}
/* The step's part: "MOTION_1:<hash>:<near rows>:<slice rows>". 0 on a failure (the stage says where). */
static int mdg_frame(uint64_t tick,char *out,size_t capacity) {
    LARGE_INTEGER start;QueryPerformanceCounter(&start);
    mdg_stage="alloc";
    if(!tick || !mdg_alloc()) return 0;
    mdg_nrows=mdg_nblocks=0;mdg_last_children=0;mdg_overflow=0;mdg_tally=0;
    const uint64_t docked_before=mdg_docked_rows;
    /* NEAR: the spaces holding a slot ship (each once) */
    unsigned char *held[PILOT_SLOTS],*galaxy=NULL;unsigned nheld=0;
    for(unsigned i=0;i<pilot_slot_count && i<PILOT_SLOTS;i++) {
        unsigned char *ship=mdg_live(mdg_find(pilot_slots[i].runtime),NULL,NULL);uint64_t runtime=0;
        if(!ship) continue;
        if(!galaxy) galaxy=mdg_galaxy(ship);
        unsigned char *space=mdg_space_of(ship,&runtime);
        if(!space) continue;
        unsigned seen=0;for(unsigned j=0;j<nheld;j++) seen|=held[j]==space;
        if(seen) continue;
        held[nheld++]=space;
        mdg_space(space,runtime,MDG_FLAG_NEAR);
    }
    unsigned near_rows=mdg_nrows,unread=0;
    /* SLICE: the list at each period start (and the first call), then this step's entries */
    mdg_stage="slice";
    if(!mdg_entries_tick || !mdg_nentries || tick%MDG_PERIOD==0) mdg_list_build(galaxy,tick);
    for(unsigned i=(unsigned)(tick%MDG_PERIOD);i<mdg_nentries;i+=MDG_PERIOD) {
        uint64_t runtime=0;uint32_t type=0;
        unsigned char *entry=mdg_live(mdg_find(mdg_entries[i].runtime),&runtime,&type);
        if(!entry) {   /* gone: a marker, the same on every client */
            mdg_tally+=mdg_mix(mdg_mix(MDG_FLAG_SLICE,mdg_entries[i].key),0xfffffffcu);
            if(!mdg_overflow && mdg_nrows<MDG_STEP_ROWS && mdg_nblocks<MDG_SPACES_MAX) {
                mdg_row *r=&mdg_rows[mdg_nrows];memset(r,0,sizeof(*r));
                r->space=mdg_entries[i].key;r->flags=MDG_FLAG_SLICE|MDG_FLAG_CAPPED;r->count=0xfffffffcu;r->hash=mdg_row_hash(r);
                mdg_blocks[mdg_nblocks++]=(mdg_block){r->space,mdg_mix(0x474f4e45ULL,r->hash),mdg_nrows,1,MDG_FLAG_SLICE};
                ++mdg_nrows;
            } else mdg_overflow=1;
            continue;
        }
        if(type==MDG_HIGHWAY) mdg_space(entry,runtime,MDG_FLAG_SLICE);
        else {
            mdg_space(entry,runtime,MDG_FLAG_SLICE);   /* ships right under the sector */
            if(mdg_children(entry,mdg_slice_space,NULL)<0) {++mdg_unread;++unread;}
        }
    }
    /* The step's hash: near blocks, then slice blocks, each group in (key, hash) order. */
    mdg_stage="hash";
    unsigned nnear_blocks=0;
    for(unsigned i=0;i<mdg_nblocks;i++) if(mdg_blocks[i].flags&MDG_FLAG_NEAR) ++nnear_blocks;
    qsort(mdg_blocks,nnear_blocks,sizeof(*mdg_blocks),mdg_block_order);
    qsort(mdg_blocks+nnear_blocks,mdg_nblocks-nnear_blocks,sizeof(*mdg_blocks),mdg_block_order);
    uint64_t h=mdg_mix(0x4d4f54494f4e31ULL,tick%MDG_PERIOD);h=mdg_mix(h,mdg_nentries);h=mdg_mix(h,nnear_blocks);
    for(unsigned i=0;i<mdg_nblocks;i++) h=mdg_mix(h,mdg_blocks[i].hash);
    h=mdg_mix(h,unread);   /* a sector whose zones could not all be read */
    if(mdg_overflow) {   /* too much for the rows: the counts alone (no rows in the ring) */
        ++mdg_overflows;mdg_nblocks=0;mdg_nrows=near_rows=0;
        h=mdg_mix(mdg_mix(0x4f564552464c4f57ULL,tick%MDG_PERIOD),mdg_tally);h=mdg_mix(mdg_mix(h,mdg_nentries),unread);
    }
    /* the ring, in block order */
    mdg_step *s=&mdg_steps[tick%MDG_RING_STEPS];
    s->tick=tick;s->hash=h;s->first=mdg_ring_written;s->count=0;s->near_rows=near_rows;s->slice_rows=mdg_nrows-near_rows;s->spaces=mdg_nblocks;
    for(unsigned i=0;i<mdg_nblocks;i++) for(unsigned j=0;j<mdg_blocks[i].count;j++) {
        mdg_ring[mdg_ring_written%MDG_RING_ROWS]=mdg_rows[mdg_blocks[i].first+j];++mdg_ring_written;++s->count;
    }
    mdg_last_docked=(unsigned)(mdg_docked_rows-docked_before);
    mdg_last_tick=tick;mdg_last_hash=h;mdg_last_near=near_rows;mdg_last_slice=mdg_nrows-near_rows;mdg_last_spaces=mdg_nblocks;
    LARGE_INTEGER stop,frequency;QueryPerformanceCounter(&stop);QueryPerformanceFrequency(&frequency);
    mdg_us=frequency.QuadPart?(uint64_t)((stop.QuadPart-start.QuadPart)*1000000/frequency.QuadPart):0;
    if(mdg_us>mdg_max_us) mdg_max_us=mdg_us;
    mdg_sum_us+=mdg_us;++mdg_calls;mdg_stage="ok";
    const int n=snprintf(out,capacity,"MOTION_1:%016llx:%u:%u",(unsigned long long)h,near_rows,mdg_nrows-near_rows);
    return n>0 && (size_t)n<capacity?n:0;
}
/* The pins the reads stand on (the lookup, the dock controller's layout): checked once, at the first step. */
static int mdg_arm(void) {
    if(mdg_armed) return 1;
    if(mdg_find==mdg_find_native) {
        mdg_stage="pins";
        if(!hash_ok(X4P(MDG_FIND),184,"3209f7be0616de6d0ecc20ce3cfd82fd16d0524c09635d86995210598b0a5f36") || !dock_state_pins()) return 0;
    }
    mdg_armed=1;return 1;
}
static int mdg_status(char *out,size_t capacity) {
    return snprintf(out,capacity,"armed=%d stage=%s steps=%llu tick=%llu hash=%016llx near=%u slice=%u spaces=%u children=%u entries=%u "
        "period=%u us=%llu max_us=%llu avg_us=%llu capped=%llu nokey=%llu unread=%llu unknown=%llu overflows=%llu galaxy_missing=%u "
        "docked=%u dock_capped=%llu",
        mdg_armed,mdg_stage,(unsigned long long)mdg_calls,(unsigned long long)mdg_last_tick,(unsigned long long)mdg_last_hash,
        mdg_last_near,mdg_last_slice,mdg_last_spaces,mdg_last_children,mdg_nentries,MDG_PERIOD,(unsigned long long)mdg_us,
        (unsigned long long)mdg_max_us,(unsigned long long)(mdg_calls?mdg_sum_us/mdg_calls:0),(unsigned long long)mdg_capped,
        (unsigned long long)mdg_nokey,(unsigned long long)mdg_unread,(unsigned long long)mdg_unknown,(unsigned long long)mdg_overflows,
        mdg_galaxy_missing,mdg_last_docked,(unsigned long long)mdg_dock_capped);
}
/* The ring's rows of steps [from, to] still held: MOTION_STEP, then MOTION_HASHES lines of at most 120 rows
 * (<key>:<space>:<hash>:<flags>, hex without leading zeros but the hash): every row for steps [all_from, all_to], the near
 * rows (MDG_FLAG_NEAR) for the others; and for steps [raw_from, raw_to] a MOTION_SHIP line per row (its 18 words in hex).
 * Lines end with '\n'. Returns the length (a line that does not fit is left out with the rest). */
#define MDG_HASHES_PER_LINE 120u
static size_t mdg_rows_text(uint64_t from,uint64_t to,uint64_t all_from,uint64_t all_to,uint64_t raw_from,uint64_t raw_to,
                            char *out,size_t capacity) {
    size_t at=0;
    if(!mdg_ring || !capacity) return 0;
    out[0]=0;
    for(uint64_t t=from;t<=to && t>=from;t++) {
        const mdg_step *s=&mdg_steps[t%MDG_RING_STEPS];
        if(s->tick!=t || s->first+MDG_RING_ROWS<mdg_ring_written) continue;   /* not held, or its rows overwritten */
        const int all=t>=all_from && t<=all_to;
        int n=snprintf(out+at,capacity-at,"MOTION_STEP tick=%llu hash=%016llx near=%u slice=%u spaces=%u rows=%u scope=%s\n",
            (unsigned long long)t,(unsigned long long)s->hash,s->near_rows,s->slice_rows,s->spaces,s->count,all?"all":"near");
        if(n<0 || (size_t)n>=capacity-at) {out[at]=0;return at;}
        at+=(size_t)n;
        size_t line=0;unsigned in_line=0;
        for(uint32_t j=0;j<s->count;j++) {
            const mdg_row *r=&mdg_ring[(s->first+j)%MDG_RING_ROWS];
            if(!all && !(r->flags&MDG_FLAG_NEAR)) continue;
            if(!in_line) {
                line=at;
                n=snprintf(out+at,capacity-at,"MOTION_HASHES tick=%llu i=%u",(unsigned long long)t,j);
                if(n<0 || (size_t)n>=capacity-at) {out[line]=0;return line;}
                at+=(size_t)n;
            }
            n=snprintf(out+at,capacity-at," %llx:%llx:%016llx:%x",(unsigned long long)r->key,(unsigned long long)r->space,
                       (unsigned long long)r->hash,r->flags);
            if(n<0 || (size_t)n+2u>=capacity-at) {out[line]=0;return line;}
            at+=(size_t)n;
            if(++in_line==MDG_HASHES_PER_LINE) {out[at++]='\n';out[at]=0;in_line=0;}
        }
        if(in_line) {out[at++]='\n';out[at]=0;}
        if(t<raw_from || t>raw_to) continue;
        for(uint32_t j=0;j<s->count;j++) {
            const mdg_row *r=&mdg_ring[(s->first+j)%MDG_RING_ROWS];
            n=snprintf(out+at,capacity-at,"MOTION_SHIP tick=%llu key=%016llx space=%016llx type=%x ctl=%x flags=%x count=%u hash=%016llx w=",
                (unsigned long long)t,(unsigned long long)r->key,(unsigned long long)r->space,r->type,r->ctl,r->flags,r->count,(unsigned long long)r->hash);
            if(n<0 || (size_t)n+18u*8u+24u>=capacity-at) {out[at]=0;return at;}
            at+=(size_t)n;
            at+=(size_t)hex_words(out+at,capacity-at,r->words,18);
            if(r->flags&MDG_FLAG_DOCKED) {   /* a docked row: its bay's platform hash */
                n=snprintf(out+at,capacity-at," aux=%016llx",(unsigned long long)r->aux);
                if(n<0 || (size_t)n+2u>=capacity-at) {out[at]=0;return at;}
                at+=(size_t)n;
            }
            out[at++]='\n';out[at]=0;
        }
    }
    return at;
}
