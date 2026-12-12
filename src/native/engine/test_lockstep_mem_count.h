/* lockstep_mem_count.h: the counting wrappers keep the live totals of what the gate's own sources allocate, and the
 * status names the process's figures. */
static long long test_memc_value(const char *status,const char *key) {
    char want[32],line[400];snprintf(want,sizeof(want)," %s=",key);snprintf(line,sizeof(line)," %s",status);
    const char *at=strstr(line,want);
    assert(at);return strtoll(at+strlen(want),NULL,10);
}
static void test_mem_count(void) {
    char s[320];
    const LONG64 heap0=memc_heap_live,blocks0=memc_heap_blocks,virtual0=memc_virtual_live,regions0=memc_virtual_regions;
    unsigned char *a=malloc(1000),*b=calloc(10,100);assert(a && b);
    assert(memc_heap_live-heap0>=2000 && memc_heap_blocks-blocks0==2);
    a=realloc(a,5000);assert(a);
    assert(memc_heap_live-heap0>=6000 && memc_heap_blocks-blocks0==2);
    unsigned char *c=realloc(NULL,300);assert(c && memc_heap_blocks-blocks0==3);
    free(a);free(b);free(c);free(NULL);
    assert(memc_heap_live==heap0 && memc_heap_blocks==blocks0);
    unsigned char *v=VirtualAlloc(NULL,3*4096+5,MEM_COMMIT|MEM_RESERVE,PAGE_READWRITE);assert(v);
    assert(memc_virtual_live-virtual0==4*4096 && memc_virtual_regions-regions0==1);
    assert(VirtualFree(v+4096,4096,MEM_DECOMMIT) && memc_virtual_live-virtual0==3*4096);
    assert(VirtualFree(v,0,MEM_RELEASE));
    assert(memc_virtual_live==virtual0 && memc_virtual_regions==regions0);
    unsigned char *r=VirtualAlloc(NULL,1<<20,MEM_RESERVE,PAGE_NOACCESS);assert(r && memc_virtual_regions-regions0==1 && memc_virtual_live==virtual0);
    assert(VirtualAlloc(r+8192,100,MEM_COMMIT,PAGE_READWRITE) && memc_virtual_live-virtual0==4096 && memc_virtual_regions-regions0==1);
    assert(VirtualFree(r,0,MEM_RELEASE) && memc_virtual_live==virtual0 && memc_virtual_regions==regions0);
    const int n=memory_status(s,sizeof(s));
    assert(n>0 && !strstr(s,"process=unread"));
    assert(test_memc_value(s,"private")>(1<<20) && test_memc_value(s,"ws")>(1<<20) && test_memc_value(s,"peak_ws")>=test_memc_value(s,"ws"));
    assert(test_memc_value(s,"heap")==memc_heap_live && test_memc_value(s,"virtual")==memc_virtual_live);
    assert(!memory_status(s,16));
    puts("mem count ok");
}
/* norestart-14: a copy's session buffers go back at gate.release. A module started and stopped five times (its buffers
 * made, named, released) leaves the gate's live totals where they were; the 1 MB regions are listed by source line while
 * held; threads the gate started are counted while they run; gate.release refuses while the session plays, away from the
 * start menu, with hooks left in the image, and answers 'done' after its one release. */
static unsigned char *test_msess_big,*test_msess_small;static char *test_msess_heap;
static DWORD WINAPI test_msess_thread(LPVOID event) {WaitForSingleObject((HANDLE)event,INFINITE);return 0;}
static void test_mem_session_release(void) {
    void *saved_owner[MEMC_SESSION_MAX];unsigned char saved_heap[MEMC_SESSION_MAX];const unsigned saved_n=memc_session_n;
    memcpy(saved_owner,memc_session_owner,sizeof(saved_owner));memcpy(saved_heap,memc_session_heap,sizeof(saved_heap));
    memc_session_n=0;   /* only this test's buffers: the other tests' stay theirs */
    const LONG64 heap0=memc_heap_live,blocks0=memc_heap_blocks,virtual0=memc_virtual_live,regions0=memc_virtual_regions;
    char kept[600];LONG64 held0=0,held=0;memc_sites_text(kept,sizeof(kept),8,&held0);
    for(int round=0;round<5;round++) {
        test_msess_big=VirtualAlloc(NULL,(SIZE_T)3<<20,MEM_COMMIT|MEM_RESERVE,PAGE_READWRITE);assert(test_msess_big);
        SESSION_BUFFER(test_msess_big);SESSION_BUFFER(test_msess_big);   /* named twice: kept once */
        test_msess_small=VirtualAlloc(NULL,8192,MEM_COMMIT|MEM_RESERVE,PAGE_READWRITE);assert(test_msess_small);SESSION_BUFFER(test_msess_small);
        test_msess_heap=malloc(100000);assert(test_msess_heap);SESSION_HEAP(test_msess_heap);
        memset(test_msess_big,1,(size_t)3<<20);
        assert(memc_session_n==3 && memc_virtual_live-virtual0==(3<<20)+8192 && memc_heap_blocks-blocks0==1);
        memc_sites_text(kept,sizeof(kept),8,&held);
        assert(held-held0==(LONG64)3<<20);
        int listed=0;   /* the region's own entry: this file, 3 MB (the row lists only the 8 largest of the program's) */
        for(unsigned i=0;i<MEMC_SITES;i++) if(memc_sites[i].base==test_msess_big)
            listed=memc_sites[i].bytes==(SIZE_T)3<<20 && strstr(memc_sites[i].file,"test_lockstep_mem_count.h") && memc_sites[i].line>0;
        assert(listed);
        assert(memc_sites_text(kept,sizeof(kept),1,NULL)>0 && strchr(kept,':') && strchr(kept,'=') && !strchr(kept,','));
        unsigned buffers=0;const LONG64 freed=memc_session_free(&buffers);
        assert(buffers==3 && freed>=(LONG64)(3<<20)+8192+100000);
        assert(!test_msess_big && !test_msess_small && !test_msess_heap);
        assert(memc_virtual_live==virtual0 && memc_virtual_regions==regions0 && memc_heap_live==heap0 && memc_heap_blocks==blocks0);
        memc_sites_text(kept,sizeof(kept),8,&held);assert(held==held0);
        assert(memc_session_free(&buffers)==0 && buffers==0);   /* again: nothing left to give back */
    }
    assert(memc_session_n==3);   /* the pointers' places stay named: a module made again is released again */
    memcpy(memc_session_owner,saved_owner,sizeof(saved_owner));memcpy(memc_session_heap,saved_heap,sizeof(saved_heap));memc_session_n=saved_n;
    HANDLE go=CreateEventW(NULL,TRUE,FALSE,NULL);assert(go);
    const int before=memc_threads_alive();assert(before>=0);
    HANDLE t=CreateThread(NULL,0,test_msess_thread,go,0,NULL);assert(t);
    assert(memc_threads_alive()>=1);
    SetEvent(go);assert(WaitForSingleObject(t,5000)==WAIT_OBJECT_0);CloseHandle(t);CloseHandle(go);
    assert(memc_threads_alive()<=before);
    char row[900];const int was_done=gate_release_done;
    gate_release_done=0;
    assert(gate_release(0,0,1,1,row,sizeof(row))>0 && !strcmp(row,"release=refused why=active"));
    assert(gate_release(1,1,1,1,row,sizeof(row))>0 && !strcmp(row,"release=refused why=active"));
    assert(gate_release(1,0,0,1,row,sizeof(row))>0 && !strcmp(row,"release=refused why=menu"));
    assert(gate_release(1,0,-1,1,row,sizeof(row))>0 && !strcmp(row,"release=refused why=menu"));
    assert(gate_release(1,0,1,0,row,sizeof(row))>0 && !strcmp(row,"release=refused why=image"));
    gate_release_done=1;
    assert(gate_release(1,0,1,1,row,sizeof(row))>0 && !strncmp(row,"release=done freed_mb=",22) && strstr(row," kept="));
    gate_release_done=was_done;
    puts("mem session release ok");
}
