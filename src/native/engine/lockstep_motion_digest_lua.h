/* lockstep_motion_digest.h's Lua side. gate.motion_digest(tick): the step's motion part ("MOTION_1:<hash>:<near rows>:<slice
 * rows>"), or nil and the stage; armed at the first call (its pins). gate.motion_digest_status(): the MOTION_DIGEST status
 * (us= the last step's cost). gate.motion_digest_rows(from, to, all_from, all_to, raw_from, raw_to): the ring's rows of steps
 * [from, to] as lines (MOTION_STEP, MOTION_HASHES: every row in [all_from, all_to], the near rows elsewhere; MOTION_SHIP: the
 * raw words in [raw_from, raw_to]), nil when none is held. */
static int mdg_lua_tick(lua_State *L,int at,uint64_t *tick) {
    const double value=p_lua_tonumber(L,at);
    if(!isfinite(value) || value<0 || floor(value)!=value || value>=9007199254740992.0) return 0;
    *tick=(uint64_t)value;return 1;
}
static int lua_motion_digest(lua_State *L) {
    char out[96];int n=0;uint64_t tick=0;
    if(accept_ui() && mdg_lua_tick(L,1,&tick) && tick>=1 && mdg_arm()) n=mdg_frame(tick,out,sizeof(out));
    if(n>0) {p_lua_pushlstring(L,out,(size_t)n);return 1;}
    p_lua_pushnil(L);p_lua_pushlstring(L,mdg_stage,strlen(mdg_stage));return 2;
}
static int lua_motion_digest_status(lua_State *L) {
    char out[768];out[0]=0;
    int n=srow_done("motion_digest_status",out,sizeof(out),mdg_status(out,sizeof(out)));
    p_lua_pushlstring(L,out,(size_t)(n>0?n:0));return 1;
}
#define MDG_TEXT_BYTES (8u<<20)
static char *mdg_text;
static int lua_motion_digest_rows(lua_State *L) {
    uint64_t t[6];size_t n=0;
    for(int i=0;i<6;i++) if(!mdg_lua_tick(L,i+1,&t[i])) {p_lua_pushnil(L);return 1;}
    if(!mdg_text) {mdg_text=VirtualAlloc(NULL,MDG_TEXT_BYTES,MEM_COMMIT|MEM_RESERVE,PAGE_READWRITE);SESSION_BUFFER(mdg_text);}
    if(accept_ui() && mdg_text && t[0]<=t[1] && t[1]-t[0]<MDG_RING_STEPS) n=mdg_rows_text(t[0],t[1],t[2],t[3],t[4],t[5],mdg_text,MDG_TEXT_BYTES);
    if(n) p_lua_pushlstring(L,mdg_text,n);else p_lua_pushnil(L);
    return 1;
}
