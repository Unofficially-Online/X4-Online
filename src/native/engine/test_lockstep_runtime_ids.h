/* native_gate_runtime_ids: a stand-in AutoIDMap with the native list operations
 * (EnsureFreeSlots, InsertAtSlot, Remove as read from 0xcc670, 0xcc500, 0xcbe70),
 * two "processes" with different pre-load histories, the same load after the set.
 * The native functions themselves are pinned on the image test. */
typedef struct {unsigned char *map;unsigned blocks;} test_rid_process;
static uint64_t *test_rid_entry(unsigned char *map,uint32_t slot) {return (uint64_t*)rid_slot(map,slot);}
static void test_rid_append_block(unsigned char *map,unsigned block) {
    /* EnsureFreeSlots: a new block's slots, in order, at the tail. */
    unsigned char *base=VirtualAlloc(NULL,0xaaaac0,MEM_COMMIT|MEM_RESERVE,PAGE_READWRITE);assert(base);
    memcpy(map+0x58+block*8u,&base,8);
    const uint32_t first=block*0x100000u+1u,last=block*0x100000u+0x100000u;
    uint32_t tail=*(uint32_t*)(map+0x54);
    if(tail) {uint64_t *t=test_rid_entry(map,tail);*t=(*t&0xffffffffULL)|((uint64_t)first<<32);}
    else *(uint32_t*)(map+0x50)=first;
    for(uint32_t slot=first;slot<=last;slot++) *test_rid_entry(map,slot)=(slot==first?(uint64_t)tail:(uint64_t)(slot-1u))|(slot<last?(uint64_t)(slot+1u)<<32:0u);
    *(uint32_t*)(map+0x54)=last;*(uint32_t*)(map+0x44)+=0x100000u;
}
static test_rid_process test_rid_new(void) {
    test_rid_process p;p.map=VirtualAlloc(NULL,0x1000,MEM_COMMIT|MEM_RESERVE,PAGE_READWRITE);assert(p.map);p.blocks=1;
    InitializeCriticalSection((CRITICAL_SECTION*)(p.map+0x10));test_rid_append_block(p.map,0);return p;
}
static void test_rid_free_process(test_rid_process *p) {
    for(unsigned b=0;b<32u;b++) {void *base;memcpy(&base,p->map+0x58+b*8u,8);if(base) assert(VirtualFree(base,0,MEM_RELEASE));}
    DeleteCriticalSection((CRITICAL_SECTION*)(p->map+0x10));assert(VirtualFree(p->map,0,MEM_RELEASE));
}
/* AssignNewID: EnsureFreeSlots, then the head through InsertAtSlot. */
static uint64_t test_rid_insert(test_rid_process *p) {
    unsigned char *map=p->map;
    if(*(uint32_t*)(map+0x44)<RID_FREE_MIN) test_rid_append_block(map,p->blocks++);
    const uint32_t slot=*(uint32_t*)(map+0x50);assert(slot);
    uint64_t *e=test_rid_entry(map,slot);const uint32_t prev=(uint32_t)*e,next=(uint32_t)(*e>>32);
    if(!prev) *(uint32_t*)(map+0x50)=next;
    else {uint64_t *q=test_rid_entry(map,prev);*q=(*q&0xffffffffULL)|((uint64_t)next<<32);}
    if(!next) *(uint32_t*)(map+0x54)=prev;
    else {uint64_t *q=test_rid_entry(map,next);*q=(*q&0xffffffff00000000ULL)|prev;}
    unsigned entry;unsigned char *b=rid_bucket(map,slot,&entry);
    *e=(uint64_t)(uintptr_t)map;*(uint32_t*)(b+0x1c)|=1u<<(entry*4u+16u);
    *(uint32_t*)(map+0x40)+=1u;*(uint32_t*)(map+0x44)-=1u;*(uint64_t*)(map+0x38)+=1u;
    return ((uint64_t)rid_slot_generation(map,slot)<<25)|slot;
}
/* Remove as native: generation, unused, appended at the tail. */
static uint64_t test_rid_remove_native(void *mapv,uint64_t id) {
    unsigned char *map=mapv;const uint32_t slot=(uint32_t)id&0x1ffffffu;
    CRITICAL_SECTION *lock=(CRITICAL_SECTION*)(map+0x10);EnterCriticalSection(lock);
    unsigned entry;unsigned char *b=rid_bucket(map,slot,&entry);uint64_t ok=0;
    if(b && ((*(uint32_t*)(b+0x1c)>>(entry*4u+16u))&1u) && rid_slot_generation(map,slot)==((uint32_t)(id>>25)&0xffffu)) {
        *(uint32_t*)(b+0x1c)&=~(0xfu<<(entry*4u+16u));
        uint32_t *g=(uint32_t*)(b+0x18+(entry>>1)*4u);const unsigned shift=(entry&1u)*16u;
        const uint32_t next=(((*g>>shift)&0xffffu)+1u)&0xffffu;*g=(*g&~(0xffffu<<shift))|(next<<shift);
        const uint32_t tail=*(uint32_t*)(map+0x54);*test_rid_entry(map,slot)=tail;
        if(!tail) *(uint32_t*)(map+0x50)=slot;
        else {uint64_t *q=test_rid_entry(map,tail);*q=(*q&0xffffffffULL)|((uint64_t)slot<<32);}
        *(uint32_t*)(map+0x54)=slot;*(uint32_t*)(map+0x40)-=1u;*(uint32_t*)(map+0x44)+=1u;ok=1;
    }
    LeaveCriticalSection(lock);return ok;
}
static uint64_t test_rid_stub_result;
static uint64_t test_rid_remove_stub(void *map,uint64_t id) {(void)map;(void)id;return test_rid_stub_result;}
/* The pre-load history: live objects stay (their IDs returned), the rest are freed. */
static unsigned test_rid_preload(test_rid_process *p,uint64_t *live,unsigned stay,unsigned transient) {
    for(unsigned i=0;i<transient;i++) assert(test_rid_remove_native(p->map,test_rid_insert(p)));
    for(unsigned i=0;i<stay;i++) live[i]=test_rid_insert(p);
    return stay;
}
/* The same load on both: long enough to run through block 0 into block 1; objects freed along the way, none handed out again;
 * the pre-load objects die early. Returns a digest of every ID handed out. */
static uint64_t test_rid_load(test_rid_process *p,const uint64_t *old,unsigned olds,uint32_t count,uint64_t *keep,unsigned keeps) {
    uint64_t digest=0;static uint64_t ring[64];memset(ring,0,sizeof(ring));
    for(uint32_t i=0;i<count;i++) {
        if(i==100) for(unsigned k=0;k<olds;k++) rid_remove(p->map,old[k]);
        uint64_t id=test_rid_insert(p);digest=lockstep_mix(digest^id);
        if(i<keeps) keep[i]=id;
        if(i%3==0) { /* a transient: freed a little later */
            uint64_t *r=&ring[i%64];if(*r) assert(rid_remove(p->map,*r)&1u);*r=id;
        }
    }
    return digest;
}
static void test_runtime_ids(void) {
    uint64_t saved_issued=stats.issued;DWORD saved_ui=ui_thread;uint32_t saved_active=stats.active;int saved_boot=boot_mode,saved_phase=boot_phase;
    int saved_world=world_identity_installed;world_identity_entry *saved_ids=world_identities;
    void *saved_map=*(void**)(X4P(RID_MAP));
    /* Slot layout: 3 slots per 32-byte bucket, IDs generation<<25 | slot. */
    test_rid_process a=test_rid_new(),b=test_rid_new();
    {
        unsigned entry;unsigned char *bucket=rid_bucket(a.map,4,&entry);void *base;memcpy(&base,a.map+0x58,8);
        assert(bucket==(unsigned char*)base+0x20 && entry==0);bucket=rid_bucket(a.map,3,&entry);assert(bucket==(unsigned char*)base && entry==2);
        assert(!rid_bucket(a.map,0,&entry) && !rid_bucket(a.map,0x100001,&entry) && !rid_bucket(a.map,0x2000001,&entry));
    }
    /* Different pre-load histories: 300 and 1500 transients, the same 40 live objects at different slots. */
    uint64_t old_a[40],old_b[40];test_rid_preload(&a,old_a,40,300);test_rid_preload(&b,old_b,40,1500);
    rid_base=0x10000;
    assert(old_a[0]!=old_b[0] && *(uint32_t*)(a.map+0x50)==341 && *(uint32_t*)(b.map+0x50)==1541);
    /* Refusals leave the map as it was. */
    {
        const rid_counts_t before=rid_counts(b.map);
        assert(!rid_apply(b.map,1000) && !strcmp(rid_stage,"head_past_base"));
        void *second=(void*)1;memcpy(b.map+0x60,&second,8);assert(!rid_apply(b.map,0x10000) && !strcmp(rid_stage,"block_layout"));second=NULL;memcpy(b.map+0x60,&second,8);
        uint32_t saved=*(uint32_t*)(b.map+0x44);*(uint32_t*)(b.map+0x44)=5;assert(!rid_apply(b.map,0x10000) && !strcmp(rid_stage,"free_count"));*(uint32_t*)(b.map+0x44)=saved;
        uint64_t *hole=test_rid_entry(b.map,0x5000),keep=*hole;*hole=0;assert(!rid_apply(b.map,0x10000) && !strcmp(rid_stage,"fresh_run"));*hole=keep;
        *(uint32_t*)(b.map+0x44)=saved+1u;assert(!rid_apply(b.map,0x10000) && !strcmp(rid_stage,"freed_run"));*(uint32_t*)(b.map+0x44)=saved;
        const rid_counts_t after=rid_counts(b.map);assert(!memcmp(&before,&after,sizeof(before)));
    }
    /* The set: both lists start at the agreed slot and end after block 0; everything freed before is off the list. */
    assert(rid_apply(a.map,0x10000) && rid_head_before==341 && rid_cut==300 && rid_skipped==0x10000-341);
    assert(rid_apply(b.map,0x10000) && rid_head_before==1541 && rid_cut==1500);
    {
        const rid_counts_t x=rid_counts(a.map),y=rid_counts(b.map);
        assert(x.head==0x10000 && x.tail==RID_BLOCK_LAST && x.free==RID_BLOCK_LAST-0x10000u+1u && y.head==x.head && y.tail==x.tail && y.free==x.free);
        assert(!(uint32_t)*test_rid_entry(a.map,0x10000) && !(*test_rid_entry(a.map,RID_BLOCK_LAST)>>32));
        assert(rid_walk(a.map) && !rid_below_base);
    }
    /* The Remove wrapper: on, every freed slot leaves the tail again; the same load then hands out the same IDs, a plain counter
     * through block 0 into block 1. Without the wrapper the old and the freed slots come back, in the order they died. */
    rid_remove_native=test_rid_remove_native;InterlockedExchange(&rid_active,1);rid_dropped=0;
    static uint64_t keep_a[512],keep_b[512];
    *(void**)(X4P(RID_MAP))=a.map;
    uint64_t digest_a=test_rid_load(&a,old_a,39,1100000,keep_a,512);
    const LONG64 freed=39+(366667-64); /* the old objects, every third ID less the ring's first 64 */
    assert(rid_dropped==freed && !rid_failures);
    assert(rid_walk(a.map) && !rid_below_base);
    *(void**)(X4P(RID_MAP))=b.map;
    uint64_t digest_b=test_rid_load(&b,old_b,39,1100000,keep_b,512);
    assert(rid_dropped==2*freed && !rid_failures && digest_a==digest_b);
    assert(!memcmp(keep_a,keep_b,sizeof(keep_a)) && keep_a[0]==0x10000 && keep_a[511]==0x10000+511);
    {
        const rid_counts_t x=rid_counts(a.map),y=rid_counts(b.map);
        assert(x.head==y.head && x.tail==y.tail && x.free==y.free && x.live==y.live);
        assert(x.head==0x10000u+1100000u && x.tail==2u*RID_BLOCK_LAST && x.free==x.tail-x.head+1u && x.generation==y.generation);
    }
    /* Past block 0: the next slot in order, never a recycled one; the order objects died in does not matter. */
    {
        const uint64_t x=test_rid_insert(&a),y=test_rid_insert(&b);assert(x==y && x==0x10000u+1100000u);
    }
    /* The limit: the head entering block 29 stops the gate, one block before the lists at the top of the table. */
    {
        rid_mode=RID_SET;*(void**)(X4P(RID_MAP))=a.map;
        const uint32_t saved_head=*(uint32_t*)(a.map+0x50);
        *(uint32_t*)(a.map+0x50)=RID_BLOCK_LIMIT*RID_BLOCK_LAST;assert(rid_frame(1) && !rid_failures);
        *(uint32_t*)(a.map+0x50)=RID_BLOCK_LIMIT*RID_BLOCK_LAST+1u;assert(!rid_frame(1) && !strcmp(rid_stage,"ids_exhausted"));
        assert(rid_limit==RID_LIMIT_MAX && RID_LIMIT_MAX==29u*0x100000u);
        /* The status names the limit (the probe's long-session notices read head= and limit=); 0 outside set mode. */
        {char text[900];assert(rid_status(text,sizeof(text))>0 && strstr(text," limit=30408704") && strstr(text," head=30408705 "));}
        /* A test's lower limit (native_gate_runtime_ids_limit): N slots past the head at the seal; set mode before the seal only. */
        rid_failures=0;rid_stage="set";rid_high=0;   /* the limit counts the highest slot the head stood on (recycling moves the head back) */
        assert(!rid_limit_set(0) && !rid_limit_set(RID_LIMIT_MAX+1u) && !rid_limit_after && rid_limit==RID_LIMIT_MAX);
        rid_sealed=1;assert(!rid_limit_set(1000u) && !rid_limit_after);rid_sealed=0;
        rid_mode=RID_OBSERVE;assert(!rid_limit_set(1000u) && !rid_limit_after);rid_mode=RID_SET;
        assert(rid_limit_set(1000u) && rid_limit_after==1000u && rid_limit==RID_LIMIT_MAX);   /* applied at the seal */
        *(uint32_t*)(a.map+0x50)=0x200000u;assert(rid_frame(1) && !rid_failures);           /* not before */
        /* The seal (rid_seal calls it with the head there): that head plus N, the same on every client (the head is). */
        rid_limit_seal(0x200000u);assert(rid_limit==0x200000u+1000u);
        *(uint32_t*)(a.map+0x50)=0x200000u+1000u;assert(rid_frame(1) && !rid_failures);
        *(uint32_t*)(a.map+0x50)=0x200000u+1001u;assert(!rid_frame(1) && !strcmp(rid_stage,"ids_exhausted"));
        {char text[900];assert(rid_status(text,sizeof(text))>0 && strstr(text," limit=2098152"));}
        /* never past the table's limit */
        /* the highest slot counts, not the head: a head back on a recycled slot below the limit still stops after a slot past it */
        *(uint32_t*)(a.map+0x50)=0x1000u;assert(!rid_frame(1) && rid_high==0x200000u+1001u);
        {char text[900];assert(rid_status(text,sizeof(text))>0 && strstr(text," head=4096 ") && strstr(text," high=2098153 recycle=off"));}
        rid_failures=0;rid_stage="set";rid_high=0;rid_limit_after=RID_LIMIT_MAX;rid_limit_seal(0x200000u);assert(rid_limit==RID_LIMIT_MAX);
        rid_limit_after=5;rid_limit_seal(RID_LIMIT_MAX+3u);assert(rid_limit==RID_LIMIT_MAX);
        rid_limit_after=0;rid_limit=1234u;rid_limit_seal(0x200000u);assert(rid_limit==1234u);   /* no test limit: nothing changes */
        rid_limit=RID_LIMIT_MAX;rid_limit_after=0;
        /* The free-set digest (fdigest=): the same slots freed in an epoch, in any order and on any thread, fold the same; a slot
         * below the agreed base (a process's own object) does not count; another set, or the same free an epoch later, differs. */
        {
            const uint32_t at=saved_head+16u;   /* fresh slots of a and b (the same head): generation 0 on both */
            assert(saved_head==*(uint32_t*)(b.map+0x50) && !rid_slot_generation(a.map,at) && !rid_slot_generation(b.map,at+2u));
            const uint32_t saved_base=rid_base;rid_base=0x10000u;
            uint64_t d[3];uint32_t epochs[3];
            for(unsigned run=0;run<3;run++) {
                rid_free_total=rid_free_sum=rid_free_digest=rid_free_epoch=0;rid_free_count=rid_free_last=0;
                unsigned char *map=run==1?b.map:a.map;
                if(run==1) {rid_free_note(map,at+2u);rid_free_note(map,at);rid_free_note(map,0x500u);rid_free_note(map,at+1u);}   /* b: another order, one pre-arm slot */
                else {rid_free_note(map,at);rid_free_note(map,at+1u);if(run==0) rid_free_note(map,at+2u);}
                rid_free_close(599);assert(!rid_free_digest && rid_free_count==(run==2?2u:3u));      /* not an epoch boundary */
                rid_free_close(600);
                if(run==2) {rid_free_note(map,at+2u);rid_free_close(1200);}                          /* run 2: the last free one epoch later */
                else {rid_free_close(1200);}                                                         /* an empty epoch folds too */
                d[run]=rid_free_digest;epochs[run]=(uint32_t)rid_free_epoch;
                assert(!rid_free_sum && !rid_free_count);
            }
            assert(d[0]==d[1] && d[0]!=d[2] && epochs[0]==2 && epochs[1]==2 && epochs[2]==2 && rid_free_total==3);
            {char text[900];rid_mode=RID_SET;assert(rid_status(text,sizeof(text))>0 && strstr(text," frees=3 fepoch=2:1 fdigest="));}
            rid_free_total=rid_free_sum=rid_free_digest=rid_free_epoch=0;rid_free_count=rid_free_last=0;rid_base=saved_base;
        }
        *(uint32_t*)(a.map+0x50)=saved_head;rid_failures=0;rid_stage="set";rid_mode=RID_OFF;rid_digest=0;rid_next_id=0;rid_frames_done=0;rid_high=0;
        {char text[900];assert(rid_status(text,sizeof(text))>0 && strstr(text," limit=0"));}
    }
    /* What the digest and the word mean: the next ID only. The pre-load history (+0x38 counts, here 300 and 1500 transients) and frees
     * landing on other ticks (tail, free, live) do not move it; a creation on one client only does, and the rolling digest keeps it. */
    {
        rid_mode=RID_SET;uint64_t digest_one=7,digest_two=7,next_one,next_two;
        assert(*(uint64_t*)(a.map+0x38)!=*(uint64_t*)(b.map+0x38)); /* the histories differ */
        *(void**)(X4P(RID_MAP))=a.map;rid_digest=digest_one;assert(rid_frame(100));digest_one=rid_digest;next_one=rid_next_id;
        *(void**)(X4P(RID_MAP))=b.map;rid_digest=digest_two;assert(rid_frame(100));digest_two=rid_digest;next_two=rid_next_id;
        assert(digest_one==digest_two && next_one==next_two && (next_one&0x1ffffffu)==*(uint32_t*)(a.map+0x50) && (next_one>>25)==rid_slot_generation(a.map,*(uint32_t*)(a.map+0x50)));
        /* A free on one client now, on the other later: the head stays, so nothing differs. */
        const uint32_t saved_tail=*(uint32_t*)(b.map+0x54),saved_free=*(uint32_t*)(b.map+0x44),saved_live=*(uint32_t*)(b.map+0x40);
        *(uint32_t*)(b.map+0x54)=saved_tail-1u;*(uint32_t*)(b.map+0x44)=saved_free+391u;*(uint32_t*)(b.map+0x40)=saved_live-391u;
        *(void**)(X4P(RID_MAP))=a.map;rid_digest=digest_one;assert(rid_frame(101));digest_one=rid_digest;
        *(void**)(X4P(RID_MAP))=b.map;rid_digest=digest_two;assert(rid_frame(101));digest_two=rid_digest;
        assert(digest_one==digest_two);
        *(uint32_t*)(b.map+0x54)=saved_tail;*(uint32_t*)(b.map+0x44)=saved_free;*(uint32_t*)(b.map+0x40)=saved_live;
        const uint64_t extra=test_rid_insert(&b);assert(extra);
        *(void**)(X4P(RID_MAP))=a.map;rid_digest=digest_one;assert(rid_frame(102));digest_one=rid_digest;next_one=rid_next_id;
        *(void**)(X4P(RID_MAP))=b.map;rid_digest=digest_two;assert(rid_frame(102));digest_two=rid_digest;next_two=rid_next_id;
        assert(digest_one!=digest_two && next_one!=next_two);
        /* The other client catches up: the word agrees again, the digest stays different. */
        const uint64_t late=test_rid_insert(&a);assert(late);
        *(void**)(X4P(RID_MAP))=a.map;rid_digest=digest_one;assert(rid_frame(103));digest_one=rid_digest;next_one=rid_next_id;
        *(void**)(X4P(RID_MAP))=b.map;rid_digest=digest_two;assert(rid_frame(103));digest_two=rid_digest;next_two=rid_next_id;
        assert(digest_one!=digest_two && next_one==next_two);
        rid_mode=RID_OFF;rid_digest=0;rid_next_id=0;rid_frames_done=0;
    }
    /* Failing loud: an object from before the set freed behind the wrapper's back is found by the walk; a removed slot that is
     * not at the tail stops the gate; another map passes through untouched. */
    {
        *(void**)(X4P(RID_MAP))=a.map;rid_failures=0;
        assert(test_rid_remove_native(a.map,old_a[39]));
        assert(!rid_walk(a.map) && !strcmp(rid_stage,"below_base") && rid_below_base==1 && rid_failures==1);rid_failures=0;
        assert(rid_remove_call(test_rid_remove_stub,(unsigned char*)b.map,5)==0 && !rid_failures); /* another map */
        test_rid_stub_result=1;
        assert(rid_remove_call(test_rid_remove_stub,a.map,5)==1 && rid_failures==1 && !strcmp(rid_stage,"remove_not_tail"));rid_failures=0;
        test_rid_stub_result=0;
    }
    InterlockedExchange(&rid_active,0);rid_remove_native=NULL;
    test_rid_free_process(&a);test_rid_free_process(&b);
    /* Saved map digest: independent of the table's order, sensitive to one ID. */
    {
        world_identity_entry *table=VirtualAlloc(NULL,sizeof(*table)*WORLD_IDENTITY_CAPACITY,MEM_COMMIT|MEM_RESERVE,PAGE_READWRITE);assert(table);
        world_identities=table;
        table[5]=(world_identity_entry){.runtime=0x10000,.saved=0x2d};table[900]=(world_identity_entry){.runtime=0x12345,.saved=0xa214c};
        table[901]=(world_identity_entry){.runtime=(1ULL<<25)|7,.saved=0x176cef};
        rid_map_fold();const uint64_t sum=rid_map_sum;uint32_t buckets[RID_BUCKETS];memcpy(buckets,rid_buckets,sizeof(buckets));
        assert(rid_map_count==3 && rid_map_min==0x10000 && rid_map_max==((1ULL<<25)|7) && rid_map_generations==1);
        world_identity_entry t=table[5];table[5]=table[900];table[900]=t;
        rid_map_fold();assert(rid_map_sum==sum && !memcmp(buckets,rid_buckets,sizeof(buckets)));
        table[5].runtime+=1;rid_map_fold();assert(rid_map_sum!=sum && memcmp(buckets,rid_buckets,sizeof(buckets)));
        char row[640];rid_sealed=1;assert(rid_map_row(row,sizeof(row))>0 && strstr(row,"count=3 sum=") && strstr(row," buckets="));
        unsigned commas=0;for(const char *c=row;*c;c++) commas+=*c==',';assert(commas==RID_BUCKETS-1u);
        VirtualFree(table,0,MEM_RELEASE);world_identities=saved_ids;
    }
    /* Who allocates: load phase by direct caller, play phase by X4 return addresses; one row per distinct stack. */
    {
        memset(rid_callers,0,sizeof(rid_callers));rid_caller_count=0;rid_caller_overflow=0;rid_sealed=0;
        uint32_t frames[RID_STACK];unsigned n=rid_frames_of(X4P(0x3d2431),frames);assert(n==1 && frames[0]==0x3d2431);
        rid_note_caller(frames,n,RID_ROUTE_SHARED,CREATED_MOVEWORKER);rid_note_caller(frames,n,RID_ROUTE_SHARED,CREATED_MOVEWORKER);
        n=rid_frames_of(X4P(0xc0039),frames);assert(n==1);rid_note_caller(frames,n,RID_ROUTE_SHARED,CREATED_OTHER);
        n=rid_frames_of((void*)1,frames);assert(!n);rid_note_caller(frames,n,RID_ROUTE_SHARED,CREATED_MAIN); /* outside the image: no frames */
        assert(rid_caller_count==3);
        char row[512];unsigned found=0;   /* the Lua binding's buffer */
        for(unsigned i=0;rid_caller_row(i,row,sizeof(row));i++) {
            if(strstr(row,"phase=load thread=moveworker route=shared count=2 frames=3d2431,0,0,0,0,0,0,0")) ++found;
            if(strstr(row,"phase=load thread=other route=shared count=1 frames=c0039,0,0,0,0,0,0,0")) ++found;
            if(strstr(row,"phase=load thread=main route=shared count=1 frames=0,0,0,0,0,0,0,0")) ++found;
        }
        assert(found==3 && !rid_caller_row(3,row,sizeof(row)));
        /* An MD cue instance: the same stack with another cue is another row, the name at the row's end. */
        {   const uint32_t cue_frames[RID_FRAMES]={RID_CUE_HANDLER,RID_CUE_CREATE,0x111c477,0x111e50a,0,0,0,0};
            assert(rid_is_cue(cue_frames,8) && !rid_is_cue(cue_frames,1) && !rid_is_cue(cue_frames+1,7));
            static __attribute__((aligned(16))) unsigned char inline_cue[0x100],heap_cue[0x100],bad_cue[0x100];static char long_name[40];
            char name[RID_CUE];uint64_t size=21,capacity=15;void *p=long_name;
            memset(inline_cue,0,sizeof(inline_cue));memcpy(inline_cue+RID_CUE_NAME,"Hull",4);size=4;
            memcpy(inline_cue+RID_CUE_NAME+0x10,&size,8);memcpy(inline_cue+RID_CUE_NAME+0x18,&capacity,8);
            rid_cue_of_static(inline_cue,name);assert(!strcmp(name,"Hull"));
            strcpy(long_name,"PlayerShipHullDamaged");size=21;capacity=31;memset(heap_cue,0,sizeof(heap_cue));
            memcpy(heap_cue+RID_CUE_NAME,&p,8);memcpy(heap_cue+RID_CUE_NAME+0x10,&size,8);memcpy(heap_cue+RID_CUE_NAME+0x18,&capacity,8);
            rid_cue_of_static(heap_cue,name);assert(!strcmp(name,"PlayerShipHullDamaged"));
            memcpy(bad_cue,inline_cue,sizeof(bad_cue));bad_cue[RID_CUE_NAME+1]=' ';rid_cue_of_static(bad_cue,name);assert(!name[0]);
            size=RID_CUE;memcpy(bad_cue+RID_CUE_NAME+0x10,&size,8);rid_cue_of_static(bad_cue,name);assert(!name[0]);
            rid_cue_of_static(NULL,name);assert(!name[0]);
            /* A name past 47 bytes (issue 120: setup.xml's 50-byte achievement cue read as unnamed), one past RID_CUE (its
             * first RID_CUE-1 bytes), one of RID_CUE_SANE (not a name), a long one with a space (not a name). */
            {   static char wide_name[RID_CUE_SANE+8];void *w=wide_name;
                strcpy(wide_name,"DestroyShips_ExternalViewAchievement_ShipDestroyed");size=50;capacity=63;
                memcpy(heap_cue+RID_CUE_NAME,&w,8);memcpy(heap_cue+RID_CUE_NAME+0x10,&size,8);memcpy(heap_cue+RID_CUE_NAME+0x18,&capacity,8);
                rid_cue_of_static(heap_cue,name);assert(!strcmp(name,"DestroyShips_ExternalViewAchievement_ShipDestroyed"));
                memset(wide_name,'q',RID_CUE+20);wide_name[RID_CUE+20]=0;size=RID_CUE+20;capacity=RID_CUE+31;
                memcpy(heap_cue+RID_CUE_NAME+0x10,&size,8);memcpy(heap_cue+RID_CUE_NAME+0x18,&capacity,8);
                rid_cue_of_static(heap_cue,name);assert(strlen(name)==RID_CUE-1 && name[0]=='q' && name[RID_CUE-2]=='q');
                memset(wide_name,'q',RID_CUE_SANE);wide_name[RID_CUE_SANE]=0;size=RID_CUE_SANE;capacity=RID_CUE_SANE+7;
                memcpy(heap_cue+RID_CUE_NAME+0x10,&size,8);memcpy(heap_cue+RID_CUE_NAME+0x18,&capacity,8);
                rid_cue_of_static(heap_cue,name);assert(!name[0]);
                wide_name[3]=' ';size=RID_CUE+20;capacity=RID_CUE+31;
                memcpy(heap_cue+RID_CUE_NAME+0x10,&size,8);memcpy(heap_cue+RID_CUE_NAME+0x18,&capacity,8);
                rid_cue_of_static(heap_cue,name);assert(!name[0]);
                p=long_name;memcpy(heap_cue+RID_CUE_NAME,&p,8);
            }
            unsigned before=rid_caller_count;rid_sealed=1;
            rid_note_caller_cue(cue_frames,8,RID_ROUTE_SHARED,CREATED_MOVEWORKER,"PlayerShipHullDamaged");
            rid_note_caller_cue(cue_frames,8,RID_ROUTE_SHARED,CREATED_MOVEWORKER,"PlayerShipHullDamaged");
            rid_note_caller_cue(cue_frames,8,RID_ROUTE_SHARED,CREATED_MOVEWORKER,"Hull");
            rid_note_caller(cue_frames,8,RID_ROUTE_SHARED,CREATED_MOVEWORKER);
            assert(rid_caller_count==before+3);
            unsigned named=0;
            for(unsigned i=0;rid_caller_row(i,row,sizeof(row));i++) {
                if(strstr(row,"count=2 frames=caab18,1111aaa,111c477,111e50a,0,0,0,0 cue=PlayerShipHullDamaged")) ++named;
                if(strstr(row,"count=1 frames=caab18,1111aaa,111c477,111e50a,0,0,0,0 cue=Hull")) ++named;
                if(strstr(row,"count=1 frames=caab18,1111aaa,111c477,111e50a,0,0,0,0") && !strstr(row,"cue=")) ++named;
            }
            assert(named==3);
            /* From a stack that is not X4's cue path: no name, no fault. */
            rid_cue_name(name);assert(!name[0]);
            /* An AI script context (issue 117): the script's name with "ai.", inline or behind the pointer; not from this stack. */
            {   const uint32_t ai_frames[RID_FRAMES]={RID_CUE_HANDLER,RID_AI_CREATE,0x106f549,0x106ed25,0,0,0,0};
                assert(rid_is_ai(ai_frames,8) && !rid_is_cue(ai_frames,8) && !rid_is_ai(cue_frames,8) && !rid_is_ai(ai_frames,1));
                static __attribute__((aligned(16))) unsigned char script[0x80];static char script_name[40];void *sp=script_name;
                memset(script,0,sizeof(script));memcpy(script+RID_AI_NAME,"move.die",8);size=8;capacity=15;
                memcpy(script+RID_AI_NAME+0x10,&size,8);memcpy(script+RID_AI_NAME+0x18,&capacity,8);
                rid_ai_of_script(script,name);assert(!strcmp(name,"ai.move.die"));
                strcpy(script_name,"order.fight.attack.object");size=25;capacity=31;memcpy(script+RID_AI_NAME,&sp,8);
                memcpy(script+RID_AI_NAME+0x10,&size,8);memcpy(script+RID_AI_NAME+0x18,&capacity,8);
                rid_ai_of_script(script,name);assert(!strcmp(name,"ai.order.fight.attack.object"));
                script_name[5]=' ';rid_ai_of_script(script,name);assert(!name[0]);
                size=0;memcpy(script+RID_AI_NAME+0x10,&size,8);rid_ai_of_script(script,name);assert(!name[0]);
                rid_ai_of_script(NULL,name);assert(!name[0]);
                rid_ai_name(name);assert(!name[0]);
            }
            memset(rid_callers,0,sizeof(rid_callers));rid_caller_count=0;rid_sealed=0;
            rid_note_caller(frames,1,RID_ROUTE_SHARED,CREATED_MOVEWORKER);rid_note_caller(frames,1,RID_ROUTE_SHARED,CREATED_MOVEWORKER);
            n=rid_frames_of(X4P(0xc0039),frames);rid_note_caller(frames,n,RID_ROUTE_SHARED,CREATED_OTHER);
            n=rid_frames_of((void*)1,frames);rid_note_caller(frames,n,RID_ROUTE_SHARED,CREATED_MAIN);
            n=rid_frames_of(X4P(0x3d2431),frames);}
        rid_sealed=1;n=rid_frames_of(X4P(0x3d2431),frames);assert(!n); /* the test's own stack is outside the image */
        rid_note_caller(frames,n,RID_ROUTE_SHARED,CREATED_MOVEWORKER);assert(rid_caller_count==4);
        /* The same stack on another route is another row; only the first frames show. */
        rid_note_caller(frames,n,RID_ROUTE_UI,CREATED_MOVEWORKER);assert(rid_caller_count==5);
        memset(rid_callers,0,sizeof(rid_callers));rid_caller_count=0;
        {
            const uint32_t deep[]={1,2,3,4,5,6,7,8,9,10};rid_note_caller(deep,10,RID_ROUTE_VIEW,CREATED_MOVEWORKER);
            assert(rid_caller_row(0,row,sizeof(row))>0 && strstr(row,"phase=play thread=moveworker route=view count=1 frames=1,2,3,4,5,6,7,8") && !strstr(row,",9"));
            /* The widest row fits the Lua buffer. */
            memset(rid_callers,0,sizeof(rid_callers));rid_caller_count=0;
            uint32_t wide[RID_FRAMES];memset(wide,0xff,sizeof(wide));
            char longest[RID_CUE];memset(longest,'x',RID_CUE-1);longest[RID_CUE-1]=0;
            rid_caller_add_cue(wide,1,CREATED_MOVEWORKER,RID_ROUTE_SHARED,longest);
            for(unsigned i=0;i<RID_CALLERS;i++) if(rid_callers[i].count) rid_callers[i].count=UINT64_MAX;
            assert(rid_caller_row(0,row,sizeof(row))>0 && strstr(row,"count=18446744073709551615") && strstr(row,longest));
        }
        memset(rid_callers,0,sizeof(rid_callers));rid_caller_count=0;
        for(unsigned i=0;i<RID_CALLERS;i++) {uint32_t f[RID_FRAMES]={i+1000u,0,0,0,0,0};rid_caller_add(f,1,0,RID_ROUTE_SHARED);}
        assert(rid_caller_count==RID_CALLERS/2u && rid_caller_overflow>0);
        /* Late callers (soak 11 Dec: the stack of the moved allocations came after the table was full on one PC): the stacks that
         * miss the full table get a late entry, listed after the table's rows, key= then late=1. */
        {   assert(rid_caller_late_count>0 && rid_caller_late_count<=RID_CALLERS_LATE && rid_caller_late_count+rid_caller_late_replaced==RID_CALLERS/2u);
            const int64_t over=rid_caller_overflow;
            const uint32_t first[RID_FRAMES]={1000u,0,0,0,0,0};rid_caller_add(first,1,0,RID_ROUTE_SHARED);   /* a table stack stays there */
            assert(rid_caller_overflow==over && rid_caller_count==RID_CALLERS/2u);
            const uint32_t junction[RID_FRAMES]={0x5c0017u,0x5c7a99u,0x5c805bu,0x5c8435u,0x5ca2d6u,0xc08120u,0xb58ca9u,0x106e3fbu};
            rid_caller_add(junction,1,0,RID_ROUTE_SHARED);rid_caller_add(junction,1,0,RID_ROUTE_SHARED);
            assert(rid_caller_overflow==over+2);
            const uint64_t key=rid_caller_hash(junction,1,0,RID_ROUTE_SHARED,NULL);
            {   /* a ui stack of the same bucket does not replace it */
                uint32_t ui[RID_FRAMES]={0};const unsigned bucket=(unsigned)(key>>32)&(RID_CALLERS_LATE-1u);
                for(ui[0]=1;((unsigned)(rid_caller_hash(ui,1,0,RID_ROUTE_UI,NULL)>>32)&(RID_CALLERS_LATE-1u))!=bucket;ui[0]++) {}
                const uint64_t replaced=rid_caller_late_replaced;rid_caller_add(ui,1,0,RID_ROUTE_UI);
                assert(rid_caller_late_replaced==replaced && rid_callers_late[bucket].hash==key && rid_caller_overflow==over+3);
            }
            const int rows_were=rid_rows_on;rid_rows_on=1;
            char want[48];snprintf(want,sizeof(want)," key=%08x late=1",(uint32_t)key);
            char row[512];unsigned listed=0,late_rows=0,hits=0,first_hits=0;
            for(unsigned i=0;rid_caller_row(i,row,sizeof(row));i++) {
                ++listed;
                if(strstr(row," late=1")) {++late_rows;assert(listed>RID_CALLERS/2u);}   /* after every table row */
                if(strstr(row,"phase=play thread=moveworker route=shared count=2 frames=5c0017,5c7a99,5c805b,5c8435,5ca2d6,c08120,b58ca9,106e3fb key=") &&
                   strstr(row,want)) ++hits;
                if(strstr(row," count=2 frames=3e8,0,0,0,0,0,0,0 key=")) ++first_hits;
            }
            assert(hits==1 && first_hits==1 && late_rows==rid_caller_late_count && listed==RID_CALLERS/2u+rid_caller_late_count);
            assert(rid_caller_row(listed-1u,row,sizeof(row))>0 && strstr(row," late=1"));   /* by index, outside a pass */
            assert(!rid_caller_row(listed,row,sizeof(row)));
            char text[1200];assert(rid_status(text,sizeof(text))>0);
            char counts[64];snprintf(counts,sizeof(counts)," caller_late=%u/%llu",rid_caller_late_count,(unsigned long long)rid_caller_late_replaced);
            assert(strstr(text,counts));
            rid_rows_on=rows_were;
        }
        memset(rid_callers_late,0,sizeof(rid_callers_late));rid_caller_late_count=0;rid_caller_late_replaced=0;
        memset(rid_callers,0,sizeof(rid_callers));rid_caller_count=0;rid_caller_overflow=0;rid_sealed=0;
    }
    /* Arming: only before the load, on the UI thread, with the identities; rerun accepted only with the same base. */
    {
        stats.active=1;stats.issued=0;ui_thread=GetCurrentThreadId();boot_mode=1;boot_phase=0;world_identity_installed=1;
        rid_mode=RID_OFF;
        boot_phase=1;assert(!rid_arm(0) && !strcmp(rid_stage,"phase"));boot_phase=0;
        world_identities=NULL;assert(!rid_arm(0) && !strcmp(rid_stage,"identities"));world_identities=saved_ids?saved_ids:(world_identity_entry*)image;
        assert(!rid_arm(RID_BASE_MAX+1u) && !strcmp(rid_stage,"base_range"));
        assert(!rid_arm(0) && !strcmp(rid_stage,"pins")); /* the plain image has no pinned code */
        world_identities=saved_ids;
    }
    /* Status at the widest values fits the Lua buffer. */
    {
        rid_mode=RID_SET;rid_base=RID_BASE_MAX;rid_installed=rid_restored=1;rid_stage="remove_not_tail";rid_failures=INT64_MAX;rid_frames_done=UINT64_MAX;
        rid_head_before=rid_cut=rid_skipped=rid_below_base=UINT32_MAX;memset(&rid_now,0xff,sizeof(rid_now));rid_dropped=rid_caller_overflow=INT64_MAX;rid_digest=UINT64_MAX;
        rid_map_count=rid_map_generations=rid_load_count=rid_caller_count=UINT32_MAX;rid_map_sum=rid_load_sum=rid_map_min=rid_map_max=UINT64_MAX;
        rid_next_id=UINT64_MAX;memset(&rid_before,0,sizeof(rid_before));memset(rid_local_now,0xff,sizeof(rid_local_now));
        char text[900];assert(rid_status(text,sizeof(text))>0 && strstr(text,"mode=set base=524288 installed=1 restored=1 stage=remove_not_tail ") && strstr(text," next=ffffffffffffffff allocs="));
        {   /* with the late callers at their widest: the Windows binding's buffer (lua_runtime_ids_status, 1,200 bytes) */
            rid_caller_late_count=UINT32_MAX;rid_caller_late_replaced=UINT64_MAX;char wide[1200];
            assert(rid_status(wide,sizeof(wide))>0 && strstr(wide," caller_late=4294967295/18446744073709551615"));
            rid_caller_late_count=0;rid_caller_late_replaced=0;
        }
        memset(rid_local_now,0,sizeof(rid_local_now));
        rid_mode=RID_OFF;rid_base=0;rid_installed=rid_restored=0;rid_stage="idle";rid_failures=0;rid_frames_done=0;rid_head_before=rid_cut=rid_skipped=rid_below_base=0;
        memset(&rid_now,0,sizeof(rid_now));rid_next_id=0;rid_dropped=rid_caller_overflow=0;rid_digest=0;rid_map_count=rid_map_generations=rid_load_count=rid_caller_count=0;
        rid_map_sum=rid_load_sum=rid_map_min=rid_map_max=0;
        assert(rid_status(text,sizeof(text))>0 && strstr(text,"mode=off base=0 "));
    }
    *(void**)(X4P(RID_MAP))=saved_map;world_identities=saved_ids;world_identity_installed=saved_world;
    stats.issued=saved_issued;ui_thread=saved_ui;stats.active=saved_active;boot_mode=saved_boot;boot_phase=saved_phase;
    printf("runtime IDs list/set/remove/digest/callers/arming/status tests PASS\n");
}
/* Local allocations: two clients whose cameras differ. */
static test_rid_process *test_rid_current;
static unsigned test_rid_assign_calls;
static uint64_t test_rid_assign_stub(void *object) {
    const uint64_t id=test_rid_insert(test_rid_current);memcpy((unsigned char*)object+8,&id,8);++test_rid_assign_calls;return id;
}
static void *test_rid_allocate(size_t size) {return VirtualAlloc(NULL,size,MEM_COMMIT|MEM_RESERVE,PAGE_READWRITE);}
static void *test_rid_allocate_null(size_t size) {(void)size;return NULL;}
static void test_rid_use(test_rid_process *p,rid_local_t *from,rid_local_t *to) {
    if(from) memcpy(from,rid_local,sizeof(rid_local));
    memcpy(rid_local,to,sizeof(rid_local));*(void**)(X4P(RID_MAP))=p->map;test_rid_current=p;
}
#define TEST_RID_ROUTE(expected,...) do {const uint32_t f[]={__VA_ARGS__};assert(rid_route_of(f,sizeof(f)/sizeof(*f))==(expected));} while(0)
static void test_runtime_ids_local(void) {
    uint32_t saved_active=stats.active;DWORD saved_ui=ui_thread;void *saved_map=*(void**)(X4P(RID_MAP));int saved_created=created_installed;
    test_rid_process a=test_rid_new(),b=test_rid_new();uint64_t old[8];unsigned char object[16];
    static rid_local_t lists_a[RID_ROUTES],lists_b[RID_ROUTES];
    test_rid_preload(&a,old,8,300);test_rid_preload(&b,old,8,1500);
    assert(rid_apply(a.map,0x10000) && rid_apply(b.map,0x10000));
    rid_base=0x10000;rid_failures=0;rid_dropped=0;
    rid_remove_native=test_rid_remove_native;rid_assign_native=test_rid_assign_stub;
    ui_thread=GetCurrentThreadId();stats.active=1;
    /* The refusals: not set mode, after the seal, no hook, the wrong build, a taken block, no memory. */
    {
        *(void**)(X4P(RID_MAP))=a.map;rid_mode=RID_OBSERVE;assert(!rid_local_arm() && !strcmp(rid_stage,"local_phase"));
        rid_mode=RID_SET;rid_sealed=1;assert(!rid_local_arm() && !strcmp(rid_stage,"local_phase"));rid_sealed=0;
        created_installed=0;assert(!rid_local_arm() && !strcmp(rid_stage,"local_hook"));
        created_installed=1;assert(!rid_local_arm() && !strcmp(rid_stage,"local_pins")); /* the plain image has no pinned code */
        rid_allocate_native=test_rid_allocate_null;assert(!rid_local_build(a.map) && !strcmp(rid_stage,"local_allocate") && !rid_local_built);
        void *taken=(void*)1;memcpy(a.map+0x58+RID_LOCAL_VIEW_BLOCK*8u,&taken,8);assert(!rid_local_build(a.map) && !strcmp(rid_stage,"local_blocks"));
        taken=NULL;memcpy(a.map+0x58+RID_LOCAL_VIEW_BLOCK*8u,&taken,8);
        rid_allocate_native=test_rid_allocate;rid_stage="set";
    }
    /* The lists: the map's own two last blocks, every slot free, in order. */
    assert(rid_local_build(a.map));memcpy(lists_a,rid_local,sizeof(rid_local));
    *(void**)(X4P(RID_MAP))=b.map;assert(rid_local_build(b.map));memcpy(lists_b,rid_local,sizeof(rid_local));
    {
        const rid_local_t *u=&rid_local[RID_ROUTE_UI],*v=&rid_local[RID_ROUTE_VIEW];
        assert(u->head==0x1f00001u && u->tail==0x1ffffffu && u->free==0xfffffu && v->head==0x1e00001u && v->tail==0x1f00000u && v->free==0x100000u);
        assert(!(uint32_t)*test_rid_entry(b.map,u->head) && (*test_rid_entry(b.map,u->head)>>32)==u->head+1u && !(*test_rid_entry(b.map,u->tail)>>32) && (uint32_t)*test_rid_entry(b.map,u->tail)==u->tail-1u);
        assert(!(*test_rid_entry(b.map,v->tail)>>32) && !rid_slot_used(b.map,v->head) && !rid_slot_generation(b.map,v->head));
        assert(rid_local_of(0x1f00001u)==u && rid_local_of(0x1ffffffu)==u && rid_local_of(0x1f00000u)==v && rid_local_of(0x1e00001u)==v && !rid_local_of(0x1e00000u) && !rid_local_of(0x10000u) && !rid_local_of(0));
        /* The shared list did not see them: the walk and the set still hold. */
        rid_counts_t c=rid_counts(b.map);assert(c.head==0x10000u && c.tail==RID_BLOCK_LAST && rid_walk(b.map));
    }
    /* Routing. */
    InterlockedExchange(&rid_active,1);InterlockedExchange(&rid_local_on,1);rid_sealed=1;rid_mode=RID_SET;
    {
        TEST_RID_ROUTE(RID_ROUTE_SHARED,0x3d2431,0x7429dc,0x5152f2,0x812932,0x8e2716);             /* U::Destructible */
        TEST_RID_ROUTE(RID_ROUTE_SHARED,0xcaab18,0x106321a,0x106f549);                             /* ScriptEventHandler */
        TEST_RID_ROUTE(RID_ROUTE_UI,0x3d2431,0x7429dc,0x80d42e,0x8e26ca,0x86936c,0xaf0fc0);        /* the play23 stack */
        TEST_RID_ROUTE(RID_ROUTE_UI,0x3d1dd1,0x7426f8,0x80d1c7);                                   /* the other constructor */
        TEST_RID_ROUTE(RID_ROUTE_UI,0x997000,0xaf0fc0);                                            /* whatever the instance factory makes */
        TEST_RID_ROUTE(RID_ROUTE_VIEW,0xaddb73,0xada912,0xadab6e,0x9bd5f9);                        /* ICom::Message, from the simulation's events */
        TEST_RID_ROUTE(RID_ROUTE_VIEW,0x350ecb,0x7c7f9e,0x7da1c1,0xada8d5,0xadaa42);               /* the action a message start makes */
        TEST_RID_ROUTE(RID_ROUTE_UI,0xaddb73,0xada912,0xb3bb00);                                   /* the same from the UI's own slot */
        TEST_RID_ROUTE(RID_ROUTE_UI,0x116e538,0x75529d);TEST_RID_ROUTE(RID_ROUTE_UI,0xb1feab);TEST_RID_ROUTE(RID_ROUTE_UI,0xac472d);TEST_RID_ROUTE(RID_ROUTE_UI,0x779302,0xe186d2);
        TEST_RID_ROUTE(RID_ROUTE_VIEW,0x3d2431,0x7429dc,0x8e1b44,0x95bb77,0xd72456);               /* EffectObject */
        TEST_RID_ROUTE(RID_ROUTE_VIEW,0xd7313c,0xd74acb,0x818cb9,0x818193,0x81345c);               /* EffectObjectCreator, from the simulation */
        TEST_RID_ROUTE(RID_ROUTE_UI,0xd7313c,0xd74acb,0x89a7d0,0x121c225);                         /* the same in the render walk: the camera's */
        TEST_RID_ROUTE(RID_ROUTE_VIEW,0xc0039,0xb839a,0x706261,0x99c5b0,0x99c3d6,0x9fdf8b);        /* the camera's sphere: external view (cap0) */
        TEST_RID_ROUTE(RID_ROUTE_VIEW,0xc0039,0xb839a,0x70608e,0x99c5b0);                          /* ... and a cutscene camera */
        TEST_RID_ROUTE(RID_ROUTE_SHARED,0xc0039,0xb839a,0x51ba5b,0x841060);                        /* a body's own sphere stays shared */
        /* Before the seal: shared, except a load effect's view object (inside SpawnEffect outside admitted frames, lockstep_present_rng.h:
         * the busy save's damage effects, 5 Dec); its UI or shared allocations and every other load allocation stay shared. */
        rid_sealed=0;
        TEST_RID_ROUTE(RID_ROUTE_SHARED,0x3d2431,0x7429dc,0x8e1b44,0x95bb77,0xd72456,0xd7346a,0xd74acb,0x522978,0x51ab3b);
        rid_load_effect_depth=1;
        TEST_RID_ROUTE(RID_ROUTE_VIEW,0x3d2431,0x7429dc,0x8e1b44,0x95bb77,0xd72456,0xd7346a,0xd74acb,0x522978,0x51ab3b);
        TEST_RID_ROUTE(RID_ROUTE_SHARED,0x3d2431,0x7429dc,0x5152f2,0x812932,0x8e2716);         /* not a view site */
        TEST_RID_ROUTE(RID_ROUTE_SHARED,0xd7313c,0xd74acb,0x89a7d0,0x121c225);                 /* a UI site: shared at the load */
        TEST_RID_ROUTE(RID_ROUTE_SHARED,0x3d2431);                                            /* one frame: no site */
        rid_load_effect_depth=0;
        TEST_RID_ROUTE(RID_ROUTE_VIEW,0xaddb73);           /* the load's ICom message (its direct caller, the one frame the load keeps) */
        TEST_RID_ROUTE(RID_ROUTE_VIEW,0xae885a);           /* ... and the message config listener's call */
        TEST_RID_ROUTE(RID_ROUTE_SHARED,0xaddb74);TEST_RID_ROUTE(RID_ROUTE_SHARED,0xada800);   /* not a call site; a body: shared */
        TEST_RID_ROUTE(RID_ROUTE_SHARED,0xaddb73,0xada912);   /* a full stack at the load (not the load's one frame): shared */
        TEST_RID_ROUTE(RID_ROUTE_SHARED,0xac472d);           /* a UI call site at the load: shared, as before */
        rid_load_effect_depth=1;
        InterlockedExchange(&rid_local_on,0);TEST_RID_ROUTE(RID_ROUTE_SHARED,0x3d2431,0x7429dc,0x8e1b44,0x95bb77,0xd72456);
        InterlockedExchange(&rid_local_on,1);rid_load_effect_depth=0;rid_sealed=1;
        /* Body ends are exact. */
        TEST_RID_ROUTE(RID_ROUTE_SHARED,0x121c1ef);TEST_RID_ROUTE(RID_ROUTE_UI,0x121c1f0);TEST_RID_ROUTE(RID_ROUTE_UI,0x121c259);TEST_RID_ROUTE(RID_ROUTE_SHARED,0x121c25a);
        TEST_RID_ROUTE(RID_ROUTE_SHARED,0x80d42d);TEST_RID_ROUTE(RID_ROUTE_SHARED,0x80d42f);
        /* Slot 6, and the probe's own frame in it: stays shared, except what the table knows. */
        TEST_RID_ROUTE(RID_ROUTE_UI,0x997000,0xb3bb00);
        InterlockedExchange(&rid_probe_frame,1);
        TEST_RID_ROUTE(RID_ROUTE_SHARED,0x997000,0xb3bb00);TEST_RID_ROUTE(RID_ROUTE_UI,0x80d42e,0xb3bb00);TEST_RID_ROUTE(RID_ROUTE_UI,0x997000,0x121c225);
        InterlockedExchange(&rid_probe_frame,0);
        /* A presentation scope is all local, on its own thread only. */
        InterlockedExchange(&pres_open,1);
        TEST_RID_ROUTE(RID_ROUTE_UI,0x5c0017,0x5c7a99);
        ui_thread=GetCurrentThreadId()+1u;TEST_RID_ROUTE(RID_ROUTE_SHARED,0x5c0017,0x5c7a99);ui_thread=GetCurrentThreadId();
        InterlockedExchange(&pres_open,0);
        TEST_RID_ROUTE(RID_ROUTE_SHARED,0x5c0017,0x5c7a99);
        /* The stock dispatch of this client's presentation ids (a key of its own), on its own thread only. */
        InterlockedExchange(&uirep_dispatch_depth,1);
        TEST_RID_ROUTE(RID_ROUTE_UI,0x5c0017,0x5c7a99);
        ui_thread=GetCurrentThreadId()+1u;TEST_RID_ROUTE(RID_ROUTE_SHARED,0x5c0017,0x5c7a99);ui_thread=GetCurrentThreadId();
        InterlockedExchange(&uirep_dispatch_depth,0);
        /* A view call of this client's alone, on its own thread only. */
        rid_scope(1);TEST_RID_ROUTE(RID_ROUTE_UI,0x5c0017,0x5c7a99);
        const DWORD me=rid_scope_thread;rid_scope_thread=me+1u;TEST_RID_ROUTE(RID_ROUTE_SHARED,0x5c0017,0x5c7a99);rid_scope_thread=me;
        rid_scope(0);TEST_RID_ROUTE(RID_ROUTE_SHARED,0x5c0017,0x5c7a99);assert(!rid_scope_thread);
        /* Off, and before the seal: everything shared. */
        InterlockedExchange(&rid_local_on,0);TEST_RID_ROUTE(RID_ROUTE_SHARED,0x80d42e);InterlockedExchange(&rid_local_on,1);
        rid_sealed=0;TEST_RID_ROUTE(RID_ROUTE_SHARED,0x80d42e);rid_sealed=1;
    }
    /* The case: client a's camera makes 25 more UI elements, on both the same simulation allocations and effects. */
    const rid_counts_t before_a=rid_counts(a.map),before_b=rid_counts(b.map);
    static uint64_t shared_a[100],shared_b[100],view_a[10],view_b[10],ui_a[25];
    test_rid_use(&a,NULL,lists_a);
    for(unsigned i=0;i<100;i++) {
        shared_a[i]=test_rid_insert(&a);
        if(!(i%4)) {ui_a[i/4]=rid_assign_ui(object);assert((ui_a[i/4]&0x1ffffffu)==0x1f00001u+i/4);}
        if(!(i%10)) view_a[i/10]=rid_assign_view(object);
    }
    rid_before=before_a;assert(rid_frame(5));
    const uint64_t next_a=rid_next_id,digest_a=rid_digest;
    char text[900];assert(rid_status(text,sizeof(text))>0 && strstr(text," allocs=100 ") && strstr(text," local=1,ui:25/0/1048550,view:10/0/1048566"));
    assert(rid_now.inserts-before_a.inserts==135);
    test_rid_use(&b,lists_a,lists_b);rid_digest=0;
    for(unsigned i=0;i<100;i++) {
        shared_b[i]=test_rid_insert(&b);
        if(!(i%10)) view_b[i/10]=rid_assign_view(object);
    }
    rid_before=before_b;assert(rid_frame(5));
    assert(rid_next_id==next_a && rid_digest==digest_a && !memcmp(shared_a,shared_b,sizeof(shared_a)) && !memcmp(view_a,view_b,sizeof(view_a)));
    assert(shared_a[0]==0x10000u && shared_a[99]==0x10000u+99u && view_a[0]==0x1e00001u && view_a[9]==0x1e00001u+9u);
    assert(rid_status(text,sizeof(text))>0 && strstr(text," allocs=100 ") && strstr(text," local=1,ui:0/0/1048575,view:10/0/1048566"));
    assert(a.blocks==1u && b.blocks==1u);
    /* A simulation allocation the table does not know on one client only still shows: the barrier's word moves. */
    {
        const uint64_t extra=test_rid_insert(&b);assert(extra);rid_digest=digest_a;
        assert(rid_frame(6));const uint64_t moved=rid_next_id,digest_moved=rid_digest;
        test_rid_use(&a,lists_b,lists_a);rid_digest=digest_a;assert(rid_frame(6));
        assert(rid_next_id!=moved && rid_digest!=digest_moved);
    }
    /* Local frees go back on their own list, generation up, FIFO; the shared fields do not move. */
    {
        rid_counts_t c=rid_counts(a.map);const LONG64 dropped=rid_dropped;const rid_local_t before=rid_local[RID_ROUTE_UI];
        assert(rid_remove(a.map,ui_a[3])&1u);
        rid_counts_t d=rid_counts(a.map);const rid_local_t *u=&rid_local[RID_ROUTE_UI];const uint32_t slot=(uint32_t)ui_a[3];
        assert(d.head==c.head && d.tail==c.tail && d.free==c.free && rid_dropped==dropped);
        assert(u->tail==slot && u->free==before.free+1u && u->frees==1u && u->head==before.head && !rid_slot_used(a.map,slot) && rid_slot_generation(a.map,slot)==1u);
        assert((*test_rid_entry(a.map,before.tail)>>32)==slot && (uint32_t)*test_rid_entry(a.map,slot)==before.tail);
        assert(!rid_remove(a.map,ui_a[3]));                /* a stale ID changes nothing */
        assert(rid_local[RID_ROUTE_UI].frees==1u);
        /* An emptied list takes a freed slot natively. */
        const rid_local_t held=rid_local[RID_ROUTE_VIEW];
        rid_local[RID_ROUTE_VIEW].head=rid_local[RID_ROUTE_VIEW].tail=rid_local[RID_ROUTE_VIEW].free=0;
        assert(rid_remove(a.map,view_a[1])&1u);
        assert(rid_local[RID_ROUTE_VIEW].head==(uint32_t)view_a[1] && rid_local[RID_ROUTE_VIEW].tail==(uint32_t)view_a[1] && rid_local[RID_ROUTE_VIEW].free==1u);
        rid_local[RID_ROUTE_VIEW]=held;
    }
    /* Shared frees: off the tail, nothing recycled, the walk still counts every slot. */
    {
        rid_counts_t c=rid_counts(a.map);const LONG64 dropped=rid_dropped;
        assert(rid_remove(a.map,shared_a[3])&1u);
        rid_counts_t d=rid_counts(a.map);
        assert(d.head==c.head && d.tail==c.tail && d.free==c.free && d.live==c.live-1u && rid_dropped==dropped+1 && rid_walk(a.map));
    }
    /* A list running out: no block is due while it lasts, then the shared list and a stop at the boundary. */
    {
        const uint32_t held=rid_local[RID_ROUTE_UI].free;rid_counts_t c=rid_counts(a.map);
        rid_local[RID_ROUTE_UI].free=RID_LOCAL_MIN;const uint32_t blocks=a.blocks;
        const uint64_t last_local=rid_assign_ui(object);assert((last_local&0x1ffffffu)>=0x1f00001u && a.blocks==blocks && rid_local[RID_ROUTE_UI].free==RID_LOCAL_MIN-1u);
        rid_counts_t d=rid_counts(a.map);assert(d.head==c.head && d.tail==c.tail && d.free==c.free);
        assert(!rid_failures);
        const uint64_t fallback=rid_assign_ui(object);assert(fallback==c.head && rid_failures==1 && !strcmp(rid_stage,"local_exhausted"));
        assert(!rid_frame(7));
        rid_local[RID_ROUTE_UI].free=held-1u;rid_failures=0;rid_stage="set";
    }
    /* The hook end to end: the original once, the row names the route; before the seal the direct caller only. */
    {
        memset(rid_callers,0,sizeof(rid_callers));rid_caller_count=0;rid_caller_overflow=0;
        char row[192];const uint64_t calls=created_calls;test_rid_assign_calls=0;
        rid_rows_on=1;memset(&rid_row_open,0,sizeof(rid_row_open));
        InterlockedExchange(&pres_open,1);
        const uint64_t local=rid_assign(object,X4P(0x3d2431));
        InterlockedExchange(&pres_open,0);
        assert((local&0x1ffffffu)>=0x1f00001u && test_rid_assign_calls==1 && (uint64_t)created_calls==calls+1u);
        assert(rid_caller_count==1 && rid_caller_row(0,row,sizeof(row))>0 && strstr(row,"phase=play ") && strstr(row," route=ui count=1 frames=0,0,0,0,0,0,0,0 key="));
        assert(!rid_row_open.count); /* a local allocation moves no shared ID: no row entry */
        const uint32_t head=*(uint32_t*)(a.map+0x50);
        const uint64_t shared=rid_assign(object,X4P(0x3d2431));
        assert(shared==head && test_rid_assign_calls==2 && rid_caller_count==2);
        {   const uint32_t none[RID_FRAMES]={0};const uint32_t key=(uint32_t)rid_caller_hash(none,1,created_thread_class(),RID_ROUTE_SHARED,NULL);
            assert(rid_row_open.count==1 && rid_row_open.keys==1 && rid_row_open.key[0]==key && rid_row_open.first==(uint32_t)shared && rid_row_open.last==(uint32_t)shared);
            char want[16];snprintf(want,sizeof(want)," key=%08x",key);unsigned seen=0;
            for(unsigned i=0;rid_caller_row(i,row,sizeof(row));i++) seen+=strstr(row," route=shared ")!=NULL && strstr(row,want)!=NULL;
            assert(seen==1);}
        rid_rows_on=0;memset(&rid_row_open,0,sizeof(rid_row_open));
        rid_sealed=0;const uint32_t next_head=*(uint32_t*)(a.map+0x50);
        const uint64_t load=rid_assign(object,X4P(0x3d2431));assert(load==next_head && rid_caller_count==3);
        unsigned loads=0;for(unsigned i=0;rid_caller_row(i,row,sizeof(row));i++) loads+=strstr(row,"phase=load")!=NULL && strstr(row," route=shared count=1 frames=3d2431,0,0,0,0,0,0,0")!=NULL;
        assert(loads==1);
        memset(rid_callers,0,sizeof(rid_callers));rid_caller_count=0;
    }
    /* The status shows a set, armed run; a rerun of the arming is accepted only in set mode. */
    rid_sealed=0;assert(rid_local_arm());rid_mode=RID_OBSERVE;assert(!rid_local_arm());rid_mode=RID_SET;
    InterlockedExchange(&rid_active,0);InterlockedExchange(&rid_local_on,0);InterlockedExchange(&rid_probe_frame,0);
    rid_remove_native=NULL;rid_assign_native=NULL;rid_allocate_native=NULL;rid_local_built=0;memset(rid_local,0,sizeof(rid_local));memset(rid_local_now,0,sizeof(rid_local_now));
    rid_mode=RID_OFF;rid_base=0;rid_sealed=0;rid_failures=0;rid_dropped=0;rid_stage="idle";rid_digest=0;rid_next_id=0;rid_frames_done=0;rid_cut=rid_skipped=rid_head_before=rid_below_base=0;
    memset(&rid_now,0,sizeof(rid_now));memset(&rid_before,0,sizeof(rid_before));
    test_rid_free_process(&a);test_rid_free_process(&b);
    *(void**)(X4P(RID_MAP))=saved_map;stats.active=saved_active;ui_thread=saved_ui;created_installed=saved_created;
    printf("runtime IDs local lists/routing/no-recycle tests PASS\n");
}
/* native_gate_runtime_ids_rows: one row per tick with shared allocations, closed at the gate boundary. */
/* native_gate_runtime_ids_ui_elements: an allocation under SetAttention's handler takes the UI list when that SetAttention's
 * object is a U::UIElement; anything else, or a stack without that frame, stays where the table put it. */
static unsigned char *test_rid_setatt;static unsigned test_rid_setatt_calls;
static void *test_rid_setatt_object(void) {++test_rid_setatt_calls;return test_rid_setatt;}
static void test_runtime_ids_ui_elements(void) {
    void *(*finder)(void)=rid_setatt_object;rid_setatt_object=test_rid_setatt_object;
    static _Alignas(16) unsigned char element[0x40],other[0x40];
    uintptr_t vt=(uintptr_t)(X4P(RID_UI_ELEMENT_VT));memcpy(element,&vt,8);vt=(uintptr_t)(X4P(0x2b7feb8u));memcpy(other,&vt,8);
    const uint32_t under[]={0x116922du,0x115e3bcu,0x1164552u,0x75529du,0x754fffu,0x7534b0u,RID_SETATT_HANDLER_RET,0x3d6fc2u};
    const uint32_t elsewhere[]={0x116922du,0x115e3bcu,0x1164552u,0x75529du,0x754fffu};
    const LONG64 allocs=rid_ui_element_allocs,misses=rid_ui_element_misses;
    rid_ui_elements_on=0;test_rid_setatt=element;test_rid_setatt_calls=0;
    assert(!rid_ui_element_route(under,8) && !test_rid_setatt_calls);                          /* off */
    rid_ui_elements_on=1;
    assert(!rid_ui_element_route(elsewhere,5) && !test_rid_setatt_calls);                      /* no SetAttention handler frame */
    assert(rid_ui_element_route(under,8)==RID_ROUTE_UI && test_rid_setatt_calls==1 && rid_ui_element_allocs==allocs+1);
    test_rid_setatt=other;assert(!rid_ui_element_route(under,8) && rid_ui_element_allocs==allocs+1);   /* a ship: shared */
    {uint64_t id=RID_LOCAL_VIEW_BLOCK*0x100000ull+5u;memcpy(other+8,&id,8);                        /* an effect: its view ID's list */
     assert(rid_ui_element_route(under,8)==RID_ROUTE_VIEW && rid_ui_element_allocs==allocs+2);
     id=RID_LOCAL_UI_BLOCK*0x100000ull+7u;memcpy(other+8,&id,8);assert(rid_ui_element_route(under,8)==RID_ROUTE_UI);
     id=0x162568u;memcpy(other+8,&id,8);assert(!rid_ui_element_route(under,8));memset(other+8,0,8);}                /* a shared ID: shared */
    test_rid_setatt=NULL;assert(!rid_ui_element_route(under,8) && rid_ui_element_misses==misses+1);    /* no frame found */
    rid_ui_elements_on=0;rid_setatt_object=finder;
    printf("runtime IDs UI elements: under SetAttention's handler a U::UIElement's allocation takes the UI list, others and other stacks stay PASS\n");
}
static void test_runtime_ids_rows(void) {
    const int saved_mode=rid_mode,saved_sealed=rid_sealed;char row[1024];
    rid_rows_on=0;rid_mode=RID_OBSERVE;rid_sealed=0;assert(!rid_rows_arm());
    rid_mode=RID_SET;rid_sealed=1;assert(!rid_rows_arm());
    rid_sealed=0;assert(rid_rows_arm() && rid_rows_on && !rid_rows && rid_rows_arm());
    /* Before the seal and on a local route: nothing. */
    rid_row_note(0x11,CREATED_MOVEWORKER,RID_ROUTE_SHARED,0x10001);assert(!rid_row_open.count);
    rid_sealed=1;rid_row_note(0x11,CREATED_MOVEWORKER,RID_ROUTE_UI,0x3e00001);rid_row_note(0x11,CREATED_MOVEWORKER,RID_ROUTE_VIEW,0x3c00001);
    assert(!rid_row_open.count);
    /* A tick: keys sorted, counted, the slots' range, thread classes; the upper hash bits do not count. */
    rid_row_note(0xab00000000000022ULL,CREATED_MOVEWORKER,RID_ROUTE_SHARED,0x10001);
    rid_row_note(0x11,CREATED_OTHER,RID_ROUTE_SHARED,(9ULL<<25)|0x10002);
    rid_row_note(0xcd00000000000022ULL,CREATED_MAIN,RID_ROUTE_SHARED,0x10003);
    const uint64_t seq=rid_row_open.seq,sum=rid_row_open.sum;
    rid_row_close(12689,0x1a8f00);assert(rid_rows==1 && !rid_row_open.count);
    assert(rid_row(0,row,sizeof(row))>0);
    char want[160];snprintf(want,sizeof(want),"index=0 tick=12689 next=00000000001a8f00 count=3 first=10001 last=10003 threads=1/1/1 seq=%016llx sum=%016llx keys=00000011:1,00000022:2",
        (unsigned long long)seq,(unsigned long long)sum);
    assert(!strcmp(row,want));
    /* No allocation: no row. Order counts in seq, not in sum. */
    rid_row_close(12690,0x1a8f00);assert(rid_rows==1);
    rid_row_note(0x11,CREATED_MOVEWORKER,RID_ROUTE_SHARED,0x10004);rid_row_note(0x22,CREATED_MOVEWORKER,RID_ROUTE_SHARED,0x10005);rid_row_note(0x22,CREATED_MOVEWORKER,RID_ROUTE_SHARED,0x10006);
    assert(rid_row_open.seq!=seq && rid_row_open.sum==sum);
    rid_row_close(12691,0x1a8f03);assert(rid_rows==2 && rid_row(1,row,sizeof(row))>0 && strstr(row," keys=00000011:1,00000022:2") && strstr(row," threads=3/0/0 "));
    assert(!rid_row(2,row,sizeof(row)));
    /* More keys than a row holds: the rest are counted apart; the widest row fits the Lua buffer. */
    for(uint32_t k=0;k<RID_ROW_KEYS+3u;k++) rid_row_note(0xffffffff-k,CREATED_MOVEWORKER,RID_ROUTE_SHARED,0x1ffffff);
    rid_row_close(UINT64_MAX,UINT64_MAX);
    rid_row_ring[2].count=rid_row_ring[2].first=rid_row_ring[2].last=UINT32_MAX;
    for(unsigned i=0;i<RID_ROW_KEYS;i++) rid_row_ring[2].key_count[i]=UINT32_MAX;
    assert(rid_row(2,row,sizeof(row))>0 && strstr(row," keys_other=3") && strstr(row,"keys=ffffffe0:4294967295,ffffffe1:") && rid_row_ring[2].keys==RID_ROW_KEYS);
    /* ...and the row names the first and the last four in allocation order (the count was overwritten above: put it back) */
    rid_row_ring[2].count=RID_ROW_KEYS+3u;
    assert(rid_row(2,row,sizeof(row))>0 && strstr(row," keys_other=3 head=ffffffff,fffffffe,fffffffd,fffffffc tail=ffffffe0,ffffffdf,ffffffde,ffffffdd"));
    /* The ring keeps the last RID_ROW_RING rows. */
    rid_rows=RID_ROW_RING+5;assert(rid_row(4,row,sizeof(row))>0 && !strcmp(row,"index=4 evicted=1") && rid_row(5,row,sizeof(row))>0 && strncmp(row,"index=5 evicted",15));
    /* Off: nothing is noted or closed. */
    rid_rows_on=0;rid_rows=0;rid_row_note(0x11,CREATED_MOVEWORKER,RID_ROUTE_SHARED,0x10007);assert(!rid_row_open.count);
    rid_row_close(1,1);assert(!rid_rows);
    memset(rid_row_ring,0,sizeof(rid_row_ring));rid_mode=saved_mode;rid_sealed=saved_sealed;
    printf("runtime IDs rows tick/keys/order/overflow/ring tests PASS\n");
}
static void test_runtime_ids_native_image(const char *path) {
    FILE *file=fopen(path,"rb");assert(file);IMAGE_DOS_HEADER dos;IMAGE_NT_HEADERS64 nt;
    assert(fread(&dos,1,sizeof(dos),file)==sizeof(dos) && dos.e_magic==IMAGE_DOS_SIGNATURE && dos.e_lfanew>0 && dos.e_lfanew<4096);
    assert(!fseek(file,dos.e_lfanew,SEEK_SET) && fread(&nt,1,sizeof(nt),file)==sizeof(nt) && nt.OptionalHeader.SizeOfImage==0x6fa9000);
    unsigned char *prior=image;image=VirtualAlloc(NULL,nt.OptionalHeader.SizeOfImage,MEM_COMMIT|MEM_RESERVE,PAGE_READWRITE);assert(image);
    for(unsigned i=0;i<nt.FileHeader.NumberOfSections;i++) {
        IMAGE_SECTION_HEADER section;assert(fread(&section,1,sizeof(section),file)==sizeof(section));long next=ftell(file);
        if(section.SizeOfRawData) {
            assert(!fseek(file,section.PointerToRawData,SEEK_SET));
            assert(fread((image+section.VirtualAddress),1,section.SizeOfRawData,file)==section.SizeOfRawData);
        }
        assert(!fseek(file,next,SEEK_SET));
    }
    fclose(file);
    assert(rid_pins() && hash_ok(X4P(RID_REMOVE_ENTRY),414,"2ace935f514d696f4be0acbcb538baa81c82ebd95c2839d0f3906a73b340a921"));
    /* The route table: every call goes where the table says, every body is this build's; each one tampered refuses. */
    assert(rid_local_pins());
    for(unsigned i=0;i<RID_SITES;i++) if(rid_sites[i].target) {X4P(rid_sites[i].lo-1u)[0]^=1;assert(!rid_local_pins());X4P(rid_sites[i].lo-1u)[0]^=1;}
    for(unsigned i=0;i<RID_LOCAL_BODIES;i++) {
        unsigned char *first=X4P(rid_local_bodies[i].rva),*last=first+rid_local_bodies[i].size-1u;
        *first^=1;assert(!rid_local_pins());*first^=1;*last^=1;assert(!rid_local_pins());*last^=1;
    }
    assert(rid_local_pins());
    /* native_gate_runtime_ids_ui_elements: SetAttention's prologue and body around the handler call; one byte off refuses */
    assert(rid_ui_element_pins() && !memcmp(X4P(0x3d5740u),"\x41\xff\x92\xe8\x15\x00\x00",7) && !memcmp(X4P(0x3d5669u),"\x48\x8b\xf1",3));
    X4P(0x3d5669u)[0]^=1;assert(!rid_ui_element_pins());X4P(0x3d5669u)[0]^=1;X4P(0x3d5740u)[0]^=1;assert(!rid_ui_element_pins());X4P(0x3d5740u)[0]^=1;
    /* lockstep_join_ids.h: the import's three sites and the ID import, the constructors' returns; one byte off refuses. */
    assert(join_ids_pins());
    /* native_gate_join_cue_ids: the cue import up to its handler call (the node in r15), and the integer attribute reader */
    assert(join_cue_ids_pins() && !memcmp(X4P(0x11121fcu),"\x4d\x8b\xf8",3) && X4P(0x111224eu)[0]==0xe8);
    X4P(0x11121fcu)[0]^=1;assert(!join_cue_ids_pins());X4P(0x11121fcu)[0]^=1;X4P(0x125360u)[0]^=1;assert(!join_cue_ids_pins());X4P(0x125360u)[0]^=1;
    {
        const unsigned tamper[]={0x8e3210,0x8e3205,0x8e573c,0x8e5765,0x8e5672,0x8e576a,0x3d242d,0x3d1dcd,0x9972ef,0x7a9b50,0xccff0};
        for(unsigned i=0;i<sizeof(tamper)/sizeof(*tamper);i++) {X4P(tamper[i])[0]^=1;assert(!join_ids_pins());X4P(tamper[i])[0]^=1;}
        /* The fallback the import passes, and the call each site makes. */
        assert(X4REL(0x8e5671u,*(int32_t*)(X4P(0x8e566d)))==JOIN_IDS_EMPTY && X4REL(0x8e5778u,*(int32_t*)(X4P(0x8e5774)))==JOIN_IDS_EMPTY);
        assert(join_ids_call_is(JOIN_IDS_NODE_SITE,JOIN_IDS_NODE_ENTRY) && join_ids_call_is(JOIN_IDS_CONN_SITE,JOIN_IDS_ATTRIBUTE) &&
               join_ids_call_is(JOIN_IDS_MADE_SITE,JOIN_IDS_MADE_ENTRY) && join_ids_call_is(0x8e5685u,0x79f720u) && join_ids_call_is(0x8e578bu,0x79f720u));
        /* AssignNewID hands InsertAtSlot {bucket, entry} at rsp+0x20 (r9), the slot in r8d, and writes the result to +8. */
        assert(!memcmp(X4P(0xcc2c2),"\x4c\x8d\x4c\x24\x20\x48\x8b\xd6\x48\x8b\xcf\xe8",12) && X4REL(0xcc2d2u,*(int32_t*)(X4P(0xcc2ce)))==JOIN_IDS_INSERT &&
               !memcmp(X4P(0xcc2df),"\x48\x89\x7e\x08",4));
    }
    /* The block EnsureFreeSlots allocates, exactly as rid_allocate does; the play23 stack through the table. */
    assert(!memcmp(X4P(0xcc6ea),"\xc7\x44\x24\x20\x10\x00\x00\x00\xb9\xc0\xaa\xaa\x00\xe8",14) && X4REL(0xcc6fcu,*(int32_t*)(X4P(0xcc6f8)))==RID_ALLOCATE && *(uint32_t*)(X4P(0xcc6f3))==RID_BLOCK_BYTES);
    assert(X4P(0xaf0fc0-5)[0]==0xe8 && 0xaf0fc0u+*(int32_t*)(X4P(0xaf0fc0)-4)==0x868e00u);
    assert(X4P(0x86936c-5)[0]==0xe8 && 0x86936cu+*(int32_t*)(X4P(0x86936c)-4)==0x8e0250u && X4P(0x8e26ca-5)[0]==0xe8 && 0x8e26cau+*(int32_t*)(X4P(0x8e26ca)-4)==0x80d420u);
    /* Block 31's last slot and block size as rid_local_link has them: EnsureFreeSlots' count, 0xfffff + (block != 31). */
    assert(!memcmp(X4P(0xcc751),"\x83\xfb\x1f\x41\x0f\x95\xc0\x41\x81\xc0\xff\xff\x0f\x00",14));
    const unsigned tamper[]={0xcc228,0xcc32b,0xcc500,0xcc660,0xcc670,0xcc843,0xced70,0xcee27};
    for(unsigned i=0;i<sizeof(tamper)/sizeof(*tamper);i++) {X4P(tamper[i])[0]^=1;assert(!rid_pins());X4P(tamper[i])[0]^=1;}
    /* The prefix the thunk relocates, and the entry word rid_install expects. */
    assert(!memcmp(X4P(RID_REMOVE_ENTRY),"\x48\x89\x5c\x24\x08\x48\x89\x6c",8));
    /* AssignNewID: g_UniverseIDMap, its lock +0x10, EnsureFreeSlots, the head +0x50; InsertAtSlot's return (generation<<25 | slot). */
    assert(X4REL(0xcc239u,*(int32_t*)(X4P(0xcc235)))==RID_MAP && !memcmp(X4P(0xcc239),"\x48\x8d\x5f\x10",4) && X4P(0xcc24f)[0]==0xe8 && X4REL(0xcc254u,*(int32_t*)(X4P(0xcc250)))==0xcc670u &&
           !memcmp(X4P(0xcc254),"\x44\x8b\x47\x50",4));
    /* Slot arithmetic as rid_bucket does it: block = (slot-1)>>20 against 0x20, +0x58, low 20 bits / 3 * 0x20. */
    assert(!memcmp(X4P(0xcc27d),"\x8b\xc1\xc1\xe8\x14\x83\xf8\x20",8) && !memcmp(X4P(0xcc287),"\x4c\x8b\x54\xc7\x58",5) && !memcmp(X4P(0xcc291),"\x81\xe1\xff\xff\x0f\x00",6) &&
           !memcmp(X4P(0xcc2a2),"\x48\xc1\xe0\x05",4));
    /* EnsureFreeSlots' threshold and block size; Find's slot and generation fields. */
    {
        unsigned threshold=0,size=0;
        for(unsigned at=0xcc670;at<0xcc670+468-4;at++) {
            if(*(uint32_t*)(X4P(at))==RID_FREE_MIN) threshold=at;
            if(*(uint32_t*)(X4P(at))==0xaaaac0u) size=at;
        }
        assert(threshold && size);
    }
    assert(!memcmp(X4P(0xced87),"\x25\xff\xff\xff\x01",5) && !memcmp(X4P(0xcede9),"\x49\xc1\xe9\x19",4));
    assert(VirtualFree(image,0,MEM_RELEASE));image=prior;
    puts("runtime IDs native pins, map layout and Remove entry verified");
}
/* Recycling of the shared slots (rrc_*, native_gate_runtime_ids_recycle) on simulated clients: each its own stand-in map and
 * recycle state, the same allocations in the same order, every free through Remove's wrapper, the tables on a simulated wire
 * (proposals of step t admitted at t+TEST_RRC_LAG, identical blobs on every client), the boundary's link and freeze. Frees differ
 * as they do in X4: within a step in another order on every other client, one in 10,000 freed 1,500-2,000 steps late on one
 * client, a batch of 480 freed 1,800 steps late on client 2, and a few never freed on one client. Checked: every allocation
 * gets the same ID on every client (the list and the generations stay equal), slots come back (the head stays in block 0 where
 * the same play without recycling appends block 1), a slot one client never frees never comes back, a slot that does not play
 * is not waited for, the receipts are equal, a refused proposal is sent again. A hot joiner (join_at): after the boundary of
 * that step it takes over the saver's (client 1's) live objects, list and recycle state (rrc_join_export / rrc_join_import),
 * its slot silent until its proposals are admitted, and allocates and agrees with the others from then on. With a handover
 * (handover_after > 0) the join as the gate runs it: SAVE_AT 30 steps before T on every session client (rrc_join_open), the
 * joiner's slot silent (stand-ins, not waited for) until H = T + handover_after, HANDOVER applied at H-10 on every client and
 * the joiner (rrc_join_close, H+1), a round open at T decided while the joiner is silent; and the save leaves out one object in
 * 997 (the joiner never has it, the session frees it later; one in 53 is more than a round can peel, so groups fail and slots
 * only come back after the session forgets them): without the hold the joiner links other slots than the session. */
#define TEST_RRC_LAG 3u
#define TEST_RRC_RING 8192u          /* steps a free is scheduled ahead at most */
#define TEST_RRC_SLOTS 8u
typedef struct {uint32_t *items,n,cap;} test_rrc_due;
typedef struct {test_rid_process p;rrc_t r;test_rrc_due due[TEST_RRC_RING];char sent[16][2*(RRC_HEAD_BYTES+RRC_PER_STEP*RRC_CELL_BYTES)+1];} test_rrc_client;
static void test_rrc_use(test_rrc_client *c) {*(void**)(X4P(RID_MAP))=c->p.map;rrc=&c->r;}
static void test_rrc_push(test_rrc_due *d,uint32_t i) {
    if(d->n==d->cap) {d->cap=d->cap?d->cap*2u:64u;d->items=(uint32_t*)realloc(d->items,d->cap*sizeof(*d->items));assert(d->items);}
    d->items[d->n++]=i;
}
/* The step object i (allocated at step born) is freed on client c; 0: never on that client. */
static uint32_t test_rrc_die(uint32_t i,uint32_t born,unsigned c,unsigned clients,uint32_t burst,uint32_t stray) {
    const uint64_t h=lockstep_mix((uint64_t)i*0x9e3779b97f4a7c15ULL+1u),g=lockstep_mix(((uint64_t)i<<8)^c^0x1a7eULL);
    if(!(h%16u)) return 0;                                                 /* lives for good, on every client */
    if(clients>1 && i>=stray && i<stray+40u && c==0) return 0;              /* 40 objects client 1 never frees */
    if(i>=burst && i<burst+480u) return born+500u+(clients>1 && c==1?1800u:0u);   /* a batch, 1,800 steps late on client 2 */
    uint32_t die=born+50u+(uint32_t)((h>>8)%2000u);
    if(!(g%10000u)) die+=1500u+(uint32_t)((g>>16)%500u);                  /* now and then one late on one client */
    return die;
}
/* The frees of run A (9 Dec, two clients on one PC, 150 ms; RUNTIME_IDS fepoch=/frees= of both clients): about 37 shared frees a
 * step, the per-epoch counts of the clients within 0-22 of each other, EXCEPT one batch: at steps 47-49 client 2 alone freed 768
 * shared slots of objects from the load (right after building its own view and UI on the local lists), and client 1 freed only
 * about 30 % of them in the next 10,000 steps. Here: 40 allocations a step; the load's batch (every other object of the first 39
 * steps) freed at 47-49 on every client but client 1, which frees 30 % of it 1,000-9,000 steps later and the rest never; one
 * object in 400 freed 300-4,000 steps late on one client; one in 2,000 never on one client; ids-1's batch of 480 freed 1,800
 * steps late on client 2. test_rrc_live 2: a load's batch of 6,000 (every object of the first 150 steps, freed at 160-162), far more
 * than one round's table peels, so the load level must split it up. */
static unsigned test_rrc_live;
static uint32_t test_rrc_wait;   /* rrc wait in the sessions (0: the sessions written before RRC_WAIT, their numbers) */
/* A key is offered only RRC_WAIT rounds after its free: every key flagged offered in the pool froze at least wait rounds after it. */
static void test_rrc_waited(const rrc_t *r) {
    for(uint32_t i=0;i<r->pool_n;i++) if(r->pool[i].flags&RRC_OFFERED) assert(r->pool[i].round+r->wait<=r->round);
}
static uint32_t test_rrc_die_live(uint32_t i,uint32_t born,unsigned c,unsigned clients,uint32_t per_step,uint32_t burst) {
    const uint64_t h=lockstep_mix((uint64_t)i*0x9e3779b97f4a7c15ULL+1u),g=lockstep_mix(((uint64_t)i<<8)^c^0x11feULL),w=lockstep_mix((uint64_t)i*0xc2b2ae3d27d4eb4fULL^0x57a7ULL);
    if(test_rrc_live==2u && i<150u*per_step) {                             /* a load's batch too big for one table */
        if(c) return 160u+i%3u;
        return w%10u<3u?1160u+(uint32_t)((w>>8)%6000u):0u;
    }
    if(i<39u*per_step && (i&1u)) {                                         /* the load's batch */
        if(c) return 47u+i%3u;
        return w%10u<3u?1047u+(uint32_t)((w>>8)%7000u):0u;
    }
    if(!(h%16u)) return 0;                                                 /* lives for good, on every client */
    if(clients>1 && !((h>>32)%2000u) && (h>>44)%clients==c) return 0;      /* never on this one client */
    if(i>=burst && i<burst+480u) return born+500u+(clients>1 && c==1?1800u:0u);
    uint32_t die=born+20u+(uint32_t)((h>>8)%1500u);
    if(!((h>>40)%400u) && (g>>4)%clients==0u) die+=300u+(uint32_t)((g>>16)%3700u);   /* late on about one client in clients */
    return die;
}
/* clients slots, the first `simulated` of them run (the rest are silent: the relay's stand-ins); recycle on or off. */
/* The joiner's load: the saver's live objects at their slots and generations, every block the saver has (the join save's objects
 * as lockstep_join_ids.h places them). */
static void test_rrc_load(test_rrc_client *joiner,const test_rrc_client *saver) {
    while(joiner->p.blocks<saver->p.blocks) test_rid_append_block(joiner->p.map,joiner->p.blocks++);
    for(uint32_t slot=1;slot<=saver->p.blocks*0x100000u;slot++) {
        if(!rid_slot_used(saver->p.map,slot)) continue;
        unsigned entry;unsigned char *b=rid_bucket(joiner->p.map,slot,&entry);
        rid_slot_set_generation(joiner->p.map,slot,rid_slot_generation(saver->p.map,slot));
        *(uint32_t*)(b+0x1c)|=1u<<(entry*4u+16u);*test_rid_entry(joiner->p.map,slot)=(uint64_t)(uintptr_t)joiner->p.map;
    }
    *(uint32_t*)(joiner->p.map+0x40)=*(uint32_t*)(saver->p.map+0x40);
}
static void test_rrc_session_join(unsigned clients,unsigned simulated,int recycle,uint32_t steps,uint32_t per_step,uint32_t join_at,uint32_t handover_after) {
    test_rrc_client *c[TEST_RRC_SLOTS];const uint64_t total=(uint64_t)steps*per_step;
    /* the session's name first, on stderr beside a failed assert's line, so a failure names its session */
    fprintf(stderr,"runtime IDs recycling session: %u slots (%u playing), recycle %s, join at %u, handover %u later, %u steps x %u\n",
            clients,simulated,recycle?"on":"off",join_at,handover_after,steps,per_step);
    const uint32_t handover=handover_after?join_at+handover_after:join_at+1u;   /* H: the joiner's proposals count from here */
    uint32_t unsaved=0;
    fflush(stderr);
    uint64_t *ids=(uint64_t*)calloc((size_t)total,sizeof(*ids));assert(ids);
    const uint32_t burst=2000u*per_step,stray=1000u*per_step+7u;
    for(unsigned k=0;k<simulated;k++) {
        c[k]=(test_rrc_client*)calloc(1,sizeof(test_rrc_client));assert(c[k]);c[k]->p=test_rid_new();
        if(recycle) {rid_mode=RID_SET;rid_sealed=0;assert(rrc_arm(&c[k]->r,k+1u) && c[k]->r.forget==RRC_FORGET && c[k]->r.wait==RRC_WAIT);if(!test_rrc_live) c[k]->r.forget=8u;c[k]->r.wait=test_rrc_wait;}
    }
    char receipt[TEST_RRC_SLOTS][160],payloads[TEST_RRC_SLOTS*(2*(RRC_HEAD_BYTES+RRC_PER_STEP*RRC_CELL_BYTES)+1)+8];
    uint64_t refusals=0;unsigned joiner=0,level_peak=0;
    for(uint32_t t=1;t<=steps;t++) {
        /* a joiner's slot is the relay's stand-in until its own proposals are admitted */
        unsigned silent_now=((1u<<clients)-1u)&~((1u<<simulated)-1u);
        if(joiner && t<handover+TEST_RRC_LAG) silent_now|=1u<<joiner;
        /* the join's records, every client at the same step: SAVE_AT (T ahead) and the HANDOVER (H ahead; the joiner too) */
        if(handover_after && recycle && t+30u==join_at) for(unsigned k=0;k<simulated;k++) rrc_join_open(&c[k]->r,join_at);
        if(handover_after && recycle && t+10u==handover) for(unsigned k=0;k<simulated;k++) rrc_join_close(&c[k]->r,(uint64_t)handover+1u);
        /* the admission of t: the proposals of t-LAG, the same string on every client */
        payloads[0]=0;
        for(unsigned k=0;k<clients;k++) {
            if(k) strcat(payloads,",");
            if(k<simulated && t>TEST_RRC_LAG && !(joiner && k==joiner && t-TEST_RRC_LAG<handover)) strcat(payloads,c[k]->sent[(t-TEST_RRC_LAG)%16u]);
        }
        for(unsigned k=0;k<simulated;k++) {
            test_rrc_client *x=c[k];test_rrc_use(x);
            if(recycle) {assert(rrc_agree_text(&x->r,x->p.map,t,clients,payloads,silent_now,receipt[k],sizeof(receipt[k]))>0);assert(!strcmp(receipt[k],receipt[0]));}
            /* the frame: the same allocations in the same order */
            for(uint32_t a=0;a<per_step;a++) {
                const uint64_t i=(uint64_t)(t-1u)*per_step+a,id=test_rid_insert(&x->p);
                if(!k) ids[i]=id;else assert(ids[i]==id);
                const uint32_t die=test_rrc_live?test_rrc_die_live((uint32_t)i,t,k,clients,per_step,burst):test_rrc_die((uint32_t)i,t,k,clients,burst,stray);
                if(die && die<=steps) {assert(die>t && die-t<TEST_RRC_RING);test_rrc_push(&x->due[die%TEST_RRC_RING],(uint32_t)i);}
            }
            /* its frees: in allocation order on odd clients, the other way on even ones */
            test_rrc_due *d=&x->due[t%TEST_RRC_RING];
            for(uint32_t m=0;m<d->n;m++) {const uint32_t i=d->items[k%2u?m:d->n-1u-m];assert(rid_remove(x->p.map,ids[i])&1u);}
            d->n=0;
            /* the boundary */
            CRITICAL_SECTION *lock=(CRITICAL_SECTION*)(x->p.map+0x10);EnterCriticalSection(lock);assert(rrc_frame(&x->r,x->p.map,t));LeaveCriticalSection(lock);
            if(x->r.level>level_peak) level_peak=x->r.level;
            /* the proposal of t: a budget that differs by client and step, sometimes none; now and then refused (hex characters: run A's
             * blobs held 40-60 of their 240 bytes before the cells, so 5 to 8 cells fit) */
            const size_t budget=(t+k)%7u?2u*(RRC_HEAD_BYTES+(5u+(t+k)%4u)*RRC_CELL_BYTES):0u;
            char *out=x->sent[t%16u];out[0]=0;
            if(recycle) {
                const int n=rrc_report_text(&x->r,x->p.map,t,budget,out,sizeof(x->sent[0]));
                assert(n>=0 && (size_t)n<=budget && (size_t)n==strlen(out));
                if(n && !((t+3u*k)%11u)) {out[0]=0;rrc_refused(&x->r,t);++refusals;}
            }
        }
        if(join_at && t==join_at) {   /* the join: after the boundary of T, client 1 saves, a new client loads and is admitted */
            assert(recycle && simulated<clients);
            test_rrc_client *j=c[simulated]=(test_rrc_client*)calloc(1,sizeof(test_rrc_client));assert(j);j->p=test_rid_new();
            test_rrc_load(j,c[0]);
            rrc_buf state;CRITICAL_SECTION *lock=(CRITICAL_SECTION*)(c[0]->p.map+0x10);
            EnterCriticalSection(lock);assert(rrc_join_export(&c[0]->r,c[0]->p.map,&state));LeaveCriticalSection(lock);
            assert(!rrc_join_import(&j->r,j->p.map,state.b,state.n-1u,simulated+1u) && !strcmp(j->r.stage,"join_list"));   /* torn */
            {uint32_t blocks=0,high=0;assert(rrc_join_peek(state.b,state.n,&blocks,&high) && blocks==c[0]->p.blocks && !rrc_join_peek(state.b,3,&blocks,&high));}
            assert(rrc_join_import(&j->r,j->p.map,state.b,state.n,simulated+1u) && !strcmp(j->r.stage,"joined") && j->r.own_slot==simulated+1u && j->r.wait==RRC_WAIT);
            j->r.wait=test_rrc_wait;   /* as the session's clients */
            free(state.b);
            assert(j->r.join_open==(handover_after?1u:0u) && j->r.join_t==c[0]->r.join_t);
            assert(j->r.round==c[0]->r.round && j->r.phase==c[0]->r.phase && j->r.pool_n==c[0]->r.pool_n);
            for(unsigned f=0x40;f<0x58;f+=4) if(f!=0x48 && f!=0x4c) assert(*(uint32_t*)(j->p.map+f)==*(uint32_t*)(c[0]->p.map+f));
            /* its own frees from here: what it loaded alive dies on its own schedule (at once if the others had freed it) */
            for(uint64_t i=0;i<(uint64_t)t*per_step;i++) {
                const uint32_t slot=(uint32_t)ids[i]&0x1ffffffu;
                if(!rid_slot_used(j->p.map,slot) || rid_slot_generation(j->p.map,slot)!=(uint32_t)(ids[i]>>25)) continue;
                if(handover_after && i%997u==7u && !(i>=stray && i<stray+40u)) {   /* the save leaves it out: not on the joiner */
                    unsigned entry;unsigned char *b=rid_bucket(j->p.map,slot,&entry);*(uint32_t*)(b+0x1c)&=~(1u<<(entry*4u+16u));
                    *(uint32_t*)(j->p.map+RID_F_LIVE)-=1u;++unsaved;continue;
                }
                uint32_t die=test_rrc_live?test_rrc_die_live((uint32_t)i,1u+(uint32_t)(i/per_step),simulated,clients,per_step,burst):test_rrc_die((uint32_t)i,1u+(uint32_t)(i/per_step),simulated,clients,burst,stray);
                if(!die) continue;
                if(die<=t) die=t+1u;
                if(die<=steps) test_rrc_push(&j->due[die%TEST_RRC_RING],(uint32_t)i);
            }
            joiner=simulated++;
        }
    }
    /* Equal lists: the same next ID, the same slots from head to tail, the same free count, the same generations. The live
     * count (+0x40) is NOT equal and need not be: it counts each client's own objects, and this test has client 1 keep 40 that
     * the others free and lets one client's stragglers lag (as X4 does); what the design promises is the list and so every ID
     * handed out. Each client's live count must match the slots its own map holds. */
    for(unsigned k=0;k<simulated;k++) {
        unsigned char *m=c[k]->p.map;uint32_t used=0;
        for(uint32_t slot=1;slot<=c[k]->p.blocks*0x100000u;slot++) used+=(uint32_t)rid_slot_used(m,slot);
        assert(*(uint32_t*)(m+RID_F_LIVE)==used);
    }
    for(unsigned k=1;k<simulated;k++) {
        unsigned char *m0=c[0]->p.map,*mk=c[k]->p.map;
        assert(c[k]->p.blocks==c[0]->p.blocks && rid_next(m0)==rid_next(mk));
        for(unsigned f=RID_F_FREE;f<=RID_F_TAIL;f+=4) assert(*(uint32_t*)(m0+f)==*(uint32_t*)(mk+f));   /* free, +0x48, generation, head, tail */
        for(uint32_t at=*(uint32_t*)(m0+0x50),bt=*(uint32_t*)(mk+0x50);at || bt;at=(uint32_t)(*test_rid_entry(m0,at)>>32),bt=(uint32_t)(*test_rid_entry(mk,bt)>>32))
            assert(at==bt && !rid_slot_used(m0,at) && !rid_slot_used(mk,at) && rid_slot_generation(m0,at)==rid_slot_generation(mk,at));
        /* off the list a slot may differ (one client's straggler, a stray never freed), never an object both hold */
        for(uint32_t slot=1;slot<=c[0]->p.blocks*0x100000u;slot++)
            if(rid_slot_used(m0,slot) && rid_slot_used(mk,slot)) assert(rid_slot_generation(m0,slot)==rid_slot_generation(mk,slot));
        if(recycle) assert(c[k]->r.released==c[0]->r.released && c[k]->r.decisions==c[0]->r.decisions && c[k]->r.groups_ok==c[0]->r.groups_ok &&
                           c[k]->r.groups_failed==c[0]->r.groups_failed && c[k]->r.round==c[0]->r.round &&
                           c[k]->r.level==c[0]->r.level && c[k]->r.disp_n==c[0]->r.disp_n && c[k]->r.banned==c[0]->r.banned &&
                           (!c[0]->r.disp_n || !memcmp(c[k]->r.disp,c[0]->r.disp,c[0]->r.disp_n*sizeof(*c[0]->r.disp))));   /* the dispute list: the same everywhere */
    }
    if(recycle && test_rrc_live) {
        /* Run A's frees: what every client has freed one round before the end comes back (at least 90 % of it), and the highest slot
         * handed out stays flat: in the second half of the session it grows by little more than the objects that live for good
         * (one in 16), where set mode alone climbs by every allocation. */
        const uint32_t start=handover_after||join_at?simulated-1u:simulated;uint64_t eligible=0;
        for(uint64_t i=0;i<total;i++) {
            uint32_t last=0;const uint32_t born=1u+(uint32_t)(i/per_step);
            for(unsigned k=0;k<start && last!=UINT32_MAX;k++) {const uint32_t die=test_rrc_die_live((uint32_t)i,born,k,clients,per_step,burst);last=!die?UINT32_MAX:die>last?die:last;}
            eligible+=last+RRC_ROUND*2u<=steps;
        }
        uint32_t high1=0,high2=0;
        for(uint64_t i=total/4u;i<total;i++) {const uint32_t slot=(uint32_t)ids[i]&0x1ffffffu;if(i<total/2u) {if(slot>high1) high1=slot;} else if(slot>high2) high2=slot;}
        const double share=eligible?(double)c[0]->r.released/(double)eligible:0.0;
        for(unsigned k=0;k<simulated;k++) test_rrc_waited(&c[k]->r);
        printf("runtime IDs recycling, run A's frees%s%s: released %llu of %llu freed everywhere (%.1f %%), highest slot %u at half time, %u at the end (set mode alone: +%llu); "
               "groups %llu/%llu, disputes %llu, set aside for good %u, highest load level %u\n",test_rrc_live==2u?" (a batch of 6,000)":"",test_rrc_wait?" (each key offered RRC_WAIT rounds after its free)":"",
               (unsigned long long)c[0]->r.released,(unsigned long long)eligible,100.0*share,high1,high2,(unsigned long long)(total/2u),
               (unsigned long long)c[0]->r.groups_ok,(unsigned long long)c[0]->r.groups_failed,(unsigned long long)c[0]->r.disputes,c[0]->r.banned,level_peak);
        /* what froze in the last wait rounds has not come back yet */
        assert(share>=0.90-(double)test_rrc_wait*RRC_ROUND/(double)steps && high2<high1+total/2u/8u);
        if(start>1) assert(c[0]->r.disputes && c[0]->r.banned);   /* the load's batch and the strays set aside, for good where never freed */
        if(start>1 && test_rrc_live==2u) assert(level_peak>0u);   /* a batch too big for one table raised the load level */
        {char row[1000];assert(rrc_status_text(&c[0]->r,row,sizeof(row))>0 && strstr(row," last=") && strstr(row," level="));if(start==2u && test_rrc_live==1u) printf("  %s\n",row);}
    } else if(recycle) {
        /* Slots came back: the head stayed in block 0 (1.2 M allocations; without recycling block 1 is appended, below); a join's
         * hold skips the freezes between T and H. */
        const uint32_t held=handover_after?handover_after/RRC_ROUND+1u:0u;
        assert(c[0]->r.released>total/2u && c[0]->r.decisions>=steps/RRC_ROUND-2u-held && c[0]->p.blocks==1u && refusals);
        /* ...and the slots linked back go first (in front of the head): the highest slot handed out stays near what the session
         * holds (about 381,000 for these 1.2 M allocations; 0.5-0.56 M with a join's held rounds), far below block 0's end,
         * where linking at the tail took every fresh slot first. */
        {uint32_t highest=0;for(uint64_t i=0;i<total;i++) if(((uint32_t)ids[i]&0x1ffffffu)>highest) highest=(uint32_t)ids[i]&0x1ffffffu;
         assert(highest<(handover_after?0xa0000u:0x70000u));}
        if(simulated>1) assert(c[0]->r.disputes);   /* the late batch and the strays were found and set aside */
        /* The 40 that client 1 never frees: freed once on the others (generation 1, unused), never handed out again. */
        for(uint32_t i=stray;simulated>1 && i<stray+40u;i++) {
            if(!test_rrc_die(i,1u+i/per_step,1u,clients,burst,stray)) continue;   /* one that lives for good anyway */
            const uint32_t slot=(uint32_t)ids[i]&0x1ffffffu;
            assert(rid_slot_used(c[0]->p.map,slot) && !rid_slot_generation(c[0]->p.map,slot));
            for(unsigned k=1;k<simulated;k++) assert(!rid_slot_used(c[k]->p.map,slot) && rid_slot_generation(c[k]->p.map,slot)==1u);
        }
        if(simulated>1) assert(c[1]->r.forgotten+c[1]->r.dropped>0 && c[1]->r.kept>0);
        char text[1000];assert(rrc_status_text(&c[0]->r,text,sizeof(text))>0 && strstr(text,"on=1 slot=1 stage=on "));
    } else assert(c[0]->p.blocks==2u);   /* set mode alone: every slot once, past block 0 */
    for(unsigned k=0;k<simulated;k++) {
        for(unsigned d=0;d<TEST_RRC_RING;d++) free(c[k]->due[d].items);
        rrc_reset(&c[k]->r);test_rid_free_process(&c[k]->p);free(c[k]);
    }
    free(ids);
    if(handover_after) assert(unsaved>(test_rrc_live?5u:50u));
    printf("runtime IDs recycling: %u slots (%u playing), recycle %s, join at %u (handover %u later, %u left out of the save), %llu allocations equal on every client PASS\n",
           clients,simulated,recycle?"on":"off",join_at,handover_after,unsaved,(unsigned long long)total);
}
static void test_rrc_session(unsigned clients,unsigned simulated,int recycle,uint32_t steps,uint32_t per_step) {test_rrc_session_join(clients,simulated,recycle,steps,per_step,0,0);}
/* The table: a key in, out, the difference of two tables peeled into exactly the keys that differ; too many differences refuse. */
static void test_rrc_table(void) {
    static rrc_cell a[RRC_TOTAL],b[RRC_TOTAL];uint64_t out[RRC_UNION_MAX];uint32_t n;
    memset(a,0,sizeof(a));memset(b,0,sizeof(b));
    const uint32_t round=5u;
    for(uint32_t s=1;s<=5000u;s++) {const uint64_t key=rrc_key(s,s%3u);rrc_toggle(a+rrc_group(key,round)*RRC_CELLS,key,1);if(s%500u) rrc_toggle(b+rrc_group(key,round)*RRC_CELLS,key,1);}
    const uint64_t extra=rrc_key(0x123456u,7u);rrc_toggle(b+rrc_group(extra,round)*RRC_CELLS,extra,1);   /* in b only */
    uint32_t found=0;int extra_seen=0;
    for(unsigned g=0;g<RRC_GROUPS;g++) {
        n=0;assert(rrc_decode(a+g*RRC_CELLS,b+g*RRC_CELLS,g,round,out,&n,RRC_UNION_MAX));
        for(uint32_t i=0;i<n;i++) {
            assert(rrc_group(out[i],round)==g);
            if(out[i]==extra) extra_seen=1;else {const uint32_t s=(uint32_t)(out[i]&0x1ffffffu);assert(!(s%500u) && out[i]==rrc_key(s,s%3u));}
            ++found;
        }
    }
    assert(found==11u && extra_seen);
    /* the same table twice: nothing differs; a key out again: back to empty */
    for(unsigned g=0;g<RRC_GROUPS;g++) {n=0;assert(rrc_decode(a+g*RRC_CELLS,a+g*RRC_CELLS,g,round,out,&n,RRC_UNION_MAX) && !n);}
    /* a key's group moves with the round (keys that failed together are split up the next time) */
    {unsigned moved=0;for(uint32_t s=1;s<=1000u;s++) moved+=rrc_group(rrc_key(s,1u),round)!=rrc_group(rrc_key(s,1u),round+1u);assert(moved>800u);}
    /* 40 differences in every group still peel (a group peels about 65): a 640-key difference agrees in every group */
    {
        static rrc_cell c[RRC_TOTAL],z[RRC_TOTAL];memset(c,0,sizeof(c));memset(z,0,sizeof(z));unsigned per[RRC_GROUPS]={0};
        for(uint32_t s=1;s<=200000u;s++) {
            const uint64_t key=rrc_key(0x200000u+s,2u);const unsigned g=rrc_group(key,round);
            if(per[g]<40u) {rrc_toggle(c+g*RRC_CELLS,key,1);++per[g];}
        }
        for(unsigned g=0;g<RRC_GROUPS;g++) {n=0;assert(rrc_decode(c+g*RRC_CELLS,z+g*RRC_CELLS,g,round,out,&n,RRC_UNION_MAX) && n==40u);}
    }
    /* 5,000 differences cannot peel: every group refuses (the round keeps them pending) */
    memset(b,0,sizeof(b));unsigned refused=0;
    for(unsigned g=0;g<RRC_GROUPS;g++) {n=0;refused+=!rrc_decode(a+g*RRC_CELLS,b+g*RRC_CELLS,g,round,out,&n,RRC_UNION_MAX);}
    assert(refused==RRC_GROUPS);
    /* a cell on the wire and back */
    unsigned char bytes[RRC_CELL_BYTES];rrc_cell cell={0xfffeu,0x123456789abcULL,0xfedcba987654ULL},back;rrc_cell_put(bytes,&cell);rrc_cell_get(bytes,&back);
    assert(back.count==cell.count && back.key==cell.key && back.check==cell.check);
    puts("runtime IDs recycling table: differences peeled exactly, too many refused PASS");
}
/* The wire: payload shape, refusals, a round's cells sent once and again only when not admitted. */
static void test_rrc_wire(void) {
    test_rid_process p=test_rid_new();rrc_t *r=(rrc_t*)calloc(1,sizeof(rrc_t));assert(r);
    char out[256],receipt[160];
    rid_mode=RID_OFF;assert(!rrc_arm(r,1) && !strcmp(r->stage,"recycle_phase"));
    rid_mode=RID_SET;rid_sealed=1;assert(!rrc_arm(r,1));rid_sealed=0;assert(!rrc_arm(r,0) && !rrc_arm(r,9) && rrc_arm(r,2) && rrc_arm(r,2) && !rrc_arm(r,1));
    assert(!rrc_report_text(r,p.map,1,400,out,sizeof(out)));                       /* no round frozen */
    EnterCriticalSection((CRITICAL_SECTION*)(p.map+0x10));assert(rrc_frame(r,p.map,599) && r->phase==RRC_IDLE && rrc_frame(r,p.map,600) && r->phase==RRC_SENDING && r->round==1);
    LeaveCriticalSection((CRITICAL_SECTION*)(p.map+0x10));
    assert(!rrc_report_text(r,p.map,601,2*(RRC_HEAD_BYTES+RRC_CELL_BYTES)-2,out,sizeof(out)));   /* no room for one cell */
    assert(rrc_report_text(r,p.map,601,400,out,sizeof(out))==(int)(2*(RRC_HEAD_BYTES+RRC_PER_STEP*RRC_CELL_BYTES)) && !strncmp(out,"0101000000000008",16));
    rrc_refused(r,601);assert(r->cursor==0);
    assert(rrc_report_text(r,p.map,602,2*(RRC_HEAD_BYTES+RRC_CELL_BYTES),out,sizeof(out))==(int)(2*(RRC_HEAD_BYTES+RRC_CELL_BYTES)) && r->cursor==1);
    /* refusals: not hex, a wrong version, a length that is not the cells', too short, too few or too many fields */
    static const char *const bad[]={",zz",",0201000000000001",",010100000000000200",",01010000005001"};
    for(unsigned i=0;i<4;i++) assert(!rrc_agree_text(r,p.map,603,2,bad[i],0,receipt,sizeof(receipt)));
    assert(!rrc_agree_text(r,p.map,603,2,"",0,receipt,sizeof(receipt)) && !rrc_agree_text(r,p.map,603,2,",,",0,receipt,sizeof(receipt)));
    assert(rrc_agree_text(r,p.map,603,2,",",0,receipt,sizeof(receipt)) && !strcmp(receipt,"RIDS_1|1|1|0|0|0|0000000000000000"));
    /* another round's cells count as late; slot 2's own cell 0 admitted */
    {char row[300];snprintf(row,sizeof(row),",%s",out);row[4]='9';assert(rrc_agree_text(r,p.map,604,2,row,0,receipt,sizeof(receipt)) && r->late==1 && !r->got[1]);}
    {char row[300];snprintf(row,sizeof(row),",%s",out);assert(rrc_agree_text(r,p.map,604,2,row,0,receipt,sizeof(receipt)) && r->got[1]==1 && r->have[1][0]);}
    /* every cell sent once: then the first one not admitted, only RRC_RESEND steps after the last proposal */
    r->cursor=RRC_TOTAL;r->sent_tick=700;
    assert(!rrc_report_text(r,p.map,700+RRC_RESEND-1,400,out,sizeof(out)) && rrc_report_text(r,p.map,700+RRC_RESEND,400,out,sizeof(out)) && !strncmp(out+10,"010008",6));
    rrc_reset(r);free(r);test_rid_free_process(&p);rid_mode=RID_OFF;
    puts("runtime IDs recycling wire: payloads, refusals, resends PASS");
}
static void test_runtime_ids_recycle(void) {
    void *saved_map=*(void**)(X4P(RID_MAP));const uint32_t saved_base=rid_base;rrc_t *saved_rrc=rrc;
    rid_remove_native=test_rid_remove_native;InterlockedExchange(&rid_active,1);rid_base=1;
    test_rrc_table();
    test_rrc_wire();
    test_rrc_session(2,2,0,12000u,100u);   /* the control: set mode alone appends block 1 */
    test_rrc_session(1,1,1,12000u,100u);
    test_rrc_session(2,2,1,12000u,100u);
    test_rrc_session(3,3,1,12000u,100u);
    test_rrc_session(3,2,1,12000u,100u);   /* slot 3 open or dropped: the relay's stand-in, not waited for */
    test_rrc_session(8,8,1,12000u,100u);
    test_rrc_session_join(3,2,1,12000u,100u,4111u,0);   /* slot 3 drops in at step 4111, mid-round; the late batch still in flight */
    test_rrc_session_join(3,2,1,12000u,100u,4200u,0);   /* at a round's freeze */
    test_rrc_session_join(3,2,1,12000u,100u,4111u,1500u);   /* as the gate joins: SAVE_AT, handover 1,500 steps later (two freezes held) */
    test_rrc_session_join(4,3,1,12000u,100u,4200u,2000u);   /* a freeze at T itself, slot 4 silent past three held freezes */
    /* run A's frees (test_rrc_die_live): 1, 2, 3 and 8 clients, joins with a late handover */
    test_rrc_live=1;
    test_rrc_session(1,1,1,24000u,40u);
    test_rrc_session(2,2,1,24000u,40u);
    test_rrc_session(3,3,1,24000u,40u);
    test_rrc_session(8,8,1,24000u,40u);
    test_rrc_session_join(3,2,1,24000u,40u,6111u,1500u);
    test_rrc_session_join(4,3,1,24000u,40u,6200u,2000u);
    test_rrc_live=2;
    test_rrc_session(2,2,1,24000u,40u);
    test_rrc_session(8,8,1,24000u,40u);
    /* RRC_WAIT (the session default): a key comes back only RRC_WAIT rounds after its free, so the slots that cycle are spread
     * over more rounds (the generation's wrap: ~2,000 hours instead of ~550 at any pace); the same pattern, with joins */
    test_rrc_live=1;test_rrc_wait=RRC_WAIT;
    test_rrc_session(2,2,1,24000u,40u);
    test_rrc_session(8,8,1,24000u,40u);
    test_rrc_session_join(3,2,1,24000u,40u,6111u,1500u);
    test_rrc_wait=0;
    test_rrc_live=0;
    InterlockedExchange(&rid_active,0);rid_remove_native=NULL;rid_base=saved_base;rrc=saved_rrc;rid_mode=RID_OFF;rid_sealed=0;
    *(void**)(X4P(RID_MAP))=saved_map;
}
/* A second session in the same X4: the first one's stop gives the skipped slots back, the start menu's objects take them, and
 * the set after that hands out what a fresh X4 hands out. */
static void test_rid_all_gone(test_rid_process *p,uint32_t from) {
    for(uint32_t slot=from;slot<=p->blocks*0x100000u;slot++)
        if(rid_slot_used(p->map,slot)) assert(test_rid_remove_native(p->map,((uint64_t)rid_slot_generation(p->map,slot)<<25)|slot));
}
static void test_runtime_ids_again(void) {
    void *saved_map=*(void**)(X4P(RID_MAP));test_rid_process a=test_rid_new(),b=test_rid_new();uint64_t old[40],menu[200];
    test_rid_preload(&a,old,40,300);test_rid_preload(&b,old,40,900);
    static uint64_t keep_a[512],keep_b[512];
    rid_remove_native=test_rid_remove_native;InterlockedExchange(&rid_active,1);InterlockedExchange(&rid_local_on,0);rid_failures=0;
    /* The fresh X4's load. */
    rid_base=0x10000;rid_again_on=0;assert(rid_apply(b.map,0x10000));*(void**)(X4P(RID_MAP))=b.map;
    const uint64_t fresh=test_rid_load(&b,old,0,1100000,keep_b,512);
    /* The other X4's first session, then its stop: the skipped slots first, the rest of the list behind them. */
    assert(rid_apply(a.map,0x10000));*(void**)(X4P(RID_MAP))=a.map;rid_mode=RID_SET;
    test_rid_load(&a,old,0,1200000,keep_a,512);
    assert(!rid_give_low(a.map));   /* off by default */
    rid_again_on=1;const rid_counts_t before=rid_counts(a.map);
    assert(rid_give_low(a.map) && !rid_give_low(a.map));
    {const rid_counts_t now=rid_counts(a.map);assert(now.head==341 && now.tail==before.tail && now.free==before.free+rid_skipped && rid_low_given==0x10000-341);}
    InterlockedExchange(&rid_active,0);
    for(unsigned i=0;i<200;i++) {menu[i]=test_rid_insert(&a);assert(menu[i]==341+i);}   /* the start menu's */
    /* Set while the first session's objects are there: refused, the table as it was. */
    {const rid_counts_t x=rid_counts(a.map);assert(!rid_apply(a.map,0x10000) && !strcmp(rid_stage,"again_used") && rid_again_used && rid_again_blocks==1);
     const rid_counts_t y=rid_counts(a.map);assert(!memcmp(&x,&y,sizeof(x)));}
    test_rid_all_gone(&a,0x10000);
    assert(test_rid_remove_native(a.map,menu[3]));
    assert(rid_apply(a.map,0x10000) && !strcmp(rid_stage,"set") && rid_head_before==541 && !rid_again_used && a.map);
    {void *one;memcpy(&one,a.map+0x60,8);assert(!one);}
    for(uint32_t slot=0x10000;slot<=RID_BLOCK_LAST;slot+=4097) assert(!rid_slot_used(a.map,slot) && !rid_slot_generation(a.map,slot));
    a.blocks=1;InterlockedExchange(&rid_active,1);rid_below_base=0;assert(rid_walk(a.map));
    const uint64_t second=test_rid_load(&a,old,0,1100000,keep_a,512);
    assert(second==fresh && !memcmp(keep_a,keep_b,sizeof(keep_a)) && !rid_failures);
    for(unsigned i=0;i<200;i++) if(i!=3) assert(rid_slot_used(a.map,(uint32_t)menu[i]));
    /* A start menu that used the low slots up: refused. */
    *(uint32_t*)(a.map+0x50)=0x10001;assert(!rid_apply(a.map,0x10000) && !strcmp(rid_stage,"again_head"));
    InterlockedExchange(&rid_active,0);rid_remove_native=NULL;rid_again_on=0;rid_low_given=rid_again_used=rid_again_blocks=0;rid_mode=RID_OFF;rid_base=0;
    rid_head_before=rid_cut=rid_skipped=rid_below_base=0;rid_dropped=rid_failures=0;rid_stage="idle";*(void**)(X4P(RID_MAP))=saved_map;
    test_rid_free_process(&a);test_rid_free_process(&b);
    puts("runtime IDs again: the skipped slots for the start menu, a second session's IDs as a fresh X4's, refusals PASS");
}
/* native_gate_again_evict (test only): the first session's objects left alive are taken out of the table instead of
 * refusing; the second session's IDs are then a fresh X4's all the same, the left objects keep their old IDs. */
static void test_runtime_ids_again_evict(void) {
    void *saved_map=*(void**)(X4P(RID_MAP));test_rid_process a=test_rid_new(),b=test_rid_new();uint64_t old[40];
    test_rid_preload(&a,old,40,300);test_rid_preload(&b,old,40,900);
    static uint64_t keep_a[512],keep_b[512];
    rid_remove_native=test_rid_remove_native;InterlockedExchange(&rid_active,1);InterlockedExchange(&rid_local_on,0);rid_failures=0;
    rid_base=0x10000;rid_again_on=0;rid_again_evict=0;rid_again_evicted=0;assert(rid_apply(b.map,0x10000));*(void**)(X4P(RID_MAP))=b.map;
    const uint64_t fresh=test_rid_load(&b,old,0,1100000,keep_b,512);
    assert(rid_apply(a.map,0x10000));*(void**)(X4P(RID_MAP))=a.map;rid_mode=RID_SET;
    test_rid_load(&a,old,0,1200000,keep_a,512);
    rid_again_on=1;assert(rid_give_low(a.map));InterlockedExchange(&rid_active,0);
    for(unsigned i=0;i<200;i++) assert(test_rid_insert(&a)==341+i);   /* the start menu's */
    /* Left alive: three of block 0 past the agreed slot (the first is the oldest of the session) and one of block 1. */
    uint64_t left[4]={0};unsigned n=0;
    for(uint32_t slot=0x10000;slot<=RID_BLOCK_LAST && n<3;slot+=0x3001) if(rid_slot_used(a.map,slot)) left[n++]=((uint64_t)rid_slot_generation(a.map,slot)<<25)|slot;
    for(uint32_t slot=RID_BLOCK_LAST+1;slot<=2u*RID_BLOCK_LAST && n<4;slot++) if(rid_slot_used(a.map,slot)) left[n++]=((uint64_t)rid_slot_generation(a.map,slot)<<25)|slot;
    assert(n==4);
    for(uint32_t slot=0x10000;slot<=2u*RID_BLOCK_LAST;slot++) if(rid_slot_used(a.map,slot)) {
        const uint64_t id=((uint64_t)rid_slot_generation(a.map,slot)<<25)|slot;
        if(id!=left[0] && id!=left[1] && id!=left[2] && id!=left[3]) assert(test_rid_remove_native(a.map,id));
    }
    const uint32_t live=*(uint32_t*)(a.map+0x40);
    {const rid_counts_t x=rid_counts(a.map);assert(!rid_apply(a.map,0x10000) && !strcmp(rid_stage,"again_used") && rid_again_used==4 && !rid_again_evicted);
     const rid_counts_t y=rid_counts(a.map);assert(!memcmp(&x,&y,sizeof(x)));}
    rid_again_evict=1;
    assert(rid_apply(a.map,0x10000) && rid_again_used==4 && rid_again_evicted==4 && *(uint32_t*)(a.map+0x40)==live-4u && !strcmp(rid_stage,"set"));
    for(unsigned i=0;i<3;i++) assert(!rid_slot_used(a.map,(uint32_t)left[i]&0x1ffffffu));
    {char s[1024];assert(rid_status(s,sizeof(s)) && strstr(s,"again=1/low:")&&strstr(s,"/used:4/kept:1/evicted:4"));}
    a.blocks=1;InterlockedExchange(&rid_active,1);rid_below_base=0;assert(rid_walk(a.map));
    const uint64_t second=test_rid_load(&a,old,0,1100000,keep_a,512);
    assert(second==fresh && !memcmp(keep_a,keep_b,sizeof(keep_a)) && !rid_failures);
    InterlockedExchange(&rid_active,0);rid_remove_native=NULL;rid_again_on=0;rid_again_evict=0;rid_low_given=rid_again_used=rid_again_blocks=rid_again_evicted=0;rid_mode=RID_OFF;rid_base=0;
    rid_head_before=rid_cut=rid_skipped=rid_below_base=0;rid_dropped=rid_failures=0;rid_stage="idle";*(void**)(X4P(RID_MAP))=saved_map;
    test_rid_free_process(&a);test_rid_free_process(&b);
    puts("runtime IDs again, evict (test only): the first session's left objects out of the table, a second session's IDs as a fresh X4's PASS");
}
