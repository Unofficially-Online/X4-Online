/* Read-only memory counters (gate.memory_status; the probe writes them as a MEMORY row once a game minute).
 *
 * A long session's X4 grows (2 Dec: 10.5 -> 14.3 GB private over 51,000 ticks of a 4-client session), and the
 * question is how much of it is the mod's own. The row names the process's figures and the gate's own part:
 *   private= ws= peak_ws=   the process (K32GetProcessMemoryInfo: PrivateUsage, WorkingSetSize, PeakWorkingSetSize)
 *   heap= heap_n=           the gate's live CRT heap bytes (_msize of every block it holds) and block count
 *   heap_in= heap_out=      bytes the gate has asked for / given back since the DLL loaded
 *   virtual= virtual_n=     bytes the gate's VirtualAlloc calls committed less those it released, and its live regions
 * Every malloc/calloc/realloc/free and VirtualAlloc/VirtualFree written in the gate's sources goes through a counting
 * wrapper: the macros below, defined after the system headers, so the gate's translation unit calls the wrappers and the
 * wrappers call the same functions with the same arguments. A commit of pages already committed (the macro arena's
 * 0x200-byte slots, several on one page) counts each call: virtual= is what the gate asked for, an upper bound of what
 * it holds. Nothing reads these counters but the status: no simulation state, no digest, no order changes.
 * Also here (norestart-14): the regions of 1 MB or more by source line (memc_sites_text), the session buffers a copy
 * gives back at gate.release (SESSION_BUFFER / SESSION_HEAP, memc_session_free) and the threads the gate started
 * (CreateThread through memc_create_thread; memc_threads_alive). */
#ifndef LOCKSTEP_MEM_COUNT_H
#define LOCKSTEP_MEM_COUNT_H
#include <stdlib.h>
#include <malloc.h>
#include <psapi.h>

static volatile LONG64 memc_heap_live,memc_heap_blocks,memc_heap_in,memc_heap_out,memc_virtual_live,memc_virtual_regions;

static void memc_heap_add(void *p) {
    if(!p) return;
    const LONG64 n=(LONG64)_msize(p);
    InterlockedExchangeAdd64(&memc_heap_live,n);InterlockedExchangeAdd64(&memc_heap_in,n);InterlockedIncrement64(&memc_heap_blocks);
}
static void memc_heap_sub(void *p) {
    if(!p) return;
    const LONG64 n=(LONG64)_msize(p);
    InterlockedExchangeAdd64(&memc_heap_live,-n);InterlockedExchangeAdd64(&memc_heap_out,n);InterlockedDecrement64(&memc_heap_blocks);
}
static void *memc_malloc(size_t n) {void *p=(malloc)(n);memc_heap_add(p);return p;}
static void *memc_calloc(size_t n,size_t size) {void *p=(calloc)(n,size);memc_heap_add(p);return p;}
static void memc_free(void *p) {memc_heap_sub(p);(free)(p);}
static void *memc_realloc(void *p,size_t n) {
    const size_t before=p?_msize(p):0;
    void *q=(realloc)(p,n);
    if(q) {                                   /* moved or resized: the old block is gone, the new one held */
        const LONG64 after=(LONG64)_msize(q);
        InterlockedExchangeAdd64(&memc_heap_live,after-(LONG64)before);
        InterlockedExchangeAdd64(&memc_heap_in,after);InterlockedExchangeAdd64(&memc_heap_out,(LONG64)before);
        if(!p) InterlockedIncrement64(&memc_heap_blocks);
    } else if(p && !n) {                      /* realloc(p,0) freed p */
        InterlockedExchangeAdd64(&memc_heap_live,-(LONG64)before);InterlockedExchangeAdd64(&memc_heap_out,(LONG64)before);
        InterlockedDecrement64(&memc_heap_blocks);
    }
    return q;
}
/* The committed bytes of the allocation that starts at base (its regions up to the next allocation). */
static SIZE_T memc_committed(void *base) {
    SIZE_T total=0;unsigned char *at=(unsigned char*)base;MEMORY_BASIC_INFORMATION m;
    while(VirtualQuery(at,&m,sizeof(m))==sizeof(m) && m.AllocationBase==base) {
        if(m.State==MEM_COMMIT) total+=m.RegionSize;
        at=(unsigned char*)m.BaseAddress+m.RegionSize;
    }
    return total;
}
/* Regions of MEMC_SITE_MIN or more the gate's sources committed at their reservation, by source line (memc_sites_text:
 * the release row's list of what a copy still holds). A table entry per live region; a full table is counted (dropped=). */
#define MEMC_SITE_MIN ((SIZE_T)1<<20)
#define MEMC_SITES 256u
typedef struct {void *base;SIZE_T bytes;const char *file;int line;} memc_site_t;
static memc_site_t memc_sites[MEMC_SITES];
static SRWLOCK memc_site_lock=SRWLOCK_INIT;
static volatile LONG64 memc_sites_dropped;
static void memc_site_add(void *base,SIZE_T bytes,const char *file,int line) {
    AcquireSRWLockExclusive(&memc_site_lock);unsigned i=0;
    while(i<MEMC_SITES && memc_sites[i].base) i++;
    if(i<MEMC_SITES) memc_sites[i]=(memc_site_t){base,bytes,file,line};else InterlockedIncrement64(&memc_sites_dropped);
    ReleaseSRWLockExclusive(&memc_site_lock);
}
static void memc_site_remove(void *base) {
    AcquireSRWLockExclusive(&memc_site_lock);
    for(unsigned i=0;i<MEMC_SITES;i++) if(memc_sites[i].base==base) {memset(&memc_sites[i],0,sizeof(memc_sites[i]));break;}
    ReleaseSRWLockExclusive(&memc_site_lock);
}
static LPVOID WINAPI memc_virtual_alloc_at(LPVOID at,SIZE_T size,DWORD type,DWORD protect,const char *file,int line) {
    LPVOID p=(VirtualAlloc)(at,size,type,protect);
    if(p && (type&MEM_RESERVE) && (type&MEM_COMMIT) && size>=MEMC_SITE_MIN) memc_site_add(p,size,file,line);
    if(p && (type&MEM_COMMIT)) {
        InterlockedExchangeAdd64(&memc_virtual_live,(LONG64)((size+0xfffu)&~(SIZE_T)0xfffu));
        if(type&MEM_RESERVE) InterlockedIncrement64(&memc_virtual_regions);
    } else if(p && (type&MEM_RESERVE)) InterlockedIncrement64(&memc_virtual_regions);
    return p;
}
static BOOL WINAPI memc_virtual_free(LPVOID at,SIZE_T size,DWORD type) {
    SIZE_T gone=0;
    if(at && (type&MEM_RELEASE)) gone=memc_committed(at);
    else if(at && (type&MEM_DECOMMIT)) gone=(size+0xfffu)&~(SIZE_T)0xfffu;
    const BOOL ok=(VirtualFree)(at,size,type);
    if(ok && (type&MEM_RELEASE)) memc_site_remove(at);
    if(ok) {
        InterlockedExchangeAdd64(&memc_virtual_live,-(LONG64)gone);
        if(type&MEM_RELEASE) InterlockedDecrement64(&memc_virtual_regions);
    }
    return ok;
}
/* The live sites, largest first, as file:line=MB (the file's base name), at most `most` of them; the bytes they hold. */
static int memc_sites_text(char *out,size_t capacity,unsigned most,LONG64 *held) {
    memc_site_t copy[MEMC_SITES];
    AcquireSRWLockShared(&memc_site_lock);memcpy(copy,memc_sites,sizeof(copy));ReleaseSRWLockShared(&memc_site_lock);
    LONG64 total=0;for(unsigned i=0;i<MEMC_SITES;i++) if(copy[i].base) total+=(LONG64)copy[i].bytes;
    if(held) *held=total;
    int n=0;if(capacity) out[0]=0;
    for(unsigned k=0;k<most;k++) {
        unsigned best=MEMC_SITES;
        for(unsigned i=0;i<MEMC_SITES;i++) if(copy[i].base && (best==MEMC_SITES || copy[i].bytes>copy[best].bytes)) best=i;
        if(best==MEMC_SITES) break;
        const char *name=copy[best].file?copy[best].file:"?";
        for(const char *c=name;*c;c++) if(*c=='/' || *c=='\\') name=c+1;
        const int w=snprintf(out+n,capacity-(size_t)n,"%s%s:%d=%.1f",n?",":"",name,copy[best].line,(double)copy[best].bytes/1048576.0);
        if(w<0 || (size_t)(n+w)>=capacity) break;
        n+=w;copy[best].base=NULL;
    }
    return n;
}

/* The copy's session buffers (native_gate_again): a module that keeps a large buffer for its session only names the
 * pointer that holds it (SESSION_BUFFER: a VirtualAlloc region; SESSION_HEAP: a heap block). memc_session_free, once
 * the copy's session is over and nothing of the copy can run any more (gate.release, lockstep_gate.c), gives every one
 * back and sets its pointer to NULL: the next copy of the gate DLL makes its own, so without this each in-place round
 * kept the last round's (about 0.55 GB at 540,000 objects: the census, the identities, the created objects). The
 * pointer's address is kept, so a buffer that is made again (a larger one) is the one freed. */
#define MEMC_SESSION_MAX 128u
static void *memc_session_owner[MEMC_SESSION_MAX];
static unsigned char memc_session_heap[MEMC_SESSION_MAX];
static unsigned memc_session_n,memc_session_lost;
static SRWLOCK memc_session_lock=SRWLOCK_INIT;
static void memc_session_keep(void *owner,int heap) {
    AcquireSRWLockExclusive(&memc_session_lock);unsigned i=0;
    while(i<memc_session_n && memc_session_owner[i]!=owner) i++;
    if(i==memc_session_n) {
        if(i<MEMC_SESSION_MAX) {memc_session_owner[i]=owner;memc_session_heap[i]=(unsigned char)(heap!=0);memc_session_n++;}
        else memc_session_lost++;
    }
    ReleaseSRWLockExclusive(&memc_session_lock);
}
#define SESSION_BUFFER(var) memc_session_keep((void*)&(var),0)
#define SESSION_HEAP(var) memc_session_keep((void*)&(var),1)
/* Every named buffer freed, its pointer NULL; the bytes given back (committed bytes / the heap block's size). */
static LONG64 memc_session_free(unsigned *buffers) {
    LONG64 bytes=0;unsigned n=0;void *done[MEMC_SESSION_MAX];unsigned ndone=0;
    AcquireSRWLockExclusive(&memc_session_lock);
    for(unsigned i=0;i<memc_session_n;i++) {
        void *p;memcpy(&p,memc_session_owner[i],sizeof(p));
        if(!p) continue;
        void *const none=NULL;memcpy(memc_session_owner[i],&none,sizeof(none));
        int seen=0;for(unsigned k=0;k<ndone;k++) if(done[k]==p) seen=1;
        if(seen) continue;   /* two pointers to one buffer: freed once */
        done[ndone++]=p;
        if(memc_session_heap[i]) {bytes+=(LONG64)_msize(p);memc_free(p);}
        else {bytes+=(LONG64)memc_committed(p);memc_virtual_free(p,0,MEM_RELEASE);}
        n++;
    }
    ReleaseSRWLockExclusive(&memc_session_lock);
    if(buffers) *buffers=n;
    return bytes;
}

/* The threads the gate's sources start (CreateThread): each one's handle is kept (a duplicate: its ID cannot be given to
 * another thread while it is held) until a later start finds it ended. memc_threads_alive: how many still run; -1 when
 * the table was full once (not known). */
#define MEMC_THREADS 128u
static HANDLE memc_threads[MEMC_THREADS];
static volatile LONG memc_threads_lost;
static SRWLOCK memc_thread_lock=SRWLOCK_INIT;
static HANDLE WINAPI memc_create_thread(LPSECURITY_ATTRIBUTES attributes,SIZE_T stack,LPTHREAD_START_ROUTINE start,LPVOID arg,DWORD flags,LPDWORD id) {
    HANDLE h=(CreateThread)(attributes,stack,start,arg,flags,id);
    if(!h) return h;
    HANDLE own=NULL;
    if(!DuplicateHandle(GetCurrentProcess(),h,GetCurrentProcess(),&own,SYNCHRONIZE,FALSE,0)) {InterlockedExchange(&memc_threads_lost,1);return h;}
    AcquireSRWLockExclusive(&memc_thread_lock);unsigned i=0;
    for(;i<MEMC_THREADS;i++) {
        if(memc_threads[i] && WaitForSingleObject(memc_threads[i],0)==WAIT_OBJECT_0) {CloseHandle(memc_threads[i]);memc_threads[i]=NULL;}
        if(!memc_threads[i]) break;
    }
    if(i<MEMC_THREADS) memc_threads[i]=own;else {CloseHandle(own);InterlockedExchange(&memc_threads_lost,1);}
    ReleaseSRWLockExclusive(&memc_thread_lock);
    return h;
}
static int memc_threads_alive(void) {
    if(InterlockedCompareExchange(&memc_threads_lost,0,0)) return -1;
    int alive=0;
    AcquireSRWLockExclusive(&memc_thread_lock);
    for(unsigned i=0;i<MEMC_THREADS;i++) if(memc_threads[i]) {
        if(WaitForSingleObject(memc_threads[i],0)==WAIT_OBJECT_0) {CloseHandle(memc_threads[i]);memc_threads[i]=NULL;}
        else alive++;
    }
    ReleaseSRWLockExclusive(&memc_thread_lock);
    return alive;
}
typedef BOOL (WINAPI *memc_counters_fn)(HANDLE,PPROCESS_MEMORY_COUNTERS,DWORD);
static int memory_status(char *out,size_t capacity) {
    static memc_counters_fn counters;
    if(!counters) counters=(memc_counters_fn)(void(*)(void))GetProcAddress(GetModuleHandleA("kernel32.dll"),"K32GetProcessMemoryInfo");
    PROCESS_MEMORY_COUNTERS_EX m;memset(&m,0,sizeof(m));m.cb=sizeof(m);
    const int got=counters && counters(GetCurrentProcess(),(PPROCESS_MEMORY_COUNTERS)&m,sizeof(m));
    int n=snprintf(out,capacity,"private=%llu ws=%llu peak_ws=%llu heap=%lld heap_n=%lld heap_in=%lld heap_out=%lld virtual=%lld virtual_n=%lld%s",
        (unsigned long long)(got?m.PrivateUsage:0),(unsigned long long)(got?m.WorkingSetSize:0),(unsigned long long)(got?m.PeakWorkingSetSize:0),
        (long long)memc_heap_live,(long long)memc_heap_blocks,(long long)memc_heap_in,(long long)memc_heap_out,
        (long long)memc_virtual_live,(long long)memc_virtual_regions,got?"":" process=unread");
    return n>0 && (size_t)n<capacity?n:0;
}
#define malloc(n) memc_malloc(n)
#define calloc(n,size) memc_calloc(n,size)
#define realloc(p,n) memc_realloc(p,n)
#define free(p) memc_free(p)
#define VirtualAlloc(at,size,type,protect) memc_virtual_alloc_at(at,size,type,protect,__FILE__,__LINE__)
#define VirtualFree(at,size,type) memc_virtual_free(at,size,type)
#define CreateThread(attributes,stack,start,arg,flags,id) memc_create_thread(attributes,stack,start,arg,flags,id)
#endif
