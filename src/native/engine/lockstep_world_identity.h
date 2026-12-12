/* Snapshot import observation only. Saved UniverseIDs identify loaded objects;
 * runtime IDs and display codes are not portable identities. Objects created
 * after loading remain unknown. No engine registry or simulation state writes. */
#ifndef SESSION_BUFFER   /* a build without lockstep_mem_count.h (the Linux gate, standalone tests): nothing given back */
#define SESSION_BUFFER(var) ((void)0)
#define SESSION_HEAP(var) ((void)0)
#endif
#define WORLD_IDENTITY_ENTRY 0x79f720u
#define WORLD_IDENTITY_CAPACITY 4194304u /* at most half full: 2.1 million saved objects (a checkpoint at tick 1200 of the seed snapshot imports 525870) */
#define WORLD_IDENTITY_PROBES 256u
typedef unsigned char (*world_identity_fn)(void *,void *);
typedef struct { uint64_t runtime,saved; } world_identity_entry;
static world_identity_entry *world_identities;
static SRWLOCK world_identity_lock=SRWLOCK_INIT;
static volatile LONG64 world_identity_calls,world_identity_count,world_identity_failures,world_identity_late,world_identity_sealed_writes;
/* Sealed once at the first live frame (boot phase 3): the only writer is the
 * load-time import observer, so from then on the table is immutable and
 * lookups read it without the lock. A write after the seal is refused. */
static volatile LONG world_identity_sealed;
static uint64_t world_identity_original_word,world_identity_patched_word;
static int world_identity_installed,world_identity_restored;

/* Only the canonical [0xHEX] save representation is accepted. A successful
 * native import with another representation fails this diagnostic closed. */
static int world_identity_parse(void *source,uint64_t *out) {
    unsigned char storage[32],text[21];uint64_t length,capacity;uintptr_t address;
    if(!read_local(source,storage,sizeof(storage))) return 0;
    memcpy(&length,storage+16,8);memcpy(&capacity,storage+24,8);
    if(length<5 || length>20 || capacity<length) return 0;
    if(capacity<16) address=(uintptr_t)source;
    else memcpy(&address,storage,8);
    if(!read_local((void*)address,text,(size_t)length+1) || text[0]!='[' || text[1]!='0' ||
       text[2]!='x' || text[length-1]!=']' || text[length]) return 0;
    uint64_t value=0;
    for(unsigned i=3;i<length-1;i++) {
        unsigned digit=text[i]>='0' && text[i]<='9' ? text[i]-'0' :
            text[i]>='a' && text[i]<='f' ? text[i]-'a'+10 : 16;
        if(digit>15) return 0;value=(value<<4)|digit;
    }
    if(!value) return 0;*out=value;return 1;
}
static unsigned world_identity_bucket(uint64_t runtime) {
    runtime^=runtime>>33;runtime*=0xff51afd7ed558ccdULL;runtime^=runtime>>33;
    return (unsigned)runtime&(WORLD_IDENTITY_CAPACITY-1);
}
/* Per-thread caches of the sealed table. Once world_identity_seal has run the table never changes (a write is refused), so
 * runtime -> saved (or none) is a fixed function, and the busiest askers (on the pathing thread the order hash and the agent
 * RNG key of each of ~10,000 agents every tick, on the MoveWorker the walks) read a few hundred KB of their own instead of a
 * random line of the 64 MB table each time. A slab is read and written by its own thread only: a thread takes one at its
 * first lookup after the seal, threads after the last slab ask the table. A slab holds for one seal of one table of one
 * size; a write (tests: a table reset and filled again) turns the caches off until the next seal. */
#define WORLD_ID_CACHE_SLABS 16u
#define WORLD_ID_CACHE_ENTRIES 65536u /* power of two (1 MB a slab: about one ID in eight of a 10,000-agent pass shares a line) */
typedef struct {uint64_t runtime,saved;} world_id_cache_entry;
typedef struct {world_id_cache_entry *entries;LONG64 epoch,count;const void *table;uint64_t hits,misses;} world_id_cache_slab;
static world_id_cache_slab world_id_slabs[WORLD_ID_CACHE_SLABS];
static volatile LONG world_id_slab_next;
static volatile LONG64 world_id_epoch;        /* 0: off; a new value at each seal */
static LONG64 world_id_epochs;                /* seals so far */
static _Thread_local int world_id_slab=-1;    /* this thread's slab; -2: none left */
static world_id_cache_slab *world_id_cache_here(void) {
    int s=world_id_slab;
    if(s==-1) {
        const LONG next=InterlockedIncrement(&world_id_slab_next)-1;
        s=world_id_slab=next<(LONG)WORLD_ID_CACHE_SLABS?(int)next:-2;
    }
    if(s<0) return NULL;
    world_id_cache_slab *slab=&world_id_slabs[s];
    const LONG64 epoch=*(volatile LONG64*)&world_id_epoch,count=*(volatile LONG64*)&world_identity_count;
    if(!epoch) return NULL;
    if(slab->epoch!=epoch || slab->table!=(const void*)world_identities || slab->count!=count) {
        if(!slab->entries) {slab->entries=VirtualAlloc(NULL,sizeof(*slab->entries)*WORLD_ID_CACHE_ENTRIES,MEM_COMMIT|MEM_RESERVE,PAGE_READWRITE);SESSION_BUFFER(slab->entries);}
        if(!slab->entries) return NULL;
        memset(slab->entries,0,sizeof(*slab->entries)*WORLD_ID_CACHE_ENTRIES);
        slab->epoch=epoch;slab->table=world_identities;slab->count=count;
    }
    return slab;
}
static int world_identity_record(uint64_t runtime,uint64_t saved) {
    if(!world_identities || !runtime || !saved) return 0;
    int ok=0;unsigned bucket=world_identity_bucket(runtime);
    AcquireSRWLockExclusive(&world_identity_lock);
    if(world_identity_sealed) {++world_identity_sealed_writes;ReleaseSRWLockExclusive(&world_identity_lock);return 0;}
    InterlockedExchange64(&world_id_epoch,0);   /* the table changes: no cache until it is sealed again */
    for(unsigned i=0;i<WORLD_IDENTITY_PROBES;i++) {
        world_identity_entry *e=&world_identities[(bucket+i)&(WORLD_IDENTITY_CAPACITY-1)];
        if(e->runtime==runtime) {ok=e->saved==saved;break;}
        if(!e->runtime) {
            if(world_identity_count>=WORLD_IDENTITY_CAPACITY/2) break;
            e->runtime=runtime;e->saved=saved;++world_identity_count;ok=1;break;
        }
    }
    ReleaseSRWLockExclusive(&world_identity_lock);return ok;
}
static uint64_t world_identity_probe(uint64_t runtime) {
    unsigned bucket=world_identity_bucket(runtime);
    for(unsigned i=0;i<WORLD_IDENTITY_PROBES;i++) {
        const world_identity_entry *e=&world_identities[(bucket+i)&(WORLD_IDENTITY_CAPACITY-1)];
        if(e->runtime==runtime) return e->saved;
        if(!e->runtime) break;
    }
    return 0;
}
static uint64_t world_identity_lookup(uint64_t runtime) {
    if(!world_identities || !runtime) return 0;
    /* Acquire read of the seal; it was published under the exclusive lock
     * after every earlier writer released it. */
    if(*(volatile LONG*)&world_identity_sealed) {
        world_id_cache_slab *slab=world_id_cache_here();
        if(!slab) return world_identity_probe(runtime);
        world_id_cache_entry *e=&slab->entries[world_identity_bucket(runtime)&(WORLD_ID_CACHE_ENTRIES-1u)];
        if(e->runtime==runtime) {++slab->hits;return e->saved;}
        const uint64_t saved=world_identity_probe(runtime);
        e->runtime=runtime;e->saved=saved;++slab->misses;return saved;
    }
    AcquireSRWLockShared(&world_identity_lock);uint64_t saved=world_identity_probe(runtime);
    ReleaseSRWLockShared(&world_identity_lock);return saved;
}
/* The calling thread's cache entry for runtime into its cache, ahead of world_identity_lookup (a prefetch: no state). */
static void world_identity_prefetch(uint64_t runtime) {
    if(!world_identities || !runtime || !*(volatile LONG*)&world_identity_sealed) return;
    world_id_cache_slab *slab=world_id_cache_here();
    if(slab) __builtin_prefetch(&slab->entries[world_identity_bucket(runtime)&(WORLD_ID_CACHE_ENTRIES-1u)]);
}
/* Cache hits and misses over every slab (status rows; each slab's counters are its thread's, read without a lock). */
static void world_id_cache_counts(uint64_t *hits,uint64_t *misses,unsigned *slabs) {
    *hits=*misses=0;*slabs=0;
    for(unsigned i=0;i<WORLD_ID_CACHE_SLABS;i++) if(world_id_slabs[i].entries) {
        *hits+=*(volatile uint64_t*)&world_id_slabs[i].hits;*misses+=*(volatile uint64_t*)&world_id_slabs[i].misses;++*slabs;
    }
}
/* Portable keys of created objects for ordering and keying modules, DEFAULT OFF:
 * native_gate_portable_created (needs native_gate_created_identities).
 *
 * world_identity_lookup stays saved-only (non-zero means "imported object").
 * world_identity_key is what a module uses where it orders, keys or includes an
 * object by identity. Off, it is exactly the saved lookup (class SAVED or NONE)
 * and every consumer behaves as before. On, an object without a saved ID but
 * with a created identity (lockstep_world_created.h) has class CREATED and its
 * created ID.
 *
 * Total order of every ordering consumer: (class, ID) with
 *   SAVED (0) by saved UniverseID  <  CREATED (1) by created ID  <  NONE (2)
 * by the consumer's own local fallback (runtime ID or native position), so
 * saved objects keep their keys and their order relative to each other, and
 * created objects take the place among the unportable entries that they had
 * before, sorted by a portable ID. Created IDs carry bit 63 and the saved IDs
 * of X4 lie far below it, but consumers compare the class, not the bit.
 *
 * Timing. A created ID is assigned at the gate boundary after the frame that
 * created the object (main thread, MoveWorker joined). During its creation
 * frame an object is NONE on every client and CREATED from the next frame on;
 * the table changes only at that boundary, identically on every client, so
 * the switch itself is deterministic. A NONE decision in the creation frame is
 * as portable as the consumer's fallback (natural RNG stream, native order).
 * Consumers that cache a lookup compare world_identity_generation(), which
 * changes whenever the created table changes. */
enum {WORLD_KEY_SAVED=0,WORLD_KEY_CREATED=1,WORLD_KEY_NONE=2};
static volatile LONG world_portable_created;     /* armed once before the first gated frame */
static volatile LONG64 world_created_generation; /* bumped by every created table change */
static uint64_t created_lookup(uint64_t runtime); /* lockstep_world_created.h */
static int world_key_portable(void) {return *(volatile LONG*)&world_portable_created!=0;}
static uint64_t world_identity_key(uint64_t runtime,unsigned *klass) {
    uint64_t id=world_identity_lookup(runtime);
    if(id) {*klass=WORLD_KEY_SAVED;return id;}
    if(runtime && world_key_portable() && (id=created_lookup(runtime))) {*klass=WORLD_KEY_CREATED;return id;}
    *klass=WORLD_KEY_NONE;return 0;
}
/* 0 while the portable keys are off (the saved table never changes after the seal). */
static uint64_t world_identity_generation(void) {
    return world_key_portable()?(uint64_t)InterlockedCompareExchange64(&world_created_generation,0,0):0;
}
/* Saved ID -> runtime ID. The table is keyed by the runtime ID, so before the seal this is a walk of all 4,194,304 entries
 * (64 MB) per call; the UI replay's fleet receipt asked it for every fleet ship every tick (the showcase take wlapse: 20
 * ships, 84 ms of every tick inside the probe, 66% of the MoveWorker's samples). After the seal the table never changes, so
 * a sorted copy of its entries (saved, runtime) answers in a binary search: the same answer (the one runtime ID with that
 * saved ID, 0 when none or more than one), built once per sealed table (count entries, 16 bytes each). Counters in the
 * gate's stats table (world_identity_rev_builds/_hits/_walks/_build_us). */
typedef struct {uint64_t saved,runtime;} world_identity_rev_entry;
static world_identity_rev_entry *world_identity_rev;static uint32_t world_identity_rev_n;
static const world_identity_entry *world_identity_rev_table;static LONG64 world_identity_rev_count=-1;
static SRWLOCK world_identity_rev_lock=SRWLOCK_INIT;
static volatile LONG64 world_identity_rev_builds,world_identity_rev_hits,world_identity_rev_walks,world_identity_rev_build_us;
static int world_identity_rev_cmp(const void *a,const void *b) {
    const world_identity_rev_entry *x=a,*y=b;
    return x->saved<y->saved?-1:x->saved>y->saved?1:x->runtime<y->runtime?-1:x->runtime>y->runtime?1:0;
}
/* Under the exclusive lock: the sorted copy of the sealed table (1 ready). */
static int world_identity_rev_build_locked(void) {
    LARGE_INTEGER t0,t1,f;QueryPerformanceCounter(&t0);
    const LONG64 count=InterlockedCompareExchange64(&world_identity_count,0,0);
    world_identity_rev_entry *rev=count>0?malloc((size_t)count*sizeof(*rev)):NULL;
    if(count>0 && !rev) return 0;
    uint32_t n=0;
    for(unsigned i=0;i<WORLD_IDENTITY_CAPACITY && n<(uint64_t)count;i++)
        if(world_identities[i].runtime) {rev[n].saved=world_identities[i].saved;rev[n].runtime=world_identities[i].runtime;++n;}
    if(n) qsort(rev,n,sizeof(*rev),world_identity_rev_cmp);
    free(world_identity_rev);world_identity_rev=rev;SESSION_HEAP(world_identity_rev);world_identity_rev_n=n;world_identity_rev_table=world_identities;world_identity_rev_count=count;
    QueryPerformanceCounter(&t1);QueryPerformanceFrequency(&f);
    InterlockedIncrement64(&world_identity_rev_builds);
    InterlockedExchange64(&world_identity_rev_build_us,f.QuadPart?(LONG64)((t1.QuadPart-t0.QuadPart)*1000000/f.QuadPart):0);
    return 1;
}
static int world_identity_rev_valid(void) {
    return world_identity_rev_table==world_identities && world_identity_rev_count==InterlockedCompareExchange64(&world_identity_count,0,0);
}
static uint64_t world_identity_rev_find(uint64_t saved) {
    uint32_t lo=0,hi=world_identity_rev_n;
    while(lo<hi) {uint32_t mid=lo+(hi-lo)/2u;if(world_identity_rev[mid].saved<saved) lo=mid+1u;else hi=mid;}
    if(lo>=world_identity_rev_n || world_identity_rev[lo].saved!=saved) return 0;
    if(lo+1u<world_identity_rev_n && world_identity_rev[lo+1u].saved==saved) return 0;   /* more than one: as the walk */
    return world_identity_rev[lo].runtime;
}
static uint64_t world_identity_reverse(uint64_t saved) {
    if(!world_identities || !saved) return 0;
    if(*(volatile LONG*)&world_identity_sealed) {
        uint64_t runtime=0;int done=0;
        AcquireSRWLockShared(&world_identity_rev_lock);
        if(world_identity_rev_valid()) {runtime=world_identity_rev_find(saved);done=1;}
        ReleaseSRWLockShared(&world_identity_rev_lock);
        if(!done) {
            AcquireSRWLockExclusive(&world_identity_rev_lock);
            if(world_identity_rev_valid() || world_identity_rev_build_locked()) {runtime=world_identity_rev_find(saved);done=1;}
            ReleaseSRWLockExclusive(&world_identity_rev_lock);
        }
        if(done) {InterlockedIncrement64(&world_identity_rev_hits);return runtime;}
    }
    uint64_t runtime=0;unsigned matches=0;
    InterlockedIncrement64(&world_identity_rev_walks);
    AcquireSRWLockShared(&world_identity_lock);
    for(unsigned i=0;i<WORLD_IDENTITY_CAPACITY;i++)
        if(world_identities[i].runtime && world_identities[i].saved==saved) {runtime=world_identities[i].runtime;++matches;}
    ReleaseSRWLockShared(&world_identity_lock);
    return matches==1?runtime:0;
}
/* gate.runtime_of's form: the first entry in table order with that saved ID (a walk), from the index when the ID is unique
 * there or absent. */
static uint64_t world_identity_runtime_of(uint64_t saved) {
    if(!world_identities || !saved) return 0;
    if(*(volatile LONG*)&world_identity_sealed) {
        uint64_t runtime=0;int state=0;   /* 1 answered, 2 several: walk */
        AcquireSRWLockExclusive(&world_identity_rev_lock);
        if(world_identity_rev_valid() || world_identity_rev_build_locked()) {
            uint32_t lo=0,hi=world_identity_rev_n;
            while(lo<hi) {uint32_t mid=lo+(hi-lo)/2u;if(world_identity_rev[mid].saved<saved) lo=mid+1u;else hi=mid;}
            if(lo>=world_identity_rev_n || world_identity_rev[lo].saved!=saved) state=1;
            else if(lo+1u<world_identity_rev_n && world_identity_rev[lo+1u].saved==saved) state=2;
            else {runtime=world_identity_rev[lo].runtime;state=1;}
        }
        ReleaseSRWLockExclusive(&world_identity_rev_lock);
        if(state==1) {InterlockedIncrement64(&world_identity_rev_hits);return runtime;}
    }
    InterlockedIncrement64(&world_identity_rev_walks);
    for(unsigned i=0;i<WORLD_IDENTITY_CAPACITY;i++) if(world_identities[i].saved==saved) return world_identities[i].runtime;
    return 0;
}
/* Waits for any in-flight import write, then closes writes for good; the reverse index is made for the sealed table at once
 * (the boot's first live frame), not in a later tick. */
static void world_identity_seal(void) {
    if(!world_identities || world_identity_sealed) return;
    AcquireSRWLockExclusive(&world_identity_lock);InterlockedExchange(&world_identity_sealed,1);
    InterlockedExchange64(&world_id_epoch,++world_id_epochs);   /* the per-thread caches hold from here on */
    ReleaseSRWLockExclusive(&world_identity_lock);
    AcquireSRWLockExclusive(&world_identity_rev_lock);
    if(!world_identity_rev_valid()) world_identity_rev_build_locked();
    ReleaseSRWLockExclusive(&world_identity_rev_lock);
}
static unsigned char world_identity_observe(world_identity_fn original,void *object,void *source,int loading) {
    if(!loading) {InterlockedIncrement64(&world_identity_late);return original(object,source);}
    uint64_t saved=0,runtime=0;int parsed=world_identity_parse(source,&saved);
    unsigned char result=original(object,source); /* exactly once, same arguments/result */
    InterlockedIncrement64(&world_identity_calls);
    if(result && parsed) join_ids_imported(object,saved);   /* a hot joiner's saved IDs (lockstep_join_ids.h) */
    /* A hot joiner (lockstep_join.h) records the session's portable key for the save's ID: a saved ID of the
     * session's boot snapshot as here, a created ID in the created table, nothing for an unportable object. */
    int joined=result && parsed && join_import_active() && read_local((unsigned char*)object+8,&runtime,8)?join_import(saved,runtime,&saved):0;
    if(joined) return result;
    if(!result || !parsed || !read_local((unsigned char*)object+8,&runtime,8) ||
       !world_identity_record(runtime,saved)) InterlockedIncrement64(&world_identity_failures);
    else {snapshot_import_capture(object,runtime,saved);world_trace_import_capture(object,runtime,saved);portable_import_capture(object,runtime,saved);transition_import_capture(object,runtime,saved);origin_import_capture(object,runtime,saved);}
    return result;
}
static unsigned char world_identity_import(void *object,void *source) {
    return world_identity_observe((world_identity_fn)(thunk+944),object,source,boot_mode && boot_phase>0 && boot_phase<3);
}
static int world_identity_swap(uint64_t expected,uint64_t value) {
    DWORD old,ignored;if(!VirtualProtect(X4P(WORLD_IDENTITY_ENTRY),8,PAGE_EXECUTE_READWRITE,&old)) return 0;
    uint64_t actual=(uint64_t)InterlockedCompareExchange64((volatile LONG64*)(X4P(WORLD_IDENTITY_ENTRY)),(LONG64)value,(LONG64)expected);
    VirtualProtect(X4P(WORLD_IDENTITY_ENTRY),8,old,&ignored);FlushInstructionCache(GetCurrentProcess(),X4P(WORLD_IDENTITY_ENTRY),8);return actual==expected;
}
static void world_identity_restore(void) {
    if(!world_identity_installed) return;
    world_identity_restored=world_identity_swap(world_identity_patched_word,world_identity_original_word);
    if(world_identity_restored) world_identity_installed=0;
    /* Keep the small bounded index alive until process exit: Lua diagnostics
     * may query it after stop, and an in-flight callback must retain storage. */
}
static int world_identity_install(void) {
    if(!hash_ok(X4P(WORLD_IDENTITY_ENTRY),160,"e4b75e8f26ba55fd42052ef36c992382fdd7a36e2c2cd14a9e61c774a09e68af")) return 0;
    intptr_t distance=(intptr_t)(thunk+976)-(intptr_t)(X4P(WORLD_IDENTITY_ENTRY)+5);
    if(distance<INT32_MIN || distance>INT32_MAX) return 0;
    world_identities=VirtualAlloc(NULL,sizeof(*world_identities)*WORLD_IDENTITY_CAPACITY,MEM_COMMIT|MEM_RESERVE,PAGE_READWRITE);
    if(!world_identities) return 0;
    SESSION_BUFFER(world_identities);   /* given back by gate.release once this copy is done (lockstep_mem_count.h) */
    if(!thunk_slot_ready(944)) return 0;
    memcpy(&world_identity_original_word,X4P(WORLD_IDENTITY_ENTRY),8);world_identity_patched_word=world_identity_original_word;
    unsigned char *patch=(unsigned char*)&world_identity_patched_word;patch[0]=0xe9;int32_t rel=(int32_t)distance;memcpy(patch+1,&rel,4);
    if(!world_identity_swap(world_identity_original_word,world_identity_patched_word)) return 0;
    world_identity_installed=1;return 1;
}
