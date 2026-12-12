/* Opt-in X4 9.00 Windows pre-FrameTick admission. Separate from x4lan_net.
 * MainMessageLoop has joined MoveWorker before this call. Networking stays alive
 * here while the simulation/UI thread is idle. This gates frames, not all async
 * engine workers; battle-state equality is checked separately by the coordinator.
 * No original executable bytes or files are changed on disk. */
#define WIN32_LEAN_AND_MEAN
#include <winsock2.h>
#include <windows.h>
#include <bcrypt.h>
#include <stdint.h>
#include <stdio.h>
#include <string.h>
#include <math.h>
#include "lockstep_mem_count.h"   /* first: the counting malloc/free/VirtualAlloc wrappers */
#include "lockstep_code_protect.h" /* then every VirtualProtect: a page that runs code keeps that right, writers counted per page */
#include "lockstep_wire.h"
#ifdef X4LAN_GATE_TEST   /* a test program: what its tests do not reach is dropped before the optimizer */
#define GATE_EXPORT __attribute__((unused)) static
#else
#define GATE_EXPORT __declspec(dllexport)
#endif

#define CALL_RVA 0x12ae9d2u
#define WORD_RVA 0x12ae9d0u
#define TICK_RVA 0xfa2d70u
#define GAME_RVA 0x6b60e38u
#define REAL_RVA 0x6b60e40u
#define SPEED_RVA 0x6b60e60u
#define TABLE_RVA 0x6cf1570u
/* The running build's full SHA-256 (lockstep_builds.h; X4 9.00: 19750a65...6891). */
#define EXE_SHA (x4_builds[x4_build].sha256)
#define CALL_SHA "119ee2003ab898668e3e485723f196ff83e43d99b3e8f26f1394c59b24541d26"
#define TICK_SHA "238662a6fc129b269aec1dbf9fff25fe1aa80138c8fc3be6f996dd65921f30e7"

typedef struct {
    uint64_t issued, completed, waits, report_tick;
    double game, real, wait_game_delta, max_dt_error;
    uint32_t active, reason, restored, slot;
} gate_stats;
static gate_stats stats;
static unsigned char *image, *thunk;
#include "lockstep_builds.h"
#include "lockstep_thunk_page.h"
#include "lockstep_thunk_unwind.h"
static uint64_t original_word, patched_word;
static SOCKET connection = INVALID_SOCKET;
static char secret[33], digest[65];
static char proposal[9]="00000000",inputs[2][9]={"00000000","00000000"};
/* Protocol 3 is opt-in through x4gate_wire before start/boot; protocol 2 and
 * its two 8-hex commands remain the default. Side features that bind two
 * players (docking, construction, GetUp, portable) require wire_pair(). */
static unsigned wire_version=2,wire_clients=2;
/* Protocol 4 (lockstep_lookahead.h): k>0 runs the protocol 3 input wire with a
 * permit window of k ticks; opt-in through x4gate_lookahead after x4gate_wire. */
static unsigned wire_lookahead;
static void peer_close(void); /* opt-in peer links (lockstep_peer.h): their socket closes with the relay's */
static char blob_proposal[GATE_BLOB_HEX_MAX+1],blob_staged[GATE_BLOB_HEX_MAX+1];
static char blob_inputs[GATE_CLIENTS_MAX][GATE_BLOB_HEX_MAX+1];
static uint64_t blob_staged_tick;
static int blob_staged_set;
static int wire_pair(void) {return wire_version==2 && wire_clients==2;}
static DWORD ui_thread, main_thread;
static unsigned timeout_ms;
/* gate.first_wait(ms) (loadui-1, 11 Dec): the wait for the FIRST permit only, when longer than timeout_ms: the common
 * load, where the others wait at step 0 for the slowest PC (a 2010 Xeon took 153 s after the host). Set before
 * gate.start; 0: timeout_ms. Every later permit keeps timeout_ms (a relay gone mid-game is still noticed in time). */
#define FIRST_WAIT_MAX_MS 900000u
static unsigned first_wait_ms;
static int installed, used;
static unsigned gate_check_stride=1;   /* gate.check_stride: measurement only */
/* Check turns (gate.check_turns, native_gate_check_turns; docs/OVERHEAD.md "Check turns"): the ten modules whose per-tick
 * checks read the most code (0.45 of the 0.62 ms of all checks on 9.00, 1.2 of 1.75 on the hotfix before its address memo)
 * check it at every gate_check_turns-th gate tick, each at another one; N ticks is half a second at 30 Hz with 16. Every
 * other check, every module's failure counter and gate_sites_owned (every module's own hook sites) stay on every tick. */
#define GATE_CHECK_TURNS 16u
enum {CHECK_TURN_SINIT,CHECK_TURN_TZ,CHECK_TURN_VIEW,CHECK_TURN_MT,CHECK_TURN_RC,CHECK_TURN_XRCP,CHECK_TURN_OC,CHECK_TURN_SORDER,
      CHECK_TURN_NOCT,CHECK_TURN_NMESH,CHECK_TURN_COUNT};
static unsigned gate_check_turns=GATE_CHECK_TURNS;
static uint64_t gate_check_calls;      /* gate ticks with checks (also before the first step and in render-only frames) */
static int check_turn(unsigned k) {return gate_check_turns<=1 || (gate_check_calls+k)%gate_check_turns==0;}
#define SINIT_OWNED_DUE check_turn(CHECK_TURN_SINIT)   /* lockstep_solver_init.h: its 2,299 sites, its windows 16 a tick as before */
static double previous_game;
static unsigned __int128 path_original, path_patched;
static int path_installed, path_restored;
static uint64_t path_joins;
static unsigned path_options;
static uint64_t rng_seeds;
/* Set from a joined pathing pass's release to its join: a thread other than the
 * MoveWorker and the main thread that runs code in that window is taken for one
 * of the pass's batch jobs (warp and tempzone attribution only). */
static volatile LONG path_pass_open;
enum {PATH_THREAD_NONE,PATH_THREAD_MOVEWORKER,PATH_THREAD_MAIN,PATH_THREAD_PASS,PATH_THREAD_OTHER};
static unsigned path_thread_class(void) {
    DWORD id=GetCurrentThreadId();
    if(id==ui_thread) return PATH_THREAD_MOVEWORKER;
    if(id==main_thread) return PATH_THREAD_MAIN;
    return InterlockedCompareExchange(&path_pass_open,0,0)?PATH_THREAD_PASS:PATH_THREAD_OTHER;
}
static const char *path_thread_name(unsigned c) {
    static const char *const names[]={"none","moveworker","main","pass","other"};
    return c<sizeof(names)/sizeof(*names)?names[c]:"?";
}
/* Snapshot boot owns fixed dt itself: the ordinary fixedtick Lua owner cannot
 * survive a UI-state reload. Never combine this mode with that DLL. Phases:
 * 0 menu; 1 load requested; 2 loading observed; 3 first live frame admitted. */
static int boot_mode, boot_phase, boot_adopted, dt_installed, dt_restored;
static uint64_t saved_dt_bits, fixed_dt_bits;
static ULONGLONG boot_started;
/* The longest a client may take from its gate start to the end of the save load (local relay; the portable wire has its
 * own startup bound). 120 s was too short for busy saves: a 38-hour and a 338-hour save took longer on a loaded PC
 * (4 Dec 2026). boot_limit_ms() is the bound in force (the portable wire's own when it is on): the gate stops at the
 * first boot frame past it (reason 26), and the load-time keying modules (world_wait, world_queue, world_action,
 * world_position) take it as their elapsed bound beside boot phase 2 with no step issued. A call past the bound is
 * always followed by that stop, so the clock alone never decides whether a load-time call is keyed. */
#define BOOT_LIMIT_MS 600000ULL
static ULONGLONG boot_limit_ms(void);
/* The first steps after a load: a busy save's first Gravidar pass makes every contact at once and took over 1 s on a
 * 38-hour save (4 Dec 2026); the step waits allow FIRST_STEP_WAIT_MS there, their normal bounds after. */
#define FIRST_STEPS 300u
#define FIRST_STEP_WAIT_MS 30000u
/* A hot joiner's first steps follow its own load (its steps count from its save tick T): the same allowance from T on (a
 * busy save's joiner, live 5 Dec: stop 62, the first Gravidar pass after its load timed out at T+1). */
#define STEP_WAIT_MS(normal) (stats.issued<join_tick_base()+FIRST_STEPS?FIRST_STEP_WAIT_MS:(unsigned)(normal))
static uint64_t boot_options;
static unsigned remote_port;
/* Relay address in network order; loopback unless the probe sets a remote
 * relay (native_gate_relay_host) before the gate starts. */
static uint32_t relay_address;
#include "lockstep_gate_common.h"
#include "lockstep_status_row.h"   /* a status row that does not fit: cut, marked, counted, never nil */
#include "lockstep_unwind.h"
/* The dynamic step rate's switch (lockstep_tick_rate.h): the presentation modules' hook, below gate_step. */
static void gate_rate_switched(unsigned from,unsigned to);
#define TRATE_SWITCHED(from,to) gate_rate_switched(from,to)
#include "lockstep_tick.h"
/* Render-only frames (lockstep_render_frames.h, after the frame hook's helpers): set by the main
 * thread for one render-only FrameTick, read by the MoveWorker's pathing kick and the render wrapper. */
static volatile LONG rf_frame_open;
static BOOL rf_path_release(HANDLE semaphore,LONG count,LPLONG previous);
static void rf_tls_step(void);   /* a step's kick: the thread's previous time as if no render-only frame ran */
static void rf_worker_end(void);
static void rf_slot10_done(int64_t ticks);
static void rf_restore(void);
/* A frame drawn between the step's pathing join and its simulation (lockstep_render_midstep.h): rmid_open while the
 * MoveWorker draws it (the display offset rmid_s, presented at rmid_present); the presents of every frame kind noted. */
static volatile LONG rmid_open;
static volatile LONG64 rmid_period;   /* the steps' period, a moving mean (QPC units; the main thread writes; lockstep_render_midstep.h) */
static volatile LONG64 rmid_unit;   /* the display clock's step unit under 'even' pacing: a fast mean of the step periods (QPC units, 0 none; the main thread writes) */
static volatile LONG64 rmid_unit_gap;   /* the same for the render-only frames of the gap that follows the running step: the next step's phase of the pass stride (0: rmid_unit) */
static volatile LONG64 rmid_window_mean_us;   /* the last second's mean step period (us; 0 until it has enough; lockstep_render_midstep.h) */
static double rmid_s;
static int64_t rmid_present;
enum {RMID_PRESENT_STEP,RMID_PRESENT_RENDER,RMID_PRESENT_MID};
static int rmid_installed;
static void rmid_after_join(void);
static void rmid_restore(void);
static void rmid_present_mark(int kind);
/* The map and the fullscreen menus in the extra frames (lockstep_ui_frames.h): the step's slot 3 start noted at path_release's end. */
static void uif_step_note(void);
static void uif_restore(void);
static void rmid_step_begin(int64_t at);
static void rmid_draw_due(int force);   /* a midstep picture whose step ended before its due time: drawn by the gate's waits (main thread) */
static void rdisp_restore(void);
/* The own-ship predictor's clearance test of the camera zone's large objects (lockstep_render_display.h). */
static int rdisp_clear_of(const unsigned char *zone,const void *self,const double at[3],double lead);
static void rradar_restore(void);
static void rshot_restore(void);static void rahead_restore(void);
static void rfoot_restore(void);
static void fpred_restore(void);   /* lockstep_foot_predict.h */
static void wsm_restore(void);     /* lockstep_walk_smooth.h */
/* The floating-point modules' code patches (lockstep_exact_reciprocal.h windows, the
 * lockstep_portable_math.h and lockstep_decimal.h entry jumps): while one is in place,
 * code reads through hash_ok, read_local and sample_read see the original bytes, so other
 * modules' pins over those functions keep passing in either arming order (defined after
 * the module includes). The modules themselves read their own bytes raw. */
static int fp_patch_overlaps(const void *source,size_t bytes);
static void fp_patch_view(const void *source,void *copy,size_t bytes);
/* lockstep_load_keys.h (included after lockstep_load_steer.h): its two entry patches read as X4's bytes by other pins */
static int lkey_overlaps(const void *source,size_t bytes);static void lkey_unpatch_copy(const void *source,void *copy,size_t bytes);
static void lkey_unpatch_rva(unsigned rva,unsigned char *copy,size_t size);static void lkey_restore(void);
/* Pins passed (hash_kept): the per-tick checks hash the same pins every tick (~1.1 ms of the main thread's pre-step on
 * 3 Dec, the MoveWorker parked). A pin whose SHA-256 matched keeps the bytes it hashed, keyed by where they were read,
 * their length and the expected digest; a later check whose bytes equal that copy has that digest, so it passes without
 * hashing again. Exact: equal bytes, equal digest, the same answer; any other bytes are hashed as before and fail (a
 * kept copy is never replaced). Only passes are kept. HASH_KEPT_SLOTS keys at most, pins up to HASH_KEPT_BYTES; past
 * them a pin is hashed every time, and so is every new one once the copies hold HASH_KEPT_TOTAL bytes. The copies live
 * for the process. */
#define HASH_KEPT_SLOTS 4096u   /* power of two */
#define HASH_KEPT_PROBES 32u
#define HASH_KEPT_BYTES (1u<<20)
#define HASH_KEPT_TOTAL (32u<<20)
typedef struct {const void *data;unsigned char *bytes;ULONG length;char expected[65];} hash_kept_t;
static hash_kept_t hash_kept_table[HASH_KEPT_SLOTS];
static SRWLOCK hash_kept_lock=SRWLOCK_INIT;
static volatile LONG64 hash_calls,hash_kept_hits,hash_hashed,hash_kept_full;
static uint64_t hash_kept_bytes;   /* under hash_kept_lock */
static unsigned hash_kept_slot(const void *data,ULONG length) {
    const uint64_t x=((uint64_t)(uintptr_t)data^((uint64_t)length<<48))*0x9e3779b97f4a7c15ULL;
    return (unsigned)(x>>52)&(HASH_KEPT_SLOTS-1u);
}
/* 1: bytes [data, data+length) equal a kept copy that hashed to expected. */
static int hash_kept_match(const void *where,const void *bytes,ULONG length,const char *expected) {
    int ok=0;
    AcquireSRWLockShared(&hash_kept_lock);
    for(unsigned n=0,h=hash_kept_slot(where,length);n<HASH_KEPT_PROBES;n++,h=(h+1u)&(HASH_KEPT_SLOTS-1u)) {
        const hash_kept_t *e=&hash_kept_table[h];
        if(!e->bytes) break;
        if(e->data==where && e->length==length && !strcmp(e->expected,expected)) {ok=!memcmp(e->bytes,bytes,length);break;}
    }
    ReleaseSRWLockShared(&hash_kept_lock);
    return ok;
}
static void hash_kept_add(const void *where,const void *bytes,ULONG length,const char *expected) {
    if(!length || length>HASH_KEPT_BYTES || strlen(expected)!=64) return;
    unsigned char *copy=malloc(length);if(!copy) return;
    memcpy(copy,bytes,length);
    AcquireSRWLockExclusive(&hash_kept_lock);
    for(unsigned n=0,h=hash_kept_slot(where,length);n<HASH_KEPT_PROBES;n++,h=(h+1u)&(HASH_KEPT_SLOTS-1u)) {
        hash_kept_t *e=&hash_kept_table[h];
        if(e->bytes && e->data==where && e->length==length && !strcmp(e->expected,expected)) break;   /* kept already */
        if(e->bytes) continue;
        if(hash_kept_bytes+length>HASH_KEPT_TOTAL) break;
        e->data=where;e->length=length;memcpy(e->expected,expected,65);e->bytes=copy;copy=NULL;hash_kept_bytes+=length;break;
    }
    ReleaseSRWLockExclusive(&hash_kept_lock);
    if(copy) {free(copy);InterlockedIncrement64(&hash_kept_full);}
}
static int hash_ok(const void *data, ULONG length, const char *expected) {
    BCRYPT_ALG_HANDLE a=NULL;BCRYPT_HASH_HANDLE h=NULL;unsigned char raw[32];char hex[65];int ok=0;unsigned char *view=NULL;
    const void *where=data;
    InterlockedIncrement64(&hash_calls);
    /* A pin inside the image: the running build's hash of it (lockstep_builds.h; the 9.00 hash on 9.00). */
    if(x4_build && image && (const unsigned char*)data>=image && (const unsigned char*)data<image+x4_builds[x4_build].image_size)
        expected=x4_pin_sha((size_t)((const unsigned char*)data-image),length,expected);
    else if(x4_build)   /* a module's own copy of image bytes */
        expected=x4_pin_sha_copy(length,expected);
    if (fp_patch_overlaps(data,length)) {
        if (!(view=malloc(length))) return 0;
        memcpy(view,data,length);fp_patch_view(data,view,length);data=view;
    }
    if (expected && hash_kept_match(where,data,length,expected)) {InterlockedIncrement64(&hash_kept_hits);free(view);return 1;}
    InterlockedIncrement64(&hash_hashed);
    if (BCryptOpenAlgorithmProvider(&a,BCRYPT_SHA256_ALGORITHM,NULL,0)<0) goto done;
    if (BCryptCreateHash(a,&h,NULL,0,NULL,0,0)<0) goto done;
    if (BCryptHashData(h,(PUCHAR)data,length,0)<0 || BCryptFinishHash(h,raw,32,0)<0) goto done;
    hex32(raw,hex);ok=strcmp(hex,expected)==0;
    if(ok) hash_kept_add(where,data,length,expected);
done: if(h) BCryptDestroyHash(h);if(a) BCryptCloseAlgorithmProvider(a,0);free(view);return ok;
}
/* gate.sha256: the probe's per-tick declared-state digest (64 lowercase hex, as X4LAN_SHA256.digest).
 * Pure-Lua SHA-256 costs ~4 ms per play config tick (~16 KB) without the JIT; BCrypt ~7 us. UI thread
 * only; the algorithm handle is opened once and kept for the process. */
static BCRYPT_ALG_HANDLE digest_alg;
static int digest_hex(const void *data,size_t length,char out[65]) {
    BCRYPT_HASH_HANDLE h=NULL;unsigned char raw[32];int ok=0;
    if(length>0xffffffffu) return 0;
    if(!digest_alg && BCryptOpenAlgorithmProvider(&digest_alg,BCRYPT_SHA256_ALGORITHM,NULL,0)<0) {digest_alg=NULL;return 0;}
    if(BCryptCreateHash(digest_alg,&h,NULL,0,NULL,0,0)>=0 && BCryptHashData(h,(PUCHAR)data,(ULONG)length,0)>=0 &&
       BCryptFinishHash(h,raw,32,0)>=0) {hex32(raw,out);ok=1;}
    if(h) BCryptDestroyHash(h);
    return ok;
}
static int file_ok(void) {
    WCHAR path[32768];DWORD n=GetModuleFileNameW(NULL,path,32768),got;
    if(!n||n>=32768) return 0;
    HANDLE f=CreateFileW(path,GENERIC_READ,FILE_SHARE_READ,NULL,OPEN_EXISTING,FILE_ATTRIBUTE_NORMAL,NULL);
    if(f==INVALID_HANDLE_VALUE) return 0;
    LARGE_INTEGER size;BCRYPT_ALG_HANDLE a=NULL;BCRYPT_HASH_HANDLE h=NULL;
    unsigned char buffer[65536],raw[32];char hex[65];int ok=0;
    if(!GetFileSizeEx(f,&size)||(unsigned long long)size.QuadPart!=x4_builds[x4_build].size) goto done;
    if(BCryptOpenAlgorithmProvider(&a,BCRYPT_SHA256_ALGORITHM,NULL,0)<0 || BCryptCreateHash(a,&h,NULL,0,NULL,0,0)<0) goto done;
    for(;;) {if(!ReadFile(f,buffer,sizeof(buffer),&got,NULL)) goto done;if(!got) break;if(BCryptHashData(h,buffer,got,0)<0) goto done;}
    if(BCryptFinishHash(h,raw,32,0)<0) goto done;hex32(raw,hex);ok=strcmp(hex,EXE_SHA)==0;
done: if(h) BCryptDestroyHash(h);if(a) BCryptCloseAlgorithmProvider(a,0);CloseHandle(f);return ok;
}
/* The running build by its PE timestamp and image size, at the module's load: the features armed before the gate's
 * start and the boot digest already use its addresses and number. verify() checks it in full at the start (size and
 * SHA-256 of the file); an unknown executable stays on the 9.00 row, whose pins then refuse every feature. */
static void x4_select_running(void) {
    const unsigned char *running=(const unsigned char*)GetModuleHandleW(NULL);
    const IMAGE_DOS_HEADER *d=(const IMAGE_DOS_HEADER*)running;
    if(!running||d->e_magic!=IMAGE_DOS_SIGNATURE||d->e_lfanew<0||d->e_lfanew>4096) return;
    const IMAGE_NT_HEADERS64 *n=(const IMAGE_NT_HEADERS64*)(running+d->e_lfanew);
    if(n->Signature!=IMAGE_NT_SIGNATURE||n->FileHeader.Machine!=IMAGE_FILE_MACHINE_AMD64) return;
    for(unsigned i=0;i<X4_BUILDS;i++)
        if(n->FileHeader.TimeDateStamp==x4_builds[i].timestamp && n->OptionalHeader.SizeOfImage==x4_builds[i].image_size) x4_build=i;
}
static int verify(void) {
    image=(unsigned char*)GetModuleHandleW(NULL);
    IMAGE_DOS_HEADER *d=(IMAGE_DOS_HEADER*)image;
    if(d->e_magic!=IMAGE_DOS_SIGNATURE||d->e_lfanew<0||d->e_lfanew>4096) return 0;
    IMAGE_NT_HEADERS64 *n=(IMAGE_NT_HEADERS64*)(X4P(d->e_lfanew));
    if(n->Signature!=IMAGE_NT_SIGNATURE||n->FileHeader.Machine!=IMAGE_FILE_MACHINE_AMD64) return 0;
    /* The build by its PE timestamp; then its size, image size and full SHA-256 (any other executable is refused). */
    unsigned which=X4_BUILDS;
    for(unsigned i=0;i<X4_BUILDS;i++) if(n->FileHeader.TimeDateStamp==x4_builds[i].timestamp) which=i;
    if(which==X4_BUILDS||n->OptionalHeader.SizeOfImage!=x4_builds[which].image_size) return 0;
    x4_build=which;
    if(!file_ok()) {x4_build=0;return 0;}
    return hash_ok(X4P(0x12ae9c7),24,CALL_SHA)&&hash_ok(X4P(TICK_RVA),32,TICK_SHA);
}
static int swap_word(uint64_t expected,uint64_t value) {
    DWORD old,ignored;if(!VirtualProtect(X4P(WORD_RVA),8,PAGE_EXECUTE_READWRITE,&old)) return 0;
    uint64_t actual=(uint64_t)InterlockedCompareExchange64((volatile LONG64*)(X4P(WORD_RVA)),(LONG64)value,(LONG64)expected);
    VirtualProtect(X4P(WORD_RVA),8,old,&ignored);FlushInstructionCache(GetCurrentProcess(),X4P(WORD_RVA),8);
    return actual==expected;
}
static int swap_path(unsigned __int128 expected,unsigned __int128 value) {
    DWORD old,ignored;
    if(!VirtualProtect(X4P(0xef4610),16,PAGE_EXECUTE_READWRITE,&old)) return 0;
    unsigned __int128 actual=__sync_val_compare_and_swap((unsigned __int128*)(X4P(0xef4610)),expected,value);
    VirtualProtect(X4P(0xef4610),16,old,&ignored);
    FlushInstructionCache(GetCurrentProcess(),X4P(0xef4610),16);return actual==expected;
}
static int swap_dt_branch(unsigned short expected,unsigned short value) {
    DWORD old,ignored;if(!VirtualProtect(X4P(0xfa3302),2,PAGE_EXECUTE_READWRITE,&old)) return 0;
    unsigned short actual=(unsigned short)InterlockedCompareExchange16((volatile SHORT*)(X4P(0xfa3302)),(SHORT)value,(SHORT)expected);
    VirtualProtect(X4P(0xfa3302),2,old,&ignored);FlushInstructionCache(GetCurrentProcess(),X4P(0xfa3302),2);
    return actual==expected;
}
static void restore_dt(void) {
    if(!dt_installed) return;
    /* A foreign owner must never be overwritten, including the data word. */
    int branch=swap_dt_branch(0x9066,0x0874);
    uint64_t actual=(uint64_t)InterlockedCompareExchange64((volatile LONG64*)(X4P(0x6adfc60)),
        (LONG64)saved_dt_bits,(LONG64)fixed_dt_bits);
    dt_restored=branch && actual==fixed_dt_bits;
    if(dt_restored) dt_installed=0;
}
static int install_dt(void) {
    if(GetModuleHandleW(L"x4lan_fixedtick_64.dll") || *(unsigned char*)(X4P(0x6adfc58)) ||
       !hash_ok(X4P(0xfa32d2),58,"a5bc59769a92153bec1c80192aa0d71459768e85442c9c5b8d2c72536701bfd7")) return 0;
    double fixed=gate_tick_dt();memcpy(&fixed_dt_bits,&fixed,8);memcpy(&saved_dt_bits,X4P(0x6adfc60),8);
    if(!isfinite(*(double*)(X4P(0x6adfc60)))) return 0;
    if((uint64_t)InterlockedCompareExchange64((volatile LONG64*)(X4P(0x6adfc60)),
        (LONG64)fixed_dt_bits,(LONG64)saved_dt_bits)!=saved_dt_bits) return 0;
    if(!swap_dt_branch(0x0874,0x9066)) {
        InterlockedCompareExchange64((volatile LONG64*)(X4P(0x6adfc60)),(LONG64)saved_dt_bits,(LONG64)fixed_dt_bits);return 0;
    }
    dt_installed=1;return 1;
}
/* The dynamic step rate (lockstep_tick_rate.h): the dt word from 1/old to 1/hz by compare-and-swap, only while it is ours. */
static int trate_dt_write(unsigned hz) {
    if(!dt_installed || !gate_tick_hz_valid(hz)) return 0;
    double d=1.0/(double)hz;uint64_t bits;memcpy(&bits,&d,8);
    if((uint64_t)InterlockedCompareExchange64((volatile LONG64*)(X4P(0x6adfc60)),(LONG64)bits,(LONG64)fixed_dt_bits)!=fixed_dt_bits) return 0;
    fixed_dt_bits=bits;return 1;
}
static int boot_next(int phase,int loading) {
    if(phase==1 && loading) return 2;
    if(phase==2 && !loading) return 3;
    return phase;
}
static int accept_ui(void) {
    DWORD thread=GetCurrentThreadId();
    if(thread==ui_thread) return 1;
    if(boot_mode && boot_phase==3 && !boot_adopted && stats.issued && thread!=main_thread) {
        void **slots=*(void***)((unsigned char*)NtCurrentTeb()+0x58);
        if(slots && slots[0] && *((unsigned char*)slots[0]+0x314)==1) {
            ui_thread=thread;boot_adopted=1;return 1;
        }
    }
    return 0;
}
/* Shared guarded native identities; pointer reuse alone is never identity. */
#include "lockstep_registry.h"
static void snapshot_import_capture(void *,uint64_t,uint64_t);
static void world_trace_import_capture(void *,uint64_t,uint64_t);
static void transition_import_capture(void *,uint64_t,uint64_t);
static void origin_import_capture(void *,uint64_t,uint64_t);
static void origin_transition_edge(uint64_t);
static void portable_import_capture(void *,uint64_t,uint64_t);
/* Hot join (lockstep_join.h): the joiner's import maps the save's IDs to the session's portable keys. */
static int join_import_active(void);
static uint64_t join_tick_base(void); /* a joiner's session tick T after its admission, else 0 (the snapshot fixture binds there) */
static int join_import(uint64_t saved,uint64_t runtime,uint64_t *portable);
static void join_ids_imported(void *object,uint64_t saved); /* lockstep_join_ids.h: a saved object's ID against the save's */
static int join_unsealed_ok(uint64_t source);
#define JOIN_UNSEALED_OK(source) join_unsealed_ok(source)
static void snapshot_nav_observe(unsigned,const void *);
static int read_local(const void *,void *,size_t);
static int sample_read(const void *,void *,size_t);
static int read_local_fast;
/* native_gate_play_mode, default off: no observer sample tables at all (lockstep_interrupt_faults.h).
 * The keys, the digests and the world captures are untouched; only rows nobody plays with go. */
static int gate_play_mode;
static int hex_words(char *,size_t,const uint32_t *,unsigned);
#include "lockstep_seed.h"
#include "lockstep_solver_scope.h"
#include "lockstep_request_scope.h"
#include "lockstep_world_identity.h"
#include "lockstep_actor_all.h"
#include "lockstep_world_trace.h"
#include "lockstep_flight.h"
#include "lockstep_ai.h"
#include "lockstep_interrupt.h"
#include "lockstep_timer_resolution.h"
#include "lockstep_cpu_home.h"   /* the cores with the large L3 cache (native_gate_cpu_home) */
#include "lockstep_job_rng.h"
#include "lockstep_script_rng_hooks.h"
#include "lockstep_script_rng_md.h"
#include "lockstep_boot_hold.h"
#include "lockstep_md_resume_rng.h"
#include "lockstep_find_order.h"
#include "lockstep_region_rng.h"
#include "lockstep_radar.h"
#include "lockstep_gravidar_wide.h"
#include "lockstep_gravidar_posts.h"
#include "lockstep_gravidar.h"
/* Stock slots 2..N give their PlayerControllers a private vtable copy (lockstep_pilot_slots.h):
 * readers that identify a controller by its vtable map a copy to the stock PlayerController one,
 * and readers of a ship's state accept a copy (never a stock PlayerController: that is the local
 * player's own controller). Report section 16.8 lists every reader and its decision. */
static uintptr_t pslot_canonical_vtable(uintptr_t vtable);
static int pslot_vtable_is_copy(uintptr_t vtable);
#include "lockstep_agent.h"
#include "lockstep_spline.h"
#include "lockstep_ship.h"
#include "lockstep_weapon.h"
#include "lockstep_params.h"
#include "lockstep_nav.h"
#include "lockstep_nav_cadence.h"
#include "lockstep_nav_player.h"
#include "lockstep_ship_sound.h"
#include "lockstep_move_rng.h"
#include "lockstep_draw_watch.h"
#include "lockstep_player_timer.h"
#include "lockstep_hazard_check.h"   /* the player's hazard check and warning click on the tick grid (native_gate_hazard_check) */
#include "lockstep_warp_rng.h"
#include "lockstep_transition_rows.h"
#include "lockstep_tempzone_order.h"
#include "lockstep_state.h"
#include "lockstep_dock.h"
#include "lockstep_damage.h"
#include "lockstep_contact.h"
#include "lockstep_velocity.h"
#include "lockstep_body.h"
#include "lockstep_body_mass.h"
#include "lockstep_shape.h"
#include "lockstep_bullet.h"
#include "lockstep_bullet_cadence.h"
#include "lockstep_speak_timer.h"
#include "lockstep_speech_clock.h"
#include "lockstep_death.h"
#include "lockstep_mass.h"
#include "lockstep_attention.h"
#include "lockstep_world_hash.h"
#include "lockstep_world_created.h"
#include "lockstep_runtime_ids.h"
#include "lockstep_world_trace_early.h"
#include "lockstep_world_queue.h"
#include "lockstep_world_wait.h"
#include "lockstep_world_action.h"
#include "lockstep_world_values.h"
#include "lockstep_world_unknown.h"
#include "lockstep_world_values_hooks.h"
#include "lockstep_world_find_rng.h"
#include "lockstep_world_position.h"
#include "lockstep_world_position_hooks.h"
#include "lockstep_world_position_rng.h"
#include "lockstep_world_position_rng_pins.h"
#include "lockstep_world_position_rng_config.h"
#include "lockstep_world_safe_position.h"
#include "lockstep_player_observer.h"
#include "lockstep_snapshot_fixture.h"
#include "lockstep_solver.h"
#include "lockstep_request.h"
#include "lockstep_player_fire.h"
#include "lockstep_player_rng.h"
#include "lockstep_registry_native.h"
#include "lockstep_registry_raw.h"
#include "lockstep_registry_origin_identity.h"
#include "lockstep_registry_origin.h"
#include "lockstep_registry_md.h"
#include "lockstep_spawn_rng.h"
#include "lockstep_creation_trace.h"
#include "lockstep_portable_windows.h"
#include "lockstep_rotation_win.h"
#include "lockstep_portable_transport.h"
static ULONGLONG boot_limit_ms(void) {return portable_wire_enabled?portable_wire_startup_ms:BOOT_LIMIT_MS;}
#include "lockstep_transition.h"
#include "lockstep_player_origin_native.h"
static int world_nav_live_prefixes(void) {
    static const unsigned char original[8]={0x48,0x89,0x5c,0x24,0x10,0x48,0x89,0x6c};
    const unsigned sites[2]={0xea4c00,0xe85360},dispatch[2]={2848,3360};
    for(unsigned i=0;i<2;i++) {
        unsigned char prefix[8];int32_t displacement;
        if(!read_local(X4P(sites[i]),prefix,sizeof(prefix))) return 0;
        if(!memcmp(prefix,original,sizeof(prefix))) continue;
        if(!thunk || prefix[0]!=0xe9 || memcmp(prefix+5,original+5,3)) return 0;
        memcpy(&displacement,prefix+1,4);
        if((uintptr_t)(X4P(sites[i])+5)+(intptr_t)displacement!=(uintptr_t)(thunk+dispatch[i])) return 0;
        if(i) {if(!thunk_slot_ready(3328)) return 0;}
        else {
            unsigned char expected[64]={0};
            if(!transition_encode(expected,expected+32,X4P(sites[i]),(void*)transition_transfer,0,0) ||
               !thunk_bytes_match(2816,expected,sizeof(expected))) return 0;
        }
    }
    return 1;
}
#include "lockstep_player_getup_native.h"
#include "lockstep_creation_rng.h"
#include "lockstep_registry_creation.h"
#include "lockstep_path_determinism.h"
#include "lockstep_travel_determinism.h"
#include "lockstep_travel_snapshot.h"
#include "lockstep_path_parallel.h"   /* pathing batches in parallel, deterministically (native_gate_path_parallel, default off) */
#include "lockstep_command_order.h"
#include "lockstep_event_rng.h"
#include "lockstep_event_order.h"
#include "lockstep_ai_schedule.h"
#include "lockstep_render_rng.h"
#include "lockstep_camera_perturb.h"
#include "lockstep_border_census.h"   /* what crosses a sector border between scripts (native_gate_border_census, diagnostic) */
#include "lockstep_camera_offset.h"
#include "lockstep_pilot_inputs.h"
#include "lockstep_pilot_predict.h"
#include "lockstep_hit_native.h"
#include "lockstep_pilot_fire.h"
#include "lockstep_virtual_players.h"
#include "lockstep_pilot_slots.h"
#include "lockstep_pilot_present.h"
#include "lockstep_ship_open.h"          /* a player's ship open to its pilot's ears: slot k's hull muffles no sound around it (native_gate_ship_sound_open) */
#include "lockstep_speech_local.h"      /* spoken lines per client: none during a join's catch-up or away from slot 1's sector */
#include "lockstep_pilot_death.h"
#include "lockstep_swarm_seed.h"       /* swarm missiles in the same formation on every client (native_gate_swarm_seed) */
#include "lockstep_zone_pending.h"     /* the frame's pending physics work on every frame (native_gate_zone_pending) */
#include "lockstep_anark_watch.h"      /* diagnostic: the UI step's Anark scenes by name and time (native_gate_anark_watch) */
#include "lockstep_area_jobs.h"        /* a sector's resource area job runs at the tick of its request (native_gate_area_jobs) */
#include "lockstep_pilot_foot_body.h"   /* slots 2..N in the world tree at their seats (native_gate_pilot_foot_bodies) */
#include "lockstep_pilot_foot_transport.h"   /* slots 2..N take X4's transporter (with the bodies' room change) */
#include "lockstep_foot_figure.h"      /* a client does not draw its own stand-in figure */
#include "lockstep_crowd_watch.h"      /* a diagnostic: what X4's crowd does with that figure while a script walks it */
#include "lockstep_ui_holds.h"         /* a client's UI holds no temporary component in the simulation (native_gate_ui_holds) */
#include "lockstep_view_events.h"      /* a client's view key raises no view event in the simulation (native_gate_view_events) */
#include "lockstep_pilot_foot_slots.h"  /* slots 2..N get up and walk (native_gate_pilot_foot_slots) */
#include "lockstep_pilot_helm.h"        /* the ship's NPC pilot at their seats, as at X4's own (native_gate_pilot_helm) */
#include "lockstep_pilot_foot_doors.h"  /* X4's doors open for slots 2..N on foot (with the bodies' room change) */
#include "lockstep_pilot_foot_agent.h"  /* a slot's player keeps its own crowd agent through the gate's room changes */
#include "lockstep_pilot_foot_people.h" /* people can be pointed at and clicked by slots 2..N on foot (with the bodies' room change) */
#include "lockstep_pilot_teleport.h"   /* X4's move of a player on foot to its ship's bridge, for slots 2..N (native_gate_pilot_teleport) */
#include "lockstep_pilot_start.h"      /* a continued session's slots where they were saved: on foot, in a suit */
#include "lockstep_pilot_join.h"        /* a join save inside the window: the bodies off around it, P_k's IDs (W3) */
#include "lockstep_own_predict.h"
#include "lockstep_own_solver.h"   /* the own ship flown ahead by X4's own solver on a private copy (native_gate_own_solver, observe only) */
#include "lockstep_crash_note.h"
#include "lockstep_player_gone.h"   /* no player flush into X4's gone player at the world's teardown (with the crash note) */
#include "lockstep_id_maps.h"   /* X4's order and account ID maps canonical at every load (native_gate_id_maps) */
#include "lockstep_image_restore.h"   /* a second session in the same X4: the read-only sections as before this copy (native_gate_again) */
#include "lockstep_again_values.h"   /* a second session in the same X4: the first session's script groups out of the save's lists */
#include "lockstep_cutscene_ready.h"
#include "lockstep_ui_replay.h"
#include "lockstep_ui_codes.h"     /* the objects a client builds alone in its UI do not move X4's object-code counter (native_gate_ui_codes) */
#include "lockstep_pilot_early.h"   /* records and UI events applied in the step their inputs arrive in (native_gate_pilot_early) */
#include "lockstep_pilot_fresh.h"   /* the steering cursor read again right before its report (native_gate_pilot_fresh) */
#include "lockstep_scan_long.h"   /* long-range scan for every slot */
#include "lockstep_scan_mode.h"   /* scan mode for every slot */
#include "lockstep_seta.h"        /* SETA for every player: the speed when everybody asks (native_gate_seta) */
#include "lockstep_parked.h"      /* a parked host draws nothing (native_gate_parked) */
#include "lockstep_pilot_join_modules.h"   /* the join inside the window, R5: the per-slot modules' state at T */
#include "lockstep_view_points.h"
#include "lockstep_input_feedback.h"   /* X4's input feedback for the player whose input it is (with native_gate_speech_local) */
#include "lockstep_highway_players.h"   /* every player's own superhighway (native_gate_highway_players) */
#include "lockstep_dock_store.h"        /* a docked ship with any player aboard stays on its pad (native_gate_dock_store) */
#include "lockstep_pilot_travel.h"      /* players 2..N's travel drive tells its player (native_gate_pilot_travel) */
#include "lockstep_ship_bodies.h"       /* ships have physics bodies near every player (native_gate_ship_bodies) */
#include "lockstep_gate_sweep.h"        /* a ship that passes a gate or accelerator between two steps goes through (native_gate_gate_sweep) */
#include "lockstep_turret_assist.h"    /* a player 2..N ship's turrets in "attack my target" take that player's target (native_gate_turret_assist) */
#include "lockstep_turret_boot.h"      /* no turret weapon-mode update before the first admitted step (native_gate_turret_boot) */
#include "lockstep_hud_weapons.h"      /* the HUD weapon panel's active weapons by X4's group rule for every player (native_gate_hud_weapons) */
#include "lockstep_pilot_bomb.h"       /* the suit's bomb launcher of every player by its record (native_gate_pilot_bomb) */
#include "lockstep_anim_clock.h"       /* an animation sequence goes on when its stages ended, on every client (native_gate_anim_clock) */
#include "lockstep_cover_slots.h"       /* every player's cover (disguise) and ship stance (native_gate_cover_slots) */
#include "lockstep_anim_listeners.h"   /* an animation's waiting listeners are served by the simulation only (native_gate_anim_listeners) */
#include "lockstep_timed_sweep.h"      /* an object's timed influences are swept by the simulation alone (native_gate_timed_sweep) */
#include "lockstep_ctl_setpoint.h"     /* a change of input device puts no throttle setpoint into the simulation (native_gate_ctl_setpoint) */
#include "lockstep_speech_language.h"  /* a spoken line's length is the same on every PC whatever its language (native_gate_speech_language) */
#include "lockstep_map_specs.h"         /* a client's map and radar ask the simulation for no view-cache publication of their own (native_gate_map_specs) */
#include "lockstep_local_audio.h"       /* music and the collect sound of this client's own player, not player 1's (native_gate_local_audio) */
#include "lockstep_pilot_collect.h"     /* what a slot's ship picks up (deployables) in its scope (with lockstep_pilot_death.h's notices) */
#include "lockstep_fpc_base.h"          /* the canonical player's eye base is its seat on every client, not each client's camera (native_gate_fpc_base) */
#include "lockstep_fpc_seat.h"          /* a walking player's controller is not seated by this client's own camera (native_gate_fpc_seat) */
#include "lockstep_talk_look.h"         /* a talking player looks at the same point of its partner on every client (native_gate_talk_look) */
#include "lockstep_head_own.h"          /* the camera's cockpit head is this client's own player's, not another slot's (native_gate_head_own) */
#include "lockstep_undock_screen.h"   /* an undock's UI events on the undocking player's screen only (native_gate_undock_screen) */
#include "lockstep_tempzone_local.h"  /* a temporary zone is the simulation's: no zone made, no use stamped for one client's display (native_gate_tempzone_local) */
#include "lockstep_faction_present.h"  /* a player's own faction as the player faction in its own menus and HUD (native_gate_faction_present) */
#include "lockstep_company_accounts.h"  /* own companies: a player's own company keeps its ships' income as player 1's does (native_gate_company_accounts) */
#include "lockstep_escort_present.h"   /* a ship that protects a player's own ship drawn in the player's colour on that player's client (native_gate_escort_present) */
#include "lockstep_order_drag.h"       /* an order dragged on the map drawn at its player's mouse, on that client (with the UI replay core's drag) */
#include "lockstep_hybrid.h"       /* hybrid sectors, slice H1 (native_gate_hybrid, default off) */
#include "lockstep_sample_profile.h"
#include "lockstep_attention_census.h"   /* what the universe holds at each attention level, and where (native_gate_attention_census, a count) */
#include "lockstep_camera_anchor.h"
#include "lockstep_mass_traffic.h"
#include "lockstep_step_watch.h"   /* STEP_HANG lines when X4 holds the main thread 2 s or longer (native_gate_step_watch) */
#include "lockstep_region_camera.h"
#include "lockstep_weapon_fire.h"
#include "lockstep_engine_rng.h"
#include "lockstep_pilot_attack.h"   /* slot k's attacks are its player's (armed with the fire lease, stop 240) */
#include "lockstep_faction_notices.h"   /* a company notice about player k's ship or company is player k's */
#include "lockstep_build_rng.h"
#include "lockstep_ui_cargo.h"
#include "lockstep_supply_rows.h"
#include "lockstep_ui_lazy.h"
#include "lockstep_ui_exports.h"
#include "lockstep_userdata.h"   /* the profile userdata: one canonical table, the UI's writes local (native_gate_userdata_view) */
#include "lockstep_supply_wants.h"
#include "lockstep_loadout_order.h"
#include "lockstep_order_canon.h"
#include "lockstep_pick_order.h"
#include "lockstep_macro_arena.h"
#include "lockstep_build_rows.h"
#include "lockstep_economy_load.h"
static void lstr_restore(void);   /* lockstep_load_steer.h (included after the hot join's steer classes) */
#include "lockstep_motion_watch.h"
#include "lockstep_motion_digest.h"   /* the motion part of the per-step digest (native_gate_motion_digest) */
#include "lockstep_engine_event.h"   /* a ship keeps its engine-parameter refresh when its controls change hands (native_gate_engine_event) */
#include "lockstep_wreck_watch.h"
/* The Linear step trace (lockstep_step_trace.h; diagnostic, Option B evidence E2). */
#define ST_SLOT 0x2c4f680u /* slot 14 of U::Path::LinearFlightControlModel's vtable 0x2c4f610 */
#define ST_STEP 0xeb27c0u
#define ST_MODEL_AGENT 0x10
#define ST_AGENT_OWNER 0xef0
#define ST_AGENT_POSE 0xad0 /* the two pathing state banks ([NavigationController+0x30]; Linux +0xaf0) */
#define ST_BANK_READ (X4P(0x38f4ee4u))
#define ST_BANK_WRITE (X4P(0x2f4b6f4u))
#define ST_CHAIN_SITE_COUNT 33u /* FR8 (lockstep_step_chain_win.h), then FR17's two, FR18's two, FR20's five, FR21's eleven, FR24's two, FR25's five */
/* FR25: a gate's stack pointer lies on this thread's stack. */
#define ST_SP_STACK_OK(a) ((a)>=(uintptr_t)((NT_TIB*)NtCurrentTeb())->StackLimit && (a)<(uintptr_t)((NT_TIB*)NtCurrentTeb())->StackBase)
#define ST_PT_REF 0x10 /* FR18: a path point's reference object runtime id (+0x18 its sub id, +0x20 the offset mat4) */
#define ST_HIER (X4P(0x3dde10u)) /* FR20: rcx from, rdx inout mat4, r8 to, r9 0 (pinned in lockstep_step_chain_win.h) */
/* FR19: the Linear model's SetTarget slot (vtable 0x2c4f610 +0x18; 0x2c4f628 -> 0xeaf620, pinned), its target, the agent's path point pointer. */
#define ST_SG_SLOT 0x2c4f628u
#define ST_SG_FN 0xeaf620u
#define ST_SG_SIZE 0x31u
#define ST_SG_SHA "0d2c642e7809f6d293ce4b5bcaee47a8443e49fb4ab7c644df2b8f0a0f475e73"
#define ST_MODEL_TARGET 0x20
#define ST_AGENT_POINT 0x6a8
#define ST_MODEL_SPLINE 0xe0 /* FR9: Math::CompositeSpline<5> (vtable 0x2b6c6d0), built by 0xeb1e60 at 0xeb2ab2 */
/* FR21: the Highway's point map, U::Highway's vtable 0x2b091e0 +0x1520 -> 0x5f6480 (the only slot holding it; pinned
 * to its ret 0x5f6a11), its spline at +0x608 (Linux +0x5e8). */
#define ST_HW_SLOT 0x2b0a700u
#define ST_HW_FN 0x5f6480u
#define ST_HW_SIZE 0x592u
#define ST_HW_SHA "534a95378e34c68c279998a60d78a4f3ca5574ba8379787de3c22651f65396d6"
#define ST_HW_SPLINE 0x608
#include "lockstep_step_trace.h"
static int st_slot_swap(void *expected,void *value) {
    unsigned char *p=X4P(ST_SLOT);DWORD old,ignored;
    if(!VirtualProtect(p,8,PAGE_READWRITE,&old)) return 0;
    void *actual=InterlockedCompareExchangePointer((void*volatile*)p,value,expected);
    VirtualProtect(p,8,old,&ignored);return actual==expected;
}
static int st_hw_swap(void *expected,void *value) {
    unsigned char *p=X4P(ST_HW_SLOT);DWORD old,ignored;
    if(!VirtualProtect(p,8,PAGE_READWRITE,&old)) return 0;
    void *actual=InterlockedCompareExchangePointer((void*volatile*)p,value,expected);
    VirtualProtect(p,8,old,&ignored);return actual==expected;
}
static int st_sg_swap(void *expected,void *value) {
    unsigned char *p=X4P(ST_SG_SLOT);DWORD old,ignored;
    if(!VirtualProtect(p,8,PAGE_READWRITE,&old)) return 0;
    void *actual=InterlockedCompareExchangePointer((void*volatile*)p,value,expected);
    VirtualProtect(p,8,old,&ignored);return actual==expected;
}
#include "lockstep_step_chain_win.h"
/* The flight parameter refresh recomputed next to native (lockstep_fp_redirect.h; Option B slice 1, default off). */
#include "lockstep_fp_redirect_win.h"
/* Function coverage (lockstep_coverage.h; diagnostic, Option B evidence E1): int3 marks taken by a first
 * vectored handler, the list coverage.txt next to this DLL (image RVAs), the marked pages r-w-x for the window. */
static int cov_page_open(uintptr_t address);
/* COV_ENTRY_FOREIGN on Windows: the entry's first 16 bytes differ from X4.exe on disk (any hook's patch, whatever its
 * form). The file is opened once for the marking (on the MoveWorker, at the window's first tick). */
static HANDLE cov_file=INVALID_HANDLE_VALUE;
static int win_cov_entry_foreign(uintptr_t address) {
    if(cov_file==INVALID_HANDLE_VALUE) {
        WCHAR path[32768];DWORD n=GetModuleFileNameW(NULL,path,32768);
        if(!n || n>=32768) return 1;
        cov_file=CreateFileW(path,GENERIC_READ,FILE_SHARE_READ,NULL,OPEN_EXISTING,FILE_ATTRIBUTE_NORMAL,NULL);
        if(cov_file==INVALID_HANDLE_VALUE) return 1;
    }
    const IMAGE_NT_HEADERS64 *nt=(const IMAGE_NT_HEADERS64*)(X4P(((const IMAGE_DOS_HEADER*)image)->e_lfanew));
    const IMAGE_SECTION_HEADER *sec=IMAGE_FIRST_SECTION(nt);
    const uint32_t rva=(uint32_t)(address-(uintptr_t)image);
    for(unsigned i=0;i<nt->FileHeader.NumberOfSections;i++) {
        if(rva<sec[i].VirtualAddress || rva+16u>sec[i].VirtualAddress+sec[i].SizeOfRawData) continue;
        OVERLAPPED at;memset(&at,0,sizeof(at));at.Offset=rva-sec[i].VirtualAddress+sec[i].PointerToRawData;
        unsigned char disk[16];DWORD got=0;
        if(!ReadFile(cov_file,disk,sizeof(disk),&got,&at) || got!=sizeof(disk)) return 1;
        return memcmp(disk,(const void*)address,sizeof(disk))!=0;
    }
    return 1;
}
#define COV_ENTRY_FOREIGN(address) win_cov_entry_foreign(address)
#include "lockstep_coverage.h"
#define COV_PAGES 2048u
static uintptr_t cov_pages[COV_PAGES];
static DWORD cov_page_old[COV_PAGES];
static unsigned cov_page_count;
static PVOID cov_veh;
/* .text of the running image, from its own section table. Until 5 Dec the end was X4P(0x1000)+0x1bbf70c, 9.00's .text
 * size: the hotfix's .text is 0x1bbf87c bytes, so its last 0x170 bytes counted as outside (a base plus a 9.00 distance). */
static const unsigned char *cov_text_image;static uintptr_t cov_text_lo,cov_text_hi;
static int cov_in_text(uintptr_t address) {
    if(cov_text_image!=image) {
        const IMAGE_NT_HEADERS64 *nt=(const IMAGE_NT_HEADERS64*)(X4P(((const IMAGE_DOS_HEADER*)image)->e_lfanew));
        const IMAGE_SECTION_HEADER *sec=IMAGE_FIRST_SECTION(nt);cov_text_lo=cov_text_hi=0;
        for(unsigned i=0;i<nt->FileHeader.NumberOfSections;i++) if(!memcmp(sec[i].Name,".text",6)) {
            cov_text_lo=(uintptr_t)image+sec[i].VirtualAddress;cov_text_hi=cov_text_lo+sec[i].Misc.VirtualSize;break;
        }
        cov_text_image=image;
    }
    return address>=cov_text_lo && address<cov_text_hi;
}
static void cov_flush(uintptr_t address) {FlushInstructionCache(GetCurrentProcess(),(void*)address,1);}
static int cov_page_open(uintptr_t address) {
    const uintptr_t page=address&~(uintptr_t)0xfff;DWORD old;
    for(unsigned i=0;i<cov_page_count;i++) if(cov_pages[i]==page) return 1;
    if(cov_page_count>=COV_PAGES || !VirtualProtect((void*)page,0x1000,PAGE_EXECUTE_READWRITE,&old)) return 0;
    cov_pages[cov_page_count]=page;cov_page_old[cov_page_count]=old;cov_page_count++;return 1;
}
static int cov_pages_close(void) {
    int ok=1;DWORD ignored;
    for(unsigned i=0;i<cov_page_count;i++) if(!VirtualProtect((void*)cov_pages[i],0x1000,cov_page_old[i],&ignored)) ok=0;
    cov_page_count=0;return ok;
}
static LONG CALLBACK cov_vectored(PEXCEPTION_POINTERS e) {
    if(e->ExceptionRecord->ExceptionCode==EXCEPTION_BREAKPOINT) {
        const uintptr_t address=(uintptr_t)e->ExceptionRecord->ExceptionAddress;
        if(cov_trap(address)) {e->ContextRecord->Rip=address;return EXCEPTION_CONTINUE_EXECUTION;}
    }
    return EXCEPTION_CONTINUE_SEARCH;
}
static int cov_install_handler(void) {
    if(!cov_veh) cov_veh=AddVectoredExceptionHandler(1,cov_vectored);
    return cov_veh!=NULL;
}
/* coverage.txt next to this DLL. */
static int cov_load(void) {
    HMODULE module=NULL;WCHAR path[MAX_PATH+16];
    if(!GetModuleHandleExW(GET_MODULE_HANDLE_EX_FLAG_FROM_ADDRESS|GET_MODULE_HANDLE_EX_FLAG_UNCHANGED_REFCOUNT,(LPCWSTR)(void*)cov_load,&module)) return 0;
    DWORD n=GetModuleFileNameW(module,path,MAX_PATH);if(!n || n>=MAX_PATH) return 0;
    while(n && path[n-1]!=(WCHAR)0x5c && path[n-1]!=L'/') n--; /* 0x5c: backslash */
    static const WCHAR name[]=L"coverage.txt";memcpy(path+n,name,sizeof(name));
    HANDLE f=CreateFileW(path,GENERIC_READ,FILE_SHARE_READ,NULL,OPEN_EXISTING,FILE_ATTRIBUTE_NORMAL,NULL);
    if(f==INVALID_HANDLE_VALUE) return 0;
    static char text[COV_MAX*20];DWORD got=0;BOOL ok=ReadFile(f,text,sizeof(text),&got,NULL);
    LARGE_INTEGER size;BOOL sized=GetFileSizeEx(f,&size);CloseHandle(f);
    return ok && sized && size.QuadPart==(LONGLONG)got && cov_load_text(text,got);
}
#include "lockstep_body_watch_win.h" /* hardware write watches on one physics body's position (native_gate_body_watch, diagnostic) */
#include "lockstep_health_watch_win.h" /* hardware write watches on one watched object's hull and shield (diagnostic) */
#include "lockstep_physics_trace.h"
#include "lockstep_body_order.h"
#include "lockstep_shape_order.h"
#include "lockstep_island_order.h"   /* island contacts solved in portable order (native_gate_island_order, a default) */
#include "lockstep_gravidar_shadow.h"   /* the Gravidar pass beside the pathing pass, read as at its publish (gravidar_overlap 'shadow') */
#include "lockstep_solver_init.h"   /* every motion solver starts from zero bytes (native_gate_solver_init, a default) */
#include "lockstep_fit_rows.h"       /* the Steering flight integration's calls (native_gate_fit_rows, diagnostic) */
#include "lockstep_fit_trace_win.h"
#include "lockstep_bank_watch_win.h" /* hardware write watches on a ship's pathing banks (native_gate_bank_watch, diagnostic) */
#include "lockstep_contact_orient.h" /* contact pairs' bodies in portable order (native_gate_contact_orient, a default) */
#include "lockstep_nav_octree_sites.h"
#include "lockstep_nav_octree.h"
#include "lockstep_nav_mesh.h"
#include "lockstep_character_play.h"
#include "lockstep_anim_load.h"       /* an animated part's file loaded before the simulation reads it, on every client (native_gate_anim_load) */
#include "lockstep_present_rng.h"     /* a client's own effects and combat check draw from a private word (native_gate_present_rng) */
#include "lockstep_gravidar_digest.h"
#include "lockstep_gravidar_deadlines.h"
#include "lockstep_portable_math.h"
#include "lockstep_safe_pos_order.h"
#include "lockstep_nav_refresh_watch.h"
#include "lockstep_path_pass.h"    /* RunPass's own walks over every agent on the pathing pass's threads (native_gate_path_pass, default off) */
#include "lockstep_path_stamp.h"   /* the navigation stamps' walk beside the waits for the pathing and radar passes (native_gate_path_stamp, a default) */
#include "lockstep_gravidar_players.h"   /* every player's sector in every radar pass (native_gate_gravidar_players, default off) */
#include "lockstep_gravidar_turn.h"      /* the radar's turn through the sectors without a player, slower (native_gate_gravidar_turn, default off) */
#include "lockstep_impulse.h"
#include "lockstep_spline_calc_watch.h"
#include "lockstep_nav_search.h"   /* the nav graph search stops after a count of its steps, not of its time (native_gate_nav_search) */
#include "lockstep_exact_reciprocal.h"
#include "lockstep_fp_env.h"
#include "lockstep_near_solver.h"   /* a measurement: AI ships flown ahead by X4's solver on our own thread (native_gate_own_solver_near) */
#include "lockstep_decimal.h"
#include "lockstep_path_budget.h"
#include "lockstep_worker_layout.h"   /* every client lays out the pathing batches and Jolt's concurrency as for W workers (native_gate_worker_layout) */
#include "lockstep_path_transforms.h"
#include "lockstep_body_pose.h"
#include "lockstep_map_fresh.h"     /* the places every player's map shows, refreshed on every client alike (native_gate_map_fresh) */
#include "lockstep_radar_walk.h"       /* the radar scan finds its objects with the next ones already fetched (native_gate_radar_walk) */
#include "lockstep_texture_find.h"     /* the UI finds a texture where it found it last (native_gate_texture_find) */
#include "lockstep_physics_calls.h"    /* X4's physics without two needless system calls (native_gate_physics_calls) */
#include "lockstep_damage_ring.h"      /* the last hull/shield changes and the area damage inputs, dumped at a desync (native_gate_damage_ring) */
#include "lockstep_desync_rings.h"     /* the event order's and the view points' rows kept in their rings, dumped at a desync (native_gate_desync_rings) */
#include "lockstep_traffic_signal.h"   /* no signal of a reader lock nobody waits for (native_gate_traffic_signal) */
#include "lockstep_scope_flags.h"   /* the frame thread's scope flags: fewer stack walks, the same answers (native_gate_scope_flags, a default) */
static int pcol_overlaps(const void *source,size_t bytes);static void pcol_unpatch_copy(const void *source,void *copy,size_t bytes);   /* lockstep_player_colours.h */
static int fp_patch_overlaps(const void *source,size_t bytes) {
    return osolv_overlaps(source,bytes) || nsolv_overlaps(source,bytes) || xrcp_overlaps(source,bytes) || pcol_overlaps(source,bytes) || pmath_overlaps(source,bytes) || spo_overlaps(source,bytes) || nrw_overlaps(source,bytes) || wai_overlaps(source,bytes) || scw_overlaps(source,bytes) || navs_overlaps(source,bytes) || pdec_overlaps(source,bytes) || pbud_overlaps(source,bytes) || ptf_overlaps(source,bytes) || bpose_overlaps(source,bytes) ||
        stc_overlaps(source,bytes) || fr_len_overlaps(source,bytes) || cov_overlaps(source,bytes) || sinit_overlaps(source,bytes) || ppar_overlaps(source,bytes) || ppass_overlaps(source,bytes) || travel_overlaps(source,bytes) ||
        seta_overlaps(source,bytes) || park_overlaps(source,bytes) || gshadow_overlaps(source,bytes) || gplay_overlaps(source,bytes) || gturn_overlaps(source,bytes) ||
        pvehk_now_overlaps(source,bytes) || fnot_overlaps(source,bytes) || uipev_overlaps(source,bytes) || scf_overlaps(source,bytes) || tsig_overlaps(source,bytes) || phyc_overlaps(source,bytes) || rwalk_overlaps(source,bytes) || txf_overlaps(source,bytes) || lkey_overlaps(source,bytes) || dring_overlaps(source,bytes);
}
/* Every site the unpatchers below put back lies inside X4's image (image + an RVA of the pinned build, whose
 * SizeOfImage verify() checks), so a read wholly outside it (heap objects: nearly every read_local and sample_read,
 * some ten per object of a census capture) needs none of them. Only the coverage marks keep their own test.
 * More: every one of those sites is an instruction (or a call's word) in X4's code, so a read wholly outside the image's
 * executable sections (its globals in .data and .rdata: the registry map of every runtime ID lookup, timers, counters;
 * thousands a step, 3 Dec: ~0.6 ms of the MoveWorker's step in the 17 tests) needs none of them either. The span comes
 * from the image's own section headers, once; an image without headers (a test's synthetic one) keeps the whole image.
 * A new unpatcher of a data site (a vtable slot) would need the whole image again. */
#define FP_VIEW_IMAGE_SPAN 0x6fa9000u
/* [lo, hi): the RVAs of base's executable sections, from its headers; 0 when it has none. */
static int fp_view_exec_span(const unsigned char *base,uint32_t *lo,uint32_t *hi) {
    IMAGE_DOS_HEADER dos;IMAGE_NT_HEADERS64 nt;IMAGE_SECTION_HEADER sections[96];SIZE_T got=0;
    const HANDLE self=GetCurrentProcess();
    if(!base || !ReadProcessMemory(self,base,&dos,sizeof(dos),&got) || got!=sizeof(dos) || dos.e_magic!=IMAGE_DOS_SIGNATURE ||
       dos.e_lfanew<=0 || dos.e_lfanew>0x10000) return 0;
    if(!ReadProcessMemory(self,base+dos.e_lfanew,&nt,sizeof(nt),&got) || got!=sizeof(nt) || nt.Signature!=IMAGE_NT_SIGNATURE ||
       nt.OptionalHeader.Magic!=IMAGE_NT_OPTIONAL_HDR64_MAGIC) return 0;
    const unsigned count=nt.FileHeader.NumberOfSections;
    if(!count || count>sizeof(sections)/sizeof(*sections)) return 0;
    const unsigned char *first=base+dos.e_lfanew+offsetof(IMAGE_NT_HEADERS64,OptionalHeader)+nt.FileHeader.SizeOfOptionalHeader;
    if(!ReadProcessMemory(self,first,sections,count*sizeof(*sections),&got) || got!=count*sizeof(*sections)) return 0;
    uint32_t a=UINT32_MAX,b=0;
    for(unsigned i=0;i<count;i++) {
        if(!(sections[i].Characteristics&IMAGE_SCN_MEM_EXECUTE)) continue;
        const uint32_t start=sections[i].VirtualAddress,size=sections[i].Misc.VirtualSize?sections[i].Misc.VirtualSize:sections[i].SizeOfRawData;
        if(start<a) a=start;
        if(start+size>b) b=start+size;
    }
    if(!b || b<=a || b>nt.OptionalHeader.SizeOfImage) return 0;
    *lo=a;*hi=b;return 1;
}
static const unsigned char *volatile fp_view_image,*volatile fp_view_lo,*volatile fp_view_hi;
static void fp_view_span(const unsigned char **lo,const unsigned char **hi) {
    const unsigned char *base=image;
    if(base && fp_view_image==base) {*lo=fp_view_lo;*hi=fp_view_hi;return;}
    uint32_t a=0,b=0;
    if(fp_view_exec_span(base,&a,&b)) {*lo=base+a;*hi=base+b;}
    else {*lo=base;*hi=X4P(FP_VIEW_IMAGE_SPAN);}
    fp_view_lo=*lo;fp_view_hi=*hi;MemoryBarrier();fp_view_image=base;
}
static void fp_patch_view(const void *source,void *copy,size_t bytes) {
    if(image) {
        const unsigned char *lo,*hi;fp_view_span(&lo,&hi);
        if((const unsigned char*)source>=hi || (const unsigned char*)source+bytes<=lo) {cov_unpatch_copy(source,copy,bytes);return;}
    }
    osolv_unpatch_copy(source,copy,bytes);nsolv_unpatch_copy(source,copy,bytes);xrcp_unpatch_copy(source,copy,bytes);pcol_unpatch_copy(source,copy,bytes);pmath_unpatch_copy(source,copy,bytes);spo_unpatch_copy(source,copy,bytes);nrw_unpatch_copy(source,copy,bytes);wai_unpatch_copy(source,copy,bytes);scw_unpatch_copy(source,copy,bytes);navs_unpatch_copy(source,copy,bytes);pdec_unpatch_copy(source,copy,bytes);pbud_unpatch_copy(source,copy,bytes);ptf_unpatch_copy(source,copy,bytes);bpose_unpatch_copy(source,copy,bytes);
    stc_unpatch_copy(source,copy,bytes);fr_len_unpatch_copy(source,copy,bytes);cov_unpatch_copy(source,copy,bytes);sinit_unpatch_copy(source,copy,bytes);ppar_unpatch_copy(source,copy,bytes);ppass_unpatch_copy(source,copy,bytes);travel_unpatch_copy(source,copy,bytes);
    seta_unpatch_copy(source,copy,bytes);park_unpatch_copy(source,copy,bytes);gshadow_unpatch_copy(source,copy,bytes);gplay_unpatch_copy(source,copy,bytes);gturn_unpatch_copy(source,copy,bytes);
    pvehk_now_unpatch_copy(source,copy,bytes);fnot_unpatch_copy(source,copy,bytes);uipev_unpatch_copy(source,copy,bytes);scf_unpatch_copy(source,copy,bytes);tsig_unpatch_copy(source,copy,bytes);phyc_unpatch_copy(source,copy,bytes);rwalk_unpatch_copy(source,copy,bytes);txf_unpatch_copy(source,copy,bytes);lkey_unpatch_copy(source,copy,bytes);dring_unpatch_copy(source,copy,bytes);
}
static void close_connection(void) {
    peer_close();
    SOCKET owned=(SOCKET)InterlockedExchange64((volatile LONG64*)&connection,(LONG64)INVALID_SOCKET);
    if(owned!=INVALID_SOCKET) {closesocket(owned);WSACleanup();}
}
static int gate_sites_owned(void) {
    return !(*(uint64_t*)(X4P(WORD_RVA))!=patched_word || (path_installed && *(unsigned __int128*)(X4P(0xef4610))!=path_patched) || !travel_owned() || !ppar_owned() || !tsnap_owned() || !pilot_owned() ||
       (ship_installed && *(void**)(X4P(SHIP_ENTRY))!=(void*)ship_move) || !ship_ml_owned() ||
       !weapon_owned() || !bullet_owned() || !bullet_cadence_owned() || !speak_timer_owned() || !cr_owned() || !nav_cadence_owned() || !nav_player_owned() || !ss_owned() || !pt_owned() || !wr_owned() || !iorder_owned() || !gshadow_owned() || !gplay_owned() || !gturn_owned() || !corient_owned() || !trr_owned() || !tz_owned() || !gwide_owned() || !view_owned() || !mt_owned() || !rc_owned() || !wfire_owned() || !motion_order_owned() || !wreck_owned() || !ptrace_owned() || !border_owned() || !sorder_owned() || !cplay_owned() || !erng_owned() || !eev_owned() || !brng_owned() || !uic_owned() || !spr_owned() || !ul_owned() || !noct_owned() || !nmesh_owned() || !pmath_owned() || !spo_owned() || !nrw_owned() || !wai_owned() || !scw_owned() || !navs_owned() || !xrcp_owned() || !fpenv_owned() || !pdec_owned() || !pbud_owned() || !ptf_owned() || !bpose_owned() || !sw_owned() || !ll_owned() || !oc_owned() || !po_owned() || !ma_owned() || !br_owned() || !eco_owned() ||
       (attention_installed && *(uint64_t*)(X4P(ATTENTION_ENTRY))!=attention_patched_word) ||
       (mass_installed && *(uint64_t*)(X4P(MASS_ENTRY))!=mass_patched_word) ||
       (death_installed && *(void**)(X4P(DEATH_ENTRY))!=(void*)death_listener) ||
       (death_installed && !death_all_owned()) ||
       (params_installed && *(unsigned __int128*)(X4P(PARAMS_ENTRY))!=params_patched_word) ||
       (nav_installed && *(void**)(X4P(NAV_ENTRY))!=(void*)nav_move) ||
       (velocity_installed && *(void**)(X4P(VELOCITY_ENTRY))!=(void*)velocity_move) ||
       (shape_installed && *(uint64_t*)(X4P(SHAPE_ENTRY))!=shape_patched_word) ||
       (agent_installed && *(int32_t*)(X4P(AGENT_REL))!=agent_patched_rel) ||
       (ai_installed && *(unsigned __int128*)(X4P(AI_WORD))!=ai_patched_word) ||
       (radar_installed && *(void**)(X4P(RADAR_ENTRY))!=(void*)radar_handler) ||
       (interrupt_installed && *(uint64_t*)(X4P(INTERRUPT_ENTRY))!=interrupt_patched_word) ||
       (job_rng_installed && *(uint64_t*)(X4P(JOB_QUEUE_ENTRY))!=job_rng_patched_word) || !script_rng_owned() ||
       !md_timed_owned() || !boot_hold_owned() || !md_resume_owned() || !find_order_owned() || !region_rng_owned() || !ai_wait_owned() ||
       !spawn_rng_owned() || !gdl_owned() ||
       (interrupt_step_installed && *(uint64_t*)(X4P(INTERRUPT_STEP_ENTRY))!=interrupt_step_patched_word) ||
       (nested_action_installed && *(unsigned __int128*)(X4P(NESTED_ACTION_WORD))!=nested_action_patched) ||
       (npc_exec_installed && *(uint64_t*)(X4P(NPC_EXEC_ENTRY))!=npc_exec_patched_word) ||
       (npc_speak_installed && *(uint64_t*)(X4P(NPC_SPEAK_ENTRY))!=npc_speak_patched_word) ||
       (npc_enqueue_installed && *(uint64_t*)(X4P(NPC_ENQUEUE_ENTRY))!=npc_enqueue_patched_word) ||
       (npc_finish_installed && *(uint64_t*)(X4P(NPC_FINISH_ENTRY))!=npc_finish_patched_word) ||
       (npc_ready_installed && *(unsigned __int128*)(X4P(NPC_READY_WORD))!=npc_ready_patched) ||
       (npc_deadline_installed && *(unsigned __int128*)(X4P(NPC_DEADLINE_WORD))!=npc_deadline_patched) ||
       (world_identity_installed && *(uint64_t*)(X4P(WORLD_IDENTITY_ENTRY))!=world_identity_patched_word) ||
       (created_installed && *(uint64_t*)(X4P(CREATED_ENTRY))!=created_patched_word) ||
       (rid_installed && *(uint64_t*)(X4P(RID_REMOVE_ENTRY))!=rid_patched_word) ||
       (interrupt_event_installed && *(void**)(X4P(INTERRUPT_EVENT_ENTRY))!=(void*)interrupt_event) ||
       (damage_installed && *(uint64_t*)(X4P(DAMAGE_ENTRY))!=damage_patched_word) ||
       (contact_installed && *(uint64_t*)(X4P(CONTACT_ENTRY))!=contact_patched_word) ||
       (contact_properties_installed && *(uint64_t*)(X4P(CONTACT_PROPERTIES_ENTRY))!=contact_properties_patched_word) ||
       (gravidar_installed && *(uint64_t*)(X4P(GRAVIDAR_WORD))!=gravidar_patched_word) ||
       (gravidar_unit_installed && *(void**)(X4P(GRAVIDAR_UNIT_ENTRY))!=(void*)gravidar_unit) ||
       (flight_installed && *(void**)(X4P(FLIGHT_ENTRY))!=(void*)flight_update) || !seta_speed_ok() ||
       (flight_ctor_installed && *(uint64_t*)(X4P(FLIGHT_CTOR))!=flight_ctor_patched_word) ||
       (event_order_installed && *(uint64_t*)(X4P(EVENT_ORDER_SITE))!=event_order_patched_word) ||
       *(unsigned short*)(X4P(0xfa3302))!=0x9066||*(double*)(X4P(0x6adfc60))!=gate_tick_dt() || *(unsigned char*)(X4P(0x6adfc58)));
}
/* Which term of gate_sites_owned failed first (stop reason 3 diagnostics); NULL: all owned. */
static const char *gate_sites_unowned(void) {
    if(*(uint64_t*)(X4P(WORD_RVA))!=patched_word) return "*(uint64_t*)(image+WORD_RVA)!=patched_word";
    if((path_installed && *(unsigned __int128*)(X4P(0xef4610))!=path_patched)) return "(path_installed && *(unsigned __int128*)(image+0xef4610)!=path_patched)";
    if(!travel_owned()) return "!travel_owned()";
    if(!ppar_owned()) return "!ppar_owned()";
    if(!tsnap_owned()) return "!tsnap_owned()";
    if(!pilot_owned()) return "!pilot_owned()";
    if((ship_installed && *(void**)(X4P(SHIP_ENTRY))!=(void*)ship_move)) return "(ship_installed && *(void**)(image+SHIP_ENTRY)!=(void*)ship_move)";
    if(!ship_ml_owned()) return "!ship_ml_owned()";
    if(!weapon_owned()) return "!weapon_owned()";
    if(!bullet_owned()) return "!bullet_owned()";
    if(!bullet_cadence_owned()) return "!bullet_cadence_owned()";
    if(!speak_timer_owned()) return "!speak_timer_owned()";
    if(!cr_owned()) return "!cr_owned()";
    if(!nav_cadence_owned()) return "!nav_cadence_owned()";
    if(!nav_player_owned()) return "!nav_player_owned()";
    if(!ss_owned()) return "!ss_owned()";
    if(!pt_owned()) return "!pt_owned()";
    if(!wr_owned()) return "!wr_owned()";
    if(!iorder_owned()) return "!iorder_owned()";
    if(!gshadow_owned()) return "!gshadow_owned()";
    if(!gplay_owned()) return "!gplay_owned()";
    if(!gturn_owned()) return "!gturn_owned()";
    if(!sinit_owned()) return "!sinit_owned()";
    if(!corient_owned()) return "!corient_owned()";
    if(!trr_owned()) return "!trr_owned()";
    if(!tz_owned()) return "!tz_owned()";
    if(!gwide_owned()) return "!gwide_owned()";
    if(!view_owned()) return "!view_owned()";
    if(!mt_owned()) return "!mt_owned()";
    if(!rc_owned()) return "!rc_owned()";
    if(!wfire_owned()) return "!wfire_owned()";
    if(!motion_order_owned()) return "!motion_order_owned()";
    if(!wreck_owned()) return "!wreck_owned()";
    if(!ptrace_owned()) return "!ptrace_owned()";
    if(!border_owned()) return "!border_owned()";
    if(!sorder_owned()) return "!sorder_owned()";
    if(!erng_owned()) return "!erng_owned()";
    if(!eev_owned()) return "!eev_owned()";
    if(!brng_owned()) return "!brng_owned()";
    if(!uic_owned()) return "!uic_owned()";
    if(!spr_owned()) return "!spr_owned()";
    if(!ul_owned()) return "!ul_owned()";
    if(!noct_owned()) return "!noct_owned()";
    if(!pmath_owned()) return "!pmath_owned()";
    if(!spo_owned()) return "!spo_owned()";
    if(!nrw_owned()) return "!nrw_owned()";
    if(!wai_owned()) return "!wai_owned()";
    if(!scw_owned()) return "!scw_owned()";
    if(!navs_owned()) return "!navs_owned()";
    if(!xrcp_owned()) return "!xrcp_owned()";
    if(!fpenv_owned()) return "!fpenv_owned()";
    if(!pdec_owned()) return "!pdec_owned()";
    if(!pbud_owned()) return "!pbud_owned()";
    if(!ptf_owned()) return "!ptf_owned()";
    if(!bpose_owned()) return "!bpose_owned()";
    if(!sw_owned()) return "!sw_owned()";
    if(!ll_owned()) return "!ll_owned()";
    if(!oc_owned()) return "!oc_owned()";
    if(!po_owned()) return "!po_owned()";
    if(!ma_owned()) return "!ma_owned()";
    if(!br_owned()) return "!br_owned()";
    if(!eco_owned()) return "!eco_owned()";
    if((attention_installed && *(uint64_t*)(X4P(ATTENTION_ENTRY))!=attention_patched_word)) return "(attention_installed && *(uint64_t*)(image+ATTENTION_ENTRY)!=attention_patched_word)";
    if((mass_installed && *(uint64_t*)(X4P(MASS_ENTRY))!=mass_patched_word)) return "(mass_installed && *(uint64_t*)(image+MASS_ENTRY)!=mass_patched_word)";
    if((death_installed && *(void**)(X4P(DEATH_ENTRY))!=(void*)death_listener)) return "(death_installed && *(void**)(image+DEATH_ENTRY)!=(void*)death_listener)";
    if((death_installed && !death_all_owned())) return "(death_installed && !death_all_owned())";
    if((params_installed && *(unsigned __int128*)(X4P(PARAMS_ENTRY))!=params_patched_word)) return "(params_installed && *(unsigned __int128*)(image+PARAMS_ENTRY)!=params_patched_word)";
    if((nav_installed && *(void**)(X4P(NAV_ENTRY))!=(void*)nav_move)) return "(nav_installed && *(void**)(image+NAV_ENTRY)!=(void*)nav_move)";
    if((velocity_installed && *(void**)(X4P(VELOCITY_ENTRY))!=(void*)velocity_move)) return "(velocity_installed && *(void**)(image+VELOCITY_ENTRY)!=(void*)velocity_move)";
    if((shape_installed && *(uint64_t*)(X4P(SHAPE_ENTRY))!=shape_patched_word)) return "(shape_installed && *(uint64_t*)(image+SHAPE_ENTRY)!=shape_patched_word)";
    if((agent_installed && *(int32_t*)(X4P(AGENT_REL))!=agent_patched_rel)) return "(agent_installed && *(int32_t*)(image+AGENT_REL)!=agent_patched_rel)";
    if((ai_installed && *(unsigned __int128*)(X4P(AI_WORD))!=ai_patched_word)) return "(ai_installed && *(unsigned __int128*)(image+AI_WORD)!=ai_patched_word)";
    if((radar_installed && *(void**)(X4P(RADAR_ENTRY))!=(void*)radar_handler)) return "(radar_installed && *(void**)(image+RADAR_ENTRY)!=(void*)radar_handler)";
    if((interrupt_installed && *(uint64_t*)(X4P(INTERRUPT_ENTRY))!=interrupt_patched_word)) return "(interrupt_installed && *(uint64_t*)(image+INTERRUPT_ENTRY)!=interrupt_patched_word)";
    if((job_rng_installed && *(uint64_t*)(X4P(JOB_QUEUE_ENTRY))!=job_rng_patched_word)) return "(job_rng_installed && *(uint64_t*)(image+JOB_QUEUE_ENTRY)!=job_rng_patched_word)";
    if(!script_rng_owned()) return "!script_rng_owned()";
    if(!md_timed_owned()) return "!md_timed_owned()";
    if(!boot_hold_owned()) return "!boot_hold_owned()";
    if(!md_resume_owned()) return "!md_resume_owned()";
    if(!find_order_owned()) return "!find_order_owned()";
    if(!region_rng_owned()) return "!region_rng_owned()";
    if(!ai_wait_owned()) return "!ai_wait_owned()";
    if(!spawn_rng_owned()) return "!spawn_rng_owned()";
    if(!gdl_owned()) return "!gdl_owned()";
    if((interrupt_step_installed && *(uint64_t*)(X4P(INTERRUPT_STEP_ENTRY))!=interrupt_step_patched_word)) return "(interrupt_step_installed && *(uint64_t*)(image+INTERRUPT_STEP_ENTRY)!=interrupt_step_patc";
    if((nested_action_installed && *(unsigned __int128*)(X4P(NESTED_ACTION_WORD))!=nested_action_patched)) return "(nested_action_installed && *(unsigned __int128*)(image+NESTED_ACTION_WORD)!=nested_action";
    if((npc_exec_installed && *(uint64_t*)(X4P(NPC_EXEC_ENTRY))!=npc_exec_patched_word)) return "(npc_exec_installed && *(uint64_t*)(image+NPC_EXEC_ENTRY)!=npc_exec_patched_word)";
    if((npc_speak_installed && *(uint64_t*)(X4P(NPC_SPEAK_ENTRY))!=npc_speak_patched_word)) return "(npc_speak_installed && *(uint64_t*)(image+NPC_SPEAK_ENTRY)!=npc_speak_patched_word)";
    if((npc_enqueue_installed && *(uint64_t*)(X4P(NPC_ENQUEUE_ENTRY))!=npc_enqueue_patched_word)) return "(npc_enqueue_installed && *(uint64_t*)(image+NPC_ENQUEUE_ENTRY)!=npc_enqueue_patched_word)";
    if((npc_finish_installed && *(uint64_t*)(X4P(NPC_FINISH_ENTRY))!=npc_finish_patched_word)) return "(npc_finish_installed && *(uint64_t*)(image+NPC_FINISH_ENTRY)!=npc_finish_patched_word)";
    if((npc_ready_installed && *(unsigned __int128*)(X4P(NPC_READY_WORD))!=npc_ready_patched)) return "(npc_ready_installed && *(unsigned __int128*)(image+NPC_READY_WORD)!=npc_ready_patched)";
    if((npc_deadline_installed && *(unsigned __int128*)(X4P(NPC_DEADLINE_WORD))!=npc_deadline_patched)) return "(npc_deadline_installed && *(unsigned __int128*)(image+NPC_DEADLINE_WORD)!=npc_deadline_pa";
    if((world_identity_installed && *(uint64_t*)(X4P(WORLD_IDENTITY_ENTRY))!=world_identity_patched_word)) return "(world_identity_installed && *(uint64_t*)(image+WORLD_IDENTITY_ENTRY)!=world_identity_patc";
    if((created_installed && *(uint64_t*)(X4P(CREATED_ENTRY))!=created_patched_word)) return "(created_installed && *(uint64_t*)(image+CREATED_ENTRY)!=created_patched_word)";
    if((rid_installed && *(uint64_t*)(X4P(RID_REMOVE_ENTRY))!=rid_patched_word)) return "(rid_installed && *(uint64_t*)(image+RID_REMOVE_ENTRY)!=rid_patched_word)";
    if((interrupt_event_installed && *(void**)(X4P(INTERRUPT_EVENT_ENTRY))!=(void*)interrupt_event)) return "(interrupt_event_installed && *(void**)(image+INTERRUPT_EVENT_ENTRY)!=(void*)interrupt_eve";
    if((damage_installed && *(uint64_t*)(X4P(DAMAGE_ENTRY))!=damage_patched_word)) return "(damage_installed && *(uint64_t*)(image+DAMAGE_ENTRY)!=damage_patched_word)";
    if((contact_installed && *(uint64_t*)(X4P(CONTACT_ENTRY))!=contact_patched_word)) return "(contact_installed && *(uint64_t*)(image+CONTACT_ENTRY)!=contact_patched_word)";
    if((contact_properties_installed && *(uint64_t*)(X4P(CONTACT_PROPERTIES_ENTRY))!=contact_properties_patched_word)) return "(contact_properties_installed && *(uint64_t*)(image+CONTACT_PROPERTIES_ENTRY)!=contact_pro";
    if((gravidar_installed && *(uint64_t*)(X4P(GRAVIDAR_WORD))!=gravidar_patched_word)) return "(gravidar_installed && *(uint64_t*)(image+GRAVIDAR_WORD)!=gravidar_patched_word)";
    if((gravidar_unit_installed && *(void**)(X4P(GRAVIDAR_UNIT_ENTRY))!=(void*)gravidar_unit)) return "(gravidar_unit_installed && *(void**)(image+GRAVIDAR_UNIT_ENTRY)!=(void*)gravidar_unit)";
    if((flight_installed && *(void**)(X4P(FLIGHT_ENTRY))!=(void*)flight_update)) return "(flight_installed && *(void**)(image+FLIGHT_ENTRY)!=(void*)flight_update)";
    if(!seta_speed_ok()) return "!seta_speed_ok()";   /* 1.0, or what lockstep_seta.h wrote */
    if((flight_ctor_installed && *(uint64_t*)(X4P(FLIGHT_CTOR))!=flight_ctor_patched_word)) return "(flight_ctor_installed && *(uint64_t*)(image+FLIGHT_CTOR)!=flight_ctor_patched_word)";
    if((event_order_installed && *(uint64_t*)(X4P(EVENT_ORDER_SITE))!=event_order_patched_word)) return "(event_order_installed && *(uint64_t*)(image+EVENT_ORDER_SITE)!=event_order_patched_word)";
    if(*(unsigned short*)(X4P(0xfa3302))!=0x9066) return "*(unsigned short*)(image+0xfa3302)!=0x9066";
    if(*(double*)(X4P(0x6adfc60))!=gate_tick_dt()) return "*(double*)(image+0x6adfc60)!=gate_tick_dt()";
    if(*(unsigned char*)(X4P(0x6adfc58))) return "*(unsigned char*)(image+0x6adfc58)";
    return NULL;
}
static const char *gate_unowned_detail; /* recorded at stop reason 3 */

#include "lockstep_getup_diagnostic_transport.h"
static void join_jobinit_restore(void);   /* lockstep_join.h: a version 13 joiner's JobEngine::Init call */
static void join_bootev_restore(void);    /* lockstep_join.h: a version 13 joiner's boot event passes */
static void join_rule_restore(void);static void join_pcf_restore(void);static void join_rprt_restore(void);       /* lockstep_join.h: JOIN_WATCHPCF's call sites (diagnostic) */
static void join_fmt_restore(void);       /* lockstep_join_precise.h: the full-precision join save */
static void join_parse_restore(void);
static void join_sref_restore(void);      /* lockstep_join_sref.h: the <ref> writers' and readers' calls */
static void join_ids_restore(void);        /* lockstep_join_ids.h */
#include "lockstep_leave.h"   /* X4 ends the game: the gate stops first, and the relay hears that the player left */
static void finish(unsigned reason) {
    leave_tell(reason);   /* first: the connection and the active flag are still there */
    cov_unmark(); /* first: every coverage mark and page back before any other restore changes a page */
    timer_resolution_restore();
    chome_restore();
    sprof_restore(); /* reads only: the sampler ends before anything is restored under it */
    world_record_join(); /* the census record being written (reads the gate's own capture tables only) */
    int transport_owned=portable_wire_enabled || gd_enabled;
    AcquireSRWLockExclusive(&portable_wire_lock);
    if(transport_owned && portable_wire_finish_started) {ReleaseSRWLockExclusive(&portable_wire_lock);return;}
    if(!transport_owned || stats.active || !stats.reason) stats.reason=reason;
    if(transport_owned) {
        /* Acquire before publishing inactive: a suspended main continuation
         * cannot pass the shared side before this stop owns restoration. */
        AcquireSRWLockExclusive(&portable_wire_restore_lock);
        portable_wire_finish_started=1;++portable_wire_epoch;
        InterlockedExchange(&portable_wire_restore_complete,0);
    }
    rotation_native_stop();
    pgetup_stop(&getup_ledger);
    registry_creation_stop(); /* Additive evidence admission closes before native active clears. */
    created_stop(); /* No created identity is recorded once STOP has begun. */
    creation_rng_stop(); /* Close admission under the same lock as the first RNG write. */
    world_position_rng_restore(); /* Seed admission closes before active clears. */
    InterlockedExchange((volatile LONG*)&stats.active,0);
    rf_restore(); /* render-only frames: the slot table, the pass holds and the dt word before anything else */
    rmid_restore(); /* midstep frames: no new one; the main loop's wait site back */
    if(!park_restore()) stats.restored=0; /* a parked host draws again */
    uif_restore();  /* the UI in the extra frames: nothing new (a pass in progress ends in its own __finally) */
    rdisp_restore(); /* display transforms: nothing new; an open slot 10 call restores in its __finally */
    rradar_restore();rahead_restore();rshot_restore();rfoot_restore(); /* the radar camera, the bullets and the people on foot likewise */
    fpred_restore(); /* the own walk's prediction: nothing drawn any more */
    wsm_restore();   /* the walking view's own clock: the scene's again */
    render_rng_restore();
    camera_perturb_restore();
    camoff_restore();
    camfol_restore();
    view_restore();
    mt_restore();
    rc_restore();
    wfire_restore();
    erng_restore();
    eev_restore();
    brng_restore();
    hwp_uninstall();
    dks_uninstall();
    ptrv_uninstall();
    sbody_uninstall();
    gsw_uninstall();
    tast_uninstall();
    tboot_uninstall();
    hudw_uninstall();
    pbomb_uninstall();
    animc_uninstall();
    pcov_uninstall();
    uic_restore();
    spr_restore();
    ul_restore();
    fitw_restore();
    bw_restore();
    bdw_restore();
    hlw_restore();
    ux_restore();
    udv_restore();
    spo_restore();
    nrw_restore();
    wai_restore();
    scw_restore();
    navs_restore();
    pmath_restore();
    xrcp_restore();
    fpenv_restore();
    pdec_restore();
    pbud_restore();
    scf_restore();
    tsig_restore();
    phyc_restore();
    dring_restore();
    rwalk_restore();
    txf_restore();
    wlay_restore();
    ptf_restore();
    bpose_restore();
    nsolv_restore();
    osolv_restore();
    sw_restore();
    ll_restore();
    oc_restore();
    po_restore();
    ma_restore();
    br_restore();
    eco_restore();
    lstr_restore();
    lkey_restore();
    motion_order_restore();
    wreck_restore();
    st_restore();
    fr_restore();
    ptrace_restore();
    border_restore();
    sorder_restore();
    cplay_restore();
    animld_uninstall();
    prng_uninstall();
    noct_restore();
    nmesh_restore(); /* opens the builds first: a build waiting in a stub runs as natively */
    nos_restore();
    ReleaseSRWLockExclusive(&portable_wire_lock);
    InterlockedExchange(&world_trace_enabled,0);
    rotation_native_restore();
    origin_restore();transition_restore();
    hitn_restore(); /* the call site goes back before the claims' slot ships are released */
    pfire_restore(); /* triggers still ours are cleared */
    patk_restore(); /* the attacked-event decision back to X4's */
    fnot_restore(); /* the faction notices' questions and posts back to X4's */
    uipev_restore(); /* the construction map's UI event posts back to X4's */
    pilot_restore(); /* Before the shared request entry's observer restore. */
    request_restore();
    solver_restore();
    world_safe_position_stop();
    world_position_restore();
    world_find_restore();
    world_values_restore();
    world_action_restore();
    world_wait_restore();
    ai_wait_restore(); /* after world_wait_restore: the entry is shared */
    world_queue_restore();
    player_observer_restore();
    creation_restore();
    spawn_rng_restore(); /* the Generate entry word; the creation trace never owns it at the same time */
    registry_origin_close();
    registry_md_restore();
    world_identity_restore();
    job_rng_restore();
    script_rng_restore();
    md_timed_restore();
    boot_hold_restore();
    md_resume_restore();
    find_order_restore();
    region_rng_restore();
    gdl_restore(); /* the U::Sector slot */
    interrupt_restore();
    contact_restore();
    damage_restore();
    gravidar_restore();
    gpost_restore();
    gwide_restore();
    join_jobinit_restore();
    join_bootev_restore();join_pcf_restore();join_rprt_restore();join_rule_restore();join_fmt_restore();join_parse_restore();join_sref_restore();join_ids_restore();
    attention_restore();
    mass_restore();
    death_restore();
    spl_restore();
    mfs_restore();   /* its sites first: its owner hook sits in md media's action */
    mdv_restore();
    mdp_restore();
    scl_stop();
    scm_stop();
    mdm_restore();
    speak_timer_restore();
    cr_restore();
    bullet_cadence_restore(); /* the code site first, then the Move wrapper that counts for it */
    bullet_restore();
    shape_restore();
    velocity_restore();
    ss_restore();
    sopen_restore();
    mrng_restore();uih_restore();vev_restore();mspec_restore();hown_restore();fpcb_restore();fpcs_restore();tlook_restore();ffig_restore();laud_restore();slang_restore();
    hzc_restore(); /* before the timer whose wrapper calls it */
    seta_restore(); /* its sites, and a speed it wrote back to normal */
    pt_restore();
    wr_restore();
    iorder_restore();
    sinit_restore();
    corient_restore();
    trr_restore();
    tzl_restore(); /* before the zone order: its entries hold no state */
    tz_restore();
    dw_stop();
    nav_player_restore(); /* the player controller entry first: it counts through the cadence */
    nav_cadence_restore(); /* the code sites first, then the Move wrapper that counts for them */
    nav_restore();
    params_restore();
    weapon_restore();
    ship_restore();
    spline_restore();
    agent_restore();
    radar_restore();
    ai_restore();
    flight_restore();
    if(path_installed) {path_restored=swap_path(path_patched,path_original);if(path_restored) path_installed=0;}
    if(installed) {stats.restored=swap_word(patched_word,original_word);if(stats.restored) installed=0;}
    path_det_restore();if(path_det_budget_applied) stats.restored=0;
    pstamp_restore();ppass_restore();if(ppass_installed) stats.restored=0;
    ppar_restore();if(ppar_installed) stats.restored=0;
    travel_restore();if(travel_installed) stats.restored=0;
    tsnap_restore();if(tsnap_installed) stats.restored=0;
    ai_sched_restore();
    event_rng_stop();
    event_order_restore();if(event_order_installed) stats.restored=0;
    created_restore();if(created_installed) stats.restored=0;
    rid_restore();if(rid_installed) stats.restored=0;
    if(render_rng_installed) stats.restored=0;
    if(bullet_cadence_installed) stats.restored=0;
    if(speak_timer_installed) stats.restored=0;
    if(cr_patched) stats.restored=0;
    if(nav_cadence_installed) stats.restored=0;
    if(nav_player_installed) stats.restored=0;
    if(ss_installed) stats.restored=0;
    if(pt_installed) stats.restored=0;
    if(wr_installed) stats.restored=0;
    if(trr_installed) stats.restored=0;
    if(tz_installed) stats.restored=0;
    if(tzl_installed) stats.restored=0;
    if(gwide_armed && !gwide_restored) stats.restored=0;
    if(gshadow_installed) stats.restored=0;
    if(view_installed) stats.restored=0;
    if(st_installed || st_chain_installed) stats.restored=0;
    if(ptf_installed) stats.restored=0;
    if(bpose_installed || osolv_installed || nsolv_installed) stats.restored=0;
    if(fr_installed) stats.restored=0;
    if(rmid_installed) stats.restored=0;
    if(mt_installed) stats.restored=0;
    if(rc_installed) stats.restored=0;
    if(wfire_installed) stats.restored=0;
    if(erng_installed) stats.restored=0;
    if(eev_installed) stats.restored=0;
    if(patk_installed) stats.restored=0;
    if(brng_installed) stats.restored=0;
    if(hwp_installed) stats.restored=0;
    if(dks_installed) stats.restored=0;
    if(ptrv_installed) stats.restored=0;
    if(sbody_installed) stats.restored=0;
    if(gsw_installed) stats.restored=0;
    if(tast_installed) stats.restored=0;
    if(hudw_installed) stats.restored=0;
    if(pbomb_installed) stats.restored=0;
    if(animc_installed) stats.restored=0;
    if(animld_installed) stats.restored=0;
    if(prng_installed) stats.restored=0;
    if(pcov_installed) stats.restored=0;
    if(uic_installed) stats.restored=0;
    if(spr_installed) stats.restored=0;
    if(ul_installed) stats.restored=0;
    if(pmath_installed) stats.restored=0;
    if(xrcp_installed) stats.restored=0;
    if(fpenv_installed) stats.restored=0;
    if(pdec_installed) stats.restored=0;
    if(sw_installed) stats.restored=0;
    if(ll_installed) stats.restored=0;
    if(oc_installed) stats.restored=0;
    if(po_installed) stats.restored=0;
    if(ma_installed) stats.restored=0;
    if(br_installed) stats.restored=0;
    if(eco_installed) stats.restored=0;
    if(motion_order_installed) stats.restored=0;
    if(ptrace_installed || border_installed || sorder_installed || noct_installed || nmesh_installed || cplay_installed) stats.restored=0;
    if(registry_md_owned && !registry_md_restored) stats.restored=0;
    if(pilot_armed && !pilot_restored) stats.restored=0;
    if(pres_armed && !pres_restored) stats.restored=0;
    if(uirep_armed && !uirep_restored) stats.restored=0;
    if(uiguard_armed && !uiguard_restored) stats.restored=0;
    if(hitn_installed) stats.restored=0;
    if(script_rng_armed && !script_rng_restored) stats.restored=0;
    if((md_timed_armed && !md_timed_restored) || (boot_hold_armed && !boot_hold_restored)) stats.restored=0;
    if(md_resume_armed && !md_resume_restored) stats.restored=0;
    if(find_order_armed && !find_order_restored) stats.restored=0;
    if(region_rng_armed && !region_rng_restored) stats.restored=0;
    if(gdl_armed && !gdl_restored) stats.restored=0;
    if(spawn_rng_armed && !spawn_rng_restored) stats.restored=0;
    if(ai_wait_armed && !ai_wait_restored) stats.restored=0;
    if(speech_time_armed && npc_deadline_installed) stats.restored=0; /* interrupt_restore owns the shared deadline word */
    if(creation_owned || creation_restore_failures || creation_rng_active || creation_rng_restore_failures) stats.restored=0;
    if(!rotation_native_restored()) stats.restored=0;
    restore_dt();
    if(!portable_wire_draining && !(gd_enabled && boot_phase==3)) close_connection();
    if(transport_owned) {
        InterlockedExchange(&portable_wire_restore_complete,1);
        ReleaseSRWLockExclusive(&portable_wire_restore_lock);
    }
}
static void gate_original_once(tick_fn original,void *frame,unsigned char loading) {
    rmid_draw_due(1);   /* this FrameTick flips the lists: a midstep picture still waiting for its due time is drawn first */
    sclock_frame();   /* lockstep_speech_clock.h: the unpaused clock's start, right before tick 1's frame */
    if(gd_enabled && boot_phase==3) {gd_original(original,frame,loading);return;}
    int counted=portable_native_configured && boot_phase==3,claimed=0;
    if(counted && portable_wire_enabled) {
        /* Order the continuation claim against cancellation, without holding a
         * lock across original: its Lua callbacks may synchronously stop us.
         * A later stop may overlap an already claimed original. An earlier
         * stop must finish its restoration attempt before we continue. */
        AcquireSRWLockExclusive(&portable_wire_lock);
        if(stats.active && !portable_wire_finish_started) {
            InterlockedIncrement64(&portable_native_calls);claimed=1;
        }
        ReleaseSRWLockExclusive(&portable_wire_lock);
        if(!claimed) {
            AcquireSRWLockShared(&portable_wire_restore_lock);
            if(!InterlockedCompareExchange(&portable_wire_restore_complete,0,0)) {
                portable_wire_stage="restoration_not_published";InterlockedIncrement64(&portable_native_failures);
            }
            ReleaseSRWLockShared(&portable_wire_restore_lock);
        }
    }
    if(counted && !claimed) InterlockedIncrement64(&portable_native_calls);
    swatch_mark(SWATCH_FRAME,loading);   /* lockstep_step_watch.h: X4's frame has the main thread */
    original(frame,loading);
    swatch_mark(SWATCH_GATE,loading);
    if(counted) InterlockedIncrement64(&portable_native_returns);
}
/* Ordering experiment: the worker still computes its own movement, and the
 * original late join still applies queued orders and swaps state buffers. Wait
 * for the pass before universe/AI updates can race its reads; replace exactly
 * the one completion token we consumed for the original join to consume later. */
static uint64_t path_boot_passes[3]; /* pathing passes released natively in boot phases 0-2 (loading frames) */
static BOOL WINAPI path_release(HANDLE semaphore,LONG count,LPLONG previous) {
    /* Worker layout (lockstep_worker_layout.h): before the first pass after the arm, while the pathing thread waits for
     * this wake; a refusal stops the first admitted step below. */
    if(InterlockedCompareExchange(&wlay_pending,0,0)) wlay_apply(*(unsigned char**)(X4P(0x6cf21c8)));
    if(boot_mode && boot_phase<3) {++path_boot_passes[boot_phase>=0 && boot_phase<3?boot_phase:0];return ReleaseSemaphore(semaphore,count,previous);}
    if(boot_mode) accept_ui();
    /* A render-only frame (lockstep_render_frames.h): no pass and none of the step's work. */
    if(InterlockedCompareExchange(&rf_frame_open,0,0)) return rf_path_release(semaphore,count,previous);
    unsigned char *manager=*(unsigned char**)(X4P(0x6cf21c8));
    int valid=stats.active && GetCurrentThreadId()==ui_thread && manager &&
        count==1 && previous==NULL && semaphore==*(HANDLE*)(manager+0x18) &&
        *(int*)(manager+0x84)==2 && manager[0x88]==0;
    LARGE_INTEGER join_entered={0},join_released={0},join_joined={0},join_left={0};   /* travel_join_timing (measurement) */
    LARGE_INTEGER pre_at[TRAVEL_PRE_PARTS+1];memset(pre_at,0,sizeof(pre_at));   /* travel_pre_timing: where the pre-release work goes */
    if(valid) {gate_sim_begin();join_entered=gate_sim_started;pre_at[0]=join_entered;rf_tls_step();}
    if(valid && wlay_armed && !wlay_check()) {finish(WLAY_STOP_REASON);return ReleaseSemaphore(semaphore,count,previous);}
    if(valid && !snapshot_prepare()) {
        InterlockedIncrement64(&snapshot_failures);finish(74);
        return ReleaseSemaphore(semaphore,count,previous);
    }
    if(valid && !world_trace_boundary(WT_PATH_BEFORE)) {
        InterlockedIncrement64(&world_trace_early_failures);finish(74);
        return ReleaseSemaphore(semaphore,count,previous);
    }
    QueryPerformanceCounter(&pre_at[1]);
    if(valid && ai_sched_armed && !ai_sched_frame()) {
        InterlockedIncrement64(&ai_sched_failures);finish(84);
        return ReleaseSemaphore(semaphore,count,previous);
    }
    QueryPerformanceCounter(&pre_at[2]);
    gravidar_publish_fn publish=(ai_sched_mask&AI_SCHED_ORDER)?ai_sched_publish:(gravidar_publish_fn)(X4P(GRAVIDAR_PUBLISH));
    if(gwide_mode==GWIDE_MODE_SORT) {gwide_inner=publish;publish=gwide_publish;} /* census-zone: zone groups in portable order for the pass */
    /* native_gate_gravidar_overlap (lockstep_gravidar.h): 'early' publishes here, 'pass' right before the pathing release; the
     * pass joined after the pathing join either way. */
    if(valid && gravidar_pending && !gravidar_join(*(void**)(X4P(0x6cf1650)),STEP_WAIT_MS(1000))) {InterlockedIncrement64(&gravidar_failures);finish(62);}
    const LONG grav_mode=valid && gravidar_installed?InterlockedCompareExchange(&gravidar_overlap,0,0):GRAVIDAR_OVERLAP_OFF;
    const int grav_overlap=grav_mode!=GRAVIDAR_OVERLAP_OFF;
    if(valid && gravidar_installed && !GRAVIDAR_OVERLAP_AT_PASS(grav_mode) && !(grav_overlap?gravidar_kick(publish,*(void**)(X4P(0x6cf1650)),STEP_WAIT_MS(1000)):
        gravidar_frame(publish,*(void**)(X4P(0x6cf1650)),STEP_WAIT_MS(1000)))) {InterlockedIncrement64(&gravidar_failures);finish(62);}
    QueryPerformanceCounter(&pre_at[3]);
    /* The pass is joined: put the Gravidar zone groups, then the sector list, back into address order. */
    if(!grav_overlap && valid && stats.active && gwide_permuted && !gwide_settle()) finish(GWIDE_STOP_REASON);
    if(!grav_overlap && valid && stats.active && ai_sched_armed && !ai_sched_settle()) {InterlockedIncrement64(&ai_sched_failures);finish(84);}
    QueryPerformanceCounter(&pre_at[4]);
    if(valid && (path_det_mask&PATH_DET_BUDGET_BIT) && !path_det_budget_frame(manager)) {
        InterlockedIncrement64(&path_det_failures);finish(79);
        return ReleaseSemaphore(semaphore,count,previous);
    }
    if(valid && InterlockedCompareExchange(&tsnap_active,0,0) && !tsnap_before_release(manager)) {
        InterlockedIncrement64(&tsnap_failures);finish(89);
        return ReleaseSemaphore(semaphore,count,previous);
    }
    if(valid && stats.active && pilot_armed && !pilot_before_release()) {
        InterlockedIncrement64(&pilot_failures);finish(pilot_stop_reason());
        return ReleaseSemaphore(semaphore,count,previous);
    }
    /* Pilot firing: this tick's triggers, after the pilot frame table, before slot 3. */
    if(valid && stats.active && pfire_armed && !pfire_before_release()) {
        InterlockedIncrement64(&pfire_failures);finish(PFIRE_STOP_REASON);
        return ReleaseSemaphore(semaphore,count,previous);
    }
    /* Cutscene ready on the game clock (lockstep_cutscene_ready.h): the active list after the last frame. */
    if(valid && stats.active && cr_armed && !cr_before_release()) {finish(CR_STOP_REASON);return ReleaseSemaphore(semaphore,count,previous);}
    /* Virtual players (observe): the canonical player block after the previous frame, before the pass;
     * the step 3 spike ('construct') builds its second player here and stops the gate on any doubt. */
    if(valid && stats.active && vpl_armed && !vpl_pass(stats.issued)) {finish(VPS_STOP_REASON);return ReleaseSemaphore(semaphore,count,previous);}
    if(valid && stats.active) co_before_release();
    QueryPerformanceCounter(&pre_at[5]);
    /* Tempzone order: RunPass's slot clear, then the slot parked for the pass. */
    if(valid && stats.active && !tz_before_release()) {
        InterlockedIncrement64(&tz_failures);finish(TZ_STOP_REASON);
        return ReleaseSemaphore(semaphore,count,previous);
    }
    QueryPerformanceCounter(&pre_at[6]);
    /* SPLINE_PHASE (lockstep_spline_calc_watch.h): the routes requested since the last join, before the pass. */
    /* native_gate_gravidar_first (lockstep_gravidar.h): the publish of the next block, before this drain. */
    const int grav_first=InterlockedCompareExchange(&gravidar_first,0,0) && GRAVIDAR_OVERLAP_AT_PASS(grav_mode);
    if(valid && stats.active && grav_first && !gravidar_pass_kick(grav_mode,publish,*(void**)(X4P(0x6cf1650)),STEP_WAIT_MS(1000))) {
        InterlockedIncrement64(&gravidar_failures);finish(62);
    }
    if(valid && stats.active && !scw_phase_drain(0)) {gravidar_hold_end();finish(SCW_STOP_REASON);return ReleaseSemaphore(semaphore,count,previous);}
    /* native_gate_gravidar_overlap = 'pass': the Gravidar publish after every pre-release module and the route drain, so its
     * pass runs beside the pathing pass alone (joined after the pathing join below). */
    if(valid && stats.active && !grav_first && GRAVIDAR_OVERLAP_AT_PASS(grav_mode) && !gravidar_pass_kick(grav_mode,publish,*(void**)(X4P(0x6cf1650)),STEP_WAIT_MS(1000))) {
        InterlockedIncrement64(&gravidar_failures);finish(62);
    }
    pstamp_before_release();   /* lockstep_path_stamp.h */
    if(valid && (path_options&1)) InterlockedExchange(&path_pass_open,1);
    QueryPerformanceCounter(&join_released);pre_at[TRAVEL_PRE_PARTS]=join_released;
    BOOL result=ReleaseSemaphore(semaphore,count,previous);
    if(!valid||!result) {gravidar_hold_end();InterlockedExchange(&path_pass_open,0);finish(22);return result;}
    if(path_options&2) {
        void **slots=*(void***)((unsigned char*)NtCurrentTeb()+0x58);
        if(!slots||!slots[0]) {gravidar_hold_end();finish(25);return result;}
        /* Test-only, deterministic MoveWorker stream per admitted frame. This
         * does not seed pathing/region/traffic threads or persistent object RNG. */
        uint64_t seed=lockstep_seed(0x4e41544956454741ULL,stats.issued,0,0,0,0);
        *(uint64_t*)((unsigned char*)slots[0]+0x318)=seed;++rng_seeds;
        dw_frame_begin((uint64_t*)((unsigned char*)slots[0]+0x318));
    }
    if(!(path_options&1)) {gravidar_hold_end();return result;}
    HANDLE done=*(HANDLE*)(manager+0x10);
    DWORD waited=pstamp_wait(manager,X4P(PATH_DET_NAV_VTABLE),done,STEP_WAIT_MS(5000));   /* the stamps' list is made in the wait */
    QueryPerformanceCounter(&join_joined);
    gravidar_hold_end();   /* 'after' (lockstep_gravidar.h): the Gravidar pass starts now */
    if(waited!=WAIT_OBJECT_0) {finish(23);return result;}
    LONG prior=-1;
    if(!ReleaseSemaphore(done,1,&prior)||prior!=0) {finish(24);return result;}
    ++path_joins;InterlockedExchange(&path_pass_open,0);
    if((path_det_mask&PATH_DET_REFRESH_BIT) && stats.active) pstamp_joined(manager,X4P(PATH_DET_NAV_VTABLE));   /* the plain stamps, beside the radar pass */
    /* The overlapped Gravidar pass (lockstep_gravidar.h), before anything else of the frame: then its settles. */
    if(gravidar_pending || (grav_mode==GRAVIDAR_OVERLAP_BEFORE && stats.active)) {
        if(!gravidar_join(*(void**)(X4P(0x6cf1650)),STEP_WAIT_MS(1000))) {InterlockedIncrement64(&gravidar_failures);finish(62);}
        if(stats.active && gwide_permuted && !gwide_settle()) finish(GWIDE_STOP_REASON);
        if(stats.active && ai_sched_armed && !ai_sched_settle()) {InterlockedIncrement64(&ai_sched_failures);finish(84);}
        QueryPerformanceCounter(&join_joined);
    }
    LARGE_INTEGER post_at[TRAVEL_POST_PARTS+1];post_at[0]=join_joined;   /* travel_post_timing: where the post work goes */
    /* Before anything flushes events: wait for late batch command-list splices. */
    if(InterlockedCompareExchange(&tsnap_active,0,0) && stats.active && !tsnap_after_join(manager)) {
        InterlockedIncrement64(&tsnap_failures);finish(89);
    }
    QueryPerformanceCounter(&post_at[1]);
    if(!world_trace_boundary(WT_PATH_AFTER)) {InterlockedIncrement64(&world_trace_early_failures);finish(74);}
    QueryPerformanceCounter(&post_at[2]);
    /* Late splices drained: the parked slot back and at most one tempzone grant, before the stamping. */
    if(stats.active && !tz_after_join()) {InterlockedIncrement64(&tz_failures);finish(TZ_STOP_REASON);}
    QueryPerformanceCounter(&post_at[3]);
    /* The pass is joined; its batch lists stay unchanged until the next release. */
    if((path_det_mask&PATH_DET_REFRESH_BIT) && stats.active && !pstamp_frame(manager)) {
        InterlockedIncrement64(&path_det_failures);finish(79);
    }
    QueryPerformanceCounter(&post_at[4]);
    /* After the stamping: its refreshes post transition and waypoint events too. */
    if(stats.active) co_after_join(InterlockedCompareExchange(&tsnap_active,0,0)!=0);
    QueryPerformanceCounter(&post_at[5]);
    /* SPLINE_PHASE: the routes the pass's spline updates requested, while nothing else moves the world. */
    if(stats.active && !scw_phase_drain(1)) finish(SCW_STOP_REASON);
    QueryPerformanceCounter(&join_left);post_at[TRAVEL_POST_PARTS]=join_left;travel_post_timing(post_at);
    travel_join_timing((uint64_t)join_entered.QuadPart,(uint64_t)join_released.QuadPart,(uint64_t)join_joined.QuadPart,(uint64_t)join_left.QuadPart);
    travel_pre_timing(pre_at);
    /* A midstep frame (lockstep_render_midstep.h, default off): after the join, before slot 3, nothing else running. */
    rmid_after_join();
    uif_step_note();   /* lockstep_ui_frames.h: slot 3 (the step's own map update) starts now */
    return result;
}
/* The window goes (the gate's waits stop with reason 6, and X4 takes the close as ever): X4's own quit (WM_QUIT), a
 * WM_CLOSE posted to it, or a close the player asked for that waits in the queue because the gate holds the main thread
 * (a peer it waits for, a stall; 4 Dec: a player closed the window while the game waited for a dropped peer, and it
 * went only after the relay's drop): the taskbar's Close window (WM_SYSCOMMAND SC_CLOSE), a click on the close
 * button (its WM_NCLBUTTONDOWN and WM_NCLBUTTONUP both on HTCLOSE) or Alt+F4 (the first queued WM_SYSKEYDOWN or
 * WM_SYSKEYUP is VK_F4 with Alt down; X4's window procedure leaves both to DefWindowProc, which closes). Peeked
 * only, never removed: X4's main loop gets every one of them. */
static int closed_window(void) {
    MSG m;
    if(PeekMessageW(&m,NULL,WM_QUIT,WM_QUIT,PM_NOREMOVE) || PeekMessageW(&m,NULL,WM_CLOSE,WM_CLOSE,PM_NOREMOVE)) return 1;
    if(PeekMessageW(&m,NULL,WM_SYSCOMMAND,WM_SYSCOMMAND,PM_NOREMOVE) && (m.wParam&0xfff0u)==SC_CLOSE) return 1;
    if(PeekMessageW(&m,NULL,WM_NCLBUTTONUP,WM_NCLBUTTONUP,PM_NOREMOVE) && m.wParam==HTCLOSE &&
       PeekMessageW(&m,NULL,WM_NCLBUTTONDOWN,WM_NCLBUTTONDOWN,PM_NOREMOVE) && m.wParam==HTCLOSE) return 1;
    for(UINT key=WM_SYSKEYDOWN;key<=WM_SYSKEYUP;key++)
        if(PeekMessageW(&m,NULL,key,key,PM_NOREMOVE) && m.wParam==VK_F4 && (m.lParam&(1<<29))) return 1;
    return 0;
}
#include "lockstep_gate_timing.h"
#include "lockstep_wire_crypto_gate.h"
#define LOOKAHEAD_WITH_PILOT 1   /* protocol 4 drops reach the pilot modules (pilot_drop_note) */
#include "lockstep_lookahead.h"
#include "lockstep_render_frames.h"
#include "lockstep_walk_smooth_clock.h"  /* the walking view's eye clock, pure (lockstep_walk_smooth.h) */
#include "lockstep_render_display.h"
#include "lockstep_render_radar.h"
#include "lockstep_render_radar_bars.h"   /* the radar's bars drawn with the drawn radar camera (native_gate_render_radar_bars) */
#include "lockstep_render_ahead.h"   /* the ships around the own one drawn ahead as it is (native_gate_render_ahead) */
#include "lockstep_render_shots.h"
#include "lockstep_render_foot.h"
#include "lockstep_foot_predict.h"  /* the own walk answers its keys and the mouse at once (native_gate_foot_predict) */
#include "lockstep_walk_smooth.h"   /* the walking view drawn evenly (native_gate_walk_smooth) */
#include "lockstep_render_midstep.h"
#include "lockstep_render_smooth.h"   /* what moves on screen frame by frame (native_gate_render_smooth_watch, a diagnostic) */
#include "lockstep_ui_frames.h"     /* the map and the fullscreen menus in every drawn frame (native_gate_ui_frames) */
/* The dynamic step rate switched (lockstep_tick_rate.h trate_step, main thread, before the step's FrameTick): the
 * presentation's step-based state to the new step. The display clock's means (step period, units of the pass stride's
 * phases) scale by the ratio of the periods, so the render-only frames' offsets keep their place in the step; the
 * own-ship and pilot prediction models take the new step's size. Nothing of the simulation: dt and the rate are
 * already the new ones on every client. */
static void gate_rate_switched(unsigned from,unsigned to) {
    if(!from || !to) return;
    for(int i=0;i<3;i++) {
        volatile LONG64 *v=i==0?&rmid_period:i==1?&rmid_unit:&rmid_unit_gap;
        const int64_t was=InterlockedCompareExchange64(v,0,0);
        if(was>0) InterlockedExchange64(v,was*(int64_t)from/(int64_t)to);
    }
    for(unsigned i=0;i<RMID_PHASES;i++) {rmid_period_ph[i]=rmid_period_ph[i]*(int64_t)from/(int64_t)to;rmid_unit_ph[i]=rmid_unit_ph[i]*(int64_t)from/(int64_t)to;}
    {const int64_t cur=InterlockedCompareExchange64(&rmid_period_cur,0,0);if(cur>0) InterlockedExchange64(&rmid_period_cur,cur*(int64_t)from/(int64_t)to);}
    opred_rate_switched(from,to);predict_rate_switched(from,to);
}
/* The dynamic step rate's load: what one more drawn frame takes here (us): the larger of a render-only frame's time with the
 * planner's margin and a midstep's, measured; 0 on a client that draws none. */
static uint64_t gate_rate_frame_us(void) {
    if(!rf_fps || park_armed || !InterlockedCompareExchange(&rf_ready_flag,0,0)) return 0;
    const uint64_t gap=rf_frames && rf_estimate>0?rf_us(rf_estimate)+RF_MARGIN_US:0,mid=rmid_estimate>0?rf_us(rmid_estimate):0;
    return gap>mid?gap:mid?mid:RMID_COST_US;
}
#include "lockstep_map_watch.h"      /* diagnostic: the map and the player camera, one row a step (native_gate_map_watch) */
/* An admitted step from the permit on: the pace hold, FrameTick with dt = 1/hz, the timing. */
static void gate_step(tick_fn original,void *frame,unsigned char loading,LARGE_INTEGER ft_begin) {
    LARGE_INTEGER ft_permit,ft_end;
    QueryPerformanceCounter(&ft_permit);
    ft_wait=ft_us(ft_begin,ft_permit);
    /* native_gate_tick_hz: real time, after the report left. A hot joiner before its handover replays the session's past: it
     * holds nothing, so it closes the gap as fast as its PC steps (paced, it could never gain on the session, and the handover
     * paused everyone for as long as its load took: 70 s in hjs4). The pace starts anew at its handover. */
    if(stats.active) {if(join_catching_up()) gate_pace.origin=0; else gate_pace_wait();}
    /* The dynamic step rate (lockstep_tick_rate.h): an entry for this step switches dt, the rate and the pace schedule now,
     * after the hold of the old rate's last step and before anything of this step reads the rate. */
    if(stats.active && trate_armed) {
        LARGE_INTEGER f;QueryPerformanceFrequency(&f);
        unsigned reason=trate_step(stats.issued,f.QuadPart);
        if(reason) {finish(reason);gate_original_once(original,frame,loading);return;}
        trate_count();
        if(trate_test_due(stats.issued)) {   /* test load (native_gate_tick_test_load): busy time on the main thread */
            LARGE_INTEGER a,b;QueryPerformanceCounter(&a);
            do {YieldProcessor();QueryPerformanceCounter(&b);} while((b.QuadPart-a.QuadPart)*1000<(int64_t)trate_test_ms*f.QuadPart);
            ++trate_test_steps;
        }
    }
    QueryPerformanceCounter(&ft_permit);
    itime_start();   /* lockstep_input_times.h */
    if(rf_fps) rf_last_start=ft_permit.QuadPart;
    rmid_step_begin(ft_permit.QuadPart);
    if(stats.active && trate_armed && !join_catching_up()) {
        LARGE_INTEGER f;QueryPerformanceFrequency(&f);
        trate_load_note(ft_permit.QuadPart,f.QuadPart,gate_pace_us+ft_wait+rmid_last_mid_us);
        char load[176];int n=trate_load_report(load,sizeof(load),ft_permit.QuadPart,f.QuadPart,secret,stats.slot,stats.issued,gate_rate_frame_us());
        if(n>0) gate_wire_send(load,(size_t)n);
    }
    gsw_tick();   /* lockstep_gate_sweep.h: crossings no step touched, handed to X4 at the step's start */
    InterlockedExchange64(&scw_frame_qpc,ft_permit.QuadPart);InterlockedExchange(&scw_frame_open,1);   /* lockstep_spline_calc_watch.h */
    if(stats.active) seta_step(stats.issued);   /* the speed of this step, before its FrameTick (lockstep_seta.h) */
    if(stats.active) park_step(stats.issued,rf_fps || rmid_armed);   /* a parked host: this step's picture or none (lockstep_parked.h) */
    gate_original_once(original,frame,loading);
    rmid_present_mark(RMID_PRESENT_STEP);
    InterlockedExchange(&scw_frame_open,0);
    QueryPerformanceCounter(&ft_end);
    ft_frame=ft_us(ft_permit,ft_end);ft_sum_wait+=ft_wait;ft_sum_frame+=ft_frame;
    ++ft_frames;ft_last_end=(uint64_t)ft_end.QuadPart;
}
/* Protocol 5 (opt-in): the relay chooses the window; the plan's pilot delay is adopted before tick 1. */
#define ADAPT_WITH_PILOT 1
#include "lockstep_adaptive.h"
#include "lockstep_join.h"   /* hot join: join save, side table and gate state (native_gate_join, default off) */
#include "lockstep_load_steer.h"   /* the steering behaviours a save builds draw alike on every PC (native_gate_load_steer) */
#include "lockstep_load_keys.h"   /* every object a save loads draws from a word keyed for it (native_gate_load_keys) */
#include "lockstep_periodic_save.h"   /* every client saves at the same tick boundaries (native_gate_save_every) */
#include "lockstep_research_owner.h"   /* research per faction: each slot's list, a finished module credits its owner */
#include "lockstep_join_passes.h"   /* hot join: the joiner's pass of T at its admission (native_gate_join_passes_admit) */
#include "lockstep_join_specdrop.h"   /* hot join: the load's one-shot view cache specifications (native_gate_join_specdrop) */
#include "lockstep_join_pctl.h"   /* hot join: X4's own PlayerController's values at T (native_gate_join_pctl) */
/* lockstep_pilot_inputs.h: a joiner before its handover (no handover yet, or this tick before it). */
static int join_catching_up(void) {return join_rx.based && (join_rx.handover==UINT64_MAX || stats.issued<join_rx.handover);}
/* lockstep_pilot_join.h: the IDs the last join_ids_replay handed out (lockstep_join_ids.h), for its failure row. */
static uint64_t pjoin_replay_got(unsigned i) {return i<JOIN_IDS_REPLAY_MAX?join_ids_replay_got[i]:0;}
/* lockstep_pilot_join.h: on a joiner, the value of a line "name=value" of its package's LUA section (the probe's providers),
 * NUL-terminated into out; 0 when there is none or it does not fit. */
__attribute__((unused)) static int join_package_line(const char *name,char *out,size_t capacity) {
    const size_t len=strlen(name);
    if(!join_rx.based || !join_rx.t.lua || !len || !capacity) return 0;
    const char *p=join_rx.t.lua,*end=join_rx.t.lua+join_rx.t.lua_len;
    while(p<end) {
        const char *eol=memchr(p,'\n',(size_t)(end-p));if(!eol) eol=end;
        if((size_t)(eol-p)>len && !memcmp(p,name,len) && p[len]=='=') {
            const size_t n=(size_t)(eol-p)-len-1;
            if(n+1>capacity) return 0;
            memcpy(out,p+len+1,n);out[n]=0;return 1;
        }
        p=eol+1;
    }
    return 0;
}
static void gate_tick_body(void *frame,unsigned char loading) {
    tick_fn original=(tick_fn)(X4P(TICK_RVA));
    if(!stats.active) {gate_original_once(original,frame,loading);return;}
    if(leave_due()) {finish(LEAVE_STOP_REASON);gate_original_once(original,frame,loading);return;}   /* X4 ends the game: before anything touches its world */
    LARGE_INTEGER ft_entry,ft_mark;QueryPerformanceCounter(&ft_entry);
    chome_tick();   /* lockstep_cpu_home.h */
    /* Measurement only (gate.check_stride, native_gate_overhead_off): the modules' per-tick checks on every Nth tick. */
    const int checks_due=gate_check_stride==1 || (gate_check_stride && stats.issued%gate_check_stride==0);
    ++gate_check_calls;
    if(checks_due) {
    if(radar_installed && radar_failures) {finish(60);gate_original_once(original,frame,loading);return;}
    if(gravidar_installed && gravidar_failures) {finish(62);gate_original_once(original,frame,loading);return;}
    if(gravidar_key_failures || gravidar_time_failures) {finish(83);gate_original_once(original,frame,loading);return;}
    if((interrupt_installed || interrupt_event_installed) && interrupt_failures) {finish(68);gate_original_once(original,frame,loading);return;}
    if(job_rng_installed && job_rng_failures) {finish(81);gate_original_once(original,frame,loading);return;}
    if(script_rng_armed && script_rng_failures) {finish(82);gate_original_once(original,frame,loading);return;}
    if((md_timed_armed && md_timed_failures) || (boot_hold_armed && boot_hold_failures)) {finish(86);gate_original_once(original,frame,loading);return;}
    if(md_resume_armed && md_resume_failures) {finish(87);gate_original_once(original,frame,loading);return;}
    if(find_order_armed && find_order_failures) {finish(92);gate_original_once(original,frame,loading);return;}
    if(region_rng_armed && region_rng_failures) {finish(93);gate_original_once(original,frame,loading);return;}
    if(gdl_armed && gdl_failures) {finish(GDL_STOP_REASON);gate_original_once(original,frame,loading);return;}
    if(spawn_rng_armed && spawn_rng_failures) {finish(SPAWN_RNG_STOP_REASON);gate_original_once(original,frame,loading);return;}
    if(ai_wait_armed && ai_wait_failures) {finish(88);gate_original_once(original,frame,loading);return;}
    if(speech_time_armed && speech_time_failures) {finish(SPEECH_TIME_STOP_REASON);gate_original_once(original,frame,loading);return;}
    if(damage_installed && damage_failures) {finish(66);gate_original_once(original,frame,loading);return;}
    if(contact_installed && contact_failures) {finish(70);gate_original_once(original,frame,loading);return;}
    if(ai_seeded && ai_failures) {finish(30);gate_original_once(original,frame,loading);return;}
    if(agent_seeded && agent_failures) {finish(32);gate_original_once(original,frame,loading);return;}
    if(ship_seeded && ship_failures) {finish(34);gate_original_once(original,frame,loading);return;}
    if(weapon_seeded && weapon_failures) {finish(38);gate_original_once(original,frame,loading);return;}
    if(params_installed && params_trace_failures) {finish(40);gate_original_once(original,frame,loading);return;}
    if(nav_installed && nav_failures) {finish(42);gate_original_once(original,frame,loading);return;}
    if(velocity_installed && velocity_failures) {finish(44);gate_original_once(original,frame,loading);return;}
    if(shape_installed && shape_failures) {finish(46);gate_original_once(original,frame,loading);return;}
    if(bullet_installed && bullet_failures) {finish(48);gate_original_once(original,frame,loading);return;}
    if(death_installed && death_failures) {finish(50);gate_original_once(original,frame,loading);return;}
    if(mass_installed && mass_failures) {finish(52);gate_original_once(original,frame,loading);return;}
    if(attention_installed && attention_failures) {finish(54);gate_original_once(original,frame,loading);return;}
    if(flight_installed && flight_failures) {finish(55);gate_original_once(original,frame,loading);return;}
    if(spline_installed && spline_failures) {finish(58);gate_original_once(original,frame,loading);return;}
    if(path_det_mask && path_det_failures) {finish(79);gate_original_once(original,frame,loading);return;}
    if(travel_installed && travel_failures) {finish(85);gate_original_once(original,frame,loading);return;}
    if(ppar_installed && !ppar_check()) {finish(PPAR_STOP_REASON);gate_original_once(original,frame,loading);return;}
    if(tsnap_installed && tsnap_failures) {finish(89);gate_original_once(original,frame,loading);return;}
    if(pilot_armed && pilot_failures) {
        if(!pslot_stop_deferred()) finish(pilot_stop_reason());
        gate_original_once(original,frame,loading);return;
    }
    if(event_order_armed && event_order_failures) {finish(80);gate_original_once(original,frame,loading);return;}
    if(ai_sched_armed && ai_sched_failures) {finish(84);gate_original_once(original,frame,loading);return;}
    if(render_rng_installed && !render_rng_check()) {finish(90);gate_original_once(original,frame,loading);return;}
    if(bullet_cadence_installed && !bullet_cadence_check()) {finish(94);gate_original_once(original,frame,loading);return;}
    if(speak_timer_installed && !speak_timer_check()) {finish(SPEAK_TIMER_STOP);gate_original_once(original,frame,loading);return;}
    if(sclock_armed && !sclock_tick()) {finish(SCLOCK_STOP);gate_original_once(original,frame,loading);return;}
    if(nav_cadence_installed && !nav_cadence_check()) {finish(95);gate_original_once(original,frame,loading);return;}
    if(nav_player_installed && !nav_player_check()) {finish(95);gate_original_once(original,frame,loading);return;}
    if(co_armed && !co_check()) {finish(CO_STOP_REASON);gate_original_once(original,frame,loading);return;}
    if(ss_installed && !ss_check()) {finish(SS_STOP_REASON);gate_original_once(original,frame,loading);return;}
    if((dw_armed || dw_frame_armed) && !dw_check()) {finish(DW_STOP_REASON);gate_original_once(original,frame,loading);return;}
    if(pt_installed && !pt_check()) {finish(PT_STOP_REASON);gate_original_once(original,frame,loading);return;}
    if(hzc_installed && !hzc_check()) {finish(HZC_STOP_REASON);gate_original_once(original,frame,loading);return;}
    if(seta_armed && !seta_check()) {finish(SETA_STOP_REASON);gate_original_once(original,frame,loading);return;}
    if(park_armed && !park_check()) {finish(PARK_STOP_REASON);gate_original_once(original,frame,loading);return;}
    if(wr_installed && !wr_check()) {finish(WR_STOP_REASON);gate_original_once(original,frame,loading);return;}
    if(iorder_installed && !iorder_check()) {finish(IORDER_STOP_REASON);gate_original_once(original,frame,loading);return;}
    if(sinit_armed && !sinit_check()) {finish(SINIT_STOP_REASON);gate_original_once(original,frame,loading);return;}
    if(mspec_installed && !mspec_intact()) {finish(MSPEC_STOP_REASON);gate_original_once(original,frame,loading);return;}
    if(laud_installed && !laud_check()) {finish(LAUD_STOP_REASON);gate_original_once(original,frame,loading);return;}
    laud_frame();   /* this client's own slot 2..N: its space music when it changed (lockstep_local_audio.h) */
    if(fpcb_installed && !fpcb_intact()) {finish(FPCB_STOP_REASON);gate_original_once(original,frame,loading);return;}
    if(fpcs_installed && !fpcs_intact()) {finish(FPCS_STOP_REASON);gate_original_once(original,frame,loading);return;}
    if(tlook_installed && !tlook_intact()) {finish(TLOOK_STOP_REASON);gate_original_once(original,frame,loading);return;}
    if(hown_installed && !hown_intact()) {finish(HOWN_STOP_REASON);gate_original_once(original,frame,loading);return;}
    if(hown_installed && GetCurrentThreadId()==ui_thread) hown_sweep();   /* another slot's head off this client's camera (lockstep_head_own.h) */
    if(hown_installed && GetCurrentThreadId()==ui_thread) hown_judge_refresh();   /* whose Move judges this client's camera (the judge) */
    if(corient_installed && !corient_check()) {finish(CORIENT_STOP_REASON);gate_original_once(original,frame,loading);return;}
    if(psnd_installed() && !psnd_check()) {finish(PSND_STOP_REASON);gate_original_once(original,frame,loading);return;}
    if(psctx_armed_any() && !psctx_check()) {finish(PSCTX_STOP_REASON);gate_original_once(original,frame,loading);return;}
    if(ptran_installed && !ptran_check()) {finish(PTRAN_STOP_REASON);gate_original_once(original,frame,loading);return;}
    if(trr_installed && !trr_check()) {finish(TRR_STOP_REASON);gate_original_once(original,frame,loading);return;}
    if(tz_installed && (check_turn(CHECK_TURN_TZ) || tz_failures) && !tz_check()) {finish(TZ_STOP_REASON);gate_original_once(original,frame,loading);return;}
    if(gwide_active && !gwide_check()) {finish(GWIDE_STOP_REASON);gate_original_once(original,frame,loading);return;}
    if(view_installed && (check_turn(CHECK_TURN_VIEW) || view_failures) && !view_check()) {finish(97);gate_original_once(original,frame,loading);return;}
    if(hyb_armed && !hyb_check()) {finish(HYB_STOP_REASON);gate_original_once(original,frame,loading);return;}
    if(camoff_applied && !camoff_check()) {finish(98);gate_original_once(original,frame,loading);return;}
    if(camfol_applied && !camfol_check()) {finish(CAMFOL_STOP_REASON);gate_original_once(original,frame,loading);return;}
    if(mt_installed && (check_turn(CHECK_TURN_MT) || mt_failures) && !mt_check()) {finish(MT_STOP_REASON);gate_original_once(original,frame,loading);return;}
    if(rc_installed && (check_turn(CHECK_TURN_RC) || rc_failures) && !rc_check()) {finish(rc_stop_reason());gate_original_once(original,frame,loading);return;}
    if(wfire_installed && !wfire_check()) {finish(WFIRE_STOP_REASON);gate_original_once(original,frame,loading);return;}
    if(erng_installed && !erng_check()) {finish(ERNG_STOP_REASON);gate_original_once(original,frame,loading);return;}
    if(brng_installed && !brng_check()) {finish(BRNG_STOP_REASON);gate_original_once(original,frame,loading);return;}
    if(hwp_installed && !hwp_check()) {finish(HWP_STOP_REASON);gate_original_once(original,frame,loading);return;}
    if(dks_installed && !dks_check()) {finish(DKS_STOP_REASON);gate_original_once(original,frame,loading);return;}
    if(ptrv_installed && !ptrv_check()) {finish(PTRV_STOP_REASON);gate_original_once(original,frame,loading);return;}
    if(sbody_installed && !sbody_check()) {finish(SBODY_STOP_REASON);gate_original_once(original,frame,loading);return;}
    if(gsw_installed && !gsw_check()) {finish(GSW_STOP_REASON);gate_original_once(original,frame,loading);return;}
    if(tast_installed && !tast_check()) {finish(TAST_STOP_REASON);gate_original_once(original,frame,loading);return;}
    if(tboot_installed && !tboot_check()) {finish(TBOOT_STOP_REASON);gate_original_once(original,frame,loading);return;}
    if(hudw_installed && !hudw_check()) {finish(HUDW_STOP_REASON);gate_original_once(original,frame,loading);return;}
    if(pbomb_installed && !pbomb_check()) {finish(PBOMB_STOP_REASON);gate_original_once(original,frame,loading);return;}
    if(animc_installed && !animc_check()) {finish(ANIMC_STOP_REASON);gate_original_once(original,frame,loading);return;}
    if(pcov_installed && !pcov_check()) {finish(PCOV_STOP_REASON);gate_original_once(original,frame,loading);return;}
    if(uic_installed && !uic_check()) {finish(UIC_STOP_REASON);gate_original_once(original,frame,loading);return;}
    if(spr_installed && !spr_check()) {finish(SPR_STOP_REASON);gate_original_once(original,frame,loading);return;}
    if(ul_installed && !ul_check()) {finish(UL_STOP_REASON);gate_original_once(original,frame,loading);return;}
    if(ux_installed && !ux_check()) {finish(UX_STOP_REASON);gate_original_once(original,frame,loading);return;}
    if(udv_installed && !udv_check()) {finish(UDV_STOP_REASON);gate_original_once(original,frame,loading);return;}
    }
    bw_tick();
    if(checks_due) {
    if(pmath_installed && !pmath_check()) {finish(PMATH_STOP_REASON);gate_original_once(original,frame,loading);return;}
    if(spo_installed && !spo_check()) {finish(SPO_STOP_REASON);gate_original_once(original,frame,loading);return;}
    if(nrw_installed && !nrw_check()) {finish(NRW_STOP_REASON);gate_original_once(original,frame,loading);return;}
    if(wai_installed && !wai_check()) {finish(WAI_STOP_REASON);gate_original_once(original,frame,loading);return;}
    if(scw_installed && !scw_check()) {finish(SCW_STOP_REASON);gate_original_once(original,frame,loading);return;}
    if(navs_installed && !navs_check()) {finish(NAVS_STOP_REASON);gate_original_once(original,frame,loading);return;}
    if(xrcp_installed && (check_turn(CHECK_TURN_XRCP) || xrcp_failures) && !xrcp_check()) {finish(XRCP_STOP_REASON);gate_original_once(original,frame,loading);return;}
    if(fpenv_installed && !fpenv_tick(stats.issued)) {finish(FPENV_STOP_REASON);gate_original_once(original,frame,loading);return;}
    if(pdec_installed && !pdec_check()) {finish(PDEC_STOP_REASON);gate_original_once(original,frame,loading);return;}
    if(pbud_installed && !pbud_check()) {finish(PBUD_STOP_REASON);gate_original_once(original,frame,loading);return;}
    scf_check();   /* no stop: a changed entry only ends the flags' use (failures=) */
    phyc_check();   /* lockstep_physics_calls.h */
    dring_check();  /* lockstep_damage_ring.h: no stop, a changed site ends the ring's entries from it */
    tsig_check();   /* no stop either: nothing simulated depends on these calls */
    rwalk_check();   /* nor here: whoever walks, the radar finds the same */
    txf_check();     /* nor here: the picture alone */
    if(ptf_installed && !ptf_check()) {finish(PTF_STOP_REASON);gate_original_once(original,frame,loading);return;}
    if(bpose_installed && !bpose_check()) {finish(BPOSE_STOP_REASON);gate_original_once(original,frame,loading);return;}
    if(sw_installed && !sw_check()) {finish(SW_STOP_REASON);gate_original_once(original,frame,loading);return;}
    if(ll_installed && !ll_check()) {finish(LL_STOP_REASON);gate_original_once(original,frame,loading);return;}
    if(oc_installed && (check_turn(CHECK_TURN_OC) || oc_failures) && !oc_check()) {finish(OC_STOP_REASON);gate_original_once(original,frame,loading);return;}
    if(po_installed && !po_check()) {finish(PO_STOP_REASON);gate_original_once(original,frame,loading);return;}
    if(ma_installed && !ma_check()) {finish(MA_STOP_REASON);gate_original_once(original,frame,loading);return;}
    if(eco_installed && !eco_check()) {finish(ECO_STOP_REASON);gate_original_once(original,frame,loading);return;}
    if(lstr_installed && !lstr_check()) {finish(LSTR_STOP_REASON);gate_original_once(original,frame,loading);return;}
    if(lkey_installed && !lkey_check()) {finish(LKEY_STOP_REASON);gate_original_once(original,frame,loading);return;}
    if(fr_installed && !fr_check()) {finish(FR_STOP_REASON);gate_original_once(original,frame,loading);return;}
    if(event_rng_armed && !event_rng_check(event_order_installed && event_order_armed && !event_order_failures)) {
        finish(EVENT_RNG_STOP_REASON);gate_original_once(original,frame,loading);return;
    }
    if(ptrace_installed && !ptrace_check()) {finish(PTRACE_STOP_REASON);gate_original_once(original,frame,loading);return;}
    if(border_installed && !border_check()) {finish(BORDER_STOP_REASON);gate_original_once(original,frame,loading);return;}
    if(sorder_installed && (check_turn(CHECK_TURN_SORDER) || sorder_failures || sorder_cur.pending) && !sorder_check()) {finish(SORDER_STOP_REASON);gate_original_once(original,frame,loading);return;}
    if(cplay_installed && !cplay_check()) {finish(CPLAY_STOP_REASON);gate_original_once(original,frame,loading);return;}
    if(cplay_installed) cplay_keep_frame(stats.issued);   /* native_gate_character_keep (default off): loaded assets kept resident */
    /* native_gate_area_jobs_defer: the area jobs due now posted, in request order (lockstep_area_jobs.h) */
    if((areaj_defer_on || areaj_in_flight()) && !areaj_release(stats.issued,AREAJ_JOIN_MS)) {finish(AREAJ_STOP_REASON);gate_original_once(original,frame,loading);return;}
    if(animld_installed && !animld_check()) {finish(ANIMLD_STOP_REASON);gate_original_once(original,frame,loading);return;}
    if(prng_installed && !prng_check()) {finish(PRNG_STOP_REASON);gate_original_once(original,frame,loading);return;}
    if(noct_installed && (check_turn(CHECK_TURN_NOCT) || noct_failures) && !noct_check()) {finish(NOCT_STOP_REASON);gate_original_once(original,frame,loading);return;}
    if(nmesh_installed && (check_turn(CHECK_TURN_NMESH) || nmesh_failures) && !nmesh_check()) {finish(NMESH_STOP_REASON);gate_original_once(original,frame,loading);return;}
    if(!predict_check_live()) {finish(PREDICT_STOP_REASON);gate_original_once(original,frame,loading);return;}
    if(!rdisp_check()) {finish(RDISP_STOP_REASON);gate_original_once(original,frame,loading);return;}
    if(!rradar_check()) {finish(RRADAR_STOP_REASON);gate_original_once(original,frame,loading);return;}
    if(!rshot_check()) {finish(RSHOT_STOP_REASON);gate_original_once(original,frame,loading);return;}
    if(!rfoot_check()) {finish(RFOOT_STOP_REASON);gate_original_once(original,frame,loading);return;}
    if(!rmid_tick_check()) {finish(RMID_STOP_REASON);gate_original_once(original,frame,loading);return;}
    if(!opred_check_live()) {finish(OPRED_STOP_REASON);gate_original_once(original,frame,loading);return;}
    if(!hitn_check()) {finish(HITN_STOP_REASON);gate_original_once(original,frame,loading);return;}
    if(!pfire_check()) {finish(PFIRE_STOP_REASON);gate_original_once(original,frame,loading);return;}
    if(!patk_check()) {finish(PATK_STOP_REASON);gate_original_once(original,frame,loading);return;}
    }
    DWORD thread=GetCurrentThreadId();if(!main_thread) main_thread=thread;
    void *table=*(void**)(X4P(TABLE_RVA));
    if(registry_md_installed && (registry_md_failures || registry_origin_failures || creation_failures)) {finish(75);gate_original_once(original,frame,loading);return;}
    if(world_identity_installed && world_identity_failures) {finish(72);gate_original_once(original,frame,loading);return;}
    if(created_armed && created_failures) {finish(CREATED_STOP_REASON);gate_original_once(original,frame,loading);return;}
    if(origin_failed() || getup_failed()) {finish(74);gate_original_once(original,frame,loading);return;}
    if(snapshot_configured && (snapshot_failures || (stats.issued>=join_tick_base()+4 && snapshot_enrolled!=12))) {finish(74);gate_original_once(original,frame,loading);return;}
    if(boot_mode && boot_phase<3) {
        join_boot_frame();   /* hot join: the joiner's job engine stays off until its admission (lockstep_join.h) */
        ULONGLONG boot_timeout=boot_limit_ms();
        if(thread!=main_thread || GetTickCount64()-boot_started>boot_timeout) {finish(26);gate_original_once(original,frame,loading);return;}
        boot_phase=boot_next(boot_phase,loading || (table && *(int*)((unsigned char*)table+0x130)));
        if(boot_phase<3) {
            /* Zero the idle Gravidar round-robin cursor before the load pass. */
            if(ai_sched_armed && !ai_sched_boot(boot_phase)) {InterlockedIncrement64(&ai_sched_failures);finish(84);}
            gate_original_once(original,frame,loading);return;
        }
        if(ai_sched_armed && !ai_sched_release()) {InterlockedIncrement64(&ai_sched_failures);finish(84);gate_original_once(original,frame,loading);return;}
        world_identity_seal(); /* Imports are over: lookups go lock-free. */
        /* Later creations get created identities; with native_gate_created_load
         * the load-created ones too, here (default off). */
        if(!created_begin()) {finish(CREATED_STOP_REASON);gate_original_once(original,frame,loading);return;}
        if(!rid_seal()) {finish(RID_STOP_REASON);gate_original_once(original,frame,loading);return;}
        if(gravidar_time_sync && !gravidar_boot_drain()) {InterlockedIncrement64(&gravidar_time_failures);finish(83);gate_original_once(original,frame,loading);return;}
        if(ai_sched_armed && !ai_sched_admit()) {InterlockedIncrement64(&ai_sched_failures);finish(84);gate_original_once(original,frame,loading);return;}
        if(boot_hold_armed && !boot_hold_admit()) {InterlockedIncrement64(&boot_hold_failures);finish(86);gate_original_once(original,frame,loading);return;}
        /* Gravidar idle after the boot drain: active units back to their constructor times. */
        if(gdl_armed && !gdl_admit()) {InterlockedIncrement64(&gdl_failures);finish(GDL_STOP_REASON);gate_original_once(original,frame,loading);return;}
        /* Hot join: a joiner's loaded world gets the session's side table and gate state, and counts session ticks. */
        if(!join_admit()) {finish(JOIN_STOP_REASON);gate_original_once(original,frame,loading);return;}
    }
    if(thread!=main_thread||loading||!table||*(int*)((unsigned char*)table+0x130)) {finish(2);gate_original_once(original,frame,loading);return;}
    if(!gate_sites_owned()) {
        gate_unowned_detail=gate_sites_unowned();finish(3);gate_original_once(original,frame,loading);return;
    }
    if(snapshot_configured && !snapshot_bound &&
       !snapshot_bind((snapshot_find_fn)(X4P(0xced70)),*(void**)(X4P(0x6cf1500)))) {
        InterlockedIncrement64(&snapshot_failures);finish(74);gate_original_once(original,frame,loading);return;
    }
    if(!world_trace_bind()) {
        InterlockedIncrement64(&world_trace_early_failures);finish(74);gate_original_once(original,frame,loading);return;
    }
    if(!transition_saved_bind()) {finish(74);gate_original_once(original,frame,loading);return;}
    if(!origin_bind()) {finish(74);gate_original_once(original,frame,loading);return;}
    {LARGE_INTEGER now;QueryPerformanceCounter(&now);ft_checks=ft_us(ft_entry,now);ft_sum_checks+=ft_checks;}
    if(rf_gap) {
        /* The frame just run was render-only: the step's own work is done, only its admission is left. */
        unsigned reason=rf_after_frame()?rf_admit(original,frame,loading,rf_reply,sizeof(rf_reply)):RF_STOP_REASON;
        if(reason==RF_STARTED) return;
        if(!reason && !rf_close_gap()) reason=RF_STOP_REASON;
        if(reason) {finish(reason);gate_original_once(original,frame,loading);return;}
        previous_game=stats.game;++stats.issued;rf_step_counted();
        gate_step(original,frame,loading,rf_ft_begin);return;
    }
    stats.game=*(double*)(X4P(GAME_RVA));stats.real=*(double*)(X4P(REAL_RVA));
    if(stats.issued && !join_skip_dt_once()) {
        double error=fabs((stats.game-previous_game)-gate_step_dt());   /* dt * the step's speed (SETA, lockstep_seta.h) */
        if(error>stats.max_dt_error) stats.max_dt_error=error;
        if(error>1e-8||(!portable_wire_enabled && stats.report_tick!=stats.issued)) {finish(4);gate_original_once(original,frame,loading);return;}
    }
    stats.completed=stats.issued;
    /* The frame just run is complete and its MoveWorker joined: resolve its creations. */
    QueryPerformanceCounter(&ft_mark);
    if(!created_frame(stats.completed)) {finish(CREATED_STOP_REASON);gate_original_once(original,frame,loading);return;}
    {LARGE_INTEGER now;QueryPerformanceCounter(&now);ft_created=ft_us(ft_mark,now);ft_mark=now;}
    actor_all_frame(stats.completed); /* fold the frame's all-ship actor RNG tallies (default off) */
    /* Mass traffic and region passes (default off): the passes kicked at the end of the frame just run complete here. */
    if(mt_installed && !mt_join(stats.completed,MT_TIMEOUT_MS)) {finish(MT_STOP_REASON);gate_original_once(original,frame,loading);return;}
    /* Object nav octrees: 'sync' builds the frame's requests here, 'deadline' shows those due (native_gate_nav_octree, default off). */
    if(noct_installed && !noct_join(stats.completed,NOCT_JOIN_MS)) {noct_open_builds();finish(NOCT_STOP_REASON);gate_original_once(original,frame,loading);return;}
    /* Interior nav helpers: 'sync' builds the frame's requests here, before the runtime IDs are read (native_gate_nav_mesh, default off). */
    if(nmesh_installed && !nmesh_join(stats.completed,NMESH_JOIN_MS)) {nmesh_open_builds();finish(NMESH_STOP_REASON);gate_original_once(original,frame,loading);return;}
    /* Runtime IDs (default off): every thread that allocates in the frame has joined. */
    if(!rid_frame(stats.completed)) {finish(RID_STOP_REASON);gate_original_once(original,frame,loading);return;}
    /* The simulation camera's sites, at the first join after its stand-in is set (default off). */
    if(rc_installed && !rc_join_point(stats.completed)) {finish(rc_stop_reason());gate_original_once(original,frame,loading);return;}
    /* Hot join (default off): the join save, side table and package after step T, before its report. Never stops. */
    join_boundary(stats.completed);
    psave_boundary(stats.completed);   /* periodic save (native_gate_save_every): never stops */
    {LARGE_INTEGER now;QueryPerformanceCounter(&now);ft_join=ft_us(ft_mark,now);ft_mark=now;}
    if(!rotation_native_frame_ready() || !portable_native_capture(stats.completed,frame,loading)) {finish(74);gate_original_once(original,frame,loading);return;}
    /* Wire crypto covers the protocol 3/4 relay path only; the portable and GetUp transports are refused. */
    if(wcg.armed && (portable_wire_enabled || gd_enabled)) {finish(WCG_STOP_INVALID);gate_original_once(original,frame,loading);return;}
    if(portable_wire_enabled) {portable_transport_tick(original,frame,loading);return;}
    if(gd_enabled) {gd_tick(original,frame,loading);return;}
    pfresh_seal(stats.completed,blob_proposal);   /* lockstep_pilot_fresh.h: the step is over, its report not written yet */
    static char packet[GATE_STATE_MAX],reply[GATE_PERMIT_MAX];uint64_t gamebits,realbits;
    memcpy(&gamebits,&stats.game,8);memcpy(&realbits,&stats.real,8);
    int length=wire_adaptive?
        snprintf(packet,sizeof(packet),"NGSTATE|5|%s|%u|%llu|%016llx|%016llx|%s|%u|%u|%s",secret,stats.slot,
                 (unsigned long long)stats.completed,(unsigned long long)gamebits,(unsigned long long)realbits,digest,wire_clients,adapt_epoch,blob_proposal):
        wire_lookahead?
        snprintf(packet,sizeof(packet),"NGSTATE|4|%s|%u|%llu|%016llx|%016llx|%s|%u|%u|%s",secret,stats.slot,
                 (unsigned long long)stats.completed,(unsigned long long)gamebits,(unsigned long long)realbits,digest,wire_clients,wire_lookahead,blob_proposal):
        wire_version==3?
        snprintf(packet,sizeof(packet),"NGSTATE|3|%s|%u|%llu|%016llx|%016llx|%s|%u|%s",secret,stats.slot,
                 (unsigned long long)stats.completed,(unsigned long long)gamebits,(unsigned long long)realbits,digest,wire_clients,blob_proposal):
        snprintf(packet,sizeof(packet),"NGSTATE|2|%s|%u|%llu|%016llx|%016llx|%s|%s",secret,stats.slot,
                 (unsigned long long)stats.completed,(unsigned long long)gamebits,(unsigned long long)realbits,digest,proposal);
    /* gate.wire_crypto: the first frame runs the handshake; every report then carries its signed input record. */
    if(wcg.armed && length>=0 && (size_t)length<sizeof(packet)) {
        unsigned reason=wcg_prepare(packet,&length,sizeof(packet));
        if(reason) {finish(reason);gate_original_once(original,frame,loading);return;}
    }
    ULONGLONG start=GetTickCount64(),last=0;
    LARGE_INTEGER ft_begin;QueryPerformanceCounter(&ft_begin);
    if(ft_last_end) {LARGE_INTEGER prior;prior.QuadPart=(LONGLONG)ft_last_end;ft_outside=ft_us(prior,ft_begin);ft_sum_outside+=ft_outside;}
    ft_pre=ft_us(ft_entry,ft_begin);ft_sum_pre+=ft_pre;ft_capture=ft_us(ft_mark,ft_begin);ft_sum_capture+=ft_capture;
    {uint64_t reads=read_local_calls;ft_reads=reads-ft_reads_last;ft_reads_last=reads;}
    if(length<0 || (size_t)length>=sizeof(packet)) finish(56);
    else if(wire_lookahead || wire_adaptive) {
        /* Protocols 4 and 5: the permit for the next tick is often held already. With native_gate_render_fps the
         * time until the step is due fills with render-only frames (lockstep_render_frames.h; under protocol 5 over the
         * adaptive permits). */
        unsigned reason=rf_fps?rf_boundary(original,frame,loading,packet,(size_t)length,reply,sizeof(reply),ft_begin):
            wire_adaptive?adapt_frame(packet,(size_t)length,reply,sizeof(reply)):
            lookahead_frame(packet,(size_t)length,reply,sizeof(reply));
        if(reason==RF_STARTED) return;
        if(!reason && portable_native_configured) {
            portable_native_stage="nonzero_permit";InterlockedIncrement64(&portable_native_failures);reason=56;
        }
        if(reason) finish(reason);
        else {previous_game=stats.game;++stats.issued;rf_step_counted();}
    }
    else for(;;) {
        ULONGLONG now=GetTickCount64();
        double drift=fabs(*(double*)(X4P(GAME_RVA))-stats.game);
        if(drift>stats.wait_game_delta) stats.wait_game_delta=drift;
        if(drift>0) {finish(5);break;}
        if(closed_window()) {finish(6);break;}
        if(now-start>timeout_ms) {finish(7);break;}
        if(!last||now-last>=100) {gate_wire_send(packet,(size_t)length);last=now;++stats.waits;}
        swatch_wait();int count=gate_wire_recv(reply,(int)sizeof(reply)-1);swatch_waited();
        if(count<0) {int error=WSAGetLastError();if(error!=WSAETIMEDOUT&&error!=WSAEWOULDBLOCK) {finish(8);break;}continue;}
        if(wcg.stop) {finish(wcg.stop);break;}
        reply[count]=0;
        if((size_t)count!=strlen(reply)) continue;
        char permit[128],stop[128];
        snprintf(permit,sizeof(permit),"NGGO|%u|%s|%u|%llu",wire_version,secret,stats.slot,(unsigned long long)(stats.completed+1));
        snprintf(stop,sizeof(stop),"NGSTOP|%u|%s|%u|%llu",wire_version,secret,stats.slot,(unsigned long long)stats.completed);
        if(!strcmp(reply,stop)) {finish(1);break;}
        int accepted=wire_version==3?gate_permit_blobs(reply,(size_t)count,permit,stats.slot,wire_clients,join_own(stats.completed,blob_proposal),blob_inputs):
            gate_permit_inputs(reply,permit,stats.slot,proposal,inputs[0],inputs[1]);
        if(accepted<0) {finish(56);break;}
        if(!accepted) continue;
        if(portable_native_configured && (!wire_pair() || strcmp(inputs[0],"00000000") || strcmp(inputs[1],"00000000"))) {
            portable_native_stage="nonzero_permit";InterlockedIncrement64(&portable_native_failures);finish(56);break;
        }
        previous_game=stats.game;++stats.issued;break;
    }
    gate_step(original,frame,loading,ft_begin);
}
/* X4's frame function (the thunk at offset 0): for the step watch the gate's own code inside, X4's main loop outside. */
static void gate_tick(void *frame,unsigned char loading) {
    swatch_mark(SWATCH_GATE,loading);
    gate_tick_body(frame,loading);
    swatch_mark(SWATCH_LOOP,loading);
}
#include "lockstep_thunk_emit.h"
typedef LPVOID (WINAPI *thunk_allocate_fn)(LPVOID,SIZE_T,DWORD,DWORD);
typedef BOOL (WINAPI *thunk_protect_fn)(LPVOID,SIZE_T,DWORD,PDWORD);
typedef BOOL (WINAPI *thunk_flush_fn)(HANDLE,LPCVOID,SIZE_T);
typedef BOOL (WINAPI *thunk_free_fn)(LPVOID,SIZE_T,DWORD);
static unsigned char *make_thunk_using(thunk_allocate_fn allocate,thunk_protect_fn protect,thunk_flush_fn flush,thunk_free_fn release) {
    uintptr_t at=(uintptr_t)(X4P(CALL_RVA))&~(uintptr_t)65535;
    for(uintptr_t distance=65536;distance<0x70000000;distance+=65536) {
        for(int sign=-1;sign<=1;sign+=2) {
            uintptr_t candidate=sign<0?at-distance:at+distance;
            unsigned char *p=allocate((void*)candidate,THUNK_PAGE_SIZE,MEM_RESERVE|MEM_COMMIT,PAGE_READWRITE);
            if(!p) continue;
            DWORD old;
            if(!thunk_prepare_page(p) || !protect(p,THUNK_PAGE_SIZE,PAGE_EXECUTE_READ,&old) ||
               !flush(GetCurrentProcess(),p,THUNK_PAGE_SIZE) || !thunk_page_rx(p)) {release(p,0,MEM_RELEASE);return NULL;}
            return p;
        }
    }
    return NULL;
}
static unsigned char *make_thunk(void) {return make_thunk_using(VirtualAlloc,VirtualProtect,FlushInstructionCache,VirtualFree);}
static int enable_path_experiment(unsigned options) {
    if(!stats.active||GetCurrentThreadId()!=ui_thread||!IsProcessorFeaturePresent(PF_COMPARE_EXCHANGE128)) return 0;
    if(!hash_ok(X4P(0xef4609),24,"9521924be3f2996ee22a20824955a1792ccacf464894df9c1f7ce1cf90c56103") ||
       !hash_ok(X4P(0xeac170),123,"8487d9a8922f92b790f68759933ac3011a10746f828a634ffc5fcb68ab24bd36") ||
       !hash_ok(X4P(0xeabf00),610,"ab33c0bdd8e30609ba6f21c60741387dcec42558efd38d3e7749185ef2d937ce")) return 0;
    /* The gate thunk's permanent page also holds this indirect-call pointer. */
    if(!thunk_slot_ready(32)) return 0;
    intptr_t distance=(intptr_t)(thunk+32)-(intptr_t)(X4P(0xef461a));
    if(distance<INT32_MIN||distance>INT32_MAX) return 0;
    memcpy(&path_original,X4P(0xef4610),16);path_patched=path_original;
    int32_t relative=(int32_t)distance;memcpy((unsigned char*)&path_patched+6,&relative,4);
    if(!swap_path(path_original,path_patched)) return 0;
    path_options=options;path_installed=1;return 1;
}
static int start_gate(unsigned slot,unsigned port,const char *token,unsigned timeout,const char *initial_digest,int boot) {
    if(used||slot<1||slot>wire_clients||(wire_lookahead && wire_version!=3)||(wcg.armed && wire_version!=3)||!peer_config_ok()||(wire_adaptive && peer_on())||port<1024||port>65535||timeout<1000||timeout>300000||!valid_hex(token,32)||!valid_hex(initial_digest,64)) return 10;
    if(!verify()) return 11;
    if(!boot && (*(unsigned short*)(X4P(0xfa3302))!=0x9066||*(double*)(X4P(0x6adfc60))!=gate_tick_dt())) return 12;
    void *table=*(void**)(X4P(TABLE_RVA));if(!table||(!boot && *(int*)((unsigned char*)table+0x130))) return 13;
    if(GetModuleHandleW(L"x4lan_hooks_64.dll")) return 14;
    HMODULE pin;if(!GetModuleHandleExW(GET_MODULE_HANDLE_EX_FLAG_FROM_ADDRESS|GET_MODULE_HANDLE_EX_FLAG_PIN,(LPCWSTR)(void*)start_gate,&pin)) return 15;
    if(boot && !install_dt()) return 27;
    WSADATA w;if(WSAStartup(MAKEWORD(2,2),&w)) {restore_dt();return 16;}
    connection=socket(AF_INET,SOCK_DGRAM,IPPROTO_UDP);if(connection==INVALID_SOCKET) {WSACleanup();restore_dt();return 17;}
    struct sockaddr_in remote;memset(&remote,0,sizeof(remote));remote.sin_family=AF_INET;remote.sin_port=htons((u_short)port);remote.sin_addr.s_addr=relay_address?relay_address:htonl(INADDR_LOOPBACK);
    DWORD receive_timeout=25;
    if(setsockopt(connection,SOL_SOCKET,SO_RCVTIMEO,(const char*)&receive_timeout,sizeof(receive_timeout))) {finish(77);return 77;}
    if(connect(connection,(struct sockaddr*)&remote,sizeof(remote))) {finish(18);return 18;}
    thunk=make_thunk();if(!thunk) {finish(19);return 19;}
    memcpy(&original_word,X4P(WORD_RVA),8);patched_word=original_word;
    int32_t rel=(int32_t)(thunk-(X4P(CALL_RVA)+5));memcpy((unsigned char*)&patched_word+3,&rel,4);
    memset(&stats,0,sizeof(stats));stats.slot=slot;strcpy(secret,token);strcpy(digest,initial_digest);lookahead_reset();adapt_reset();
    strcpy(initial_state_digest,initial_digest);remote_port=port;
    ui_thread=GetCurrentThreadId();timeout_ms=timeout;stats.active=1;used=1;
    boot_mode=boot;boot_started=GetTickCount64();
    if(!swap_word(original_word,patched_word)) {finish(20);return 20;}
    if(InterlockedCompareExchange(&crash_note_armed,0,0)) pgone_install();   /* X4 verified: the player-gone guard (with the note) */
    installed=1;return 0;
}
#include "lockstep_gate_exports.h"

#include "lockstep_gate_lua_abi.h"
static int lua_start(lua_State *L) {
    int result=x4gate_start((unsigned)p_lua_tonumber(L,1),(unsigned)p_lua_tonumber(L,2),
        p_lua_tolstring(L,3,NULL),(unsigned)p_lua_tonumber(L,4),p_lua_tolstring(L,5,NULL));
    double options=p_lua_tonumber(L,6);
    if(!result && options!=0 && (options<1||options>3||floor(options)!=options||!enable_path_experiment((unsigned)options))) {finish(21);result=21;}
    p_lua_pushnumber(L,result);return 1;
}
#include "lockstep_gate_lua_wire.h"
#include "lockstep_adaptive_lua.h"
#include "lockstep_tick_rate_lua.h"   /* gate.tick_dynamic, tick_test_load, tick_dynamic_status, tick_now */
static int boot_option_mask_valid(double options) {
    return isfinite(options) && options>=0 && options<=9007199254740991.0 && floor(options)==options &&
        !((uint64_t)options & ~(1125899906842623ULL|SOLVER_OPTION|REGISTRY_MD_BIT|REQUEST_OPTION));
}
static int lua_boot(lua_State *L) {
    unsigned slot=(unsigned)p_lua_tonumber(L,1),port=(unsigned)p_lua_tonumber(L,2);
    const char *token=p_lua_tolstring(L,3,NULL),*hash=p_lua_tolstring(L,5,NULL);
    double options=p_lua_tonumber(L,6);
    /* UI reloads are allowed only for this same process-owned session. */
    int result=10;
    if(!boot_option_mask_valid(options) ||
       (((uint64_t)options&REQUEST_OPTION) && (!((uint64_t)options&SOLVER_OPTION) || !((uint64_t)options&896))) ||
       (((uint64_t)options&SOLVER_OPTION) && (!((uint64_t)options&70368744177664ULL) || !((uint64_t)options&28) || !((uint64_t)options&1))) ||
       (((uint64_t)options&562949953421312ULL) && !((uint64_t)options&281474976710656ULL)) ||
       (((uint64_t)options&140737488355328ULL) && !((uint64_t)options&281474976710656ULL)) ||
       (((uint64_t)options&281474976710656ULL) && (((uint64_t)options&72567767433216ULL)!=72567767433216ULL)) ||
       (((uint64_t)options&REGISTRY_MD_BIT) && (!((uint64_t)options&70368744177664ULL) || !((uint64_t)options&96) || !((uint64_t)options&1) || !((uint64_t)options&2199023255552ULL))) ||
       (((uint64_t)options&35184372088832ULL) && !((uint64_t)options&17592186044416ULL)) ||
       (((uint64_t)options&17592186044416ULL) && (((uint64_t)options&6291456)!=6291456)) ||
       (((uint64_t)options&4398046511104ULL) && !((uint64_t)options&2199023255552ULL)) ||
       (((uint64_t)options&549755813888ULL) && !((uint64_t)options&274877906944ULL)) ||
       (((uint64_t)options&274877906944ULL) && !((uint64_t)options&137438953472ULL)) ||
       (((uint64_t)options&137438953472ULL) && (!((uint64_t)options&68719476736ULL) || !((uint64_t)options&1))) ||
       (((uint64_t)options&68719476736ULL) && !((uint64_t)options&96)) ||
       (((uint64_t)options&34359738368ULL) && (!((uint64_t)options&8589934592ULL) || !((uint64_t)options&512) || !((uint64_t)options&1))) ||
       (((uint64_t)options&17179869184ULL) && (!((uint64_t)options&8589934592ULL) || !((uint64_t)options&512))) ||
       (((uint64_t)options&0x80000000ULL) && !((uint64_t)options&16)) ||
       (((uint64_t)options&0x100000000ULL) && !((uint64_t)options&8))) {p_lua_pushnumber(L,result);return 1;}
    if(boot_mode && used && stats.active && slot==stats.slot && port==remote_port && (uint64_t)options==boot_options &&
       valid_hex(token,32) && !strcmp(secret,token) && valid_hex(hash,64) && !strcmp(hash,initial_state_digest)) result=0;
    else if(!used) {
        result=start_gate(slot,port,token,(unsigned)p_lua_tonumber(L,4),hash,1);
        if(!result) {
            boot_options=(uint64_t)options;
            if((boot_options&70368744177664ULL) && !world_identity_install()) {finish(71);result=71;}
            if(!result && (boot_options&3) && !enable_path_experiment(boot_options&3)) {finish(21);result=21;}
            if(!result && (boot_options&28) && !flight_install((boot_options&8)!=0,(boot_options&16)!=0,(boot_options&0x80000000ULL)!=0,(boot_options&0x100000000ULL)!=0)) {finish(28);result=28;}
            if(!result && (boot_options&96) && !ai_install((boot_options&64)!=0)) {finish(29);result=29;}
            if(!result && (boot_options&REGISTRY_MD_BIT) && !registry_md_install()) {finish(75);result=75;}
            if(!result && (boot_options&2199023255552ULL) && !interrupt_install((boot_options&4398046511104ULL)!=0)) {finish(67);result=67;}
            if(!result && (boot_options&REGISTRY_MD_BIT) && !registry_origin_enable()) {finish(75);result=75;}
            if(!result && (boot_options&68719476736ULL) && !radar_install()) {finish(59);result=59;}
            if(!result && (boot_options&137438953472ULL) && !gravidar_install((boot_options&274877906944ULL)!=0,(boot_options&549755813888ULL)!=0)) {finish(61);result=61;}
            if(!result && (boot_options&1099511627776ULL) && !damage_install()) {finish(65);result=65;}
            if(!result && (boot_options&8796093022208ULL) && !contact_install()) {finish(69);result=69;}
            if(!result && (boot_options&896) && !agent_install((boot_options&256)!=0,(boot_options&512)!=0)) {finish(31);result=31;}
            if(!result && (boot_options&8589934592ULL) && !spline_install((boot_options&17179869184ULL)!=0,(boot_options&34359738368ULL)!=0)) {finish(57);result=57;}
            if(!result && (boot_options&3072) && !ship_install((boot_options&2048)!=0)) {finish(33);result=33;}
            if(!result && (boot_options&24576) && !weapon_install((boot_options&16384)!=0)) {finish(37);result=37;}
            if(!result && (boot_options&4096)) {
                if(!hash_ok(X4P(0xea1e80),0xb9f,"2db0c3a56629a30189d8112ee5e9dec726ddabec4805380cdb7e8a6ec4c2deff")) {finish(35);result=35;}
                else params_enabled=1;
            }
            if(!result && (boot_options&32768) && !params_install()) {finish(39);result=39;}
            if(!result && (boot_options&458752) && !nav_install((boot_options&131072)!=0,(boot_options&262144)!=0)) {finish(41);result=41;}
            if(!result && (boot_options&524288) && !velocity_install()) {finish(43);result=43;}
            if(!result && (boot_options&7340032) && !shape_install((boot_options&2097152)!=0,(boot_options&4194304)!=0,(boot_options&17592186044416ULL)!=0,(boot_options&35184372088832ULL)!=0)) {finish(45);result=45;}
            if(!result && (boot_options&25165824) && !bullet_install((boot_options&16777216)!=0)) {finish(47);result=47;}
            if(!result && (boot_options&100663296) && !death_install((boot_options&67108864)!=0)) {finish(49);result=49;}
            if(!result && (boot_options&134217728) && !mass_install()) {finish(51);result=51;}
            if(!result && (boot_options&1879048192) && !attention_install((boot_options&536870912)!=0,(boot_options&1073741824)!=0)) {finish(53);result=53;}
        }
    }
    p_lua_pushnumber(L,result);return 1;
}
static int lua_load_requested(lua_State *L) {
    int ok=boot_mode && stats.active && boot_phase==0 && GetCurrentThreadId()==ui_thread;
    if(ok) ok=getup_extensions_load_ready() && stats.active && boot_phase==0;
    if(ok) boot_phase=1;
    p_lua_pushnumber(L,ok);return 1;
}
#include "lockstep_thread_rng.h"
static int lua_thread_rng(lua_State *L) {
    static char out[24576];int n=accept_ui()?thread_rng_census(out,sizeof(out)):0;
    if(n) p_lua_pushlstring(L,out,(size_t)n);else p_lua_pushnil(L);return 1;
}
static int lua_gravidar_key(lua_State *L) {p_lua_pushnumber(L,gravidar_key_arm());return 1;}
static int lua_gravidar_time(lua_State *L) {p_lua_pushnumber(L,gravidar_time_arm());return 1;}
static int lua_gravidar_key_status(lua_State *L) {
    char out[1536];out[0]=0;int n=srow_done("gravidar_key_status",out,sizeof(out),accept_ui()?gravidar_key_status(out,sizeof(out)):0);
    if(n) p_lua_pushlstring(L,out,(size_t)n);else p_lua_pushnil(L);return 1;
}
/* Read-only Gravidar has_scanned contact changes (native_gate_gravidar_posts), rides the unit keying. */
static int lua_gravidar_posts(lua_State *L) {p_lua_pushnumber(L,gpost_arm(InterlockedCompareExchange(&gravidar_key_all,0,0)!=0));return 1;}
/* gate.gravidar_posts_probe(unit, contact): 16 hex digits each (saved IDs), before the first admitted frame (diagnostic). */
static int lua_gravidar_posts_probe(lua_State *L) {
    uint64_t v[2]={0,0};int ok=accept_ui() && !stats.issued;
    for(int a=0;ok && a<2;a++) {
        size_t size=0;const char *text=p_lua_tolstring(L,a+1,&size);
        ok=text && size==16;
        for(size_t i=0;ok && i<size;i++) {
            unsigned d=(unsigned)(text[i]>='0' && text[i]<='9'?text[i]-'0':text[i]>='a' && text[i]<='f'?text[i]-'a'+10:16);
            if(d>15) ok=0; else v[a]=(v[a]<<4)|d;
        }
        if(ok && !v[a]) ok=0;
    }
    if(ok) {gpost_probe_unit=v[0];gpost_probe_contact=v[1];gpost_probe_runtime=0;}
    p_lua_pushnumber(L,ok);return 1;
}
static int lua_gravidar_posts_status(lua_State *L) {
    char out[448];out[0]=0;int n=srow_done("gravidar_posts_status",out,sizeof(out),accept_ui()?gpost_status(out,sizeof(out)):0);
    if(n) p_lua_pushlstring(L,out,(size_t)n);else p_lua_pushnil(L);return 1;
}
/* native_gate_gravidar_wide: 'wide' (wide-range units applied after the sector's last pair check) or 'sort' (zone groups in portable order). */
static int lua_gravidar_wide(lua_State *L) {
    size_t size=0;const char *mode=p_lua_tolstring(L,1,&size);
    int value=!mode || (size==4 && !memcmp(mode,"wide",4))?GWIDE_MODE_WIDE:size==4 && !memcmp(mode,"sort",4)?GWIDE_MODE_SORT:GWIDE_MODE_OFF;
    p_lua_pushnumber(L,value!=GWIDE_MODE_OFF && gwide_arm(value,gravidar_installed));return 1;
}
static int lua_gravidar_wide_status(lua_State *L) {
    char out[768];out[0]=0;int n=srow_done("gravidar_wide_status",out,sizeof(out),accept_ui()?gwide_status(out,sizeof(out)):0);
    if(n) p_lua_pushlstring(L,out,(size_t)n);else p_lua_pushnil(L);return 1;
}
/* native_gate_gravidar_plans: 0 every sort plans every sector anew (measurement), 1 the kept plans (the gate's own value). */
static int lua_gravidar_wide_plans(lua_State *L) {
    const double n=p_lua_tonumber(L,1);const int ok=accept_ui() && (n==0 || n==1);
    if(ok) {gwide_plan_on=(int)n;gwide_plan_flush();}
    p_lua_pushnumber(L,ok);return 1;
}
static int lua_gravidar_post_row(lua_State *L) {
    double index=p_lua_tonumber(L,1);static char out[4608];int n=0;
    if(accept_ui() && isfinite(index) && index>=0 && index<9007199254740992.0 && floor(index)==index) n=gpost_row((uint64_t)index,out,sizeof(out));
    if(n) p_lua_pushlstring(L,out,(size_t)n);else p_lua_pushnil(L);return 1;
}
/* Read-only Gravidar contact watch (native_gate_gravidar_watch), rides the unit keying. */
static int lua_gravidar_watch(lua_State *L) {
    size_t size=0;const char *text=p_lua_tolstring(L,1,&size);double slot=p_lua_tonumber(L,2);
    int ok=accept_ui() && gravidar_key_all && isfinite(slot) && slot>=1 && slot<=GRAVIDAR_WATCH_MAX && floor(slot)==slot &&
        gravidar_watch_add(text,size,(unsigned)slot);
    p_lua_pushnumber(L,ok);return 1;
}
static int lua_index_arg(lua_State *L,int at,uint64_t *index) {
    double value=p_lua_tonumber(L,at);
    if(!isfinite(value) || value<0 || value>=9007199254740992.0 || floor(value)!=value) return 0;
    *index=(uint64_t)value;return 1;
}
static int lua_gravidar_watch_row(lua_State *L) {
    uint64_t index;char out[256];int n=accept_ui() && lua_index_arg(L,1,&index)?gravidar_watch_row_text(index,out,sizeof(out)):0;
    if(n) p_lua_pushlstring(L,out,(size_t)n);else p_lua_pushnil(L);return 1;
}
static int lua_gravidar_watch_set(lua_State *L) {
    static char out[6144];uint64_t index,set;
    int n=accept_ui() && lua_index_arg(L,1,&index) && lua_index_arg(L,2,&set) && set<=7?gravidar_watch_set_text(index,(unsigned)set,out,sizeof(out)):0;
    if(n) p_lua_pushlstring(L,out,(size_t)n);else p_lua_pushnil(L);return 1;
}
static int lua_gravidar_watch_status(lua_State *L) {
    char out[256];int n=accept_ui()?gravidar_watch_status(out,sizeof(out)):0;
    if(n) p_lua_pushlstring(L,out,(size_t)n);else p_lua_pushnil(L);return 1;
}
#include "lockstep_gate_lua_misc.h"
/* gate.memory_status(): the process's and the gate's own memory (lockstep_mem_count.h; the probe's MEMORY row). */
static int lua_memory_status(lua_State *L) {
    char out[320];const int n=memory_status(out,sizeof(out));
    if(n) p_lua_pushlstring(L,out,(size_t)n);else p_lua_pushnil(L);return 1;
}
#include "lockstep_ui_keys.h"
#include "lockstep_render_frames_lua.h"
#include "lockstep_render_midstep_lua.h"
#include "lockstep_ui_frames_lua.h"
/* gate.map_watch_arm(1) arms the diagnostic (lockstep_map_watch.h); gate.map_watch() a row, nil when not armed or unreadable. */
static int lua_map_watch_arm(lua_State *L) {mwatch_armed=p_lua_tonumber(L,1)!=0;p_lua_pushnumber(L,mwatch_armed);return 1;}
static int lua_map_watch(lua_State *L) {
    char out[1536];int n=accept_ui()?mwatch_row(out,sizeof(out)):0;
    if(n) p_lua_pushlstring(L,out,(size_t)n);else p_lua_pushnil(L);return 1;
}
#include "lockstep_render_display_lua.h"
#include "lockstep_foot_predict_lua.h"
#include "lockstep_walk_smooth_lua.h"
static int lua_timer_resolution(lua_State *L) {
    double ms=p_lua_tonumber(L,1);
    p_lua_pushnumber(L,isfinite(ms) && ms>=1 && ms<=15 && floor(ms)==ms && timer_resolution_arm((unsigned)ms));return 1;
}
/* gate.full_speed(): this process opts out of power throttling; the flags set, 0 when Windows refuses (lockstep_timer_resolution.h). */
static int lua_full_speed(lua_State *L) {p_lua_pushnumber(L,accept_ui()?(double)full_speed_arm():0);return 1;}
/* gate.cpu_home(home, own): the cores with the large L3 cache, a core for the simulation thread (lockstep_cpu_home.h); its status line. */
static int lua_cpu_home(lua_State *L) {
    char out[256];int n=0;if(accept_ui()) {chome_arm((int)p_lua_tonumber(L,1),(int)p_lua_tonumber(L,2));n=chome_status(out,sizeof(out));}
    if(n) p_lua_pushlstring(L,out,(size_t)n);else p_lua_pushnil(L);return 1;
}
static int lua_cpu_home_status(lua_State *L) {
    char out[320];out[0]=0;int n=srow_done("cpu_home_status",out,sizeof(out),accept_ui()?chome_status(out,sizeof(out)):0);
    if(n) p_lua_pushlstring(L,out,(size_t)n);else p_lua_pushnil(L);return 1;
}
static int lua_timer_resolution_status(lua_State *L) {
    char out[64];int n=accept_ui()?timer_resolution_status(out,sizeof(out)):0;
    if(n) p_lua_pushlstring(L,out,(size_t)n);else p_lua_pushnil(L);return 1;
}
static int lua_boot_rng_anchor(lua_State *L) {
    size_t length=0;const char *text=p_lua_tolstring(L,1,&length);uint64_t seed=0;int ok=text && length==16;
    for(size_t i=0;ok && i<16;i++) {
        char c=text[i];unsigned v=c>='0'&&c<='9'?(unsigned)(c-'0'):c>='a'&&c<='f'?(unsigned)(c-'a'+10):16u;
        if(v>15) ok=0;else seed=(seed<<4)|v;
    }
    double mask=p_lua_tonumber(L,2);if(!isfinite(mask) || mask<1 || mask>7 || floor(mask)!=mask) ok=0;
    p_lua_pushnumber(L,ok && !script_rng_phase2_armed() && boot_rng_anchor_arm(seed,(unsigned)mask));return 1;
}
static int lua_boot_rng_anchor_status(lua_State *L) {
    char out[384];int n=accept_ui()?boot_rng_anchor_status(out,sizeof(out)):0;
    if(n) p_lua_pushlstring(L,out,(size_t)n);else p_lua_pushnil(L);return 1;
}
static int lua_path_determinism(lua_State *L) {
    double mask=p_lua_tonumber(L,1);
    p_lua_pushnumber(L,isfinite(mask) && mask>=1 && mask<=3 && floor(mask)==mask && path_det_arm((unsigned)mask));return 1;
}
static int lua_ai_schedule(lua_State *L) {
    double mask=p_lua_tonumber(L,1);if(mask==0) mask=AI_SCHED_GRAVIDAR; /* no argument: cursor checks only */
    p_lua_pushnumber(L,isfinite(mask) && mask>=1 && mask<=7 && floor(mask)==mask && ai_sched_arm((unsigned)mask));return 1;
}
static int lua_ai_schedule_status(lua_State *L) {
    char out[1024];out[0]=0;int n=srow_done("ai_schedule_status",out,sizeof(out),accept_ui()?ai_sched_status(out,sizeof(out)):0);
    if(n) p_lua_pushlstring(L,out,(size_t)n);else p_lua_pushnil(L);return 1;
}
static int lua_ai_schedule_fallbacks(lua_State *L) {
    char out[1200];int n=accept_ui()?ai_sched_fallbacks(out,sizeof(out)):0;
    if(n) p_lua_pushlstring(L,out,(size_t)n);else p_lua_pushnil(L);return 1;
}
static int lua_path_determinism_restamp(lua_State *L) {p_lua_pushnumber(L,path_det_restamp_arm());return 1;}
/* gate.path_determinism_fast(mode): native_gate_path_det_fast (1 on, 2 check; lockstep_path_determinism.h). */
static int lua_path_determinism_fast(lua_State *L) {
    const double mode=p_lua_tonumber(L,1);
    p_lua_pushnumber(L,isfinite(mode) && (mode==1 || mode==2)?path_det_fast_arm((unsigned)mode):0);return 1;
}
static int lua_path_determinism_early(lua_State *L) {
    const double every=p_lua_tonumber(L,1),count=p_lua_tonumber(L,2);
    p_lua_pushnumber(L,isfinite(every) && isfinite(count) && every>=1 && count>=1 && every<=100000 && count<=64 &&
        floor(every)==every && floor(count)==count && path_det_early_arm((unsigned)every,(unsigned)count));return 1;
}
static int lua_path_determinism_status(lua_State *L) {
    char out[3200];out[0]=0;int n=srow_done("path_determinism_status",out,sizeof(out),accept_ui()?path_det_status(out,sizeof(out)):0);
    if(n) p_lua_pushlstring(L,out,(size_t)n);else p_lua_pushnil(L);return 1;
}
static int lua_travel_determinism(lua_State *L) {p_lua_pushnumber(L,travel_arm());return 1;}
static int lua_render_rng_split(lua_State *L) {
    size_t length=0;const char *mode=p_lua_tolstring(L,1,&length);
    int m=mode && length==5 && !memcmp(mode,"split",5)?RENDER_RNG_SPLIT:
          mode && length==7 && !memcmp(mode,"observe",7)?RENDER_RNG_OBSERVE:RENDER_RNG_OFF;
    p_lua_pushnumber(L,m!=RENDER_RNG_OFF && render_rng_arm(m));return 1;
}
static int lua_render_rng_split_status(lua_State *L) {
    char out[640];out[0]=0;int n=srow_done("render_rng_split_status",out,sizeof(out),accept_ui()?render_rng_status(out,sizeof(out)):0);
    if(n) p_lua_pushlstring(L,out,(size_t)n);else p_lua_pushnil(L);return 1;
}
static int lua_bullet_cadence(lua_State *L) {
    size_t length=0;const char *mode=p_lua_tolstring(L,1,&length);
    int m=mode && length==5 && !memcmp(mode,"every",5)?BULLET_CADENCE_EVERY:
          mode && length==7 && !memcmp(mode,"observe",7)?BULLET_CADENCE_OBSERVE:BULLET_CADENCE_OFF;
    p_lua_pushnumber(L,m!=BULLET_CADENCE_OFF && bullet_cadence_arm(m));return 1;
}
static int lua_bullet_cadence_status(lua_State *L) {
    char out[768];out[0]=0;int n=srow_done("bullet_cadence_status",out,sizeof(out),accept_ui()?bullet_cadence_status(out,sizeof(out)):0);
    if(n) p_lua_pushlstring(L,out,(size_t)n);else p_lua_pushnil(L);return 1;
}
static int lua_speak_timer(lua_State *L) {p_lua_pushnumber(L,speak_timer_arm());return 1;}
static int lua_speech_clock(lua_State *L) {p_lua_pushnumber(L,sclock_arm());return 1;}
static int lua_speech_clock_status(lua_State *L) {
    char out[256];out[0]=0;int n=srow_done("speech_clock_status",out,sizeof(out),accept_ui()?sclock_status(out,sizeof(out)):0);
    if(n) p_lua_pushlstring(L,out,(size_t)n);else p_lua_pushnil(L);return 1;
}
static int lua_speak_timer_status(lua_State *L) {
    char out[256];out[0]=0;int n=srow_done("speak_timer_status",out,sizeof(out),accept_ui()?speak_timer_status(out,sizeof(out)):0);
    if(n) p_lua_pushlstring(L,out,(size_t)n);else p_lua_pushnil(L);return 1;
}
static int lua_speech_local(lua_State *L) {p_lua_pushnumber(L,spl_arm());return 1;}
/* gate.speech_conv_note(person, slot): at the apply of slot's conversation start, the person (a decimal runtime ID) speaks
 * for that slot (lockstep_speech_local.h spl_conv_note). 1 noted. */
static int lua_speech_conv_note(lua_State *L) {
    size_t length=0;const char *text=p_lua_tolstring(L,1,&length);uint64_t id=0;const double slot=p_lua_tonumber(L,2);
    if(!accept_ui() || !text || !length || length>20 || !(slot>=1.0 && slot<=(double)PILOT_SLOTS)) {p_lua_pushnumber(L,0);return 1;}
    for(size_t i=0;i<length;i++) {if(text[i]<'0' || text[i]>'9') {p_lua_pushnumber(L,0);return 1;} id=id*10u+(uint64_t)(text[i]-'0');}
    spl_conv_note(id,(unsigned)slot);p_lua_pushnumber(L,spl_armed && id?1:0);return 1;
}
static int lua_speech_local_frame(lua_State *L) {p_lua_pushnumber(L,accept_ui()?spl_frame():0);return 1;}
static int lua_speech_local_status(lua_State *L) {
    char out[2048];out[0]=0;int n=accept_ui()?spl_status(out,sizeof(out)):0;
    if(n>0 && (size_t)n<sizeof(out)) {const int m=ifb_status(out+n,sizeof(out)-(size_t)n);n=m>0?n+m:0;}   /* the input feedback's (lockstep_input_feedback.h) */
    n=srow_done("speech_local_status",out,sizeof(out),n);   /* after both parts: the second one not fitting is a cut too, not nil */
    if(n) p_lua_pushlstring(L,out,(size_t)n);else p_lua_pushnil(L);return 1;
}
/* gate.speech_local_rows(): the SPEECH_REQUEST / SPEECH_START rows since the last call, one per line; nil when none. */
static int lua_speech_local_rows(lua_State *L) {
    static char out[SPL_ROWS*420+IFB_ROWS*200+16];int n=accept_ui()?spl_rows_text(out,sizeof(out)):0;
    if(accept_ui()) n+=ifb_rows_text(out+n,sizeof(out)-(size_t)n);   /* INPUT_FEEDBACK rows (lockstep_input_feedback.h) */
    if(n>0) p_lua_pushlstring(L,out,(size_t)n);else p_lua_pushnil(L);return 1;
}
static int lua_nav_cadence(lua_State *L) {
    size_t length=0;const char *mode=p_lua_tolstring(L,1,&length);
    int m=mode && length==3 && !memcmp(mode,"far",3)?NAV_CADENCE_FAR:
          mode && length==5 && !memcmp(mode,"every",5)?NAV_CADENCE_EVERY:
          mode && length==7 && !memcmp(mode,"observe",7)?NAV_CADENCE_OBSERVE:NAV_CADENCE_OFF;
    p_lua_pushnumber(L,m!=NAV_CADENCE_OFF && nav_cadence_arm(m));return 1;
}
static int lua_nav_cadence_row(lua_State *L) {
    double index=p_lua_tonumber(L,1);char out[256];int n=0;
    if(accept_ui() && isfinite(index) && index>=0 && index<9007199254740992.0 && floor(index)==index) n=nav_cadence_row((uint64_t)index,out,sizeof(out));
    if(n) p_lua_pushlstring(L,out,(size_t)n);else p_lua_pushnil(L);return 1;
}
static int lua_nav_cadence_watch(lua_State *L) {
    size_t length=0;const char *text=p_lua_tolstring(L,1,&length);uint64_t saved=0;int ok=text && length==16;
    for(size_t i=0;ok && i<16;i++) {
        char ch=text[i];unsigned v=ch>='0'&&ch<='9'?(unsigned)(ch-'0'):ch>='a'&&ch<='f'?(unsigned)(ch-'a'+10):16u;
        if(v>15) ok=0;else saved=(saved<<4)|v;
    }
    p_lua_pushnumber(L,ok && nav_cadence_watch_add(saved));return 1;
}
static int lua_nav_probe_init(lua_State *L) {p_lua_pushnumber(L,nav_probe_arm());return 1;}
static int lua_draw_watch_add(lua_State *L) {
    size_t length=0;const char *text=p_lua_tolstring(L,1,&length);uint64_t saved=0;int ok=text && length==16;
    for(size_t i=0;ok && i<16;i++) {
        char ch=text[i];unsigned v=ch>='0'&&ch<='9'?(unsigned)(ch-'0'):ch>='a'&&ch<='f'?(unsigned)(ch-'a'+10):16u;
        if(v>15) ok=0;else saved=(saved<<4)|v;
    }
    p_lua_pushnumber(L,ok && dw_add(saved));return 1;
}
static int lua_draw_watch(lua_State *L) {p_lua_pushnumber(L,dw_arm());return 1;}
static int lua_draw_watch_frame(lua_State *L) {p_lua_pushnumber(L,dw_frame_arm());return 1;}
static int lua_draw_watch_frame_end(lua_State *L) {(void)L;if(accept_ui()) dw_frame_end();return 0;}
static int lua_draw_watch_status(lua_State *L) {
    char out[600];int n=accept_ui()?dw_status(out,sizeof(out)):0;
    if(n) p_lua_pushlstring(L,out,(size_t)n);else p_lua_pushnil(L);return 1;
}
static int lua_draw_watch_row(lua_State *L) {
    double index=p_lua_tonumber(L,1);char out[256];int n=0;
    if(accept_ui() && isfinite(index) && index>=0 && index<9007199254740992.0 && floor(index)==index) n=dw_row((uint64_t)index,out,sizeof(out));
    if(n) p_lua_pushlstring(L,out,(size_t)n);else p_lua_pushnil(L);return 1;
}
static int lua_draw_watch_stray(lua_State *L) {
    double index=p_lua_tonumber(L,1);char out[256];int n=0;
    if(accept_ui() && isfinite(index) && index>=0 && index<9007199254740992.0 && floor(index)==index) n=dw_stray_row((uint64_t)index,out,sizeof(out));
    if(n) p_lua_pushlstring(L,out,(size_t)n);else p_lua_pushnil(L);return 1;
}
static int lua_motion_watch(lua_State *L) {
    size_t length=0;const char *text=p_lua_tolstring(L,1,&length);uint64_t saved=0;int ok=text && length==16;
    for(size_t i=0;ok && i<16;i++) {
        char ch=text[i];unsigned v=ch>='0'&&ch<='9'?(unsigned)(ch-'0'):ch>='a'&&ch<='f'?(unsigned)(ch-'a'+10):16u;
        if(v>15) ok=0;else saved=(saved<<4)|v;
    }
    p_lua_pushnumber(L,ok && motion_watch_add(saved));return 1;
}
static int lua_motion_watch_zone(lua_State *L) {
    size_t length=0;const char *text=p_lua_tolstring(L,1,&length);uint64_t saved=0;int ok=text && length==16;
    for(size_t i=0;ok && i<16;i++) {
        char ch=text[i];unsigned v=ch>='0'&&ch<='9'?(unsigned)(ch-'0'):ch>='a'&&ch<='f'?(unsigned)(ch-'a'+10):16u;
        if(v>15) ok=0;else saved=(saved<<4)|v;
    }
    p_lua_pushnumber(L,ok && motion_watch_zone_add(saved));return 1;
}
static int lua_motion_watch_zone_xs(lua_State *L) {p_lua_pushnumber(L,motion_watch_zone_xs());return 1;}
static int lua_motion_watch_digest(lua_State *L) {
    double index=p_lua_tonumber(L,1);char out[512];int n=0;
    if(accept_ui() && isfinite(index) && index>=0 && index<9007199254740992.0 && floor(index)==index) n=motion_watch_digest((uint64_t)index,out,sizeof(out));
    if(n) p_lua_pushlstring(L,out,(size_t)n);else p_lua_pushnil(L);return 1;
}
static int lua_motion_watch_doors(lua_State *L) {p_lua_pushnumber(L,motion_door_arm());return 1;}
static int lua_motion_watch_splines(lua_State *L) {p_lua_pushnumber(L,motion_spline_arm());return 1;}
static int lua_motion_watch_spline_every(lua_State *L) {motion_spline_every=p_lua_tonumber(L,1)!=0.0;p_lua_pushnumber(L,1);return 1;}
static int lua_motion_watch_spline_row(lua_State *L) {
    double index=p_lua_tonumber(L,1);char out[MOTION_SPLINE_ROW_CAP];int n=0;
    if(accept_ui() && isfinite(index) && index>=0 && index<9007199254740992.0 && floor(index)==index) n=motion_spline_row((uint64_t)index,out,sizeof(out));
    if(n) p_lua_pushlstring(L,out,(size_t)n);else p_lua_pushnil(L);return 1;
}
static int lua_spline_join_all(lua_State *L) {p_lua_pushnumber(L,spline_join_all_arm());return 1;}
static int lua_motion_watch_door_row(lua_State *L) {
    double index=p_lua_tonumber(L,1);char out[512];int n=0;
    if(accept_ui() && isfinite(index) && index>=0 && index<9007199254740992.0 && floor(index)==index) n=motion_door_row((uint64_t)index,out,sizeof(out));
    if(n) p_lua_pushlstring(L,out,(size_t)n);else p_lua_pushnil(L);return 1;
}
static int lua_motion_watch_frame(lua_State *L) {
    double tick=p_lua_tonumber(L,1);
    p_lua_pushnumber(L,isfinite(tick) && tick>=1 && tick<9007199254740992.0 && floor(tick)==tick && motion_watch_frame((uint64_t)tick));return 1;
}
static int lua_motion_watch_row(lua_State *L) {
    double index=p_lua_tonumber(L,1);static char out[8192];int n=0;   /* a Steering ship's row carries up to four raw contacts and its model's raw bytes */
    if(accept_ui() && isfinite(index) && index>=0 && index<9007199254740992.0 && floor(index)==index) n=motion_watch_row((uint64_t)index,out,sizeof(out));
    if(n) p_lua_pushlstring(L,out,(size_t)n);else p_lua_pushnil(L);return 1;
}
static int lua_motion_watch_orders(lua_State *L) {p_lua_pushnumber(L,motion_order_arm());return 1;}
static int lua_motion_watch_order_row(lua_State *L) {
    double index=p_lua_tonumber(L,1);char out[512];int n=0;
    if(accept_ui() && isfinite(index) && index>=0 && index<9007199254740992.0 && floor(index)==index) n=motion_order_row((uint64_t)index,out,sizeof(out));
    if(n) p_lua_pushlstring(L,out,(size_t)n);else p_lua_pushnil(L);return 1;
}
static int lua_motion_watch_target_row(lua_State *L) {
    double index=p_lua_tonumber(L,1);char out[512];int n=0;
    if(accept_ui() && isfinite(index) && index>=0 && index<9007199254740992.0 && floor(index)==index) n=motion_target_row((uint64_t)index,out,sizeof(out));
    if(n) p_lua_pushlstring(L,out,(size_t)n);else p_lua_pushnil(L);return 1;
}
static int lua_motion_watch_event_row(lua_State *L) {
    double index=p_lua_tonumber(L,1);char out[512];int n=0;
    if(accept_ui() && isfinite(index) && index>=0 && index<9007199254740992.0 && floor(index)==index) n=motion_event_row((uint64_t)index,out,sizeof(out));
    if(n) p_lua_pushlstring(L,out,(size_t)n);else p_lua_pushnil(L);return 1;
}
static int lua_motion_watch_refresh_row(lua_State *L) {
    double index=p_lua_tonumber(L,1);char out[512];int n=0;
    if(accept_ui() && isfinite(index) && index>=0 && index<9007199254740992.0 && floor(index)==index) n=motion_refresh_row((uint64_t)index,out,sizeof(out));
    if(n) p_lua_pushlstring(L,out,(size_t)n);else p_lua_pushnil(L);return 1;
}
/* wreck_watch(): WRECK and WRECK_WRITE rows for the watched ships (lockstep_wreck_watch.h; after motion_watch). */
static int lua_wreck_watch(lua_State *L) {p_lua_pushnumber(L,wreck_arm());return 1;}
static int lua_wreck_watch_frame(lua_State *L) {
    double tick=p_lua_tonumber(L,1);
    p_lua_pushnumber(L,isfinite(tick) && tick>=1 && tick<9007199254740992.0 && floor(tick)==tick && wreck_frame((uint64_t)tick));return 1;
}
static int lua_wreck_watch_row(lua_State *L) {
    double index=p_lua_tonumber(L,1);char out[1024];int n=0;
    if(accept_ui() && isfinite(index) && index>=0 && index<9007199254740992.0 && floor(index)==index) n=wreck_row((uint64_t)index,out,sizeof(out));
    if(n) p_lua_pushlstring(L,out,(size_t)n);else p_lua_pushnil(L);return 1;
}
static int lua_wreck_watch_write_row(lua_State *L) {
    double index=p_lua_tonumber(L,1);char out[1024];int n=0;
    if(accept_ui() && isfinite(index) && index>=0 && index<9007199254740992.0 && floor(index)==index) n=wreck_write_row((uint64_t)index,out,sizeof(out));
    if(n) p_lua_pushlstring(L,out,(size_t)n);else p_lua_pushnil(L);return 1;
}
static int lua_wreck_watch_status(lua_State *L) {
    char out[256];int n=accept_ui()?wreck_status(out,sizeof(out)):0;
    if(n) p_lua_pushlstring(L,out,(size_t)n);else p_lua_pushnil(L);return 1;
}
static int lua_motion_watch_status(lua_State *L) {
    char out[512];int n=accept_ui()?motion_watch_status(out,sizeof(out)):0;
    if(n) p_lua_pushlstring(L,out,(size_t)n);else p_lua_pushnil(L);return 1;
}
static int lua_nav_params_init(lua_State *L) {p_lua_pushnumber(L,nav_params_arm());return 1;}
static int lua_nav_player(lua_State *L) {p_lua_pushnumber(L,nav_player_arm());return 1;}
static int lua_ship_sound_rng(lua_State *L) {
    size_t length=0;const char *mode=p_lua_tolstring(L,1,&length);
    int m=mode && length==5 && !memcmp(mode,"split",5)?SS_SPLIT:mode && length==7 && !memcmp(mode,"observe",7)?SS_OBSERVE:SS_OFF;
    p_lua_pushnumber(L,m!=SS_OFF && ss_arm(m));return 1;
}
static int lua_player_timer(lua_State *L) {p_lua_pushnumber(L,pt_arm());return 1;}
static int lua_warp_rng(lua_State *L) {
    size_t length=0;const char *mode=p_lua_tolstring(L,1,&length);
    int m=mode && length==5 && !memcmp(mode,"split",5)?WR_SPLIT:mode && length==7 && !memcmp(mode,"observe",7)?WR_OBSERVE:WR_OFF;
    p_lua_pushnumber(L,m!=WR_OFF && wr_arm(m));return 1;
}
/* gate.solver_init(mode, cats): X4's simulation objects start from zero bytes (lockstep_solver_init.h; mode 1 zero,
 * 2 measure, 3 cross, 4 verify); 1, 0 refused. */
static int lua_solver_init(lua_State *L) {
    unsigned skip=0;const int m=sinit_call_form(p_lua_tonumber(L,1),p_lua_tonumber(L,5),&skip);   /* no arguments: rk22's form */
    double c=p_lua_tonumber(L,2);if(!isfinite(c) || c<1 || c>255 || floor(c)!=c) c=255;
    double fill=p_lua_tonumber(L,6);if(!isfinite(fill) || fill<1 || fill>255 || floor(fill)!=fill) fill=SINIT_MEASURE_FILL;
    {const double lo=p_lua_tonumber(L,3),hi=p_lua_tonumber(L,4);   /* a diagnostic: the site indices measure/cross apply to */
     if(!sinit_armed && isfinite(lo) && isfinite(hi) && lo>=0 && hi>lo && hi<=SINIT_SITES) {sinit_only_lo=(unsigned)lo;sinit_only_hi=(unsigned)hi;}}
    p_lua_pushnumber(L,m!=SINIT_OFF && sinit_arm(m,stats.slot,(unsigned)c,skip,(unsigned)fill));return 1;
}
/* gate.solver_init_site(i): a site's counts ("" none yet), nil past the last site. */
static int lua_solver_init_site(lua_State *L) {
    const double index=p_lua_tonumber(L,1);static char out[256];int n=-1;
    if(accept_ui() && isfinite(index) && index>=0 && floor(index)==index) n=sinit_site_text((unsigned)index,out,sizeof(out));
    if(n>=0) p_lua_pushlstring(L,out,(size_t)n);else p_lua_pushnil(L);return 1;
}
static int lua_solver_init_row(lua_State *L) {
    const double index=p_lua_tonumber(L,1);static char out[512];int n=0;
    if(accept_ui() && isfinite(index) && index>=0 && floor(index)==index) n=sinit_row_text((unsigned)index,out,sizeof(out));
    if(n) p_lua_pushlstring(L,out,(size_t)n);else p_lua_pushnil(L);return 1;
}
static int lua_solver_init_status(lua_State *L) {
    char out[512];int n=accept_ui()?sinit_status(out,sizeof(out)):0;
    if(n) p_lua_pushlstring(L,out,(size_t)n);else p_lua_pushnil(L);return 1;
}
/* gate.island_order(): the velocity solve's contact sort keyed alike on every client (lockstep_island_order.h); 1, 0 refused. */
static int lua_island_order(lua_State *L) {p_lua_pushnumber(L,iorder_arm());return 1;}
static int lua_island_order_status(lua_State *L) {
    char out[384];out[0]=0;int n=srow_done("island_order_status",out,sizeof(out),accept_ui()?iorder_status(out,sizeof(out)):0);
    if(n) p_lua_pushlstring(L,out,(size_t)n);else p_lua_pushnil(L);return 1;
}
/* gate.code_protect_status(): the page-protection counts (lockstep_code_protect.h; the probe's CODE_PROTECT_STOP). */
static int lua_code_protect_status(lua_State *L) {
    char out[768];int n=accept_ui()?code_protect_status(out,sizeof(out)):0;
    if(n) p_lua_pushlstring(L,out,(size_t)n);else p_lua_pushnil(L);return 1;
}
/* Stack walks through the stub pages (lockstep_unwind.h). gate.unwind_status(): the walker's counts and the entries;
 * gate.unwind_row(i): entry i (from 0) or nil; gate.unwind_compare(): native_gate_unwind_compare, every stack test also
 * decided on RtlCaptureStackBackTrace's walk (1); gate.unwind_audit(): native_gate_unwind_audit, the executable private
 * regions now (their number); gate.unwind_audit_row(i): row i (from 0) of them, nil past the last. */
static int lua_unwind_status(lua_State *L) {
    char out[512];out[0]=0;int n=srow_done("unwind_status",out,sizeof(out),accept_ui()?unwind_status(out,sizeof(out)):0);
    if(n) p_lua_pushlstring(L,out,(size_t)n);else p_lua_pushnil(L);return 1;
}
static int lua_unwind_row(lua_State *L) {
    const double index=p_lua_tonumber(L,1);static char out[1024];
    const int n=accept_ui() && isfinite(index) && index>=0 && floor(index)==index?unwind_row((unsigned)index,out,sizeof(out)):0;
    if(n) p_lua_pushlstring(L,out,(size_t)n);else p_lua_pushnil(L);return 1;
}
static int lua_unwind_compare(lua_State *L) {
    if(!accept_ui()) {p_lua_pushnumber(L,0);return 1;}
    InterlockedExchange(&unwind_compare_on,1);p_lua_pushnumber(L,1);return 1;
}
/* gate.unwind_fast(n): the kept unwinds (lockstep_unwind.h): 0 off (every frame by the full unwind), 1 on with every 256th
 * walk compared (the gate's own value), 2 every walk compared (native_gate_unwind_fast='verify'). 1 taken. */
static int lua_unwind_fast(lua_State *L) {
    const double n=p_lua_tonumber(L,1);const int ok=accept_ui() && (n==0 || n==1 || n==2);
    if(ok) InterlockedExchange(&unwind_fast_mode,(LONG)n);
    p_lua_pushnumber(L,ok);return 1;
}
static int lua_unwind_audit(lua_State *L) {p_lua_pushnumber(L,accept_ui()?unwind_audit_scan():0);return 1;}
static int lua_unwind_audit_row(lua_State *L) {
    const double index=p_lua_tonumber(L,1);static char out[1024];
    const int n=accept_ui() && isfinite(index) && index>=0 && floor(index)==index?unwind_audit_row((unsigned)index,out,sizeof(out)):0;
    if(n) p_lua_pushlstring(L,out,(size_t)n);else p_lua_pushnil(L);return 1;
}
/* gate.contact_orient('on'|'observe'|'reverse'): contact pairs' bodies in the portable order (lockstep_contact_orient.h); 1, 0 refused. */
static int lua_contact_orient(lua_State *L) {
    size_t length=0;const char *mode=p_lua_tolstring(L,1,&length);
    const int m=mode && length==2 && !memcmp(mode,"on",2)?CORIENT_ON:mode && length==7 && !memcmp(mode,"observe",7)?CORIENT_OBSERVE:
        mode && length==7 && !memcmp(mode,"reverse",7)?CORIENT_REVERSE:CORIENT_OFF;
    p_lua_pushnumber(L,m!=CORIENT_OFF && corient_arm(m));return 1;
}
static int lua_contact_orient_status(lua_State *L) {
    char out[1536];out[0]=0;int n=srow_done("contact_orient_status",out,sizeof(out),accept_ui()?corient_status(out,sizeof(out)):0);
    if(n) p_lua_pushlstring(L,out,(size_t)n);else p_lua_pushnil(L);return 1;
}
/* gate.constraint_diag(): CONSTRAINT rows of the fixture's contact constraints (lockstep_constraint_trace.h); 1, 0 refused.
 * gate.constraint(i): 0 the rows held, 1.. a row's text; gate.constraint_clear() between ticks; gate.constraint_status(). */
static int lua_constraint_diag(lua_State *L) {p_lua_pushnumber(L,iorder_trace_arm());return 1;}
static int lua_constraint(lua_State *L) {
    const double index=p_lua_tonumber(L,1);
    if(GetCurrentThreadId()!=ui_thread || !isfinite(index) || index<0 || floor(index)!=index) {p_lua_pushnil(L);return 1;}
    if(index==0) {p_lua_pushnumber(L,ctrace_rows_held());return 1;}
    static char out[8192];const int n=ctrace_row_text((uint64_t)index,out,sizeof(out));
    if(n) p_lua_pushlstring(L,out,(size_t)n);else p_lua_pushnil(L);
    return 1;
}
static int lua_constraint_clear(lua_State *L) {
    const int ok=GetCurrentThreadId()==ui_thread;if(ok) ctrace_clear();
    p_lua_pushnumber(L,ok);return 1;
}
static int lua_fit_rows(lua_State *L) {
    const double first=p_lua_tonumber(L,1),last=p_lua_tonumber(L,2);
    p_lua_pushnumber(L,accept_ui() && isfinite(first) && isfinite(last) && first>=1 && last>=first && floor(first)==first &&
        floor(last)==last && fitw_arm((uint64_t)first,(uint64_t)last));return 1;
}
static int lua_fit_row(lua_State *L) {
    const double index=p_lua_tonumber(L,1);static char out[FIT_ARGS*(4*FIT_BYTES+8)+96];int n=0;
    if(accept_ui() && isfinite(index) && index>=0 && floor(index)==index) n=fit_text((uint64_t)index,out,sizeof(out));
    if(n) p_lua_pushlstring(L,out,(size_t)n);else p_lua_pushnil(L);return 1;
}
static int lua_fit_status(lua_State *L) {
    char out[256];const int n=accept_ui()?fitw_status(out,sizeof(out)):0;
    if(n) p_lua_pushlstring(L,out,(size_t)n);else p_lua_pushnil(L);return 1;
}
static int lua_bank_watch(lua_State *L) {
    size_t length=0;const char *text=p_lua_tolstring(L,1,&length);const double first=p_lua_tonumber(L,2),last=p_lua_tonumber(L,3);
    uint64_t id=0;int ok=accept_ui() && text && length==16 && !bw_configured && !bw_armed && isfinite(first) && isfinite(last) &&
        first>=1 && last>=first && last-first<=60 && floor(first)==first && floor(last)==last;
    for(size_t i=0;ok && i<16;i++) {const char c=text[i];ok=(c>='0' && c<='9') || (c>='a' && c<='f');id=id*16+(uint64_t)(c<='9'?c-'0':c-'a'+10);}
    if(ok) {bw_saved=id;bw_first=(uint64_t)first;bw_last=(uint64_t)last;bw_count=0;bw_configured=1;bw_stage="configured";}
    else if(accept_ui() && bw_configured && text && length==16) {   /* the probe's second arming pass: the same watch again */
        uint64_t again=0;for(size_t i=0;i<16;i++) {const char c=text[i];again=again*16+(uint64_t)(c<='9'?c-'0':c-'a'+10);}
        ok=again==bw_saved && (uint64_t)first==bw_first && (uint64_t)last==bw_last;
    }
    p_lua_pushnumber(L,ok);return 1;
}
static int lua_bank_watch_row(lua_State *L) {
    const double index=p_lua_tonumber(L,1);char out[160];int n=0;
    if(accept_ui() && isfinite(index) && index>=0 && floor(index)==index) n=bw_text((uint64_t)index,out,sizeof(out));
    if(n) p_lua_pushlstring(L,out,(size_t)n);else p_lua_pushnil(L);return 1;
}
static int lua_bank_watch_status(lua_State *L) {
    char out[256];const int n=accept_ui()?bw_status(out,sizeof(out)):0;
    if(n) p_lua_pushlstring(L,out,(size_t)n);else p_lua_pushnil(L);return 1;
}
/* body_watch(saved ID as 16 hex, which, first, last) (lockstep_body_watch_win.h). */
static int lua_body_watch(lua_State *L) {
    size_t length=0;const char *text=p_lua_tolstring(L,1,&length);
    const double which=p_lua_tonumber(L,2),first=p_lua_tonumber(L,3),last=p_lua_tonumber(L,4);
    uint64_t id=0;int ok=accept_ui() && text && length==16 && isfinite(which) && floor(which)==which && which>=0 && which<=2 &&
        isfinite(first) && isfinite(last) && first>=1 && floor(first)==first && floor(last)==last && last<=1e9;
    for(size_t i=0;ok && i<16;i++) {const char c=text[i];ok=(c>='0' && c<='9') || (c>='a' && c<='f');id=id*16+(uint64_t)(c<='9'?c-'0':c-'a'+10);}
    p_lua_pushnumber(L,ok && bdw_configure(id,(unsigned)which,(uint64_t)first,(uint64_t)last));return 1;
}
static int lua_body_watch_row(lua_State *L) {
    const double index=p_lua_tonumber(L,1);char out[320];int n=0;
    if(accept_ui() && isfinite(index) && index>=0 && floor(index)==index) n=bdw_text((uint64_t)index,out,sizeof(out));
    if(n) p_lua_pushlstring(L,out,(size_t)n);else p_lua_pushnil(L);return 1;
}
static int lua_body_watch_status(lua_State *L) {
    char out[256];const int n=accept_ui()?bdw_status(out,sizeof(out)):0;
    if(n) p_lua_pushlstring(L,out,(size_t)n);else p_lua_pushnil(L);return 1;
}
/* health_watch(i, first, last[, exec]): world hash watch i's hull and shield writes, or with exec (a 9.00 RVA) an execute
 * trap there for that object plus its hull writes (lockstep_health_watch_win.h, diagnostic). */
static int lua_health_watch(lua_State *L) {
    const double index=p_lua_tonumber(L,1),first=p_lua_tonumber(L,2),last=p_lua_tonumber(L,3),exec=p_lua_tonumber(L,4);
    const int ok=accept_ui() && isfinite(index) && floor(index)==index && index>=1 && index<=64 && isfinite(first) && isfinite(last) &&
        first>=1 && floor(first)==first && floor(last)==last && last<=1e9 && isfinite(exec) && exec>=0 && exec<0x6fa9000 && floor(exec)==exec;
    p_lua_pushnumber(L,ok && hlw_configure((unsigned)index-1,(uint64_t)first,(uint64_t)last,(uint32_t)exec));return 1;
}
static int lua_health_watch_tick(lua_State *L) {
    const double tick=p_lua_tonumber(L,1);
    if(accept_ui() && isfinite(tick) && tick>=0 && floor(tick)==tick) hlw_tick((uint64_t)tick);
    char out[256];const int n=hlw_status(out,sizeof(out));
    if(n) p_lua_pushlstring(L,out,(size_t)n);else p_lua_pushnil(L);return 1;
}
static int lua_health_watch_row(lua_State *L) {
    const double index=p_lua_tonumber(L,1);char out[1024];int n=0;
    if(accept_ui() && isfinite(index) && index>=0 && floor(index)==index) n=hlw_text((uint64_t)index,out,sizeof(out));
    if(n) p_lua_pushlstring(L,out,(size_t)n);else p_lua_pushnil(L);return 1;
}
static int lua_health_watch_status(lua_State *L) {
    char out[256];const int n=accept_ui()?hlw_status(out,sizeof(out)):0;
    if(n) p_lua_pushlstring(L,out,(size_t)n);else p_lua_pushnil(L);return 1;
}
static int lua_constraint_status(lua_State *L) {
    char out[200];const int n=accept_ui()?ctrace_status(out,sizeof(out)):0;
    if(n) p_lua_pushlstring(L,out,(size_t)n);else p_lua_pushnil(L);return 1;
}
static int lua_warp_rng_status(lua_State *L) {
    char out[640];out[0]=0;int n=srow_done("warp_rng_status",out,sizeof(out),accept_ui()?wr_status(out,sizeof(out)):0);
    if(n) p_lua_pushlstring(L,out,(size_t)n);else p_lua_pushnil(L);return 1;
}
static int lua_transition_rows(lua_State *L) {p_lua_pushnumber(L,trr_arm());return 1;}
static int lua_transition_rows_status(lua_State *L) {
    char out[256];int n=accept_ui()?trr_status(out,sizeof(out)):0;
    if(n) p_lua_pushlstring(L,out,(size_t)n);else p_lua_pushnil(L);return 1;
}
static int lua_transition_row(lua_State *L) {
    double index=p_lua_tonumber(L,1);char out[384];int n=0;
    if(accept_ui() && isfinite(index) && index>=0 && index<9007199254740992.0 && floor(index)==index) n=trr_row((uint64_t)index,out,sizeof(out));
    if(n) p_lua_pushlstring(L,out,(size_t)n);else p_lua_pushnil(L);return 1;
}
static int lua_tempzone_order(lua_State *L) {
    size_t length=0;const char *mode=p_lua_tolstring(L,1,&length);
    int m=mode && length==5 && !memcmp(mode,"order",5)?TZ_ORDER:mode && length==7 && !memcmp(mode,"observe",7)?TZ_OBSERVE:TZ_OFF;
    p_lua_pushnumber(L,m!=TZ_OFF && tz_arm(m,path_options));return 1;
}
/* gate.tempzone_record(): native_gate_tempzone_record, right after gate.tempzone_order('order') (lockstep_tempzone_order.h). */
static int lua_tempzone_record(lua_State *L) {
    p_lua_pushnumber(L,tz_record_arm());
    return 1;
}
/* gate.tempzone_live(): native_gate_tempzone_live, right after gate.tempzone_order('order') (lockstep_tempzone_order.h). */
static int lua_tempzone_live(lua_State *L) {
    p_lua_pushnumber(L,tz_live_arm());
    return 1;
}
static int lua_tempzone_order_status(lua_State *L) {
    char out[1536];   /* with the live and record fields: about 1150 characters at the widest values */
    int n=0;out[0]=0;
    if(accept_ui()) {
        n=srow_done("tempzone_order_status",out,sizeof(out),tz_status(out,sizeof(out)));
    }
    if(n) {
        p_lua_pushlstring(L,out,(size_t)n);
    }
    else {
        p_lua_pushnil(L);
    }
    return 1;
}
static int lua_tempzone_order_row(lua_State *L) {
    double index=p_lua_tonumber(L,1);char out[384];int n=0;
    if(accept_ui() && isfinite(index) && index>=0 && index<9007199254740992.0 && floor(index)==index) n=tz_row((uint64_t)index,out,sizeof(out));
    if(n) p_lua_pushlstring(L,out,(size_t)n);else p_lua_pushnil(L);return 1;
}
static int lua_warp_rng_row(lua_State *L) {
    double index=p_lua_tonumber(L,1);char out[2048];int n=0; /* a watch row with its frame, own/up and rel: about 1450 characters */
    if(accept_ui() && isfinite(index) && index>=0 && index<9007199254740992.0 && floor(index)==index) n=wr_row((uint64_t)index,out,sizeof(out));
    if(n) p_lua_pushlstring(L,out,(size_t)n);else p_lua_pushnil(L);return 1;
}
/* hazard_check(): the player's hazard check and its warning click on the tick grid (lockstep_hazard_check.h; every
 * client; UI thread, before the first admitted frame, after player_timer). */
static int lua_hazard_check(lua_State *L) {p_lua_pushnumber(L,hzc_arm());return 1;}
static int lua_hazard_check_status(lua_State *L) {
    char out[1024];out[0]=0;int n=srow_done("hazard_check_status",out,sizeof(out),accept_ui()?hzc_status(out,sizeof(out)):0);
    if(n) p_lua_pushlstring(L,out,(size_t)n);else p_lua_pushnil(L);return 1;
}
static int lua_player_timer_status(lua_State *L) {
    char out[512];out[0]=0;int n=srow_done("player_timer_status",out,sizeof(out),accept_ui()?pt_status(out,sizeof(out)):0);
    if(n) p_lua_pushlstring(L,out,(size_t)n);else p_lua_pushnil(L);return 1;
}
static int lua_ship_sound_rng_status(lua_State *L) {
    char out[512];out[0]=0;int n=srow_done("ship_sound_rng_status",out,sizeof(out),accept_ui()?ss_status(out,sizeof(out)):0);
    if(n) p_lua_pushlstring(L,out,(size_t)n);else p_lua_pushnil(L);return 1;
}
/* gate.move_rng(1): the station people's and the signal leaks' Moves on their own RNG word (lockstep_move_rng.h). */
static int lua_move_rng(lua_State *L) {
    double on=p_lua_tonumber(L,1);
    p_lua_pushnumber(L,accept_ui() && on==1 && mrng_arm());return 1;
}
static int lua_move_rng_rows(lua_State *L) {p_lua_pushnumber(L,accept_ui() && mrng_rows_arm());return 1;}
static int lua_move_rng_row(lua_State *L) {
    double index=p_lua_tonumber(L,1);char out[256];int n=0;
    if(accept_ui() && isfinite(index) && index>=0 && index<9007199254740992.0 && floor(index)==index) n=mrng_row_text((uint64_t)index,out,sizeof(out));
    if(n) p_lua_pushlstring(L,out,(size_t)n);else p_lua_pushnil(L);return 1;
}
static int lua_body_clock_rows(lua_State *L) {p_lua_pushnumber(L,accept_ui() && bclk_arm(1,0));return 1;}
/* gate.body_clock(1): the station people's animation times from the simulation's clock (lockstep_move_rng.h). */
static int lua_body_clock(lua_State *L) {
    double on=p_lua_tonumber(L,1);
    p_lua_pushnumber(L,accept_ui() && on==1 && bclk_arm(0,1));return 1;
}
/* gate.body_clock_observe(1): animations without a noted play answered by the simulation's clock too (lockstep_move_rng.h). */
static int lua_body_clock_observe(lua_State *L) {
    double on=p_lua_tonumber(L,1);
    const int ok=accept_ui() && on==1 && bclk_installed && InterlockedCompareExchange(&bclk_clock_on,0,0);
    if(ok) InterlockedExchange(&bclk_observe_on,1);
    p_lua_pushnumber(L,ok);return 1;
}
/* gate.body_clock_load(1 observe | 2 on): an animation X4 started at the load ends at the session's load time plus its
 * length on every client (lockstep_move_rng.h bclk_load_rule); needs body_clock and body_clock_observe. */
static int lua_body_clock_load(lua_State *L) {
    double mode=p_lua_tonumber(L,1);
    p_lua_pushnumber(L,accept_ui() && (mode==1 || mode==2) && bclk_load_arm((int)mode));return 1;
}
static int lua_body_clock_row(lua_State *L) {
    double index=p_lua_tonumber(L,1);char out[256];int n=0;
    if(accept_ui() && isfinite(index) && index>=0 && index<9007199254740992.0 && floor(index)==index) n=bclk_row_text((uint64_t)index,out,sizeof(out));
    if(n) p_lua_pushlstring(L,out,(size_t)n);else p_lua_pushnil(L);return 1;
}
/* gate.ui_holds(1): what a client's UI refers to holds no temporary component in the simulation (lockstep_ui_holds.h). */
static int lua_ui_holds(lua_State *L) {
    double on=p_lua_tonumber(L,1);
    p_lua_pushnumber(L,accept_ui() && on==1 && uih_arm());return 1;
}
/* gate.foot_figure_own(id): this client's own player's stand-in figure (0: none), not drawn here (lockstep_foot_figure.h). */
static int lua_foot_figure_own(lua_State *L) {
    double id=p_lua_tonumber(L,1);
    p_lua_pushnumber(L,accept_ui() && isfinite(id) && id>=0 && id<9007199254740992.0 && floor(id)==id && ffig_own((uint64_t)id));return 1;
}
static int lua_foot_figure_status(lua_State *L) {
    char out[160];int n=accept_ui()?ffig_status(out,sizeof(out)):0;
    if(n) p_lua_pushlstring(L,out,(size_t)n);else p_lua_pushnil(L);return 1;
}
/* gate.map_specs(1) block, (2) observe: a client's map asks for no view-cache publication of its own (lockstep_map_specs.h). */
static int lua_map_specs(lua_State *L) {
    double mode=p_lua_tonumber(L,1);
    p_lua_pushnumber(L,accept_ui() && (mode==1 || mode==2) && mspec_arm((int)mode));return 1;
}
/* gate.head_own(1) on, (2) observe: the camera's cockpit head is this client's own player's (lockstep_head_own.h). */
/* gate.timed_sweep(1) on, (2) observe: an object's timed influences are swept by the simulation alone (lockstep_timed_sweep.h). */
static int lua_timed_sweep(lua_State *L) {
    double mode=p_lua_tonumber(L,1);
    p_lua_pushnumber(L,accept_ui() && (mode==1 || mode==2) && tsw_arm((int)mode));return 1;
}
static int lua_timed_sweep_status(lua_State *L) {
    char out[384];out[0]=0;int n=srow_done("timed_sweep_status",out,sizeof(out),accept_ui()?tsw_status(out,sizeof(out)):0);
    if(n) p_lua_pushlstring(L,out,(size_t)n);else p_lua_pushnil(L);return 1;
}
static int lua_timed_sweep_row(lua_State *L) {
    double index=p_lua_tonumber(L,1);char out[256];int n=index>=0?tsw_row_text((uint64_t)index,out,sizeof(out)):0;
    if(n) p_lua_pushlstring(L,out,(size_t)n);else p_lua_pushnil(L);return 1;
}
/* gate.ctl_setpoint(1) on, (2) observe: a change of input device (pad / mouse) puts no throttle setpoint into the simulation
 * (lockstep_ctl_setpoint.h). gate.ctl_setpoint_status(). gate.pilot_ctl_flip([value]): test only, X4's own setter of
 * "controller active" on this client (no value: the other one); the new value, or -1. */
static int lua_ctl_setpoint(lua_State *L) {
    double mode=p_lua_tonumber(L,1);
    p_lua_pushnumber(L,accept_ui() && (mode==1 || mode==2) && ctls_arm((int)mode));return 1;
}
static int lua_ctl_setpoint_status(lua_State *L) {
    char out[320];out[0]=0;int n=srow_done("ctl_setpoint_status",out,sizeof(out),accept_ui()?ctls_status(out,sizeof(out)):0);
    if(n) p_lua_pushlstring(L,out,(size_t)n);else p_lua_pushnil(L);return 1;
}
static int lua_pilot_ctl_flip(lua_State *L) {
    size_t length=0;const double value=p_lua_tolstring(L,1,&length)?p_lua_tonumber(L,1):-1.0;   /* nil: the other one */
    int result=-1;
    if(accept_ui() && stats.active && boot_phase==3 && (value==-1.0 || value==0.0 || value==1.0)) result=ctls_flip((int)value);
    p_lua_pushnumber(L,(double)result);return 1;
}
/* gate.speech_language(path): the launcher's table of the game's English line lengths (the profile's
 * x4ls-speech-lengths.bin) and SpeakNextLine's duration call through it (lockstep_speech_language.h). After the speak timer,
 * before the first tick. 1 armed (a missing table: armed with no entries). gate.speech_language_status(). */
static int lua_speech_language(lua_State *L) {
    const char *path=p_lua_tolstring(L,1,NULL);
    p_lua_pushnumber(L,accept_ui() && slang_arm(path));return 1;
}
static int lua_speech_language_status(lua_State *L) {
    char out[256];out[0]=0;int n=srow_done("speech_language_status",out,sizeof(out),accept_ui()?slang_status(out,sizeof(out)):0);
    if(n) p_lua_pushlstring(L,out,(size_t)n);else p_lua_pushnil(L);return 1;
}
static int lua_head_own(lua_State *L) {
    double mode=p_lua_tonumber(L,1);
    p_lua_pushnumber(L,accept_ui() && (mode==1 || mode==2) && hown_arm((int)mode));return 1;
}
static int lua_head_own_status(lua_State *L) {
    char out[512];out[0]=0;int n=srow_done("head_own_status",out,sizeof(out),accept_ui()?hown_status(out,sizeof(out)):0);
    if(n) p_lua_pushlstring(L,out,(size_t)n);else p_lua_pushnil(L);return 1;
}
/* gate.fpc_base(1) on, (2) observe: the canonical player's eye base is its seat on every client (lockstep_fpc_base.h). */
static int lua_fpc_base(lua_State *L) {
    double mode=p_lua_tonumber(L,1);
    p_lua_pushnumber(L,accept_ui() && (mode==1 || mode==2) && fpcb_arm((int)mode));return 1;
}
static int lua_fpc_base_status(lua_State *L) {
    char out[512];out[0]=0;int n=srow_done("fpc_base_status",out,sizeof(out),accept_ui()?fpcb_status(out,sizeof(out)):0);
    if(n) p_lua_pushlstring(L,out,(size_t)n);else p_lua_pushnil(L);return 1;
}
/* gate.fpc_seat(1) on, (2) observe: a walking player's controller is not seated by this client's own camera
 * (lockstep_fpc_seat.h). */
static int lua_fpc_seat(lua_State *L) {
    double mode=p_lua_tonumber(L,1);
    p_lua_pushnumber(L,accept_ui() && (mode==1 || mode==2) && fpcs_arm((int)mode));return 1;
}
static int lua_fpc_seat_status(lua_State *L) {
    char out[512];out[0]=0;int n=srow_done("fpc_seat_status",out,sizeof(out),accept_ui()?fpcs_status(out,sizeof(out)):0);
    if(n) p_lua_pushlstring(L,out,(size_t)n);else p_lua_pushnil(L);return 1;
}
/* gate.talk_look(1) on, (2) observe; gate.talk_look_rows(); gate.talk_look_row(cursor) -> row, next; gate.talk_look_status()
 * (lockstep_talk_look.h). */
static int lua_talk_look(lua_State *L) {
    double mode=p_lua_tonumber(L,1);
    p_lua_pushnumber(L,accept_ui() && (mode==1 || mode==2) && tlook_arm((int)mode));return 1;
}
static int lua_talk_look_rows(lua_State *L) {p_lua_pushnumber(L,accept_ui() && tlook_rows_arm());return 1;}
static int lua_talk_look_row(lua_State *L) {
    char out[400];double cursor=p_lua_tonumber(L,1);uint64_t next=0;
    int n=accept_ui() && isfinite(cursor) && cursor>=0 && floor(cursor)==cursor?tlook_row_text((uint64_t)cursor,out,sizeof(out),&next):0;
    if(!n) {p_lua_pushnil(L);return 1;}
    p_lua_pushlstring(L,out,(size_t)n);p_lua_pushnumber(L,(double)next);return 2;
}
static int lua_talk_look_status(lua_State *L) {
    char out[512];out[0]=0;int n=srow_done("talk_look_status",out,sizeof(out),accept_ui()?tlook_status(out,sizeof(out)):0);
    if(n) p_lua_pushlstring(L,out,(size_t)n);else p_lua_pushnil(L);return 1;
}
/* gate.local_audio(1[, alert]): music, the collect sound and the attack alert of this client's own player
 * (lockstep_local_audio.h); alert 1: players 2..N's own attack alert too (native_gate_attack_alert). */
static int lua_local_audio(lua_State *L) {
    if(!laud_installed) laud_alert_on=p_lua_tonumber(L,2)==1.0;
    p_lua_pushnumber(L,p_lua_tonumber(L,1)==1.0 && accept_ui() && laud_arm());return 1;
}
static int lua_local_audio_status(lua_State *L) {
    char out[512];out[0]=0;int n=srow_done("local_audio_status",out,sizeof(out),accept_ui()?laud_status(out,sizeof(out)):0);
    if(n) p_lua_pushlstring(L,out,(size_t)n);else p_lua_pushnil(L);return 1;
}
static int lua_map_specs_status(lua_State *L) {
    char out[1280];out[0]=0;int n=srow_done("map_specs_status",out,sizeof(out),accept_ui()?mspec_status(out,sizeof(out)):0);
    if(n) p_lua_pushlstring(L,out,(size_t)n);else p_lua_pushnil(L);return 1;
}
/* lockstep_map_fresh.h: gate.map_fresh_wants() what this client's map asked for (ten hex digits each, ','); gate.map_fresh_add(id)
 * X4's refresh of a place (1; 0 it is not here); gate.map_fresh_row(id) the diagnostic's row; the status. */
static uint64_t mfresh_arg(lua_State *L) {
    const double v=p_lua_tonumber(L,1);
    return accept_ui() && isfinite(v) && v>=1 && v<1099511627776.0 && floor(v)==v?(uint64_t)v:0;
}
static int lua_map_fresh_wants(lua_State *L) {
    char out[1024];
    if(accept_ui() && mfresh_wants(out,sizeof(out))) p_lua_pushlstring(L,out,strlen(out));else p_lua_pushnil(L);return 1;
}
static int lua_map_fresh_add(lua_State *L) {
    const uint64_t id=mfresh_arg(L);
    p_lua_pushnumber(L,id && mfresh_add(id));return 1;
}
static int lua_map_fresh_row(lua_State *L) {
    const uint64_t id=mfresh_arg(L);char out[320];int n=id?mfresh_row(id,out,sizeof(out)):0;
    if(n) p_lua_pushlstring(L,out,(size_t)n);else p_lua_pushnil(L);return 1;
}
static int lua_map_fresh_status(lua_State *L) {
    char out[320];out[0]=0;int n=srow_done("map_fresh_status",out,sizeof(out),accept_ui()?mfresh_status(out,sizeof(out)):0);
    if(n) p_lua_pushlstring(L,out,(size_t)n);else p_lua_pushnil(L);return 1;
}
/* gate.view_events(1): a client's view key raises no view event in the simulation (lockstep_view_events.h). */
static int lua_view_events(lua_State *L) {
    double on=p_lua_tonumber(L,1);
    p_lua_pushnumber(L,accept_ui() && on==1 && vev_arm());return 1;
}
static int lua_view_events_status(lua_State *L) {
    char out[192];out[0]=0;int n=srow_done("view_events_status",out,sizeof(out),accept_ui()?vev_status(out,sizeof(out)):0);
    if(n) p_lua_pushlstring(L,out,(size_t)n);else p_lua_pushnil(L);return 1;
}
static int lua_ui_holds_status(lua_State *L) {
    char out[192];out[0]=0;int n=srow_done("ui_holds_status",out,sizeof(out),accept_ui()?uih_status(out,sizeof(out)):0);
    if(n) p_lua_pushlstring(L,out,(size_t)n);else p_lua_pushnil(L);return 1;
}
static int lua_move_rng_status(lua_State *L) {
    char out[2048];out[0]=0;int n=srow_done("move_rng_status",out,sizeof(out),accept_ui()?mrng_status(out,sizeof(out)):0);
    if(n) p_lua_pushlstring(L,out,(size_t)n);else p_lua_pushnil(L);return 1;
}
static int lua_command_order(lua_State *L) {
    size_t length=0;const char *mode=p_lua_tolstring(L,1,&length);
    int m=mode && length==7 && !memcmp(mode,"observe",7)?CO_OBSERVE:mode && length==4 && !memcmp(mode,"sort",4)?CO_SORT:CO_OFF;
    p_lua_pushnumber(L,m!=CO_OFF && co_arm(m,path_options));return 1;
}
static int lua_command_order_rows(lua_State *L) {p_lua_pushnumber(L,co_trace_arm());return 1;}
static int lua_command_order_status(lua_State *L) {
    char out[1024];out[0]=0;int n=srow_done("command_order_status",out,sizeof(out),accept_ui()?co_status(out,sizeof(out)):0);
    if(n) p_lua_pushlstring(L,out,(size_t)n);else p_lua_pushnil(L);return 1;
}
static int lua_command_order_row(lua_State *L) {
    double index=p_lua_tonumber(L,1);char out[1024];int n=0;
    if(accept_ui() && isfinite(index) && index>=0 && index<9007199254740992.0 && floor(index)==index) n=co_row_text((uint64_t)index,out,sizeof(out));
    if(n) p_lua_pushlstring(L,out,(size_t)n);else p_lua_pushnil(L);return 1;
}
static int lua_nav_player_status(lua_State *L) {
    char out[512];out[0]=0;int n=srow_done("nav_player_status",out,sizeof(out),accept_ui()?nav_player_status(out,sizeof(out)):0);
    if(n) p_lua_pushlstring(L,out,(size_t)n);else p_lua_pushnil(L);return 1;
}
static int lua_attention_all(lua_State *L) {p_lua_pushnumber(L,attention_all_arm());return 1;}
static int lua_attention_all_status(lua_State *L) {
    char out[512];out[0]=0;int n=srow_done("attention_all_status",out,sizeof(out),accept_ui()?attention_all_status(out,sizeof(out)):0);
    if(n) p_lua_pushlstring(L,out,(size_t)n);else p_lua_pushnil(L);return 1;
}
static int lua_nav_cadence_status(lua_State *L) {
    char out[6144];out[0]=0;int n=srow_done("nav_cadence_status",out,sizeof(out),accept_ui()?nav_cadence_status(out,sizeof(out)):0);
    if(n) p_lua_pushlstring(L,out,(size_t)n);else p_lua_pushnil(L);return 1;
}
static int lua_view_points(lua_State *L) {
    size_t length=0;const char *mode=p_lua_tolstring(L,1,&length);
    int m=mode && length==7 && !memcmp(mode,"players",7)?VIEW_PLAYERS:
          mode && length==7 && !memcmp(mode,"observe",7)?VIEW_OBSERVE:VIEW_OFF;
    p_lua_pushnumber(L,m!=VIEW_OFF && view_arm(m));return 1;
}
static int lua_view_points_frame(lua_State *L) {
    double tick=p_lua_tonumber(L,1);
    p_lua_pushnumber(L,isfinite(tick) && tick>=1 && tick<9007199254740992.0 && floor(tick)==tick && view_frame((uint64_t)tick));return 1;
}
static int lua_view_points_rows(lua_State *L) {p_lua_pushnumber(L,view_rows_arm());return 1;}
static int lua_view_points_triggers(lua_State *L) {
    size_t length=0;const char *mode=p_lua_tolstring(L,1,&length);
    int m=mode && length==5 && !memcmp(mode,"block",5)?VIEW_TRIGGER_BLOCK:
          mode && length==7 && !memcmp(mode,"observe",7)?VIEW_TRIGGER_OBSERVE:VIEW_TRIGGER_OFF;
    p_lua_pushnumber(L,m!=VIEW_TRIGGER_OFF && view_triggers_arm(m));return 1;
}
/* gate.scan_long(1): native_gate_scan_long, lockstep_scan_long.h. */
static int lua_scan_long(lua_State *L) {p_lua_pushnumber(L,p_lua_tonumber(L,1)==1.0 && accept_ui() && scl_arm());return 1;}
/* gate.scan_long_look(): this client's own charge as its screen shows it (lockstep_scan_long.h scl_look). */
static int lua_scan_long_look(lua_State *L) {
    char text[192];double now=0;int n=0;
    if(accept_ui() && pnat_fn.time && pnat_fn.time(&now)) n=scl_look(text,sizeof(text),stats.slot,now);
    if(n>0 && (size_t)n<sizeof(text)) p_lua_pushlstring(L,text,(size_t)n);else p_lua_pushnil(L);
    return 1;
}
static int lua_scan_long_status(lua_State *L) {
    char text[1536];text[0]=0;int n=srow_done("scan_long_status",text,sizeof(text),scl_status(text,sizeof(text)));
    if(n>0) p_lua_pushlstring(L,text,(size_t)n);else p_lua_pushnil(L);
    return 1;
}
/* gate.scan_mode(1[, hud]): native_gate_scan_mode, lockstep_scan_mode.h; hud 1: the scan on its own player's screen
 * (native_gate_scan_mode_hud). */
static int lua_scan_mode(lua_State *L) {
    if(!scm_armed) scm_hud_wanted=p_lua_tonumber(L,2)==1.0;
    p_lua_pushnumber(L,p_lua_tonumber(L,1)==1.0 && accept_ui() && scm_arm());return 1;
}
/* gate.seta(rule[, skip]): native_gate_seta, lockstep_seta.h (docs/SETA.md); rule 1 all, 2 majority, 3 host, 4 off; skip:
 * the slots present that never vote (bit k-1: a parked host, a server slot). */
static int lua_seta(lua_State *L) {
    const double rule=p_lua_tonumber(L,1),skip=p_lua_tonumber(L,2);
    p_lua_pushnumber(L,rule>=1.0 && rule<=4.0 && floor(rule)==rule && skip>=0.0 && skip<(double)(1u<<PILOT_SLOTS) && floor(skip)==skip &&
        accept_ui() && seta_arm((int)rule,(unsigned)skip));return 1;
}
/* gate.parked(N): native_gate_parked, lockstep_parked.h. N = 0: no picture; N >= 1: one step of every N is drawn.
 * Armed before the boot as gate.render_frames is (no UI thread yet: 4 Dec, the first live run refused here). */
static int lua_parked(lua_State *L) {p_lua_pushnumber(L,park_configure(p_lua_tonumber(L,1),used));return 1;}
static int lua_parked_status(lua_State *L) {
    char text[256];text[0]=0;int n=srow_done("parked_status",text,sizeof(text),park_status(text,sizeof(text)));
    if(n>0) p_lua_pushlstring(L,text,(size_t)n);else p_lua_pushnil(L);
    return 1;
}
static int lua_seta_status(lua_State *L) {
    char text[768];text[0]=0;int n=srow_done("seta_status",text,sizeof(text),seta_status(text,sizeof(text)));
    if(n>0) p_lua_pushlstring(L,text,(size_t)n);else p_lua_pushnil(L);
    return 1;
}
/* gate.seta_state(): the speed of this step, running (0/1), the present / asking / held slots (masks, bit k-1), the last
 * interruption's slot, reason and tick, the game time, the game seconds run at another speed than 1, the session's rule
 * (1 all, 2 majority, 3 host, 4 off), the last cancel's cause (lockstep_seta.h SETA_CAUSE_*), its slots and tick, the
 * starts refused (the rule off, or X4's conditions), the slots that never vote; nil unarmed. Read in
 * the frame (the boundary that wrote them is the main thread's, the MoveWorker joined). */
static int lua_seta_state(lua_State *L) {
    if(!seta_armed) {p_lua_pushnil(L);return 1;}
    double game=0;read_local(X4P(GAME_RVA),&game,8);
    p_lua_pushnumber(L,seta_speed);p_lua_pushnumber(L,seta_engaged);p_lua_pushnumber(L,seta_present_mask);
    p_lua_pushnumber(L,seta_request_mask);p_lua_pushnumber(L,seta_veto);p_lua_pushnumber(L,(double)seta_last_slot);
    p_lua_pushnumber(L,(double)seta_last_reason);p_lua_pushnumber(L,(double)seta_last_tick);p_lua_pushnumber(L,game);
    p_lua_pushnumber(L,seta_game_fast);p_lua_pushnumber(L,seta_rule);p_lua_pushnumber(L,seta_cause);
    p_lua_pushnumber(L,seta_cause_mask);p_lua_pushnumber(L,(double)seta_cause_tick);p_lua_pushnumber(L,(double)seta_refused);
    p_lua_pushnumber(L,seta_skip);return 16;
}
static int lua_scan_mode_status(lua_State *L) {
    char text[2048];text[0]=0;int n=srow_done("scan_mode_status",text,sizeof(text),scm_status(text,sizeof(text)));
    if(n>0) p_lua_pushlstring(L,text,(size_t)n);else p_lua_pushnil(L);
    return 1;
}
/* gate.scan_start(): this client's player starts the scan of its target, as the scan action of the UI does (a run
 * without a person: the action's key needs the UI to have offered it). 1 = captured for the replay. */
static int lua_scan_start(lua_State *L) {p_lua_pushnumber(L,accept_ui() && scm_scan_script());return 1;}
/* gate.scan_trace(): slot 1's soft target as the receipts met it (lockstep_ui_replay.h). */
static int lua_scan_trace(lua_State *L) {
    char text[1024];int n=uirep_target_trace_text(text,sizeof(text));
    if(n>0) p_lua_pushlstring(L,text,(size_t)n);else p_lua_pushnil(L);
    return 1;
}
/* gate.scan_diag(): what X4's can-scan test finds for this client's player and target, as text (lockstep_scan_mode.h). */
static int lua_scan_diag(lua_State *L) {
    char text[256];int n=accept_ui()?scm_scan_diag(text,sizeof(text)):0;
    if(n>0 && (size_t)n<sizeof(text)) p_lua_pushlstring(L,text,(size_t)n);else p_lua_pushnil(L);
    return 1;
}
/* gate.view_cameras(1): native_gate_view_cameras, lockstep_view_cameras.h. */
static int lua_view_cameras(lua_State *L) {
    int ok=0;
    if(p_lua_tonumber(L,1)==1.0 && accept_ui() && view_lock_ready) {
        EnterCriticalSection(&view_lock);ok=vcam_arm();LeaveCriticalSection(&view_lock);
    }
    p_lua_pushnumber(L,ok);return 1;
}
/* gate.view_cameras_animated(1) (native_gate_view_cameras_animated): CameraAnimated shots are noted as camera shots are
 * (lockstep_view_cameras.h). After gate.view_cameras(1), before the first tick. */
static int lua_view_cameras_animated(lua_State *L) {
    int ok=0;
    if(p_lua_tonumber(L,1)==1.0 && accept_ui() && view_lock_ready) {
        EnterCriticalSection(&view_lock);ok=vcam_animated_arm();LeaveCriticalSection(&view_lock);
    }
    p_lua_pushnumber(L,ok);return 1;
}
static int lua_view_cameras_status(lua_State *L) {
    char text[512];int n=0;text[0]=0;
    if(view_lock_ready) {EnterCriticalSection(&view_lock);n=vcam_status(text,sizeof(text));LeaveCriticalSection(&view_lock);}
    else n=vcam_status(text,sizeof(text));
    n=srow_done("view_cameras_status",text,sizeof(text),n);
    if(n>0) p_lua_pushlstring(L,text,(size_t)n);else p_lua_pushnil(L);
    return 1;
}
/* gate.view_points_ui('block'|'observe'): native_gate_view_ui, lockstep_view_points.h. */
static int lua_view_points_ui(lua_State *L) {
    size_t length=0;const char *mode=p_lua_tolstring(L,1,&length);
    int m=mode && length==5 && !memcmp(mode,"block",5)?VIEW_UI_BLOCK:
          mode && length==7 && !memcmp(mode,"observe",7)?VIEW_UI_OBSERVE:VIEW_UI_OFF;
    p_lua_pushnumber(L,m!=VIEW_UI_OFF && view_ui_arm(m));return 1;
}
static int lua_view_points_source(lua_State *L) {
    size_t length=0;const char *name=p_lua_tolstring(L,1,&length);char text[8]={0};
    int ok=name && length>0 && length<sizeof(text);if(ok) memcpy(text,name,length);
    p_lua_pushnumber(L,ok && view_source_arm(text));return 1;
}
/* gate.first_wait(ms): the first permit's wait (first_wait_ms), 1000..FIRST_WAIT_MAX_MS, before gate.start only (armed
 * at load like step_watch: no accept_ui); 1 set. */
static int lua_first_wait(lua_State *L) {
    double ms=p_lua_tonumber(L,1);int ok=!used && isfinite(ms) && ms>=1000 && ms<=FIRST_WAIT_MAX_MS && floor(ms)==ms;
    if(ok) first_wait_ms=(unsigned)ms;
    p_lua_pushnumber(L,ok?1.0:0.0);return 1;
}
/* gate.step_watch(ms) / _status(): native_gate_step_watch, lockstep_step_watch.h. Process-wide like the crash note:
 * armed at load, before gate.start names the UI thread, so neither asks accept_ui. */
static int lua_step_watch(lua_State *L) {
    double ms=p_lua_tonumber(L,1);
    p_lua_pushnumber(L,isfinite(ms) && ms>=500 && ms<=600000 && floor(ms)==ms && swatch_arm((unsigned)ms));return 1;
}
static int lua_step_watch_status(lua_State *L) {
    char out[384];int n=swatch_status(out,sizeof(out));
    if(n) p_lua_pushlstring(L,out,(size_t)n);else p_lua_pushnil(L);return 1;
}
/* gate.sample_profile(ms) / _status() / _row(i): native_gate_sample_profile, lockstep_sample_profile.h. */
static int lua_sample_profile(lua_State *L) {
    double ms=p_lua_tonumber(L,1);
    p_lua_pushnumber(L,isfinite(ms) && ms>=1 && ms<=50 && floor(ms)==ms && sprof_arm((unsigned)ms));return 1;
}
static int lua_sample_profile_status(lua_State *L) {
    char out[768];out[0]=0;int n=srow_done("sample_profile_status",out,sizeof(out),accept_ui()?sprof_status(out,sizeof(out)):0);
    if(n) p_lua_pushlstring(L,out,(size_t)n);else p_lua_pushnil(L);return 1;
}
/* gate.path_join_row(min_us): the last pathing join's parts when it took at least min_us, else nil (PATH_JOIN rows). */
static int lua_path_join_row(lua_State *L) {
    double us=p_lua_tonumber(L,1);char out[512];int n=0;
    if(accept_ui() && isfinite(us) && us>=0) n=travel_join_row((uint64_t)us,out,sizeof(out));
    if(n) p_lua_pushlstring(L,out,(size_t)n);else p_lua_pushnil(L);return 1;
}
/* gate.sample_spike_ms(S): spike rows from S ms (after gate.sample_profile); gate.sample_spike(): the next row or nil. */
static int lua_sample_spike_ms(lua_State *L) {
    double ms=p_lua_tonumber(L,1);int ok=sprof_armed && isfinite(ms) && ms>=1 && ms<=10000 && floor(ms)==ms;
    if(ok) sprof_spike_us=(uint64_t)ms*1000u;
    p_lua_pushnumber(L,ok);return 1;
}
static int lua_sample_spike(lua_State *L) {
    char out[2048];int n=accept_ui()?sprof_spike_row(out,sizeof(out)):0;
    if(n) p_lua_pushlstring(L,out,(size_t)n);else p_lua_pushnil(L);return 1;
}
static int lua_sample_profile_row(lua_State *L) {
    double index=p_lua_tonumber(L,1);char out[192];int n=0;
    if(accept_ui() && isfinite(index) && index>=0 && index<65536 && floor(index)==index) n=sprof_row((unsigned)index,out,sizeof(out));
    if(n) p_lua_pushlstring(L,out,(size_t)n);else p_lua_pushnil(L);return 1;
}
/* gate.attention_census(N): arm; gate.attention_census_run(tick): one count, its status or nil; _row(i): its rows
 * (native_gate_attention_census, lockstep_attention_census.h). */
static int lua_attention_census(lua_State *L) {p_lua_pushnumber(L,accept_ui() && acen_arm(p_lua_tonumber(L,1)));return 1;}
static int lua_attention_census_run(lua_State *L) {
    double tick=p_lua_tonumber(L,1);char out[512];int n=0;
    if(accept_ui() && isfinite(tick) && tick>=0 && acen_run((uint64_t)tick)) n=acen_status(out,sizeof(out));
    if(n) p_lua_pushlstring(L,out,(size_t)n);else p_lua_pushnil(L);return 1;
}
static int lua_attention_census_row(lua_State *L) {
    double index=p_lua_tonumber(L,1);char out[256];int n=0;
    if(accept_ui() && isfinite(index) && index>=0 && index<1048576 && floor(index)==index) n=acen_row((unsigned)index,out,sizeof(out));
    if(n) p_lua_pushlstring(L,out,(size_t)n);else p_lua_pushnil(L);return 1;
}
/* gate.view_points_mask(0..255): native_gate_view_points_mask, lockstep_view_points.h (bit k-1 = slot k). */
static int lua_view_points_mask(lua_State *L) {p_lua_pushnumber(L,view_mask_arm(p_lua_tonumber(L,1)));return 1;}
/* gate.view_present(0|1|2): native_gate_view_present off, 'left' or 'all', lockstep_view_points.h (a slot nobody is at is no view point). */
static int lua_view_present(lua_State *L) {p_lua_pushnumber(L,view_present_arm(p_lua_tonumber(L,1)));return 1;}
/* Phantom players (lockstep_view_points.h): gate.view_phantoms(hop, stagger), then gate.view_phantom_route("id,id,..") per player
 * (saved IDs, 1..16 hex digits each, at most VIEW_EXTRA_STOPS). 1 = taken. */
static int lua_view_phantoms(lua_State *L) {p_lua_pushnumber(L,accept_ui() && view_extra_arm(p_lua_tonumber(L,1),p_lua_tonumber(L,2)));return 1;}
static int lua_view_phantom_route(lua_State *L) {
    size_t size=0;const char *text=p_lua_tolstring(L,1,&size);uint64_t ids[VIEW_EXTRA_STOPS];unsigned n=0,digits=0;uint64_t v=0;int ok=accept_ui() && text && size;
    for(size_t i=0;ok && i<=size;i++) {
        const char c=i<size?text[i]:',';
        if(c==',') {if(!digits || n>=VIEW_EXTRA_STOPS) ok=0; else {ids[n++]=v;v=0;digits=0;}}
        else {
            unsigned d=(unsigned)(c>='0' && c<='9'?c-'0':c>='a' && c<='f'?c-'a'+10:16);
            if(d>15 || ++digits>16) ok=0; else v=(v<<4)|d;
        }
    }
    p_lua_pushnumber(L,ok && view_extra_route(ids,n));return 1;
}
/* Hybrid sectors (lockstep_hybrid.h): gate.hybrid(owners mask, tick, poses) arms; hybrid_frame(tick) after the
 * view points latch; hybrid_proposal(tick, budget hex) / hybrid_apply(tick, clients, payloads) are the 'hybrid'
 * input section; hybrid_census(tick) after a capture (outside state, summary); hybrid_private(slot) and
 * hybrid_inside(runtime ID) for the declared state; hybrid_status(). */
static int lua_hybrid_back(lua_State *L) {p_lua_pushnumber(L,accept_ui() && hyb_back_arm(p_lua_tonumber(L,1)));return 1;}
static int lua_hybrid(lua_State *L) {
    p_lua_pushnumber(L,accept_ui() && hyb_arm(p_lua_tonumber(L,1),p_lua_tonumber(L,2),p_lua_tonumber(L,3)));return 1;
}
static int lua_hybrid_frame(lua_State *L) {
    double tick=p_lua_tonumber(L,1);
    p_lua_pushnumber(L,accept_ui() && isfinite(tick) && tick>=0 && floor(tick)==tick && hyb_frame((uint64_t)tick));return 1;
}
static int lua_hybrid_proposal(lua_State *L) {
    double tick=p_lua_tonumber(L,1),budget=p_lua_tonumber(L,2);char out[2*HYB_RECORD_MAX+1];int n=0;
    if(accept_ui() && isfinite(tick) && tick>=0 && floor(tick)==tick && isfinite(budget) && budget>=0 && budget<=2*INPUT_MUX_MAX && floor(budget)==budget)
        n=hyb_proposal_text((uint64_t)tick,(unsigned)budget,out,sizeof(out));
    if(n) p_lua_pushlstring(L,out,(size_t)n);else p_lua_pushnil(L);return 1;
}
static int lua_hybrid_apply(lua_State *L) {
    double tick=p_lua_tonumber(L,1),clients=p_lua_tonumber(L,2);const char *payloads=p_lua_tolstring(L,3,NULL);char out[128];int n=0;
    if(accept_ui() && isfinite(tick) && tick>=1 && floor(tick)==tick && isfinite(clients) && floor(clients)==clients && clients>=1 &&
       clients<=GATE_CLIENTS_MAX && clients==wire_clients)
        n=hyb_apply_text((uint64_t)tick,(unsigned)clients,payloads,out,sizeof(out));
    if(n) p_lua_pushlstring(L,out,(size_t)n);else p_lua_pushnil(L);return 1;
}
static int lua_hybrid_census(lua_State *L) {
    double tick=p_lua_tonumber(L,1);
    if(accept_ui() && isfinite(tick) && tick>=0 && floor(tick)==tick && hyb_census_text((uint64_t)tick)) {
        p_lua_pushlstring(L,hyb_cen_state,strlen(hyb_cen_state));p_lua_pushlstring(L,hyb_cen_summary,strlen(hyb_cen_summary));return 2;
    }
    p_lua_pushnil(L);return 1;
}
static int lua_hybrid_private(lua_State *L) {
    double slot=p_lua_tonumber(L,1);
    p_lua_pushnumber(L,isfinite(slot) && slot>=1 && slot<=HYB_SLOTS && floor(slot)==slot && hyb_slot_private((unsigned)slot));return 1;
}
static int lua_hybrid_inside(lua_State *L) {
    double runtime=p_lua_tonumber(L,1);unsigned char *object=NULL;
    if(accept_ui() && hyb_active && isfinite(runtime) && runtime>0 && runtime<9007199254740992.0 && floor(runtime)==runtime)
        object=hyb_lookup((uint64_t)runtime);
    p_lua_pushnumber(L,object && hyb_inside(object)!=0);return 1;
}
static int lua_hybrid_status(lua_State *L) {
    char out[1536];out[0]=0;int n=srow_done("hybrid_status",out,sizeof(out),accept_ui()?hyb_status(out,sizeof(out)):0);
    if(n) p_lua_pushlstring(L,out,(size_t)n);else p_lua_pushnil(L);return 1;
}
static int lua_view_points_row(lua_State *L) {
    double index=p_lua_tonumber(L,1);char out[512];int n=0;
    if(accept_ui() && isfinite(index) && index>=0 && index<9007199254740992.0 && floor(index)==index) n=view_row((uint64_t)index,out,sizeof(out));
    if(n) p_lua_pushlstring(L,out,(size_t)n);else p_lua_pushnil(L);return 1;
}
static int lua_view_points_status(lua_State *L) {
    char out[2048];out[0]=0;int n=srow_done("view_points_status",out,sizeof(out),accept_ui()?view_status(out,sizeof(out)):0);
    if(n) p_lua_pushlstring(L,out,(size_t)n);else p_lua_pushnil(L);return 1;
}
/* gate.fast_reads(): native_gate_fast_reads, see read_local. */
/* gate.check_stride(N): measurement only (native_gate_overhead_off.checks). The per-tick checks of gate_tick run on every
 * Nth tick (0: never; 1, the gate's own value: every tick). A lost site or a failure is then seen up to N ticks late. */
static int lua_check_stride(lua_State *L) {
    double n=p_lua_tonumber(L,1);int ok=!used && isfinite(n) && floor(n)==n && n>=0 && n<=1000000;
    if(ok) gate_check_stride=(unsigned)n;
    p_lua_pushnumber(L,ok);return 1;
}
/* gate.check_turns(N), 1..64 (native_gate_check_turns; 16 without a call): the heavy checks at every Nth gate tick. 1: at
 * every tick, as before 6 Dec (the measurement's "before"). */
static int lua_check_turns(lua_State *L) {
    double n=p_lua_tonumber(L,1);int ok=isfinite(n) && floor(n)==n && n>=1 && n<=64 && (!used || n==gate_check_turns);   /* the same again after a UI reload */
    if(ok) gate_check_turns=(unsigned)n;
    p_lua_pushnumber(L,ok);return 1;
}
static int lua_fast_reads(lua_State *L) {(void)L;read_local_fast=1;p_lua_pushnumber(L,1);return 1;}
/* gate.path_budget(N): native_gate_path_budget, lockstep_path_budget.h. */
static int lua_path_budget(lua_State *L) {
    double n=p_lua_tonumber(L,1);
    p_lua_pushnumber(L,isfinite(n) && n>=1 && n<=PBUD_MAX && floor(n)==n && pbud_arm((unsigned)n));return 1;
}
/* gate.worker_layout(W[, P]): native_gate_worker_layout, lockstep_worker_layout.h (P, test only: first as a PC with P
 * workers); gate.worker_layout_status(). */
static int lua_worker_layout(lua_State *L) {
    double w=p_lua_tonumber(L,1),pc=p_lua_tonumber(L,2);
    int ok=accept_ui() && isfinite(w) && w>=WLAY_MIN && w<=WLAY_MAX && floor(w)==w &&
        isfinite(pc) && (pc==0 || (pc>=WLAY_MIN && pc<=WLAY_MAX)) && floor(pc)==pc;
    p_lua_pushnumber(L,ok && wlay_arm((unsigned)w,(unsigned)pc));return 1;
}
/* gate.status_rows_status(): the status rows cut at their buffers (lockstep_status_row.h). */
static int lua_status_rows_status(lua_State *L) {
    char out[1536];const int n=srow_status(out,sizeof(out));
    if(n) p_lua_pushlstring(L,out,(size_t)n);else p_lua_pushnil(L);return 1;
}
static int lua_worker_layout_status(lua_State *L) {
    char out[320];out[0]=0;int n=srow_done("worker_layout_status",out,sizeof(out),wlay_status(out,sizeof(out)));p_lua_pushlstring(L,out,(size_t)(n>0?n:0));return 1;
}
/* gate.scope_flags(1 | 2 | 5 | 6): native_gate_scope_flags, lockstep_scope_flags.h (2: 'verify', 5: 'active', 6: 'active_verify'); gate.scope_flags_status(). */
static int lua_scope_flags(lua_State *L) {
    double n=p_lua_tonumber(L,1);
    const int active=n==5 || n==6;   /* 5, 6: 1, 2 with 'active' */
    if(active) n-=4;
    const int ok=accept_ui() && (n==1 || n==2) && scf_arm((int)n);
    if(ok) scf_active=active;
    p_lua_pushnumber(L,ok);return 1;
}
static int lua_scope_flags_status(lua_State *L) {
    char out[768];out[0]=0;int n=srow_done("scope_flags_status",out,sizeof(out),scf_status(out,sizeof(out)));
    if(n) p_lua_pushlstring(L,out,(size_t)n);else p_lua_pushnil(L);return 1;
}
static int lua_path_budget_status(lua_State *L) {
    char out[160];out[0]=0;int n=srow_done("path_budget_status",out,sizeof(out),accept_ui()?pbud_status(out,sizeof(out)):0);
    if(n) p_lua_pushlstring(L,out,(size_t)n);else p_lua_pushnil(L);return 1;
}
/* gate.path_transforms('sim'|'observe'): native_gate_path_transforms, lockstep_path_transforms.h. */
static int lua_path_transforms(lua_State *L) {
    const char *mode=p_lua_tolstring(L,1,NULL);
    int m=mode && !strcmp(mode,"sim")?PTF_SIM:mode && !strcmp(mode,"observe")?PTF_OBSERVE:mode && !strcmp(mode,"all")?PTF_ALL:PTF_OFF;
    double from=p_lua_tonumber(L,2),to=p_lua_tonumber(L,3);int window=1; /* (mode, from, to): the formation row window */
    if(isfinite(from) && isfinite(to) && to>0) window=from>=1 && to>=from && to<9007199254740992.0 && floor(from)==from && floor(to)==to &&
        ptf_window((uint64_t)from,(uint64_t)to);
    p_lua_pushnumber(L,m!=PTF_OFF && window && ptf_arm(m));return 1;
}
static int lua_path_transforms_status(lua_State *L) {
    char out[768];out[0]=0;int n=srow_done("path_transforms_status",out,sizeof(out),accept_ui()?ptf_status(out,sizeof(out)):0);
    if(n) p_lua_pushlstring(L,out,(size_t)n);else p_lua_pushnil(L);return 1;
}
/* gate.path_transforms_dock_rows(): native_gate_path_transforms_dock_rows, before gate.path_transforms (1 armed). */
static int lua_path_transforms_dock_rows(lua_State *L) {p_lua_pushnumber(L,accept_ui() && ptf_dock_rows_arm());return 1;}
static int lua_view_scenes_anchor(lua_State *L) {   /* 'latch' (scene A on the latch, the default) or 'native' (X4's camera call) */
    size_t length=0;const char *mode=p_lua_tolstring(L,1,&length);
    const int m=mode && length==5 && !memcmp(mode,"latch",5)?1:mode && length==6 && !memcmp(mode,"native",6)?0:-1;
    if(m>=0 && accept_ui() && !vsc_created) vsc_anchor_latch=m;
    p_lua_pushnumber(L,m>=0 && vsc_anchor_latch==m);return 1;
}
static int lua_path_transforms_rows_all(lua_State *L) {p_lua_pushnumber(L,accept_ui() && ptf_window_all_arm());return 1;}
static int lua_path_transforms_row(lua_State *L) {
    double index=p_lua_tonumber(L,1);char out[1024];
    if(index==-1 && accept_ui()) {p_lua_pushnumber(L,(double)InterlockedCompareExchange64(&ptf_rows,0,0));return 1;}   /* how many there are */
    int n=accept_ui() && isfinite(index) && index>=0 && floor(index)==index?ptf_row_text((uint64_t)index,out,sizeof(out)):0;
    if(n) p_lua_pushlstring(L,out,(size_t)n);else p_lua_pushnil(L);return 1;
}
/* gate.body_pose('sim'|'observe'): native_gate_body_pose, lockstep_body_pose.h. */
static int lua_body_pose(lua_State *L) {
    const char *mode=p_lua_tolstring(L,1,NULL);
    int m=mode && !strcmp(mode,"sim")?BPOSE_SIM:mode && !strcmp(mode,"observe")?BPOSE_OBSERVE:BPOSE_OFF;
    p_lua_pushnumber(L,m!=BPOSE_OFF && bpose_arm(m));return 1;
}
static int lua_body_pose_status(lua_State *L) {
    char out[1024];out[0]=0;int n=srow_done("body_pose_status",out,sizeof(out),accept_ui()?bpose_status(out,sizeof(out)):0);
    if(n) p_lua_pushlstring(L,out,(size_t)n);else p_lua_pushnil(L);return 1;
}
static int lua_body_pose_row(lua_State *L) {
    double index=p_lua_tonumber(L,1);char out[640];
    int n=accept_ui() && isfinite(index) && index>=0 && floor(index)==index?bpose_row_text((uint64_t)index,out,sizeof(out)):0;
    if(n) p_lua_pushlstring(L,out,(size_t)n);else p_lua_pushnil(L);return 1;
}
/* gate.pass_stride(N): native_gate_pass_stride, lockstep_mass_traffic.h. */
static int lua_pass_stride(lua_State *L) {
    double n=p_lua_tonumber(L,1);
    p_lua_pushnumber(L,isfinite(n) && n>=1 && n<=MT_STRIDE_MAX && floor(n)==n && mt_stride_arm((unsigned)n));return 1;
}
/* gate.region_pass_start(): native_gate_region_pass_start, lockstep_mass_traffic.h. */
static int lua_region_pass_start(lua_State *L) {p_lua_pushnumber(L,mt_region_own_arm());return 1;}
/* gate.texture_find(): native_gate_texture_find, lockstep_texture_find.h; gate.texture_find_status(). */
static int lua_texture_find(lua_State *L) {p_lua_pushnumber(L,accept_ui() && txf_arm());return 1;}
static int lua_texture_find_status(lua_State *L) {
    char out[256];out[0]=0;int n=srow_done("texture_find_status",out,sizeof(out),txf_status(out,sizeof(out)));
    if(n) p_lua_pushlstring(L,out,(size_t)n);else p_lua_pushnil(L);return 1;
}
/* gate.radar_walk(1 on | 2 check): native_gate_radar_walk, lockstep_radar_walk.h; gate.radar_walk_status(). */
static int lua_radar_walk(lua_State *L) {const double m=p_lua_tonumber(L,1);p_lua_pushnumber(L,accept_ui() && (m==1 || m==2) && rwalk_arm((int)m));return 1;}
static int lua_radar_walk_status(lua_State *L) {
    char out[512];out[0]=0;int n=srow_done("radar_walk_status",out,sizeof(out),rwalk_status(out,sizeof(out)));
    if(n) p_lua_pushlstring(L,out,(size_t)n);else p_lua_pushnil(L);return 1;
}
/* gate.damage_ring(path): native_gate_damage_ring, lockstep_damage_ring.h; gate.damage_ring_status(); gate.damage_ring_dump() (the
 * rings into the arm's file: a summary row, or nil and why). */
static int lua_damage_ring(lua_State *L) {
    size_t n=0;const char *path=p_lua_tolstring(L,1,&n);p_lua_pushnumber(L,accept_ui() && path && dring_arm(path));return 1;
}
static int lua_damage_ring_status(lua_State *L) {
    char out[1024];out[0]=0;int n=srow_done("damage_ring_status",out,sizeof(out),dring_status(out,sizeof(out)));
    if(n) p_lua_pushlstring(L,out,(size_t)n);else p_lua_pushnil(L);return 1;
}
/* gate.event_rows_ring(): the event order's rows in ring mode (lockstep_desync_rings.h); gate.rows_dump(kind, path): kind
 * 'event' | 'view', the newest rows into path: a summary row, or nil and why. */
static int lua_event_rows_ring(lua_State *L) {p_lua_pushnumber(L,event_order_rows_ring());return 1;}
static int lua_rows_dump(lua_State *L) {
    const char *kind=p_lua_tolstring(L,1,NULL),*path=p_lua_tolstring(L,2,NULL);char out[256];out[0]=0;
    const int ok=accept_ui() && drows_dump(kind,path,out,sizeof(out));
    if(ok) {p_lua_pushlstring(L,out,strlen(out));return 1;}
    p_lua_pushnil(L);p_lua_pushlstring(L,out,strlen(out));return 2;
}
static int lua_damage_ring_dump(lua_State *L) {
    char out[256];out[0]=0;const int ok=accept_ui() && dring_dump(out,sizeof(out));
    if(ok) {p_lua_pushlstring(L,out,strlen(out));return 1;}
    p_lua_pushnil(L);p_lua_pushlstring(L,out,strlen(out));return 2;
}
/* gate.physics_calls(): native_gate_physics_calls, lockstep_physics_calls.h; gate.physics_calls_status(). */
static int lua_physics_calls(lua_State *L) {p_lua_pushnumber(L,accept_ui() && phyc_arm());return 1;}
static int lua_physics_calls_status(lua_State *L) {
    char out[256];out[0]=0;int n=srow_done("physics_calls_status",out,sizeof(out),phyc_status(out,sizeof(out)));
    if(n) p_lua_pushlstring(L,out,(size_t)n);else p_lua_pushnil(L);return 1;
}
/* gate.traffic_signal(): native_gate_traffic_signal, lockstep_traffic_signal.h; gate.traffic_signal_status(). */
static int lua_traffic_signal(lua_State *L) {p_lua_pushnumber(L,accept_ui() && tsig_arm());return 1;}
static int lua_traffic_signal_status(lua_State *L) {
    char out[256];out[0]=0;int n=srow_done("traffic_signal_status",out,sizeof(out),tsig_status(out,sizeof(out)));
    if(n) p_lua_pushlstring(L,out,(size_t)n);else p_lua_pushnil(L);return 1;
}
/* gate.traffic_keep(mode): native_gate_traffic_keep (lockstep_traffic_keep.h), 1 'observe', 2 true; after the traffic rows group,
 * before the first tick. gate.traffic_keep_status(): the TRAFFIC_KEEP row. */
static int lua_traffic_keep(lua_State *L) {
    const double m=p_lua_tonumber(L,1);
    p_lua_pushnumber(L,accept_ui() && (m==TK_OBSERVE || m==TK_ON) && tk_arm((int)m));return 1;
}
static int lua_traffic_keep_status(lua_State *L) {
    char out[640];out[0]=0;int n=srow_done("traffic_keep_status",out,sizeof(out),tk_status(out,sizeof(out)));
    if(n) p_lua_pushlstring(L,out,(size_t)n);else p_lua_pushnil(L);return 1;
}
static int lua_mass_traffic(lua_State *L) {
    size_t length=0;const char *mode=p_lua_tolstring(L,1,&length);
    int m=mode && length==4 && !memcmp(mode,"sync",4)?MT_SYNC:
          mode && length==7 && !memcmp(mode,"observe",7)?MT_OBSERVE:MT_OFF;
    p_lua_pushnumber(L,m!=MT_OFF && mt_arm(m));return 1;
}
static int lua_region_camera(lua_State *L) {
    size_t length=0;const char *mode=p_lua_tolstring(L,1,&length);
    if(mode && length==19 && !memcmp(mode,"field_stores_reader",19)) { /* region_reader: the pass as one view cache reader */
        const int armed=(rc_armed_groups&(1u<<RC_FIELD_STORES))!=0;
        if(armed) rc_fs_reader=1;
        p_lua_pushnumber(L,armed);return 1;
    }
    /* quiet_cells (lockstep_quiet_cells.h): 'quiet_cells' does not ask X4 for an entry it would leave as it is,
     * 'quiet_cells_check' asks and compares. A re-arm must ask for the mode armed first. */
    if(mode && ((length==11 && !memcmp(mode,"quiet_cells",11)) || (length==17 && !memcmp(mode,"quiet_cells_check",17)))) {
        const int wanted=length==11?QC_SKIP:QC_CHECK;
        if((rc_armed_groups&(1u<<RC_QUIET_CELLS)) && qc_mode!=wanted) {p_lua_pushnumber(L,0);return 1;}
        const int armed=rc_arm(RC_QUIET_CELLS);
        if(armed) qc_mode=wanted;
        p_lua_pushnumber(L,armed);return 1;
    }
    /* field_scan (lockstep_field_scan.h): 'field_scan' skips, 'field_scan_check' compares only. A re-arm must ask for the mode armed first. */
    if(mode && ((length==10 && !memcmp(mode,"field_scan",10)) || (length==16 && !memcmp(mode,"field_scan_check",16)))) {
        const int wanted=length==10?FSC_SKIP:FSC_CHECK;
        if((rc_armed_groups&(1u<<RC_FIELD_SCAN)) && fsc_mode!=wanted) {p_lua_pushnumber(L,0);return 1;}
        const int armed=rc_arm(RC_FIELD_SCAN);
        if(armed) fsc_mode=wanted;
        p_lua_pushnumber(L,armed);return 1;
    }
    int group=mode && length==4 && !memcmp(mode,"view",4)?RC_REGION:mode && length==3 && !memcmp(mode,"sim",3)?RC_REGION:
              mode && length==6 && !memcmp(mode,"fields",6)?RC_FIELDS:
              mode && length==7 && !memcmp(mode,"traffic",7)?RC_TRAFFIC:mode && length==7 && !memcmp(mode,"effects",7)?RC_EFFECTS:
              mode && length==11 && !memcmp(mode,"effect_rows",11)?RC_EFFECT_ROWS:
              mode && length==7 && !memcmp(mode,"highway",7)?RC_HIGHWAY:
              mode && length==6 && !memcmp(mode,"scenes",6)?RC_SCENES:
              mode && length==7 && !memcmp(mode,"context",7)?RC_CONTEXT:
              mode && length==6 && !memcmp(mode,"policy",6)?RC_POLICY:
              mode && length==13 && !memcmp(mode,"shape_refresh",13)?RC_SHAPE_REFRESH:
              mode && length==6 && !memcmp(mode,"mining",6)?RC_MINING:
              mode && length==9 && !memcmp(mode,"xs_detail",9)?RC_XS:
              mode && length==12 && !memcmp(mode,"camera_probe",12)?RC_PROBE:
              mode && length==12 && !memcmp(mode,"highway_rows",12)?RC_HIGHWAY_ROWS:
              mode && length==13 && !memcmp(mode,"highway_speed",13)?RC_HIGHWAY_SPEED:
              mode && length==9 && !memcmp(mode,"sound_rng",9)?RC_SOUND:
              mode && length==11 && !memcmp(mode,"view_scenes",11)?RC_VIEW_SCENES:
              mode && length==10 && !memcmp(mode,"field_fill",10)?RC_FIELD_FILL:
              mode && length==16 && !memcmp(mode,"field_fill_block",16)?RC_FIELD_FILL:
              mode && length==16 && !memcmp(mode,"field_fill_views",16)?RC_FIELD_FILL:
              mode && length==12 && !memcmp(mode,"field_stores",12)?RC_FIELD_STORES:
              mode && length==12 && !memcmp(mode,"effect_views",12)?RC_EFFECT_VIEWS:
              mode && length==13 && !memcmp(mode,"traffic_views",13)?RC_TRAFFIC_VIEWS:
              mode && length==12 && !memcmp(mode,"traffic_rows",12)?RC_TRAFFIC_ROWS:
              mode && length==20 && !memcmp(mode,"traffic_pass_observe",20)?RC_TRAFFIC_PASS:
              mode && length==17 && !memcmp(mode,"traffic_pass_view",17)?RC_TRAFFIC_PASS:-1;
    const int pass=group==RC_TRAFFIC_PASS?(length==17?TP_VIEW:TP_OBSERVE):TP_OFF;
    /* 'view' writes from the pass alone: the render pass's views must not be player views (traffic_views first). */
    if((pass==TP_VIEW && !(rc_armed_groups&(1u<<RC_TRAFFIC_VIEWS))) || (pass && tp_mode && tp_mode!=pass)) {p_lua_pushnumber(L,0);return 1;}
    /* 'sim' and 'views' (2 Dec); a re-arm (the post-load UI reload) must ask for the mode armed first */
    const int sim=group==RC_REGION && length==3,views=group==RC_FIELD_FILL && length==16 && mode[11]=='v';
    if(group==RC_REGION && (rc_armed_groups&(1u<<RC_REGION)) && sim!=rc_rsim) {p_lua_pushnumber(L,0);return 1;}
    if(group==RC_FIELD_FILL && (rc_armed_groups&(1u<<RC_FIELD_FILL)) && views!=rc_fill_views) {p_lua_pushnumber(L,0);return 1;}
    int armed=group>=0 && rc_arm(group);
    if(armed && group==RC_FIELD_FILL) {rc_fill_view=length==10 || views;rc_fill_views=views;}
    if(armed && group==RC_REGION) rc_rsim=sim;
    if(armed && sim) armed=rc_arm(RC_REGION_SIM); /* region_sim: the generation's cell zone sector from the live parents */
    if(armed && pass) tp_mode=pass;
    p_lua_pushnumber(L,armed);return 1;
}
static int lua_region_camera_standins(lua_State *L) {
    double n=p_lua_tonumber(L,1);
    p_lua_pushnumber(L,isfinite(n) && n>=2 && n<=VIEW_MAX && floor(n)==n && rc_standins_arm((unsigned)n));return 1;
}
/* gate.pilot_slots_registry() (diagnostic, native_gate_pilot_slots_registry): personal missions C1 (iii)
 * (reports/LOCKSTEP-UI-MISSIONS-20261101.txt section 4a). MD keeps "the player" as a runtime ID ($P = player.entity) and
 * resolves it with the registry's Find(map, id, 4), so slot k's player P_k can be the player of slot k's cue trees only if the
 * registry answers P_k's ID with P_k. "k:id:found" per constructed slot player: found 1 = P_k, 2 = another object, 0 = none.
 * The UI thread only (the probe's tick), never in the tests (the stubbed factory's players are not in any registry). */
static int lua_pilot_slots_registry(lua_State *L) {
    char out[PILOT_SLOTS*40+8];size_t at=0;out[0]=0;
    void *map=NULL;
    if(!accept_ui() || !read_local(X4P(0x6cf1500u),&map,8) || !map) {p_lua_pushnil(L);return 1;}
    for(unsigned k=2;k<=PILOT_SLOTS && at<sizeof(out)-40;k++) {
        unsigned char *made=pslots[k].player;uint64_t id=0;
        if(!made || !read_local(made+8,&id,8)) continue;
        void *got=id?((pilot_find_fn)(void *)(X4P(0xced70u)))(map,id,4):NULL;
        at+=(size_t)snprintf(out+at,sizeof(out)-at,"%s%u:%llx:%d",at?",":"",k,(unsigned long long)id,got==(void *)made?1:got?2:0);
    }
    if(at) p_lua_pushlstring(L,out,at);else p_lua_pushlstring(L,"-",1);return 1;
}
/* gate.view_points_max(): how many view points (and stand-ins) the gate keeps (VIEW_MAX; the probe's checks use it). */
static int lua_view_points_max(lua_State *L) {p_lua_pushnumber(L,VIEW_MAX);return 1;}
/* Personal missions per player (lockstep_mission_owners.h): gate.missions_per_player(1) before the first tick;
 * gate.mpp_claim(slot, decimal cue ID) for slot k's replayed accept; gate.mpp_scope(slot)/gate.mpp_unscope(slot) around
 * slot k's replayed Lua call; gate.mpp_status(). */
static int lua_missions_per_player(lua_State *L) {p_lua_pushnumber(L,p_lua_tonumber(L,1)==1.0 && accept_ui() && mpp_arm());return 1;}
/* gate.mpp_claim_up(slot, decimal cue ID, up): the claim of the cue `up` parents above it (0: itself). */
static int lua_mpp_claim_up(lua_State *L) {
    const double slot=p_lua_tonumber(L,1),up=p_lua_tonumber(L,3);const char *text=p_lua_tolstring(L,2,NULL);char *end=NULL;uint64_t id=0;
    if(text) id=strtoull(text,&end,10);
    p_lua_pushnumber(L,accept_ui() && isfinite(slot) && slot>=1 && slot<=PILOT_SLOTS && floor(slot)==slot && isfinite(up) && up>=0 && up<MPP_DEPTH &&
                       floor(up)==up && text && end && !*end && id && mpp_claim_up((unsigned)slot,id,(unsigned)up));
    return 1;
}
static int lua_mpp_claim(lua_State *L) {
    const double slot=p_lua_tonumber(L,1);const char *text=p_lua_tolstring(L,2,NULL);char *end=NULL;uint64_t id=0;
    if(text) id=strtoull(text,&end,10);
    p_lua_pushnumber(L,accept_ui() && isfinite(slot) && slot>=1 && slot<=PILOT_SLOTS && floor(slot)==slot && text && end && !*end && id &&
                       mpp_claim((unsigned)slot,id));
    return 1;
}
static int lua_mpp_scope(lua_State *L) {
    const double slot=p_lua_tonumber(L,1);
    p_lua_pushnumber(L,accept_ui() && isfinite(slot) && slot>=2 && slot<=PILOT_SLOTS && floor(slot)==slot && mpp_call_enter((unsigned)slot));return 1;
}
static int lua_mpp_unscope(lua_State *L) {
    const double slot=p_lua_tonumber(L,1);
    p_lua_pushnumber(L,accept_ui() && isfinite(slot) && slot>=2 && slot<=PILOT_SLOTS && floor(slot)==slot && mpp_call_leave((unsigned)slot));return 1;
}
/* lockstep_mission_owners.h: the scheduler's own calls, after the MD modules armed. */
static int lua_mpp_sched(lua_State *L) {p_lua_pushnumber(L,accept_ui()?mpp_sched_arm():0);return 1;}
static int lua_mpp_status(lua_State *L) {char out[2048];int n=mpp_status(out,sizeof(out));p_lua_pushlstring(L,out,(size_t)(n>0 && n<(int)sizeof(out)?n:0));return 1;}
/* gate.mpp_owner(decimal mission or cue ID): the slot whose mission this is (the cue or its nearest claimed ancestor), 0 nobody's. */
static int lua_mpp_owner(lua_State *L) {
    size_t length=0;const char *text=p_lua_tolstring(L,1,&length);uint64_t id=0;
    if(!text || !length || length>20) {p_lua_pushnumber(L,0);return 1;}
    for(size_t i=0;i<length;i++) {if(text[i]<'0' || text[i]>'9') {p_lua_pushnumber(L,0);return 1;} id=id*10u+(uint64_t)(text[i]-'0');}
    p_lua_pushnumber(L,mpp_armed && (mpp_count || mpp_first_count)?(double)mpp_slot_of(uimis_cue(id)):0.0);return 1;
}
/* gate.mpp_generate(slot): inside gate.mpp_scope(slot), slot k's generic offers are generated until gate.mpp_generate(0). */
static int lua_mpp_generate(lua_State *L) {
    const double slot=p_lua_tonumber(L,1);
    p_lua_pushnumber(L,accept_ui() && isfinite(slot) && slot>=0 && slot<=PILOT_SLOTS && floor(slot)==slot && mpp_generate((unsigned)slot));return 1;
}
/* gate.mpp_story(slot, "<Script>.<Cue>"): inside gate.mpp_scope(slot), the static cue with that path is slot k's from its
 * next frame on (a start's story); gate.mpp_story(0) ends the ask: 1 when a frame answered it. */
static int lua_mpp_story(lua_State *L) {
    const double slot=p_lua_tonumber(L,1);const char *path=p_lua_tolstring(L,2,NULL);
    p_lua_pushnumber(L,accept_ui() && isfinite(slot) && slot>=0 && slot<=PILOT_SLOTS && floor(slot)==slot && mpp_story((unsigned)slot,path));return 1;
}
/* gate.mpp_first("<Script>"[, slot[, tree]]): a plot the other slots run as copies is player 1's own (lockstep_mission_owners.h),
 * or a continued session's plot copy is slot k's own; tree 1: each frame of the script is the root of a place tree of slot
 * k (a slot's approach relay); before the first tick, after gate.missions_per_player; 1 named.
 * gate.mpp_first(): "first=<scripts>/<events kept from them>". */
static int lua_mpp_first(lua_State *L) {
    const char *script=p_lua_tolstring(L,1,NULL);
    if(!script) {   /* owned=: the names of other slots (a gate that takes a slot here says so; an older one named them all slot 1's) */
        unsigned owned=0;for(unsigned i=0;i<mpp_first_count;i++) owned+=mpp_first_slot[i]!=1;
        char out[64];int n=snprintf(out,sizeof(out),"first=%u/%lld owned=%u",mpp_first_count,(long long)mpp_first_kept,owned);
        p_lua_pushlstring(L,out,(size_t)(n>0?n:0));return 1;
    }
    const double slot=p_lua_tonumber(L,2),tree=p_lua_tonumber(L,3);
    /* no slot (NaN, or 0 as a missing number may read): slot 1, as before; tree 1: its frames open a place tree of slot k */
    const unsigned k=!isfinite(slot) || slot==0?1u:floor(slot)==slot && slot>=1 && slot<=PILOT_SLOTS?(unsigned)slot:0u;
    p_lua_pushnumber(L,accept_ui() && mpp_armed && !stats.issued && k && mpp_first_add_slot_tree(script,k,isfinite(tree) && tree==1.0));return 1;
}
/* lockstep_md_presentation.h: gate.md_presentation(1) before the first tick (with missions per player); its status row. */
static int lua_md_presentation(lua_State *L) {p_lua_pushnumber(L,p_lua_tonumber(L,1)==1.0 && accept_ui() && mdp_arm());return 1;}
static int lua_md_presentation_help(lua_State *L) {p_lua_pushnumber(L,accept_ui() && mdp_help(p_lua_tonumber(L,1)==1.0));return 1;}
/* gate.speech_line_picture(1|0) (native_gate_speech_line_picture): each player's own call picture is the one on the line
 * for its requests to speak (lockstep_md_media.h mdv_line_enter). Answers the state. */
static int lua_speech_line_picture(lua_State *L) {p_lua_pushnumber(L,accept_ui()?mdv_line_set(p_lua_tonumber(L,1)==1.0):0);return 1;}
static int lua_md_presentation_status(lua_State *L) {char out[512];int n=mdp_status(out,sizeof(out));p_lua_pushlstring(L,out,(size_t)(n>0?n:0));return 1;}
/* lockstep_md_media.h: gate.md_media(1) before the first tick, gate.md_media_frame() once per step in the probe's frame,
 * and the UI's four Lua functions, whose entries jump here (any Lua state of the UI, on the frame thread): an argument
 * that is not what the function wants reads as 0 / NULL and goes to X4's own function, which says so. */
static int mdv_lua_id(lua_State *L,int index) {
    const double v=p_lua_tonumber(L,index);
    return isfinite(v) && v>=1.0 && v<2147483648.0 && floor(v)==v?(int)v:0;
}
static int mdv_lua_priority(lua_State *L) {   /* GetNotificationPriority(id): nothing for another player's notification */
    if(mdv_live()) {const int id=mdv_lua_id(L,1);if(id && (mdv_ui_note(id,0)&2)) return 0;}
    return mdv_ui_original[0](L);
}
static int mdv_lua_start(lua_State *L) {      /* StartCutscene(descriptor, target[, interrupt]): ours runs already */
    if(mdv_live() && p_lua_touserdata) {
        const int id=mdv_ui_cutscene(p_lua_touserdata(L,1));
        if(id>0) {p_lua_pushnumber(L,(double)id);return 1;}
        if(!id) return 0;
    }
    return mdv_ui_original[1](L);
}
static int mdv_lua_stop(lua_State *L) {       /* StopCutscene(id): the simulation ends ours */
    if(mdv_live()) {const int id=mdv_lua_id(L,1);if(id && mdv_ui_keep(id)) return 0;}
    return mdv_ui_original[2](L);
}
static int mdv_lua_release(lua_State *L) {    /* ReleaseNotification(id): the simulation removes ours */
    if(mdv_live()) {const int id=mdv_lua_id(L,1);if(id && (mdv_ui_note(id,1)&1)) return 0;}
    return mdv_ui_original[3](L);
}
static int lua_md_media(lua_State *L) {p_lua_pushnumber(L,p_lua_tonumber(L,1)==1.0 && p_lua_touserdata && accept_ui() && mdv_arm());return 1;}
/* lockstep_pilot_death.h pvehk_forward: gate.shared_listeners(1) before the first tick. */
/* lockstep_area_jobs.h: gate.area_jobs(1) once the pilot modules are armed, gate.area_jobs_status(). */
static int lua_area_jobs(lua_State *L) {p_lua_pushnumber(L,p_lua_tonumber(L,1)==1.0 && accept_ui() && areaj_arm());return 1;}
/* gate.area_jobs_defer(on): native_gate_area_jobs_defer (a session default): 1 set; gate.area_jobs_row(): the next AREA_JOB_ROW or nil. */
static int lua_area_jobs_defer(lua_State *L) {double on=p_lua_tonumber(L,1);p_lua_pushnumber(L,accept_ui() && areaj_defer_set(on!=0.0));return 1;}
/* gate.area_jobs_slow(ms): test only, every deferred area job of this client sleeps ms on its job thread first. */
static int lua_area_jobs_slow(lua_State *L) {
    double ms=p_lua_tonumber(L,1);int ok=accept_ui() && isfinite(ms) && ms>=0 && ms<=20000 && floor(ms)==ms;
    if(ok) areaj_slow_ms=(unsigned)ms;
    p_lua_pushnumber(L,ok);return 1;
}
static int lua_area_jobs_row(lua_State *L) {
    char out[512];int n=accept_ui()?areaj_row_next(out,sizeof(out)):0;
    if(n) p_lua_pushlstring(L,out,(size_t)n);else p_lua_pushnil(L);return 1;
}
static int lua_area_jobs_status(lua_State *L) {char out[512];int n=areaj_status(out,sizeof(out));p_lua_pushlstring(L,out,(size_t)(n>0?n:0));return 1;}
/* lockstep_anim_listeners.h: gate.anim_listeners(1) once the pilot modules are armed, gate.anim_listeners_status(). */
static int lua_anim_listeners(lua_State *L) {
    double mode=p_lua_tonumber(L,1);   /* 1: the scopes and cache builds, 2: the scopes only ('scopes') */
    p_lua_pushnumber(L,(mode==1.0 || mode==2.0) && accept_ui() && animl_arm(mode==1.0));return 1;
}
static int lua_anim_listeners_status(lua_State *L) {char out[1024];out[0]=0;int n=srow_done("anim_listeners_status",out,sizeof(out),animl_status(out,sizeof(out)));p_lua_pushlstring(L,out,(size_t)(n>0?n:0));return 1;}
/* gate.anim_watch(runtime, ...): the objects whose animations' set-states become ANIM_SET_ROWs (lockstep_anim_listeners.h, up to
 * eight; none: off); the count watched. gate.anim_watch_row(i): row i, nil when not there yet. Diagnostic. */
static int lua_anim_watch(lua_State *L) {
    unsigned n=0;
    for(int i=1;i<=(int)ANIMW_MAX;i++) {const double v=p_lua_tonumber(L,i);if(isfinite(v) && v>=1 && v<=2199023255551.0 && floor(v)==v) animw_watch[n++]=(uint64_t)v;}
    animw_count=accept_ui()?n:0;p_lua_pushnumber(L,(double)animw_count);return 1;
}
static int lua_anim_watch_row(lua_State *L) {
    const double i=p_lua_tonumber(L,1);char out[256];int n;
    if(!isfinite(i) || i<0 || !(n=animw_row_text((uint64_t)i,out,sizeof(out)))) {p_lua_pushnil(L);return 1;}
    p_lua_pushlstring(L,out,(size_t)n);return 1;
}
/* gate.anim_listeners_row(i): served post i (ANIM_SERVED_ROW), nil when not there yet. */
static int lua_anim_listeners_row(lua_State *L) {
    double index=p_lua_tonumber(L,1);char out[512];int n=0;
    if(accept_ui() && isfinite(index) && index>=0 && index<9007199254740992.0 && floor(index)==index) n=animl_row_text((uint64_t)index,out,sizeof(out));
    if(n) p_lua_pushlstring(L,out,(size_t)n);else p_lua_pushnil(L);return 1;
}
/* lockstep_undock_screen.h: gate.undock_screen(1) once the pilot modules are armed, gate.undock_screen_status(). */
static int lua_undock_screen(lua_State *L) {p_lua_pushnumber(L,p_lua_tonumber(L,1)==1.0 && accept_ui() && udscr_arm());return 1;}
static int lua_undock_screen_status(lua_State *L) {char out[320];out[0]=0;int n=srow_done("undock_screen_status",out,sizeof(out),udscr_status(out,sizeof(out)));p_lua_pushlstring(L,out,(size_t)(n>0?n:0));return 1;}
/* lockstep_zone_pending.h: gate.zone_pending(1) once the pilot modules are armed, gate.zone_pending_status(). */
static int lua_zone_pending(lua_State *L) {p_lua_pushnumber(L,p_lua_tonumber(L,1)==1.0 && accept_ui() && zpend_arm());return 1;}
static int lua_zone_pending_status(lua_State *L) {char out[1024];out[0]=0;int n=srow_done("zone_pending_status",out,sizeof(out),zpend_status(out,sizeof(out)));p_lua_pushlstring(L,out,(size_t)(n>0?n:0));return 1;}
/* lockstep_anark_watch.h: gate.anark_watch(1), gate.anark_watch_status() (diagnostic). */
static int lua_anark_watch(lua_State *L) {p_lua_pushnumber(L,p_lua_tonumber(L,1)==1.0 && accept_ui() && ankw_arm());return 1;}
static int lua_anark_watch_status(lua_State *L) {char out[1536];out[0]=0;int n=srow_done("anark_watch_status",out,sizeof(out),ankw_status(out,sizeof(out)));p_lua_pushlstring(L,out,(size_t)(n>0?n:0));return 1;}
/* lockstep_faction_present.h: gate.faction_present(1) once the presentation and the trade family are armed,
 * gate.faction_present_status(), gate.faction_present_open(): 1 while this client's own faction stands in the player
 * faction's place (the Lua cores then name their own faction "player", as the stock menus do). */
/* faction_discover(1): a player's own faction discovers the zone, sector and cluster its ship enters (lockstep_faction_present.h;
 * after faction_present(1)), 1 on. */
static int lua_faction_discover(lua_State *L) {
    const int on=p_lua_tonumber(L,1)==1.0 && accept_ui() && fpres_armed;if(on) fpres_discover_on=1;p_lua_pushnumber(L,on);return 1;
}
static int lua_faction_present(lua_State *L) {p_lua_pushnumber(L,p_lua_tonumber(L,1)==1.0 && accept_ui() && fpres_arm());return 1;}
static int lua_faction_present_status(lua_State *L) {char out[1024];out[0]=0;int n=srow_done("faction_present_status",out,sizeof(out),fpres_status(out,sizeof(out)));p_lua_pushlstring(L,out,(size_t)(n>0?n:0));return 1;}
static int lua_faction_present_open(lua_State *L) {p_lua_pushnumber(L,fpres_open && GetCurrentThreadId()==ui_thread);return 1;}
/* lockstep_company_accounts.h: gate.company_accounts(1) before the first tick; gate.company_accounts_status(). */
static int lua_company_accounts(lua_State *L) {p_lua_pushnumber(L,p_lua_tonumber(L,1)==1.0 && accept_ui() && cacc_arm());return 1;}
static int lua_company_accounts_status(lua_State *L) {char out[200];out[0]=0;int n=srow_done("company_accounts_status",out,sizeof(out),cacc_status(out,sizeof(out)));p_lua_pushlstring(L,out,(size_t)(n>0?n:0));return 1;}
/* lockstep_escort_present.h: gate.escort_present(1) arms the two colour hooks; gate.escort_present_set('id,id,...') is this
 * client's escort set (its own player's protectors, decimal runtime IDs, at most ESC_MAX; '' clears it); its status. */
static int lua_escort_present(lua_State *L) {p_lua_pushnumber(L,p_lua_tonumber(L,1)==1.0 && accept_ui() && esc_arm());return 1;}
static int lua_escort_present_set(lua_State *L) {
    size_t size=0;const char *text=p_lua_tolstring(L,1,&size);uint64_t ids[ESC_MAX];unsigned n=0;
    int ok=accept_ui() && esc_armed && text && size<ESC_MAX*21u;
    while(ok && *text) {
        char *end=NULL;unsigned long long value=strtoull(text,&end,10);
        if(end==text || n>=ESC_MAX || !value) {ok=0;break;}
        ids[n++]=(uint64_t)value;text=end;
        if(*text==',') text++; else if(*text) ok=0;
    }
    p_lua_pushnumber(L,ok && esc_set(ids,n));return 1;
}
static int lua_escort_present_status(lua_State *L) {char out[160];out[0]=0;int n=srow_done("escort_present_status",out,sizeof(out),esc_status(out,sizeof(out)));p_lua_pushlstring(L,out,(size_t)(n>0?n:0));return 1;}
/* lockstep_order_drag.h: gate.order_drag_arm(); gate.order_drag(ship, number, component, x, y, z): 1 drawn there from now on,
 * 0 not; gate.order_drag() takes it back. Answers how often the map has drawn one (second result). */
static int lua_order_drag_arm(lua_State *L) {p_lua_pushnumber(L,accept_ui() && odrag_arm());p_lua_pushlstring(L,odrag_why,strlen(odrag_why));return 2;}
static int lua_order_drag(lua_State *L) {
    const double ship=p_lua_tonumber(L,1),index=p_lua_tonumber(L,2),at=p_lua_tonumber(L,3);
    float place[3];int taken=0,fine=accept_ui();
    for(int i=0;i<3;i++) {const double v=p_lua_tonumber(L,4+i);if(!isfinite(v) || fabs(v)>1e9) fine=0;place[i]=fine?(float)v:0.0f;}
    if(!fine || !(ship>=1 && ship<9007199254740992.0 && at>=1 && at<9007199254740992.0 && index>=0 && index<100000 && floor(index)==index)) odrag_clear();
    else taken=odrag_set((uint64_t)ship,(unsigned)index,(uint64_t)at,place);
    p_lua_pushnumber(L,taken);p_lua_pushnumber(L,(double)odrag_drawn);return 2;
}
/* lockstep_ui_codes.h: gate.ui_codes(1), gate.ui_codes_status(). */
static int lua_ui_codes(lua_State *L) {p_lua_pushnumber(L,p_lua_tonumber(L,1)==1.0 && accept_ui() && uicode_arm());return 1;}
static int lua_ui_codes_status(lua_State *L) {char out[256];out[0]=0;int n=srow_done("ui_codes_status",out,sizeof(out),uicode_status(out,sizeof(out)));p_lua_pushlstring(L,out,(size_t)(n>0?n:0));return 1;}
/* lockstep_swarm_seed.h: gate.swarm_seed(1), gate.swarm_seed_status(). */
static int lua_swarm_seed(lua_State *L) {p_lua_pushnumber(L,p_lua_tonumber(L,1)==1.0 && accept_ui() && swseed_arm());return 1;}
static int lua_swarm_seed_status(lua_State *L) {char out[96];out[0]=0;int n=srow_done("swarm_seed_status",out,sizeof(out),swseed_status(out,sizeof(out)));p_lua_pushlstring(L,out,(size_t)(n>0?n:0));return 1;}
static int lua_shared_listeners(lua_State *L) {p_lua_pushnumber(L,p_lua_tonumber(L,1)==1.0 && accept_ui() && pvehk_forward_arm());return 1;}
/* gate.shared_chains(1): after gate.shared_listeners(1); what slot k's forwarded event starts is slot k's. */
/* gate.autopilot_handover(1): an autopilot's stop hands the ship back to manual flight (lockstep_pilot_death.h); before the first tick. */
static int lua_autopilot_handover(lua_State *L) {p_lua_pushnumber(L,p_lua_tonumber(L,1)==1.0 && accept_ui() && pvehk_handover_arm());return 1;}
static int lua_shared_chains(lua_State *L) {p_lua_pushnumber(L,p_lua_tonumber(L,1)==1.0 && accept_ui() && pvehk_chains_arm());return 1;}
/* gate.shared_kinds(1): after gate.shared_listeners(1); the four kinds X4 posts at once on a slot's player, and event.object. */
static int lua_shared_kinds(lua_State *L) {
    const int ok=p_lua_tonumber(L,1)==1.0 && accept_ui() && pvehk_kinds_arm();
    p_lua_pushnumber(L,ok);if(ok) return 1;
    p_lua_pushlstring(L,pvehk_kinds_why,strlen(pvehk_kinds_why));return 2;   /* why it refused */
}
/* gate.faction_notices(1): after gate.shared_listeners(1), at the session's start (before the first tick); a company
 * notice about player k's ship, or in factions mode about its company, is player k's (lockstep_faction_notices.h). */
static int lua_faction_notices(lua_State *L) {
    const int ok=p_lua_tonumber(L,1)==1.0 && accept_ui() && fnot_arm();
    p_lua_pushnumber(L,ok);if(ok) return 1;
    p_lua_pushlstring(L,fnot_stage,strlen(fnot_stage));return 2;   /* why it refused */
}
/* gate.ui_plan_events(events): after gate.ui_replay, at the session's start (before the first tick); the construction map's
 * own UI events (a module put into or taken out of a station plan) reach MD on every client at the same tick
 * (lockstep_ui_plan_events.h). events: 1 when the events family is armed (else they are dropped where they were made). */
static int lua_ui_plan_events(lua_State *L) {
    const int ok=accept_ui() && uipev_arm(p_lua_tonumber(L,1)==1.0);
    p_lua_pushnumber(L,ok);if(ok) return 1;
    p_lua_pushlstring(L,uipev_stage,strlen(uipev_stage));return 2;   /* why it refused */
}
static int lua_md_media_frame(lua_State *L) {
    int n=0;if(accept_ui()) {n=mdv_frame();(void)mfs_frame();}   /* lockstep_md_fullscreen.h installs and keeps its table here too */
    p_lua_pushnumber(L,n);return 1;
}
/* lockstep_md_fullscreen.h: gate.md_fullscreen(1) after gate.md_media(1), before the first tick; its status row. */
static int lua_md_fullscreen(lua_State *L) {p_lua_pushnumber(L,p_lua_tonumber(L,1)==1.0 && accept_ui() && mfs_arm());return 1;}
/* gate.md_fullscreen_owner(): the slot whose full-screen cutscene is live now, 0 none or everybody's (a waiting save's notice). */
static int lua_md_fullscreen_owner(lua_State *L) {p_lua_pushnumber(L,accept_ui()?mfs_live_owner():0);return 1;}
static int lua_md_fullscreen_status(lua_State *L) {char out[1600];out[0]=0;int n=srow_done("md_fullscreen_status",out,sizeof(out),mfs_status(out,sizeof(out)));p_lua_pushlstring(L,out,(size_t)(n>0?n:0));return 1;}
/* gate.md_media_answer(sequence[, slot]): the apply of a captured answer of player `slot` (1 when not given; 2..N:
 * raised inside that slot's scope, lockstep_md_media.h mdv_answer_as) (1 raised, 0 gone, -1 the slot's scope refused);
 * gate.md_media_question(): the
 * interaction ID of the live notification that asks something on this client, 0 none (the scripted tests' click), and
 * its owner slot (0 everybody's); gate.md_media_question(1): only a question this client's monitor shows (the chat's
 * answer key, native_gate_chat.lua M.poll_answer). */
static int lua_md_media_answer(lua_State *L) {
    const double seq=p_lua_tonumber(L,1),slot=p_lua_tonumber(L,2);   /* no second argument: 0, slot 1's */
    const unsigned k=isfinite(slot) && slot>=2.0 && slot<=(double)PILOT_SLOTS && floor(slot)==slot?(unsigned)slot:1u;
    p_lua_pushnumber(L,accept_ui() && seq>=1.0 && seq<=4294967295.0 && floor(seq)==seq?mdv_answer_as((unsigned)seq,k):0);return 1;
}
/* gate.md_media_actor(sequence): the decimal ID of the person the question of notification `sequence` is about (its
 * interaction's first parameter, a component), '' none (lockstep_md_media.h mdv_question_actor). */
static int lua_md_media_actor(lua_State *L) {
    const double seq=p_lua_tonumber(L,1);char text[24];text[0]=0;
    const uint64_t id=accept_ui() && seq>=1.0 && seq<=4294967295.0 && floor(seq)==seq?mdv_question_actor((unsigned)seq):0;
    if(id) snprintf(text,sizeof(text),"%llu",(unsigned long long)id);
    p_lua_pushlstring(L,text,strlen(text));return 1;
}
static int lua_md_media_question(lua_State *L) {
    unsigned owner=0;const int here=p_lua_tonumber(L,1)==1.0;
    const int id=!accept_ui()?0:here?mdv_question_of(1,&owner):mdv_question();
    if(id && !here) (void)mdv_question_of(0,&owner);
    p_lua_pushnumber(L,id);p_lua_pushnumber(L,(double)owner);return 2;
}
static int lua_md_media_status(lua_State *L) {char out[1600];out[0]=0;int n=srow_done("md_media_status",out,sizeof(out),mdv_status(out,sizeof(out)));p_lua_pushlstring(L,out,(size_t)(n>0?n:0));return 1;}
/* gate.md_menu_state(1): MD's player.isinfullscreenmenu answers false on every client while the session runs. */
static int lua_md_menu_state(lua_State *L) {p_lua_pushnumber(L,p_lua_tonumber(L,1)==1.0 && accept_ui() && mdm_arm());return 1;}
static int lua_md_menu_state_status(lua_State *L) {char out[96];int n=mdm_status(out,sizeof(out));p_lua_pushlstring(L,out,(size_t)(n>0?n:0));return 1;}
/* gate.mpp_ai_frames(1|0): AI frames of a slot's own player and its ship computer run in that slot's scope (before the
 * first tick; lockstep_mission_owners.h mpp_ai_frame_enter). 1 = set. */
static int lua_mpp_ai_frames(lua_State *L) {
    const int ok=accept_ui() && mpp_armed && !stats.issued;
    if(ok) mpp_ai_on=p_lua_tonumber(L,1)==1.0;
    p_lua_pushnumber(L,ok);return 1;
}
/* gate.mpp_notices(1|0): X4's notices about a player's ship (docking, the bridge's lines) are that player's (before the
 * first tick; lockstep_mission_owners.h mpp_notice_slot). 1 = set. */
static int lua_mpp_notices(lua_State *L) {
    const int ok=accept_ui() && mpp_armed && !stats.issued;
    if(ok) mpp_notices_on=p_lua_tonumber(L,1)==1.0;
    p_lua_pushnumber(L,ok);return 1;
}
/* gate.shared_groups(1|0): an event about slot k's ship (k >= 2) reaches a script nobody owns in slot k's frame (before
 * the first tick; lockstep_mission_owners.h mpp_group_slot). 1 = set. */
static int lua_shared_groups(lua_State *L) {
    const int ok=accept_ui() && mpp_armed && !stats.issued;
    if(ok) {mpp_groups_on=p_lua_tonumber(L,1)==1.0;mpp_group_frames=0;}
    p_lua_pushnumber(L,ok);return 1;
}
/* gate.mpp_waypoint(1): player.activemissionwaypoint from each player's simulation active mission in script frames
 * (before the first tick, after the arming; lockstep_mission_waypoint.h). 1 = the property's call is ours. */
static int lua_mpp_waypoint(lua_State *L) {
    const int ok=accept_ui() && mpp_armed && !stats.issued && p_lua_tonumber(L,1)==1.0 && amw_install();
    p_lua_pushnumber(L,ok);return 1;
}
/* gate.mpp_discovery(1): mission offers discovered in lockstep, every player's in its own scope (before the first tick,
 * after the arming; lockstep_offer_discovery.h). 1 = the routine's entry is ours. */
static int lua_mpp_discovery(lua_State *L) {
    const int ok=accept_ui() && mpp_armed && !stats.issued && p_lua_tonumber(L,1)==1.0 && ofd_install();
    p_lua_pushnumber(L,ok);return 1;
}
/* gate.mpp_notice_rows(): the MPP_NOTICE rows since the last call, one per line; nil when none. */
static int lua_mpp_notice_rows(lua_State *L) {
    static char out[MPP_NOTICE_ROWS*160+16+MPP_SWITCH_ROWS*160+1+VSC_ASK_ROWS*400];int n=accept_ui()?mpp_notice_rows_text(out,MPP_NOTICE_ROWS*160+16):0;
    if(n>=0 && accept_ui()) n+=mpp_switch_rows_text(out+n,MPP_SWITCH_ROWS*160+1);   /* MPP_SWITCH rows (lockstep_mission_owners.h) */
    if(n>=0 && accept_ui()) n+=vsc_ask_text(out+n,sizeof(out)-(size_t)n);   /* lockstep_view_scenes.h: VIEW_SCENE_ASK rows */
    if(n>0) p_lua_pushlstring(L,out,(size_t)n);else p_lua_pushnil(L);return 1;
}
/* Hot join: gate.mpp_state() the table as one line (nil without room), gate.mpp_restore(text) a joiner's table (1 restored). */
static int lua_mpp_state(lua_State *L) {
    static char out[MPP_OWNERS*24+256];int n=mpp_state(out,sizeof(out));
    if(n>0) p_lua_pushlstring(L,out,(size_t)n);else p_lua_pushnil(L);
    return 1;
}
static int lua_mpp_restore(lua_State *L) {
    size_t length=0;const char *text=p_lua_tolstring(L,1,&length);
    p_lua_pushnumber(L,accept_ui() && text && mpp_restore(text,length));return 1;
}
/* A continue: gate.mpp_active_set(slot, decimal mission ID) gives slot 1..N its saved active mission back ("0": none);
 * 1 set, 0 refused (lockstep_mission_owners.h mpp_active_set: another slot's mission is refused too). */
static int lua_mpp_active_set(lua_State *L) {
    const double slot=p_lua_tonumber(L,1);size_t length=0;const char *text=p_lua_tolstring(L,2,&length);uint64_t id=0;
    int ok=accept_ui() && isfinite(slot) && slot>=1 && slot<=PILOT_SLOTS && floor(slot)==slot && text && length && length<=19;
    for(size_t i=0;ok && i<length;i++) {if(text[i]<'0' || text[i]>'9') ok=0;else id=id*10u+(uint64_t)(text[i]-'0');}
    p_lua_pushnumber(L,ok && mpp_active_set((unsigned)slot,id));return 1;
}
/* gate.mpp_active_of(slot): slot 1..N's active mission in the simulation as a decimal ID ("0" none, "" unavailable); slot 1's
 * before its first frame: X4's own value (lockstep_mission_owners.h mpp_active_of). */
static int lua_mpp_active_of(lua_State *L) {
    const double slot=p_lua_tonumber(L,1);char out[24];int n=0;
    if(accept_ui() && isfinite(slot) && slot>=1 && slot<=PILOT_SLOTS && floor(slot)==slot) {
        uint64_t id=0;if(mpp_active_of((unsigned)slot,&id)) n=snprintf(out,sizeof(out),"%llu",(unsigned long long)id);
    }
    p_lua_pushlstring(L,out,(size_t)(n>0 && n<(int)sizeof(out)?n:0));return 1;
}
/* A continue, after the saved claims: gate.mpp_active_repair() takes another slot's mission away from every slot that has it
 * as its active one: "k:hexid,..." repaired, "-" none, "" unavailable (lockstep_mission_owners.h mpp_active_repair). */
static int lua_mpp_active_repair(lua_State *L) {
    char out[PILOT_SLOTS*24+8];int n=accept_ui()?mpp_active_repair(out,sizeof(out)):0;
    p_lua_pushlstring(L,out,(size_t)(n>0 && n<(int)sizeof(out)?n:0));return 1;
}
/* A conversation's owner slot (lockstep_conversation_owner.h): gate.conversation_owner(1) before the first tick;
 * gate.conversation_owner_frame() once per tick in the probe's frame: the owner (0 nobody), -1 when a dispatch slot is not
 * ours any more; gate.conversation_owner_take(slot) at the apply of slot's replayed start (1 taken, 0 busy);
 * gate.conversation_owner_may(slot); gate.conversation_owner_status(); hot join: _state() / _restore(text). */
static int lua_conversation_owner(lua_State *L) {p_lua_pushnumber(L,p_lua_tonumber(L,1)==1.0 && accept_ui() && cvo_arm());return 1;}
/* gate.conversation_ends(1): a finished event in the ticks after its owner's release is that owner's. */
static int lua_conversation_ends(lua_State *L) {p_lua_pushnumber(L,p_lua_tonumber(L,1)==1.0 && accept_ui() && cvo_ends_arm());return 1;}
static int lua_conversation_owner_frame(lua_State *L) {
    const int ok=accept_ui() && cvo_check();
    p_lua_pushnumber(L,ok?(double)cvo_frame(stats.issued):-1.0);return 1;
}
static int lua_conversation_owner_take(lua_State *L) {
    const double slot=p_lua_tonumber(L,1);
    const unsigned grace=p_lua_tonumber(L,2)==1.0?CVO_ANSWER_GRACE:CVO_GRACE;   /* gate.conversation_owner_take(slot, 1): an answer's */
    p_lua_pushnumber(L,accept_ui() && isfinite(slot) && slot>=1 && slot<=PILOT_SLOTS && floor(slot)==slot && cvo_take_for((unsigned)slot,stats.issued,grace));return 1;
}
static int lua_conversation_owner_may(lua_State *L) {
    const double slot=p_lua_tonumber(L,1);
    p_lua_pushnumber(L,accept_ui() && isfinite(slot) && slot>=1 && slot<=PILOT_SLOTS && floor(slot)==slot && cvo_may((unsigned)slot));return 1;
}
static int lua_conversation_owner_status(lua_State *L) {char out[768];int n=cvo_status(out,sizeof(out));p_lua_pushlstring(L,out,(size_t)(n>0?n:0));return 1;}
static int lua_conversation_owner_state(lua_State *L) {
    char out[64];int n=cvo_join_state(out,sizeof(out));
    if(n>0) p_lua_pushlstring(L,out,(size_t)n);else p_lua_pushnil(L);
    return 1;
}
static int lua_conversation_owner_restore(lua_State *L) {
    size_t length=0;const char *text=p_lua_tolstring(L,1,&length);
    p_lua_pushnumber(L,accept_ui() && text && cvo_join_restore(text,length));return 1;
}
static int lua_region_camera_uncovered(lua_State *L) {p_lua_pushnumber(L,accept_ui()?rc_uncovered_now:0);return 1;}
static int lua_region_camera_frame(lua_State *L) {
    double tick=p_lua_tonumber(L,1);
    p_lua_pushnumber(L,isfinite(tick) && tick>=1 && tick<9007199254740992.0 && floor(tick)==tick && rc_frame((uint64_t)tick));return 1;
}
static int lua_weapon_fire_rng(lua_State *L) {p_lua_pushnumber(L,wfire_arm());return 1;}
static int lua_weapon_fire_rng_status(lua_State *L) {
    char out[1024];out[0]=0;int n=srow_done("weapon_fire_rng_status",out,sizeof(out),accept_ui()?wfire_status(out,sizeof(out)):0);
    if(n) p_lua_pushlstring(L,out,(size_t)n);else p_lua_pushnil(L);return 1;
}
static int lua_engine_refresh_rng(lua_State *L) {p_lua_pushnumber(L,erng_arm());return 1;}
/* gate.engine_event(1): a ship keeps its engine-parameter refresh when its controls change hands (after the refresh's arming,
 * before the first tick; lockstep_engine_event.h). 1 = the site is ours. */
static int lua_engine_event(lua_State *L) {
    const int ok=accept_ui() && erng_installed && !stats.issued && p_lua_tonumber(L,1)==1.0 && eev_install();
    p_lua_pushnumber(L,ok);return 1;
}
/* portable_math(): the CRT math entries and sin/cos helpers to src/native/portable_math (lockstep_portable_math.h). */
static int lua_portable_math(lua_State *L) {p_lua_pushnumber(L,pmath_arm());return 1;}
static int lua_portable_math_status(lua_State *L) {
    char out[320];int n=accept_ui()?pmath_status(out,sizeof(out)):0;
    if(n) p_lua_pushlstring(L,out,(size_t)n);else p_lua_pushnil(L);return 1;
}
/* safe_pos_order(): the GetSafePos solver's boxes sorted at its entry (lockstep_safe_pos_order.h). */
static int lua_safe_pos_order(lua_State *L) {const double sort=p_lua_tonumber(L,1);p_lua_pushnumber(L,(sort==0.0 || sort==1.0) && spo_arm(sort==1.0));return 1;}
/* nav_refresh_watch(from,to): NAV_REFRESH rows, which thread refreshes a navigation controller first (diagnostic;
 * lockstep_nav_refresh_watch.h; UI thread, before the first admitted frame). */
static int lua_nav_refresh_watch(lua_State *L) {
    const int ok=nrw_arm(p_lua_tonumber(L,1),p_lua_tonumber(L,2));
    if(ok) nrw_sink=crash_note_write;
    p_lua_pushnumber(L,ok);return 1;
}
/* nav_local_hold(1): a refresh asked by this client's own view does not run (lockstep_nav_refresh_watch.h's NAV_LOCAL_HOLD; a
 * session default; UI thread, before the first admitted frame). nav_local_hold_rows(): its NAV_LOCAL_HOLD rows since the
 * last call (the stack of each new reader), one a line, for the probe's log; nil none. */
static int lua_nav_local_hold(lua_State *L) {p_lua_pushnumber(L,p_lua_tonumber(L,1)==1.0 && nlh_arm());return 1;}
static int lua_nav_local_hold_rows(lua_State *L) {
    static char out[sizeof(nlh_text)];const size_t n=accept_ui()?nlh_take_rows(out,sizeof(out)):0;
    if(n) p_lua_pushlstring(L,out,n);else p_lua_pushnil(L);return 1;
}
static int lua_nav_local_hold_status(lua_State *L) {
    char out[400];out[0]=0;int n=srow_done("nav_local_hold_status",out,sizeof(out),accept_ui()?nlh_status(out,sizeof(out)):0);
    if(n) p_lua_pushlstring(L,out,(size_t)n);else p_lua_pushnil(L);return 1;
}
/* nav_stores(mask): NAV_STORES counts (1), their batched split (2), the store owner (4): only the walk's thread stores a
 * navigation refresh (lockstep_nav_refresh_watch.h; UI thread, before the first admitted frame). nav_stores_status(): the
 * summary; nav_stores_rows(tick): one NAV_STORES_THREAD line per thread that asked, for the probe's log; nil none. */
static int lua_nav_stores(lua_State *L) {
    const double m=p_lua_tonumber(L,1);p_lua_pushnumber(L,m>=1 && m<=7 && floor(m)==m && nst_arm((unsigned)m));return 1;
}
static int lua_nav_stores_status(lua_State *L) {
    char out[300];out[0]=0;int n=srow_done("nav_stores_status",out,sizeof(out),accept_ui()?nst_status(out,sizeof(out)):0);
    if(n) p_lua_pushlstring(L,out,(size_t)n);else p_lua_pushnil(L);return 1;
}
static int lua_nav_stores_rows(lua_State *L) {
    static char out[NST_THREADS*360];const double t=p_lua_tonumber(L,1);
    const size_t n=accept_ui() && t>=0?nst_rows(out,sizeof(out),(uint64_t)t):0;
    if(n) p_lua_pushlstring(L,out,n);else p_lua_pushnil(L);return 1;
}
static int lua_nav_refresh_watch_window(lua_State *L) {p_lua_pushnumber(L,accept_ui() && nrw_window(p_lua_tonumber(L,1),p_lua_tonumber(L,2)));return 1;}
/* nav_refresh_watch_owner(id): the rows only for that runtime ID's controller, with the stack (0: every controller). */
static int lua_nav_refresh_watch_owner(lua_State *L) {
    const double id=p_lua_tonumber(L,1);const int ok=accept_ui() && isfinite(id) && id>=0 && id<9007199254740992.0 && floor(id)==id;
    if(ok) nrw_owner_only=(uint64_t)id;
    p_lua_pushnumber(L,ok);return 1;
}
#include "lockstep_ik_diag.h"   /* gate.ik_joints: IKJOINT rows (native_gate_ik_diag, diagnostic) */
#include "lockstep_body_look.h"   /* gate.body_look: an object's physics bodies, scene and frame (diagnostic) */
/* impulse_diag(from,to): IMPULSE rows, the impulses on fixture bodies inside the window with the body before and its
 * velocities after (diagnostic; lockstep_impulse.h; UI thread, before the first admitted frame). */
static int lua_impulse_diag(lua_State *L) {p_lua_pushnumber(L,wai_arm(p_lua_tonumber(L,1),p_lua_tonumber(L,2)));return 1;}
static int lua_impulse_status(lua_State *L) {
    char out[300];int n=accept_ui()?wai_status(out,sizeof(out)):0;
    if(n) p_lua_pushlstring(L,out,(size_t)n);else p_lua_pushnil(L);return 1;
}
/* impulse(actor, ordinal): ordinal 0 the count of this tick's recorded calls. */
static int lua_impulse(lua_State *L) {
    const double actor=p_lua_tonumber(L,1),ordinal=p_lua_tonumber(L,2);char out[1024];
    if(!accept_ui() || !wai_installed || !isfinite(actor) || floor(actor)!=actor || actor<1 || actor>WAI_ACTORS ||
       !isfinite(ordinal) || floor(ordinal)!=ordinal || ordinal<0 || ordinal>WAI_MAX) {p_lua_pushnil(L);return 1;}
    const wai_trace *trace=&wai_traces[(unsigned)actor-1];
    if(ordinal==0) {p_lua_pushnumber(L,trace->tick==stats.issued?trace->count:0);return 1;}
    const int n=wai_text((unsigned)actor,(unsigned)ordinal,out,sizeof(out));
    if(n) p_lua_pushlstring(L,out,(size_t)n);else p_lua_pushnil(L);return 1;
}
static int lua_nav_refresh_watch_status(lua_State *L) {
    char out[400];int n=accept_ui()?nrw_status(out,sizeof(out)):0;
    if(n) p_lua_pushlstring(L,out,(size_t)n);else p_lua_pushnil(L);return 1;
}
/* spline_calc_watch(from,to): SPLINE_CALC rows, when the spline route calculator runs relative to the gated frames
 * (diagnostic; lockstep_spline_calc_watch.h; UI thread, before the first admitted frame). */
static int lua_spline_calc_watch(lua_State *L) {
    const int ok=scw_arm(p_lua_tonumber(L,1),p_lua_tonumber(L,2));
    if(ok) scw_sink=crash_note_write;
    p_lua_pushnumber(L,ok);return 1;
}
/* spline_phase(1): the spline route calculator at the frame's phase points only (lockstep_spline_calc_watch.h; opt-in, every
 * client; UI thread, before the first admitted frame). */
static int lua_spline_phase(lua_State *L) {p_lua_pushnumber(L,p_lua_tonumber(L,1)==1.0 && scw_phase_arm());return 1;}
/* nav_search(mode[, rate]): X4's nav graph search stops after a count of its steps ('steps'; rate: steps a second of its
 * limit) or keeps X4's clock and counts ('observe') (lockstep_nav_search.h; every client; UI thread, before the first
 * admitted frame). */
static int lua_nav_search(lua_State *L) {
    size_t n=0;const char *mode=p_lua_tolstring(L,1,&n);
    p_lua_pushnumber(L,navs_arm(n?mode:NULL,p_lua_tonumber(L,2)));return 1;   /* rate absent: 0, the built-in one */
}
/* nav_search_watch(from,to): NAV_SEARCH rows, a search each (diagnostic; after nav_search). */
static int lua_nav_search_watch(lua_State *L) {
    const int ok=navs_watch_arm(p_lua_tonumber(L,1),p_lua_tonumber(L,2));
    if(ok) navs_sink=crash_note_write;
    p_lua_pushnumber(L,ok);return 1;
}
static int lua_nav_search_status(lua_State *L) {
    char out[600];int n=accept_ui()?navs_status(out,sizeof(out)):0;
    if(n) p_lua_pushlstring(L,out,(size_t)n);else p_lua_pushnil(L);return 1;
}
/* route_queue_watch(from,to): ROUTE_QUEUE rows, what each phase point drains (diagnostic; lockstep_spline_calc_watch.h; with
 * the phase, UI thread, before the first admitted frame). */
static int lua_route_queue_watch(lua_State *L) {
    const int ok=rqw_arm(p_lua_tonumber(L,1),p_lua_tonumber(L,2));
    if(ok) scw_sink=crash_note_write;
    p_lua_pushnumber(L,ok);return 1;
}
/* spline_calc_delay(ms): test only, the calculator's worker sleeps ms at every job (a starved worker; one client). */
static int lua_spline_calc_delay(lua_State *L) {p_lua_pushnumber(L,scw_delay_arm(p_lua_tonumber(L,1)));return 1;}
static int lua_spline_calc_watch_status(lua_State *L) {
    char out[640];int n=accept_ui()?scw_status(out,sizeof(out)):0;
    if(n) p_lua_pushlstring(L,out,(size_t)n);else p_lua_pushnil(L);return 1;
}
/* safe_pos_dump(from,to): SAFE_POS_DUMP rows for the solver calls in [from,to] (diagnostic; config time). */
static int lua_safe_pos_dump(lua_State *L) {
    const int ok=spo_dump_set(p_lua_tonumber(L,1),p_lua_tonumber(L,2));
    if(ok) spo_dump_sink=crash_note_write;
    p_lua_pushnumber(L,ok);return 1;
}
static int lua_safe_pos_order_status(lua_State *L) {
    char out[320];int n=accept_ui()?spo_status(out,sizeof(out)):0;
    if(n) p_lua_pushlstring(L,out,(size_t)n);else p_lua_pushnil(L);return 1;
}
/* exact_reciprocal(): RCPSS/RSQRTSS to exactly rounded division and square root (lockstep_exact_reciprocal.h). */
static int lua_exact_reciprocal(lua_State *L) {p_lua_pushnumber(L,xrcp_arm());return 1;}
static int lua_exact_reciprocal_status(lua_State *L) {
    char out[320];int n=accept_ui()?xrcp_status(out,sizeof(out)):0;
    if(n) p_lua_pushlstring(L,out,(size_t)n);else p_lua_pushnil(L);return 1;
}
/* fp_env(mode): 'default' (MXCSR 0x1f80 on every X4 thread) or 'observe' (lockstep_fp_env.h). */
static int lua_fp_env(lua_State *L) {
    size_t length=0;const char *mode=p_lua_tolstring(L,1,&length);
    int m=mode && length==7 && !memcmp(mode,"default",7)?FPENV_DEFAULT:mode && length==7 && !memcmp(mode,"observe",7)?FPENV_OBSERVE:FPENV_OFF;
    p_lua_pushnumber(L,m!=FPENV_OFF && fpenv_arm(m));return 1;
}
static int lua_fp_env_status(lua_State *L) {
    char out[512];int n=accept_ui()?fpenv_status(out,sizeof(out)):0;
    if(n) p_lua_pushlstring(L,out,(size_t)n);else p_lua_pushnil(L);return 1;
}
/* decimal(): the saved-value readers to src/native/portable_math/portable_decimal.c (lockstep_decimal.h). */
static int lua_decimal(lua_State *L) {p_lua_pushnumber(L,pdec_arm());return 1;}
static int lua_decimal_status(lua_State *L) {
    char out[256];int n=accept_ui()?pdec_status(out,sizeof(out)):0;
    if(n) p_lua_pushlstring(L,out,(size_t)n);else p_lua_pushnil(L);return 1;
}
static int lua_build_rng(lua_State *L) {p_lua_pushnumber(L,brng_arm());return 1;}
/* highway_players(): every player's own superhighway (lockstep_highway_players.h); before the load, 1 armed. */
static int lua_highway_players(lua_State *L) {p_lua_pushnumber(L,accept_ui() && hwp_arm());return 1;}
static int lua_highway_players_status(lua_State *L) {   /* probed (HIGHWAY_PLAYERS): its row is cut, never nil (srow_done) */
    char out[1024];out[0]=0;const int n=srow_done("highway_players_status",out,sizeof(out),accept_ui()?hwp_status(out,sizeof(out)):0);
    if(n) p_lua_pushlstring(L,out,(size_t)n);else p_lua_pushnil(L);return 1;
}
/* dock_store(observe): a docked ship with any player aboard stays on its pad (lockstep_dock_store.h); before the load, 1 armed. */
static int lua_dock_store(lua_State *L) {p_lua_pushnumber(L,accept_ui() && dks_arm(p_lua_tonumber(L,1)==1));return 1;}
static int lua_dock_store_status(lua_State *L) {
    char out[512];int n=accept_ui()?dks_status(out,sizeof(out)):0;
    if(n) p_lua_pushlstring(L,out,(size_t)n);else p_lua_pushnil(L);return 1;
}
/* pilot_travel(): players 2..N's travel drive tells its player (lockstep_pilot_travel.h); before the load, 1 armed. */
static int lua_pilot_travel(lua_State *L) {p_lua_pushnumber(L,accept_ui() && ptrv_arm());return 1;}
static int lua_pilot_travel_status(lua_State *L) {
    char out[1024];int n=accept_ui()?ptrv_status(out,sizeof(out)):0;
    if(n) p_lua_pushlstring(L,out,(size_t)n);else p_lua_pushnil(L);return 1;
}
/* gate_sweep(): a ship that passes a gate or an accelerator between two steps goes through (lockstep_gate_sweep.h); before
 * the load, 1 armed. */
static int lua_gate_sweep(lua_State *L) {p_lua_pushnumber(L,accept_ui() && gsw_arm());return 1;}
static int lua_gate_sweep_status(lua_State *L) {
    char out[256];int n=accept_ui()?gsw_status(out,sizeof(out)):0;
    if(n) p_lua_pushlstring(L,out,(size_t)n);else p_lua_pushnil(L);return 1;
}
/* ship_bodies(): ships have physics bodies near every player (lockstep_ship_bodies.h); before the load, 1 armed. */
static int lua_ship_bodies(lua_State *L) {p_lua_pushnumber(L,accept_ui() && sbody_arm());return 1;}
static int lua_ship_bodies_status(lua_State *L) {
    char out[256];int n=accept_ui()?sbody_status(out,sizeof(out)):0;
    if(n) p_lua_pushlstring(L,out,(size_t)n);else p_lua_pushnil(L);return 1;
}
/* turret_assist(): a player 2..N ship's turrets in "attack my current target" take that player's target
 * (lockstep_turret_assist.h); before the load, 1 armed. */
static int lua_turret_assist(lua_State *L) {p_lua_pushnumber(L,accept_ui() && tast_arm());return 1;}
static int lua_turret_assist_status(lua_State *L) {
    char out[320];int n=accept_ui()?tast_status(out,sizeof(out)):0;
    if(n) p_lua_pushlstring(L,out,(size_t)n);else p_lua_pushnil(L);return 1;
}
/* turret_boot(): no turret weapon-mode update before the first admitted step (lockstep_turret_boot.h); before the load,
 * 1 armed. */
static int lua_turret_boot(lua_State *L) {p_lua_pushnumber(L,accept_ui() && tboot_arm());return 1;}
static int lua_turret_boot_status(lua_State *L) {
    char out[256];int n=accept_ui()?tboot_status(out,sizeof(out)):0;
    if(n) p_lua_pushlstring(L,out,(size_t)n);else p_lua_pushnil(L);return 1;
}
/* hud_weapons(): the HUD weapon panel's active weapons by X4's group rule for the player the HUD presents
 * (lockstep_hud_weapons.h); in a session, 1 armed. */
static int lua_hud_weapons(lua_State *L) {p_lua_pushnumber(L,accept_ui() && hudw_arm());return 1;}
/* pilot_bomb(): the suit's bomb launcher of every player by its record (lockstep_pilot_bomb.h); in a session with the stock
 * piloting, 1 armed. pilot_bomb_status(): its row. */
static int lua_pilot_bomb(lua_State *L) {p_lua_pushnumber(L,accept_ui() && pbomb_arm());return 1;}
/* pilot_bomb_script(1|0): test only, this client's captures without a pick take its soft target as one (lockstep_pilot_bomb.h). */
static int lua_pilot_bomb_script(lua_State *L) {
    const double on=p_lua_tonumber(L,1);const int ok=accept_ui() && pbomb_installed && (on==0.0 || on==1.0);
    if(ok) pbomb_script=on==1.0;
    p_lua_pushnumber(L,ok);return 1;
}
static int lua_pilot_bomb_status(lua_State *L) {
    char out[2048];out[0]=0;int n=srow_done("pilot_bomb_status",out,sizeof(out),accept_ui()?pbomb_status(out,sizeof(out)):0);
    if(n) p_lua_pushlstring(L,out,(size_t)n);else p_lua_pushnil(L);return 1;
}
/* anim_clock(): animation sequences go on at the time their stages ended (lockstep_anim_clock.h); before the load, 1 armed. */
/* anim_clock([rule]): nil the default (a client's own sample of a unit with waiting listeners held), 'ends' the clock alone,
 * 'events' also a client's own sample of a unit whose state machine takes events. */
static int lua_anim_clock(lua_State *L) {
    size_t n=0;const char *rule=p_lua_tolstring(L,1,&n);
    const int which=!rule?1:n==4 && !memcmp(rule,"ends",4)?0:n==3 && !memcmp(rule,"any",3)?1:n==4 && !memcmp(rule,"next",4)?2:
                    n==6 && !memcmp(rule,"events",6)?3:-1;
    p_lua_pushnumber(L,accept_ui() && which>=0 && animc_arm(which));return 1;
}
/* anim_clock_present(1|0): the holds count the render pass inside a presentation scope as drawn (native_gate_anim_clock_present,
 * lockstep_anim_clock.h); 1 when set. */
static int lua_anim_clock_present(lua_State *L) {
    const double on=p_lua_tonumber(L,1);const int ok=accept_ui() && (on==0.0 || on==1.0);
    if(ok) animc_present_render=on==1.0;
    p_lua_pushnumber(L,ok);return 1;
}
/* anim_clock_rest(1|0): a sequence at rest is answered at once (native_gate_anim_clock_rest, lockstep_anim_clock.h); 1 when set. */
static int lua_anim_clock_rest(lua_State *L) {
    const double on=p_lua_tonumber(L,1);const int ok=accept_ui() && animc_installed && (on==0.0 || on==1.0);
    if(ok) animc_rest=on==1.0;
    p_lua_pushnumber(L,ok);return 1;
}
static int lua_anim_clock_status(lua_State *L) {char out[1024];out[0]=0;int n=srow_done("anim_clock_status",out,sizeof(out),accept_ui()?animc_status(out,sizeof(out)):0);p_lua_pushlstring(L,out,(size_t)(n>0?n:0));return 1;}
static int lua_anim_clock_hold_row(lua_State *L) {
    double index=p_lua_tonumber(L,1);char out[384];int n=0;
    if(accept_ui() && isfinite(index) && index>=0 && index<9007199254740992.0 && floor(index)==index) n=animc_hold_row_text((uint64_t)index,out,sizeof(out));
    if(n) p_lua_pushlstring(L,out,(size_t)n);else p_lua_pushnil(L);return 1;
}
/* anim_clock_def_row(i): kept definition i of the rule 'events' (ANIM_CLOCK_DEF_ROW, lockstep_anim_clock.h), nil past the last. */
static int lua_anim_clock_def_row(lua_State *L) {
    double index=p_lua_tonumber(L,1);char out[256];int n=0;
    if(accept_ui() && isfinite(index) && index>=0 && index<ANIMC_DEFINITIONS && floor(index)==index) n=animc_definition_row_text((unsigned)index,out,sizeof(out));
    if(n) p_lua_pushlstring(L,out,(size_t)n);else p_lua_pushnil(L);return 1;
}
static int lua_hud_weapons_status(lua_State *L) {
    char out[1536];out[0]=0;int n=srow_done("hud_weapons_status",out,sizeof(out),accept_ui()?hudw_status(out,sizeof(out)):0);
    if(n) p_lua_pushlstring(L,out,(size_t)n);else p_lua_pushnil(L);return 1;
}
/* cover_slots(): every player's cover and ship stance (lockstep_cover_slots.h); before the load, 1 armed.
 * cover_slots_look(k): slot k's cover as the simulation holds it (read only). */
static int lua_cover_slots(lua_State *L) {p_lua_pushnumber(L,accept_ui() && pcov_arm());return 1;}
static int lua_cover_slots_status(lua_State *L) {
    char out[512];int n=accept_ui()?pcov_status(out,sizeof(out)):0;
    if(n) p_lua_pushlstring(L,out,(size_t)n);else p_lua_pushnil(L);return 1;
}
static int lua_cover_slots_look(lua_State *L) {
    const double slot=p_lua_tonumber(L,1);char out[320];int n=0;
    if(accept_ui() && isfinite(slot) && slot>=1 && slot<=PILOT_SLOTS && floor(slot)==slot) n=pcov_look((unsigned)slot,out,sizeof(out));
    if(n>0 && (size_t)n<sizeof(out)) p_lua_pushlstring(L,out,(size_t)n);else p_lua_pushnil(L);return 1;
}
/* ui_cargo(mode): 'block' or 'observe'. */
static int lua_ui_cargo(lua_State *L) {
    size_t length=0;const char *mode=p_lua_tolstring(L,1,&length);
    int m=mode && length==5 && !memcmp(mode,"block",5)?UIC_BLOCK:mode && length==7 && !memcmp(mode,"observe",7)?UIC_OBSERVE:-1;
    p_lua_pushnumber(L,m>0 && uic_arm(m));return 1;
}
static int lua_supply_rows(lua_State *L) {p_lua_pushnumber(L,spr_arm());return 1;}
static int lua_supply_rows_status(lua_State *L) {
    char out[256];int n=accept_ui()?spr_status(out,sizeof(out)):0;
    if(n) p_lua_pushlstring(L,out,(size_t)n);else p_lua_pushnil(L);return 1;
}
static int lua_supply_row(lua_State *L) {
    double index=p_lua_tonumber(L,1);char out[320];int n=0;
    if(accept_ui() && isfinite(index) && index>=0 && index<9007199254740992.0 && floor(index)==index) n=spr_row((uint64_t)index,out,sizeof(out));
    if(n) p_lua_pushlstring(L,out,(size_t)n);else p_lua_pushnil(L);return 1;
}
/* ui_lazy(mode): 'observe' or 'block'. */
static int lua_ui_lazy(lua_State *L) {
    size_t length=0;const char *mode=p_lua_tolstring(L,1,&length);
    int m=mode && length==5 && !memcmp(mode,"block",5)?UL_BLOCK:mode && length==3 && !memcmp(mode,"key",3)?UL_KEY:mode && length==7 && !memcmp(mode,"observe",7)?UL_OBSERVE:-1;
    double from=p_lua_tonumber(L,2),to=p_lua_tonumber(L,3);int window=1;
    if(isfinite(from) && isfinite(to) && to>0) window=from>=1 && to>=from && to<9007199254740992.0 && floor(from)==from && floor(to)==to &&
        ul_window((uint64_t)from,(uint64_t)to);
    p_lua_pushnumber(L,m>0 && window && ul_arm(m));return 1;
}
/* supply_wants(from, to): the row window in ticks. */
static int lua_supply_wants(lua_State *L) {
    double from=p_lua_tonumber(L,1),to=p_lua_tonumber(L,2);
    int ok=isfinite(from) && isfinite(to) && from>=1 && to>=from && to<9007199254740992.0 && floor(from)==from && floor(to)==to;
    p_lua_pushnumber(L,ok && sw_arm((uint64_t)from,(uint64_t)to));return 1;
}
static int lua_supply_wants_status(lua_State *L) {
    char out[256];int n=accept_ui()?sw_status(out,sizeof(out)):0;
    if(n) p_lua_pushlstring(L,out,(size_t)n);else p_lua_pushnil(L);return 1;
}
static int lua_supply_wants_row(lua_State *L) {
    double index=p_lua_tonumber(L,1);char out[384];int n=0;
    if(accept_ui() && isfinite(index) && index>=0 && index<9007199254740992.0 && floor(index)==index) n=sw_row((uint64_t)index,out,sizeof(out));
    if(n) p_lua_pushlstring(L,out,(size_t)n);else p_lua_pushnil(L);return 1;
}
/* loadout_order(mode, from, to): 'observe' or 'canonical'; the row window in ticks is optional. */
static int lua_loadout_order(lua_State *L) {
    size_t length=0;const char *mode=p_lua_tolstring(L,1,&length);
    int m=mode && length==9 && !memcmp(mode,"canonical",9)?LL_CANONICAL:mode && length==7 && !memcmp(mode,"observe",7)?LL_OBSERVE:-1;
    double from=p_lua_tonumber(L,2),to=p_lua_tonumber(L,3);int window=1;
    if(isfinite(from) && isfinite(to) && to>0) window=from>=1 && to>=from && to<9007199254740992.0 && floor(from)==from && floor(to)==to &&
        ll_window((uint64_t)from,(uint64_t)to);
    p_lua_pushnumber(L,m>0 && window && ll_arm(m));return 1;
}
static int lua_loadout_order_status(lua_State *L) {
    char out[384];int n=accept_ui()?ll_status(out,sizeof(out)):0;
    if(n) p_lua_pushlstring(L,out,(size_t)n);else p_lua_pushnil(L);return 1;
}
static int lua_loadout_order_row(lua_State *L) {
    double index=p_lua_tonumber(L,1);char out[512];int n=0;
    if(accept_ui() && isfinite(index) && index>=0 && index<9007199254740992.0 && floor(index)==index) n=ll_row((uint64_t)index,out,sizeof(out));
    if(n) p_lua_pushlstring(L,out,(size_t)n);else p_lua_pushnil(L);return 1;
}
#define fr_status fr_status_win /* the status with Windows' own fields (FR26, lockstep_fp_redirect_win.h) */
#include "lockstep_fp_redirect_lua.h"
#undef fr_status
/* step_trace(id): a saved ID (16 hex digits) to trace; step_trace_arm(ticks); status; rows. */
static int lua_step_trace(lua_State *L) {
    size_t length=0;const char *text=p_lua_tolstring(L,1,&length);uint64_t id=0;int ok=text && length==16;
    for(size_t i=0;ok && i<16;i++) {
        const char c=text[i];ok=(c>='0' && c<='9') || (c>='a' && c<='f');
        id=id*16+(uint64_t)(c<='9'?c-'0':c-'a'+10);
    }
    p_lua_pushnumber(L,ok && st_watch(id));return 1;
}
static int lua_step_trace_arm(lua_State *L) {
    double ticks=p_lua_tonumber(L,1);
    p_lua_pushnumber(L,isfinite(ticks) && ticks>=1 && ticks<=ST_TICKS_MAX && floor(ticks)==ticks && st_arm((uint64_t)ticks));return 1;
}
static int lua_step_trace_status(lua_State *L) {
    char out[1280];int n=accept_ui()?st_status(out,sizeof(out)):0;
    if(n) p_lua_pushlstring(L,out,(size_t)n);else p_lua_pushnil(L);return 1;
}
/* step_chain(): FR8's hooks with the step trace (native_gate_step_chain), before step_trace_arm. */
static int lua_step_chain(lua_State *L) {p_lua_pushnumber(L,st_chain_want());return 1;}
static int lua_step_trace_row(lua_State *L) {
    double index=p_lua_tonumber(L,1);char out[1024];int n=0;
    if(accept_ui() && isfinite(index) && index>=0 && index<9007199254740992.0 && floor(index)==index) n=st_row((uint64_t)index,out,sizeof(out));
    if(n) p_lua_pushlstring(L,out,(size_t)n);else p_lua_pushnil(L);return 1;
}
/* The marks go in at the start of tick win_cov_from (default 1) instead of tick 1, as on the Linux gate
 * (linux/gate_coverage.h lx_cov_from): after the modules that hook function entries when the pilot window opens (the
 * stock path at its window start: the Windows input trace's trace-w5 stopped there with 155 when marks were already
 * out), so those entries start with their jmp and are skipped. Ticks in the rows stay absolute; the window still ends
 * after tick N, so from <= N. */
static unsigned win_cov_from=1;
static void win_cov_frame(uint64_t tick) {
    if(win_cov_from==1) {cov_frame(tick);return;} /* the shared window */
    if(!cov_armed || cov_done) return;
    if(tick>=win_cov_from && !cov_open) cov_mark();
    if(tick>cov_ticks) cov_unmark();
}
/* gate.coverage(N[, from]): a missing from (0) is tick 1. */
static int lua_coverage(lua_State *L) {
    double ticks=p_lua_tonumber(L,1);int ok=isfinite(ticks) && ticks>=1 && ticks<=6000 && floor(ticks)==ticks;
    double from=p_lua_tonumber(L,2);if(from==0) from=1;
    if(ok && !(isfinite(from) && from>=1 && from<=ticks && floor(from)==from)) {cov_stage="from";ok=0;}
    if(ok && cov_armed && (unsigned)from!=win_cov_from) ok=0;
    if(ok && !cov_armed && !cov_count && !cov_load()) {cov_stage="list";ok=0;}
    ok=ok && cov_arm((unsigned)ticks);
    if(ok) win_cov_from=(unsigned)from;
    p_lua_pushnumber(L,ok);return 1;
}
static int lua_coverage_frame(lua_State *L) {
    double tick=p_lua_tonumber(L,1);
    if(accept_ui() && isfinite(tick) && tick>=1 && floor(tick)==tick) win_cov_frame((uint64_t)tick);
    p_lua_pushnumber(L,1);return 1;
}
static int lua_coverage_status(lua_State *L) {
    char out[384];int n=accept_ui()?cov_status(out,sizeof(out)):0;
    if(n) p_lua_pushlstring(L,out,(size_t)n);else p_lua_pushnil(L);return 1;
}
static int lua_coverage_row(lua_State *L) {
    double index=p_lua_tonumber(L,1);char out[128];int n=0;
    if(accept_ui() && isfinite(index) && index>=0 && floor(index)==index) n=cov_row((uint64_t)index,out,sizeof(out));
    if(n) p_lua_pushlstring(L,out,(size_t)n);else p_lua_pushnil(L);return 1;
}
/* macro_arena(): macros in id hash order. */
static int lua_macro_arena(lua_State *L) {
    p_lua_pushnumber(L,ma_arm());return 1;
}
static int lua_macro_arena_status(lua_State *L) {
    char out[512];int n=accept_ui()?ma_status(out,sizeof(out)):0;
    if(n) p_lua_pushlstring(L,out,(size_t)n);else p_lua_pushnil(L);return 1;
}
/* The drain is also where the database is audited: on the thread that creates macros. */
static int lua_macro_arena_row(lua_State *L) {
    double index=p_lua_tonumber(L,1);char out[256];int n=0;
    if(accept_ui()) ma_on_drain();
    if(accept_ui() && isfinite(index) && index>=0 && index<9007199254740992.0 && floor(index)==index) n=ma_row((uint64_t)index,out,sizeof(out));
    if(n) p_lua_pushlstring(L,out,(size_t)n);else p_lua_pushnil(L);return 1;
}
/* pick_order(mode, from, to): 'observe' or 'canonical'; the row window in ticks is optional. */
static int lua_pick_order(lua_State *L) {
    size_t length=0;const char *mode=p_lua_tolstring(L,1,&length);
    int m=mode && length==9 && !memcmp(mode,"canonical",9)?PO_CANONICAL:mode && length==7 && !memcmp(mode,"observe",7)?PO_OBSERVE:-1;
    double from=p_lua_tonumber(L,2),to=p_lua_tonumber(L,3);int window=1;
    if(isfinite(from) && isfinite(to) && to>0) window=from>=1 && to>=from && to<9007199254740992.0 && floor(from)==from && floor(to)==to &&
        po_window((uint64_t)from,(uint64_t)to);
    p_lua_pushnumber(L,m>0 && window && po_arm(m));return 1;
}
static int lua_pick_order_status(lua_State *L) {
    char out[384];int n=accept_ui()?po_status(out,sizeof(out)):0;
    if(n) p_lua_pushlstring(L,out,(size_t)n);else p_lua_pushnil(L);return 1;
}
static int lua_pick_order_row(lua_State *L) {
    double index=p_lua_tonumber(L,1);char out[256];int n=0;
    if(accept_ui() && isfinite(index) && index>=0 && index<9007199254740992.0 && floor(index)==index) n=po_row((uint64_t)index,out,sizeof(out));
    if(n) p_lua_pushlstring(L,out,(size_t)n);else p_lua_pushnil(L);return 1;
}
/* order_canon(mode, from, to): 'observe' or 'canonical'; the row window in ticks is optional. */
static int lua_order_canon(lua_State *L) {
    size_t length=0;const char *mode=p_lua_tolstring(L,1,&length);
    int m=mode && length==9 && !memcmp(mode,"canonical",9)?OC_CANONICAL:mode && length==7 && !memcmp(mode,"observe",7)?OC_OBSERVE:-1;
    double from=p_lua_tonumber(L,2),to=p_lua_tonumber(L,3);int window=1;
    if(isfinite(from) && isfinite(to) && to>0) window=from>=1 && to>=from && to<9007199254740992.0 && floor(from)==from && floor(to)==to &&
        oc_window((uint64_t)from,(uint64_t)to);
    p_lua_pushnumber(L,m>0 && window && oc_arm(m));return 1;
}
static int lua_order_canon_status(lua_State *L) {
    char out[384];int n=accept_ui()?oc_status(out,sizeof(out)):0;
    if(n) p_lua_pushlstring(L,out,(size_t)n);else p_lua_pushnil(L);return 1;
}
static int lua_order_canon_row(lua_State *L) {
    double index=p_lua_tonumber(L,1);char out[512];int n=0;
    if(accept_ui() && isfinite(index) && index>=0 && index<9007199254740992.0 && floor(index)==index) n=oc_row((uint64_t)index,out,sizeof(out));
    if(n) p_lua_pushlstring(L,out,(size_t)n);else p_lua_pushnil(L);return 1;
}
/* address_order(tick): the macro and ware orders now and at that tick. */
static int lua_address_order(lua_State *L) {
    double tick=p_lua_tonumber(L,1);
    int ok=isfinite(tick) && tick>=1 && tick<=18000 && floor(tick)==tick;
    p_lua_pushnumber(L,ok && ao_arm((uint64_t)tick));return 1;
}
static int lua_address_order_status(lua_State *L) {
    char out[256];int n=accept_ui()?ao_status(out,sizeof(out)):0;
    if(n) p_lua_pushlstring(L,out,(size_t)n);else p_lua_pushnil(L);return 1;
}
static int lua_address_order_row(lua_State *L) {
    double index=p_lua_tonumber(L,1);char out[512];int n=0;
    if(accept_ui()) ao_on_tick();
    if(accept_ui() && isfinite(index) && index>=0 && index<9007199254740992.0 && floor(index)==index) n=ao_row((uint64_t)index,out,sizeof(out));
    if(n) p_lua_pushlstring(L,out,(size_t)n);else p_lua_pushnil(L);return 1;
}
/* gate.ui_exports('observe'|'block'): native_gate_ui_exports, lockstep_ui_exports.h. Before the snapshot load. */
static int lua_ui_exports(lua_State *L) {
    size_t length=0;const char *mode=p_lua_tolstring(L,1,&length);
    int m=mode && length==7 && !memcmp(mode,"observe",7)?UX_OBSERVE:mode && length==5 && !memcmp(mode,"block",5)?UX_BLOCK:UX_OFF;
    p_lua_pushnumber(L,m!=UX_OFF && ux_arm(m));return 1;
}
/* gate.ui_exports_relay_kinds(name, kinds): relay a hooked export (lockstep_ui_exports.h); 1 on success. */
static int lua_ui_exports_relay_kinds(lua_State *L) {
    size_t length=0,count=0;const char *name=p_lua_tolstring(L,1,&length),*kinds=p_lua_tolstring(L,2,&count);
    p_lua_pushnumber(L,name && kinds && ux_installed && ux_mark_relay(name,length,kinds,count));return 1;
}
/* gate.ui_exports_take(): the oldest captured UI call as hex, or nil. */
static int lua_ui_exports_take(lua_State *L) {
    char out[2*UX_RECORD+1];int n=accept_ui()?ux_take(out,sizeof(out)):0;
    if(n) p_lua_pushlstring(L,out,(size_t)n);else p_lua_pushnil(L);return 1;
}
/* gate.ui_exports_name(index): the hooked export's name, or nil. */
static int lua_ui_exports_name(lua_State *L) {
    double index=p_lua_tonumber(L,1);
    if(isfinite(index) && index>=0 && index<ux_count && floor(index)==index) p_lua_pushlstring(L,ux_name[(unsigned)index],strlen(ux_name[(unsigned)index]));
    else p_lua_pushnil(L);
    return 1;
}
/* gate.ui_exports_address(index): the hooked export's original entry (a number; user-mode addresses fit a
 * double), for the relay's replay through a function pointer: X4 refuses some FFI symbols to extension
 * code, and the pointer neither resolves a symbol nor passes the stub. */
static int lua_ui_exports_address(lua_State *L) {
    double index=p_lua_tonumber(L,1);
    if(ux_installed && isfinite(index) && index>=0 && index<ux_count && floor(index)==index) p_lua_pushnumber(L,(double)(uintptr_t)ux_target[(unsigned)index]);
    else p_lua_pushnil(L);
    return 1;
}
/* gate.runtime_of(key): this client's runtime ID (16 hex) of a portable key (saved, or created with
 * bit 63), or nil. Saved keys: the first entry of the import table with that saved ID (the sorted index once sealed). */
static int lua_runtime_of(lua_State *L) {
    size_t length=0;const char *text=p_lua_tolstring(L,1,&length);uint64_t key=0,runtime=0;
    if(!text || length!=16) {p_lua_pushnil(L);return 1;}
    for(unsigned i=0;i<16;i++) {char c=text[i];unsigned d=c>='0'&&c<='9'?c-'0':c>='a'&&c<='f'?c-'a'+10:16;if(d>15) {p_lua_pushnil(L);return 1;}key=(key<<4)|d;}
    if(key&CREATED_BIT) runtime=created_runtime_of(key);
    else if(key) runtime=world_identity_runtime_of(key);   /* the sorted index once sealed (lockstep_world_identity.h) */
    if(!runtime) {p_lua_pushnil(L);return 1;}
    char out[17];snprintf(out,sizeof(out),"%016llx",(unsigned long long)runtime);p_lua_pushlstring(L,out,16);return 1;
}
/* gate.key_of(runtime): the portable key (16 hex) of this client's runtime ID (16 hex), or nil when the
 * object has none: the Lua-global relay's component arguments, the inverse of runtime_of. */
static int lua_key_of(lua_State *L) {
    size_t length=0;const char *text=p_lua_tolstring(L,1,&length);uint64_t runtime=0,key;unsigned klass;
    if(!text || length!=16) {p_lua_pushnil(L);return 1;}
    for(unsigned i=0;i<16;i++) {char c=text[i];unsigned d=c>='0'&&c<='9'?c-'0':c>='a'&&c<='f'?c-'a'+10:16;if(d>15) {p_lua_pushnil(L);return 1;}runtime=(runtime<<4)|d;}
    if(!runtime || !(key=world_identity_key(runtime,&klass))) {p_lua_pushnil(L);return 1;}
    char out[17];snprintf(out,sizeof(out),"%016llx",(unsigned long long)key);p_lua_pushlstring(L,out,16);return 1;
}
/* gate.ui_exports_block(name): mark a hooked export for 'block'; 1 if hooked. */
static int lua_ui_exports_block(lua_State *L) {
    size_t length=0;const char *name=p_lua_tolstring(L,1,&length);
    p_lua_pushnumber(L,name && ux_installed && ux_mark_block(name,length));return 1;
}
/* The userdata view (lockstep_userdata.h): gate.userdata_view(1) arms it (UI thread, before the snapshot load);
 * gate.userdata_status(); gate.userdata_state() a saver's documents for the join package; gate.userdata_restore(text) a
 * joiner's documents become those (before its first tick). */
static int lua_userdata_view(lua_State *L) {p_lua_pushnumber(L,p_lua_tonumber(L,1)==1.0 && accept_ui() && udv_arm());return 1;}
static int lua_userdata_status(lua_State *L) {char out[768];int n=accept_ui()?udv_status(out,sizeof(out)):0;p_lua_pushlstring(L,out,(size_t)(n>0?n:0));return 1;}
static int lua_userdata_state(lua_State *L) {
    static char out[UDV_STATE_MAX];int n=accept_ui() && udv_armed?udv_state(out,sizeof(out)):0;
    if(n>0) p_lua_pushlstring(L,out,(size_t)n);else p_lua_pushnil(L);return 1;
}
static int lua_userdata_restore(lua_State *L) {
    size_t length=0;const char *text=p_lua_tolstring(L,1,&length);
    p_lua_pushnumber(L,accept_ui() && udv_armed && text && strlen(text)==length && udv_restore_state(text));return 1;
}
static int lua_ui_exports_status(lua_State *L) {
    char out[1536];out[0]=0;int n=srow_done("ui_exports_status",out,sizeof(out),accept_ui()?ux_status(out,sizeof(out)):0);
    if(n) p_lua_pushlstring(L,out,(size_t)n);else p_lua_pushnil(L);return 1;
}
static int lua_ui_exports_row(lua_State *L) {
    double index=p_lua_tonumber(L,1);char out[256];
    int n=accept_ui() && isfinite(index) && index>=0 && floor(index)==index?ux_row_text((uint64_t)index,out,sizeof(out)):0;
    if(n) p_lua_pushlstring(L,out,(size_t)n);else p_lua_pushnil(L);return 1;
}
/* gate.ui_exports_relay(1|0): bracket the probe's application of relayed commands (calls inside are not UI writes). */
static int lua_ui_exports_relay(lua_State *L) {
    double on=p_lua_tonumber(L,1);
    if(on==1) InterlockedIncrement(&ux_relay_depth);else if(InterlockedCompareExchange(&ux_relay_depth,0,0)>0) InterlockedDecrement(&ux_relay_depth);
    p_lua_pushnumber(L,(double)InterlockedCompareExchange(&ux_relay_depth,0,0));return 1;
}
/* gate.ui_lazy_callers(): simulation calls per call site (UI_LAZY_CALLERS). */
static int lua_ui_lazy_callers(lua_State *L) {
    static char out[65536];out[0]=0;int n=srow_done("ui_lazy_callers",out,sizeof(out),accept_ui()?ul_callers_text(out,sizeof(out)):0);
    if(n) p_lua_pushlstring(L,out,(size_t)n);else p_lua_pushnil(L);return 1;
}
static int lua_ui_lazy_status(lua_State *L) {
    char out[1536];out[0]=0;int n=srow_done("ui_lazy_status",out,sizeof(out),accept_ui()?ul_status(out,sizeof(out)):0);
    if(n) p_lua_pushlstring(L,out,(size_t)n);else p_lua_pushnil(L);return 1;
}
static int lua_ui_lazy_row(lua_State *L) {
    double index=p_lua_tonumber(L,1);char out[288];int n=0;
    if(accept_ui() && isfinite(index) && index>=0 && index<9007199254740992.0 && floor(index)==index) n=ul_row((uint64_t)index,out,sizeof(out));
    if(n) p_lua_pushlstring(L,out,(size_t)n);else p_lua_pushnil(L);return 1;
}
static int lua_ui_cargo_status(lua_State *L) {
    char out[512];out[0]=0;int n=srow_done("ui_cargo_status",out,sizeof(out),accept_ui()?uic_status(out,sizeof(out)):0);
    if(n) p_lua_pushlstring(L,out,(size_t)n);else p_lua_pushnil(L);return 1;
}
static int lua_ui_cargo_row(lua_State *L) {
    double index=p_lua_tonumber(L,1);char out[256];int n=0;
    if(accept_ui() && isfinite(index) && index>=0 && index<9007199254740992.0 && floor(index)==index) n=uic_row((uint64_t)index,out,sizeof(out));
    if(n) p_lua_pushlstring(L,out,(size_t)n);else p_lua_pushnil(L);return 1;
}
static int lua_build_rng_status(lua_State *L) {
    char out[256];int n=accept_ui()?brng_status(out,sizeof(out)):0;
    if(n) p_lua_pushlstring(L,out,(size_t)n);else p_lua_pushnil(L);return 1;
}
static int lua_engine_refresh_rng_status(lua_State *L) {
    char out[1024];out[0]=0;int n=accept_ui()?erng_status(out,sizeof(out)):0;
    if(n>0) n+=eev_status(out+n,sizeof(out)-(size_t)n);
    n=srow_done("engine_refresh_rng_status",out,sizeof(out),n);
    if(n) p_lua_pushlstring(L,out,(size_t)n);else p_lua_pushnil(L);return 1;
}
/* physics_trace(rows): rows = the last tick with body/contact rows (0: step rows only). */
static int lua_physics_trace(lua_State *L) {
    double rows=p_lua_tonumber(L,1);
    p_lua_pushnumber(L,isfinite(rows) && rows>=0 && rows<=PTRACE_ROW_TICKS_MAX && floor(rows)==rows && ptrace_arm((unsigned)rows));return 1;
}
/* physics_trace_children(ticks[, from]): PHYSICS_CHILD rows for ticks from..ticks (default from 1; after physics_trace). */
static int lua_physics_trace_children(lua_State *L) {
    double ticks=p_lua_tonumber(L,1),from=p_lua_tonumber(L,2);if(from==0) from=1; /* absent: 1 */
    p_lua_pushnumber(L,isfinite(ticks) && ticks>=1 && ticks<=PTRACE_CHILD_TICKS_MAX && floor(ticks)==ticks && isfinite(from) && from>=1 &&
                       from<=ticks && floor(from)==from && ptrace_children_arm((unsigned)ticks,(unsigned)from));return 1;
}
/* physics_trace_from(from): body and contact rows only from tick `from` on (after physics_trace with rows >= from). */
static int lua_physics_trace_from(lua_State *L) {
    double from=p_lua_tonumber(L,1);
    p_lua_pushnumber(L,isfinite(from) && from>=1 && from<=PTRACE_ROW_TICKS_MAX && floor(from)==from && ptrace_from_arm((unsigned)from));return 1;
}
/* physics_trace_saved(): PHYSICS_BODY rows for saved bodies too (after physics_trace with rows >= 1). */
static int lua_physics_trace_saved(lua_State *L) {p_lua_pushnumber(L,ptrace_saved_arm());return 1;}
static int lua_physics_trace_status(lua_State *L) {
    char out[2048];out[0]=0;int n=srow_done("physics_trace_status",out,sizeof(out),accept_ui()?ptrace_status(out,sizeof(out)):0);
    if(n) p_lua_pushlstring(L,out,(size_t)n);else p_lua_pushnil(L);return 1;
}
/* physics_trace_row(kind, index, final): kind 0 step, 1 body, 2 contact, 3 child; body,
 * contact and child rows of the current tick only with final (at stop). */
static int lua_physics_trace_row(lua_State *L) {
    double kind=p_lua_tonumber(L,1),index=p_lua_tonumber(L,2),final=p_lua_tonumber(L,3);char out[1024];int n=0;
    if(accept_ui() && isfinite(kind) && kind>=0 && kind<=3 && floor(kind)==kind && isfinite(index) && index>=0 &&
       index<9007199254740992.0 && floor(index)==index) n=ptrace_row((unsigned)kind,(uint64_t)index,final==1,out,sizeof(out));
    if(n) p_lua_pushlstring(L,out,(size_t)n);else p_lua_pushnil(L);return 1;
}
static int lua_body_order(lua_State *L) {
    size_t length=0;const char *mode=p_lua_tolstring(L,1,&length);
    int m=mode && length==4 && !memcmp(mode,"sort",4)?BORDER_SORT:mode && length==7 && !memcmp(mode,"observe",7)?BORDER_OBSERVE:BORDER_OFF;
    p_lua_pushnumber(L,m!=BORDER_OFF && border_arm(m));return 1;
}
static int lua_body_order_status(lua_State *L) {
    char out[2048];out[0]=0;int n=srow_done("body_order_status",out,sizeof(out),accept_ui()?border_status(out,sizeof(out)):0);
    if(n) p_lua_pushlstring(L,out,(size_t)n);else p_lua_pushnil(L);return 1;
}
/* shape_order(mode): 'place' (true), 'wait' or 'sync'. */
static int lua_shape_order(lua_State *L) {
    size_t length=0;const char *mode=p_lua_tolstring(L,1,&length);
    int m=mode && length==5 && !memcmp(mode,"place",5)?SORDER_PLACE:mode && length==4 && !memcmp(mode,"wait",4)?SORDER_WAIT:
          mode && length==4 && !memcmp(mode,"sync",4)?SORDER_SYNC:SORDER_OFF;
    p_lua_pushnumber(L,m!=SORDER_OFF && sorder_arm(m));return 1;
}
/* shape_keep(on): native_gate_shape_keep (lockstep_shape_order.h): 1 set. */
static int lua_shape_keep(lua_State *L) {double on=p_lua_tonumber(L,1);p_lua_pushnumber(L,accept_ui() && sorder_keep(on!=0.0));return 1;}
static int lua_shape_order_status(lua_State *L) {
    char out[1536];out[0]=0;int n=srow_done("shape_order_status",out,sizeof(out),accept_ui()?sorder_status(out,sizeof(out)):0);
    if(n) p_lua_pushlstring(L,out,(size_t)n);else p_lua_pushnil(L);return 1;
}
static int lua_shape_order_row(lua_State *L) {
    double index=p_lua_tonumber(L,1);char out[160];int n=0;
    if(accept_ui() && isfinite(index) && index>=0 && index<9007199254740992.0 && floor(index)==index) n=sorder_row_text((uint64_t)index,out,sizeof(out));
    if(n) p_lua_pushlstring(L,out,(size_t)n);else p_lua_pushnil(L);return 1;
}
/* character_play(mode): 'observe' or 'sync' (lockstep_character_play.h). */
static int lua_character_play(lua_State *L) {
    size_t length=0;const char *mode=p_lua_tolstring(L,1,&length);
    int m=mode && length==7 && !memcmp(mode,"observe",7)?CPLAY_OBSERVE:mode && length==4 && !memcmp(mode,"sync",4)?CPLAY_SYNC:CPLAY_OFF;
    p_lua_pushnumber(L,m!=CPLAY_OFF && cplay_arm(m));return 1;
}
/* character_keep(on): native_gate_character_keep (lockstep_character_play.h, flagged): 1 set. */
static int lua_character_keep(lua_State *L) {double on=p_lua_tonumber(L,1);p_lua_pushnumber(L,accept_ui() && cplay_keep(on!=0.0));return 1;}
/* character_near(level): native_gate_character_near (lockstep_character_play.h): 1 set. */
static int lua_character_near(lua_State *L) {double level=p_lua_tonumber(L,1);p_lua_pushnumber(L,accept_ui() && cplay_near_set(level));return 1;}
/* character_near_activation(level): native_gate_character_near_activation (lockstep_character_play.h): 1 set. */
static int lua_character_near_activation(lua_State *L) {double level=p_lua_tonumber(L,1);p_lua_pushnumber(L,accept_ui() && cplay_near_activation_set(level));return 1;}
/* character_play_noload(on): native_gate_character_play_noload (measurement only): 1 set. */
static int lua_character_play_noload(lua_State *L) {double on=p_lua_tonumber(L,1);cplay_noload=accept_ui() && on!=0.0;p_lua_pushnumber(L,accept_ui()?1:0);return 1;}
/* character_view_loads(on): native_gate_character_view_loads (lockstep_character_play.h, an A/B switch): 1 the client-local
 * lookups load again as the simulation's do (before 6 Dec), 0 they pass (the default). */
static int lua_character_view_loads(lua_State *L) {double on=p_lua_tonumber(L,1);if(accept_ui()) cplay_view_pass=on==0.0;p_lua_pushnumber(L,accept_ui()?1:0);return 1;}
static int lua_character_play_status(lua_State *L) {
    char out[4096];out[0]=0;int n=srow_done("character_play_status",out,sizeof(out),accept_ui()?cplay_status(out,sizeof(out)):0);
    if(n) p_lua_pushlstring(L,out,(size_t)n);else p_lua_pushnil(L);return 1;
}
static int lua_character_play_row(lua_State *L) {
    double index=p_lua_tonumber(L,1);char out[384];int n=0;
    if(accept_ui() && isfinite(index) && index>=0 && index<9007199254740992.0 && floor(index)==index) n=cplay_row_text((uint64_t)index,out,sizeof(out));
    if(n) p_lua_pushlstring(L,out,(size_t)n);else p_lua_pushnil(L);return 1;
}
/* anim_load(mode): 'observe' or 'sync' (lockstep_anim_load.h); before the load, 1 armed. */
/* present_rng(): a client's own effects and combat check on a private word (lockstep_present_rng.h); before the load, 1 armed. */
static int lua_present_rng(lua_State *L) {
    size_t length=0;const char *mode=p_lua_tolstring(L,1,&length);   /* NULL for true or nothing: both entries */
    const int swap=!mode?3:length==6 && !memcmp(mode,"effect",6)?1:length==6 && !memcmp(mode,"combat",6)?2:length==5 && !memcmp(mode,"hooks",5)?0:-1;
    p_lua_pushnumber(L,swap>=0 && accept_ui() && prng_arm_mode((unsigned)swap));return 1;
}
static int lua_present_rng_trace(lua_State *L) {   /* diagnostic: every effect call of ticks first..last as a row (kind 1) */
    const double first=p_lua_tonumber(L,1),last=p_lua_tonumber(L,2);int ok=0;
    if(accept_ui() && isfinite(first) && isfinite(last) && first>=1 && last>=first && last<9007199254740992.0) {
        prng_trace_first=(uint64_t)first;prng_trace_last=(uint64_t)last;ok=1;
    }
    p_lua_pushnumber(L,ok);return 1;
}
static int lua_present_rng_row(lua_State *L) {
    double index=p_lua_tonumber(L,1);char out[256];int n=0;
    if(accept_ui() && isfinite(index) && index>=0 && index<9007199254740992.0 && floor(index)==index) n=prng_row_text((uint64_t)index,out,sizeof(out));
    if(n) p_lua_pushlstring(L,out,(size_t)n);else p_lua_pushnil(L);return 1;
}
static int lua_present_rng_status(lua_State *L) {
    char out[1536];out[0]=0;int n=srow_done("present_rng_status",out,sizeof(out),accept_ui()?prng_status(out,sizeof(out)):0);
    if(n) p_lua_pushlstring(L,out,(size_t)n);else p_lua_pushnil(L);return 1;
}
static int lua_anim_load(lua_State *L) {
    size_t length=0;const char *mode=p_lua_tolstring(L,1,&length);
    int m=mode && length==7 && !memcmp(mode,"observe",7)?ANIMLD_OBSERVE:mode && length==4 && !memcmp(mode,"sync",4)?ANIMLD_SYNC:ANIMLD_OFF;
    p_lua_pushnumber(L,m!=ANIMLD_OFF && accept_ui() && animld_arm(m));return 1;
}
static int lua_anim_load_status(lua_State *L) {
    char out[1024];out[0]=0;int n=srow_done("anim_load_status",out,sizeof(out),accept_ui()?animld_status(out,sizeof(out)):0);
    if(n) p_lua_pushlstring(L,out,(size_t)n);else p_lua_pushnil(L);return 1;
}
static int lua_anim_load_row(lua_State *L) {
    double index=p_lua_tonumber(L,1);char out[384];int n=0;
    if(accept_ui() && isfinite(index) && index>=0 && index<9007199254740992.0 && floor(index)==index) n=animld_row_text((uint64_t)index,out,sizeof(out));
    if(n) p_lua_pushlstring(L,out,(size_t)n);else p_lua_pushnil(L);return 1;
}
/* nav_octree(mode, delay, snapshot): 'observe', 'sync', 'deadline' (delay: ticks from request to visibility, 1..3600) or 'agreed'. */
static int lua_nav_octree(lua_State *L) {
    size_t length=0;const char *mode=p_lua_tolstring(L,1,&length);double delay=p_lua_tonumber(L,2);
    int m=mode && length==7 && !memcmp(mode,"observe",7)?NOCT_OBSERVE:mode && length==4 && !memcmp(mode,"sync",4)?NOCT_SYNC:
          mode && length==8 && !memcmp(mode,"deadline",8)?NOCT_DEADLINE:mode && length==6 && !memcmp(mode,"agreed",6)?NOCT_AGREED:NOCT_OFF;
    unsigned ticks=m==NOCT_DEADLINE && isfinite(delay) && delay>=1 && delay<=NOCT_DELAY_MAX && floor(delay)==delay?(unsigned)delay:0;
    double snapshot=p_lua_tonumber(L,3); /* 1: build every octree from its request's join snapshot (native_gate_nav_octree_snapshot) */
    p_lua_pushnumber(L,m!=NOCT_OFF && (m!=NOCT_DEADLINE || ticks) && (snapshot==0 || snapshot==1) && noct_arm(m,ticks,snapshot==1));return 1;
}
static int lua_nav_octree_status(lua_State *L) {
    char out[6144];out[0]=0;int n=srow_done("nav_octree_status",out,sizeof(out),accept_ui()?noct_status(out,sizeof(out)):0);
    if(n) p_lua_pushlstring(L,out,(size_t)n);else p_lua_pushnil(L);return 1;
}
/* nav_octree_report(): this client's 'octree' input section (40 hex), nil when every index is shown. */
static int lua_nav_octree_report(lua_State *L) {
    char out[2*NOCT_REPORT_BYTES+1];int n=accept_ui()?noct_report_text(out,sizeof(out)):0;
    if(n) p_lua_pushlstring(L,out,(size_t)n);else p_lua_pushnil(L);return 1;
}
/* The slots whose blobs admitted at tick are not their own client's (bit k-1: slot k): the relay's stand-ins for a
 * dropped slot or an absent one (lockstep_pilot_inputs.h pilot_slot_present), at the tick those blobs were proposed
 * (tick-1-k, as the hit claims reconstruct it; protocol 5 keeps wire_lookahead at the source's lag). Every client
 * takes the same permits, so the same mask. */
static unsigned noct_silent_slots(unsigned clients,uint64_t tick) {
    const uint64_t lag=(uint64_t)wire_lookahead+1u;
    if(tick<lag) return 0;
    unsigned silent=0;
    for(unsigned k=1;k<=clients && k<=PILOT_SLOTS;k++) if(!pilot_slot_present(k,tick-lag)) silent|=1u<<(k-1);
    return silent;
}
/* nav_octree_agree(tick, clients, payloads): the admitted 'octree' sections of every slot, comma
 * separated ('' for none); returns the receipt for the declared state, nil when refused. A slot that does not play
 * at those blobs' proposal tick is not waited for (noct_silent_slots). */
static int lua_nav_octree_agree(lua_State *L) {
    double tick=p_lua_tonumber(L,1),clients=p_lua_tonumber(L,2);const char *payloads=p_lua_tolstring(L,3,NULL);char out[160];int n=0;
    if(accept_ui() && isfinite(tick) && tick>=0 && floor(tick)==tick && isfinite(clients) && floor(clients)==clients && clients>=1 &&
       clients<=GATE_CLIENTS_MAX && clients==wire_clients)
        n=noct_agree_text((uint64_t)tick,(unsigned)clients,payloads,noct_silent_slots((unsigned)clients,(uint64_t)tick),out,sizeof(out));
    if(n) p_lua_pushlstring(L,out,(size_t)n);else p_lua_pushnil(L);return 1;
}
/* nav_octree_lookup_row(index): per-frame lookup and invalidation rows ('deadline', 'agreed'). */
static int lua_nav_octree_lookup_row(lua_State *L) {
    double index=p_lua_tonumber(L,1);char out[256];int n=0;
    if(accept_ui() && isfinite(index) && index>=0 && index<9007199254740992.0 && floor(index)==index) n=noct_look_text((uint64_t)index,out,sizeof(out));
    if(n) p_lua_pushlstring(L,out,(size_t)n);else p_lua_pushnil(L);return 1;
}
/* nav_octree_sites(): per-site invalidation counts in the nav octree module's stubs ('deadline'/'agreed' installed). */
static int lua_nav_octree_sites(lua_State *L) {p_lua_pushnumber(L,nos_arm(noct_installed && noct_mode>=NOCT_DEADLINE));return 1;}
static int lua_nav_octree_sites_status(lua_State *L) {
    char out[768];int n=accept_ui()?nos_status(out,sizeof(out)):0;
    if(n) p_lua_pushlstring(L,out,(size_t)n);else p_lua_pushnil(L);return 1;
}
static int lua_nav_octree_site_row(lua_State *L) {
    double index=p_lua_tonumber(L,1);char out[320];int n=0;
    if(accept_ui() && isfinite(index) && index>=0 && index<9007199254740992.0 && floor(index)==index) n=nos_row((uint64_t)index,out,sizeof(out));
    if(n) p_lua_pushlstring(L,out,(size_t)n);else p_lua_pushnil(L);return 1;
}
static int lua_nav_octree_row(lua_State *L) {
    double index=p_lua_tonumber(L,1);char out[256];int n=0;
    if(accept_ui() && isfinite(index) && index>=0 && index<9007199254740992.0 && floor(index)==index) n=noct_row_text((uint64_t)index,out,sizeof(out));
    if(n) p_lua_pushlstring(L,out,(size_t)n);else p_lua_pushnil(L);return 1;
}
/* nav_mesh(mode[, model[, pose[, release]]]): 'observe', 'sync' or 'async'; 'async' takes its release model
 * 'base:geom:tile:safety:kmin:kmax:sync:coalesce' (lockstep_nav_mesh.h; nil the built-in one); pose 'sim' (the gather reads
 * simulation poses on the join's thread) or 'stock'/nil (X4's published view caches); release 'agreed' ('async' on the
 * protocol 3 wire: a build is released when every client built it, nav_mesh_report/nav_mesh_agree) or 'model'/nil (T + K). */
static int lua_nav_mesh(lua_State *L) {
    size_t length=0,model_length=0,pose_length=0,release_length=0;const char *mode=p_lua_tolstring(L,1,&length);const char *model=p_lua_tolstring(L,2,&model_length);
    const char *pose=p_lua_tolstring(L,3,&pose_length);const char *release=p_lua_tolstring(L,4,&release_length);
    int m=mode && length==7 && !memcmp(mode,"observe",7)?NMESH_OBSERVE:mode && length==4 && !memcmp(mode,"sync",4)?NMESH_SYNC:
          mode && length==5 && !memcmp(mode,"async",5)?NMESH_ASYNC:NMESH_OFF;
    const int sim=pose && pose_length==3 && !memcmp(pose,"sim",3);
    if(pose && !sim && !(pose_length==5 && !memcmp(pose,"stock",5))) m=NMESH_OFF;
    if(pose && m==NMESH_OBSERVE && sim) m=NMESH_OFF;
    if(model && (m!=NMESH_ASYNC || !nmesh_set_model(model,model_length))) m=NMESH_OFF;
    if(m!=NMESH_OFF && !nmesh_set_pose(sim)) m=NMESH_OFF;
    const int agreed=release && release_length==6 && !memcmp(release,"agreed",6);
    if(release && !agreed && !(release_length==5 && !memcmp(release,"model",5))) m=NMESH_OFF;
    if(agreed && m!=NMESH_ASYNC) m=NMESH_OFF;
    if(m!=NMESH_OFF && !nmesh_set_release(agreed)) m=NMESH_OFF;
    p_lua_pushnumber(L,m!=NMESH_OFF && nmesh_arm(m));return 1;
}
/* nav_mesh_slow(ms): test only, this client's background builds wait ms (0..600000) longer; 1 set. */
static int lua_nav_mesh_slow(lua_State *L) {
    double ms=p_lua_tonumber(L,1);int ok=accept_ui() && isfinite(ms) && ms>=0 && ms<=600000 && floor(ms)==ms;
    if(ok) InterlockedExchange(&nmesh_slow_ms,(LONG)ms);
    p_lua_pushnumber(L,ok?1.0:0.0);return 1;
}
/* nav_mesh_report(): this client's 'navmesh' input section (8 hex), nil while no build waits for agreement or its is not done. */
static int lua_nav_mesh_report(lua_State *L) {
    char out[2*NMESH_AGREE_BYTES+1];int n=accept_ui()?nmesh_report_text(out,sizeof(out)):0;
    if(n) p_lua_pushlstring(L,out,(size_t)n);else p_lua_pushnil(L);return 1;
}
/* nav_mesh_agree(tick, clients, payloads): the admitted 'navmesh' sections of every slot, comma separated ('' for none);
 * the receipt (NMA_1), nil when refused. A slot that does not play at those blobs' proposal tick is not waited for. */
static int lua_nav_mesh_agree(lua_State *L) {
    double tick=p_lua_tonumber(L,1),clients=p_lua_tonumber(L,2);const char *payloads=p_lua_tolstring(L,3,NULL);char out[32];int n=0;
    if(accept_ui() && isfinite(tick) && tick>=0 && floor(tick)==tick && isfinite(clients) && floor(clients)==clients && clients>=1 &&
       clients<=GATE_CLIENTS_MAX && clients==wire_clients)
        n=nmesh_agree_text((uint64_t)tick,(unsigned)clients,payloads,noct_silent_slots((unsigned)clients,(uint64_t)tick),out,sizeof(out));
    if(n) p_lua_pushlstring(L,out,(size_t)n);else p_lua_pushnil(L);return 1;
}
/* nav_mesh_watch(): NAV_MESH_REQ_ROW / NAV_MESH_GEOM_ROW (diagnostic), after nav_mesh, before the first admitted frame; 1 armed. */
static int lua_nav_mesh_watch(lua_State *L) {p_lua_pushnumber(L,accept_ui() && nmesh_watch_arm());return 1;}
static int lua_nav_mesh_req_row(lua_State *L) {
    double index=p_lua_tonumber(L,1);char out[512];int n=0;
    if(accept_ui() && isfinite(index) && index>=0 && index<9007199254740992.0 && floor(index)==index) n=nmesh_req_row_text((uint64_t)index,out,sizeof(out));
    if(n) p_lua_pushlstring(L,out,(size_t)n);else p_lua_pushnil(L);return 1;
}
static int lua_nav_mesh_geom_row(lua_State *L) {
    double index=p_lua_tonumber(L,1);char out[512];int n=0;
    if(accept_ui() && isfinite(index) && index>=0 && index<9007199254740992.0 && floor(index)==index) n=nmesh_geom_row_text((uint64_t)index,out,sizeof(out));
    if(n) p_lua_pushlstring(L,out,(size_t)n);else p_lua_pushnil(L);return 1;
}
/* nav_mesh_window(T): 'async', every session client at a hot join's SAVE_AT: nothing in flight at T, builds from T to T + 10
 * inside their joins (lockstep_nav_mesh.h); 1, 0 refused. */
static int lua_nav_mesh_window(lua_State *L) {
    const double n=p_lua_tonumber(L,1);
    p_lua_pushnumber(L,isfinite(n) && floor(n)==n && n>=1.0 && n<=1e9 && nmesh_window_at((uint64_t)n)?1.0:0.0);return 1;
}
static int lua_nav_mesh_status(lua_State *L) {
    char out[8192];out[0]=0;int n=srow_done("nav_mesh_status",out,sizeof(out),accept_ui()?nmesh_status(out,sizeof(out)):0);
    if(n) p_lua_pushlstring(L,out,(size_t)n);else p_lua_pushnil(L);return 1;
}
/* nav_mesh_frame(): the receipt for the declared state ('sync'), nil otherwise. */
static int lua_nav_mesh_frame(lua_State *L) {
    char out[64];int n=accept_ui()?nmesh_frame_text(out,sizeof(out)):0;
    if(n) p_lua_pushlstring(L,out,(size_t)n);else p_lua_pushnil(L);return 1;
}
static int lua_nav_mesh_row(lua_State *L) {
    double index=p_lua_tonumber(L,1);char out[512];int n=0;
    if(accept_ui() && isfinite(index) && index>=0 && index<9007199254740992.0 && floor(index)==index) n=nmesh_row_text((uint64_t)index,out,sizeof(out));
    if(n) p_lua_pushlstring(L,out,(size_t)n);else p_lua_pushnil(L);return 1;
}
static int lua_body_order_row(lua_State *L) {
    double index=p_lua_tonumber(L,1),final=p_lua_tonumber(L,2);char out[256];int n=0;
    if(accept_ui() && isfinite(index) && index>=0 && index<9007199254740992.0 && floor(index)==index) n=border_row_text((uint64_t)index,final==1,out,sizeof(out));
    if(n) p_lua_pushlstring(L,out,(size_t)n);else p_lua_pushnil(L);return 1;
}
static int lua_region_camera_effect_row(lua_State *L) {
    double index=p_lua_tonumber(L,1);char out[256];int n=0;
    if(accept_ui() && isfinite(index) && index>=0 && index<9007199254740992.0 && floor(index)==index) n=rc_effect_row((uint64_t)index,out,sizeof(out));
    if(n) p_lua_pushlstring(L,out,(size_t)n);else p_lua_pushnil(L);return 1;
}
static int lua_region_camera_policy_rows(lua_State *L) {
    double ticks=p_lua_tonumber(L,1),from=p_lua_tonumber(L,2);   /* from: optional (nil reads 0) */
    p_lua_pushnumber(L,isfinite(ticks) && ticks>=1 && ticks<=600 && floor(ticks)==ticks && isfinite(from) && from>=0 && from<9007199254740992.0 &&
                       floor(from)==from && rc_pick_rows_arm((unsigned)ticks,(uint64_t)from));return 1;
}
static int lua_region_camera_policy_row(lua_State *L) {
    double index=p_lua_tonumber(L,1);char out[192];
    int n=isfinite(index) && index>=0 && index<9007199254740992.0 && floor(index)==index?rc_pick_row((uint64_t)index,out,sizeof(out)):0;
    if(n) p_lua_pushlstring(L,out,(size_t)n);else p_lua_pushnil(L);return 1;
}
/* highway_rows(ticks[, from]): HIGHWAY_PARAM rows for ticks from..from+ticks-1 (from absent or 0: 1). */
static int lua_region_camera_highway_rows(lua_State *L) {
    double ticks=p_lua_tonumber(L,1),from=p_lua_tonumber(L,2);if(from==0) from=1;
    p_lua_pushnumber(L,isfinite(ticks) && isfinite(from) && ticks>=1 && ticks<=3600 && floor(ticks)==ticks && from>=1 && from<=1000000 &&
        floor(from)==from && rc_hw_rows_arm((unsigned)ticks,(unsigned)from));return 1;
}
static int lua_region_camera_highway_row(lua_State *L) {
    double index=p_lua_tonumber(L,1);char out[320];
    int n=isfinite(index) && index>=0 && index<9007199254740992.0 && floor(index)==index?rc_hw_row((uint64_t)index,out,sizeof(out)):0;
    if(n) p_lua_pushlstring(L,out,(size_t)n);else p_lua_pushnil(L);return 1;
}
static int lua_quiet_cells_status(lua_State *L) {
    char out[1024];out[0]=0;int n=srow_done("quiet_cells_status",out,sizeof(out),accept_ui()?qc_status(out,sizeof(out)):0);
    if(n) p_lua_pushlstring(L,out,(size_t)n);else p_lua_pushnil(L);return 1;
}
static int lua_field_scan_status(lua_State *L) {
    char out[1536];out[0]=0;int n=srow_done("field_scan_status",out,sizeof(out),accept_ui()?fsc_status(out,sizeof(out)):0);
    if(n) p_lua_pushlstring(L,out,(size_t)n);else p_lua_pushnil(L);return 1;
}
static int lua_region_camera_status(lua_State *L) {
    char out[8192];out[0]=0;int n=srow_done("region_camera_status",out,sizeof(out),accept_ui()?rc_status(out,sizeof(out)):0);
    if(n) p_lua_pushlstring(L,out,(size_t)n);else p_lua_pushnil(L);return 1;
}
/* gravidar_digest(rows): rows = 0 (or none) for digests only, else the ticks with every unit change as a row. */
static int lua_gravidar_digest(lua_State *L) {p_lua_pushnumber(L,gdig_arm(p_lua_tonumber(L,1)));return 1;}
static int lua_gravidar_digest_frame(lua_State *L) {
    char out[1024];int n=0;
    if(accept_ui() && gdig_armed) {gdig_frame();n=gdig_status(out,sizeof(out));}
    if(n) p_lua_pushlstring(L,out,(size_t)n);else p_lua_pushnil(L);return 1;
}
/* gravidar_deadlines(): sector factor-pass deadlines and keyed draws, unit times at admission. Before loading. */
static int lua_gravidar_deadlines(lua_State *L) {p_lua_pushnumber(L,gdl_arm());return 1;}
static int lua_gravidar_deadlines_status(lua_State *L) {
    char out[1536];out[0]=0;int n=srow_done("gravidar_deadlines_status",out,sizeof(out),accept_ui()?gdl_status(out,sizeof(out)):0);
    if(n) p_lua_pushlstring(L,out,(size_t)n);else p_lua_pushnil(L);return 1;
}
static int lua_gravidar_digest_row(lua_State *L) {
    double index=p_lua_tonumber(L,1);char out[384];int n=0;
    if(accept_ui() && isfinite(index) && index>=0 && index<9007199254740992.0 && floor(index)==index)
        n=gdig_row((uint64_t)index,out,sizeof(out));
    if(n) p_lua_pushlstring(L,out,(size_t)n);else p_lua_pushnil(L);return 1;
}
static int lua_region_pass(lua_State *L) {
    size_t length=0;const char *mode=p_lua_tolstring(L,1,&length);
    int m=mode && length==4 && !memcmp(mode,"sync",4)?MT_SYNC:
          mode && length==7 && !memcmp(mode,"observe",7)?MT_OBSERVE:MT_OFF;
    p_lua_pushnumber(L,m!=MT_OFF && mt_region_arm(m));return 1;
}
static int lua_region_pass_status(lua_State *L) {
    char out[1024];out[0]=0;int n=srow_done("region_pass_status",out,sizeof(out),accept_ui()?mt_region_status(out,sizeof(out)):0);
    if(n) p_lua_pushlstring(L,out,(size_t)n);else p_lua_pushnil(L);return 1;
}
/* gate.sample_profile_thread(name): the sampler follows the region ('region') or the mass traffic ('traffic') thread
 * instead of the MoveWorker; 1 when taken (the sampler armed, a known name). */
static DWORD sprof_pass_thread(mt_pass *p,int *busy) {
    unsigned char *const task=mt_task(p);
    *busy=task && !*(volatile unsigned char *)(task+p->ready);
    return p->thread_id;
}
static DWORD sprof_region_thread(int *busy) {return sprof_pass_thread(&mt_region,busy);}
static DWORD sprof_traffic_thread(int *busy) {return sprof_pass_thread(&mt_traffic,busy);}
static int sprof_thread_arm(const char *name) {
    if(!sprof_armed || !name) return 0;
    if(!strcmp(name,"region")) sprof_other=sprof_region_thread;
    else if(!strcmp(name,"traffic")) sprof_other=sprof_traffic_thread;
    else return 0;
    return 1;
}
static int lua_sample_profile_thread(lua_State *L) {
    size_t n=0;const char *name=p_lua_tolstring(L,1,&n);
    p_lua_pushnumber(L,name && n<16 && sprof_thread_arm(name));return 1;
}
static int lua_mass_traffic_status(lua_State *L) {
    char out[1024];out[0]=0;int n=srow_done("mass_traffic_status",out,sizeof(out),accept_ui()?mt_status(out,sizeof(out)):0);
    if(n) p_lua_pushlstring(L,out,(size_t)n);else p_lua_pushnil(L);return 1;
}
static int lua_camera_offset(lua_State *L) {
    double tick=p_lua_tonumber(L,1),x=p_lua_tonumber(L,2),y=p_lua_tonumber(L,3),z=p_lua_tonumber(L,4);
    p_lua_pushnumber(L,isfinite(tick) && tick>=1 && tick<9007199254740992.0 && floor(tick)==tick && camoff_apply((uint64_t)tick,x,y,z));return 1;
}
/* camera_anchor(tick, slot, back, up[, orbit]): back/up in metres (chase view; both 0 keep the camera's
 * local PosRot); orbit 1 lets the keypad turn the chase rig (fixed from the first call). */
static int lua_camera_anchor(lua_State *L) {
    double tick=p_lua_tonumber(L,1),slot=p_lua_tonumber(L,2),back=p_lua_tonumber(L,3),up=p_lua_tonumber(L,4),orbit=p_lua_tonumber(L,5);
    int ok=isfinite(tick) && tick>=1 && tick<9007199254740992.0 && floor(tick)==tick && isfinite(slot) && slot>=1 && slot<=VIEW_MAX &&
        floor(slot)==slot && (orbit==0 || orbit==1);
    if(ok && !camfol_calls) camfol_orbit=orbit==1;
    else if(ok && camfol_orbit!=(orbit==1)) ok=camfol_fail("orbit");
    p_lua_pushnumber(L,ok && camfol_apply((uint64_t)tick,(unsigned)slot,back,up));return 1;
}
/* camera_anchor_keys(modifier, yaw_left, yaw_right, pitch_up, pitch_down, zoom_in, zoom_out, reset): virtual keys. */
static int lua_camera_anchor_keys(lua_State *L) {
    int keys[CAMFOL_KEYS],ok=1;
    for(unsigned i=0;i<CAMFOL_KEYS;i++) {double v=p_lua_tonumber(L,(int)i+1);ok=ok && isfinite(v) && floor(v)==v;keys[i]=ok?(int)v:-1;}
    p_lua_pushnumber(L,ok && camfol_keys_set(keys));return 1;
}
static int lua_camera_anchor_status(lua_State *L) {
    char out[768];out[0]=0;int n=srow_done("camera_anchor_status",out,sizeof(out),accept_ui()?camfol_status(out,sizeof(out)):0);
    if(n) p_lua_pushlstring(L,out,(size_t)n);else p_lua_pushnil(L);return 1;
}
static int lua_camera_offset_status(lua_State *L) {
    char out[768];out[0]=0;int n=srow_done("camera_offset_status",out,sizeof(out),accept_ui()?camoff_status(out,sizeof(out)):0);
    if(n) p_lua_pushlstring(L,out,(size_t)n);else p_lua_pushnil(L);return 1;
}
/* gate.border_census(), gate.border_census_status(), gate.border_row(i): lockstep_border_census.h (native_gate_border_census). */
static int lua_border_census(lua_State *L) {p_lua_pushnumber(L,accept_ui() && bord_arm());return 1;}
static int lua_border_census_status(lua_State *L) {
    char out[768];out[0]=0;int n=srow_done("border_census_status",out,sizeof(out),accept_ui()?bord_status(out,sizeof(out)):0);
    if(n) p_lua_pushlstring(L,out,(size_t)n);else p_lua_pushnil(L);return 1;
}
static int lua_border_row(lua_State *L) {
    double i=p_lua_tonumber(L,1);char out[256];int n=accept_ui() && isfinite(i) && i>=0 && i<BORD_ROWS?bord_row_text((unsigned)i,out,sizeof(out)):-1;
    if(n<0) p_lua_pushnil(L);else p_lua_pushlstring(L,out,(size_t)n);
    return 1;
}
static int lua_camera_perturb(lua_State *L) {
    double tick=p_lua_tonumber(L,1);
    p_lua_pushnumber(L,isfinite(tick) && tick>=1 && tick<9007199254740992.0 && floor(tick)==tick && camera_perturb_apply((uint64_t)tick));return 1;
}
static int lua_camera_perturb_status(lua_State *L) {
    char out[384];out[0]=0;int n=srow_done("camera_perturb_status",out,sizeof(out),accept_ui()?camera_perturb_status(out,sizeof(out)):0);
    if(n) p_lua_pushlstring(L,out,(size_t)n);else p_lua_pushnil(L);return 1;
}
static int lua_travel_snapshot(lua_State *L) {p_lua_pushnumber(L,tsnap_arm());return 1;}
static int lua_travel_snapshot_status(lua_State *L) {
    char out[2560];out[0]=0;int n=srow_done("travel_snapshot_status",out,sizeof(out),accept_ui()?tsnap_status(out,sizeof(out)):0);
    if(n) p_lua_pushlstring(L,out,(size_t)n);else p_lua_pushnil(L);return 1;
}
/* gate.path_parallel(H, order): native_gate_path_parallel, lockstep_path_parallel.h; order 'size' (default), 'forward',
 * 'reverse' (the order tests). */
static int lua_path_parallel(lua_State *L) {
    double h=p_lua_tonumber(L,1);size_t length=0;const char *o=p_lua_tolstring(L,2,&length);
    int order=!o || (length==4 && !memcmp(o,"size",4))?PPAR_ORDER_SIZE:length==7 && !memcmp(o,"forward",7)?PPAR_ORDER_FORWARD:
        length==7 && !memcmp(o,"reverse",7)?PPAR_ORDER_REVERSE:-1;
    /* The third argument: path_lean (lockstep_registry.h), 'lean' or 'check'; absent: off. */
    size_t lean_length=0;const char *lean=p_lua_tolstring(L,3,&lean_length);
    const int mode=lean && lean_length==4 && !memcmp(lean,"lean",4)?1:lean && lean_length==5 && !memcmp(lean,"check",5)?2:lean?-1:0;
    /* The fourth: native_gate_path_stamp (lockstep_path_stamp.h), 'stamp' or 'check'; absent: off. */
    size_t stamp_length=0;const char *stamp=p_lua_tolstring(L,4,&stamp_length);
    const int pstamp=stamp && stamp_length==5 && !memcmp(stamp,"stamp",5)?PSTAMP_ON:stamp && stamp_length==5 && !memcmp(stamp,"check",5)?PSTAMP_CHECK:stamp?-1:0;
    int ok=accept_ui() && isfinite(h) && h>=0 && h<=PPAR_MAX_HELPERS && floor(h)==h && order>=0 && mode>=0 && pstamp>=0;
    /* The fifth: native_gate_path_pass (lockstep_path_pass.h), 'own' or 'check'; absent: off. */
    size_t pass_length=0;const char *pass=p_lua_tolstring(L,5,&pass_length);
    const int own=pass && pass_length==3 && !memcmp(pass,"own",3)?1:pass && pass_length==5 && !memcmp(pass,"check",5)?2:pass?-1:0;
    const double from=p_lua_tonumber(L,6);   /* the sixth: the step from which 'check' turns into 'own' (a test); absent: never */
    ok=ok && own>=0 && isfinite(from) && from>=0 && from<=1e9 && floor(from)==from && ppar_arm((unsigned)h,order);
    /* Both are a client's own choice: one that cannot be armed here stays off (its status: mode=off, stage=why), the session plays. */
    if(ok && pstamp) pstamp_arm(pstamp);
    if(ok && own) ppass_arm(own);
    if(ok) {lean_mode=mode;ppass_from=(uint64_t)from;}
    p_lua_pushnumber(L,ok);return 1;
}
/* gate.path_keyed(P, N, every, count, P1, ..): native_gate_path_keyed, native_gate_path_deal (0: off) and native_gate_path_keyed_test,
 * lockstep_path_parallel.h. */
static int lua_path_keyed(lua_State *L) {
    unsigned v[4+PPAR_ALTS]={0};int ok=accept_ui();   /* a missing argument reads 0 */
    for(int i=0;i<4+(int)PPAR_ALTS && ok;i++) {
        const double d=p_lua_tonumber(L,i+1);
        if(!(isfinite(d) && d>=0 && d<=100000 && floor(d)==d)) ok=0;else v[i]=(unsigned)d;
    }
    p_lua_pushnumber(L,ok && ppar_keyed_arm(v[0],v[1],v[2],v+4,v[3]));return 1;
}
/* gate.dock_path_group(mode, from, to): native_gate_dock_path_group (0 off, 1 on, 2 'observe') and native_gate_dock_path_rows
 * {from, to} (to < from: no rows), lockstep_path_parallel.h; after gate.path_parallel, before the first admitted frame. Modes 1
 * and 2 are refused when the waypoint rule's pins (pdock_pins) do not match the running build.
 * gate.dock_path_group_row(): the next DOCK_PATH_ROW (without its tag) or nil. */
static int lua_dock_path_group(lua_State *L) {
    const double mode=p_lua_tonumber(L,1),from=p_lua_tonumber(L,2),to=p_lua_tonumber(L,3);
    int ok=accept_ui() && (mode==0.0 || mode==1.0 || mode==2.0) && isfinite(from) && isfinite(to) && from>=0 && to>=0 &&
           from<=1e12 && to<=1e12 && floor(from)==from && floor(to)==to && (mode==0.0 || pdock_pins());
    p_lua_pushnumber(L,ok && pdock_arm((int)mode,(uint64_t)from,(uint64_t)to));return 1;
}
static int lua_dock_path_group_row(lua_State *L) {
    char out[400];int n=accept_ui()?pdock_row_next(out,sizeof(out)):0;
    if(n) p_lua_pushlstring(L,out,(size_t)n);else p_lua_pushnil(L);return 1;
}
static int lua_path_parallel_status(lua_State *L) {
    char out[2048];out[0]=0;int n=srow_done("path_parallel_status",out,sizeof(out),accept_ui()?ppar_status(out,sizeof(out)):0);
    if(n) p_lua_pushlstring(L,out,(size_t)n);else p_lua_pushnil(L);return 1;
}
static int lua_path_pass_status(lua_State *L) {
    char out[1024];out[0]=0;int n=srow_done("path_pass_status",out,sizeof(out),accept_ui()?ppass_status(out,sizeof(out)):0);
    if(n) p_lua_pushlstring(L,out,(size_t)n);else p_lua_pushnil(L);return 1;
}
static int lua_path_stamp_status(lua_State *L) {
    char out[1024];out[0]=0;int n=srow_done("path_stamp_status",out,sizeof(out),accept_ui()?pstamp_status(out,sizeof(out)):0);
    if(n) p_lua_pushlstring(L,out,(size_t)n);else p_lua_pushnil(L);return 1;
}
/* gate.gravidar_overlap([mode]): native_gate_gravidar_overlap, lockstep_gravidar.h ('early', the default, 'pass', 'before',
 * 'after' or 'shadow'); before the first admitted frame. */
static int lua_gravidar_overlap(lua_State *L) {
    size_t length=0;const char *text=p_lua_tolstring(L,1,&length);
    size_t first_length=0;const char *first=p_lua_tolstring(L,2,&first_length);   /* 'first': native_gate_gravidar_first */
    int ok=accept_ui() && (!first || (first_length==5 && !memcmp(first,"first",5))) && gravidar_overlap_arm(gravidar_overlap_mode_of(text,length));
    if(ok && first) ok=gravidar_first_arm();
    p_lua_pushnumber(L,ok);return 1;
}
/* gate.gravidar_players(): native_gate_gravidar_players (lockstep_gravidar_players.h), after the overlap is armed. */
static int lua_gravidar_players(lua_State *L) {   /* (N): the measurement's period in ticks, absent or 0: always on */
    const double every=p_lua_tonumber(L,1);
    p_lua_pushnumber(L,accept_ui() && isfinite(every) && every>=0 && every<=100000 && floor(every)==every && gplay_arm((unsigned)every));return 1;
}
static int lua_gravidar_scanned(lua_State *L) {   /* native_gate_gravidar_scanned (lockstep_gravidar_players.h) */
    p_lua_pushnumber(L,accept_ui() && gscan_arm());return 1;
}
static int lua_gravidar_turn(lua_State *L) {   /* native_gate_gravidar_turn (lockstep_gravidar_turn.h): (divisor[, the measurement's period]) */
    const double divisor=p_lua_tonumber(L,1),every=p_lua_tonumber(L,2);
    p_lua_pushnumber(L,accept_ui() && (divisor==20 || divisor==40) && isfinite(every) && every>=0 && every<=100000 && floor(every)==every &&
        gturn_arm((unsigned)divisor,(unsigned)every));return 1;
}
static int lua_gravidar_players_status(lua_State *L) {
    char out[512];out[0]=0;int n=srow_done("gravidar_players_status",out,sizeof(out),accept_ui()?gplay_status(out,sizeof(out)):0);
    if(n) p_lua_pushlstring(L,out,(size_t)n);else p_lua_pushnil(L);return 1;
}
static int lua_gravidar_overlap_status(lua_State *L) {
    char out[2048];out[0]=0;int n=srow_done("gravidar_overlap_status",out,sizeof(out),accept_ui()?gravidar_overlap_status(out,sizeof(out)):0);
    if(n) p_lua_pushlstring(L,out,(size_t)n);else p_lua_pushnil(L);return 1;
}
static int lua_travel_determinism_status(lua_State *L) {
    char out[2048];out[0]=0;int n=srow_done("travel_determinism_status",out,sizeof(out),accept_ui()?travel_status(out,sizeof(out)):0);
    if(n) p_lua_pushlstring(L,out,(size_t)n);else p_lua_pushnil(L);return 1;
}
static int lua_job_rng(lua_State *L) {
    size_t length=0;const char *mode=p_lua_tolstring(L,1,&length);
    int m=mode && length==3 && !memcmp(mode,"key",3)?JOB_RNG_KEY:
          mode && length==7 && !memcmp(mode,"observe",7)?JOB_RNG_OBSERVE:-1;
    p_lua_pushnumber(L,m>=0 && job_rng_arm(m));return 1;
}
static int lua_job_rng_status(lua_State *L) {
    char out[768];out[0]=0;int n=srow_done("job_rng_status",out,sizeof(out),accept_ui()?job_rng_status(out,sizeof(out)):0);
    if(n) p_lua_pushlstring(L,out,(size_t)n);else p_lua_pushnil(L);return 1;
}
static int lua_job_rng_row(lua_State *L) {
    double index=p_lua_tonumber(L,1);char out[384];int n=0;
    if(accept_ui() && isfinite(index) && index>=0 && index<9007199254740992.0 && floor(index)==index)
        n=job_rng_row((uint64_t)index,out,sizeof(out));
    if(n) p_lua_pushlstring(L,out,(size_t)n);else p_lua_pushnil(L);return 1;
}
static int lua_event_order(lua_State *L) {p_lua_pushnumber(L,event_order_arm());return 1;}
/* event_rng(mode): 'observe' or 'key'; after event_order. */
static int lua_event_rng(lua_State *L) {
    size_t length=0;const char *mode=p_lua_tolstring(L,1,&length);
    int m=mode && length==3 && !memcmp(mode,"key",3)?EVENT_RNG_KEY:mode && length==7 && !memcmp(mode,"observe",7)?EVENT_RNG_OBSERVE:-1;
    double from=p_lua_tonumber(L,2),to=p_lua_tonumber(L,3);int window=1;
    if(isfinite(from) && isfinite(to) && to>0) window=from>=1 && to>=from && to<9007199254740992.0 && floor(from)==from && floor(to)==to &&
        event_rng_window((uint64_t)from,(uint64_t)to);
    p_lua_pushnumber(L,m>0 && window && event_rng_arm(m,event_order_armed && event_order_installed));return 1;
}
static int lua_event_rng_status(lua_State *L) {
    char out[768];out[0]=0;int n=srow_done("event_rng_status",out,sizeof(out),accept_ui()?event_rng_status(out,sizeof(out)):0);
    if(n) p_lua_pushlstring(L,out,(size_t)n);else p_lua_pushnil(L);return 1;
}
static int lua_event_rng_row(lua_State *L) {
    double index=p_lua_tonumber(L,1);char out[320];int n=0;
    if(accept_ui() && isfinite(index) && index>=0 && index<9007199254740992.0 && floor(index)==index)
        n=event_rng_row((uint64_t)index,out,sizeof(out));
    if(n) p_lua_pushlstring(L,out,(size_t)n);else p_lua_pushnil(L);return 1;
}
static int lua_event_order_status(lua_State *L) {
    char out[768];out[0]=0;int n=srow_done("event_order_status",out,sizeof(out),accept_ui()?event_order_status(out,sizeof(out)):0);
    if(n) p_lua_pushlstring(L,out,(size_t)n);else p_lua_pushnil(L);return 1;
}
/* gate.event_rows(ticks[, from]): rows for from <= issued <= from+ticks (from 0: 1..ticks). */
static int lua_event_rows(lua_State *L) {
    double ticks=p_lua_tonumber(L,1),from=p_lua_tonumber(L,2);
    p_lua_pushnumber(L,isfinite(ticks) && ticks>=0 && ticks<=600 && floor(ticks)==ticks && isfinite(from) && from>=0 && from<=4294967295.0 &&
                       floor(from)==from && event_order_rows_arm_from((unsigned)ticks,(uint64_t)from));return 1;
}
static int lua_event_order_row(lua_State *L) {
    double index=p_lua_tonumber(L,1);char out[384];int n=0;
    if(accept_ui() && isfinite(index) && index>=0 && index<9007199254740992.0 && floor(index)==index)
        n=event_order_row((uint64_t)index,out,sizeof(out));
    if(n) p_lua_pushlstring(L,out,(size_t)n);else p_lua_pushnil(L);return 1;
}
static int lua_script_rng(lua_State *L) {
    size_t length=0;const char *mode=p_lua_tolstring(L,1,&length);double mask=p_lua_tonumber(L,2),rows=p_lua_tonumber(L,3);
    double options=p_lua_tonumber(L,4); /* absent: 0 */
    int m=mode && length==3 && !memcmp(mode,"key",3)?SCRIPT_RNG_KEY:
          mode && length==7 && !memcmp(mode,"observe",7)?SCRIPT_RNG_OBSERVE:-1;
    p_lua_pushnumber(L,m>=0 && isfinite(mask) && mask>=1 && mask<=7 && floor(mask)==mask && (rows==0 || rows==1) &&
        isfinite(options) && options>=0 && options<=SCRIPT_RNG_OPTIONS && floor(options)==options &&
        script_rng_arm(m,(unsigned)mask,rows==1,(unsigned)options));return 1;
}
static int lua_script_rng_status(lua_State *L) {
    char out[2560];out[0]=0;int n=srow_done("script_rng_status",out,sizeof(out),accept_ui()?script_rng_status(out,sizeof(out)):0);
    if(n) p_lua_pushlstring(L,out,(size_t)n);else p_lua_pushnil(L);return 1;
}
static int lua_script_rng_row(lua_State *L) {
    double index=p_lua_tonumber(L,1);char out[640];int n=0;
    if(accept_ui() && isfinite(index) && index>=0 && index<9007199254740992.0 && floor(index)==index)
        n=script_rng_row((uint64_t)index,out,sizeof(out));
    if(n) p_lua_pushlstring(L,out,(size_t)n);else p_lua_pushnil(L);return 1;
}
static int lua_md_timed_rng(lua_State *L) {p_lua_pushnumber(L,md_timed_arm());return 1;}
static int lua_md_timed_rng_status(lua_State *L) {
    char out[384];out[0]=0;int n=srow_done("md_timed_rng_status",out,sizeof(out),accept_ui()?md_timed_status(out,sizeof(out)):0);
    if(n) p_lua_pushlstring(L,out,(size_t)n);else p_lua_pushnil(L);return 1;
}
static int lua_boot_hold(lua_State *L) {p_lua_pushnumber(L,boot_hold_arm());return 1;}
static int lua_boot_hold_status(lua_State *L) {
    char out[512];out[0]=0;int n=srow_done("boot_hold_status",out,sizeof(out),accept_ui()?boot_hold_status(out,sizeof(out)):0);
    if(n) p_lua_pushlstring(L,out,(size_t)n);else p_lua_pushnil(L);return 1;
}
static int lua_md_resume_rng(lua_State *L) {p_lua_pushnumber(L,md_resume_arm());return 1;}
static int lua_md_resume_rng_status(lua_State *L) {
    char out[768];out[0]=0;int n=srow_done("md_resume_rng_status",out,sizeof(out),accept_ui()?md_resume_status(out,sizeof(out)):0);
    if(n) p_lua_pushlstring(L,out,(size_t)n);else p_lua_pushnil(L);return 1;
}
static int lua_md_resume_rng_row(lua_State *L) {
    double index=p_lua_tonumber(L,1);char out[512];int n=0;
    if(accept_ui() && isfinite(index) && index>=0 && index<9007199254740992.0 && floor(index)==index)
        n=md_resume_row((uint64_t)index,out,sizeof(out));
    if(n) p_lua_pushlstring(L,out,(size_t)n);else p_lua_pushnil(L);return 1;
}
static int lua_find_order(lua_State *L) {
    double mode=p_lua_tonumber(L,1);
    p_lua_pushnumber(L,isfinite(mode) && (mode==FIND_ORDER_OBSERVE || mode==FIND_ORDER_SORT)?find_order_arm((int)mode):0);return 1;
}
static int lua_find_order_status(lua_State *L) {
    char out[1024];out[0]=0;int n=srow_done("find_order_status",out,sizeof(out),accept_ui()?find_order_status(out,sizeof(out)):0);
    if(n) p_lua_pushlstring(L,out,(size_t)n);else p_lua_pushnil(L);return 1;
}
static int lua_find_order_row(lua_State *L) {
    double index=p_lua_tonumber(L,1);char out[1024];int n=0;
    if(accept_ui() && isfinite(index) && index>=0 && index<9007199254740992.0 && floor(index)==index)
        n=find_order_row((uint64_t)index,out,sizeof(out));
    if(n) p_lua_pushlstring(L,out,(size_t)n);else p_lua_pushnil(L);return 1;
}
/* region_rng(mode): 1 keys every Region::Move, 0 observes (same keys and rows, no write). */
static int lua_region_rng(lua_State *L) {
    double mode=p_lua_tonumber(L,1);
    p_lua_pushnumber(L,(mode==0.0 || mode==1.0)?region_rng_arm(mode==1.0?REGION_RNG_KEY:REGION_RNG_OBSERVE):0);return 1;
}
static int lua_region_rng_status(lua_State *L) {
    char out[1536];out[0]=0;int n=srow_done("region_rng_status",out,sizeof(out),accept_ui()?region_rng_status(out,sizeof(out)):0);
    if(n) p_lua_pushlstring(L,out,(size_t)n);else p_lua_pushnil(L);return 1;
}
static int lua_region_rng_row(lua_State *L) {
    double index=p_lua_tonumber(L,1);char out[512];int n=0;
    if(accept_ui() && isfinite(index) && index>=0 && index<9007199254740992.0 && floor(index)==index)
        n=region_rng_row((uint64_t)index,out,sizeof(out));
    if(n) p_lua_pushlstring(L,out,(size_t)n);else p_lua_pushnil(L);return 1;
}
/* spawn_rng(mode): 1 keys ship loadouts by the caller's explicit generator
 * state, 0 observes (same keys and rows, no write). Before loading. */
static int lua_spawn_rng(lua_State *L) {
    double mode=p_lua_tonumber(L,1);
    p_lua_pushnumber(L,(mode==0.0 || mode==1.0)?spawn_rng_arm(mode==1.0?SPAWN_RNG_KEY:SPAWN_RNG_OBSERVE):0);return 1;
}
static int lua_spawn_rng_status(lua_State *L) {
    char out[512];out[0]=0;int n=srow_done("spawn_rng_status",out,sizeof(out),accept_ui()?spawn_rng_status(out,sizeof(out)):0);
    if(n) p_lua_pushlstring(L,out,(size_t)n);else p_lua_pushnil(L);return 1;
}
static int lua_spawn_rng_row(lua_State *L) {
    double index=p_lua_tonumber(L,1);char out[512];int n=0;
    if(accept_ui() && isfinite(index) && index>=0 && index<9007199254740992.0 && floor(index)==index)
        {spawn_rng_job=join_jobs_find;n=spawn_rng_row((uint64_t)index,out,sizeof(out));}
    if(n) p_lua_pushlstring(L,out,(size_t)n);else p_lua_pushnil(L);return 1;
}
static int lua_ai_wait_rng(lua_State *L) {p_lua_pushnumber(L,ai_wait_arm());return 1;}
static int lua_ai_wait_rng_status(lua_State *L) {
    char out[1024];out[0]=0;int n=srow_done("ai_wait_rng_status",out,sizeof(out),accept_ui()?ai_wait_status(out,sizeof(out)):0);
    if(n) p_lua_pushlstring(L,out,(size_t)n);else p_lua_pushnil(L);return 1;
}
static int lua_ai_wait_rng_row(lua_State *L) {
    double index=p_lua_tonumber(L,1);char out[512];int n=0;
    if(accept_ui() && isfinite(index) && index>=0 && index<9007199254740992.0 && floor(index)==index)
        n=ai_wait_row((uint64_t)index,out,sizeof(out));
    if(n) p_lua_pushlstring(L,out,(size_t)n);else p_lua_pushnil(L);return 1;
}
static int lua_snapshot_fixture(lua_State *L) {
    size_t length=0;const char *text=p_lua_tolstring(L,1,&length);
    int pins=snapshot_configured || (image &&
        hash_ok(X4P(0xced70),184,"3209f7be0616de6d0ecc20ce3cfd82fd16d0524c09635d86995210598b0a5f36") &&
        hash_ok(X4P(0xefb10),5,"a8adead0a89e8bcc0f6079669194e35b31c483df478a1515e46c55a9cf74fb51"));
    p_lua_pushnumber(L,pins && snapshot_manifest(text,length));return 1;
}
static int lua_snapshot_actor(lua_State *L) {
    double number=p_lua_tonumber(L,1);
    if(!accept_ui() || snapshot_bound!=12 || !isfinite(number) || number<1 || number>12 || floor(number)!=number) {p_lua_pushnil(L);return 1;}
    unsigned i=(unsigned)number-1;snapshot_fixture_actor *a=&snapshot_actors[i];nav_sample *s=&a->first_nav;char out[768];
    int n=snprintf(out,sizeof(out),"id=%u saved=%016llx runtime=%016llx flight=%s bound_tick=%llu prepared_tick=%llu nav_tick=%llu nav_calls=%llu initialized=%u time=%016llx deadline_before=%016llx deadline_after=%016llx rng_before=%016llx rng_after=%016llx",
        i+1,(unsigned long long)a->saved,(unsigned long long)a->runtime,snapshot_flight_kinds[i]?snapshot_flight_kinds[i]:"disabled",(unsigned long long)snapshot_bound_tick,
        (unsigned long long)snapshot_prepared_tick,(unsigned long long)s->tick,(unsigned long long)s->calls,s->initialized,
        (unsigned long long)s->time,(unsigned long long)s->deadline_before,(unsigned long long)s->deadline_after,
        (unsigned long long)s->rng_before,(unsigned long long)s->rng_after);
    p_lua_pushlstring(L,out,(size_t)n);return 1;
}
static int lua_snapshot_enroll(lua_State *L) {
    double actor=p_lua_tonumber(L,1);size_t length=0;const char *text=p_lua_tolstring(L,2,&length);uint64_t runtime=0;
    int ok=accept_ui() && stats.active && isfinite(actor) && actor>=1 && actor<=12 && floor(actor)==actor && text && length && length<=20;
    for(size_t i=0;ok && i<length;i++) {
        unsigned digit=(unsigned)(text[i]-'0');
        if(digit>9 || runtime>(UINT64_MAX-digit)/10) ok=0;
        else runtime=runtime*10+digit;
    }
    ok=ok && snapshot_enroll((unsigned)actor,runtime);
    if(!ok) InterlockedIncrement64(&snapshot_failures);
    p_lua_pushnumber(L,ok);return 1;
}
static int registry_refuse(lua_State *L,const char *why) {
    char out[2304];int n=snprintf(out,sizeof(out),"registry=%s stage=%s%s",why,registry_stage,registry_identity_note);
    InterlockedIncrement64(&registry_failures);finish(75);
    p_lua_pushnil(L);p_lua_pushlstring(L,out,(size_t)n);return 2;
}
static int lua_ship_reserve(lua_State *L) {
    size_t hl=0,ml=0,ol=0;const char *h=p_lua_tolstring(L,1,&hl),*macro=p_lua_tolstring(L,2,&ml),*owner=p_lua_tolstring(L,3,&ol);
    double tick=p_lua_tonumber(L,4);uint64_t handle;registry_stage="reservation";registry_identity_note[0]=0;
    if(!registry_enabled() || registry_failures || !registry_handle(h,hl,&handle) || !isfinite(tick) || tick<1 || tick>2147483647 ||
       floor(tick)!=tick || (tick!=(double)stats.issued && !registry_find(handle)) || !registry_pins()) return registry_refuse(L,"reservation_guard");
    unsigned actor=registry_reserve(handle,macro,ml,owner,ol,(uint64_t)tick);
    if(!actor) return registry_refuse(L,"reservation_record");
    p_lua_pushnumber(L,actor);return 1;
}
static int lua_ship_bind(lua_State *L) {
    size_t hl=0,rl=0;const char *h=p_lua_tolstring(L,1,&hl),*r=p_lua_tolstring(L,2,&rl);uint64_t handle,runtime;
    registry_stage="bind_guard";registry_identity_note[0]=0;
    if(!registry_enabled() || !creation_bind_arguments(h,hl,r,rl,&handle,&runtime)) return registry_refuse(L,"bind_guard");
    unsigned actor=registry_find(handle);void *map=*(void**)(X4P(0x6cf1500));
    if(!actor || !registry_bind(actor,runtime,(snapshot_find_fn)(X4P(0xced70)),map)) return registry_refuse(L,"bind");
    registry_describe_identity(actor_components[actor-1],runtime);
    char evidence[2560];int n=snprintf(evidence,sizeof(evidence),
        "SHIP_BIND_IDENTITY_1 pinset=small_xl_v1 move_pin=7cc810/1503/a0346a6203409b640354b5bef3df9521b06d53da40fd23a1c701e562a863ec8b"
        " death_pin=7cd610/180/acf5deebe3cd68de95084938ccf71d601f4c5f1d1f18b2ecf4826ee85d43a99e%s",registry_identity_note);
    p_lua_pushnumber(L,1);p_lua_pushlstring(L,evidence,(size_t)n);return 2;
}
static int lua_ship_status(lua_State *L) {
    size_t hl=0;const char *h=p_lua_tolstring(L,1,&hl);uint64_t handle;
    registry_stage="status";registry_identity_note[0]=0;
    if(!registry_enabled() || registry_failures || !registry_handle(h,hl,&handle)) return registry_refuse(L,"status_guard");
    unsigned actor=registry_find(handle);if(!actor) return registry_refuse(L,"unknown_handle");
    dynamic_ship *s=&dynamic_ships[actor-ACTOR_DYNAMIC_FIRST];unsigned identity=0;
    if(s->bound_tick) {
        void *object;unsigned char *slots;
        identity=registry_native_ship(actor,actor_ids[actor-1],(snapshot_find_fn)(X4P(0xced70)),*(void**)(X4P(0x6cf1500)),&object,&slots) &&
            object==actor_components[actor-1] && s->prepared_tick && !s->late_updates;
        if(!identity) return registry_refuse(L,"lifetime");
    }
    char out[512];int n=snprintf(out,sizeof(out),"SHIP_REGISTRY_1;handle=%016llx;slot=%u;reserved_tick=%llu;bound_tick=%llu;prepared_tick=%llu;first_update_tick=%llu;first_update_kind=%u;late_updates=%u;identity_ok=%u",
        (unsigned long long)handle,actor,(unsigned long long)s->reserved_tick,(unsigned long long)s->bound_tick,(unsigned long long)s->prepared_tick,
        (unsigned long long)s->first_update_tick,s->first_update_kind,s->late_updates,identity);
    p_lua_pushlstring(L,out,(size_t)n);return 1;
}
static int lua_ship_raw_motion(lua_State *L) {
    size_t hl=0,rl=0;const char *h=p_lua_tolstring(L,1,&hl),*r=p_lua_tolstring(L,2,&rl);uint64_t handle,runtime;
    registry_stage="raw_motion_guard";registry_identity_note[0]=0;
    if(!registry_enabled() || registry_failures || !registry_handle(h,hl,&handle) ||
       !registry_runtime_text(r,rl,&runtime)) return registry_refuse(L,"raw_motion_guard");
    unsigned actor=registry_find(handle);void *map=NULL;char out[1536],detail[256];const char *why="map";
    if(!actor || !read_local(X4P(0x6cf1500),&map,8) || !map ||
       !registry_raw_motion(actor,runtime,(snapshot_find_fn)(X4P(0xced70)),map,read_local,out,sizeof(out),detail,sizeof(detail),&why)) {
        registry_stage=why;return registry_refuse(L,"raw_motion");
    }
    p_lua_pushlstring(L,out,strlen(out));p_lua_pushlstring(L,detail,strlen(detail));return 2;
}
static int lua_registry_md(lua_State *L) {
    double index=p_lua_tonumber(L,1);char out[768];int n=0;
    if(accept_ui() && isfinite(index) && index>=1 && index<=REGISTRY_MD_CAPACITY && floor(index)==index)
        n=registry_md_format((unsigned)index-1,out,sizeof(out));
    if(n) p_lua_pushlstring(L,out,(size_t)n);else p_lua_pushnil(L);return 1;
}
static int lua_registry_update(lua_State *L) {
    double index=p_lua_tonumber(L,1);char out[384];int n=0;
    if(accept_ui() && isfinite(index) && index>=1 && index<=REGISTRY_PENDING_CAPACITY && floor(index)==index)
        n=registry_update_format((unsigned)index-1,out,sizeof(out));
    if(n) p_lua_pushlstring(L,out,(size_t)n);else p_lua_pushnil(L);return 1;
}
static int lua_registry_origin(lua_State *L) {
    double index=p_lua_tonumber(L,1);char out[1536];int n=0;
    if(accept_ui() && isfinite(index) && index>=1 && index<=REGISTRY_PENDING_CAPACITY && floor(index)==index)
        n=registry_origin_format((unsigned)index-1,out,sizeof(out));
    if(n) p_lua_pushlstring(L,out,(size_t)n);else p_lua_pushnil(L);return 1;
}
static int lua_registry_origin_identity(lua_State *L) {
    double index=p_lua_tonumber(L,1);char out[1024];int n=0;
    if(accept_ui() && isfinite(index) && index>=1 && index<=REGISTRY_PENDING_CAPACITY && floor(index)==index)
        n=registry_origin_identity_format((unsigned)index-1,out,sizeof(out));
    if(n) p_lua_pushlstring(L,out,(size_t)n);else p_lua_pushnil(L);return 1;
}
static int lua_creation_trace_config(lua_State *L) {
    size_t length=0;const char *manifest=p_lua_tolstring(L,1,&length);
    int ok=GetCurrentThreadId()==ui_thread && creation_configure(manifest,length);
    if(!ok && stats.active)finish(75);
    p_lua_pushnumber(L,ok);return 1;
}
static int lua_creation_rng_config(lua_State *L) {
    size_t length=0,preimage_length=0;const char *manifest=p_lua_tolstring(L,1,&length);
    const char *preimage=p_lua_tolstring(L,2,&preimage_length);char out[768],ack[384];
    int ok=GetCurrentThreadId()==ui_thread && creation_rng_configure(manifest,length,preimage,preimage_length);
    int n=ok?creation_rng_receipt(out,sizeof(out)):0;
    int m=n?creation_rng_ack(ack,sizeof(ack)):0;
    if((!n || !m) && stats.active)finish(75);
    if(n && m){p_lua_pushlstring(L,out,(size_t)n);p_lua_pushlstring(L,ack,(size_t)m);return 2;}
    p_lua_pushnil(L);return 1;
}
static int lua_creation_rng_status(lua_State *L) {
    char out[768];int n=accept_ui()?creation_rng_status(out,sizeof(out)):0;
    if(n)p_lua_pushlstring(L,out,(size_t)n);else p_lua_pushnil(L);return 1;
}
static int lua_creation_rng_ack_status(lua_State *L) {
    char out[384];int n=accept_ui()?creation_rng_ack_status(out,sizeof(out)):0;
    if(n)p_lua_pushlstring(L,out,(size_t)n);else p_lua_pushnil(L);return 1;
}
static int lua_registry_creation_config(lua_State *L) {
    size_t ml=0,rl=0,pl=0;const char *marker=p_lua_tolstring(L,1,&ml),*manifest=p_lua_tolstring(L,2,&rl),*preimage=p_lua_tolstring(L,3,&pl);
    int ok=registry_creation_configure(marker,ml,manifest,rl,preimage,pl);
    if(!ok && stats.active)finish(75);p_lua_pushnumber(L,ok);return 1;
}
static int lua_registry_creation_status(lua_State *L) {
    char out[1024];int n=accept_ui()?registry_creation_status(out,sizeof(out)):0;
    if(n)p_lua_pushlstring(L,out,(size_t)n);else p_lua_pushnil(L);return 1;
}
static int lua_registry_creation_identity(lua_State *L) {
    double index=p_lua_tonumber(L,1),part=p_lua_tonumber(L,2);char out[1536];int n=0;
    if(accept_ui() && isfinite(index) && floor(index)==index && index>=1 && index<=4 &&
       isfinite(part) && floor(part)==part && part>=0 && part<=2)n=registry_creation_identity_format((unsigned)index,(unsigned)part,out,sizeof(out));
    if(n)p_lua_pushlstring(L,out,(size_t)n);else p_lua_pushnil(L);return 1;
}
static int lua_registry_creation_operation(lua_State *L) {
    double index=p_lua_tonumber(L,1);char out[1536];int n=0;
    if(accept_ui() && isfinite(index) && floor(index)==index && index>=1 && index<=256)n=registry_creation_operation_format((unsigned)index,out,sizeof(out));
    if(n)p_lua_pushlstring(L,out,(size_t)n);else p_lua_pushnil(L);return 1;
}
static int lua_creation_rng_row(lua_State *L) {
    double scope=p_lua_tonumber(L,1),part=p_lua_tonumber(L,2);char out[1536];int n=0;
    if(accept_ui() && isfinite(scope) && isfinite(part) && scope>=1 && scope<=2 && floor(scope)==scope &&
       part>=0 && part<=1 && floor(part)==part)n=creation_rng_row((unsigned)scope,(unsigned)part,out,sizeof(out));
    if(n)p_lua_pushlstring(L,out,(size_t)n);else p_lua_pushnil(L);return 1;
}
static int lua_creation_trace_status(lua_State *L) {
    char out[1536];int n=accept_ui()?creation_status(out,sizeof(out)):0;
    if(n)p_lua_pushlstring(L,out,(size_t)n);else p_lua_pushnil(L);return 1;
}
static int lua_creation_trace_row(lua_State *L) {
    double index=p_lua_tonumber(L,1),part=p_lua_tonumber(L,2);char out[1536];int n=0;
    if(accept_ui() && isfinite(index) && index>=1 && index<=CREATION_CAPACITY && floor(index)==index &&
       isfinite(part) && part>=0 && part<CREATION_PARTS && floor(part)==part)
        n=creation_row((unsigned)index-1,(unsigned)part,out,sizeof(out));
    if(n)p_lua_pushlstring(L,out,(size_t)n);else p_lua_pushnil(L);return 1;
}
/* s.inputs[slot] is the admitted input of the current tick in slot order and
 * identical on every client. Protocol 2 keeps input1/input2 unchanged. */
#include "lockstep_gate_lua_inputs.h"
static int lua_poll(lua_State *L) {
    gate_stats s;if(!x4gate_poll(&s)) {p_lua_pushnil(L);return 1;}
    p_lua_createtable(L,0,12);
    p_lua_pushnumber(L,2);p_lua_setfield(L,-2,"creation_trace_schema");
    p_lua_pushnumber(L,1);p_lua_setfield(L,-2,"creation_rng_schema");
    p_lua_pushnumber(L,1);p_lua_setfield(L,-2,"creation_rng_ack_schema");
    p_lua_pushnumber(L,2);p_lua_setfield(L,-2,"creation_rng_ack2_schema");
    p_lua_pushnumber(L,1);p_lua_setfield(L,-2,"registry_creation_schema");
    p_lua_pushnumber(L,1);p_lua_setfield(L,-2,"registry_origin_schema");
    p_lua_pushnumber(L,1);p_lua_setfield(L,-2,"registry_origin_identity_schema");
    AcquireSRWLockShared(&registry_lock);
    int origin_enabled=registry_origin_enabled,origin_closed=registry_origin_closing;
    LONG64 origin_open=registry_origin_open,origin_restore_open=registry_origin_restore_open,
        origin_failures=registry_origin_failures,origin_peak=registry_origin_peak;
    ReleaseSRWLockShared(&registry_lock);
    p_lua_pushnumber(L,origin_enabled);p_lua_setfield(L,-2,"registry_origin_enabled");
    p_lua_pushnumber(L,origin_closed);p_lua_setfield(L,-2,"registry_origin_closed");
    p_lua_pushnumber(L,(double)origin_open);p_lua_setfield(L,-2,"registry_origin_open");
    p_lua_pushnumber(L,(double)origin_restore_open);p_lua_setfield(L,-2,"registry_origin_restore_open");
    p_lua_pushnumber(L,(double)origin_failures);p_lua_setfield(L,-2,"registry_origin_failures");
    p_lua_pushnumber(L,(double)origin_peak);p_lua_setfield(L,-2,"registry_origin_peak");
    p_lua_pushnumber(L,2);p_lua_setfield(L,-2,"registry_md_schema");
    p_lua_pushnumber(L,registry_pending_count);p_lua_setfield(L,-2,"registry_pending_count");
    p_lua_pushnumber(L,registry_md_installed);p_lua_setfield(L,-2,"registry_md_installed");
    p_lua_pushnumber(L,registry_md_restored);p_lua_setfield(L,-2,"registry_md_restored");
    p_lua_pushnumber(L,registry_md_count);p_lua_setfield(L,-2,"registry_md_count");
    p_lua_pushnumber(L,(double)registry_md_failures);p_lua_setfield(L,-2,"registry_md_failures");
    p_lua_pushnumber(L,(double)registry_md_order);p_lua_setfield(L,-2,"registry_md_order");
    p_lua_pushnumber(L,(double)InterlockedCompareExchange64(&registry_md_open,0,0));p_lua_setfield(L,-2,"registry_md_open");
    p_lua_pushnumber(L,(double)registry_md_restore_open);p_lua_setfield(L,-2,"registry_md_restore_open");
    p_lua_pushnumber(L,(double)registry_md_peak);p_lua_setfield(L,-2,"registry_md_peak");
    push_inputs(L);
#define FIELD(name) p_lua_pushnumber(L,(double)s.name);p_lua_setfield(L,-2,#name)
    FIELD(issued);FIELD(completed);FIELD(waits);FIELD(report_tick);FIELD(game);FIELD(real);
    p_lua_pushnumber(L,dynamic_ship_count);p_lua_setfield(L,-2,"registry_count");
    p_lua_pushnumber(L,(double)registry_failures);p_lua_setfield(L,-2,"registry_failures");
    char registry_manifest[2048],registry_evidence[2048];int rm=0,re=0;
    for(unsigned i=0;i<dynamic_ship_count;i++) {
        dynamic_ship *d=&dynamic_ships[i];
        rm+=snprintf(registry_manifest+rm,sizeof(registry_manifest)-(size_t)rm,"%s%u/%016llx/%s/%s",i?",":"",i+ACTOR_DYNAMIC_FIRST,(unsigned long long)d->handle,d->macro,d->owner);
        re+=snprintf(registry_evidence+re,sizeof(registry_evidence)-(size_t)re,"%s%u/%016llx/%llu/%llu/%llu/%llu/%u/%u",i?",":"",i+ACTOR_DYNAMIC_FIRST,(unsigned long long)d->handle,
            (unsigned long long)d->reserved_tick,(unsigned long long)d->bound_tick,(unsigned long long)d->prepared_tick,(unsigned long long)d->first_update_tick,d->first_update_kind,d->late_updates);
    }
    p_lua_pushlstring(L,registry_manifest,(size_t)rm);p_lua_setfield(L,-2,"registry_manifest");
    p_lua_pushlstring(L,registry_evidence,(size_t)re);p_lua_setfield(L,-2,"registry_evidence");
    char registry_navigation[4096];int rn=0;
    for(unsigned i=0;i<dynamic_ship_count;i++) {
        nav_sample *v=&registry_first_nav[i];if(!v->calls) continue;
        rn+=snprintf(registry_navigation+rn,sizeof(registry_navigation)-(size_t)rn,
            "%s%u/%016llx/%llu/%llu/%u/%016llx/%016llx/%016llx/%016llx/%016llx",rn?",":"",i+ACTOR_DYNAMIC_FIRST,
            (unsigned long long)dynamic_ships[i].handle,(unsigned long long)v->tick,(unsigned long long)v->calls,v->initialized,
            (unsigned long long)v->time,(unsigned long long)v->deadline_before,(unsigned long long)v->deadline_after,
            (unsigned long long)v->rng_before,(unsigned long long)v->rng_after);
    }
    p_lua_pushlstring(L,registry_navigation,(size_t)rn);p_lua_setfield(L,-2,"registry_navigation");
    p_lua_pushnumber(L,snapshot_bound);p_lua_setfield(L,-2,"snapshot_bound");
    p_lua_pushnumber(L,snapshot_prepared);p_lua_setfield(L,-2,"snapshot_prepared");
    p_lua_pushnumber(L,snapshot_enrolled);p_lua_setfield(L,-2,"snapshot_enrolled");
    p_lua_pushnumber(L,(double)snapshot_failures);p_lua_setfield(L,-2,"snapshot_failures");
    /* views: the session's view of each actor (a joiner's package; '-' elsewhere) / the bound views; check: the actor check
     * that refused last, with both views on a joiner's bind_joiner_view (lockstep_snapshot_fixture.h). */
    char views[2][13];
    char boundary[768];int boundary_size=snprintf(boundary,sizeof(boundary),"stage=%s actor=%u tick=%llu ui=%u main=%u view=%u time=%016llx model=%x bind_banks=%u/%u prepare_banks=%u/%u views=%s/%s %s",
        snapshot_prepare_stage,snapshot_attempt_actor,(unsigned long long)snapshot_attempt_tick,snapshot_attempt_ui,snapshot_attempt_main,
        snapshot_attempt_view,(unsigned long long)snapshot_attempt_time,snapshot_attempt_model,
        snapshot_bound_banks.read,snapshot_bound_banks.write,snapshot_prepared_banks.read,snapshot_prepared_banks.write,
        join_views_text(join_rx.t.gate.fixture,views[0]),join_views_text(snapshot_bound_views,views[1]),snapshot_check);
    if(boundary_size<0 || (size_t)boundary_size>=sizeof(boundary)) boundary_size=(int)strlen(boundary);
    p_lua_pushlstring(L,boundary,(size_t)boundary_size);p_lua_setfield(L,-2,"snapshot_boundary");
    FIELD(wait_game_delta);FIELD(max_dt_error);FIELD(active);FIELD(reason);FIELD(restored);FIELD(slot);
#undef FIELD
    p_lua_pushnumber(L,(double)path_joins);p_lua_setfield(L,-2,"path_joins");
    p_lua_pushnumber(L,path_restored);p_lua_setfield(L,-2,"path_restored");
    p_lua_pushnumber(L,(double)rng_seeds);p_lua_setfield(L,-2,"rng_seeds");
    p_lua_pushnumber(L,boot_phase);p_lua_setfield(L,-2,"boot_phase");
    p_lua_pushnumber(L,(double)(path_boot_passes[0]+path_boot_passes[1]));p_lua_setfield(L,-2,"path_boot_passes_menu");
    p_lua_pushnumber(L,(double)path_boot_passes[2]);p_lua_setfield(L,-2,"path_boot_passes_load");
    p_lua_pushnumber(L,dt_restored);p_lua_setfield(L,-2,"dt_restored");
    p_lua_pushnumber(L,flight_restored);p_lua_setfield(L,-2,"flight_restored");
    p_lua_pushnumber(L,(double)flight_calls);p_lua_setfield(L,-2,"flight_calls");
    p_lua_pushnumber(L,(double)flight_failures);p_lua_setfield(L,-2,"flight_failures");
    p_lua_pushnumber(L,(double)flight_refreshes);p_lua_setfield(L,-2,"flight_refreshes");
    p_lua_pushnumber(L,(double)flight_avoidance_truncated);p_lua_setfield(L,-2,"flight_avoidance_truncated");
    p_lua_pushnumber(L,(double)flight_inits);p_lua_setfield(L,-2,"flight_inits");
    p_lua_pushnumber(L,(double)flight_ctor_calls);p_lua_setfield(L,-2,"flight_ctor_calls");
    p_lua_pushnumber(L,flight_ctor_restored);p_lua_setfield(L,-2,"flight_ctor_restored");
    p_lua_pushnumber(L,(double)flight_registration_inits);p_lua_setfield(L,-2,"flight_registration_inits");
    p_lua_pushnumber(L,(double)shield_refresh_calls);p_lua_setfield(L,-2,"shield_refresh_calls");
    p_lua_pushnumber(L,(double)shield_refresh_failures);p_lua_setfield(L,-2,"shield_refresh_failures");
    p_lua_pushnumber(L,(double)spline_calls);p_lua_setfield(L,-2,"spline_calls");
    p_lua_pushnumber(L,(double)spline_failures);p_lua_setfield(L,-2,"spline_failures");
    p_lua_pushnumber(L,spline_restored);p_lua_setfield(L,-2,"spline_restored");
    p_lua_pushnumber(L,(double)spline_refreshes);p_lua_setfield(L,-2,"spline_refreshes");
    p_lua_pushnumber(L,(double)spline_joins);p_lua_setfield(L,-2,"spline_joins");
    p_lua_pushnumber(L,(double)spline_waits);p_lua_setfield(L,-2,"spline_waits");
    p_lua_pushnumber(L,(double)spline_timeouts);p_lua_setfield(L,-2,"spline_timeouts");
    p_lua_pushnumber(L,spline_join_all);p_lua_setfield(L,-2,"spline_join_all");
    p_lua_pushnumber(L,(double)spline_all_joins);p_lua_setfield(L,-2,"spline_all_joins");
    p_lua_pushnumber(L,(double)spline_all_waits);p_lua_setfield(L,-2,"spline_all_waits");
    p_lua_pushnumber(L,(double)spline_all_timeouts);p_lua_setfield(L,-2,"spline_all_timeouts");
    p_lua_pushnumber(L,(double)spline_all_failures);p_lua_setfield(L,-2,"spline_all_failures");
    char flight_totals[1024];int flight_n=0;
    for(unsigned i=0;i<ACTOR_CAPACITY;i++) if(actor_is_ship(i+1)) flight_n+=snprintf(flight_totals+flight_n,sizeof(flight_totals)-(size_t)flight_n,
        "%s%u/%llu",flight_n?",":"",i+1,(unsigned long long)flight_samples[i].init_generation);
    p_lua_pushlstring(L,flight_totals,(size_t)flight_n);p_lua_setfield(L,-2,"flight_init_totals");
    p_lua_pushnumber(L,LOCKSTEP_RNG_SCHEMA);p_lua_setfield(L,-2,"rng_schema");
    p_lua_pushnumber(L,ai_restored);p_lua_setfield(L,-2,"ai_restored");
    p_lua_pushnumber(L,(double)ai_calls);p_lua_setfield(L,-2,"ai_calls");
    p_lua_pushnumber(L,(double)ai_failures);p_lua_setfield(L,-2,"ai_failures");
    p_lua_pushnumber(L,radar_restored);p_lua_setfield(L,-2,"radar_restored");
    p_lua_pushnumber(L,(double)radar_calls);p_lua_setfield(L,-2,"radar_calls");
    p_lua_pushnumber(L,(double)radar_failures);p_lua_setfield(L,-2,"radar_failures");
    p_lua_pushnumber(L,gravidar_restored);p_lua_setfield(L,-2,"gravidar_restored");
    p_lua_pushnumber(L,(double)gravidar_frames);p_lua_setfield(L,-2,"gravidar_frames");
    p_lua_pushnumber(L,(double)gravidar_waits);p_lua_setfield(L,-2,"gravidar_waits");
    p_lua_pushnumber(L,(double)gravidar_timeouts);p_lua_setfield(L,-2,"gravidar_timeouts");
    p_lua_pushnumber(L,(double)gravidar_calls);p_lua_setfield(L,-2,"gravidar_calls");
    p_lua_pushnumber(L,(double)gravidar_failures);p_lua_setfield(L,-2,"gravidar_failures");
    p_lua_pushnumber(L,gravidar_inits);p_lua_setfield(L,-2,"gravidar_inits");
    p_lua_pushnumber(L,(double)interrupt_seeds);p_lua_setfield(L,-2,"interrupt_seeds");
    p_lua_pushnumber(L,interrupt_restored);p_lua_setfield(L,-2,"interrupt_restored");
    p_lua_pushnumber(L,(double)interrupt_calls);p_lua_setfield(L,-2,"interrupt_calls");
    p_lua_pushnumber(L,(double)interrupt_failures);p_lua_setfield(L,-2,"interrupt_failures");
    p_lua_pushnumber(L,(double)interrupt_step_calls);p_lua_setfield(L,-2,"interrupt_step_calls");
    p_lua_pushnumber(L,(double)nested_action_calls);p_lua_setfield(L,-2,"nested_action_calls");
    p_lua_pushnumber(L,(double)npc_action_calls);p_lua_setfield(L,-2,"npc_action_calls");
    p_lua_pushnumber(L,(double)npc_trigger_calls);p_lua_setfield(L,-2,"npc_trigger_calls");
    p_lua_pushnumber(L,(double)npc_cause_calls);p_lua_setfield(L,-2,"npc_cause_calls");
    p_lua_pushnumber(L,(double)npc_trigger_seen);p_lua_setfield(L,-2,"npc_trigger_seen");
    p_lua_pushnumber(L,(double)npc_trigger_foreign_thread);p_lua_setfield(L,-2,"npc_trigger_foreign_thread");
    p_lua_pushnumber(L,(double)npc_trigger_unsupported);p_lua_setfield(L,-2,"npc_trigger_unsupported");
    p_lua_pushnumber(L,(double)npc_provenance_calls);p_lua_setfield(L,-2,"npc_provenance_calls");
    p_lua_pushnumber(L,(double)npc_provenance_unresolved);p_lua_setfield(L,-2,"npc_provenance_unresolved");
    p_lua_pushnumber(L,(double)npc_provenance_unowned);p_lua_setfield(L,-2,"npc_provenance_unowned");
    p_lua_pushnumber(L,(double)npc_provenance_failures);p_lua_setfield(L,-2,"npc_provenance_failures");
    p_lua_pushnumber(L,(double)npc_provenance_overflows);p_lua_setfield(L,-2,"npc_provenance_overflows");
    p_lua_pushnumber(L,(double)npc_pilot_calls);p_lua_setfield(L,-2,"npc_pilot_calls");
    p_lua_pushnumber(L,(double)npc_pilot_failures);p_lua_setfield(L,-2,"npc_pilot_failures");
    p_lua_pushnumber(L,(double)npc_pilot_overflows);p_lua_setfield(L,-2,"npc_pilot_overflows");
    p_lua_pushnumber(L,(double)npc_pilot_foreign);p_lua_setfield(L,-2,"npc_pilot_foreign");
    p_lua_pushnumber(L,(double)npc_pilot_unmapped);p_lua_setfield(L,-2,"npc_pilot_unmapped");
    p_lua_pushnumber(L,(double)npc_pilot_unreadable);p_lua_setfield(L,-2,"npc_pilot_unreadable");
    p_lua_pushnumber(L,(double)npc_pilot_retired);p_lua_setfield(L,-2,"npc_pilot_retired");
    p_lua_pushnumber(L,(double)npc_pilot_after_unresolved);p_lua_setfield(L,-2,"npc_pilot_after_unresolved");
    p_lua_pushnumber(L,(double)npc_exec_calls);p_lua_setfield(L,-2,"npc_exec_calls");
    p_lua_pushnumber(L,npc_exec_restored);p_lua_setfield(L,-2,"npc_exec_restored");
    p_lua_pushnumber(L,(double)npc_speak_calls);p_lua_setfield(L,-2,"npc_speak_calls");
    p_lua_pushnumber(L,npc_speak_restored);p_lua_setfield(L,-2,"npc_speak_restored");
    p_lua_pushnumber(L,(double)npc_speak_seen);p_lua_setfield(L,-2,"npc_speak_seen");
    p_lua_pushnumber(L,(double)npc_speak_foreign_thread);p_lua_setfield(L,-2,"npc_speak_foreign_thread");
    p_lua_pushnumber(L,(double)npc_speak_unowned);p_lua_setfield(L,-2,"npc_speak_unowned");
    p_lua_pushnumber(L,(double)npc_enqueue_calls);p_lua_setfield(L,-2,"npc_enqueue_calls");
    p_lua_pushnumber(L,npc_enqueue_restored);p_lua_setfield(L,-2,"npc_enqueue_restored");
    p_lua_pushnumber(L,(double)npc_finish_calls);p_lua_setfield(L,-2,"npc_finish_calls");
    p_lua_pushnumber(L,npc_finish_restored);p_lua_setfield(L,-2,"npc_finish_restored");
    p_lua_pushnumber(L,(double)npc_finish_seen);p_lua_setfield(L,-2,"npc_finish_seen");
    p_lua_pushnumber(L,(double)npc_finish_foreign_thread);p_lua_setfield(L,-2,"npc_finish_foreign_thread");
    p_lua_pushnumber(L,(double)npc_finish_unowned);p_lua_setfield(L,-2,"npc_finish_unowned");
    p_lua_pushnumber(L,(double)npc_ready_calls);p_lua_setfield(L,-2,"npc_ready_calls");
    p_lua_pushnumber(L,(double)npc_ready_seen);p_lua_setfield(L,-2,"npc_ready_seen");
    p_lua_pushnumber(L,(double)npc_ready_foreign);p_lua_setfield(L,-2,"npc_ready_foreign");
    p_lua_pushnumber(L,(double)npc_ready_foreign_thread);p_lua_setfield(L,-2,"npc_ready_foreign_thread");
    p_lua_pushnumber(L,npc_ready_restored);p_lua_setfield(L,-2,"npc_ready_restored");
    p_lua_pushnumber(L,(double)npc_deadline_calls);p_lua_setfield(L,-2,"npc_deadline_calls");
    p_lua_pushnumber(L,(double)npc_deadline_seen);p_lua_setfield(L,-2,"npc_deadline_seen");
    p_lua_pushnumber(L,(double)npc_deadline_foreign);p_lua_setfield(L,-2,"npc_deadline_foreign");
    p_lua_pushnumber(L,(double)npc_deadline_foreign_thread);p_lua_setfield(L,-2,"npc_deadline_foreign_thread");
    p_lua_pushnumber(L,npc_deadline_restored);p_lua_setfield(L,-2,"npc_deadline_restored");
    p_lua_pushnumber(L,nested_action_restored);p_lua_setfield(L,-2,"nested_action_restored");
    p_lua_pushnumber(L,(double)world_identity_calls);p_lua_setfield(L,-2,"world_identity_calls");
    p_lua_pushnumber(L,(double)world_hash_scans);p_lua_setfield(L,-2,"world_hash_scans");
    p_lua_pushnumber(L,(double)world_hash_failures);p_lua_setfield(L,-2,"world_hash_failures");
    p_lua_pushnumber(L,(double)world_identity_count);p_lua_setfield(L,-2,"world_identity_count");
    p_lua_pushnumber(L,(double)world_identity_rev_builds);p_lua_setfield(L,-2,"world_identity_rev_builds");
    p_lua_pushnumber(L,(double)world_identity_rev_build_us);p_lua_setfield(L,-2,"world_identity_rev_build_us");
    p_lua_pushnumber(L,(double)world_identity_rev_hits);p_lua_setfield(L,-2,"world_identity_rev_hits");
    p_lua_pushnumber(L,(double)world_identity_rev_walks);p_lua_setfield(L,-2,"world_identity_rev_walks");
    p_lua_pushnumber(L,(double)world_identity_late);p_lua_setfield(L,-2,"world_identity_late");
    p_lua_pushnumber(L,(double)world_identity_failures);p_lua_setfield(L,-2,"world_identity_failures");
    p_lua_pushnumber(L,world_identity_restored);p_lua_setfield(L,-2,"world_identity_restored");
    p_lua_pushnumber(L,interrupt_step_restored);p_lua_setfield(L,-2,"interrupt_step_restored");
    p_lua_pushnumber(L,damage_restored);p_lua_setfield(L,-2,"damage_restored");
    p_lua_pushnumber(L,(double)damage_calls);p_lua_setfield(L,-2,"damage_calls");
    p_lua_pushnumber(L,(double)damage_failures);p_lua_setfield(L,-2,"damage_failures");
    p_lua_pushnumber(L,contact_restored);p_lua_setfield(L,-2,"contact_restored");
    p_lua_pushnumber(L,(double)contact_calls);p_lua_setfield(L,-2,"contact_calls");
    p_lua_pushnumber(L,(double)contact_failures);p_lua_setfield(L,-2,"contact_failures");
    p_lua_pushnumber(L,(double)contact_properties_calls);p_lua_setfield(L,-2,"contact_properties_calls");
    p_lua_pushnumber(L,contact_properties_restored);p_lua_setfield(L,-2,"contact_properties_restored");
    p_lua_pushnumber(L,(double)shape_lifetime_calls);p_lua_setfield(L,-2,"shape_lifetime_calls");
    p_lua_pushnumber(L,agent_restored);p_lua_setfield(L,-2,"agent_restored");
    p_lua_pushnumber(L,(double)agent_calls);p_lua_setfield(L,-2,"agent_calls");
    p_lua_pushnumber(L,(double)agent_failures);p_lua_setfield(L,-2,"agent_failures");
    p_lua_pushnumber(L,ship_restored);p_lua_setfield(L,-2,"ship_restored");
    p_lua_pushnumber(L,(double)ship_calls);p_lua_setfield(L,-2,"ship_calls");
    p_lua_pushnumber(L,(double)ship_failures);p_lua_setfield(L,-2,"ship_failures");
    p_lua_pushnumber(L,params_calls);p_lua_setfield(L,-2,"params_calls");
    p_lua_pushnumber(L,weapon_restored);p_lua_setfield(L,-2,"weapon_restored");
    p_lua_pushnumber(L,(double)weapon_calls);p_lua_setfield(L,-2,"weapon_calls");
    p_lua_pushnumber(L,(double)weapon_failures);p_lua_setfield(L,-2,"weapon_failures");
    p_lua_pushnumber(L,weapon_registered);p_lua_setfield(L,-2,"weapon_registered");
    p_lua_pushnumber(L,params_restored);p_lua_setfield(L,-2,"params_restored");
    p_lua_pushnumber(L,(double)params_trace_calls);p_lua_setfield(L,-2,"params_trace_calls");
    p_lua_pushnumber(L,(double)params_trace_failures);p_lua_setfield(L,-2,"params_trace_failures");
    p_lua_pushnumber(L,nav_restored);p_lua_setfield(L,-2,"nav_restored");
    p_lua_pushnumber(L,(double)nav_calls);p_lua_setfield(L,-2,"nav_calls");
    p_lua_pushnumber(L,(double)nav_failures);p_lua_setfield(L,-2,"nav_failures");
    p_lua_pushnumber(L,nav_inits);p_lua_setfield(L,-2,"nav_inits");
    p_lua_pushnumber(L,velocity_restored);p_lua_setfield(L,-2,"velocity_restored");
    p_lua_pushnumber(L,(double)velocity_calls);p_lua_setfield(L,-2,"velocity_calls");
    p_lua_pushnumber(L,(double)velocity_failures);p_lua_setfield(L,-2,"velocity_failures");
    p_lua_pushnumber(L,attention_restored);p_lua_setfield(L,-2,"attention_restored");
    p_lua_pushnumber(L,(double)attention_calls);p_lua_setfield(L,-2,"attention_calls");
    p_lua_pushnumber(L,(double)attention_failures);p_lua_setfield(L,-2,"attention_failures");
    p_lua_pushnumber(L,attention_inits);p_lua_setfield(L,-2,"attention_inits");
    p_lua_pushnumber(L,mass_restored);p_lua_setfield(L,-2,"mass_restored");
    p_lua_pushnumber(L,(double)mass_calls);p_lua_setfield(L,-2,"mass_calls");
    p_lua_pushnumber(L,(double)mass_failures);p_lua_setfield(L,-2,"mass_failures");
    p_lua_pushnumber(L,death_restored);p_lua_setfield(L,-2,"death_restored");
    p_lua_pushnumber(L,(double)death_calls);p_lua_setfield(L,-2,"death_calls");
    p_lua_pushnumber(L,(double)death_failures);p_lua_setfield(L,-2,"death_failures");
    p_lua_pushnumber(L,bullet_restored);p_lua_setfield(L,-2,"bullet_restored");
    p_lua_pushnumber(L,(double)bullet_calls);p_lua_setfield(L,-2,"bullet_calls");
    p_lua_pushnumber(L,(double)bullet_created);p_lua_setfield(L,-2,"bullet_created");
    p_lua_pushnumber(L,(double)bullet_failures);p_lua_setfield(L,-2,"bullet_failures");
    p_lua_pushnumber(L,(double)bullet_unknown);p_lua_setfield(L,-2,"bullet_unknown");
    p_lua_pushnumber(L,(double)bullet_outside);p_lua_setfield(L,-2,"bullet_outside");
    p_lua_pushnumber(L,(double)bullet_unsupported);p_lua_setfield(L,-2,"bullet_unsupported");
    p_lua_pushnumber(L,shape_restored);p_lua_setfield(L,-2,"shape_restored");
    p_lua_pushnumber(L,(double)shape_calls);p_lua_setfield(L,-2,"shape_calls");
    p_lua_pushnumber(L,(double)shape_failures);p_lua_setfield(L,-2,"shape_failures");
    p_lua_pushnumber(L,shape_inits);p_lua_setfield(L,-2,"shape_inits");
    char init_totals[4096];int init_n=0;uint64_t extra_calls=0,dock_calls=0;
    for(unsigned i=0;i<ACTOR_CAPACITY;i++) if(actor_is_ship(i+1) || (shape_docking && actor_is_dock(i+1))) for(unsigned j=0;j<(actor_is_dock(i+1)?SHAPE_RECORDS:2u);j++) {
        if(j>=2 && !shape_extra[i-12][j-2].record) continue;
        init_n+=snprintf(init_totals+init_n,sizeof(init_totals)-(size_t)init_n,
            "%s%u/%u/%llu",init_n?",":"",i+1,j,(unsigned long long)shape_samples[i][j].init_total);
        if(j>=2) extra_calls+=shape_samples[i][j].total_calls;
        if(actor_is_dock(i+1)) dock_calls+=shape_samples[i][j].total_calls;
    }
    p_lua_pushlstring(L,init_totals,(size_t)init_n);p_lua_setfield(L,-2,"shape_init_totals");
    p_lua_pushnumber(L,shape_dock_registered);p_lua_setfield(L,-2,"shape_dock_registered");
    p_lua_pushnumber(L,shape_extra_registered);p_lua_setfield(L,-2,"shape_extra_registered");
    p_lua_pushnumber(L,shape_extra_replaced);p_lua_setfield(L,-2,"shape_extra_replaced");
    p_lua_pushnumber(L,(double)extra_calls);p_lua_setfield(L,-2,"shape_extra_calls");
    p_lua_pushnumber(L,(double)dock_calls);p_lua_setfield(L,-2,"shape_dock_calls");
    p_lua_pushnumber(L,(double)shape_forced_refreshes);p_lua_setfield(L,-2,"shape_forced_refreshes");
    /* Observation only: UI runs on MoveWorker here; never read another thread's
     TLS and never equate this stream with all RNG state in the engine. */
    void **slots=*(void***)((unsigned char*)NtCurrentTeb()+0x58);
    if(slots && slots[0]) {
        uint64_t rng=*(uint64_t*)((unsigned char*)slots[0]+0x318);char value[17];
        snprintf(value,sizeof(value),"%016llx",(unsigned long long)rng);
        p_lua_pushlstring(L,value,16);p_lua_setfield(L,-2,"rng");
    }
    return 1;
}
/* gate.runtime_ids_again(): before the runtime IDs are set (native_gate_again; lockstep_runtime_ids.h rid_again). */
/* gate.runtime_ids_again([2]): 2 = native_gate_again_evict (test only, lockstep_runtime_ids.h rid_again_evict). */
static int lua_runtime_ids_again(lua_State *L) {const int ok=!rid_mode || rid_again_on;if(ok) {rid_again_on=1;rid_again_evict=p_lua_tonumber(L,1)==2;}p_lua_pushnumber(L,ok);return 1;}
/* gate.spent(): 0 this DLL has had no session, 1 its one session is over, 2 it plays (native_gate_again: a second session in the same X4 takes another copy). */
static int lua_spent(lua_State *L) {p_lua_pushnumber(L,used?stats.active?2:1:0);return 1;}
/* gate.image_take(): once, before this copy patches X4 (native_gate_again); gate.unhook(): its session over, at X4's start menu, X4's
 * read-only sections back as they were, answers the ranges still differing (0 clean; -2 a session plays or none was played;
 * -3 X4's GetGameStartName() is not "startmenu"); gate.image_status(): the row with the RVAs restored and left.
 * lockstep_image_restore.h. */
static int lua_image_take(lua_State *L) {p_lua_pushnumber(L,imr_take((unsigned char*)GetModuleHandleW(NULL)));return 1;}
static int lua_unhook(lua_State *L) {p_lua_pushnumber(L,imr_unhook(used!=0,stats.active!=0,used && !stats.active?imr_at_start_menu():0));return 1;}
/* gate.again_state(): this copy's session flags (native_gate_again diagnostics): used, active, the stop reason, steps issued, boot mode/phase. */
static int lua_again_state(lua_State *L) {
    char s[160];const int n=snprintf(s,sizeof(s),"used=%d active=%d reason=%u issued=%llu boot=%d/%d",used,(int)stats.active,(unsigned)stats.reason,
        (unsigned long long)stats.issued,boot_mode,boot_phase);
    p_lua_pushlstring(L,s,n>0?(size_t)n:0u);return 1;
}
/* gate.again_clock_reset(): lockstep_speech_clock.h sclock_again_reset (native_gate_again, test only). */
/* Before this copy's start its image base is not set yet (verify()): the running X4's, for this call only. */
static int lua_again_clock_reset(lua_State *L) {
    unsigned char *const was=image;if(!image) image=(unsigned char*)GetModuleHandleW(NULL);
    const double r=GetCurrentThreadId()==ui_thread || !used?sclock_again_reset(used):-1;
    image=was;if(r>=0) gravidar_again_reused=1;p_lua_pushnumber(L,r);return 1;
}
/* gate.players_drop(): lockstep_pilot_slots.h pslot_drop_players, once this copy's session is over and X4 is at its start
 * menu (native_gate_again_release_players, test only); -2 otherwise. */
static int lua_players_drop(lua_State *L) {p_lua_pushnumber(L,used && !stats.active && imr_at_start_menu()==1?pslot_drop_players():-2);return 1;}
/* gate.again_values(): lockstep_again_values.h agv_take, once this copy's session is over and X4 is at its start menu
 * (native_gate_again): the first session's script values counted per kind and its groups detached; the row, or -2. */
static int lua_again_values(lua_State *L) {
    if(!(used && !stats.active && imr_at_start_menu()==1)) {p_lua_pushnumber(L,-2);return 1;}
    char s[1200];const int n=agv_take(s,sizeof(s));
    p_lua_pushlstring(L,s,n<=0?0u:(size_t)n<sizeof(s)?(size_t)n:sizeof(s)-1u);return 1;
}
/* gate.release(): once this copy's session is over and X4 is at its start menu with this copy's hooks out of X4's image
 * (gate.unhook answered 0: image=clean), its session buffers back to Windows (lockstep_mem_count.h memc_session_free:
 * the census items and created rows, the identity table and its indexes, the created-object tables) and its step-watch
 * thread ended. The DLL itself stays (pinned): its .data / .bss stay mapped. Nothing of this copy runs after its session
 * but the probe's again calls (spent, unhook, players_drop, again_values, again_state, image_status: none reads these
 * buffers): no hook (the image check), no thread (every thread the copy started has ended, else refused). The row:
 *   release=1 freed_mb= buffers= threads=0 virtual_mb=<still held> kept=<the regions of 1 MB or more still held, by
 *   source line> | release=done (again) | release=refused why=active|menu|image|threads:N|threads:unknown */
static int gate_release_done;static LONG64 gate_release_bytes;static unsigned gate_release_buffers;
static int gate_release(int used_now,int active_now,int menu,int image_clean,char *out,size_t capacity) {
    const char *why=NULL;char why_threads[32];
    if(gate_release_done) why="done";
    else if(!used_now || active_now) why="active";
    else if(menu!=1) why="menu";
    else if(!image_clean) why="image";
    if(!why) {
        swatch_stop();   /* the watch of this copy's session: the next copy arms its own */
        const int alive=memc_threads_alive();
        if(alive<0) why="threads:unknown";
        else if(alive) {snprintf(why_threads,sizeof(why_threads),"threads:%d",alive);why=why_threads;}
    }
    if(why && strcmp(why,"done")) return snprintf(out,capacity,"release=refused why=%s",why);
    if(!why) {gate_release_bytes=memc_session_free(&gate_release_buffers);gate_release_done=1;}
    char kept[600];LONG64 held=0;memc_sites_text(kept,sizeof(kept),8,&held);
    return snprintf(out,capacity,"release=%s freed_mb=%.1f buffers=%u threads=0 virtual_mb=%.1f sites_mb=%.1f lost=%u kept=%s",
        why?"done":"1",(double)gate_release_bytes/1048576.0,gate_release_buffers,(double)memc_virtual_live/1048576.0,(double)held/1048576.0,
        memc_session_lost,kept[0]?kept:"-");
}
static int lua_release(lua_State *L) {
    char s[900];
    const int n=gate_release(used!=0,stats.active!=0,used && !stats.active?imr_at_start_menu():0,imr_done && !imr_after.ranges,s,sizeof(s));
    p_lua_pushlstring(L,s,n<=0?0u:(size_t)n<sizeof(s)?(size_t)n:sizeof(s)-1u);return 1;
}
static int lua_image_status(lua_State *L) {char s[1400];const int n=imr_status(s,sizeof(s));p_lua_pushlstring(L,s,(size_t)n);return 1;}
static int lua_stop(lua_State *L) {p_lua_pushnumber(L,x4gate_stop());return 1;}
static __attribute__((noinline)) void sample_copy(void *dest,const void *source,size_t bytes) {memcpy(dest,source,bytes);}
static void (*volatile sample_copy_fn)(void *,const void *,size_t)=sample_copy;
/* native_gate_fast_reads, default off: small reads by a guarded copy (about 1 ns) instead of
 * ReadProcessMemory (about 255 ns, 10-15 thousand per tick in the play stack, most of them
 * on the pathing workers, all counting on one shared word). A fault costs about 1.2 us
 * instead of 0.2 us and fails the read the same way. Large reads, such as another
 * thread's stack with its guard page, stay system calls. reads= then counts only those. */
#define READ_LOCAL_FAST_MAX 4096u
static int read_local(const void *source,void *dest,size_t bytes) {
    if(read_local_fast && bytes<=READ_LOCAL_FAST_MAX) {
        if(!source) return 0;
        __try {sample_copy_fn(dest,source,bytes);}
        __except(GetExceptionCode()==EXCEPTION_ACCESS_VIOLATION || GetExceptionCode()==EXCEPTION_GUARD_PAGE?EXCEPTION_EXECUTE_HANDLER:EXCEPTION_CONTINUE_SEARCH) {return 0;}
        fp_patch_view(source,dest,bytes);return 1;
    }
    ++*(volatile uint64_t*)&read_local_calls;
    SIZE_T got=0;
    if(!source || !ReadProcessMemory(GetCurrentProcess(),source,dest,bytes,&got) || got!=bytes) return 0;
    fp_patch_view(source,dest,bytes);return 1;
}
/* The probe's per-tick samplers (gate.actor, gate.body, shield state) read ~1,300 times a
 * tick: a guarded copy instead of a ReadProcessMemory system call. A faulting read fails
 * the same way (clang's __try covers faults only inside calls: the copy goes through an
 * opaque pointer, as in lockstep_script_rng.h). */
static int sample_read(const void *source,void *dest,size_t bytes) {
    if(!source) return 0;
    __try {sample_copy_fn(dest,source,bytes);}
    __except(GetExceptionCode()==EXCEPTION_ACCESS_VIOLATION?EXCEPTION_EXECUTE_HANDLER:EXCEPTION_CONTINUE_SEARCH) {return 0;}
    fp_patch_view(source,dest,bytes);return 1;
}
/* count words as %08x each (lowercase), without a snprintf call per word; 0 when out is too small. */
static int hex_words(char *out,size_t capacity,const uint32_t *words,unsigned count) {
    static const char digits[]="0123456789abcdef";
    if(capacity<(size_t)count*8u+1u) {if(capacity) out[0]=0;return 0;}
    for(unsigned i=0;i<count;i++) for(unsigned j=0;j<8;j++) out[i*8u+j]=digits[(words[i]>>(28u-4u*j))&15u];
    out[count*8u]=0;return (int)(count*8u);
}
/* Diagnostic only: observe the actual navigation buffers before a UI transform
 * getter refreshes its cache. No raw pointers or instance IDs enter the output. */
static int actor_unavailable(lua_State *L,const char *stage,const void *detail) {
    uintptr_t value=(uintptr_t)detail,base=(uintptr_t)image;
    unsigned long long rva=value>=base && X4RB(base,value)<0x6fa9000 ? (unsigned long long)(X4RB(base,value)) : 0;
    char message[128];int n=snprintf(message,sizeof(message),"stage=%s detail_rva=%llx",stage,rva);
    p_lua_pushnil(L);p_lua_pushlstring(L,message,(size_t)n);return 2;
}
static int lua_dock_actor(lua_State *L,unsigned char *object,unsigned char *controller,double actor) {
    uint64_t hull,id;unsigned attention;char shield[192],dock[512],out[1024];
    if(!actor_number_is_ship(actor) || actor_components[(unsigned)actor-1]!=object ||
       !read_local(object+8,&id,8) || id!=actor_ids[(unsigned)actor-1] ||
       !dock_state_pins() || !dock_controller_state(controller,object,dock) ||
       !read_local(object+0x280,&hull,8) || !read_local(object+0x1ec,&attention,4) || !shield_state(object,shield))
        return actor_unavailable(L,"dock_state",NULL);
    double refresh=p_lua_tonumber(L,3);
    if(refresh!=0 && (refresh!=1 || !boot_mode || boot_phase!=3 || !shield_refresh_native(object) || !shield_state(object,shield))) {
        ++shield_refresh_failures;return actor_unavailable(L,"dock_shield",NULL);
    }
    int n=snprintf(out,sizeof(out),"attention=%u;hull_bits=%016llx;shield=%s;controller=dock;dock_state=%s",attention,(unsigned long long)hull,shield,dock);
    p_lua_pushlstring(L,out,(size_t)n);return 1;
}
static void *(*actor_find_override)(void *,uint64_t,unsigned); /* tests; NULL runs X4's lookup */
static int lua_actor(lua_State *L) {
    double number=p_lua_tonumber(L,1);
    if(!stats.active || GetCurrentThreadId()!=ui_thread || !isfinite(number) || number<1 || number>2199023255551.0 || floor(number)!=number ||
       !hash_ok(X4P(0xced70),32,"de126e38d2532250fc386f851f355cdb4812bf6b4507ace0549728e27505f268")) {return actor_unavailable(L,"guard",NULL);}
    typedef void *(*find_fn)(void *,uint64_t,unsigned);
    void *map=*(void**)(X4P(0x6cf1500));
    find_fn find=actor_find_override?actor_find_override:(find_fn)(X4P(0xced70));
    unsigned char *object=map?find(map,(uint64_t)number,4):NULL;
    unsigned char object_data[0x288],ctrl_data[0xc0];
    if(!sample_read(object,object_data,sizeof(object_data))) {return actor_unavailable(L,"object_read",NULL);}
    unsigned char *controller;memcpy(&controller,object_data+0x200,8);
    if(!sample_read(controller,ctrl_data,sizeof(ctrl_data))) {return actor_unavailable(L,"controller_read",NULL);}
    void *vtable;memcpy(&vtable,ctrl_data,8);
    double actor=p_lua_tonumber(L,2);
    if(snapshot_configured && actor>=1 && actor<=12 && floor(actor)==actor &&
       (!snapshot_actors[(unsigned)actor-1].enrolled || actor_components[(unsigned)actor-1]!=object ||
        actor_ids[(unsigned)actor-1]!=(uint64_t)number)) return actor_unavailable(L,"snapshot_enrollment",NULL);
    if(actor_number_is_ship(actor) && actor_role((unsigned)actor)==ACTOR_DYNAMIC_SHIP &&
       (!dynamic_ships[(unsigned)actor-ACTOR_DYNAMIC_FIRST].prepared_tick ||
        actor_components[(unsigned)actor-1]!=object || actor_ids[(unsigned)actor-1]!=(uint64_t)number))
        return actor_unavailable(L,"dynamic_enrollment",NULL);
    if(vtable==X4P(DOCK_CONTROLLER_VTABLE) || vtable==X4P(UNDOCK_CONTROLLER_VTABLE)) return lua_dock_actor(L,object,controller,actor);
    /* A stock slot's PlayerController derives from NavigationController: the fields read below
     * (+0x30 banks, +0x40 Agent, +0xc0 refresh) are the same ones on the same Agent. */
    int slot_controller=pslot_vtable_is_copy((uintptr_t)vtable);
    if(vtable!=X4P(0x2c51158) && !slot_controller) {return actor_unavailable(L,"controller_type",vtable);}
    unsigned char *slots;memcpy(&slots,ctrl_data+0x30,8);
    if(actor_number_is_ship(actor)) {
        actor_components[(unsigned)actor-1]=object;memcpy(&actor_ids[(unsigned)actor-1],object_data+8,8);
        if(gravidar_initial && !gravidar_register((unsigned)actor)) {finish(64);return actor_unavailable(L,"radar_registration",NULL);}
        if(agent_installed && slots) agent_samples[(unsigned)actor-1].agent=slots-0xad0;
        if(params_enabled && !params_done[(unsigned)actor-1]) {
            unsigned char *parameters;memcpy(&parameters,ctrl_data+0x40,8);
            unsigned write_index=*(unsigned*)(X4P(0x2f4b6f4));
            if(!slots || parameters!=slots-0xad0 || write_index>1 || !agent_identity((unsigned)actor-1,parameters) ||
               !params_once((params_fn)(X4P(0xea1e80)),(unsigned)actor,controller,parameters+write_index*0x1a0)) {
                finish(36);return actor_unavailable(L,"parameter_initialization",NULL);
            }
        }
    }
    int registered=0;
    if(flight_installed && actor_number_is_ship(actor)) registered=flight_register((unsigned)actor,slots);
    unsigned index=*(unsigned*)(X4P(0x38f4ee4));
    if(index>1) {return actor_unavailable(L,"state_index",NULL);}
    uint32_t state[2][24],cache[16];double hull;unsigned attention;
    for(unsigned i=0;i<2;i++) if(!sample_read(slots+i*0x1a0,state[i],sizeof(state[i]))) {return actor_unavailable(L,"state_read",NULL);}
    memcpy(cache,ctrl_data+0x60,sizeof(cache));memcpy(&hull,object_data+0x280,8);memcpy(&attention,object_data+0x1ec,4);
    char out[6144];int n=snprintf(out,sizeof(out),"attention=%u;hull=%.17g;index=%u;current=",attention,hull,index);
    n+=hex_words(out+n,sizeof(out)-(size_t)n,state[index],24);
    n+=snprintf(out+n,sizeof(out)-(size_t)n,";previous=");
    n+=hex_words(out+n,sizeof(out)-(size_t)n,state[1-index],24);
    n+=snprintf(out+n,sizeof(out)-(size_t)n,";cache=");
    n+=hex_words(out+n,sizeof(out)-(size_t)n,cache,16);
    uint64_t hull_bits;memcpy(&hull_bits,&hull,8);char shield[192];
    /* With canonical shields (native_gate_world_hash_shields) the sampled row reads a shield as the census does: a recharge
     * complete at this thread's time is value = max, time = 0. The stored fields are not kept in step: a shield bar on one
     * client's UI rewrites them there alone, and a hot joiner's HEALTH writes the canonical form (hjs1d: fixture actor 9's
     * full shield, time 7.06 on the session and 0 on the joiner, the digest's sample part apart from T+1 to 839). */
    double shield_now=0;const double *shield_at=NULL;
    {
        void **tls=*(void***)((unsigned char*)NtCurrentTeb()+0x58);
        if(shield_canonical && tls && tls[0] && read_local((unsigned char*)tls[0]+0x300,&shield_now,8) && isfinite(shield_now)) shield_at=&shield_now;
    }
    int shield_ok=shield_state_at(object,shield,shield_at);
    double refresh=p_lua_tonumber(L,3);
    if(refresh!=0) {
        if(refresh!=1 || !boot_mode || boot_phase!=3 || !actor_number_is_ship(actor) ||
           !shield_ok || !shield_refresh_native(object) || !shield_state_at(object,shield,shield_at)) {   /* the session's call: read again as the first */
            ++shield_refresh_failures;return actor_unavailable(L,"shield_refresh",NULL);
        }
    }
    n+=snprintf(out+n,sizeof(out)-(size_t)n,";hull_bits=%016llx;shield=%s",(unsigned long long)hull_bits,shield_ok?shield:"unavailable");
    if(flight_initial) {
        uint32_t angles[2];flight_sample *s=registered?&flight_samples[(unsigned)actor-1]:NULL;
        if(s && sample_read((unsigned char*)s->model+0x33c,angles,8)) {
            n+=snprintf(out+n,sizeof(out)-(size_t)n,";steering=%llu:%08x:%08x",(unsigned long long)s->init_generation,angles[0],angles[1]);
        } else {
            void *model,*model_vtable;
            uint64_t generation=(actor_number_is_ship(actor))?flight_samples[(unsigned)actor-1].init_generation:0;
            if(!slots || !sample_read(slots-0xad0+0xf10,&model,8)) {return actor_unavailable(L,"steering_model_read",NULL);}
            if(!model) n+=snprintf(out+n,sizeof(out)-(size_t)n,";steering=none:%llu",(unsigned long long)generation);
            else if(sample_read(model,&model_vtable,8)) {
                if(model_vtable==X4P(0x2c4f480)) n+=snprintf(out+n,sizeof(out)-(size_t)n,";steering=spline:%llu",(unsigned long long)generation);
                /* U::Path::LinearFlightControlModel: an NPC switches to it in some flight states (reg-tour17b: battle actor 1 at 2467). */
                else if(model_vtable==X4P(0x2c4f610)) n+=snprintf(out+n,sizeof(out)-(size_t)n,";steering=linear:%llu",(unsigned long long)generation);
                else if(slot_controller) n+=snprintf(out+n,sizeof(out)-(size_t)n,";steering=slot:%llu:%llx",(unsigned long long)generation,(unsigned long long)(X4R((unsigned char*)model_vtable)));
                else n+=snprintf(out+n,sizeof(out)-(size_t)n,";steering=unsupported:%llx",(unsigned long long)(X4R((unsigned char*)model_vtable)));
            }
            else {return actor_unavailable(L,"steering_type_read",NULL);}
        }
    }
    if(spline_installed) {
        void *model,*model_vtable;uint32_t values[4];
        if(!slots || !sample_read(slots-0xad0+0xf10,&model,8)) {return actor_unavailable(L,"spline_model_read",NULL);}
        if(model && !sample_read(model,&model_vtable,8)) {return actor_unavailable(L,"spline_type_read",NULL);}
        if(model && model_vtable==X4P(SPLINE_ENTRY)-0x70) {
            if(!spline_state(model,slots-0xad0,values)) {return actor_unavailable(L,"spline_state",model_vtable);}
            n+=snprintf(out+n,sizeof(out)-(size_t)n,";spline_state=%08x%08x%08x%08x",values[0],values[1],values[2],values[3]);
        } else n+=snprintf(out+n,sizeof(out)-(size_t)n,";spline_state=none");
    }
    if(agent_installed && actor_number_is_ship(actor) && agent_identity((unsigned)actor-1,slots-0xad0)) {
        unsigned char *agent=slots-0xad0;uint32_t limits[24];uint64_t stamp;
        for(unsigned j=0;j<3;j++) {
            unsigned offset=j*0x1a0;
            if(!sample_read(agent+offset,limits,sizeof(limits)) || !sample_read(agent+offset+0x178,&stamp,8)) break;
            n+=snprintf(out+n,sizeof(out)-(size_t)n,";limits%u=",j);
            n+=hex_words(out+n,sizeof(out)-(size_t)n,limits,24);
            n+=snprintf(out+n,sizeof(out)-(size_t)n,";stamp%u=%016llx",j,(unsigned long long)stamp);
        }
        unsigned char *role,*posts,*pilot,*controlled,skill_byte;uint64_t role_index;void *controlled_ship,*pilot_vtable;
        if(sample_read(X4P(0x38f4d00),&role,8) && sample_read(role+0x1b0,&role_index,8) && role_index<64 &&
           sample_read(object+0x418,&posts,8) && sample_read(posts+role_index*16+8,&pilot,8) &&
           sample_read(pilot+0x308,&controlled,8) && sample_read(controlled+role_index*8,&controlled_ship,8) && controlled_ship==object &&
           sample_read(pilot+0x3d6,&skill_byte,1) && sample_read(pilot,&pilot_vtable,8)) {
            n+=snprintf(out+n,sizeof(out)-(size_t)n,";pilot_piloting=%u;pilot_packed=%02x;pilot_vtable=%llx",skill_byte>>4,skill_byte,
                (unsigned long long)(X4R((unsigned char*)pilot_vtable)));
        }
    }
    /* Diagnostic only: the remaining state contains references, flags and
     * padding, so it must not enter the portable gameplay digest as raw bytes.
     * Capture it to distinguish late waypoint publication from physics drift. */
    uint64_t refresh_time;unsigned refresh_index;
    if(!sample_read(controller+0xc0,&refresh_time,8) || !sample_read(controller+0xc8,&refresh_index,4))
        return actor_unavailable(L,"navigation_refresh",NULL);
    n+=snprintf(out+n,sizeof(out)-(size_t)n,";nav_refresh=%016llx:%u",(unsigned long long)refresh_time,refresh_index);
    for(unsigned j=0;j<2;j++) {
        uint32_t tail[0x140/4];
        if(!sample_read(slots+(j?1-index:index)*0x1a0+0x60,tail,sizeof(tail))) return actor_unavailable(L,"state_tail",NULL);
        n+=snprintf(out+n,sizeof(out)-(size_t)n,";nav_tail%u=",j);
        n+=hex_words(out+n,sizeof(out)-(size_t)n,tail,0x140/4);
    }
    p_lua_pushlstring(L,out,(size_t)n);return 1;
}
static int lua_flight(lua_State *L) {
    double actor=p_lua_tonumber(L,1);
    if(!flight_installed || GetCurrentThreadId()!=ui_thread || !actor_number_is_ship(actor)) {p_lua_pushnil(L);return 1;}
    flight_sample *s=&flight_samples[(unsigned)actor-1];
    char out[8192];int n=snprintf(out,sizeof(out),"tick=%llu calls=%llu cheap=%llu applied_cheap=%llu dt=%08x rng_before=%016llx rng_after=%016llx before=",
        (unsigned long long)s->tick,(unsigned long long)s->calls,(unsigned long long)s->cheap,(unsigned long long)s->applied_cheap,s->dt,
        (unsigned long long)s->rng_before,(unsigned long long)s->rng_after);
    for(unsigned i=0;i<24;i++) n+=snprintf(out+n,sizeof(out)-(size_t)n,"%08x",s->before[i]);
    n+=snprintf(out+n,sizeof(out)-(size_t)n," after=");
    for(unsigned i=0;i<24;i++) n+=snprintf(out+n,sizeof(out)-(size_t)n,"%08x",s->after[i]);
    n+=snprintf(out+n,sizeof(out)-(size_t)n," behaviour=%llx model=",(unsigned long long)s->behaviour_rva);
    for(unsigned i=0;i<0x3a0/4;i++) n+=snprintf(out+n,sizeof(out)-(size_t)n,"%08x",s->model_before[i]);
    n+=snprintf(out+n,sizeof(out)-(size_t)n," limits=");
    for(unsigned i=0;i<0x60/4;i++) n+=snprintf(out+n,sizeof(out)-(size_t)n,"%08x",s->agent_limits[i]);
    n+=snprintf(out+n,sizeof(out)-(size_t)n," input=");
    for(unsigned i=0;i<0x1a0/4;i++) n+=snprintf(out+n,sizeof(out)-(size_t)n,"%08x",s->slot_before[i]);
    n+=snprintf(out+n,sizeof(out)-(size_t)n," params=");
    for(unsigned i=0;i<0x1a0/4;i++) n+=snprintf(out+n,sizeof(out)-(size_t)n,"%08x",s->params_before[i]);
    n+=snprintf(out+n,sizeof(out)-(size_t)n," time=%016llx tls_time=%016llx tls_view=%u flags=%u/%u",(unsigned long long)s->time_bits,
                (unsigned long long)s->tls_time,s->tls_view,(unsigned)s->last_cheap,(unsigned)s->last_player);
    n+=snprintf(out+n,sizeof(out)-(size_t)n," seq=%llu/%llu thread=%lu banks=%u/%u slot=%llx",(unsigned long long)s->seq_in,
                (unsigned long long)s->seq_out,(unsigned long)s->thread,s->bank_read,s->bank_write,(unsigned long long)s->slot_rel);
    p_lua_pushlstring(L,out,(size_t)n);return 1;
}
static int lua_spline(lua_State *L) {
    double actor=p_lua_tonumber(L,1);
    /* This getter reads only captured arrays. Keep the final sample available
     * after owned restoration, so sparse logging cannot hide the failed tick. */
    if((!spline_installed && !spline_restored) || GetCurrentThreadId()!=ui_thread || !isfinite(actor) || !actor_number_is_ship(actor)) {p_lua_pushnil(L);return 1;}
    spline_sample *s=&spline_samples[(unsigned)actor-1];char out[8192];
    int n=snprintf(out,sizeof(out),"tick=%llu calls=%llu cheap=%llu applied_cheap=%llu player=%llu dt=%08x time=%016llx",
        (unsigned long long)s->tick,(unsigned long long)s->calls,(unsigned long long)s->cheap,
        (unsigned long long)s->applied_cheap,(unsigned long long)s->player,s->dt,(unsigned long long)s->time);
    const uint32_t *blocks[]={s->model[0],s->model[1],s->slot[0],s->slot[1],s->params};
    const unsigned counts[]={0x4b0/4,0x4b0/4,0x1a0/4,0x1a0/4,0x1a0/4};
    const char *names[]={"model_before","model_after","before","after","params"};
    n+=snprintf(out+n,sizeof(out)-(size_t)n," waited=%llu",(unsigned long long)s->waited);
    n+=snprintf(out+n,sizeof(out)-(size_t)n," pending_before=%llu:%08x:%08x pending_after=%llu:%08x:%08x",
        (unsigned long long)s->pending_count[0],s->pending_status[0],s->pending_flags[0],
        (unsigned long long)s->pending_count[1],s->pending_status[1],s->pending_flags[1]);
    for(unsigned block=0;block<5;block++) {
        n+=snprintf(out+n,sizeof(out)-(size_t)n," %s=",names[block]);
        for(unsigned i=0;i<counts[block];i++) n+=snprintf(out+n,sizeof(out)-(size_t)n,"%08x",blocks[block][i]);
    }
    p_lua_pushlstring(L,out,(size_t)n);return 1;
}
static int lua_avoidance(lua_State *L) {
    double actor=p_lua_tonumber(L,1),phase=p_lua_tonumber(L,2);
    if(!flight_installed || GetCurrentThreadId()!=ui_thread || !actor_number_is_ship(actor) ||
       phase<0 || phase>1 || floor(phase)!=phase) {p_lua_pushnil(L);return 1;}
    flight_sample *s=&flight_samples[(unsigned)actor-1];unsigned p=(unsigned)phase;
    char out[FLIGHT_OBSTACLES*256+256];
    int n=snprintf(out,sizeof(out),"tick=%llu phase=%u time=%016llx count=%u failures=%llu entries=",
        (unsigned long long)s->tick,p,(unsigned long long)s->avoidance_time[p],s->avoidance_count[p],
        (unsigned long long)flight_failures);
    for(unsigned j=0;j<s->avoidance_count[p];j++)
        for(unsigned i=0;i<0x80/4;i++) n+=snprintf(out+n,sizeof(out)-(size_t)n,"%08x",s->avoidance[p][j][i]);
    p_lua_pushlstring(L,out,(size_t)n);return 1;
}
/* gate.nav_probes(actor): the fixture ship's obstacle probes as the avoidance reads them (0xecb4d0): the 18 probe ranges
 * (Agent+0x6e0), the read selector and both banks of 18 probe vectors (Agent+0x730, 0x120 each). Read only; the Linux
 * gate prints the same text (linux/gate_battle.h). PROBES rows with native_gate_probes_diag. */
static int lua_nav_probes(lua_State *L) {
    double actor=p_lua_tonumber(L,1);unsigned char *object,*controller=NULL,*agent=NULL;uint64_t id;
    uint32_t ranges[18],banks[2][72];unsigned index=0;
    if(!stats.active || GetCurrentThreadId()!=ui_thread || !actor_number_is_ship(actor) || !(object=actor_components[(unsigned)actor-1]) ||
       !read_local(object+8,&id,8) || id!=actor_ids[(unsigned)actor-1] || !read_local(object+0x200,&controller,8) || !controller ||
       !read_local(controller+0x40,&agent,8) || !agent || !read_local(X4P(0x38f4ee4),&index,4) ||
       !read_local(agent+0x6e0,ranges,sizeof(ranges)) || !read_local(agent+0x730,banks,sizeof(banks))) {p_lua_pushnil(L);return 1;}
    char out[2048];int n=snprintf(out,sizeof(out),"tick=%llu read=%u ranges=",(unsigned long long)stats.issued,index);
    for(unsigned i=0;i<18;i++) n+=snprintf(out+n,sizeof(out)-(size_t)n,"%08x",ranges[i]);
    for(unsigned b=0;b<2;b++) {
        n+=snprintf(out+n,sizeof(out)-(size_t)n," bank%u=",b);
        for(unsigned i=0;i<72;i++) n+=snprintf(out+n,sizeof(out)-(size_t)n,"%08x",banks[b][i]);
    }
    p_lua_pushlstring(L,out,(size_t)n);return 1;
}
static int lua_ai(lua_State *L) {
    double actor=p_lua_tonumber(L,1);
    if(!ai_installed || GetCurrentThreadId()!=ui_thread || !actor_number_is_ship(actor)) {p_lua_pushnil(L);return 1;}
    ai_sample *s=&ai_samples[(unsigned)actor-1];char out[512];
    int n=snprintf(out,sizeof(out),"tick=%llu calls=%llu script=%s pc=%llu next=%llu rng_before=%016llx rng_after=%016llx",
        (unsigned long long)s->tick,(unsigned long long)s->calls,s->script,(unsigned long long)s->pc_before,
        (unsigned long long)s->pc_after,(unsigned long long)s->rng_before,(unsigned long long)s->rng_after);
    p_lua_pushlstring(L,out,(size_t)n);return 1;
}
static int lua_agent(lua_State *L) {
    double actor=p_lua_tonumber(L,1);
    if(!agent_installed || GetCurrentThreadId()!=ui_thread || !actor_number_is_ship(actor)) {p_lua_pushnil(L);return 1;}
    agent_sample *s=&agent_samples[(unsigned)actor-1];char out[1024];
    int n=snprintf(out,sizeof(out),"tick=%llu calls=%llu cheap=%llu applied_cheap=%llu dt=%08x time=%016llx rng_before=%016llx rng_after=%016llx tls_time=%016llx tls_view=%u before=",
        (unsigned long long)s->tick,(unsigned long long)s->calls,(unsigned long long)s->cheap,(unsigned long long)s->applied_cheap,s->dt,
        (unsigned long long)s->time,(unsigned long long)s->rng_before,(unsigned long long)s->rng_after,(unsigned long long)s->tls_time,s->tls_view);
    for(unsigned i=0;i<24;i++) n+=snprintf(out+n,sizeof(out)-(size_t)n,"%08x",s->limits_before[i]);
    n+=snprintf(out+n,sizeof(out)-(size_t)n," after=");
    for(unsigned i=0;i<24;i++) n+=snprintf(out+n,sizeof(out)-(size_t)n,"%08x",s->limits_after[i]);
    p_lua_pushlstring(L,out,(size_t)n);return 1;
}
static int lua_ship(lua_State *L) {
    double actor=p_lua_tonumber(L,1);
    if(!ship_installed || GetCurrentThreadId()!=ui_thread || !actor_number_is_ship(actor)) {p_lua_pushnil(L);return 1;}
    ship_sample *s=&ship_samples[(unsigned)actor-1];char out[256];
    int n=snprintf(out,sizeof(out),"tick=%llu calls=%llu rng_before=%016llx rng_after=%016llx",(unsigned long long)s->tick,
        (unsigned long long)s->calls,(unsigned long long)s->rng_before,(unsigned long long)s->rng_after);
    p_lua_pushlstring(L,out,(size_t)n);return 1;
}
static int lua_register_weapon(lua_State *L) {
    double number=p_lua_tonumber(L,1),actor=p_lua_tonumber(L,2),slot=p_lua_tonumber(L,3);
    int ok=0;
    if(stats.active && weapon_installed && GetCurrentThreadId()==ui_thread && isfinite(number) && number>=1 &&
       number<=2199023255551.0 && floor(number)==number && actor_number_is_ship(actor) &&
       slot>=1 && slot<=WEAPON_SLOTS && floor(slot)==slot &&
       hash_ok(X4P(0xced70),32,"de126e38d2532250fc386f851f355cdb4812bf6b4507ace0549728e27505f268")) {
        typedef void *(*find_fn)(void *,uint64_t,unsigned);
        void *map=*(void**)(X4P(0x6cf1500));
        void *object=map?((find_fn)(X4P(0xced70)))(map,(uint64_t)number,4):NULL;
        ok=weapon_register(object,(uint64_t)number,(unsigned)actor,(unsigned)slot);
    }
    p_lua_pushnumber(L,ok);return 1;
}
static int lua_weapon(lua_State *L) {
    double actor=p_lua_tonumber(L,1),slot=p_lua_tonumber(L,2);
    if(!weapon_installed || GetCurrentThreadId()!=ui_thread || !actor_number_is_ship(actor) ||
       slot<1 || slot>WEAPON_SLOTS || floor(slot)!=slot) {p_lua_pushnil(L);return 1;}
    weapon_sample *s=&weapon_samples[(unsigned)actor-1][(unsigned)slot-1];char out[256];
    int n=snprintf(out,sizeof(out),"tick=%llu calls=%llu rng_before=%016llx rng_after=%016llx",(unsigned long long)s->tick,
        (unsigned long long)s->calls,(unsigned long long)s->rng_before,(unsigned long long)s->rng_after);
    p_lua_pushlstring(L,out,(size_t)n);return 1;
}
static int lua_params(lua_State *L) {
    double actor=p_lua_tonumber(L,1),ordinal=p_lua_tonumber(L,2);
    if(!params_installed || GetCurrentThreadId()!=ui_thread || !actor_number_is_ship(actor) ||
       ordinal<0 || ordinal>PARAMS_TRACE_MAX || floor(ordinal)!=ordinal) {p_lua_pushnil(L);return 1;}
    params_trace *trace=&params_traces[(unsigned)actor-1];unsigned count=trace->tick==stats.issued?trace->count:0;
    if(ordinal==0) {p_lua_pushnumber(L,count);return 1;}
    if(ordinal>count) {p_lua_pushnil(L);return 1;}
    params_record *r=&trace->records[(unsigned)ordinal-1];char out[768];
    int n=snprintf(out,sizeof(out),"tick=%llu source=%llx destination=%d base=%u time=%016llx view=%u rng_before=%016llx rng_after=%016llx flags=%02x%02x%02x%02x values=",
        (unsigned long long)trace->tick,(unsigned long long)r->source,r->destination,r->base,(unsigned long long)r->time,r->view,
        (unsigned long long)r->rng_before,(unsigned long long)r->rng_after,r->flags[0],r->flags[1],r->flags[2],r->flags[3]);
    for(unsigned i=0;i<24;i++) n+=snprintf(out+n,sizeof(out)-(size_t)n,"%08x",r->values[i]);
    p_lua_pushlstring(L,out,(size_t)n);return 1;
}
static int lua_nav(lua_State *L) {
    double actor=p_lua_tonumber(L,1);
    if(!nav_installed || GetCurrentThreadId()!=ui_thread || !actor_number_is_ship(actor)) {p_lua_pushnil(L);return 1;}
    nav_sample *s=&nav_samples[(unsigned)actor-1];char out[512];
    int n=snprintf(out,sizeof(out),"tick=%llu calls=%llu time=%016llx deadline_before=%016llx deadline_after=%016llx initialized=%u rng_before=%016llx rng_after=%016llx",
        (unsigned long long)s->tick,(unsigned long long)s->calls,(unsigned long long)s->time,(unsigned long long)s->deadline_before,
        (unsigned long long)s->deadline_after,s->initialized,(unsigned long long)s->rng_before,(unsigned long long)s->rng_after);
    p_lua_pushlstring(L,out,(size_t)n);return 1;
}
static int lua_velocity(lua_State *L) {
    double actor=p_lua_tonumber(L,1),ordinal=p_lua_tonumber(L,2);
    if(!velocity_installed || GetCurrentThreadId()!=ui_thread || !actor_number_is_ship(actor) ||
       ordinal<0 || ordinal>VELOCITY_MAX || floor(ordinal)!=ordinal) {p_lua_pushnil(L);return 1;}
    velocity_trace *trace=&velocity_traces[(unsigned)actor-1];unsigned count=trace->tick==stats.issued?trace->count:0;
    if(ordinal==0) {p_lua_pushnumber(L,count);return 1;}
    if(ordinal>count) {p_lua_pushnil(L);return 1;}
    velocity_record *r=&trace->records[(unsigned)ordinal-1];char out[512];
    int n=snprintf(out,sizeof(out),"tick=%llu source=%llx time=%016llx input=",(unsigned long long)trace->tick,
        (unsigned long long)r->source,(unsigned long long)r->time);
    for(unsigned i=0;i<8;i++) n+=snprintf(out+n,sizeof(out)-(size_t)n,"%08x",r->input[i]);
    n+=snprintf(out+n,sizeof(out)-(size_t)n," before=");
    for(unsigned i=0;i<8;i++) n+=snprintf(out+n,sizeof(out)-(size_t)n,"%08x",r->before[i]);
    n+=snprintf(out+n,sizeof(out)-(size_t)n," after=");
    for(unsigned i=0;i<8;i++) n+=snprintf(out+n,sizeof(out)-(size_t)n,"%08x",r->after[i]);
    p_lua_pushlstring(L,out,(size_t)n);return 1;
}
static int lua_body(lua_State *L) {
    double actor=p_lua_tonumber(L,1),which=p_lua_tonumber(L,2);char out[1024];uint64_t id;
    if(!stats.active || GetCurrentThreadId()!=ui_thread || !actor_number_is_ship(actor) ||
       which<0 || which>1 || floor(which)!=which) {p_lua_pushnil(L);return 1;}
    unsigned i=(unsigned)actor-1;unsigned char *object=actor_components[i];
    if(!object || !read_local(object+8,&id,8) || id!=actor_ids[i] || !body_state(object,(unsigned)which,out)) {p_lua_pushnil(L);return 1;}
    p_lua_pushlstring(L,out,strlen(out));return 1;
}
/* gate.body1_mass_census(): lockstep_body_mass.h over the BodyManager behind the first bound ship's first record (all
 * bodies, not only the fixture's); read only, a verify for the Linux gate's native_gate_body1_mass. */
static int lua_body1_mass_census(lua_State *L) {
    unsigned char *manager=NULL;body_mass_census_t census;char out[256];
    if(!stats.active || GetCurrentThreadId()!=ui_thread) {p_lua_pushnil(L);return 1;}
    for(unsigned actor=1;actor<=ACTOR_CAPACITY && !manager;actor++) {
        unsigned char *object=actor_components[actor-1],*record=NULL;uint64_t id=0;
        if(!actor_is_ship(actor) || !object || !read_local(object+8,&id,8) || id!=actor_ids[actor-1] ||
           !sample_read(object+0x260,&record,8) || !record) continue;
        manager=body_mass_manager(sample_read,object,record,0x1b8u);
    }
    if(!manager || !body_mass_census(sample_read,manager,&census)) {p_lua_pushnil(L);return 1;}
    int n=body_mass_census_text(&census,out,sizeof(out));
    p_lua_pushlstring(L,out,(size_t)n);return 1;
}
static int lua_shape(lua_State *L) {
    double actor=p_lua_tonumber(L,1),which=p_lua_tonumber(L,2);
    if(!shape_installed || GetCurrentThreadId()!=ui_thread || !isfinite(actor) || actor<1 || actor>ACTOR_CAPACITY || floor(actor)!=actor || (!actor_is_ship((unsigned)actor) && !(shape_docking && actor_is_dock((unsigned)actor))) ||
       which<0 || which>(actor_is_dock((unsigned)actor)?SHAPE_RECORDS-1:1) || floor(which)!=which) {p_lua_pushnil(L);return 1;}
    if(which>=2 && !shape_extra[(unsigned)actor-13][(unsigned)which-2].record) {p_lua_pushnil(L);return 1;}
    shape_sample *s=&shape_samples[(unsigned)actor-1][(unsigned)which];char out[768];
    int n=snprintf(out,sizeof(out),"tick=%llu calls=%llu time=%016llx flag=%u due_before=%016llx due_after=%016llx initialized=%u rng_before=%016llx rng_after=%016llx init_total=%llu last_init=%llu",
        (unsigned long long)s->tick,(unsigned long long)s->calls,(unsigned long long)s->time,s->flag,(unsigned long long)s->due_before,
        (unsigned long long)s->due_after,s->initialized,(unsigned long long)s->rng_before,(unsigned long long)s->rng_after,
        (unsigned long long)s->init_total,(unsigned long long)s->last_init);
    if(actor_is_dock((unsigned)actor)) n+=snprintf(out+n,sizeof(out)-(size_t)n," component_id=%llx native_due_after=%016llx forced=%u",
        (unsigned long long)shape_dock_ids[(unsigned)actor-13],(unsigned long long)s->native_due_after,s->forced);
    if(which>=2) n+=snprintf(out+n,sizeof(out)-(size_t)n," scene=%u layer=%u body_id=%08x total_calls=%llu replaced=%u",
        ((unsigned)which-2)/5,((unsigned)which-2)%5,shape_extra[(unsigned)actor-13][(unsigned)which-2].body_id,
        (unsigned long long)s->total_calls,shape_extra[(unsigned)actor-13][(unsigned)which-2].replaced);
    p_lua_pushlstring(L,out,(size_t)n);return 1;
}
static int lua_register_dock_collider(lua_State *L) {
    double slot=p_lua_tonumber(L,1),anchor=p_lua_tonumber(L,2),object=p_lua_tonumber(L,3);int ok=0;
    if(stats.active && boot_phase==3 && shape_docking && wire_pair() && GetCurrentThreadId()==ui_thread &&
       isfinite(slot) && slot>=1 && slot<=2 && floor(slot)==slot &&
       isfinite(anchor) && anchor>=1 && anchor<=2199023255551.0 && floor(anchor)==anchor &&
       isfinite(object) && object>=1 && object<=2199023255551.0 && floor(object)==object) {
        typedef void *(*find_fn)(void *,uint64_t,unsigned);
        void *map=*(void**)(X4P(0x6cf1500));find_fn find=(find_fn)(X4P(0xced70));
        if(map) ok=shape_bind_dock((unsigned)slot,find(map,(uint64_t)anchor,4),find(map,(uint64_t)object,4));
    }
    p_lua_pushnumber(L,ok);return 1;
}
static int lua_shape_lifetime(lua_State *L) {
    double ordinal=p_lua_tonumber(L,1);
    if(GetCurrentThreadId()!=ui_thread || !isfinite(ordinal) || ordinal<0 ||
       floor(ordinal)!=ordinal || ordinal>shape_lifetime_count) {p_lua_pushnil(L);return 1;}
    if(ordinal==0) {p_lua_pushnumber(L,shape_lifetime_count);return 1;}
    shape_lifetime *e=&shape_lifetimes[(unsigned)ordinal-1];char out[384];
    int n=snprintf(out,sizeof(out),"tick=%llu ordinal=%llu id=%u which=%u seen=%u initialized=%u due_before=%016llx before=%u:%llx:%llx:%08x:%016llx after=%u:%llx:%llx:%08x:%016llx",
        (unsigned long long)e->tick,(unsigned long long)e->ordinal,e->actor,e->which,e->seen,e->initialized,
        (unsigned long long)e->due_before,e->before.present,(unsigned long long)(uintptr_t)e->before.record,
        (unsigned long long)(uintptr_t)e->before.holder,e->before.body_id,(unsigned long long)e->before.holder_id,e->after.present,
        (unsigned long long)(uintptr_t)e->after.record,(unsigned long long)(uintptr_t)e->after.holder,e->after.body_id,(unsigned long long)e->after.holder_id);
    p_lua_pushlstring(L,out,(size_t)n);return 1;
}
static int lua_shape_lifetime_clear(lua_State *L) {
    int ok=GetCurrentThreadId()==ui_thread;if(ok) shape_lifetime_count=0;p_lua_pushnumber(L,ok);return 1;
}
static int lua_bullet(lua_State *L) {
    double ordinal=p_lua_tonumber(L,1);
    if(GetCurrentThreadId()!=ui_thread || !isfinite(ordinal) || ordinal<0 || floor(ordinal)!=ordinal) {p_lua_pushnil(L);return 1;}
    if(ordinal==0) {p_lua_pushnumber(L,bullet_event_count);return 1;}
    if(ordinal>bullet_event_count) {p_lua_pushnil(L);return 1;}
    bullet_event *e=&bullet_events[(unsigned)ordinal-1];char out[512];
    int n=snprintf(out,sizeof(out),"id=%u slot=%u tick=%llu spawn=%llu call=%llu created=%u rng_before=%016llx rng_after=%016llx check_before=%016llx check_after=%016llx hits_before=%d hits_after=%d",
        e->actor,e->slot,(unsigned long long)e->tick,(unsigned long long)e->spawn,(unsigned long long)e->call,e->created,
        (unsigned long long)e->before,(unsigned long long)e->after,(unsigned long long)e->check_before,
        (unsigned long long)e->check_after,e->hits_before,e->hits_after);
    p_lua_pushlstring(L,out,(size_t)n);return 1;
}
static int lua_bullet_clear(lua_State *L) {
    int ok=GetCurrentThreadId()==ui_thread;if(ok) bullet_event_count=0;
    p_lua_pushnumber(L,ok);return 1;
}
static int lua_death(lua_State *L) {
    double ordinal=p_lua_tonumber(L,1);
    if(GetCurrentThreadId()!=ui_thread || !isfinite(ordinal) || ordinal<0 || floor(ordinal)!=ordinal) {p_lua_pushnil(L);return 1;}
    if(ordinal==0) {p_lua_pushnumber(L,death_event_count);return 1;}
    if(ordinal>death_event_count) {p_lua_pushnil(L);return 1;}
    death_event *e=&death_events[(unsigned)ordinal-1];char out[256];
    int n=snprintf(out,sizeof(out),"id=%u tick=%llu call=%llu reason=%u time=%016llx rng_before=%016llx rng_after=%016llx",
        e->actor,(unsigned long long)e->tick,(unsigned long long)e->call,e->reason,(unsigned long long)e->time,
        (unsigned long long)e->before,(unsigned long long)e->after);
    p_lua_pushlstring(L,out,(size_t)n);return 1;
}
static int lua_death_clear(lua_State *L) {
    int ok=GetCurrentThreadId()==ui_thread;if(ok) death_event_count=0;
    p_lua_pushnumber(L,ok);return 1;
}
static int lua_mass(lua_State *L) {
    double ordinal=p_lua_tonumber(L,1);
    if(GetCurrentThreadId()!=ui_thread || !isfinite(ordinal) || ordinal<0 || floor(ordinal)!=ordinal) {p_lua_pushnil(L);return 1;}
    if(ordinal==0) {p_lua_pushnumber(L,mass_event_count);return 1;}
    if(ordinal>mass_event_count) {p_lua_pushnil(L);return 1;}
    mass_event *e=&mass_events[(unsigned)ordinal-1];char out[512];
    int n=snprintf(out,sizeof(out),"id=%u which=%u tick=%llu source=%llx update_mass=%u activate=%u body_id=%08x before=",
        e->actor,e->which,(unsigned long long)e->tick,(unsigned long long)e->source,e->update_mass,e->activate,e->id);
    for(unsigned i=0;i<8;i++) n+=snprintf(out+n,sizeof(out)-(size_t)n,"%08x",e->before[i]);
    n+=snprintf(out+n,sizeof(out)-(size_t)n," after=");
    for(unsigned i=0;i<8;i++) n+=snprintf(out+n,sizeof(out)-(size_t)n,"%08x",e->after[i]);
    n+=snprintf(out+n,sizeof(out)-(size_t)n," stack=");
    for(unsigned i=0;i<8;i++) n+=snprintf(out+n,sizeof(out)-(size_t)n,"%s%x",i?",":"",e->stack[i]);
    p_lua_pushlstring(L,out,(size_t)n);return 1;
}
static int lua_mass_clear(lua_State *L) {
    int ok=GetCurrentThreadId()==ui_thread;if(ok) mass_event_count=0;
    p_lua_pushnumber(L,ok);return 1;
}
static int lua_interrupt(lua_State *L) {
    double ordinal=p_lua_tonumber(L,1);
    if(GetCurrentThreadId()!=ui_thread || !isfinite(ordinal) || ordinal<0 || floor(ordinal)!=ordinal) {p_lua_pushnil(L);return 1;}
    if(ordinal==0) {p_lua_pushnumber(L,interrupt_count);return 1;}
    if(ordinal>interrupt_count) {p_lua_pushnil(L);return 1;}
    interrupt_sample *e=&interrupt_samples[(unsigned)ordinal-1];char out[640];
    snprintf(out,sizeof(out),"tick=%llu ordinal=%llu actor=%u kind=%u event=%x flags=%x/%x script=%s pc=%llu range=%llu/%llu mode=%u rng=%016llx/%016llx values=%x:%016llx,%x:%016llx result=%llx",
        (unsigned long long)e->tick,(unsigned long long)e->ordinal,e->actor,e->kind,e->event,e->flags_before,e->flags_after,e->script,
        (unsigned long long)e->pc,(unsigned long long)e->begin,(unsigned long long)e->end,e->mode,
        (unsigned long long)e->rng_before,(unsigned long long)e->rng_after,e->types[0],(unsigned long long)e->values[0],e->types[1],(unsigned long long)e->values[1],(unsigned long long)e->result);
    p_lua_pushlstring(L,out,strlen(out));return 1;
}
/* gate.play_mode(): native_gate_play_mode, before the boot. */
static int lua_play_mode(lua_State *L) {gate_play_mode=1;p_lua_pushnumber(L,1);return 1;}
/* gate.unowned(): the first gate_sites_owned term that failed at a stop with reason 3, else nil. */
static int lua_unowned(lua_State *L) {if(gate_unowned_detail) p_lua_pushlstring(L,gate_unowned_detail,strlen(gate_unowned_detail));else p_lua_pushnil(L);return 1;}
/* gate.npc_action_rows(): native_gate_npc_lifecycle, something drains the NPC action rows. */
static int lua_npc_action_rows(lua_State *L) {npc_action_rows=1;p_lua_pushnumber(L,1);return 1;}
static int lua_interrupt_faults(lua_State *L) {
    char out[1024];int n=accept_ui()?ifault_status(out,sizeof(out)):0;
    if(n) p_lua_pushlstring(L,out,(size_t)n);else p_lua_pushnil(L);return 1;
}
static int lua_interrupt_fault_row(lua_State *L) {
    double index=p_lua_tonumber(L,1);char out[256];int n=0;
    if(accept_ui() && isfinite(index) && index>=0 && index<IFAULT_RING && floor(index)==index) n=ifault_row((uint64_t)index,out,sizeof(out));
    if(n) p_lua_pushlstring(L,out,(size_t)n);else p_lua_pushnil(L);return 1;
}
/* economy_load_rng(): the economy schedule each container gets from the save, keyed (lockstep_economy_load.h). */
static int lua_economy_load_rng(lua_State *L) {p_lua_pushnumber(L,eco_arm());return 1;}
static int lua_economy_load_rng_status(lua_State *L) {
    char out[384];out[0]=0;int n=srow_done("economy_load_rng_status",out,sizeof(out),accept_ui()?eco_status(out,sizeof(out)):0);
    if(n) p_lua_pushlstring(L,out,(size_t)n);else p_lua_pushnil(L);return 1;
}
/* load_steer(mode): 1 on, 2 observe: the steering behaviours a save builds draw from a keyed word (lockstep_load_steer.h).
 * load_steer_status(), load_steer_row(i): the load's drawing calls. */
static int lua_load_steer(lua_State *L) {
    double mode=p_lua_tonumber(L,1);
    p_lua_pushnumber(L,accept_ui() && (mode==1 || mode==2) && lstr_arm((int)mode));return 1;
}
static int lua_load_steer_status(lua_State *L) {
    char out[384];out[0]=0;int n=srow_done("load_steer_status",out,sizeof(out),accept_ui()?lstr_status(out,sizeof(out)):0);
    if(n) p_lua_pushlstring(L,out,(size_t)n);else p_lua_pushnil(L);return 1;
}
static int lua_load_steer_row(lua_State *L) {
    double index=p_lua_tonumber(L,1);char out[512];int n=0;
    if(accept_ui() && isfinite(index) && index>=0 && index<LSTR_ROWS && floor(index)==index) n=lstr_row_text((unsigned)index,out,sizeof(out));
    if(n) p_lua_pushlstring(L,out,(size_t)n);else p_lua_pushnil(L);return 1;
}
/* load_keys(mode): 1 on, 2 observe: every object a save loads draws from a word keyed for it (lockstep_load_keys.h).
 * load_keys_status(), load_keys_row(i): the load's drawing scopes. */
static int lua_load_keys(lua_State *L) {
    double mode=p_lua_tonumber(L,1);
    p_lua_pushnumber(L,accept_ui() && (mode==1 || mode==2) && lkey_arm((int)mode));return 1;
}
static int lua_load_keys_status(lua_State *L) {
    char out[640];out[0]=0;int n=srow_done("load_keys_status",out,sizeof(out),accept_ui()?lkey_status(out,sizeof(out)):0);
    if(n) p_lua_pushlstring(L,out,(size_t)n);else p_lua_pushnil(L);return 1;
}
static int lua_load_keys_row(lua_State *L) {
    double index=p_lua_tonumber(L,1);char out[512];int n=0;
    if(accept_ui() && isfinite(index) && index>=0 && index<LKEY_ROWS && floor(index)==index) n=lkey_row_text((unsigned)index,out,sizeof(out));
    if(n) p_lua_pushlstring(L,out,(size_t)n);else p_lua_pushnil(L);return 1;
}
/* build_rows(): who gets built, in the order it is decided (lockstep_build_rows.h). */
static int lua_build_rows(lua_State *L) {p_lua_pushnumber(L,br_arm());return 1;}
static int lua_build_rows_status(lua_State *L) {
    char out[384];int n=accept_ui()?br_status(out,sizeof(out)):0;
    if(n) p_lua_pushlstring(L,out,(size_t)n);else p_lua_pushnil(L);return 1;
}
static int lua_build_rows_row(lua_State *L) {
    double index=p_lua_tonumber(L,1);char out[2048];int n=0;
    if(accept_ui() && isfinite(index) && index>=0 && index<9007199254740992.0 && floor(index)==index) n=br_row((uint64_t)index,out,sizeof(out));
    if(n) p_lua_pushlstring(L,out,(size_t)n);else p_lua_pushnil(L);return 1;
}
static int lua_flight_faults(lua_State *L) {
    char out[512];int n=accept_ui()?flight_fault_status(out,sizeof(out)):0;
    if(n) p_lua_pushlstring(L,out,(size_t)n);else p_lua_pushnil(L);return 1;
}
static int lua_flight_fault_row(lua_State *L) {
    double index=p_lua_tonumber(L,1);char out[256];int n=0;
    if(accept_ui() && isfinite(index) && index>=0 && index<FLIGHT_FAULT_RING && floor(index)==index) n=flight_fault_row((uint64_t)index,out,sizeof(out));
    if(n) p_lua_pushlstring(L,out,(size_t)n);else p_lua_pushnil(L);return 1;
}
/* What the row tables lost, from any module: never a reason to stop, always worth seeing. */
static int lua_observer_status(lua_State *L) {
    char out[384];int n=snprintf(out,sizeof(out),"play_mode=%d interrupt=%llu step=%llu nested=%llu npc=%llu radar=%llu radar_unreadable=%llu bullet=%llu death=%llu shape=%llu contacts_truncated=%llu",
        gate_play_mode,(unsigned long long)interrupt_dropped,(unsigned long long)interrupt_step_dropped,(unsigned long long)nested_action_dropped,(unsigned long long)npc_action_dropped,
        (unsigned long long)radar_dropped,(unsigned long long)radar_unreadable,(unsigned long long)bullet_dropped,(unsigned long long)death_dropped,
        (unsigned long long)shape_lifetime_dropped,(unsigned long long)gravidar_contacts_truncated);
    if(n>0 && (size_t)n<sizeof(out)) p_lua_pushlstring(L,out,(size_t)n);else p_lua_pushnil(L);return 1;
}
static int lua_interrupt_clear(lua_State *L) {
    int ok=GetCurrentThreadId()==ui_thread;if(ok) interrupt_count=0;
    p_lua_pushnumber(L,ok);return 1;
}
static int lua_world_watch(lua_State *L) {
    size_t size=0;const char *text=p_lua_tolstring(L,1,&size);
    p_lua_pushnumber(L,accept_ui() && world_hash_watch_add(text,size));return 1;
}
#include "lockstep_world_trace_lua.h"
#include "lockstep_world_queue_lua.h"
#include "lockstep_world_wait_lua.h"
#include "lockstep_world_action_lua.h"
#include "lockstep_world_values_lua.h"
#include "lockstep_world_find_rng_lua.h"
#include "lockstep_world_position_lua.h"
#include "lockstep_world_safe_position_lua.h"
#include "lockstep_world_position_rng_lua.h"
#include "lockstep_transition_lua.h"
#include "lockstep_player_origin_lua.h"
#include "lockstep_player_getup_lua.h"
#include "lockstep_pilot_inputs_lua.h"
#include "lockstep_motion_digest_lua.h"   /* gate.motion_digest, _status, _rows */
#include "lockstep_pilot_hud_zone_lua.h"   /* gate.pilot_present_hud_zone (lockstep_pilot_hud_zone.h) */
#include "lockstep_pilot_transit_lua.h"    /* gate.pilot_present_transit (lockstep_pilot_transit.h) */
#include "lockstep_ui_replay_lua.h"
#include "lockstep_ui_guard_lua.h"
#include "lockstep_ui_build_lua.h"
#include "lockstep_ui_missions_lua.h"
#include "lockstep_ui_trade_lua.h"
#include "lockstep_ui_faction_lua.h"
#include "lockstep_ui_inventory_lua.h"
#include "lockstep_player_settings_lua.h"   /* native_gate_player_settings_per_slot */
#include "lockstep_pilot_predict_lua.h"
#include "lockstep_own_predict_hud.h"
#include "lockstep_own_throttle.h"   /* the own ship's throttle, boost and travel drive at once (native_gate_own_throttle) */
#include "lockstep_render_stats.h"     /* gate.render_stats: X4's render and effect counters, read only (tools/dev/render_parity.py) */
#include "lockstep_sound_census.h"     /* gate.sound_census: X4's playing voices and their gains, read only (render_parity's rp_sound) */
#include "lockstep_player_colours.h"   /* every other player in its own colour: HUD brackets, radar, map (native_gate_player_colours) */
#include "lockstep_mode_tint.h"   /* a player 2..N's own mode tint on its own screen (gate.mode_tint) */
/* gate.mode_tint(activity): this client's own slot's mode tint (1 travel, 2 long-range scan, 3 scan, 0 X4's reset), 1 done;
 * gate.mode_tint_look(): the cockpit tint as drawn and the counts (lockstep_mode_tint.h). */
static int lua_mode_tint(lua_State *L) {
    const double a=p_lua_tonumber(L,1);
    p_lua_pushnumber(L,isfinite(a) && floor(a)==a && a>=0 && a<MTINT_MODES?mtint_apply((int)a):0);return 1;
}
static int lua_mode_tint_look(lua_State *L) {char out[256];int n=mtint_look(out,sizeof(out));p_lua_pushlstring(L,out,(size_t)(n>0?n:0));return 1;}
#include "lockstep_hud_events.h"   /* X4's HUD scripts set up again for a player 2..N on its own screen (gate.hud_event) */
/* gate.hud_event(kind): 1 weaponGroupChanged, 2 teleportSucceeded; 1 queued. gate.hud_event_status(): the counts. */
static int lua_hud_event(lua_State *L) {
    const double kind=p_lua_tonumber(L,1);
    p_lua_pushnumber(L,kind==1 || kind==2?hudev_raise((int)kind):0);return 1;
}
/* gate.hud_mission(): X4's HUD looks at the active mission again (lockstep_hud_events.h); 1 told. Every client, one tick. */
static int lua_hud_mission(lua_State *L) {p_lua_pushnumber(L,accept_ui()?hudev_mission():0);return 1;}
static int lua_hud_event_status(lua_State *L) {char out[160];int n=hudev_status(out,sizeof(out));p_lua_pushlstring(L,out,(size_t)(n>0?n:0));return 1;}
#include "lockstep_hud_boxes.h"   /* the HUD's boxes moved to every drawn frame's projections (native_gate_hud_boxes) */
#include "lockstep_pilot_aim.h"         /* gun aim per player: each slot's manual aim on its leased guns (native_gate_pilot_aim) */
#include "lockstep_pilot_aim_present.h" /* this client's own guns drawn at its latest aim (native_gate_pilot_aim_present) */
#include "lockstep_own_predict_lua.h"
#include "lockstep_own_solver_lua.h"
#include "lockstep_own_throttle_lua.h"
#include "lockstep_virtual_players_lua.h"
#include "lockstep_hit_native_lua.h"
#include "lockstep_join_lua.h"       /* hot join (lockstep_join.h) */
/* gate.save_arm(T, save_folder[, drop[, raw[, level]]]): lockstep_periodic_save.h (native_gate_save_every; raw 1: without X4's
 * compression; raw 2: X4 writes the XML and the job gzips it off the step where the volume suits it, else the level; level 1-9:
 * X4's deflate level for the save). */
static int lua_save_arm(lua_State *L) {
    const double tick=p_lua_tonumber(L,1),drop=p_lua_tonumber(L,3),raw=p_lua_tonumber(L,4),level=p_lua_tonumber(L,5);
    const char *folder=p_lua_tolstring(L,2,NULL);int ok=0;
    if(isfinite(tick) && floor(tick)==tick && tick>0 && tick<=4294967295.0 && (!isfinite(drop) || (floor(drop)==drop && drop>=0 && drop<tick)))
        ok=psave_arm((uint64_t)tick,folder,isfinite(drop)?(uint64_t)drop:0,isfinite(raw) && (raw==1 || raw==2)?(int)raw:0,
                     isfinite(level) && floor(level)==level && level>=1 && level<=9?(int)level:0);
    if(ok) areaj_window_at((uint64_t)tick,stats.issued);   /* no area job in flight over the save (lockstep_area_jobs.h) */
    p_lua_pushnumber(L,ok);return 1;
}
/* gate.save_file([T]) / gate.save_result([T]): save T's (T absent: the last arming's result, the newest file); the file
 * relative to the save folder once its hash is done, nil before (lockstep_periodic_save.h). */
static uint64_t lua_save_tick(lua_State *L) {
    const double t=p_lua_tonumber(L,1);
    return isfinite(t) && floor(t)==t && t>0 && t<=4294967295.0?(uint64_t)t:0;
}
static int lua_save_file(lua_State *L) {
    char out[64];size_t n=accept_ui()?psave_file(lua_save_tick(L),out,sizeof(out)):0;
    if(n) p_lua_pushlstring(L,out,n);else p_lua_pushnil(L);
    return 1;
}
static int lua_save_result(lua_State *L) {
    char out[256];size_t n=accept_ui()?psave_result(lua_save_tick(L),out,sizeof(out)):0;
    if(n) p_lua_pushlstring(L,out,n);else p_lua_pushnil(L);
    return 1;
}
/* lockstep_research_owner.h (native_gate_research_per_faction): gate.research_per_faction(1) arms it before the first
 * tick; gate.research_status(); gate.research_receipt() the digest part or nil; gate.research_list(k) slot k's research
 * wares and the number of its blueprints. */
static int lua_research_per_faction(lua_State *L) {
    const double on=p_lua_tonumber(L,1);
    p_lua_pushnumber(L,accept_ui() && on==1 && rsch_arm());return 1;
}
static int lua_research_status(lua_State *L) {
    char out[512];size_t n=accept_ui()?rsch_status(out,sizeof(out)):0;
    if(n) p_lua_pushlstring(L,out,n);else p_lua_pushnil(L);
    return 1;
}
static int lua_research_receipt(lua_State *L) {
    char out[1024];size_t n=accept_ui()?rsch_receipt(out,sizeof(out)):0;
    if(n) p_lua_pushlstring(L,out,n);else p_lua_pushnil(L);
    return 1;
}
static int lua_research_list(lua_State *L) {
    const double slot=p_lua_tonumber(L,1);char out[4096];unsigned count=0;uint64_t hash=0;
    if(accept_ui() && isfinite(slot) && floor(slot)==slot && slot>=1 && slot<=PILOT_SLOTS && rsch_player((unsigned)slot) &&
       rsch_read((unsigned)slot,&count,&hash,out,sizeof(out))) {
        unsigned blueprints=0;
        p_lua_pushlstring(L,out,strlen(out));
        if(rsch_read_blueprints((unsigned)slot,&blueprints,&hash,NULL,0)) p_lua_pushnumber(L,blueprints);else p_lua_pushnil(L);
        return 2;
    }
    p_lua_pushnil(L);
    return 1;
}
/* gate.join_passes_admit(1) / gate.join_passes_status(): lockstep_join_passes.h (diagnostic native_gate_join_passes_admit). */
static int lua_join_passes_admit(lua_State *L) {
    const double on=p_lua_tonumber(L,1);
    p_lua_pushnumber(L,accept_ui() && on==1 && jpass_arm());return 1;
}
static int lua_join_passes_status(lua_State *L) {
    char out[160];int n=accept_ui()?jpass_status(out,sizeof(out)):0;
    if(n>0 && (size_t)n<sizeof(out)) p_lua_pushlstring(L,out,(size_t)n);else p_lua_pushnil(L);return 1;
}
/* gate.join_specdrop(on) / gate.join_specdrop_status(): lockstep_join_specdrop.h (diagnostic native_gate_join_specdrop, with PEND). */
static int lua_join_specdrop(lua_State *L) {join_specdrop_on=p_lua_tonumber(L,1)!=0.0;p_lua_pushnumber(L,1);return 1;}
static int lua_join_specdrop_status(lua_State *L) {
    char out[96];int n=join_specdrop_status(out,sizeof(out));
    if(n>0 && (size_t)n<sizeof(out)) p_lua_pushlstring(L,out,(size_t)n);else p_lua_pushnil(L);return 1;
}
/* gate.join_pctl(1) / gate.join_pctl_state() / gate.join_pctl_status(): lockstep_join_pctl.h (diagnostic native_gate_join_pctl). */
static int lua_join_pctl(lua_State *L) {p_lua_pushnumber(L,p_lua_tonumber(L,1)==1 && jpctl_arm());return 1;}
static int lua_join_pctl_state(lua_State *L) {
    static char out[64+16*PJOIN_PCTL_WORDS];int n=accept_ui()?jpctl_state(out,sizeof(out)):0;
    if(n>0 && (size_t)n<sizeof(out)) p_lua_pushlstring(L,out,(size_t)n);else p_lua_pushnil(L);return 1;
}
static int lua_join_pctl_status(lua_State *L) {
    char out[96];int n=jpctl_status(out,sizeof(out));
    if(n>0 && (size_t)n<sizeof(out)) p_lua_pushlstring(L,out,(size_t)n);else p_lua_pushnil(L);return 1;
}
static int lua_world_detail(lua_State *L) {
    double number=p_lua_tonumber(L,1);
    if(!accept_ui() || !isfinite(number) || number<0 || floor(number)!=number || !world_hash_scans || world_hash_failures) {p_lua_pushnil(L);return 1;}
    unsigned count=world_hash_watch_count*WORLD_HASH_DOMAINS;
    if(number==0) {p_lua_pushnumber(L,count);return 1;}
    if(number>count) {p_lua_pushnil(L);return 1;}
    unsigned index=(unsigned)number-1,domain=index%WORLD_HASH_DOMAINS;
    const char *names[WORLD_HASH_DOMAINS]={"topology","health","motion","timing"};
    world_hash_watch *watch=&world_hash_watches[index/WORLD_HASH_DOMAINS];world_hash_data *data=&watch->data[domain];
    char out[2300];int n=snprintf(out,sizeof(out),"tick=%llu id=%016llx domain=%s bytes=",
        (unsigned long long)world_hash_tick,(unsigned long long)watch->saved,names[domain]);
    static const char digits[]="0123456789abcdef";
    if(n<0 || (size_t)n+data->length*2>=sizeof(out)) {p_lua_pushnil(L);return 1;}
    for(unsigned i=0;i<data->length;i++) {out[n++]=digits[data->data[i]>>4];out[n++]=digits[data->data[i]&15];}
    p_lua_pushlstring(L,out,(size_t)n);return 1;
}
/* world_controller(0) = the watch count; world_controller(i) = watch i's WORLD_CONTROLLER row now (diagnostic). */
static int lua_world_controller(lua_State *L) {
    double number=p_lua_tonumber(L,1);char out[1024];int n=0;
    if(!accept_ui() || !isfinite(number) || number<0 || floor(number)!=number) {p_lua_pushnil(L);return 1;}
    if(number==0) {p_lua_pushnumber(L,world_hash_watch_count);return 1;}
    if(number<=world_hash_watch_count) n=world_controller_row((unsigned)number-1,stats.issued,out,sizeof(out));
    if(n>0) p_lua_pushlstring(L,out,(size_t)n);else p_lua_pushnil(L);return 1;
}
/* world_health(0) = the watch count; world_health(i) = watch i's WORLD_HEALTH row now (lockstep_world_hash.h). */
static int lua_world_health(lua_State *L) {
    double number=p_lua_tonumber(L,1);char out[320];int n=0;
    if(!accept_ui() || !isfinite(number) || number<0 || floor(number)!=number) {p_lua_pushnil(L);return 1;}
    if(number==0) {p_lua_pushnumber(L,world_hash_watch_count);return 1;}
    if(number<=world_hash_watch_count) n=world_health_row((unsigned)number-1,stats.issued,out,sizeof(out));
    if(n) p_lua_pushlstring(L,out,(size_t)n);else p_lua_pushnil(L);
    return 1;
}
static int lua_world_banks(lua_State *L) {
    if(GetCurrentThreadId()!=ui_thread || !world_hash_scans || world_hash_failures) {p_lua_pushnil(L);return 1;}
    char out[160];int n=snprintf(out,sizeof(out),"tick=%llu read_before=%u write_before=%u read_after=%u write_after=%u",
        (unsigned long long)world_hash_tick,world_banks_before.read,world_banks_before.write,world_banks_after.read,world_banks_after.write);
    p_lua_pushlstring(L,out,(size_t)n);return 1;
}
static int lua_world_capture_schema(lua_State *L,unsigned schema) {
    double number=p_lua_tonumber(L,1);
    if(!accept_ui() || !stats.active || !boot_mode || boot_phase!=3 || !world_identity_installed ||
       !isfinite(number) || number<1 || number!=(double)stats.issued || !world_hash_capture((uint64_t)number,schema)) {
        char error[128];snprintf(error,sizeof(error),"saved=%016llx stage=%s",(unsigned long long)world_hash_failure_id,world_hash_stage);
        ++world_hash_failures;p_lua_pushnil(L);p_lua_pushlstring(L,error,strlen(error));return 2;
    }
    p_lua_pushlstring(L,world_hash_summary,strlen(world_hash_summary));return 1;
}
static int lua_world_capture(lua_State *L) {return lua_world_capture_schema(L,1);}
/* gate.world_capture_spread(tick, first, publish, finish, schema): one part of the spread census (lockstep_world_hash.h
 * world_spread_step): the summary once the cycle is published, 0 while it reads on, nil and the stage on a failure. */
static int lua_world_capture_spread(lua_State *L) {
    const double tick=p_lua_tonumber(L,1),first=p_lua_tonumber(L,2),publish=p_lua_tonumber(L,3),finish=p_lua_tonumber(L,4),schema=p_lua_tonumber(L,5);
    int published=0;
    if(!accept_ui() || !stats.active || !boot_mode || boot_phase!=3 || !world_identity_installed ||
       !isfinite(tick) || tick<2 || tick!=(double)stats.issued || !isfinite(first) || floor(first)!=first || !isfinite(publish) ||
       floor(publish)!=publish || (finish!=0 && finish!=1) || (schema!=1 && schema!=2) ||
       !world_spread_step((uint64_t)tick,(uint64_t)first,(uint64_t)publish,finish==1,(unsigned)schema,(world_hash_find_fn)(X4P(0xced70)),&published)) {
        char error[128];snprintf(error,sizeof(error),"saved=%016llx stage=%s",(unsigned long long)world_hash_failure_id,world_hash_stage);
        ++world_hash_failures;p_lua_pushnil(L);p_lua_pushlstring(L,error,strlen(error));return 2;
    }
    if(published) p_lua_pushlstring(L,world_hash_summary,strlen(world_hash_summary));else p_lua_pushnumber(L,0);
    return 1;
}
static int lua_world_spread_status(lua_State *L) {
    char out[320];int n=world_spread_status(out,sizeof(out));
    if(n>0 && (size_t)n<sizeof(out)) p_lua_pushlstring(L,out,(size_t)n);else p_lua_pushnil(L);return 1;
}
/* gate.world_record(prefix, N): arm the census record (lockstep_world_hash.h) at the probe's load (config time: before the UI thread is known, as the crash note); 1 or 0. */
static int lua_world_record(lua_State *L) {
    size_t length=0;const char *prefix=p_lua_tolstring(L,1,&length);const double keep=p_lua_tonumber(L,2);
    const int ok=prefix && length && length<MAX_PATH-8 && isfinite(keep) && floor(keep)==keep &&
        keep>=1 && keep<=WORLD_RECORD_KEEP_MAX && world_record_arm(prefix,(unsigned)keep);
    p_lua_pushnumber(L,ok);return 1;
}
/* gate.world_record_write(tick): after the capture published at tick, its record file; the status, or nil and the stage. */
static int lua_world_record_write(lua_State *L) {
    const double tick=p_lua_tonumber(L,1);char out[256];
    if(!accept_ui() || !isfinite(tick) || tick<1 || floor(tick)!=tick || !world_record_write((uint64_t)tick)) {
        p_lua_pushnil(L);p_lua_pushlstring(L,world_record_stage,strlen(world_record_stage));return 2;
    }
    int n=world_record_status(out,sizeof(out));
    if(n>0 && (size_t)n<sizeof(out)) p_lua_pushlstring(L,out,(size_t)n);else p_lua_pushnil(L);return 1;
}
/* gate.world_record_first_whole(): the census of tick 1 whole (lockstep_world_hash.h world_record_first_whole); the status, or nil and the stage. */
static int lua_world_record_first_whole(lua_State *L) {
    char out[256];
    if(!accept_ui() || !world_record_first_whole()) {p_lua_pushnil(L);p_lua_pushlstring(L,world_record_stage,strlen(world_record_stage));return 2;}
    int n=world_record_status(out,sizeof(out));
    if(n>0 && (size_t)n<sizeof(out)) p_lua_pushlstring(L,out,(size_t)n);else p_lua_pushnil(L);return 1;
}
static int lua_world_record_status(lua_State *L) {
    char out[256];int n=world_record_status(out,sizeof(out));
    if(n>0 && (size_t)n<sizeof(out)) p_lua_pushlstring(L,out,(size_t)n);else p_lua_pushnil(L);return 1;
}
/* native_gate_world_hash_shields = 'canonical', before the first capture (lockstep_state.h). */
static int lua_world_hash_shields(lua_State *L) {
    size_t length=0;const char *mode=p_lua_tolstring(L,1,&length);
    p_lua_pushnumber(L,mode && length==9 && !memcmp(mode,"canonical",9) && (shield_canonical || (!world_hash_scans && shield_canonical_pins())) &&
        (shield_canonical=1));return 1;
}
static int lua_world_hash_shields_status(lua_State *L) {
    char out[96];int n=snprintf(out,sizeof(out),"mode=%s canonical=%llu",shield_canonical?"canonical":"off",(unsigned long long)shield_canonical_count);
    p_lua_pushlstring(L,out,(size_t)n);return 1;
}
static int lua_world_capture_nav_v2(lua_State *L) {return lua_world_capture_schema(L,2);}
/* gate.world_nav_hash(tick): NAV_1:tick:count:sha256 of the indexed navigation parts (after a schema-2 capture), or
 * nil and the stage. */
static int lua_world_nav_hash(lua_State *L) {
    double number=p_lua_tonumber(L,1);char out[128];
    if(!accept_ui() || !stats.active || !boot_mode || boot_phase!=3 || !world_identity_installed ||
       !isfinite(number) || number<1 || number!=(double)stats.issued || !world_nav_hash((uint64_t)number,out,sizeof(out))) {
        p_lua_pushnil(L);p_lua_pushlstring(L,world_nav_stage,strlen(world_nav_stage));return 2;
    }
    p_lua_pushlstring(L,out,strlen(out));return 1;
}
static int lua_world_nav_status(lua_State *L) {
    char out[256];out[0]=0;int n=srow_done("world_nav_status",out,sizeof(out),accept_ui()?world_nav_status(out,sizeof(out)):0);
    if(n) p_lua_pushlstring(L,out,(size_t)n);else p_lua_pushnil(L);return 1;
}
/* gate.world_static(tick): WORLD_STATIC rows at that tick's capture (diagnostic; up to 8 ticks; lockstep_world_hash.h). */
static int lua_world_static(lua_State *L) {
    const double n=p_lua_tonumber(L,1);
    const int ok=isfinite(n) && floor(n)==n && n>=1 && n<=1e9 && world_static_add((uint64_t)n);   /* config time: before the UI thread is known */
    if(ok) world_static_sink=crash_note_write;
    p_lua_pushnumber(L,ok);return 1;
}
static int lua_world_page(lua_State *L) {
    double number=p_lua_tonumber(L,1);
    if(!accept_ui() || !isfinite(number) || number<0 || floor(number)!=number || !world_hash_scans || world_hash_failures) {p_lua_pushnil(L);return 1;}
    unsigned pages=(world_hash_changes+WORLD_HASH_PAGE-1)/WORLD_HASH_PAGE;
    if(number==0) {p_lua_pushnumber(L,pages);return 1;}
    if(number>pages) {p_lua_pushnil(L);return 1;}
    char out[12288];int n=0;unsigned begin=((unsigned)number-1)*WORLD_HASH_PAGE,end=begin+WORLD_HASH_PAGE;
    if(end>world_hash_changes) end=world_hash_changes;
    for(unsigned i=begin;i<end;i++) {
        world_hash_item *item=world_hash_item_at(world_hash_changed[i]);char hashes[WORLD_HASH_DOMAINS][65],timing[WORLD_TIMING_BYTES*2+1];
        if(item->timing_length>WORLD_TIMING_BYTES || item->nav_raw_length>WORLD_NAV_RAW_BYTES) {++world_hash_failures;p_lua_pushnil(L);return 1;}
        for(unsigned d=0;d<WORLD_HASH_DOMAINS;d++) hex32(item->hash[d],hashes[d]);
        static const char digits[]="0123456789abcdef";
        for(unsigned j=0;j<item->timing_length;j++) {timing[2*j]=digits[item->timing[j]>>4];timing[2*j+1]=digits[item->timing[j]&15];}
        timing[2*item->timing_length]=0;
        char raw[WORLD_NAV_RAW_BYTES*2+1],suffix[WORLD_NAV_RAW_BYTES*2+16];suffix[0]=0;
        if(world_hash_schema==2) {
            for(unsigned j=0;j<item->nav_raw_length;j++) {raw[2*j]=digits[item->nav_raw[j]>>4];raw[2*j+1]=digits[item->nav_raw[j]&15];}
            raw[2*item->nav_raw_length]=0;snprintf(suffix,sizeof(suffix)," nav_raw=%s",item->nav_raw_length?raw:"-");
        }
        n+=snprintf(out+n,sizeof(out)-(size_t)n,"[X4LAN] NATIVE_GATE WORLD_OBJECT tick=%llu id=%016llx type=%x flags=%x parent=%016llx topology=%s health=%s motion=%s timing=%s timing_fields=%s%s\n",
            (unsigned long long)world_hash_tick,(unsigned long long)item->saved,item->type,item->flags,(unsigned long long)item->parent,hashes[0],hashes[1],hashes[2],hashes[3],item->timing_length?timing:"-",suffix);
        if(n<0 || (size_t)n>=sizeof(out)) {++world_hash_failures;p_lua_pushnil(L);return 1;}
    }
    p_lua_pushlstring(L,out,(size_t)n);return 1;
}
#include "lockstep_player.h"
static int lua_saved_identity(lua_State *L) {
    size_t size=0;const char *text=p_lua_tolstring(L,1,&size);uint64_t runtime=0;
    if(!text || !size || size>20 || !accept_ui()) {p_lua_pushnil(L);return 1;}
    for(size_t i=0;i<size;i++) {
        unsigned digit=(unsigned)(text[i]-'0');
        if(digit>9 || runtime>(UINT64_MAX-digit)/10) {p_lua_pushnil(L);return 1;}
        runtime=runtime*10+digit;
    }
    char out[17];snprintf(out,sizeof(out),"%016llx",(unsigned long long)world_identity_lookup(runtime));
    p_lua_pushlstring(L,out,16);return 1;
}
/* gate.created_identities(rows): arm before loading (rows 1 also keeps the
 * CREATED_ROW ring). Status and rows mirror the other census observers. */
static int lua_created_identities(lua_State *L) {
    double rows=p_lua_tonumber(L,1);
    p_lua_pushnumber(L,(rows==0 || rows==1) && created_arm(rows==1));return 1;
}
/* gate.portable_created(): after created_identities, before loading; the
 * ordering/keying modules then use created IDs (native_gate_portable_created). */
static int lua_portable_created(lua_State *L) {p_lua_pushnumber(L,portable_created_arm());return 1;}
/* gate.created_load(): after created_identities, before loading. */
static int lua_created_load(lua_State *L) {
    const double min=p_lua_tonumber(L,1);   /* native_gate_created_load_stacks (diagnostic): the lowest runtime ID that records its stack */
    int ok=created_load_arm();
    if(ok && min>=1.0 && min<9007199254740992.0) {created_stack_sink=crash_note_write;if(!created_load_stacks_arm((uint64_t)min)) ok=0;}
    p_lua_pushnumber(L,ok);return 1;
}
/* gate.actor_rng_all(): before loading, after the boot installed the seeded
 * agent and ship modules (native_gate_actor_rng_all, lockstep_actor_all.h). */
static int actor_all_arm(void) {
    if(actor_all_armed) return stats.active && agent_installed && agent_seeded && ship_installed && ship_seeded;
    if(!stats.active || !boot_mode || boot_phase || stats.issued || GetCurrentThreadId()!=ui_thread || !world_identity_installed ||
       !agent_installed || !agent_seeded || !ship_installed || !ship_seeded) return 0;
    QueryPerformanceCounter(&actor_all_qpc0);actor_all_tsc0=__builtin_ia32_rdtsc();
    InterlockedExchange(&actor_all_armed,1);return 1;
}
static int lua_actor_rng_all(lua_State *L) {p_lua_pushnumber(L,actor_all_arm());return 1;}
/* gate.actor_rng_ml(): medium and large ships' Move in the all-ship scope too (lockstep_ship.h); after actor_rng_all. */
static int lua_actor_rng_ml(lua_State *L) {p_lua_pushnumber(L,accept_ui() && ship_ml_arm());return 1;}
static int lua_actor_rng_ml_status(lua_State *L) {
    char out[256];out[0]=0;int n=srow_done("actor_rng_ml_status",out,sizeof(out),accept_ui()?ship_ml_status(out,sizeof(out)):0);
    if(n) p_lua_pushlstring(L,out,(size_t)n);else p_lua_pushnil(L);return 1;
}
/* Scope rows: after the all-ship RNG is armed, before the first admitted frame. */
static int lua_actor_rng_rows(lua_State *L) {
    int ok=actor_all_on() && !stats.issued && GetCurrentThreadId()==ui_thread;
    if(ok && !actor_all_rows_armed) {actor_all_rows=0;InterlockedExchange(&actor_all_rows_armed,1);}
    p_lua_pushnumber(L,ok);return 1;
}
static int lua_actor_rng_row(lua_State *L) {
    double index=p_lua_tonumber(L,1);char out[256];int n=0;
    if(accept_ui() && isfinite(index) && index>=0 && index<9007199254740992.0 && floor(index)==index) n=actor_all_row((uint64_t)index,out,sizeof(out));
    if(n) p_lua_pushlstring(L,out,(size_t)n);else p_lua_pushnil(L);return 1;
}
static int lua_actor_rng_all_status(lua_State *L) {
    char out[3072];out[0]=0;int n=srow_done("actor_rng_all_status",out,sizeof(out),accept_ui()?actor_all_status(out,sizeof(out)):0);
    if(n) p_lua_pushlstring(L,out,(size_t)n);else p_lua_pushnil(L);return 1;
}
/* runtime_ids(base): right before LoadGame; base 0 observes (lockstep_runtime_ids.h). */
static int lua_runtime_ids(lua_State *L) {
    double base=p_lua_tonumber(L,1);
    p_lua_pushnumber(L,isfinite(base) && base>=0 && base<=RID_BASE_MAX && floor(base)==base && rid_arm((uint32_t)base));return 1;
}
/* runtime_ids_limit(slots): right after a set runtime_ids, a test's lower limit, this many slots past the head at the seal
 * (native_gate_runtime_ids_limit; rid_limit_set). */
static int lua_runtime_ids_limit(lua_State *L) {
    double slots=p_lua_tonumber(L,1);
    p_lua_pushnumber(L,accept_ui() && isfinite(slots) && slots>=1 && slots<=RID_LIMIT_MAX && floor(slots)==slots && rid_limit_set((uint32_t)slots));return 1;
}
/* runtime_ids_recycle(slot): right after a set runtime_ids, on the protocol 3 wire; this client's wire slot. Freed shared slots
 * come back once every playing client freed them (lockstep_runtime_ids.h, native_gate_runtime_ids_recycle). */
static int lua_runtime_ids_recycle(lua_State *L) {
    double slot=p_lua_tonumber(L,1);
    p_lua_pushnumber(L,accept_ui() && wire_version==3 && isfinite(slot) && floor(slot)==slot && slot>=1 && slot<=wire_clients && slot<=RRC_CLIENTS &&
                       rrc_arm(rrc,(unsigned)slot));return 1;
}
/* runtime_ids_recycle_report(tick, budget hex characters): this client's 'ids' section for the proposal of tick, or nil. */
static int lua_runtime_ids_recycle_report(lua_State *L) {
    double tick=p_lua_tonumber(L,1),budget=p_lua_tonumber(L,2);char out[2*(RRC_HEAD_BYTES+RRC_PER_STEP*RRC_CELL_BYTES)+1];int n=0;
    if(accept_ui() && isfinite(tick) && tick>=0 && floor(tick)==tick && isfinite(budget) && budget>=0 && budget<=4096)
        n=rrc_report_text(rrc,rid_map(),(uint64_t)tick,(size_t)budget,out,sizeof(out));
    if(n) p_lua_pushlstring(L,out,(size_t)n);else p_lua_pushnil(L);return 1;
}
/* runtime_ids_recycle_refused(tick): the multiplexer dropped that proposal; its cells go again. */
static int lua_runtime_ids_recycle_refused(lua_State *L) {
    double tick=p_lua_tonumber(L,1);
    if(accept_ui() && isfinite(tick) && tick>=0 && floor(tick)==tick && rid_map()) {
        CRITICAL_SECTION *lock=(CRITICAL_SECTION*)(rid_map()+0x10);EnterCriticalSection(lock);rrc_refused(rrc,(uint64_t)tick);LeaveCriticalSection(lock);
    }
    return 0;
}
/* runtime_ids_recycle_agree(tick, clients, payloads): the admitted 'ids' sections of every slot, comma separated ('' for none);
 * the receipt for the declared state, nil when refused. A slot that does not play (noct_silent_slots) is not waited for. */
static int lua_runtime_ids_recycle_agree(lua_State *L) {
    double tick=p_lua_tonumber(L,1),clients=p_lua_tonumber(L,2);const char *payloads=p_lua_tolstring(L,3,NULL);char out[160];int n=0;
    if(accept_ui() && isfinite(tick) && tick>=0 && floor(tick)==tick && isfinite(clients) && floor(clients)==clients && clients>=1 &&
       clients<=RRC_CLIENTS && clients==wire_clients)
        n=rrc_agree_text(rrc,rid_map(),(uint64_t)tick,(unsigned)clients,payloads,noct_silent_slots((unsigned)clients,(uint64_t)tick),out,sizeof(out));
    if(n) p_lua_pushlstring(L,out,(size_t)n);else p_lua_pushnil(L);return 1;
}
static int lua_runtime_ids_recycle_status(lua_State *L) {
    char out[1000];int n=accept_ui()?rrc_status_text(rrc,out,sizeof(out)):0;
    if(n) p_lua_pushlstring(L,out,(size_t)n);else p_lua_pushnil(L);return 1;
}
/* runtime_ids_local(): right after a set runtime_ids; the view's allocations on their own lists. */
static int lua_runtime_ids_local(lua_State *L) {p_lua_pushnumber(L,accept_ui() && rid_local_arm());return 1;}
/* runtime_ids_ui_elements(): right after runtime_ids_local; a U::UIElement's attention change takes local IDs. */
static int lua_runtime_ids_ui_elements(lua_State *L) {p_lua_pushnumber(L,accept_ui() && rid_ui_elements_arm());return 1;}
static int lua_runtime_ids_ui_elements_status(lua_State *L) {
    char out[96];out[0]=0;const int n=srow_done("runtime_ids_ui_elements_status",out,sizeof(out),snprintf(out,sizeof(out),"on=%d allocs=%lld misses=%lld",rid_ui_elements_on,
        (long long)InterlockedCompareExchange64(&rid_ui_element_allocs,0,0),(long long)InterlockedCompareExchange64(&rid_ui_element_misses,0,0)));
    if(n>0 && (size_t)n<sizeof(out)) p_lua_pushlstring(L,out,(size_t)n);else p_lua_pushnil(L);return 1;
}
/* guidance_local(): right after runtime_ids_local; what this client's guidance runs in the simulation takes
 * local IDs (lockstep_guidance_local.h). guidance_local_status(): its counters. */
static int lua_guidance_local(lua_State *L) {p_lua_pushnumber(L,accept_ui() && glocal_arm());return 1;}
/* tempzone_local(1): after runtime_ids_local, before the load; no temporary zone is made and no zone's use stamped for
 * this client's own display (lockstep_tempzone_local.h). tempzone_local_status(): its counters. tempzone_local_course():
 * how many GetZoneAt answers of this client's own handed the sector back, and the last one's sector (a runtime ID). */
static int lua_tempzone_local(lua_State *L) {p_lua_pushnumber(L,p_lua_tonumber(L,1)==1.0 && accept_ui() && tzl_arm());return 1;}
/* id_maps(): before LoadGame; the load's world reset puts X4's order and account ID maps in a fresh process's state
 * (lockstep_id_maps.h). id_maps_status(): what the last load found and did. */
static int lua_id_maps(lua_State *L) {p_lua_pushnumber(L,accept_ui() && idm_arm());return 1;}
static int lua_id_maps_status(lua_State *L) {
    char out[1024];out[0]=0;int n=srow_done("id_maps_status",out,sizeof(out),idm_status(out,sizeof(out)));
    if(n) p_lua_pushlstring(L,out,(size_t)n);else p_lua_pushnil(L);return 1;
}
static int lua_tempzone_local_status(lua_State *L) {
    char out[1280];out[0]=0;int n=srow_done("tempzone_local_status",out,sizeof(out),accept_ui()?tzl_status(out,sizeof(out)):0);
    if(n) p_lua_pushlstring(L,out,(size_t)n);else p_lua_pushnil(L);return 1;
}
static int lua_tempzone_local_course(lua_State *L) {
    p_lua_pushnumber(L,(double)InterlockedCompareExchange64(&tzl_course_seq,0,0));
    p_lua_pushnumber(L,(double)(uint64_t)InterlockedCompareExchange64(&tzl_course_sector,0,0));return 2;
}
static int lua_guidance_local_status(lua_State *L) {
    char out[256];out[0]=0;int n=srow_done("guidance_local_status",out,sizeof(out),accept_ui()?glocal_status(out,sizeof(out)):0);
    if(n) p_lua_pushlstring(L,out,(size_t)n);else p_lua_pushnil(L);return 1;
}
/* runtime_ids_probe(1|0): around the probe's own frame, which runs in slot 6 and is not the view. */
static int lua_runtime_ids_probe(lua_State *L) {
    if(accept_ui()) {
        LONG on=p_lua_tonumber(L,1)!=0;
        /* the station editor's ID draws (lockstep_ui_construct.h), X4's object-code counter (lockstep_ui_codes.h) */
        if(InterlockedExchange(&rid_probe_frame,on)!=on) {uicons_cid_probe(on);uicode_probe(on);}
    }
    return 0;
}
static int lua_runtime_ids_status(lua_State *L) {
    char out[1200];out[0]=0;int n=srow_done("runtime_ids_status",out,sizeof(out),accept_ui()?rid_status(out,sizeof(out)):0);
    if(n) p_lua_pushlstring(L,out,(size_t)n);else p_lua_pushnil(L);return 1;
}
static int lua_runtime_ids_word(lua_State *L) {
    char out[32];int n=accept_ui() && rid_mode?snprintf(out,sizeof(out),"%016llx",(unsigned long long)rid_next_id):0;
    if(n>0) p_lua_pushlstring(L,out,(size_t)n);else p_lua_pushnil(L);return 1;
}
static int lua_runtime_ids_map_row(lua_State *L) {
    char out[640];int n=accept_ui()?rid_map_row(out,sizeof(out)):0;
    if(n) p_lua_pushlstring(L,out,(size_t)n);else p_lua_pushnil(L);return 1;
}
static int lua_runtime_ids_caller_row(lua_State *L) {
    double index=p_lua_tonumber(L,1);char out[512];   /* the widest row, with a cue name, as the Linux gate's */
    int n=accept_ui() && isfinite(index) && index>=0 && index<RID_CALLERS && floor(index)==index?rid_caller_row((unsigned)index,out,sizeof(out)):0;
    if(n) p_lua_pushlstring(L,out,(size_t)n);else p_lua_pushnil(L);return 1;
}
/* runtime_ids_rows(): native_gate_runtime_ids_rows, set mode, before the seal; runtime_ids_row(i): RUNTIME_IDS_ROW i. */
static int lua_runtime_ids_rows(lua_State *L) {p_lua_pushnumber(L,accept_ui() && rid_rows_arm());return 1;}
static int lua_runtime_ids_row(lua_State *L) {
    double index=p_lua_tonumber(L,1);char out[1024];int n=0;
    if(accept_ui() && isfinite(index) && index>=0 && index<9007199254740992.0 && floor(index)==index) n=rid_row((uint64_t)index,out,sizeof(out));
    if(n) p_lua_pushlstring(L,out,(size_t)n);else p_lua_pushnil(L);return 1;
}
/* runtime_ids_removes(): native_gate_runtime_ids_removes, any time with runtime_ids; runtime_ids_remove_row(i): RUNTIME_IDS_REMOVE i. */
/* death_all(): native_gate_death_rng = 'all' (lockstep_death_all.h), after the boot install; death_all_status(). */
static int lua_death_all(lua_State *L) {p_lua_pushnumber(L,accept_ui() && death_all_arm());return 1;}
/* view_slots(): the two view cache slot indexes, 'current' (a thread with a view, 0x38f4ee0) and 'published' (view 0:
 * jobs, 0x38f4eb4), as Component::GetWorldTransform 0x3dde10 chooses them (diagnostic, read-only). */
static int lua_view_slots(lua_State *L) {
    char out[64];uint32_t cur=0,pub=0;int n=0;
    if(accept_ui() && read_local(X4P(0x38f4ee0u),&cur,4) && read_local(X4P(0x38f4eb4u),&pub,4)) n=snprintf(out,sizeof(out),"cur=%u pub=%u",cur,pub);
    if(n>0) p_lua_pushlstring(L,out,(size_t)n);else p_lua_pushnil(L);return 1;
}
static int lua_wreck_clock(lua_State *L) {
    const double a=p_lua_tonumber(L,1),b=p_lua_tonumber(L,2);
    p_lua_pushnumber(L,accept_ui() && isfinite(a) && isfinite(b) && a>=1 && b>=a && b<1e9 && wreck_clock_arm((uint64_t)a,(uint64_t)b));return 1;
}
static int lua_wreck_clock_row(lua_State *L) {
    double index=p_lua_tonumber(L,1);char out[300];int n=0;
    if(accept_ui() && isfinite(index) && index>=0 && index<9007199254740992.0 && floor(index)==index) n=wreck_clock_row((uint64_t)index,out,sizeof(out));
    if(n) p_lua_pushlstring(L,out,(size_t)n);else p_lua_pushnil(L);return 1;
}
static int lua_death_all_row(lua_State *L) {
    double index=p_lua_tonumber(L,1);char out[256];int n=0;
    if(accept_ui() && isfinite(index) && index>=0 && index<9007199254740992.0 && floor(index)==index) n=death_all_row((uint64_t)index,out,sizeof(out));
    if(n) p_lua_pushlstring(L,out,(size_t)n);else p_lua_pushnil(L);return 1;
}
static int lua_death_all_status(lua_State *L) {
    char out[256];out[0]=0;int n=srow_done("death_all_status",out,sizeof(out),accept_ui()?death_all_status(out,sizeof(out)):0);
    if(n) p_lua_pushlstring(L,out,(size_t)n);else p_lua_pushnil(L);return 1;
}
static int lua_runtime_ids_removes(lua_State *L) {p_lua_pushnumber(L,accept_ui() && rid_removes_arm());return 1;}
static int lua_runtime_ids_remove_row(lua_State *L) {
    double index=p_lua_tonumber(L,1);char out[512];int n=0;
    if(accept_ui() && isfinite(index) && index>=0 && index<9007199254740992.0 && floor(index)==index) n=rid_remove_row((uint64_t)index,out,sizeof(out));
    if(n) p_lua_pushlstring(L,out,(size_t)n);else p_lua_pushnil(L);return 1;
}
static int lua_created_identities_status(lua_State *L) {
    char out[4096];out[0]=0;int n=srow_done("created_identities_status",out,sizeof(out),accept_ui()?created_status(out,sizeof(out)):0);
    if(n) p_lua_pushlstring(L,out,(size_t)n);else p_lua_pushnil(L);return 1;
}
static int lua_created_row(lua_State *L) {
    double index=p_lua_tonumber(L,1);char out[256];int n=0;
    if(accept_ui() && isfinite(index) && index>=0 && index<9007199254740992.0 && floor(index)==index)
        n=created_row_text((uint64_t)index,out,sizeof(out));
    if(n) p_lua_pushlstring(L,out,(size_t)n);else p_lua_pushnil(L);return 1;
}
/* Runtime ID (decimal, as ConvertIDTo64Bit) -> created ID, or zeros. */
static int lua_created_identity(lua_State *L) {
    size_t size=0;const char *text=p_lua_tolstring(L,1,&size);uint64_t runtime=0;
    if(!text || !size || size>20 || !accept_ui()) {p_lua_pushnil(L);return 1;}
    for(size_t i=0;i<size;i++) {
        unsigned digit=(unsigned)(text[i]-'0');
        if(digit>9 || runtime>(UINT64_MAX-digit)/10) {p_lua_pushnil(L);return 1;}
        runtime=runtime*10+digit;
    }
    char out[17];snprintf(out,sizeof(out),"%016llx",(unsigned long long)created_lookup(runtime));
    p_lua_pushlstring(L,out,16);return 1;
}
/* Created ID (16 hex) -> live runtime ID (decimal), or nil. */
static int lua_created_runtime(lua_State *L) {
    size_t size=0;const char *text=p_lua_tolstring(L,1,&size);uint64_t id=0;
    if(!text || size!=16 || !accept_ui()) {p_lua_pushnil(L);return 1;}
    for(size_t i=0;i<16;i++) {
        unsigned digit=text[i]>='0' && text[i]<='9'?(unsigned)(text[i]-'0'):text[i]>='a' && text[i]<='f'?(unsigned)(text[i]-'a'+10):16;
        if(digit>15) {p_lua_pushnil(L);return 1;}
        id=(id<<4)|digit;
    }
    uint64_t runtime=created_runtime_of(id);
    if(!runtime) {p_lua_pushnil(L);return 1;}
    char out[21];int n=snprintf(out,sizeof(out),"%llu",(unsigned long long)runtime);
    p_lua_pushlstring(L,out,(size_t)n);return 1;
}
static int lua_interrupt_step(lua_State *L) {
    double ordinal=p_lua_tonumber(L,1);
    if(GetCurrentThreadId()!=ui_thread || !isfinite(ordinal) || ordinal<0 || floor(ordinal)!=ordinal) {p_lua_pushnil(L);return 1;}
    if(ordinal==0) {p_lua_pushnumber(L,interrupt_step_count);return 1;}
    if(ordinal>interrupt_step_count) {p_lua_pushnil(L);return 1;}
    interrupt_step_sample *s=&interrupt_steps[(unsigned)ordinal-1];char out[512];
    int n=snprintf(out,sizeof(out),"tick=%llu ordinal=%llu parent=%llu actor=%u pc=%llu next=%llu type=%llx action=%llx chance=%u flags=%u/%u rng=%016llx/%016llx",
        (unsigned long long)s->tick,(unsigned long long)s->ordinal,(unsigned long long)s->parent,s->actor,
        (unsigned long long)s->pc,(unsigned long long)s->next,(unsigned long long)s->type,(unsigned long long)s->action,
        s->chance,s->flags_before,s->flags_after,(unsigned long long)s->rng_before,(unsigned long long)s->rng_after);
    p_lua_pushlstring(L,out,(size_t)n);return 1;
}
static int lua_interrupt_step_clear(lua_State *L) {
    int ok=GetCurrentThreadId()==ui_thread;if(ok) interrupt_step_count=0;p_lua_pushnumber(L,ok);return 1;
}
static int lua_nested_action(lua_State *L) {
    double ordinal=p_lua_tonumber(L,1);
    if(GetCurrentThreadId()!=ui_thread || !isfinite(ordinal) || ordinal<0 || floor(ordinal)!=ordinal) {p_lua_pushnil(L);return 1;}
    if(ordinal==0) {p_lua_pushnumber(L,nested_action_count);return 1;}
    if(ordinal>nested_action_count) {p_lua_pushnil(L);return 1;}
    nested_action_sample *s=&nested_actions[(unsigned)ordinal-1];char out[512];
    int n=snprintf(out,sizeof(out),"tick=%llu ordinal=%llu interrupt=%llu step=%llu actor=%u parent=%llu depth=%u owner=%x program=%016llx pc=%llu next=%llu type=%llx action=%llx chance=%u flags=%u/%u rng=%016llx/%016llx",
        (unsigned long long)s->tick,(unsigned long long)s->ordinal,(unsigned long long)s->interrupt,(unsigned long long)s->step,s->actor,
        (unsigned long long)s->parent,s->depth,s->owner,(unsigned long long)s->program,
        (unsigned long long)s->pc,(unsigned long long)s->next,(unsigned long long)s->type,(unsigned long long)s->action,
        s->chance,s->flags_before,s->flags_after,(unsigned long long)s->before,(unsigned long long)s->after);
    p_lua_pushlstring(L,out,(size_t)n);return 1;
}
static int lua_nested_action_clear(lua_State *L) {
    int ok=GetCurrentThreadId()==ui_thread;if(ok) nested_action_count=0;p_lua_pushnumber(L,ok);return 1;
}
static int lua_npc_action(lua_State *L) {
    double ordinal=p_lua_tonumber(L,1);
    if(GetCurrentThreadId()!=ui_thread || !isfinite(ordinal) || ordinal<0 || floor(ordinal)!=ordinal) {p_lua_pushnil(L);return 1;}
    if(ordinal==0) {p_lua_pushnumber(L,npc_action_count);return 1;}
    if(ordinal>npc_action_count) {p_lua_pushnil(L);return 1;}
    npc_action_sample *record=&npc_actions[(unsigned)ordinal-1];nested_action_sample *s=&record->state;char out[1024];
    int n=snprintf(out,sizeof(out),"tick=%llu ordinal=%llu interrupt=%llu step=%llu actor=%u parent=%llu depth=%u owner=%x program=%016llx pc=%llu next=%llu type=%llx action=%llx chance=%u flags=%u/%u rng=%016llx/%016llx named=%u cue=%s",
        (unsigned long long)s->tick,(unsigned long long)s->ordinal,(unsigned long long)s->interrupt,(unsigned long long)s->step,s->actor,
        (unsigned long long)s->parent,s->depth,s->owner,(unsigned long long)s->program,
        (unsigned long long)s->pc,(unsigned long long)s->next,(unsigned long long)s->type,(unsigned long long)s->action,
        s->chance,s->flags_before,s->flags_after,(unsigned long long)s->before,(unsigned long long)s->after,record->named,record->cue);
    p_lua_pushlstring(L,out,(size_t)n);return 1;
}
static int lua_npc_action_clear(lua_State *L) {
    int ok=GetCurrentThreadId()==ui_thread;if(ok) npc_action_count=0;p_lua_pushnumber(L,ok);return 1;
}
static int lua_npc_cause(lua_State *L) {
    double ordinal=p_lua_tonumber(L,1);
    if(GetCurrentThreadId()!=ui_thread || !isfinite(ordinal) || ordinal<0 || floor(ordinal)!=ordinal) {p_lua_pushnil(L);return 1;}
    if(ordinal==0) {p_lua_pushnumber(L,npc_cause_count);return 1;}
    if(ordinal>npc_cause_count) {p_lua_pushnil(L);return 1;}
    npc_cause_sample *s=&npc_causes[(unsigned)ordinal-1];char out[768];
    int n=snprintf(out,sizeof(out),"tick=%llu irq=%llu actor=%llu key=%016llx occurrence=%llu script=%016llx pc=%llu range=%llu/%llu event=%x mode=%u status=%u",
        (unsigned long long)s->tick,(unsigned long long)s->irq,(unsigned long long)s->actor,(unsigned long long)s->key,(unsigned long long)s->occurrence,
        (unsigned long long)s->script,(unsigned long long)s->pc,(unsigned long long)s->begin,(unsigned long long)s->end,s->event,s->mode,s->status);
    p_lua_pushlstring(L,out,(size_t)n);return 1;
}
static int lua_npc_trigger(lua_State *L) {
    double ordinal=p_lua_tonumber(L,1);
    if(GetCurrentThreadId()!=ui_thread || !isfinite(ordinal) || ordinal<0 || floor(ordinal)!=ordinal) {p_lua_pushnil(L);return 1;}
    if(ordinal==0) {p_lua_pushnumber(L,npc_trigger_count);return 1;}
    if(ordinal>npc_trigger_count) {p_lua_pushnil(L);return 1;}
    npc_trigger_sample *s=&npc_triggers[(unsigned)ordinal-1];char out[1536];
    int n=snprintf(out,sizeof(out),"tick=%llu ordinal=%llu parent=%llu depth=%u status=%u legacy=%u key=%016llx cause=%016llx irq=%llu step=%llu actor=%llu parent_key=%016llx visit=%llu child=%llu action_program=%016llx action_pc=%llu type=%llx action=%llx program=%016llx pc=%llu caller=%llx rng=%016llx/%016llx cue=%s",
        (unsigned long long)s->tick,(unsigned long long)s->ordinal,(unsigned long long)s->parent,s->depth,s->status,s->legacy,(unsigned long long)s->key,
        (unsigned long long)s->cause,(unsigned long long)s->irq,(unsigned long long)s->step,(unsigned long long)s->actor,(unsigned long long)s->parent_key,
        (unsigned long long)s->visit,(unsigned long long)s->child,(unsigned long long)s->action_program,(unsigned long long)s->action_pc,
        (unsigned long long)s->action_type,(unsigned long long)s->action,(unsigned long long)s->program,(unsigned long long)s->pc,(unsigned long long)s->caller,
        (unsigned long long)s->before,(unsigned long long)s->after,s->cue);
    p_lua_pushlstring(L,out,(size_t)n);return 1;
}
static int lua_npc_trigger_clear(lua_State *L) {
    int ok=GetCurrentThreadId()==ui_thread && !npc_trigger_current && !npc_trigger_action_current && !npc_trigger_foreign_depth &&
        !npc_provenance_current && !npc_provenance_overflow_depth;
    if(ok) {npc_cause_count=0;npc_trigger_count=0;npc_provenance_count=0;}p_lua_pushnumber(L,ok);return 1;
}
static int lua_npc_provenance(lua_State *L) {
    double ordinal=p_lua_tonumber(L,1);
    if(GetCurrentThreadId()!=ui_thread || !isfinite(ordinal) || ordinal<0 || floor(ordinal)!=ordinal) {p_lua_pushnil(L);return 1;}
    if(ordinal==0) {p_lua_pushnumber(L,npc_provenance_count);return 1;}
    if(ordinal>npc_provenance_count) {p_lua_pushnil(L);return 1;}
    npc_provenance_sample *s=&npc_provenance_samples[(unsigned)ordinal-1];char out[8192];
    const char *event=s->event==0x580?"object_signalled":s->event==0x637?"cue_signalled":"unresolved";
    const char *time=s->state==2 && s->pending==2?"action_block_time":s->state==1 && s->pending==1?"waiting_time":"state_time";
    int n=snprintf(out,sizeof(out),"tick=%llu trigger=%llu flags=%u depth=%u cue=%llu:%s state=%u/%u block=%u time=%016llx time_role=%s event=%x event_name=%s",
        (unsigned long long)s->tick,(unsigned long long)s->trigger,s->flags,s->depth,(unsigned long long)s->cue.token,s->cue.name,
        s->state,s->pending,s->block,(unsigned long long)s->time,time,s->event,event);
    const char *links[]={"parent","template","root","namespace"};
    for(unsigned i=0;i<4;i++) n+=snprintf(out+n,sizeof(out)-(size_t)n," %s=%llu:%s",links[i],(unsigned long long)s->links[i].token,s->links[i].name);
    n+=snprintf(out+n,sizeof(out)-(size_t)n," ancestry=");
    if(!s->ancestry_count) n+=snprintf(out+n,sizeof(out)-(size_t)n,"none");
    for(unsigned i=0;i<s->ancestry_count;i++) n+=snprintf(out+n,sizeof(out)-(size_t)n,"%s%llu:%s",i?",":"",(unsigned long long)s->ancestry[i].token,s->ancestry[i].name);
    n+=snprintf(out+n,sizeof(out)-(size_t)n," values=");
    for(unsigned i=0;i<4;i++) n+=snprintf(out+n,sizeof(out)-(size_t)n,"%s%x:%u:%016llx",i?",":"",s->values[i].tag,s->values[i].kind,(unsigned long long)s->values[i].value);
    n+=snprintf(out+n,sizeof(out)-(size_t)n," owner_kind=%u owner_status=%u owner=%llu:%s owner_saved=%016llx owner_pc=%llu owner_type=%llx owner_action=%llx owner_caller=%llx owner_caller_raw=%llx owner_caller_source=%u",
        s->owner_kind,s->owner_status,(unsigned long long)s->owner.token,s->owner.name,(unsigned long long)s->owner_saved,
        (unsigned long long)s->owner_pc,(unsigned long long)s->owner_type,(unsigned long long)s->owner_action,(unsigned long long)s->owner_caller,
        (unsigned long long)s->owner_caller_raw,s->owner_caller_source);
    if(n<0 || n>=(int)sizeof(out)) {npc_provenance_failure();p_lua_pushnil(L);return 1;}
    p_lua_pushlstring(L,out,(size_t)n);return 1;
}
static int lua_npc_pilot_watch(lua_State *L) {
    double saved=p_lua_tonumber(L,1);
    int ok=saved==(double)NPC_PILOT_SAVED && npc_pilot_configure(NPC_PILOT_SAVED);
    p_lua_pushnumber(L,ok);return 1;
}
static int lua_npc_pilot(lua_State *L) {
    double ordinal=p_lua_tonumber(L,1);
    if(GetCurrentThreadId()!=ui_thread || !isfinite(ordinal) || ordinal<0 || floor(ordinal)!=ordinal) {p_lua_pushnil(L);return 1;}
    if(ordinal==0) {p_lua_pushnumber(L,npc_pilot_count);return 1;}
    if(ordinal>npc_pilot_count) {p_lua_pushnil(L);return 1;}
    /* Version2 integer maxima plus bounded names require1734 bytes with NUL. */
    npc_pilot_sample *s=&npc_pilots[(unsigned)ordinal-1];char out[2048];
    int n=snprintf(out,sizeof(out),"tick=%llu ordinal=%llu end_tick=%llu kind=%u nest=%llu depth=%u enter=%llu exit=%llu context=%llu saved=%016llx script=%s after_script=%s pc=%llu/%llu pc_role=%s flags=%x/%x event=%x event_role=stored_context types=%x/%x payloads=opaque mode=%u range=%llu/%llu rng=%016llx/%016llx returned=%u after_status=%u errors=%u parent_kind=%u parent_status=%u parent_self=%u parent_saved=%016llx parent_name=%s parent_pc=%llu parent_caller=%llx parent_caller_source=%u irq_caller_raw=%llx irq_caller=%llx irq_caller_source=%u",
        (unsigned long long)s->tick,(unsigned long long)s->ordinal,(unsigned long long)s->end_tick,s->kind,
        (unsigned long long)s->nest,s->depth,(unsigned long long)s->enter,(unsigned long long)s->exit,
        (unsigned long long)s->context,(unsigned long long)NPC_PILOT_SAVED,s->script,s->script_after,
        (unsigned long long)s->pc_before,(unsigned long long)s->pc_after,s->kind==3?"stored_context":"execution",
        s->flags_before,s->flags_after,s->event,s->types[0],s->types[1],s->mode,
        (unsigned long long)s->begin,(unsigned long long)s->end,(unsigned long long)s->rng_before,(unsigned long long)s->rng_after,
        s->returned,s->after_status,s->errors,s->parent_kind,s->parent_status,s->parent_self,(unsigned long long)s->parent_saved,s->parent_name,
        (unsigned long long)s->parent_pc,(unsigned long long)s->parent_caller,s->parent_caller_source,
        (unsigned long long)s->irq_origin.raw,(unsigned long long)s->irq_origin.caller,s->irq_origin.source);
    if(n<0 || n>=(int)sizeof(out)) {npc_pilot_failure();p_lua_pushnil(L);return 1;}
    p_lua_pushlstring(L,out,(size_t)n);return 1;
}
static int lua_npc_pilot_clear(lua_State *L) {
    p_lua_pushnumber(L,npc_pilot_clear());return 1;
}
static int lua_npc_exec(lua_State *L) {
    double ordinal=p_lua_tonumber(L,1);
    if(GetCurrentThreadId()!=ui_thread || !isfinite(ordinal) || ordinal<0 || floor(ordinal)!=ordinal) {p_lua_pushnil(L);return 1;}
    if(ordinal==0) {p_lua_pushnumber(L,npc_exec_count);return 1;}
    if(ordinal>npc_exec_count) {p_lua_pushnil(L);return 1;}
    npc_exec_sample *s=&npc_exec_samples[(unsigned)ordinal-1];char out[1024];
    int n=snprintf(out,sizeof(out),"tick=%llu ordinal=%llu parent=%llu depth=%u key=%016llx call=%llu program=%016llx pc=%llu before=%016llx scoped=%016llx after=%016llx restored=%016llx cue=%s",
        (unsigned long long)s->tick,(unsigned long long)s->ordinal,(unsigned long long)s->parent,s->depth,
        (unsigned long long)s->key,(unsigned long long)s->call,(unsigned long long)s->program,(unsigned long long)s->pc,
        (unsigned long long)s->before,(unsigned long long)s->scoped,(unsigned long long)s->after,(unsigned long long)s->restored,s->cue);
    p_lua_pushlstring(L,out,(size_t)n);return 1;
}
static int lua_npc_exec_clear(lua_State *L) {
    int ok=GetCurrentThreadId()==ui_thread;if(ok) npc_exec_count=0;p_lua_pushnumber(L,ok);return 1;
}
static int lua_npc_speak(lua_State *L) {
    double ordinal=p_lua_tonumber(L,1);
    if(GetCurrentThreadId()!=ui_thread || !isfinite(ordinal) || ordinal<0 || floor(ordinal)!=ordinal) {p_lua_pushnil(L);return 1;}
    if(ordinal==0) {p_lua_pushnumber(L,npc_speak_count);return 1;}
    if(ordinal>npc_speak_count) {p_lua_pushnil(L);return 1;}
    npc_speak_sample *s=&npc_speaks[(unsigned)ordinal-1];char out[1024];
    int n=snprintf(out,sizeof(out),"tick=%llu ordinal=%llu action=%llu exec=%llu saved=%016llx entity=%016llx caller=%llx clock=%016llx state=%u/%u handle=%x/%x page=%u/%u line=%u/%u duration=%016llx/%016llx start=%016llx/%016llx rng=%016llx/%016llx enqueue=%llu origin=%llu",
        (unsigned long long)s->tick,(unsigned long long)s->ordinal,(unsigned long long)s->action,(unsigned long long)s->exec,
        (unsigned long long)s->saved,(unsigned long long)s->entity,(unsigned long long)s->caller,(unsigned long long)s->clock,
        s->a.state,s->b.state,s->a.handle,s->b.handle,s->a.page,s->b.page,s->a.line,s->b.line,
        (unsigned long long)s->a.duration,(unsigned long long)s->b.duration,(unsigned long long)s->a.start,(unsigned long long)s->b.start,
        (unsigned long long)s->before,(unsigned long long)s->after,(unsigned long long)s->enqueue,(unsigned long long)s->origin);
    p_lua_pushlstring(L,out,(size_t)n);return 1;
}
static int lua_npc_speak_clear(lua_State *L) {
    int ok=GetCurrentThreadId()==ui_thread;if(ok) npc_speak_count=0;p_lua_pushnumber(L,ok);return 1;
}
static int lua_npc_enqueue(lua_State *L) {
    double ordinal=p_lua_tonumber(L,1);
    if(GetCurrentThreadId()!=ui_thread || !isfinite(ordinal) || ordinal<0 || floor(ordinal)!=ordinal) {p_lua_pushnil(L);return 1;}
    if(ordinal==0) {p_lua_pushnumber(L,npc_enqueue_count);return 1;}
    if(ordinal>npc_enqueue_count) {p_lua_pushnil(L);return 1;}
    npc_enqueue_sample *s=&npc_enqueues[(unsigned)ordinal-1];char out[2048];
    int n=snprintf(out,sizeof(out),"tick=%llu ordinal=%llu action=%llu exec=%llu saved=%016llx priority=%d interrupt=%u recipients=%016llx/%016llx flags=%x count=%u result=%u rng=%016llx/%016llx lines=",
        (unsigned long long)s->tick,(unsigned long long)s->ordinal,(unsigned long long)s->action,(unsigned long long)s->exec,
        (unsigned long long)s->saved,s->priority,s->interrupt,(unsigned long long)s->recipients[0],(unsigned long long)s->recipients[1],
        s->flags,s->count,s->result,(unsigned long long)s->before,(unsigned long long)s->after);
    if(!s->count) out[n++]='-';
    for(unsigned i=0;i<s->count;i++) n+=snprintf(out+n,sizeof(out)-(size_t)n,"%s%08x/%08x",i?",":"",s->lines[i][0],s->lines[i][1]);
    p_lua_pushlstring(L,out,(size_t)n);return 1;
}
static int lua_npc_enqueue_clear(lua_State *L) {
    int ok=GetCurrentThreadId()==ui_thread;if(ok) npc_enqueue_count=0;p_lua_pushnumber(L,ok);return 1;
}
static int lua_npc_finish(lua_State *L) {
    double ordinal=p_lua_tonumber(L,1);
    if(GetCurrentThreadId()!=ui_thread || !isfinite(ordinal) || ordinal<0 || floor(ordinal)!=ordinal) {p_lua_pushnil(L);return 1;}
    if(ordinal==0) {p_lua_pushnumber(L,npc_finish_count);return 1;}
    if(ordinal>npc_finish_count) {p_lua_pushnil(L);return 1;}
    npc_finish_sample *s=&npc_finishes[(unsigned)ordinal-1];char out[1024];
    int n=snprintf(out,sizeof(out),"tick=%llu ordinal=%llu enqueue=%llu origin=%llu saved=%016llx caller=%llx interrupted=%u audio=%u state=%u handle=%x page=%u line=%u duration=%016llx start=%016llx clock=%016llx flags=%u/%u/%u rng=%016llx/%016llx",
        (unsigned long long)s->tick,(unsigned long long)s->ordinal,(unsigned long long)s->enqueue,(unsigned long long)s->origin,
        (unsigned long long)s->saved,(unsigned long long)s->caller,s->interrupted,s->audio,s->state.state,s->state.handle,s->state.page,s->state.line,
        (unsigned long long)s->state.duration,(unsigned long long)s->state.start,(unsigned long long)s->clock,s->flags[0],s->flags[1],s->flags[2],
        (unsigned long long)s->before,(unsigned long long)s->after);
    p_lua_pushlstring(L,out,(size_t)n);return 1;
}
static int lua_npc_finish_clear(lua_State *L) {
    int ok=GetCurrentThreadId()==ui_thread;if(ok) npc_finish_count=0;p_lua_pushnumber(L,ok);return 1;
}
static int lua_npc_ready(lua_State *L) {
    double ordinal=p_lua_tonumber(L,1);
    if(GetCurrentThreadId()!=ui_thread || !isfinite(ordinal) || ordinal<0 || floor(ordinal)!=ordinal) {p_lua_pushnil(L);return 1;}
    if(ordinal==0) {p_lua_pushnumber(L,npc_ready_count);return 1;}
    if(ordinal>npc_ready_count) {p_lua_pushnil(L);return 1;}
    npc_ready_sample *s=&npc_ready_samples[(unsigned)ordinal-1];char out[768];
    int n=snprintf(out,sizeof(out),"tick=%llu ordinal=%llu enqueue=%llu origin=%llu saved=%016llx start_event=%llu generation=%llu page=%u line=%u duration=%016llx estimate=%016llx start=%016llx clock=%016llx repeat=%u",
        (unsigned long long)s->tick,(unsigned long long)s->ordinal,(unsigned long long)s->enqueue,(unsigned long long)s->origin,(unsigned long long)s->saved,
        (unsigned long long)s->start_event,(unsigned long long)s->generation,s->page,s->line,(unsigned long long)s->duration,(unsigned long long)s->estimate,
        (unsigned long long)s->start,(unsigned long long)s->clock,s->repeat);
    p_lua_pushlstring(L,out,(size_t)n);return 1;
}
static int lua_npc_ready_clear(lua_State *L) {
    int ok=GetCurrentThreadId()==ui_thread;if(ok) npc_ready_count=0;p_lua_pushnumber(L,ok);return 1;
}
static int lua_npc_deadline(lua_State *L) {
    double ordinal=p_lua_tonumber(L,1);
    if(GetCurrentThreadId()!=ui_thread || !isfinite(ordinal) || ordinal<0 || floor(ordinal)!=ordinal) {p_lua_pushnil(L);return 1;}
    if(ordinal==0) {p_lua_pushnumber(L,npc_deadline_count);return 1;}
    if(ordinal>npc_deadline_count) {p_lua_pushnil(L);return 1;}
    npc_deadline_sample *s=&npc_deadlines[(unsigned)ordinal-1];char out[768];
    int n=snprintf(out,sizeof(out),"tick=%llu ordinal=%llu enqueue=%llu origin=%llu saved=%016llx page=%u line=%u duration=%016llx start=%016llx clock=%016llx early=%u",
        (unsigned long long)s->tick,(unsigned long long)s->ordinal,(unsigned long long)s->enqueue,(unsigned long long)s->origin,(unsigned long long)s->saved,
        s->page,s->line,(unsigned long long)s->duration,(unsigned long long)s->start,(unsigned long long)s->clock,s->early);
    p_lua_pushlstring(L,out,(size_t)n);return 1;
}
static int lua_speech_time(lua_State *L) {p_lua_pushnumber(L,speech_time_arm());return 1;}
static int lua_speech_time_status(lua_State *L) {
    char out[384];int n=accept_ui()?speech_time_status(out,sizeof(out)):0;
    if(n) p_lua_pushlstring(L,out,(size_t)n);else p_lua_pushnil(L);return 1;
}
static int lua_speech_time_row(lua_State *L) {
    uint64_t index;char out[384];int n=accept_ui() && lua_index_arg(L,1,&index)?speech_time_row_text(index,out,sizeof(out)):0;
    if(n) p_lua_pushlstring(L,out,(size_t)n);else p_lua_pushnil(L);return 1;
}
static int lua_npc_deadline_clear(lua_State *L) {
    int ok=GetCurrentThreadId()==ui_thread;if(ok) npc_deadline_count=0;p_lua_pushnumber(L,ok);return 1;
}
static int lua_contact(lua_State *L) {
    double ordinal=p_lua_tonumber(L,1);
    if(GetCurrentThreadId()!=ui_thread || !isfinite(ordinal) || ordinal<0 || floor(ordinal)!=ordinal) {p_lua_pushnil(L);return 1;}
    if(ordinal==0) {p_lua_pushnumber(L,contact_event_count);return 1;}
    if(ordinal>contact_event_count) {p_lua_pushnil(L);return 1;}
    contact_event *e=&contact_events[(unsigned)ordinal-1];char out[8192];
    int n=snprintf(out,sizeof(out),"tick=%llu ordinal=%llu added=%u count=%u subshape=%08x,%08x base=",
        (unsigned long long)e->tick,(unsigned long long)e->ordinal,e->added,e->count,e->subshape[0],e->subshape[1]);
    for(unsigned i=0;i<3;i++) n+=snprintf(out+n,sizeof(out)-(size_t)n,"%08x",e->base[i]);
    n+=snprintf(out+n,sizeof(out)-(size_t)n," normal=");
    for(unsigned i=0;i<3;i++) n+=snprintf(out+n,sizeof(out)-(size_t)n,"%08x",e->normal[i]);
    n+=snprintf(out+n,sizeof(out)-(size_t)n," depth=%08x",e->depth);
    for(unsigned j=0;j<2;j++) {
        contact_body *b=&e->bodies[j];
        n+=snprintf(out+n,sizeof(out)-(size_t)n," shape_due%u=%016llx",j,(unsigned long long)b->shape_due);
        n+=snprintf(out+n,sizeof(out)-(size_t)n," record%u=%u",j,b->record_kind);
        n+=snprintf(out+n,sizeof(out)-(size_t)n," body%u=%u:%08x:%llx:%llx:%llx:",j,b->actor,b->body_id,
            (unsigned long long)b->component_id,(unsigned long long)b->component_type,(unsigned long long)b->shape_type);
        for(unsigned i=0;i<8;i++) if(i!=3) n+=snprintf(out+n,sizeof(out)-(size_t)n,"%08x",b->pose[i]);
        n+=snprintf(out+n,sizeof(out)-(size_t)n,":");
        for(unsigned i=0;i<8;i++) if(i!=3 && i!=7) n+=snprintf(out+n,sizeof(out)-(size_t)n,"%08x",b->velocity[i]);
        n+=snprintf(out+n,sizeof(out)-(size_t)n," points%u=",j);
        for(unsigned point=0;point<e->count;point++) for(unsigned k=0;k<3;k++)
            n+=snprintf(out+n,sizeof(out)-(size_t)n,"%08x",e->points[j][point][k]);
        n+=snprintf(out+n,sizeof(out)-(size_t)n," settings%u=",j);
        for(unsigned i=0;i<6;i++) n+=snprintf(out+n,sizeof(out)-(size_t)n,"%08x",e->settings[j][i]);
        n+=snprintf(out+n,sizeof(out)-(size_t)n,":%02x:",((unsigned char*)e->settings[j])[0x18]);
        for(unsigned i=8;i<15;i++) if(i!=11) n+=snprintf(out+n,sizeof(out)-(size_t)n,"%08x",e->settings[j][i]);
    }
    p_lua_pushlstring(L,out,(size_t)n);return 1;
}
static int lua_contact_clear(lua_State *L) {
    int ok=GetCurrentThreadId()==ui_thread;if(ok) {contact_event_count=0;contact_properties_count=0;}
    p_lua_pushnumber(L,ok);return 1;
}
/* Process-local active/island indices explain traversal order. They are kept
 * in a separate trace so physical contact comparison remains unchanged. */
static int lua_contact_order(lua_State *L) {
    double ordinal=p_lua_tonumber(L,1);
    if(GetCurrentThreadId()!=ui_thread || !isfinite(ordinal) || ordinal<1 ||
       floor(ordinal)!=ordinal || ordinal>contact_event_count) {p_lua_pushnil(L);return 1;}
    contact_event *e=&contact_events[(unsigned)ordinal-1];char out[256];
    int n=snprintf(out,sizeof(out),"tick=%llu ordinal=%llu",
        (unsigned long long)e->tick,(unsigned long long)e->ordinal);
    for(unsigned i=0;i<2;i++) {
        contact_body *b=&e->bodies[i];
        n+=snprintf(out+n,sizeof(out)-(size_t)n," body%u=%08x:%08x:%u:%04x:%02x:%02x:%02x:%02x",
            i,b->active_index,b->island_index,b->scene,b->layer,b->body_type,
            b->broadphase_layer,b->motion_type,b->flags);
    }
    p_lua_pushlstring(L,out,(size_t)n);return 1;
}
static int lua_contact_properties(lua_State *L) {
    double ordinal=p_lua_tonumber(L,1);
    if(GetCurrentThreadId()!=ui_thread || !isfinite(ordinal) || ordinal<0 ||
       floor(ordinal)!=ordinal || ordinal>contact_properties_count) {p_lua_pushnil(L);return 1;}
    if(ordinal==0) {p_lua_pushnumber(L,contact_properties_count);return 1;}
    contact_properties_event *e=&contact_properties_events[(unsigned)ordinal-1];char out[768];
    int n=snprintf(out,sizeof(out),"tick=%llu ordinal=%llu id=%u",
        (unsigned long long)e->tick,(unsigned long long)e->ordinal,e->actor);
    for(unsigned stage=0;stage<2;stage++) for(unsigned i=0;i<2;i++) {
        contact_properties_body *s=stage?&e->after[i]:&e->before[i];contact_body *b=&s->body;
        n+=snprintf(out+n,sizeof(out)-(size_t)n," %s%u=",stage?"after":"before",i);
        if(!s->present) n+=snprintf(out+n,sizeof(out)-(size_t)n,"none");
        else n+=snprintf(out+n,sizeof(out)-(size_t)n,"%08x:%08x:%08x:%u:%04x:%02x:%02x:%08x:%08x:%02x",
            b->body_id,b->active_index,b->island_index,b->scene,b->layer,b->motion_type,s->quality,s->group,s->filter,b->flags);
    }
    n+=snprintf(out+n,sizeof(out)-(size_t)n," stack=");
    for(unsigned i=0;i<8;i++) n+=snprintf(out+n,sizeof(out)-(size_t)n,"%s%x",i?",":"",e->stack[i]);
    p_lua_pushlstring(L,out,(size_t)n);return 1;
}
static int lua_damage(lua_State *L) {
    double ordinal=p_lua_tonumber(L,1);
    if(GetCurrentThreadId()!=ui_thread || !isfinite(ordinal) || ordinal<0 || floor(ordinal)!=ordinal) {p_lua_pushnil(L);return 1;}
    if(ordinal==0) {p_lua_pushnumber(L,damage_event_count);return 1;}
    if(ordinal>damage_event_count) {p_lua_pushnil(L);return 1;}
    damage_event *e=&damage_events[(unsigned)ordinal-1];char out[512];
    int n=snprintf(out,sizeof(out),"id=%u tick=%llu ordinal=%llu time=%016llx amount=%016llx absorbed=%016llx priority=%d before=%016llx,%016llx after=%016llx,%016llx stack=",
        e->actor,(unsigned long long)e->tick,(unsigned long long)e->ordinal,(unsigned long long)e->time,
        (unsigned long long)e->amount,(unsigned long long)e->absorbed,e->priority,(unsigned long long)e->before[0],
        (unsigned long long)e->before[1],(unsigned long long)e->after[0],(unsigned long long)e->after[1]);
    for(unsigned i=0;i<8;i++) n+=snprintf(out+n,sizeof(out)-(size_t)n,"%s%x",i?",":"",e->stack[i]);
    p_lua_pushlstring(L,out,(size_t)n);return 1;
}
static int lua_damage_clear(lua_State *L) {
    int ok=GetCurrentThreadId()==ui_thread;if(ok) damage_event_count=0;
    p_lua_pushnumber(L,ok);return 1;
}
static int lua_gravidar(lua_State *L) {
    double actor=p_lua_tonumber(L,1);
    if((!gravidar_installed && !gravidar_restored) || GetCurrentThreadId()!=ui_thread || !isfinite(actor) || !actor_number_is_ship(actor)) {p_lua_pushnil(L);return 1;}
    gravidar_sample *s=&gravidar_samples[(unsigned)actor-1];char out[384];
    int n=snprintf(out,sizeof(out),"tick=%llu calls=%llu time=%016llx before=%016llx,%016llx,%016llx after=%016llx,%016llx,%016llx rng_before=%016llx rng_after=%016llx",
        (unsigned long long)s->tick,(unsigned long long)s->calls,(unsigned long long)s->time,
        (unsigned long long)s->before[0],(unsigned long long)s->before[1],(unsigned long long)s->before[2],
        (unsigned long long)s->after[0],(unsigned long long)s->after[1],(unsigned long long)s->after[2],
        (unsigned long long)s->rng_before,(unsigned long long)s->rng_after);
    p_lua_pushlstring(L,out,(size_t)n);return 1;
}
static int lua_gravidar_contacts(lua_State *L) {
    double actor=p_lua_tonumber(L,1),stage=p_lua_tonumber(L,2);
    if((!gravidar_installed && !gravidar_restored) || GetCurrentThreadId()!=ui_thread ||
       !isfinite(actor) || !actor_number_is_ship(actor) ||
       !isfinite(stage) || stage<1 || stage>8 || floor(stage)!=stage) {p_lua_pushnil(L);return 1;}
    gravidar_sample *s=&gravidar_samples[(unsigned)actor-1];
    gravidar_contacts *v=&s->contacts[(unsigned)stage-1];char out[8192];
    int n=snprintf(out,sizeof(out),"tick=%llu calls=%llu stage=%u present=%u count=%u ids=",
        (unsigned long long)s->tick,(unsigned long long)s->calls,(unsigned)stage,v->present,v->count);
    if(!v->count) out[n++]='-';
    for(unsigned i=0;i<v->count;i++) {
        unsigned mapped=0;
        for(unsigned j=0;j<ACTOR_CAPACITY;j++) if(actor_ids[j] && actor_ids[j]==v->ids[i]) {mapped=j+1;break;}
        int used=snprintf(out+n,sizeof(out)-(size_t)n,"%s%016llx/%u",i?",":"",(unsigned long long)v->ids[i],mapped);
        if(used<0 || (size_t)used>=sizeof(out)-(size_t)n) {p_lua_pushnil(L);return 1;}n+=used;
    }
    p_lua_pushlstring(L,out,(size_t)n);return 1;
}
static int lua_radar(lua_State *L) {
    double ordinal=p_lua_tonumber(L,1);
    if(GetCurrentThreadId()!=ui_thread || !isfinite(ordinal) || ordinal<0 || floor(ordinal)!=ordinal) {p_lua_pushnil(L);return 1;}
    if(ordinal==0) {p_lua_pushnumber(L,radar_event_count);return 1;}
    if(ordinal>radar_event_count) {p_lua_pushnil(L);return 1;}
    radar_event *e=&radar_events[(unsigned)ordinal-1];char out[256];
    int n=snprintf(out,sizeof(out),"id=%u tick=%llu ordinal=%llu source=%u flags=%u script=%s",
        e->actor,(unsigned long long)e->tick,(unsigned long long)e->ordinal,e->source,e->flags,e->script);
    p_lua_pushlstring(L,out,(size_t)n);return 1;
}
static int lua_radar_clear(lua_State *L) {
    int ok=GetCurrentThreadId()==ui_thread;if(ok) radar_event_count=0;
    p_lua_pushnumber(L,ok);return 1;
}
static int lua_attention(lua_State *L) {
    double actor=p_lua_tonumber(L,1);
    if(!attention_installed || GetCurrentThreadId()!=ui_thread || !isfinite(actor) || !actor_number_is_ship(actor)) {p_lua_pushnil(L);return 1;}
    attention_sample *s=&attention_samples[(unsigned)actor-1];char out[384];
    int n=snprintf(out,sizeof(out),"tick=%llu calls=%llu time=%016llx level_before=%u level_after=%u due_before=%016llx due_after=%016llx initialized=%u rng_before=%016llx rng_after=%016llx",
        (unsigned long long)s->tick,(unsigned long long)s->calls,(unsigned long long)s->time,s->level_before,s->level_after,
        (unsigned long long)s->due_before,(unsigned long long)s->due_after,s->initialized,(unsigned long long)s->before,(unsigned long long)s->after);
    p_lua_pushlstring(L,out,(size_t)n);return 1;
}
#include "lockstep_portable_windows_lua.h"
#include "lockstep_rotation_win_lua.h"
GATE_EXPORT int luaopen_x4lan_gate(lua_State *L) {
    HMODULE runtime=GetModuleHandleW(L"lua51_64.dll");if(!runtime) return 0;
    x4_select_running();
#define RESOLVE(name) p_##name=(void*)GetProcAddress(runtime,#name);if(!p_##name) return 0
    RESOLVE(lua_tonumber);RESOLVE(lua_tolstring);RESOLVE(lua_pushnumber);RESOLVE(lua_pushnil);RESOLVE(lua_pushlstring);
    RESOLVE(lua_createtable);RESOLVE(lua_setfield);RESOLVE(lua_pushcclosure);
#undef RESOLVE
    p_lua_rawseti=(void*)GetProcAddress(runtime,"lua_rawseti");
    p_lua_touserdata=(void*)GetProcAddress(runtime,"lua_touserdata");
    p_lua_createtable(L,0,4);
#define METHOD(name) p_lua_pushcclosure(L,lua_##name,0);p_lua_setfield(L,-2,#name)
    METHOD(sha256);METHOD(x4_build);
    METHOD(hud_event);METHOD(hud_event_status);METHOD(hud_mission);METHOD(mpp_claim_up);
    METHOD(border_census);METHOD(border_census_status);METHOD(border_row);METHOD(path_keyed);METHOD(dock_path_group);METHOD(dock_path_group_row);
    METHOD(start);METHOD(report);METHOD(poll);METHOD(ui_key);METHOD(ui_key_map);METHOD(ui_foreground);METHOD(stop);METHOD(spent);METHOD(runtime_ids_again);METHOD(image_take);METHOD(unhook);METHOD(image_status);METHOD(again_state);METHOD(again_clock_reset);METHOD(players_drop);METHOD(again_values);METHOD(release);METHOD(actor);METHOD(boot);METHOD(load_requested);METHOD(frame_timing);METHOD(memory_status);METHOD(qpc_us);METHOD(timer_resolution);METHOD(timer_resolution_status);METHOD(full_speed);METHOD(cpu_home);METHOD(cpu_home_status);METHOD(boot_rng_anchor);METHOD(boot_rng_anchor_status);METHOD(path_determinism);METHOD(path_determinism_status);METHOD(path_determinism_restamp);METHOD(path_determinism_fast);METHOD(path_determinism_early);METHOD(travel_determinism);METHOD(travel_determinism_status);METHOD(path_parallel);METHOD(path_parallel_status);METHOD(path_stamp_status);METHOD(path_pass_status);METHOD(gravidar_overlap);METHOD(gravidar_overlap_status);METHOD(gravidar_players);METHOD(gravidar_players_status);METHOD(gravidar_scanned);METHOD(gravidar_turn);METHOD(ai_schedule);METHOD(ai_schedule_status);METHOD(ai_schedule_fallbacks);METHOD(thread_rng);METHOD(event_order);METHOD(event_order_status);METHOD(event_rows);METHOD(event_order_row);METHOD(script_rng);METHOD(script_rng_status);METHOD(script_rng_row);METHOD(md_timed_rng);METHOD(md_timed_rng_status);METHOD(boot_hold);METHOD(boot_hold_status);METHOD(md_resume_rng);METHOD(md_resume_rng_status);METHOD(md_resume_rng_row);METHOD(ai_wait_rng);METHOD(ai_wait_rng_status);METHOD(ai_wait_rng_row);METHOD(gravidar_key);METHOD(gravidar_time);METHOD(gravidar_key_status);METHOD(gravidar_watch);METHOD(gravidar_watch_row);METHOD(gravidar_watch_set);METHOD(gravidar_watch_status);METHOD(gravidar_posts);METHOD(gravidar_posts_probe);METHOD(gravidar_posts_status);METHOD(gravidar_post_row);METHOD(gravidar_wide);METHOD(gravidar_wide_status);METHOD(job_rng);METHOD(job_rng_status);METHOD(job_rng_row);METHOD(flight);METHOD(avoidance);METHOD(ai);METHOD(agent);METHOD(ship);METHOD(travel_snapshot);METHOD(travel_snapshot_status);METHOD(event_rng);METHOD(event_rng_status);METHOD(event_rng_row);
    METHOD(render_rng_split);METHOD(render_rng_split_status);METHOD(camera_perturb);METHOD(camera_perturb_status);
    METHOD(bullet_cadence);METHOD(bullet_cadence_status);METHOD(speak_timer);METHOD(speak_timer_status);METHOD(speech_local);METHOD(speech_conv_note);METHOD(speech_local_frame);METHOD(speech_local_status);METHOD(speech_local_rows);METHOD(speech_clock);METHOD(speech_clock_status);METHOD(world_hash_shields);METHOD(world_hash_shields_status);METHOD(nav_cadence);METHOD(nav_cadence_status);METHOD(nav_cadence_row);METHOD(nav_cadence_watch);METHOD(nav_probe_init);METHOD(draw_watch_add);METHOD(draw_watch_frame);METHOD(draw_watch_frame_end);METHOD(draw_watch);METHOD(draw_watch_status);METHOD(draw_watch_row);METHOD(nav_params_init);METHOD(nav_player);METHOD(nav_player_status);METHOD(command_order);METHOD(command_order_status);METHOD(command_order_row);METHOD(attention_all);METHOD(attention_all_status);METHOD(command_order_rows);METHOD(ship_sound_rng);METHOD(ship_sound_rng_status);METHOD(draw_watch_stray);METHOD(player_timer);METHOD(player_timer_status);METHOD(hazard_check);METHOD(hazard_check_status);METHOD(warp_rng);METHOD(warp_rng_status);METHOD(warp_rng_row);METHOD(island_order);METHOD(island_order_status);METHOD(solver_init);METHOD(solver_init_status);METHOD(solver_init_row);METHOD(solver_init_site);METHOD(contact_orient);METHOD(contact_orient_status);METHOD(constraint_diag);METHOD(constraint);METHOD(constraint_clear);METHOD(constraint_status);METHOD(fit_rows);METHOD(fit_row);METHOD(fit_status);METHOD(bank_watch);METHOD(bank_watch_row);METHOD(bank_watch_status);METHOD(body_watch);METHOD(body_watch_row);METHOD(body_watch_status);METHOD(health_watch);METHOD(health_watch_tick);METHOD(health_watch_row);METHOD(health_watch_status);METHOD(transition_rows);METHOD(transition_rows_status);METHOD(transition_row);METHOD(tempzone_order);METHOD(tempzone_live);METHOD(tempzone_record);METHOD(tempzone_order_status);METHOD(tempzone_order_row);METHOD(unwind_status);METHOD(code_protect_status);METHOD(unwind_row);METHOD(unwind_compare);METHOD(unwind_fast);METHOD(scope_flags);METHOD(scope_flags_status);METHOD(gravidar_wide_plans);METHOD(unwind_audit);METHOD(unwind_audit_row);
    METHOD(view_points);METHOD(view_present);METHOD(view_points_frame);METHOD(view_points_status);METHOD(view_points_rows);METHOD(view_points_row);METHOD(view_points_triggers);METHOD(view_cameras);METHOD(view_cameras_animated);METHOD(view_cameras_status);METHOD(scan_long);METHOD(scan_long_status);METHOD(scan_long_look);METHOD(scan_mode);METHOD(scan_mode_status);METHOD(seta);METHOD(seta_status);METHOD(seta_state);METHOD(scan_start);METHOD(scan_diag);METHOD(scan_trace);METHOD(view_points_ui);METHOD(view_points_source);METHOD(region_camera);METHOD(region_camera_frame);METHOD(region_camera_uncovered);METHOD(region_camera_standins);METHOD(view_points_max);METHOD(pilot_slots_registry);METHOD(missions_per_player);METHOD(mpp_claim);METHOD(mpp_scope);METHOD(mpp_unscope);METHOD(mpp_status);METHOD(mpp_sched);METHOD(mpp_owner);METHOD(mpp_generate);METHOD(mpp_story);METHOD(mpp_first);METHOD(md_presentation);METHOD(md_presentation_help);METHOD(speech_line_picture);METHOD(md_presentation_status);METHOD(md_media);METHOD(area_jobs);METHOD(area_jobs_status);METHOD(area_jobs_defer);METHOD(area_jobs_slow);METHOD(area_jobs_row);METHOD(shared_listeners);METHOD(autopilot_handover);METHOD(shared_chains);METHOD(shared_kinds);METHOD(faction_notices);METHOD(ui_plan_events);METHOD(md_media_frame);METHOD(md_media_status);METHOD(md_media_answer);METHOD(md_media_actor);METHOD(md_media_question);METHOD(md_menu_state);METHOD(md_menu_state_status);METHOD(mpp_state);METHOD(mpp_restore);METHOD(mpp_active_set);METHOD(mpp_active_repair);METHOD(mpp_active_of);METHOD(conversation_owner);METHOD(conversation_ends);METHOD(conversation_owner_frame);METHOD(conversation_owner_take);METHOD(conversation_owner_may);METHOD(conversation_owner_status);METHOD(conversation_owner_state);METHOD(conversation_owner_restore);METHOD(mpp_ai_frames);METHOD(mpp_notices);METHOD(shared_groups);METHOD(mpp_waypoint);METHOD(mpp_discovery);METHOD(mpp_notice_rows);METHOD(region_camera_status);METHOD(field_scan_status);METHOD(quiet_cells_status);METHOD(region_camera_effect_row);METHOD(region_camera_policy_rows);METHOD(region_camera_policy_row);METHOD(region_camera_highway_rows);METHOD(region_camera_highway_row);METHOD(weapon_fire_rng);METHOD(weapon_fire_rng_status);METHOD(motion_watch);METHOD(motion_watch_zone);METHOD(motion_watch_zone_xs);METHOD(motion_watch_digest);METHOD(motion_watch_doors);METHOD(motion_watch_door_row);METHOD(motion_watch_splines);METHOD(motion_watch_spline_every);METHOD(motion_watch_spline_row);METHOD(spline_join_all);METHOD(motion_watch_frame);METHOD(motion_watch_row);METHOD(motion_watch_status);METHOD(motion_watch_orders);METHOD(motion_watch_order_row);METHOD(motion_watch_target_row);METHOD(motion_watch_event_row);METHOD(motion_watch_refresh_row);METHOD(wreck_watch);METHOD(wreck_watch_frame);METHOD(wreck_watch_row);METHOD(wreck_watch_write_row);METHOD(wreck_watch_status);METHOD(engine_refresh_rng);METHOD(engine_refresh_rng_status);METHOD(build_rng);METHOD(highway_players);METHOD(highway_players_status);METHOD(pilot_travel);METHOD(pilot_travel_status);METHOD(ship_bodies);METHOD(ship_bodies_status);METHOD(gate_sweep);METHOD(gate_sweep_status);METHOD(turret_assist);METHOD(turret_assist_status);METHOD(turret_boot);METHOD(turret_boot_status);METHOD(dock_store);METHOD(dock_store_status);METHOD(build_rng_status);METHOD(ui_cargo);METHOD(ui_cargo_status);METHOD(ui_cargo_row);METHOD(supply_rows);METHOD(supply_rows_status);METHOD(supply_row);METHOD(ui_lazy);METHOD(ui_lazy_status);METHOD(ui_lazy_row);METHOD(portable_math);METHOD(portable_math_status);METHOD(safe_pos_order);METHOD(safe_pos_order_status);METHOD(safe_pos_dump);METHOD(nav_refresh_watch);METHOD(nav_refresh_watch_owner);METHOD(nav_refresh_watch_window);METHOD(nav_local_hold);METHOD(nav_local_hold_status);METHOD(nav_local_hold_rows);METHOD(nav_stores);METHOD(nav_stores_status);METHOD(nav_stores_rows);METHOD(impulse_diag);METHOD(impulse_status);METHOD(impulse);METHOD(ik_joints);METHOD(object_words);METHOD(body_look);METHOD(weapon_check);METHOD(nav_refresh_watch_status);METHOD(spline_calc_watch);METHOD(spline_calc_watch_status);METHOD(spline_phase);METHOD(route_queue_watch);METHOD(nav_search);METHOD(nav_search_watch);METHOD(nav_search_status);METHOD(spline_calc_delay);METHOD(exact_reciprocal);METHOD(exact_reciprocal_status);METHOD(fp_env);METHOD(fp_env_status);METHOD(decimal);METHOD(decimal_status);METHOD(supply_wants);METHOD(supply_wants_status);METHOD(supply_wants_row);METHOD(macro_arena);METHOD(macro_arena_status);METHOD(macro_arena_row);METHOD(pick_order);METHOD(pick_order_status);METHOD(pick_order_row);METHOD(order_canon);METHOD(order_canon_status);METHOD(order_canon_row);METHOD(address_order);METHOD(address_order_status);METHOD(address_order_row);METHOD(loadout_order);METHOD(loadout_order_status);METHOD(loadout_order_row);METHOD(step_trace);METHOD(step_trace_arm);METHOD(step_trace_status);METHOD(step_trace_row);METHOD(step_chain);METHOD(fp_redirect);METHOD(fp_redirect_watch);METHOD(fp_redirect_status);METHOD(fp_redirect_row);METHOD(coverage);METHOD(coverage_frame);METHOD(coverage_status);METHOD(coverage_row);METHOD(runtime_ids);METHOD(runtime_ids_recycle);METHOD(runtime_ids_recycle_report);METHOD(runtime_ids_recycle_refused);METHOD(runtime_ids_recycle_agree);METHOD(runtime_ids_recycle_status);METHOD(runtime_ids_local);METHOD(runtime_ids_probe);METHOD(runtime_ids_status);METHOD(runtime_ids_word);METHOD(runtime_ids_map_row);METHOD(runtime_ids_caller_row);METHOD(runtime_ids_rows);METHOD(runtime_ids_row);METHOD(runtime_ids_removes);METHOD(runtime_ids_remove_row);METHOD(death_all);METHOD(death_all_status);METHOD(death_all_row);METHOD(wreck_clock);METHOD(wreck_clock_row);METHOD(view_slots);METHOD(guidance_local);METHOD(tempzone_local);METHOD(tempzone_local_status);METHOD(id_maps);METHOD(id_maps_status);METHOD(tempzone_local_course);METHOD(guidance_local_status);METHOD(view_points_mask);METHOD(view_phantoms);METHOD(view_phantom_route);METHOD(hybrid);METHOD(hybrid_frame);METHOD(hybrid_proposal);METHOD(hybrid_apply);METHOD(hybrid_census);METHOD(hybrid_private);METHOD(hybrid_inside);METHOD(hybrid_status);METHOD(hybrid_back);METHOD(sample_profile);METHOD(sample_profile_status);METHOD(sample_profile_row);METHOD(sample_profile_thread);METHOD(attention_census);METHOD(attention_census_run);METHOD(attention_census_row);METHOD(sample_spike_ms);METHOD(sample_spike);METHOD(path_join_row);METHOD(fp_redirect_solver);METHOD(fp_redirect_drones);METHOD(fp_attack);METHOD(fp_attack_watch);METHOD(fp_attack_status);METHOD(fp_attack_row);METHOD(runtime_ids_ui_elements);METHOD(runtime_ids_ui_elements_status);METHOD(nav_probes);METHOD(swarm_seed);METHOD(swarm_seed_status);METHOD(zone_pending);METHOD(zone_pending_status);METHOD(anark_watch);METHOD(anark_watch_status);METHOD(anim_listeners);METHOD(anim_listeners_status);METHOD(anim_listeners_row);METHOD(anim_watch);METHOD(anim_watch_row);METHOD(undock_screen);METHOD(undock_screen_status);METHOD(company_accounts);METHOD(company_accounts_status);METHOD(faction_present);METHOD(faction_discover);METHOD(faction_present_status);METHOD(faction_present_open);METHOD(escort_present);METHOD(escort_present_set);METHOD(order_drag_arm);METHOD(order_drag);METHOD(escort_present_status);METHOD(player_colours);METHOD(player_colours_set);METHOD(player_colours_status);METHOD(render_stats);METHOD(sound_census);METHOD(hud_boxes);METHOD(hud_boxes_status);METHOD(md_fullscreen);METHOD(md_fullscreen_owner);METHOD(md_fullscreen_status);METHOD(cover_slots);METHOD(cover_slots_status);METHOD(cover_slots_look);METHOD(hud_weapons);METHOD(pilot_bomb);METHOD(pilot_bomb_script);METHOD(pilot_bomb_status);METHOD(hud_weapons_status);METHOD(anim_clock);METHOD(anim_clock_present);METHOD(anim_clock_rest);METHOD(anim_clock_status);METHOD(anim_clock_hold_row);METHOD(anim_clock_def_row);METHOD(mode_tint);METHOD(mode_tint_look);
    METHOD(engine_event);
    METHOD(motion_digest);METHOD(motion_digest_status);METHOD(motion_digest_rows);
    METHOD(physics_trace);METHOD(physics_trace_status);METHOD(physics_trace_row);METHOD(body_order);METHOD(body_order_status);METHOD(body_order_row);METHOD(physics_trace_children);METHOD(physics_trace_saved);METHOD(physics_trace_from);
    METHOD(shape_order);METHOD(shape_order_status);METHOD(shape_order_row);METHOD(shape_keep);
    METHOD(character_play);METHOD(character_play_status);METHOD(character_play_row);METHOD(character_keep);METHOD(character_near);METHOD(character_near_activation);METHOD(character_play_noload);METHOD(character_view_loads);
    METHOD(anim_load);METHOD(anim_load_status);METHOD(anim_load_row);
    METHOD(present_rng);METHOD(present_rng_status);METHOD(present_rng_row);METHOD(present_rng_trace);
    METHOD(ui_codes);METHOD(ui_codes_status);
    METHOD(nav_octree);METHOD(nav_octree_status);METHOD(nav_octree_row);METHOD(nav_octree_report);METHOD(nav_octree_agree);METHOD(nav_octree_lookup_row);METHOD(nav_octree_sites);METHOD(nav_octree_sites_status);METHOD(nav_octree_site_row);METHOD(nav_mesh);METHOD(nav_mesh_window);METHOD(nav_mesh_report);METHOD(nav_mesh_agree);METHOD(nav_mesh_slow);METHOD(nav_mesh_status);METHOD(nav_mesh_frame);METHOD(nav_mesh_row);METHOD(nav_mesh_watch);METHOD(nav_mesh_req_row);METHOD(nav_mesh_geom_row);
    METHOD(camera_offset);METHOD(camera_offset_status);METHOD(camera_anchor);METHOD(camera_anchor_keys);METHOD(camera_anchor_status);
    METHOD(ui_holds);METHOD(ui_holds_status);METHOD(view_events);METHOD(view_events_status);METHOD(map_specs);METHOD(map_specs_status);METHOD(map_fresh_wants);METHOD(map_fresh_add);METHOD(map_fresh_row);METHOD(map_fresh_status);METHOD(local_audio);METHOD(local_audio_status);METHOD(fpc_base);METHOD(fpc_base_status);METHOD(fpc_seat);METHOD(fpc_seat_status);METHOD(talk_look);METHOD(talk_look_rows);METHOD(talk_look_row);METHOD(talk_look_status);METHOD(head_own);METHOD(head_own_status);METHOD(timed_sweep);METHOD(timed_sweep_status);METHOD(timed_sweep_row);METHOD(ctl_setpoint);METHOD(ctl_setpoint_status);METHOD(pilot_ctl_flip);METHOD(speech_language);METHOD(speech_language_status);METHOD(foot_figure_own);METHOD(foot_figure_status);METHOD(move_rng);METHOD(move_rng_status);METHOD(move_rng_rows);METHOD(move_rng_row);METHOD(body_clock);METHOD(body_clock_observe);METHOD(body_clock_load);METHOD(body_clock_rows);METHOD(body_clock_row);
    METHOD(mass_traffic);METHOD(mass_traffic_status);METHOD(region_pass);METHOD(region_pass_status);METHOD(region_pass_start);METHOD(texture_find);METHOD(texture_find_status);METHOD(damage_ring);METHOD(damage_ring_status);METHOD(damage_ring_dump);METHOD(event_rows_ring);METHOD(rows_dump);METHOD(radar_walk);METHOD(radar_walk_status);METHOD(physics_calls);METHOD(physics_calls_status);METHOD(traffic_signal);METHOD(traffic_signal_status);METHOD(traffic_keep);METHOD(traffic_keep_status);METHOD(gravidar_digest);METHOD(gravidar_digest_frame);METHOD(gravidar_digest_row);
    METHOD(gravidar_deadlines);METHOD(gravidar_deadlines_status);
    METHOD(runtime_ids_limit);
    METHOD(status_rows_status);METHOD(economy_load_rng);METHOD(economy_load_rng_status);METHOD(load_steer);METHOD(load_steer_status);METHOD(load_steer_row);METHOD(load_keys);METHOD(load_keys_status);METHOD(load_keys_row);METHOD(build_rows);METHOD(build_rows_status);METHOD(build_rows_row);METHOD(flight_faults);METHOD(flight_fault_row);METHOD(play_mode);METHOD(unowned);METHOD(ui_exports);METHOD(ui_lazy_callers);METHOD(ui_exports_status);METHOD(userdata_view);METHOD(userdata_status);METHOD(userdata_state);METHOD(userdata_restore);METHOD(ui_exports_row);METHOD(ui_exports_relay);METHOD(ui_exports_block);METHOD(ui_exports_relay_kinds);METHOD(ui_exports_take);METHOD(ui_exports_name);METHOD(runtime_of);METHOD(key_of);METHOD(ui_exports_address);METHOD(observer_status);METHOD(npc_action_rows);METHOD(interrupt_faults);METHOD(interrupt_fault_row);METHOD(wire);METHOD(propose);METHOD(relay_host);METHOD(lookahead);METHOD(lookahead_status);METHOD(sync_view);METHOD(tick_rate);METHOD(tick_dynamic);METHOD(tick_test_load);METHOD(tick_dynamic_status);METHOD(tick_now);METHOD(fast_reads);METHOD(check_stride);METHOD(check_turns);METHOD(parked);METHOD(parked_status);METHOD(path_budget);METHOD(worker_layout);METHOD(worker_layout_status);METHOD(path_budget_status);METHOD(path_transforms);METHOD(path_transforms_status);METHOD(path_transforms_row);METHOD(path_transforms_dock_rows);METHOD(path_transforms_rows_all);METHOD(view_scenes_anchor);METHOD(body_pose);METHOD(body_pose_status);METHOD(body_pose_row);METHOD(pass_stride);METHOD(render_frames);METHOD(render_frames_status);METHOD(render_split);METHOD(lookahead_adaptive);METHOD(adaptive_forward);METHOD(adaptive_status);METHOD(adaptive_plan);METHOD(wire_crypto);METHOD(wire_crypto_status);METHOD(render_camera);METHOD(render_motion);METHOD(render_display_rows);METHOD(render_display_status);METHOD(render_display_row);METHOD(peer_links);METHOD(peer_status);
    METHOD(find_order);METHOD(find_order_status);METHOD(find_order_row);
    METHOD(region_rng);METHOD(region_rng_status);METHOD(region_rng_row);METHOD(spawn_rng);METHOD(spawn_rng_status);METHOD(spawn_rng_row);
    METHOD(register_weapon);METHOD(weapon);
    METHOD(params);METHOD(spline);
    METHOD(nav);
    METHOD(radar);METHOD(radar_clear);
    METHOD(gravidar);
    METHOD(gravidar_contacts);
    METHOD(damage);METHOD(damage_clear);
    METHOD(contact);METHOD(contact_clear);METHOD(contact_order);METHOD(contact_properties);
    METHOD(register_dock_collider);
    METHOD(interrupt);METHOD(interrupt_clear);
    METHOD(interrupt_step);METHOD(interrupt_step_clear);
    METHOD(nested_action);METHOD(nested_action_clear);
    METHOD(npc_action);METHOD(npc_action_clear);
    METHOD(npc_exec);METHOD(npc_exec_clear);
    METHOD(npc_cause);METHOD(npc_trigger);METHOD(npc_trigger_clear);
    METHOD(npc_provenance);
    METHOD(npc_pilot_watch);METHOD(npc_pilot);METHOD(npc_pilot_clear);
    METHOD(npc_speak);METHOD(npc_speak_clear);
    METHOD(npc_enqueue);METHOD(npc_enqueue_clear);
    METHOD(npc_finish);METHOD(npc_finish_clear);
    METHOD(npc_ready);METHOD(npc_ready_clear);
    METHOD(npc_deadline);METHOD(npc_deadline_clear);METHOD(speech_time);METHOD(speech_time_status);METHOD(speech_time_row);
    METHOD(saved_identity);
    METHOD(created_identities);METHOD(created_load);METHOD(created_identities_status);METHOD(created_row);METHOD(created_identity);METHOD(created_runtime);
    METHOD(portable_created);METHOD(actor_rng_all);METHOD(actor_rng_all_status);METHOD(actor_rng_ml);METHOD(actor_rng_ml_status);METHOD(actor_rng_rows);METHOD(actor_rng_row);
    METHOD(snapshot_fixture);METHOD(snapshot_actor);METHOD(snapshot_enroll);
    METHOD(world_capture);METHOD(world_capture_nav_v2);METHOD(world_capture_spread);METHOD(world_spread_status);METHOD(world_record);METHOD(world_record_write);METHOD(world_record_first_whole);METHOD(world_record_status);METHOD(world_nav_hash);METHOD(world_nav_status);METHOD(world_page);METHOD(world_static);METHOD(world_watch);METHOD(world_detail);METHOD(world_health);METHOD(world_controller);METHOD(world_banks);
    METHOD(world_trace);METHOD(world_trace_status);METHOD(world_trace_row);METHOD(world_trace_config);
    METHOD(world_queue_trace_config);METHOD(world_queue_trace_status);METHOD(world_queue_trace_row);
    METHOD(world_wait_trace_config);METHOD(world_wait_trace_status);METHOD(world_wait_trace_row);
    METHOD(world_wait_rng_config);METHOD(world_wait_rng_status);METHOD(world_wait_rng_row);
    METHOD(world_action_trace_config);METHOD(world_action_trace_status);METHOD(world_action_trace_row);
    METHOD(world_values_config);METHOD(world_values_cursors);METHOD(world_values_status);METHOD(world_values_row);METHOD(world_values_unknown_row);METHOD(world_values_unknown_identity_row);METHOD(world_values_unknown_identity_status);
    METHOD(world_find_rng_config);METHOD(world_find_rng_status);METHOD(world_find_rng_row);
    METHOD(world_safe_position_config);METHOD(world_safe_position_cursor);METHOD(world_safe_position_status);METHOD(world_safe_position_row);
    METHOD(world_position_config);METHOD(world_position_cursor);METHOD(world_position_status);METHOD(world_position_row);
    METHOD(world_position_rng_config);METHOD(world_position_rng_cursor);METHOD(world_position_rng_status);METHOD(world_position_rng_row);
    METHOD(player_transition_config);METHOD(player_transition_status);METHOD(player_transition_row);
    METHOD(player_transition_watch_config);METHOD(player_transition_ticket);METHOD(player_transition_watch);
    METHOD(player_transition_queue_evidence_config);METHOD(player_transition_queue_evidence_status);METHOD(player_transition_queue_evidence_row);
    METHOD(player_transition_prebind_config);METHOD(player_transition_prebind_status);METHOD(player_transition_prebind_row);
    METHOD(player_origin_config);METHOD(player_origin_status);METHOD(player_origin_ticket);METHOD(player_origin_edge);
    METHOD(player_getup_config);METHOD(player_getup_batch);METHOD(player_getup_state);METHOD(player_getup_status);METHOD(player_getup_diagnostic_status);
    METHOD(portable_config);METHOD(portable_ready);METHOD(portable_status);METHOD(portable_frame);
    METHOD(portable_rotation_config);METHOD(portable_rotation_ready);METHOD(portable_rotation_status);
    METHOD(portable_rotation_rejection_enable);METHOD(portable_rotation_rejection);
    METHOD(portable_transport);METHOD(portable_cancel);
    METHOD(player_controls);METHOD(player_throttle);
    METHOD(player_observe_enable);METHOD(player_observe);
    METHOD(player_solver_enable);METHOD(player_solver_event);
    METHOD(player_request_enable);METHOD(player_request_event);METHOD(player_request_scope);
    METHOD(player_fire_enable);METHOD(player_trigger);METHOD(player_target);METHOD(player_fire_state);METHOD(player_fire_event);METHOD(player_trigger_cleanup);
    METHOD(player_launch_enable);METHOD(player_launch_event);
    METHOD(pilot_inputs);METHOD(pilot_inputs_status);METHOD(pilot_why);METHOD(pilot_absent);METHOD(pilot_handover);METHOD(pilot_seat_live_pose);METHOD(pilot_seat_settle);METHOD(pilot_present_walk_hud);METHOD(pilot_present_walk_camera);METHOD(pilot_present_hud_zone);METHOD(pilot_present_transit);METHOD(pilot_present_sound);METHOD(sound_source);METHOD(sound_play_scope);METHOD(ship_sound_context);METHOD(ship_sound_open);METHOD(computer_forward);METHOD(player_sound_status);METHOD(pilot_slots_post);METHOD(pilot_slots_room_attention);METHOD(pilot_first_stores);METHOD(pilot_abort);METHOD(pilot_absent_state);METHOD(pilot_slots_max);METHOD(pilot_absent_restore);METHOD(pilot_join_park_at);METHOD(pilot_players_state);METHOD(pilot_join_state);METHOD(pilot_join_in_window);METHOD(pilot_join_slotk_quats);METHOD(pilot_join_slotk_words);METHOD(pilot_dump);METHOD(join_passes_admit);METHOD(join_passes_status);METHOD(join_specdrop);METHOD(join_specdrop_status);METHOD(join_pctl);METHOD(join_pctl_state);METHOD(join_pctl_status);METHOD(pilot_join_status);METHOD(pilot_inputs_frame);METHOD(pilot_capture);METHOD(pilot_apply);METHOD(pilot_pending);METHOD(pilot_present_seat_camera);
    METHOD(pilot_device);METHOD(pilot_camera_follow);METHOD(pilot_camera);METHOD(pilot_camera_status);METHOD(pilot_ship);METHOD(pilot_native_capture);
    METHOD(pilot_foot_walking);METHOD(pilot_slot_post);METHOD(pilot_slot_start_post);METHOD(pilot_slot_start_foot);METHOD(pilot_slot_start_suit);METHOD(pilot_slot_aboard);METHOD(pilot_foot_floor);METHOD(pilot_foot_place);METHOD(person_look);
    METHOD(pilot_native);METHOD(pilot_native_refusals);METHOD(pilot_stock);METHOD(pilot_stock_pins);METHOD(pilot_settings_held);METHOD(pilot_settings_poke);METHOD(pilot_stock_callers);METHOD(pilot_present);METHOD(pilot_present_pause);METHOD(pilot_present_resume);METHOD(pilot_present_diff);METHOD(pilot_death);METHOD(pilot_foot);METHOD(pilot_foot_bodies);METHOD(pilot_foot_slots);METHOD(pilot_chair);METHOD(pilot_helm);METHOD(pilot_foot_settle);METHOD(pilot_foot_seed);METHOD(pilot_teleport);METHOD(pilot_teleport_frame);METHOD(pilot_death_frame);METHOD(pilot_death_cause);METHOD(pilot_death_ship);METHOD(pilot_slot_made);METHOD(pilot_death_suit);METHOD(pilot_death_home);METHOD(pilot_death_range);METHOD(pilot_death_out);METHOD(pilot_suit_wares);METHOD(crash_note);METHOD(first_wait);METHOD(step_watch);METHOD(step_watch_status);METHOD(arm_early);METHOD(cutscene_ready);METHOD(cutscene_ready_status);METHOD(cutscene_ready_row);METHOD(pilot_death_status);METHOD(pilot_stock_capture);METHOD(pilot_stock_apply);METHOD(pilot_stock_inject);METHOD(pilot_stock_local);METHOD(pilot_magnet);METHOD(pilot_input_bank);METHOD(pilot_stock_frame);
    METHOD(virtual_players);METHOD(virtual_players_status);METHOD(virtual_players_regions);METHOD(virtual_players_undeclared);METHOD(virtual_players_map);METHOD(virtual_players_hashes);METHOD(virtual_players_raw);METHOD(virtual_players_neighbours);
    METHOD(ui_replay);METHOD(ui_replay_pins);METHOD(ui_replay_take);METHOD(ui_replay_stage);METHOD(ui_replay_push);METHOD(ui_replay_ref);METHOD(ui_replay_resolve);METHOD(ui_replay_lua);METHOD(ui_replay_bypass);METHOD(ui_replay_result);METHOD(ui_replay_frame);METHOD(ui_replay_status);METHOD(ui_replay_refusals);METHOD(ui_replay_fail);METHOD(ui_replay_saved);METHOD(ui_replay_missile_hold);METHOD(ui_replay_queue_run);METHOD(ui_replay_queue_seen);METHOD(ui_replay_queue_index);METHOD(ui_replay_ship_refused);METHOD(ui_replay_local);
    METHOD(ui_guard);METHOD(ui_compslot);METHOD(ui_compslot_talk);METHOD(ui_compslot_part);METHOD(ui_compslot_parts);METHOD(ui_reload_hold);METHOD(ui_guard_pins);METHOD(ui_guard_status);METHOD(ui_guard_refusals);
    METHOD(ui_build);METHOD(ui_build_add);METHOD(ui_build_flush);METHOD(ui_build_part);METHOD(ui_build_step);METHOD(ui_build_lua_done);METHOD(ui_build_frame);METHOD(ui_build_status);METHOD(ui_build_refusals);METHOD(ui_build_plan);METHOD(ui_build_planned);
    METHOD(ui_missions);METHOD(ui_missions_push);METHOD(ui_missions_run);METHOD(ui_missions_cue_ref);METHOD(ui_missions_cue_resolve);METHOD(ui_missions_frame);METHOD(ui_missions_state);METHOD(ui_missions_status);METHOD(ui_missions_rows);
    METHOD(ui_trade_pins);METHOD(ui_trade_run);METHOD(ui_trade_subject);METHOD(ui_trade_scope);METHOD(ui_trade_scope_end);METHOD(ui_trade_money);METHOD(ui_trade_account);METHOD(ui_trade_frame);METHOD(ui_trade_status);
    METHOD(ui_inventory);METHOD(ui_inventory_scope);METHOD(ui_inventory_player);METHOD(ui_inventory_status);METHOD(ui_inventory_kinds);
    METHOD(ui_faction_pins);METHOD(ui_faction);METHOD(ui_faction_part);METHOD(ui_faction_run);METHOD(ui_faction_frame);METHOD(ui_faction_state);METHOD(ui_faction_status);METHOD(ui_faction_refusals);METHOD(ui_faction_view);
    METHOD(player_settings_pins);METHOD(player_settings);METHOD(player_settings_faction);METHOD(player_settings_state);METHOD(player_settings_status);METHOD(player_settings_themes);
    METHOD(pilot_predict);METHOD(pilot_predict_frame);METHOD(pilot_predict_status);METHOD(pilot_predict_raw);
    METHOD(map_watch);METHOD(map_watch_arm);METHOD(render_radar);METHOD(render_radar_status);METHOD(render_radar_bars);METHOD(render_radar_bars_status);METHOD(render_shots);METHOD(render_ahead);METHOD(render_shots_bend);METHOD(render_shots_status);METHOD(render_clock);METHOD(render_pacing);METHOD(render_smooth);METHOD(render_smooth_status);METHOD(crowd_watch);METHOD(crowd_watch_status);METHOD(render_wide);METHOD(render_wide_status);METHOD(render_midstep);METHOD(render_pace_status);METHOD(ui_frames);METHOD(ui_frames_status);METHOD(ui_frames_extra);METHOD(render_midstep_status);METHOD(render_present_status);
    METHOD(render_foot);METHOD(render_foot_rows);METHOD(render_foot_figure);METHOD(render_foot_status);METHOD(render_foot_row);METHOD(foot_figure_pivot);
    METHOD(foot_predict);METHOD(foot_predict_rows);METHOD(foot_predict_status);METHOD(foot_predict_row);
    METHOD(walk_smooth);METHOD(walk_smooth_rows);METHOD(walk_smooth_status);METHOD(walk_smooth_row);
    METHOD(own_predict);METHOD(own_predict_feel);METHOD(own_predict_hud);METHOD(own_predict_hud_arm);METHOD(own_predict_hud_open);METHOD(own_predict_hud_status);METHOD(own_predict_frame);METHOD(own_predict_status);METHOD(pilot_early);METHOD(pilot_early_status);METHOD(pilot_fresh);METHOD(input_times_status);
    METHOD(own_solver);METHOD(own_solver_frame);METHOD(own_solver_delta);METHOD(own_solver_dump);METHOD(own_solver_status);METHOD(own_solver_draw);METHOD(own_solver_near);METHOD(pilot_stock_cursor);
    METHOD(own_throttle_arm);METHOD(own_throttle_frame);METHOD(own_throttle_speed);METHOD(own_throttle_status);
    METHOD(hit_claims);METHOD(hit_claims_admit);METHOD(hit_claims_resolve);METHOD(hit_claims_proposal);METHOD(hit_claims_status);
    METHOD(input_mux);METHOD(input_split);METHOD(pilot_fire);METHOD(pilot_fire_stock);METHOD(pilot_aim);METHOD(pilot_aim_script);METHOD(pilot_aim_status);METHOD(pilot_aim_present);METHOD(pilot_aim_present_status);METHOD(pilot_fire_frame);METHOD(pilot_fire_guns);METHOD(pilot_fire_status);
    METHOD(ship_reserve);METHOD(ship_bind);METHOD(ship_status);METHOD(ship_raw_motion);
    METHOD(registry_md);METHOD(registry_update);METHOD(registry_origin);METHOD(registry_origin_identity);
    METHOD(creation_trace_config);METHOD(creation_trace_status);METHOD(creation_trace_row);
    METHOD(creation_rng_config);METHOD(creation_rng_status);METHOD(creation_rng_row);METHOD(creation_rng_ack_status);
    METHOD(registry_creation_config);METHOD(registry_creation_status);METHOD(registry_creation_identity);METHOD(registry_creation_operation);
    METHOD(velocity);
    METHOD(body);METHOD(body1_mass_census);
    METHOD(shape);METHOD(bullet);METHOD(bullet_clear);METHOD(death);METHOD(death_clear);METHOD(mass);METHOD(mass_clear);METHOD(attention);
    METHOD(shape_lifetime);METHOD(shape_lifetime_clear);
    METHOD(save_arm);METHOD(save_result);METHOD(save_file);
    METHOD(research_per_faction);METHOD(research_status);METHOD(research_receipt);METHOD(research_list);
    METHOD(join_t1_row);METHOD(join_arm);METHOD(join_result);METHOD(join_load);METHOD(join_handover);METHOD(join_base);METHOD(join_lua);METHOD(traffic_active_state);METHOD(traffic_active_restore);METHOD(traffic_pass_status);METHOD(traffic_quiet_at);METHOD(join_lua_state);METHOD(join_status);METHOD(join_evq_dump);METHOD(join_watch);METHOD(join_watch_span);METHOD(join_refwatch);METHOD(join_refwatch_from);METHOD(join_refwatch_peek);METHOD(join_refwatch_at);METHOD(join_shape_at);METHOD(join_hold_boot_events);METHOD(join_precise);METHOD(join_ids);METHOD(join_buildp);METHOD(join_view_skip);METHOD(join_viewf_write);METHOD(join_viewf_bits);METHOD(join_pend);METHOD(join_viewl);METHOD(join_rcnt);METHOD(join_ecos);METHOD(join_shpw);METHOD(join_shpw_words);METHOD(join_trdn);METHOD(join_npca);METHOD(join_jobg);METHOD(join_jobw);METHOD(join_code);METHOD(join_engr);METHOD(join_shgr);METHOD(join_resv);METHOD(join_zref);METHOD(join_capture_threads);METHOD(join_save_level);METHOD(join_sref);METHOD(join_pmod);METHOD(join_need);METHOD(join_acct);METHOD(join_kids);METHOD(join_door);METHOD(join_dron);METHOD(join_refp);METHOD(join_spwn);METHOD(join_defr);METHOD(join_bclk);METHOD(join_hwcf);METHOD(join_pcsv);METHOD(join_conn);METHOD(join_warp);METHOD(join_gravn_extra);METHOD(join_attn_set);METHOD(join_attn_states);METHOD(join_attn_leave);METHOD(join_attn_arrive);METHOD(join_shape_hold);METHOD(join_shoot_far);METHOD(join_bootev_session);METHOD(join_hold_all_events);METHOD(join_anit);METHOD(join_mpp_admit);METHOD(join_mute_load_npcs);METHOD(join_hold_fire);METHOD(join_hold_bullets);METHOD(join_keep_stamps);METHOD(join_grav_dead);METHOD(join_body_make);METHOD(join_anis);METHOD(join_anis_state);METHOD(join_cue_ids);METHOD(join_ares);METHOD(join_undk);METHOD(join_bp);METHOD(join_porders);METHOD(join_gravp_settled);METHOD(join_lstn);METHOD(join_fobj);METHOD(join_srcs);METHOD(join_agcb_nav);METHOD(join_rprt);METHOD(join_bnds);METHOD(join_omgs);METHOD(join_jobdump);METHOD(join_jobcnt_at);METHOD(join_unpaired);
#undef METHOD
    return 1;
}
/* The process ending by ExitProcess (reserved: not a FreeLibrary): the crash note's EXIT_NOTE what=process_exit with the
 * asking thread's chain (lockstep_crash_note.h). Nothing else runs here. */
BOOL WINAPI DllMain(HINSTANCE instance,DWORD reason,LPVOID reserved) {
    (void)instance;
    if(reason==DLL_PROCESS_DETACH && reserved) crash_note_process_exit();
    return TRUE;
}
