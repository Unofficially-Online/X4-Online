/* lockstep_ui_compslot.h on synthetic memory: the class of a container's action (single, multi), the perform hooks in
 * their three modes, the export called as a peek and as an apply through a stand-in, the event's shape, the empty verdict
 * table. The capture and the apply through the replay need the game. */
static unsigned test_uics_originals[2],test_uics_last_index;
static unsigned char test_uics_original_single(void *container,unsigned index) {(void)container;++test_uics_originals[0];test_uics_last_index=index;return 1;}
static unsigned char test_uics_original_multi(void *container,unsigned index) {(void)container;++test_uics_originals[1];test_uics_last_index=index;return 1;}
static unsigned char *test_uics_container;static int test_uics_multi;static unsigned test_uics_exports;static uint64_t test_uics_component;
static char test_uics_connection[UICS_NAME_MAX+1];
static unsigned char *test_uics_home,*test_uics_around_ship;   /* slot 1 on foot into a ship (pveh_aboard) */
static void *test_uics_find_home(void *map,uint64_t id,unsigned kind) {(void)kind;return map==test_uics_home && id==0x4321?test_uics_home:NULL;}
static unsigned char *test_uics_around(const unsigned char *player) {(void)player;return test_uics_around_ship;}
/* X4's export as far as this module sees it: the container's perform for the index, its answer back. */
static unsigned char test_uics_export(const uics_slot_arg *slot,uint32_t index) {
    ++test_uics_exports;test_uics_component=slot->component;snprintf(test_uics_connection,sizeof(test_uics_connection),"%s",slot->connection);
    return test_uics_multi?uics_perform_multi(test_uics_container,index):uics_perform_single(test_uics_container,index);
}
/* X4's perform of a seat as far as the crosshair matters: the action's own check through its vtable, then its answer. */
static unsigned test_uics_seat_asked;static unsigned char test_uics_seat_answer;
/* a station's control panel (header, hack): "con_hack*" panels are hacks, "con_access*" are not */
static int test_uics_ishack(uint64_t component,const char *connection) {return component==0x55 && !strncmp(connection,"con_hack",8);}
static unsigned char test_uics_possible_no(void *action,void *component) {(void)action;(void)component;return 0;}
static unsigned char test_uics_original_seat(void *container,unsigned index) {
    unsigned char *action=NULL;void **vtable=NULL;(void)index;
    memcpy(&action,(unsigned char *)container+0x10,8);memcpy(&vtable,action,8);
    ++test_uics_seat_asked;test_uics_seat_answer=((unsigned char(*)(void *,void *))vtable[1])(action,NULL);
    return test_uics_seat_answer;
}
/* The census's find (lockstep_world_hash.h): a mapped object that is dead is not there. */
static unsigned char test_census_object[0x100];
static void *test_census_find(void *map,uint64_t id,unsigned mode) {(void)map;(void)mode;return id==7?test_census_object:NULL;}
/* "Go to Ship" (header, go to): X4's export as far as this module sees it (the ship, the three flags, the scope it ran in). */
static unsigned test_uics_teleports,test_uics_teleport_scope;static uint64_t test_uics_teleport_ship;static unsigned char test_uics_teleport_flags[3];
static unsigned char test_uics_teleport(uint64_t ship,unsigned char allow,unsigned char instant,unsigned char force) {
    ++test_uics_teleports;test_uics_teleport_ship=ship;test_uics_teleport_scope=pstk_scope_slot;
    test_uics_teleport_flags[0]=allow;test_uics_teleport_flags[1]=instant;test_uics_teleport_flags[2]=force;return 1;
}
static int test_uics_seated_answer;
static int test_uics_seated(void) {return test_uics_seated_answer;}
/* Parts (header, parts): players 1, 3 and 8 (PILOT_SLOTS) with an entry of one part each (or none), X4's toggle as the state
 * machine it is (2 -> 3, 4 -> 1, the player it was given), the dock test's answer. */
static unsigned char test_uics_players[PILOT_SLOTS+1][16],test_uics_entries[PILOT_SLOTS+1][0x68];
static int test_uics_has_entry[PILOT_SLOTS+1],test_uics_docked_answer=1;
static unsigned test_uics_toggles;static unsigned char *test_uics_toggled_by;
static unsigned char *test_uics_part_player(unsigned k) {return k>=1 && k<=PILOT_SLOTS && (k==1 || k==3 || k==PILOT_SLOTS)?test_uics_players[k]:NULL;}
static unsigned char *test_uics_part_entry(void *player,void *component,void *record) {
    (void)component;(void)record;
    for(unsigned k=1;k<=PILOT_SLOTS;k++) if(player==test_uics_players[k]) return test_uics_has_entry[k]?test_uics_entries[k]:NULL;
    return NULL;
}
static void test_uics_part_toggle(void *player,void *component,void *record) {
    unsigned char *entry=test_uics_part_entry(player,component,record);int state=0;
    (void)component;(void)record;++test_uics_toggles;test_uics_toggled_by=player;
    if(!entry) return;
    memcpy(&state,entry+UICS_ENTRY_STATE,4);state=state==2?3:state==4?1:state;memcpy(entry+UICS_ENTRY_STATE,&state,4);
}
static int test_uics_docked(unsigned char *component,unsigned char *record) {(void)component;(void)record;return test_uics_docked_answer;}
static unsigned test_uics_toggle_scope;   /* the scope the last toggle ran in (its events' MD player) */
static unsigned char test_uics_record[16];
static unsigned char *test_uics_part_record(unsigned char *component,const char *name) {(void)component;return name && !strcmp(name,"conn_lift")?test_uics_record:NULL;}
static void test_uics_part_toggle_scoped(void *player,void *component,void *record) {test_uics_toggle_scope=pstk_scope_slot;test_uics_part_toggle(player,component,record);}
static int test_uics_state(unsigned k) {int s=0;memcpy(&s,test_uics_entries[k]+UICS_ENTRY_STATE,4);return s;}
static void test_uics_states(int p1,int p3,int p8) {
    uics_entry_rest(test_uics_entries[1],p1);uics_entry_rest(test_uics_entries[3],p3);uics_entry_rest(test_uics_entries[PILOT_SLOTS],p8);
}
static void test_ui_compslot_parts(void) {
    unsigned char component[16],record[16];unsigned char *const p1=test_uics_players[1],*const p3=test_uics_players[3],*const p8=test_uics_players[PILOT_SLOTS];
    const int was_on=uics_parts_on;
    /* the classes: every slot may use them, only with the switch */
    uics_parts_on=0;assert(!uics_verdict(1,UICS_CLASS_TRIGGER) && !uics_verdict(3,UICS_CLASS_DOOR) && !uics_verdict(PILOT_SLOTS,UICS_CLASS_TRIGGER));
    uics_parts_on=1;
    for(unsigned k=1;k<=PILOT_SLOTS;k+=k==1?2:PILOT_SLOTS-3) assert(uics_verdict(k,UICS_CLASS_TRIGGER) && uics_verdict(k,UICS_CLASS_DOOR));
    assert(uics_is_part(UICS_CLASS_TRIGGER) && uics_is_part(UICS_CLASS_DOOR) && !uics_is_part(UICS_CLASS_AIRLOCK) && !uics_is_bomb(UICS_CLASS_TRIGGER));
    {   unsigned char data[UIREP_REF+6+8];const char *why="-";const int armed=uics_armed;
        memset(data,0,sizeof(data));for(unsigned i=0;i<4;i++) data[UIREP_REF+1+i]=(unsigned char)(UICS_CLASS_TRIGGER>>(8*i));
        data[UIREP_REF+5]=8;memcpy(data+UIREP_REF+6,"conn_lift",8);uics_armed=1;
        assert(uics_event_ok(1,UICS_OP,data,sizeof(data),&why) && uics_event_ok(3,UICS_OP,data,sizeof(data),&why) && uics_event_ok(PILOT_SLOTS,UICS_OP,data,sizeof(data),&why));
        uics_parts_on=0;why="-";assert(!uics_event_ok(3,UICS_OP,data,sizeof(data),&why) && !strcmp(why,"ui_compslot_class"));uics_parts_on=1;
        uics_armed=armed;
    }
    uics_entry_test=test_uics_part_entry;uics_toggle_test=test_uics_part_toggle;uics_docked_test=test_uics_docked;uics_slot_player_test=test_uics_part_player;
    for(unsigned k=0;k<=PILOT_SLOTS;k++) test_uics_has_entry[k]=k==1 || k==3 || k==PILOT_SLOTS;
    assert(uics_slot_player(1)==p1 && uics_slot_player(3)==p3 && uics_slot_player(PILOT_SLOTS)==p8 && !uics_slot_player(2));
    /* player 1 near the lift: its entry is the record (X4 ends it); slot 3 presses, then slot 8 while it moves */
    test_uics_states(2,4,4);test_uics_toggles=0;   /* slot 3's own entry out of step with the part */
    assert(!uics_part_press(p3,p1,component,record) && test_uics_toggles==1 && test_uics_toggled_by==p3);   /* its events: slot 3's */
    assert(test_uics_state(1)==3 && test_uics_state(3)==4 && test_uics_state(PILOT_SLOTS)==4);   /* moving up; the others at rest up */
    assert(!strcmp(uics_part_press(p8,p1,component,record),"moving") && test_uics_toggles==1);   /* refused while it moves, as X4 */
    uics_entry_set(test_uics_entries[1],UICS_ENTRY_STATE,4);   /* X4's end of the animation (player 1's entry) */
    assert(!uics_part_press(p8,p1,component,record) && test_uics_toggled_by==p8 && test_uics_toggles==2);   /* slot 8: down again */
    assert(test_uics_state(1)==1 && test_uics_state(PILOT_SLOTS)==2 && test_uics_state(3)==2);
    uics_entry_set(test_uics_entries[1],UICS_ENTRY_STATE,2);
    /* slot 1 presses: X4's own entry, left moving for X4 to end; the slots' at rest */
    assert(!uics_part_press(p1,p1,component,record) && test_uics_toggled_by==p1 && test_uics_state(1)==3 && test_uics_state(3)==4 && test_uics_state(PILOT_SLOTS)==4);
    /* player 1 far away (no entry): slot 3's own entry is the record, at rest at once; slot 8 then sends it back */
    test_uics_has_entry[1]=0;test_uics_states(0,2,2);
    assert(!uics_part_press(p3,p1,component,record) && test_uics_toggled_by==p3 && test_uics_state(3)==4 && test_uics_state(PILOT_SLOTS)==4);
    assert(!uics_part_press(p8,p1,component,record) && test_uics_toggled_by==p8 && test_uics_state(PILOT_SLOTS)==2 && test_uics_state(3)==2);
    /* a presser without an entry there while player 1 has one: the toggle as player 1 */
    test_uics_has_entry[1]=1;test_uics_has_entry[3]=0;test_uics_states(4,0,4);
    {const LONG64 p1s=uics_part_p1;assert(!uics_part_press(p3,p1,component,record) && test_uics_toggled_by==p1 && uics_part_p1==p1s+1 && test_uics_state(1)==1);}
    /* nobody's entry: nothing; a require_docked lift of a ship not docked: nothing */
    test_uics_has_entry[1]=test_uics_has_entry[3]=0;test_uics_toggles=0;
    assert(!strcmp(uics_part_press(p3,p1,component,record),"no_entry") && !test_uics_toggles);
    test_uics_has_entry[1]=test_uics_has_entry[3]=1;test_uics_states(2,2,2);test_uics_docked_answer=0;
    assert(!strcmp(uics_part_press(PILOT_SLOTS==8?p8:p3,p1,component,record),"undocked") && !test_uics_toggles && test_uics_state(1)==2);
    test_uics_docked_answer=1;
    /* The apply (uics_part_run): slot k's press runs inside slot k's scope only, so X4's toggle posts the PlatformTrigger events
     * on slot k's player while it is X4's universe player (MD's event_player_*_platform_trigger: its missions, its story
     * copies); outside it or while it sits, nothing on any client; slot 1's canonical (no scope). */
    {   const unsigned scope=pstk_scope_slot;const int farmed=pfslot_armed;unsigned char fpc[PILOT_SLOTS+1][16];
        const int walking3=pfslots[3].walking,walking8=pfslots[PILOT_SLOTS].walking;unsigned char *const fpc3=pfslots[3].fpc,*const fpc8=pfslots[PILOT_SLOTS].fpc;
        uics_part_record_test=test_uics_part_record;uics_toggle_test=test_uics_part_toggle_scoped;pfslot_armed=1;
        test_uics_has_entry[1]=test_uics_has_entry[3]=test_uics_has_entry[PILOT_SLOTS]=1;
        for(unsigned k=3;k<=PILOT_SLOTS;k+=PILOT_SLOTS-3) {
            unsigned char *const pk=k==3?p3:p8;test_uics_states(4,4,4);test_uics_toggles=0;
            pfslots[k].walking=1;pfslots[k].fpc=fpc[k];
            pstk_scope_slot=0;assert(!strcmp(uics_part_run(k,component,"conn_lift"),"scope") && !test_uics_toggles);   /* outside its scope */
            pstk_scope_slot=k==3?PILOT_SLOTS:3;assert(!strcmp(uics_part_run(k,component,"conn_lift"),"scope") && !test_uics_toggles);
            pstk_scope_slot=k;pfslots[k].walking=0;assert(!strcmp(uics_part_run(k,component,"conn_lift"),"scope") && !test_uics_toggles);   /* sits */
            pfslots[k].walking=1;
            test_uics_toggles=0;test_uics_states(4,4,4);
            assert(!uics_part_run(k,component,"conn_lift") && test_uics_toggles==1 && test_uics_toggled_by==pk && test_uics_toggle_scope==k);
            assert(!strcmp(uics_part_run(k,component,"other"),"record"));   /* a connection the template does not have */
            uics_entry_set(test_uics_entries[1],UICS_ENTRY_STATE,2);
        }
        pstk_scope_slot=0;test_uics_states(4,4,4);test_uics_toggles=0;
        assert(!uics_part_run(1,component,"conn_lift") && test_uics_toggled_by==p1 && test_uics_toggle_scope==0);
        pfslots[3].walking=walking3;pfslots[PILOT_SLOTS].walking=walking8;pfslots[3].fpc=fpc3;pfslots[PILOT_SLOTS].fpc=fpc8;
        pfslot_armed=farmed;pstk_scope_slot=scope;uics_part_record_test=NULL;uics_toggle_test=test_uics_part_toggle;
    }
    {char out[640];assert(uics_status(out,sizeof(out))>0 && strstr(out," parts=1:"));}
    /* the record of a connection by its name: X4's hash in the template's records, which are in its order */
    {   static unsigned char records[3*UICS_RECORD_SIZE],template_[UICS_TEMPLATE_RECORDS+16],ship[UICS_TEMPLATE+8];
        const char *names[3]={"Connection07","con_seat","Connection01"};uint64_t hashes[3];
        for(unsigned i=0;i<3;i++) {uint64_t h=0x811c9dc5u;for(const char *c=names[i];*c;c++) h=h*0x1000193u^(uint64_t)(unsigned char)*c;hashes[i]=h;}
        for(unsigned i=0;i<3;i++) for(unsigned j=i+1;j<3;j++) if(hashes[j]<hashes[i]) {uint64_t h=hashes[i];hashes[i]=hashes[j];hashes[j]=h;const char *s=names[i];names[i]=names[j];names[j]=s;}
        for(unsigned i=0;i<3;i++) memcpy(records+i*UICS_RECORD_SIZE+UICS_RECORD_HASH,&hashes[i],8);
        unsigned char *begin=records,*end=records+sizeof(records),*tp=template_;
        memcpy(template_+UICS_TEMPLATE_RECORDS,&begin,8);memcpy(template_+UICS_TEMPLATE_RECORDS+8,&end,8);memcpy(ship+UICS_TEMPLATE,&tp,8);
        for(unsigned i=0;i<3;i++) assert(uics_part_record(ship,names[i])==records+i*UICS_RECORD_SIZE);
        assert(!uics_part_record(ship,"Connection08") && !uics_part_record(ship,"") && !uics_part_record(NULL,"Connection07"));
    }
    uics_entry_test=NULL;uics_toggle_test=NULL;uics_docked_test=NULL;uics_slot_player_test=NULL;uics_parts_on=was_on;
    puts("ui compslot parts: a lift's press for slots 1, 3 and 8 on the record player 1's entry keeps (or the presser's own), refused while moving and undocked PASS");
}
static void test_ui_compslot_goto(void) {
    static unsigned char p1[0x10],fpc[2][0x10];
    unsigned char *const was_p1=pslot_p1;
    const int armed=uics_armed,farmed=pfslot_armed,capturing=pstk_capturing,tarmed=ptele_armed,tinstalled=ptele_installed,tfailed=ptele_failed;
    const unsigned slot=pstk_capture_slot,scope=pstk_scope_slot,was_index=uics_teleport_index;
    const int walking3=pfslots[3].walking,walking8=pfslots[8].walking;unsigned char *const fpc3=pfslots[3].fpc,*const fpc8=pfslots[8].fpc;
    const LONG64 stale=uics_stale,applied=uics_applied,refused=uics_refused;
    pslot_p1=p1;pfslot_armed=1;pstk_capturing=1;ptele_armed=1;ptele_installed=1;ptele_failed=0;
    pfslots[3].fpc=fpc[0];pfslots[8].fpc=fpc[1];
    uics_canon_seated_test=test_uics_seated;uics_teleport_test=test_uics_teleport;
    uics_goto_captured=uics_goto_refused=uics_goto_applied=uics_goto_stale=0;
    /* the verdict table names the class for every slot; the event's shape is the generic one (reference, force, class, "ship") */
    assert(uics_verdict(1,UICS_CLASS_TELEPORT) && uics_verdict(3,UICS_CLASS_TELEPORT) && uics_verdict(8,UICS_CLASS_TELEPORT));
    {   unsigned char data[UIREP_REF+6+4];const char *why="-";unsigned n=0;
        uirep_put_ref(data,0x77);n=UIREP_REF;data[n++]=1;
        for(unsigned i=0;i<4;i++) data[n++]=(unsigned char)(UICS_CLASS_TELEPORT>>(8*i));
        data[n++]=4;memcpy(data+n,UICS_TELEPORT_NAME,4);n+=4;assert(n==sizeof(data));
        uics_armed=1;assert(uics_event_ok(1,UICS_OP,data,n,&why) && uics_event_ok(3,UICS_OP,data,n,&why) && uics_event_ok(8,UICS_OP,data,n,&why));
        why="-";assert(!uics_event_ok(3,UICS_OP,data,n+1,&why) && !strcmp(why,"ui_compslot"));
    }
    /* who may: slot 1 on foot (X4's player at no control position), slot k walking with the teleport module live */
    test_uics_seated_answer=0;assert(uics_goto_may(1,1) && uics_goto_may(1,0));
    test_uics_seated_answer=1;assert(!uics_goto_may(1,1) && !uics_goto_may(1,0));
    test_uics_seated_answer=0;pslot_p1=NULL;assert(!uics_goto_may(1,0));pslot_p1=p1;
    for(unsigned k=3;k<=8;k+=5) {
        pfslots[k].walking=1;
        pstk_capture_slot=k;assert(uics_goto_may(k,1) && uics_goto_may(k,0));
        pstk_capture_slot=k==3?8:3;assert(!uics_goto_may(k,1) && uics_goto_may(k,0));   /* the capture asks this client's own slot */
        pstk_capture_slot=k;
        ptele_installed=0;assert(!uics_goto_may(k,1) && !uics_goto_may(k,0));ptele_installed=1;
        ptele_failed=1;assert(!uics_goto_may(k,0));ptele_failed=0;
        ptele_armed=0;assert(!uics_goto_may(k,0));ptele_armed=1;
        pfslots[k].walking=0;assert(!uics_goto_may(k,1) && !uics_goto_may(k,0));        /* seated: "Undock", not "Go to Ship" */
    }
    assert(!uics_goto_may(0,0) && !uics_goto_may(PILOT_SLOTS+1,0));
    /* the claim: not armed or another entry is not this module's; outside a capture refused */
    {   uint64_t frame[12]={0},ret=7;
        frame[4]=0x77;frame[3]=0;frame[2]=1;frame[1]=1;   /* rcx ship, dl allowcontrolling, r8b instant, r9b force */
        uics_armed=0;uics_teleport_index=12;assert(!uics_teleport_decide(12,frame,&ret) && !ret);
        uics_armed=1;assert(!uics_teleport_decide(11,frame,&ret));
        pstk_capturing=0;pstk_capture_slot=1;ret=7;(void)uics_teleport_decide(12,frame,&ret);
        assert(!ret && !uics_goto_captured && uics_goto_refused==1 && uics_last==UICS_CLASS_TELEPORT);
        pstk_capturing=1;
    }
    /* the apply: slot 1 canonical, X4's export with allowcontrolling false and instant true, force as captured */
    test_uics_teleports=0;pstk_scope_slot=0;const char *why="-";
    assert(uics_goto_run(1,0x77,1,&why) && test_uics_teleports==1 && test_uics_teleport_ship==0x77 && !test_uics_teleport_scope &&
           !test_uics_teleport_flags[0] && test_uics_teleport_flags[1]==1 && test_uics_teleport_flags[2]==1 && uics_goto_applied==1);
    test_uics_seated_answer=1;assert(uics_goto_run(1,0x77,0,&why) && test_uics_teleports==1 && uics_goto_stale==1);   /* sits by then */
    test_uics_seated_answer=0;
    /* slots 3 and 8: in their own scope while walking; outside it, in another slot's, or seated by then: nothing (stale) */
    for(unsigned k=3;k<=8;k+=5) {
        const unsigned before=test_uics_teleports;const LONG64 st=uics_goto_stale,ap=uics_goto_applied;
        pfslots[k].walking=1;
        pstk_scope_slot=0;assert(uics_goto_run(k,0x88,0,&why) && test_uics_teleports==before && uics_goto_stale==st+1);
        pstk_scope_slot=k==3?8:3;assert(uics_goto_run(k,0x88,0,&why) && test_uics_teleports==before && uics_goto_stale==st+2);
        pstk_scope_slot=k;assert(uics_goto_run(k,0x88,0,&why) && test_uics_teleports==before+1 && test_uics_teleport_scope==k &&
                                 test_uics_teleport_ship==0x88 && !test_uics_teleport_flags[0] && test_uics_teleport_flags[1]==1 &&
                                 !test_uics_teleport_flags[2] && uics_goto_applied==ap+1);
        pfslots[k].walking=0;assert(uics_goto_run(k,0x88,0,&why) && test_uics_teleports==before+1 && uics_goto_stale==st+3);
    }
    /* no export (the entry not claimed): stale */
    uics_teleport_test=NULL;uics_teleport_index=UINT_MAX;pstk_scope_slot=0;
    {const LONG64 st=uics_goto_stale;assert(uics_goto_run(1,0x77,0,&why) && uics_goto_stale==st+1);}
    {char out[512];assert(uics_status(out,sizeof(out))>0 && strstr(out," goto=0:0:1:"));}
    uics_canon_seated_test=NULL;
    pslot_p1=was_p1;uics_armed=armed;pfslot_armed=farmed;pstk_capturing=capturing;ptele_armed=tarmed;ptele_installed=tinstalled;ptele_failed=tfailed;
    pstk_capture_slot=slot;pstk_scope_slot=scope;uics_teleport_index=was_index;
    pfslots[3].walking=walking3;pfslots[8].walking=walking8;pfslots[3].fpc=fpc3;pfslots[8].fpc=fpc8;
    uics_goto_captured=uics_goto_refused=uics_goto_applied=uics_goto_stale=0;
    InterlockedExchange64(&uics_stale,stale);InterlockedExchange64(&uics_applied,applied);InterlockedExchange64(&uics_refused,refused);
    puts("ui compslot: Go to Ship (TeleportPlayerTo) for slots 1, 3 and 8: who may, the claim's refusals, the event's shape, the apply in the slot's scope PASS");
}
/* The interact menu's Scan of a ship (header, scan): the claim peeks U::BasicScanAction and runs X4's own perform on this
 * client for slots 1, 2 and 8 (its StartScan is the UI replay's generic call), no event of this module; a class without a
 * verdict is still refused. Before 7 Dec the scan had no row and every player's menu Scan was refused. */
static void test_ui_compslot_scan(void) {
    static _Alignas(16) unsigned char cont[0x40],act[0x20],other[0x20];static void *vt[4],*vto[4];
    unsigned char *const saved_base=pnat_base;const DWORD thread=ui_thread;const LONG depth=uirep_ui_depth,replaying=uirep_replaying;
    const int stopped=uirep_stopped,armed=uics_armed,capturing=pstk_capturing;const unsigned slot=pstk_capture_slot,index=uics_index;
    const LONG64 captured=uics_captured,refused=uics_refused,scans=uics_scans;
    void *q;uics_slot_arg arg={0x4242,"con_scan"};uint64_t frame[12]={0},ret=7;
    memset(cont,0,sizeof(cont));memset(act,0,sizeof(act));memset(other,0,sizeof(other));
    pnat_base=(unsigned char *)&vt[0]-UICS_CLASS_SCAN;   /* the action's vtable at the class's RVA */
    q=&vt[0];memcpy(act,&q,8);q=act;memcpy(cont+0x10,&q,8);
    assert(uics_class(cont,0,0)==UICS_CLASS_SCAN && !uics_verdict(1,UICS_CLASS_SCAN) && !uics_verdict(2,UICS_CLASS_SCAN));   /* never an event */
    assert(uics_local_scan(1,UICS_CLASS_SCAN) && uics_local_scan(2,UICS_CLASS_SCAN) && uics_local_scan(PILOT_SLOTS,UICS_CLASS_SCAN));
    assert(!uics_local_scan(0,UICS_CLASS_SCAN) && !uics_local_scan(PILOT_SLOTS+1,UICS_CLASS_SCAN) && !uics_local_scan(1,UICS_CLASS_HACK) &&
           !uics_local_scan(2,UICS_CLASS_CONTROL));
    uics_perform_test[0]=test_uics_original_single;uics_perform_test[1]=test_uics_original_multi;uics_export_test=test_uics_export;
    test_uics_container=cont;test_uics_multi=0;
    ui_thread=GetCurrentThreadId();uirep_ui_depth=1;uirep_replaying=0;uirep_stopped=0;pstk_capturing=1;uics_armed=1;uics_index=9;
    q=&arg;memcpy(&frame[4],&q,8);frame[3]=0;   /* rcx the slot, edx the action's index */
    for(unsigned k=1;k<=PILOT_SLOTS;k+=(k==2?PILOT_SLOTS-2:1)) {   /* slots 1, 2 and N */
        const unsigned before=test_uics_originals[0],exports=test_uics_exports;
        pstk_capture_slot=k;ret=7;
        assert(uics_claim_decide(9,frame,&ret)==1 && ret==1);
        assert(test_uics_exports==exports+2 && test_uics_originals[0]==before+1 && test_uics_component==0x4242 && !strcmp(test_uics_connection,"con_scan"));
        assert(uics_captured==captured && uics_refused==refused && uics_last==UICS_CLASS_SCAN && uics_mode==UICS_PASS);
    }
    assert(uics_scans==scans+3);
    /* another class with no verdict: refused, nothing performed */
    q=&vto[0];memcpy(other,&q,8);q=other;memcpy(cont+0x10,&q,8);
    {   const unsigned before=test_uics_originals[0];pstk_capture_slot=2;ret=7;
        (void)uics_claim_decide(9,frame,&ret);
        assert(!ret && test_uics_originals[0]==before && uics_refused==refused+1 && uics_scans==scans+3);
    }
    {char out[640];assert(uics_status(out,sizeof(out))>0 && strstr(out," scans=3"));}
    uics_perform_test[0]=uics_perform_test[1]=NULL;uics_export_test=NULL;
    pnat_base=saved_base;ui_thread=thread;uirep_ui_depth=depth;uirep_replaying=replaying;uirep_stopped=stopped;uics_armed=armed;pstk_capturing=capturing;
    pstk_capture_slot=slot;uics_index=index;
    InterlockedExchange64(&uics_captured,captured);InterlockedExchange64(&uics_refused,refused);InterlockedExchange64(&uics_scans,scans);
    puts("ui compslot: the interact menu's Scan (U::BasicScanAction) runs X4's own perform for slots 1, 2 and N, no event; another class refused PASS");
}
/* A crafting bench and the consoles (header, bench, consoles): each action only opens this client's menu, so the claim runs
 * X4's own perform for slot 1 and for a walking slot 2..N (Info and Trade: any slot), no event of this module; a seated slot
 * 2..N at a console and a class without a verdict are refused. Before 12 Dec none had a row and nobody's bench did anything. */
static void test_ui_compslot_workbench(void) {
    static _Alignas(16) unsigned char cont[0x40],act[0x20],other[0x20];static void *vt[4],*vto[4];
    unsigned char *const saved_base=pnat_base;const DWORD thread=ui_thread;const LONG depth=uirep_ui_depth,replaying=uirep_replaying;
    const int stopped=uirep_stopped,armed=uics_armed,capturing=pstk_capturing,farmed=pfslot_armed;const unsigned slot=pstk_capture_slot,index=uics_index;
    int walking[PILOT_SLOTS+1];
    const LONG64 captured=uics_captured,refused=uics_refused,consoles=uics_consoles;LONG64 opened=0,refusals=0;
    void *q;uics_slot_arg arg={0x4343,"con_workbench"};uint64_t frame[12]={0},ret=7;
    for(unsigned k=0;k<=PILOT_SLOTS;k++) walking[k]=pfslots[k].walking;
    /* the rows: the bench first, nine classes, each once, none with a verdict (never an event), none another module's class */
    assert(UICS_LOCAL_MENUS==9 && uics_local_menus[0].klass==UICS_CLASS_WORKBENCH && !strcmp(uics_local_menus[0].menu,"CraftingMenu"));
    for(unsigned i=0;i<UICS_LOCAL_MENUS;i++) {
        const uint32_t klass=uics_local_menus[i].klass;
        assert(uics_menu_row_of(klass)==&uics_local_menus[i] && uics_local_menus[i].name && uics_local_menus[i].menu);
        assert(!uics_verdict(1,klass) && !uics_verdict(2,klass) && uics_local_counter(klass)==&uics_consoles);
        assert(klass!=UICS_CLASS_SCAN && klass!=UICS_CLASS_HACK && klass!=UICS_CLASS_TRANSPORTER && klass!=UICS_CLASS_PERSON && !uics_is_bomb(klass) && !uics_is_part(klass));
        assert(uics_local_menus[i].on_foot==(klass!=UICS_CLASS_INFO && klass!=UICS_CLASS_CONTAINER_TRADE));
    }
    assert(!uics_menu_row_of(UICS_CLASS_SCAN) && !uics_menu_row_of(UICS_CLASS_CONTROL) && !uics_menu_row_of(0));
    assert(uics_local_counter(UICS_CLASS_SCAN)==&uics_scans && uics_local_counter(UICS_CLASS_TRANSPORTER)==&uics_menus);
    pfslot_armed=1;pstk_capturing=1;
    for(unsigned k=2;k<=PILOT_SLOTS;k++) pfslots[k].walking=1;
    pstk_capture_slot=1;assert(uics_local_workbench(1,UICS_CLASS_WORKBENCH) && !uics_local_workbench(1,UICS_CLASS_SCAN) && !uics_local_workbench(1,UICS_CLASS_TRANSPORTER));
    assert(!uics_local_workbench(0,UICS_CLASS_WORKBENCH) && !uics_local_workbench(PILOT_SLOTS+1,UICS_CLASS_WORKBENCH) && !uics_local_workbench(PILOT_SLOTS+1,UICS_CLASS_INFO));
    uics_perform_test[0]=test_uics_original_single;uics_perform_test[1]=test_uics_original_multi;uics_export_test=test_uics_export;
    test_uics_container=cont;test_uics_multi=0;
    ui_thread=GetCurrentThreadId();uirep_ui_depth=1;uirep_replaying=0;uirep_stopped=0;uics_armed=1;uics_index=9;
    q=&arg;memcpy(&frame[4],&q,8);frame[3]=0;   /* rcx the slot, edx the action's index */
    memset(cont,0,sizeof(cont));memset(act,0,sizeof(act));memset(other,0,sizeof(other));
    for(unsigned i=0;i<UICS_LOCAL_MENUS;i++) {
        const uint32_t klass=uics_local_menus[i].klass;
        pnat_base=(unsigned char *)&vt[0]-klass;   /* the action's vtable at the class's RVA */
        q=&vt[0];memcpy(act,&q,8);q=act;memcpy(cont+0x10,&q,8);
        assert(uics_class(cont,0,0)==klass);
        for(unsigned k=1;k<=PILOT_SLOTS;k+=(k==2?PILOT_SLOTS-2:1)) {   /* slots 1, 2 and N, walking */
            const unsigned before=test_uics_originals[0],exports=test_uics_exports;
            pstk_capture_slot=k;ret=7;
            assert(uics_local_workbench(k,klass));
            assert(uics_claim_decide(9,frame,&ret)==1 && ret==1);opened++;
            assert(test_uics_exports==exports+2 && test_uics_originals[0]==before+1 && test_uics_component==0x4343 && !strcmp(test_uics_connection,"con_workbench"));
            assert(uics_captured==captured && uics_refused==refused+refusals && uics_last==klass && uics_mode==UICS_PASS);
        }
        /* a seated slot 2: a console refused with nothing performed; Info and Trade open their menu from the seat too */
        {   const unsigned before=test_uics_originals[0];pstk_capture_slot=2;pfslots[2].walking=0;ret=7;
            assert(uics_local_workbench(2,klass)==!uics_local_menus[i].on_foot);
            (void)uics_claim_decide(9,frame,&ret);
            if(uics_local_menus[i].on_foot) {refusals++;assert(!ret && test_uics_originals[0]==before);}
            else {opened++;assert(ret==1 && test_uics_originals[0]==before+1);}
            assert(uics_refused==refused+refusals);
            pfslots[2].walking=1;
        }
        assert(uics_consoles==consoles+opened);
    }
    assert(opened==3*9+2 && refusals==7);
    /* another class with no verdict: refused, nothing performed */
    pnat_base=(unsigned char *)&vt[0]-UICS_CLASS_WORKBENCH;
    q=&vto[0];memcpy(other,&q,8);q=other;memcpy(cont+0x10,&q,8);
    {   const unsigned before=test_uics_originals[0];pstk_capture_slot=1;ret=7;
        (void)uics_claim_decide(9,frame,&ret);
        assert(!ret && test_uics_originals[0]==before && uics_refused==refused+refusals+1 && uics_consoles==consoles+opened);
    }
    {char out[640],want[32];snprintf(want,sizeof(want)," consoles=%lld",(long long)(consoles+opened));assert(uics_status(out,sizeof(out))>0 && strstr(out,want));}
    uics_perform_test[0]=uics_perform_test[1]=NULL;uics_export_test=NULL;
    for(unsigned k=0;k<=PILOT_SLOTS;k++) pfslots[k].walking=walking[k];
    pnat_base=saved_base;ui_thread=thread;uirep_ui_depth=depth;uirep_replaying=replaying;uirep_stopped=stopped;uics_armed=armed;pstk_capturing=capturing;
    pfslot_armed=farmed;pstk_capture_slot=slot;uics_index=index;
    InterlockedExchange64(&uics_captured,captured);InterlockedExchange64(&uics_refused,refused);InterlockedExchange64(&uics_consoles,consoles);
    puts("ui compslot: the crafting bench and eight consoles / target actions run X4's own perform for slots 1, 2 and N (consoles walking), no event; seated at a console and another class refused PASS");
}
/* A crate and a lockbox (header, crate, lockbox): both events for slot 1 and slots 2..N (a crate on foot); the lockbox at
 * the apply is X4's own perform (slot k in its scope, as the bombs); the crate's apply calls the crate's own open with the
 * acting slot's player, slot k only inside its scope while it walks, never on a crate that is gone, is no crate now, or
 * was opened before. */
static unsigned char *test_uics_crate_opened,*test_uics_crate_player;static unsigned test_uics_crate_opens;
static void test_uics_crate_open(unsigned char *crate,unsigned char *player) {
    test_uics_crate_opened=crate;test_uics_crate_player=player;test_uics_crate_opens++;
    memset(crate+UICS_CRATE_WARES,0,16);memcpy(crate+UICS_CRATE_DATA+8,crate+UICS_CRATE_DATA,8);   /* X4 empties it: wares, money, data */
}
static void test_ui_compslot_crate(void) {
    static _Alignas(16) unsigned char crate[0x2c0],region[16];static void *vt[UICS_CRATE_OPEN_SLOT+1];
    unsigned char *const saved_base=pnat_base;const int farmed=pfslot_armed,capturing=pstk_capturing;
    const unsigned slot=pstk_capture_slot,scope=pstk_scope_slot;int walking[PILOT_SLOTS+1];unsigned char *fpc[PILOT_SLOTS+1];
    const LONG64 applied=uics_applied,stale=uics_stale,capplied=uics_crate_applied,cstale=uics_crate_stale;
    void *q;uint64_t wares=0x1234;
    for(unsigned k=0;k<=PILOT_SLOTS;k++) {walking[k]=pfslots[k].walking;fpc[k]=pfslots[k].fpc;}
    /* who may: both classes for every slot, the lockbox X4's perform in the slot's scope, the crate its own apply */
    assert(uics_verdict(1,UICS_CLASS_CRATE) && uics_verdict(2,UICS_CLASS_CRATE) && uics_verdict(1,UICS_CLASS_LOCKBOX) && uics_verdict(2,UICS_CLASS_LOCKBOX));
    assert(uics_slot_performs(UICS_CLASS_LOCKBOX) && uics_slot_performs(UICS_CLASS_BOMB_TRIGGER) && !uics_slot_performs(UICS_CLASS_CRATE) &&
           !uics_slot_performs(UICS_CLASS_CONTROL) && !uics_menu_row_of(UICS_CLASS_CRATE) && !uics_menu_row_of(UICS_CLASS_LOCKBOX));
    {   unsigned char data[UIREP_REF+6+9];const char *why="-";const int armed=uics_armed;
        memset(data,0,sizeof(data));
        for(unsigned i=0;i<4;i++) data[UIREP_REF+1+i]=(unsigned char)(UICS_CLASS_CRATE>>(8*i));
        data[UIREP_REF+5]=9;memcpy(data+UIREP_REF+6,"con_crate",9);
        uics_armed=1;assert(uics_event_ok(1,UICS_OP,data,sizeof(data),&why) && uics_event_ok(PILOT_SLOTS,UICS_OP,data,sizeof(data),&why));
        for(unsigned i=0;i<4;i++) data[UIREP_REF+1+i]=(unsigned char)(UICS_CLASS_LOCKBOX>>(8*i));
        assert(uics_event_ok(2,UICS_OP,data,sizeof(data),&why));
        uics_armed=armed;
    }
    /* the crate: X4's open in slot 905 of its vtable, something in it */
    pnat_base=region;memset(crate,0,sizeof(crate));memset(vt,0,sizeof(vt));
    vt[UICS_CRATE_OPEN_SLOT]=region+UICS_CRATE_OPEN;q=vt;memcpy(crate,&q,8);memcpy(crate+UICS_CRATE_WARES,&wares,8);
    uics_crate_open_test=test_uics_crate_open;uics_slot_player_test=test_uics_part_player;test_uics_crate_opens=0;
    pfslot_armed=1;pstk_capturing=1;
    assert(!strcmp(uics_crate_run(0,crate),"scope") && !strcmp(uics_crate_run(PILOT_SLOTS+1,crate),"scope"));
    pstk_scope_slot=0;assert(!uics_crate_run(1,crate) && test_uics_crate_opens==1 && test_uics_crate_opened==crate && test_uics_crate_player==test_uics_players[1]);
    assert(!strcmp(uics_crate_run(1,crate),"empty") && test_uics_crate_opens==1);                  /* opened before: nothing */
    {   unsigned char *b=crate+0x10;memcpy(crate+UICS_CRATE_DATA,&b,8);b+=8;memcpy(crate+UICS_CRATE_DATA+8,&b,8);}   /* data only */
    pfslots[3].walking=1;pfslots[3].fpc=crate;
    assert(!strcmp(uics_crate_run(3,crate),"scope") && test_uics_crate_opens==1);                  /* outside slot 3's scope */
    pstk_scope_slot=PILOT_SLOTS;assert(!strcmp(uics_crate_run(3,crate),"scope"));                  /* another slot's scope */
    pstk_scope_slot=3;pfslots[3].walking=0;assert(!strcmp(uics_crate_run(3,crate),"scope"));      /* seated */
    pfslots[3].walking=1;assert(!uics_crate_run(3,crate) && test_uics_crate_opens==2 && test_uics_crate_player==test_uics_players[3]);
    {uint64_t m=500;memcpy(crate+UICS_CRATE_MONEY,&m,8);}   /* money only */
    pstk_scope_slot=0;vt[UICS_CRATE_OPEN_SLOT]=region+UICS_CRATE_OPEN+0x10;assert(!strcmp(uics_crate_run(1,crate),"crate"));   /* no crate now */
    vt[UICS_CRATE_OPEN_SLOT]=region+UICS_CRATE_OPEN;assert(!strcmp(uics_crate_run(1,NULL),"crate"));                           /* gone */
    pstk_scope_slot=2;pfslots[2].walking=1;pfslots[2].fpc=crate;assert(!strcmp(uics_crate_run(2,crate),"player") && test_uics_crate_opens==2);   /* no player 2 */
    pstk_scope_slot=0;assert(!uics_crate_run(1,crate) && test_uics_crate_opens==3);
    assert(uics_crate_applied==capplied+3 && uics_crate_stale==cstale+9 && uics_applied==applied+3 && uics_stale==stale+9);
    {char out[640];assert(uics_status(out,sizeof(out))>0 && strstr(out," crates="));}
    uics_crate_open_test=NULL;uics_slot_player_test=NULL;
    for(unsigned k=0;k<=PILOT_SLOTS;k++) {pfslots[k].walking=walking[k];pfslots[k].fpc=fpc[k];}
    pnat_base=saved_base;pfslot_armed=farmed;pstk_capturing=capturing;pstk_capture_slot=slot;pstk_scope_slot=scope;
    InterlockedExchange64(&uics_applied,applied);InterlockedExchange64(&uics_stale,stale);
    InterlockedExchange64(&uics_crate_applied,capplied);InterlockedExchange64(&uics_crate_stale,cstale);
    puts("ui compslot: a crate opened for slots 1 and 3 with the acting player (slot k in its scope, walking), stale when gone, no crate or empty; the lockbox an event of every slot PASS");
}
static void test_ui_compslot(void) {
    {   const world_hash_find_fn raw=world_hash_find_raw;const uint64_t skipped=world_hash_dead_skipped;
        memset(test_census_object,0,sizeof(test_census_object));world_hash_find_raw=test_census_find;
        assert(world_hash_find_live(NULL,7,4)==(void*)test_census_object && !world_hash_find_live(NULL,8,4));   /* alive; not mapped */
        test_census_object[0xd3]=1;assert(world_hash_find_live(NULL,7,4)==(void*)test_census_object);              /* dying: still there */
        test_census_object[0xd3]=2;assert(!world_hash_find_live(NULL,7,4) && world_hash_dead_skipped==skipped+1);  /* dead: gone */
        world_hash_find_raw=raw;world_hash_dead_skipped=skipped;
    }
    static _Alignas(16) unsigned char region[0x100],single[0x40],multi[0x40],action[3][0x20];static unsigned char *vector[2];
    unsigned char *saved_base=pnat_base;
    /* slot 1 at a post of another player's ship (header, post aboard): a secondary post's control position while X4's player
     * stands; the pilot's seat, no position, or seated already: not */
    {   const int pilot=313,seen=uics_seen_position;
        uics_pilot_position_test=pilot;uics_post_seated_test=test_uics_seated;test_uics_seated_answer=0;
        uics_seen_position=249;assert(uics_post_aboard_ok());
        test_uics_seated_answer=1;assert(!uics_post_aboard_ok());test_uics_seated_answer=0;
        uics_seen_position=pilot;assert(!uics_post_aboard_ok());
        uics_seen_position=0;assert(!uics_post_aboard_ok());
        uics_post_seated_test=NULL;uics_pilot_position_test=0;uics_seen_position=seen;
    }
    memset(single,0,sizeof(single));memset(multi,0,sizeof(multi));memset(action,0,sizeof(action));
    pnat_base=region;
    void *vt;unsigned char *p;
    vt=region+0x10;memcpy(action[0],&vt,8);vt=region+0x20;memcpy(action[1],&vt,8);vt=region+0x30;memcpy(action[2],&vt,8);
    p=action[0];memcpy(single+0x10,&p,8);
    vector[0]=action[1];vector[1]=action[2];
    p=(unsigned char *)&vector[0];memcpy(multi+0x10,&p,8);p=(unsigned char *)&vector[2];memcpy(multi+0x18,&p,8);
    assert(uics_class(single,0,0)==0x10 && !uics_class(single,1,0) && !uics_class(NULL,0,0));
    assert(uics_class(multi,0,1)==0x20 && uics_class(multi,1,1)==0x30 && !uics_class(multi,2,1));
    /* the table: slot 1's airlock and control position; nothing else, nobody else */
    assert(!uics_verdict(1,0x10) && !uics_verdict(2,0x10) && !uics_verdict(1,0));
    assert(uics_verdict(1,UICS_CLASS_AIRLOCK) && uics_verdict(1,UICS_CLASS_CONTROL) && uics_verdict(2,UICS_CLASS_AIRLOCK) && !uics_verdict(8,UICS_CLASS_CONTROL));
    /* slot 1's vehicle (lockstep_pilot_death.h): another ship is expected with no ship of its own, or inside the window of an
     * applied action; never without the death module */
    {   const int armed=pdeath_armed;const uint64_t until=pveh_allow_until;unsigned char ship[8]={0};
        pdeath_armed=0;pveh_allow_until=0;assert(!pveh_adopt_ok(10,NULL));
        pdeath_armed=1;assert(pveh_adopt_ok(10,NULL) && !pveh_adopt_ok(10,ship));
        pveh_allow(100);assert(pveh_adopt_ok(100+PVEH_WINDOW,ship) && !pveh_adopt_ok(101+PVEH_WINDOW,ship));
        pdeath_armed=armed;pveh_allow_until=until;
    }
    /* slot 1 out of its suit: X4 took its player off the suit's controls (no PlayerController) while it lives, the suit
     * whole or gone: the slot walks without a ship, no death; still at the controls of a whole suit: nothing; not in a
     * suit, or the player dying with it: not this */
    {   static _Alignas(16) unsigned char player[0x200],seat[8];pilot_slot s;pdeath_slot d;const void *const was=pdeath_player;
        pdeath_player=NULL;   /* as live: the controller's object, none without a controller; the life asked is the player's */
        const int in=pveh_in_suit,foot=pfoot_armed,fire=pfire_armed;const unsigned state=(unsigned)pfoot_state;const uint64_t lefts=pveh_lefts,ptick=pfoot_transition_tick;
        unsigned char *const ship=pnat_ship,*const ctl=pnat_controller;
        memset(player,0,sizeof(player));memset(&s,0,sizeof(s));memset(&d,0,sizeof(d));pveh_player_test=player;pfoot_armed=1;pfire_armed=0;
        pveh_in_suit=0;assert(!pveh_left(&s,&d,7,NULL));                                   /* not in a suit */
        pveh_in_suit=1;assert(!pveh_left(&s,&d,7,seat) && pveh_in_suit && !d.lost);        /* flying it: nothing (the suit not seen dying) */
        player[PDEATH_LIFECYCLE]=1;assert(!pveh_left(&s,&d,7,NULL) && pveh_in_suit);       /* the player goes too: a death, not this */
        player[PDEATH_LIFECYCLE]=0;pfoot_state=PFOOT_SEATED;
        assert(pveh_left(&s,&d,7,NULL) && !pveh_in_suit && d.lost && !pnat_ship && !pnat_controller && pfoot_state==PFOOT_WALKING &&
               pveh_lefts==lefts+1);
        {const char *e=pdeath_take_events();assert(e && strstr(e,"left1:1"));}
        assert(!pveh_left(&s,&d,8,NULL));                                                   /* once */
        /* ...and stands in a ship by then: that ship is the slot's, no controller (as after a stand-up in it); a suit
         * around it, a ship that is going, no ship: still none */
        {   static _Alignas(16) unsigned char home[0x200];const pilot_find_fn find=pdeath_find;void *const map=pdeath_map;const uint64_t aboards=pveh_aboards;
            uint64_t id=0x4321;memset(home,0,sizeof(home));memcpy(home+8,&id,8);
            pdeath_find=test_uics_find_home;pdeath_map=home;test_uics_home=home;pveh_around_test=test_uics_around;
            test_uics_around_ship=NULL;assert(!pveh_aboard(&s,&d) && d.lost);                           /* in no ship */
            test_uics_around_ship=home;home[PDEATH_LIFECYCLE]=1;assert(!pveh_aboard(&s,&d) && d.lost);  /* a ship that is going */
            home[PDEATH_LIFECYCLE]=0;
            assert(pveh_aboard(&s,&d) && !d.lost && s.runtime==id && s.object==home && pnat_ship==home && !pnat_controller && pveh_aboards==aboards+1);
            {const char *e=pdeath_take_events();assert(e && strstr(e,"aboard1:1"));}
            assert(!pveh_aboard(&s,&d));                                                    /* once */
            pdeath_find=find;pdeath_map=map;pveh_around_test=NULL;pveh_aboards=aboards;pveh_aboard_until=0;
        }
        pdeath_player=was;pveh_player_test=NULL;pveh_in_suit=in;pfoot_armed=foot;pfire_armed=fire;pfoot_state=state;pveh_lefts=lefts;pfoot_transition_tick=ptick;pnat_ship=ship;pnat_controller=ctl;
    }
    /* the on-foot click: refused until this module is armed, then this client's own */
    {   const int foot=pfoot_armed,on=uics_on;
        pfoot_armed=1;uics_on=0;assert(pfoot_id(1u,0x78)==PFOOT_REFUSE_ID && pstk_verdict(PSTK_STATE,0x78)==PSTK_REFUSE);
        uics_on=1;assert(pfoot_id(1u,0x78)==PFOOT_NONE && pstk_verdict(PSTK_STATE,0x78)==PSTK_LOCAL && pstk_verdict_slot(PSTK_STATE,0x78,2)==PSTK_LOCAL);
        assert(pfoot_id(1u,0x1a)==PFOOT_WALK_ID);
        pfoot_armed=foot;uics_on=on;
    }
    /* slots 2..N: the seat of the own ship while walking is the sit-down; another ship's, another class, seated: not */
    {   static _Alignas(16) unsigned char ship[0x80],room[0x80],seat[0x80],other[0x80];unsigned char *q;
        memset(ship,0,sizeof(ship));memset(other,0,sizeof(other));
        q=ship;memcpy(room+0x70,&q,8);q=room;memcpy(seat+0x70,&q,8);
        assert(uics_under(seat,ship) && uics_under(room,ship) && uics_under(ship,ship) && !uics_under(other,ship) && !uics_under(seat,other) &&
               !uics_under(NULL,ship) && !uics_under(seat,NULL));
        unsigned char *const was_ship=pslots[2].ship;const int armed=pfslot_armed,capturing=pstk_capturing;const unsigned slot=pstk_capture_slot;
        const unsigned char walking=(unsigned char)pfslots[2].walking;
        pslots[2].ship=ship;pfslot_armed=1;pstk_capturing=1;pstk_capture_slot=2;pfslots[2].walking=1;
        assert(uics_slot_seat(2,UICS_CLASS_CONTROL,seat) && !uics_slot_seat(2,UICS_CLASS_AIRLOCK,seat) && !uics_slot_seat(2,UICS_CLASS_CONTROL,other) &&
               !uics_slot_seat(1,UICS_CLASS_CONTROL,seat));
        assert(!uics_seat_term(2,UICS_CLASS_CONTROL,seat) && !strcmp(uics_seat_term(2,UICS_CLASS_AIRLOCK,seat),"class") && !strcmp(uics_seat_term(1,UICS_CLASS_CONTROL,seat),"class"));
        pfslots[2].walking=0;assert(!uics_slot_seat(2,UICS_CLASS_CONTROL,seat) && !strcmp(uics_seat_term(2,UICS_CLASS_CONTROL,seat),"not_walking"));
        /* a refused seat click's row names the term (UI_GUARD_REFUSED args=), without the row's separators */
        uics_seat_note("not_walking",2,seat);assert(!strncmp(uiguard_detail,"seat/not_walking/pos",20) && !strpbrk(uiguard_detail,",:"));uiguard_detail[0]=0;
        /* the seat's click in the slot's record: GET_UP marked PFOOT_SEAT_CLICK (the key itself does nothing on foot) */
        {   const LONG live=pnat_live;const pstk_record build=pstk_build;memset(&pstk_build,0,sizeof(pstk_build));
            pnat_live=0;assert(!uics_seat_record() && !pstk_build.count);
            pnat_live=1;assert(uics_seat_record() && pstk_build.count==1 && pstk_build.events[0].kind==PSTK_ACTION &&
                               pstk_build.events[0].id==PFOOT_GET_UP && pstk_build.events[0].value==PFOOT_SEAT_CLICK);
            pnat_live=live;pstk_build=build;}
        /* the airlock of the own ship: only while the slot may leave (alive, walking, the death module with its suit) */
        {   const int darmed=pdeath_armed,dsuit=pdeath_suit,seated=pslots[2].seated,pwalking=pslots[2].walking;const unsigned count=pilot_slot_count,dead=pilot_slots[1].dead;
            const pdeath_slot was=pdeath_slots[1];
            memset(&pdeath_slots[1],0,sizeof(pdeath_slots[1]));pilot_slot_count=2;pilot_slots[1].dead=0;pslots[2].seated=1;pslots[2].walking=1;
            pdeath_armed=1;pdeath_suit=0;assert(!pvehk_may(2) && !uics_slot_airlock(2,UICS_CLASS_AIRLOCK,seat));
            pdeath_suit=1;assert(pvehk_may(2) && uics_slot_airlock(2,UICS_CLASS_AIRLOCK,seat) && !uics_slot_airlock(2,UICS_CLASS_AIRLOCK,other) &&
                                 !uics_slot_airlock(2,UICS_CLASS_CONTROL,seat) && !pvehk_may(1));
            pslots[2].walking=0;assert(!pvehk_may(2));pslots[2].walking=1;
            pdeath_slots[1].out=2;assert(!pvehk_may(2) && !pvehk_ask(2,50));
            pdeath_slots[1]=was;pdeath_armed=darmed;pdeath_suit=dsuit;pslots[2].seated=seated;pslots[2].walking=pwalking;pilot_slot_count=count;pilot_slots[1].dead=dead;
        }
        pslots[2].ship=was_ship;pfslot_armed=armed;pstk_capturing=capturing;pstk_capture_slot=slot;pfslots[2].walking=walking;
    }
    /* slot 1's seat at the apply: the action's check (this client's crosshair) is answered yes for the call through a
     * copy of the action's vtable, and the action has its own again after; not pinned, or a vtable whose two slots are
     * not the pinned functions: X4's perform as it is (the check says no here: nothing) */
    {   static _Alignas(16) unsigned char cont[0x40],act[0x20];static void *vt[1+UICS_SHADOW_SLOTS+1];void *q;const int pinned=uics_seat_pinned;
        const LONG64 forced=uics_seat_forced,plain=uics_seat_plain;void *now=NULL;
        memset(cont,0,sizeof(cont));memset(act,0,sizeof(act));memset(vt,0,sizeof(vt));
        vt[1+1]=region+UICS_CONTROL_POSSIBLE;vt[1+2]=region+UICS_CONTROL_EXECUTE;   /* compared, never called */
        q=&vt[1];memcpy(act,&q,8);q=act;memcpy(cont+0x10,&q,8);
        test_uics_seat_asked=0;uics_seat_pinned=1;
        assert(uics_perform_seat(test_uics_original_seat,cont,0,0)==1 && test_uics_seat_asked==1 && test_uics_seat_answer==1);
        memcpy(&now,act,8);assert(now==(void *)&vt[1] && !uics_shadow_action && uics_seat_forced==forced+1 && uics_seat_plain==plain);
        assert(vt[1+1]==(void *)(region+UICS_CONTROL_POSSIBLE));                       /* the class's own vtable untouched */
        /* a fault inside the call: uics_call's restore finds the copy and puts the action's own back */
        uics_shadow_vtable=(uint64_t *)&vt[1];uics_shadow_action=act;q=uics_shadow+1;memcpy(act,&q,8);
        uics_shadow_restore();memcpy(&now,act,8);assert(now==(void *)&vt[1] && !uics_shadow_action);
        uics_shadow_restore();memcpy(&now,act,8);assert(now==(void *)&vt[1]);        /* again: nothing */
        /* another function in the slot: left to X4 */
        vt[1+1]=(void *)test_uics_possible_no;
        assert(uics_perform_seat(test_uics_original_seat,cont,0,0)==0 && test_uics_seat_asked==2 && uics_seat_plain==plain+1 && uics_seat_forced==forced+1);
        vt[1+1]=region+UICS_CONTROL_POSSIBLE;uics_seat_pinned=0;
        memcpy(&now,act,8);assert(now==(void *)&vt[1]);
        uics_seat_pinned=pinned;InterlockedExchange64(&uics_seat_forced,forced);InterlockedExchange64(&uics_seat_plain,plain);
        {char out[512];assert(uics_status(out,sizeof(out))>0 && strstr(out," seat=") && strstr(out," instant="));}
    }
    uics_perform_test[0]=test_uics_original_single;uics_perform_test[1]=test_uics_original_multi;uics_export_test=test_uics_export;
    test_uics_originals[0]=test_uics_originals[1]=0;test_uics_exports=0;
    const LONG64 passed=uics_passed;
    /* X4's own call: straight through */
    InterlockedExchange(&uics_mode,UICS_PASS);
    assert(uics_perform_single(single,0)==1 && test_uics_originals[0]==1 && uics_passed==passed+1);
    /* a peek: the class noted, nothing performed */
    test_uics_container=single;test_uics_multi=0;
    assert(uics_call(UICS_PEEK,0x1234,"con_airlock",0,0) && test_uics_exports==1 && uics_seen==0x10 && !uics_ran && test_uics_originals[0]==1);
    assert(test_uics_component==0x1234 && !strcmp(test_uics_connection,"con_airlock") && uics_mode==UICS_PASS);
    test_uics_container=multi;test_uics_multi=1;
    assert(uics_call(UICS_PEEK,0x1234,"con_x",1,0) && uics_seen==0x30 && !test_uics_originals[1]);
    /* an apply: the named class performs, another class or a missing action does not */
    assert(uics_call(UICS_APPLY,0x1234,"con_x",1,0x30) && uics_ran && test_uics_originals[1]==1 && test_uics_last_index==1);
    assert(uics_call(UICS_APPLY,0x1234,"con_x",0,0x30) && !uics_ran && uics_seen==0x20 && test_uics_originals[1]==1);
    assert(uics_call(UICS_APPLY,0x1234,"con_x",5,0x30) && !uics_ran && !uics_seen && test_uics_originals[1]==1);
    /* a placed bomb's actions (header, the bomb classes): every slot may use them; slot k's apply performs in its scope only */
    {   const uint32_t bombs[4]={UICS_CLASS_BOMB_TRIGGER,UICS_CLASS_BOMB_TRIGGER_ALL,UICS_CLASS_BOMB_DEFUSE,UICS_CLASS_BOMB_DETACH};
        for(unsigned i=0;i<4;i++) assert(uics_is_bomb(bombs[i]) && uics_verdict(1,bombs[i]) && uics_verdict(3,bombs[i]) && uics_verdict(8,bombs[i]));
        assert(!uics_is_bomb(UICS_CLASS_HACK) && !uics_is_bomb(0x2abc340u));   /* the second DetachBombAction (no execute) stays out */
        const unsigned scope=pstk_scope_slot;const LONG64 applied=uics_bomb_applied,stale=uics_bomb_stale;const char *why="-";
        const unsigned performed=test_uics_originals[1];
        pstk_scope_slot=0;assert(uics_bomb_run(3,0x1234,"con_x",1,0x30,&why) && test_uics_originals[1]==performed && uics_bomb_stale==stale+1);
        pstk_scope_slot=3;assert(uics_bomb_run(3,0x1234,"con_x",1,0x30,&why) && test_uics_originals[1]==performed+1 && uics_bomb_applied==applied+1);
        pstk_scope_slot=8;assert(uics_bomb_run(3,0x1234,"con_x",1,0x30,&why) && test_uics_originals[1]==performed+1);   /* another slot's scope */
        assert(uics_bomb_run(8,0x1234,"con_x",0,0x30,&why) && test_uics_originals[1]==performed+1 && uics_bomb_stale==stale+3);   /* gone: stale */
        pstk_scope_slot=scope;InterlockedExchange64(&uics_bomb_applied,applied);InterlockedExchange64(&uics_bomb_stale,stale);
        test_uics_originals[1]=performed;
    }
    /* another thread's call during a peek passes: the mode is this thread's */
    {const DWORD mine=uics_thread;InterlockedExchange(&uics_mode,UICS_PEEK);uics_thread=mine+1;
     assert(uics_perform_single(single,0)==1 && test_uics_originals[0]==2);InterlockedExchange(&uics_mode,UICS_PASS);uics_thread=mine;}
    /* the event's shape: reference, index, class, name; not armed and a class nobody may use are refused */
    {   unsigned char data[UIREP_REF+6+4];const char *why="-";const int armed=uics_armed;
        memset(data,0,sizeof(data));data[UIREP_REF]=0;data[UIREP_REF+1]=0x10;data[UIREP_REF+5]=4;memcpy(data+UIREP_REF+6,"con1",4);
        uics_armed=0;assert(!uics_event_ok(1,UICS_OP,data,sizeof(data),&why) && !strcmp(why,"ui_compslot"));
        uics_armed=1;why="-";assert(!uics_event_ok(1,UICS_OP,data,sizeof(data),&why) && !strcmp(why,"ui_compslot_class"));
        why="-";assert(!uics_event_ok(1,UICS_OP,data,sizeof(data)-1,&why) && !strcmp(why,"ui_compslot"));
        data[UIREP_REF+5]=0;why="-";assert(!uics_event_ok(1,UICS_OP,data,UIREP_REF+7,&why) && !strcmp(why,"ui_compslot"));
        uics_armed=armed;
    }
    /* the target system's instant action: the container's kind by its own perform, the connection's name, the claim's
     * early answers (not armed: not this module's; armed outside a capture: refused) */
    {   static _Alignas(16) unsigned char cs[0x20],cm[0x20],cx[0x20];static void *vs[0x13],*vm[0x13],*vx[0x13];void *q;char name[UICS_NAME_MAX+1];
        static char longname[UICS_NAME_MAX+8];uint64_t frame[12]={0},ret=7;const int armed=uics_armed;const unsigned was=uics_action_index;
        vs[UICS_CONTAINER_PERFORM/8]=region+UICS_SINGLE_PERFORM;vm[UICS_CONTAINER_PERFORM/8]=region+UICS_MULTI_PERFORM;vx[UICS_CONTAINER_PERFORM/8]=region+1;
        q=vs;memcpy(cs,&q,8);q=vm;memcpy(cm,&q,8);q=vx;memcpy(cx,&q,8);
        assert(uics_container_kind(cs)==0 && uics_container_kind(cm)==1 && uics_container_kind(cx)==-1 && uics_container_kind(NULL)==-1);
        assert(uics_name("con_pilot",name)==9 && !strcmp(name,"con_pilot") && !uics_name("",name) && !uics_name(NULL,name));
        memset(longname,'a',sizeof(longname)-1);assert(!uics_name(longname,name));
        uics_armed=0;uics_action_index=5;assert(!uics_action_decide(5,frame,&ret) && !ret);
        uics_armed=1;assert(!uics_action_decide(6,frame,&ret));                      /* another entry's call */
        {const LONG64 refused=uics_refused,instant=uics_instant;ret=7;(void)uics_action_decide(5,frame,&ret);   /* no lua_State, no capture: refused */
         assert(!ret && uics_refused==refused+1 && uics_instant==instant+1);InterlockedExchange64(&uics_refused,refused);InterlockedExchange64(&uics_instant,instant);}
        uics_armed=armed;uics_action_index=was;
    }
    /* a person on foot (talk): the first person action around a comm action, slot 1 or any walking slot; taken once */
    {   static _Alignas(16) unsigned char person[0x20],comm[0x20],other[0x20];void *q;
        q=region+UICS_CLASS_PERSON;memcpy(person,&q,8);q=comm;memcpy(person+8,&q,8);
        q=region+UICS_CLASS_COMM;memcpy(comm,&q,8);q=region+UICS_CLASS_HACK;memcpy(other,&q,8);
        uics_talk=0;uics_talks=uics_talks_taken=0;assert(!uics_talk_take());
        for(unsigned k=1;k<=PILOT_SLOTS;k++) {
            assert(uics_talk_click(k,k>=2,UICS_CLASS_PERSON,person,0x1000u+k) && uics_talk_take()==0x1000u+k && !uics_talk_take());
            if(k>=2) assert(!uics_talk_click(k,0,UICS_CLASS_PERSON,person,0x1000u+k));   /* seated */
        }
        assert(uics_talks==(LONG64)PILOT_SLOTS && uics_talks_taken==(LONG64)PILOT_SLOTS);
        assert(!uics_talk_click(0,1,UICS_CLASS_PERSON,person,5) && !uics_talk_click(PILOT_SLOTS+1,1,UICS_CLASS_PERSON,person,5));
        assert(!uics_talk_click(2,1,UICS_CLASS_HACK,person,5) && !uics_talk_click(2,1,UICS_CLASS_PERSON,NULL,5) && !uics_talk_click(2,1,UICS_CLASS_PERSON,person,0));
        q=other;memcpy(person+8,&q,8);assert(!uics_talk_click(2,1,UICS_CLASS_PERSON,person,5));   /* around another action: refused */
        q=NULL;memcpy(person+8,&q,8);assert(!uics_talk_click(2,1,UICS_CLASS_PERSON,person,5) && !uics_talk_take());
        uics_talks=uics_talks_taken=0;
    }
    /* the transporter room's terminal: a walking slot 2..N at any transporter (its own ship's, a station's); the
     * menu's spacesuit target (a zone) is refused outside a capture and for another entry is not this module's */
    {   static unsigned char ship[0x80],room[0x80],other[0x80];unsigned char *p;uint64_t frame[12]={0},ret=7;
        const int armed=uics_armed,farmed=pfslot_armed,fwalking=pfslots[2].walking,capturing=pstk_capturing;const unsigned slot=pstk_capture_slot,was=uics_transport_index;
        unsigned char *const sship=pslots[2].ship;
        memset(ship,0,sizeof(ship));memset(room,0,sizeof(room));memset(other,0,sizeof(other));p=ship;memcpy(room+0x70,&p,8);
        pslots[2].ship=ship;pfslot_armed=1;pfslots[2].walking=1;pstk_capturing=1;pstk_capture_slot=2;
        assert(uics_slot_terminal(2,UICS_CLASS_TRANSPORTER,room) && uics_slot_terminal(2,UICS_CLASS_TRANSPORTER,ship) &&
               uics_slot_terminal(2,UICS_CLASS_TRANSPORTER,other) && !uics_slot_terminal(2,UICS_CLASS_TRANSPORTER,NULL) &&
               !uics_slot_terminal(2,UICS_CLASS_CONTROL,room) &&
               uics_slot_terminal(1,UICS_CLASS_TRANSPORTER,room) && uics_slot_terminal(1,UICS_CLASS_TRANSPORTER,other) &&   /* slot 1: X4's own tests */
               !uics_slot_terminal(1,UICS_CLASS_CONTROL,room));
        /* slot 1's command is its own class: slot 1 only, never the action's class as an event */
        assert(uics_verdict(1,UICS_CLASS_TRANSPORT) && uics_verdict(2,UICS_CLASS_TRANSPORT) && !uics_verdict(1,UICS_CLASS_TRANSPORTER) &&
               !uics_verdict(2,UICS_CLASS_TRANSPORTER));
        pfslots[2].walking=0;assert(!uics_slot_terminal(2,UICS_CLASS_TRANSPORTER,room));
        pslots[2].ship=sship;pfslot_armed=farmed;pfslots[2].walking=fwalking;pstk_capturing=capturing;pstk_capture_slot=slot;
        uics_armed=0;uics_transport_index=9;assert(!uics_transport_decide(9,frame,&ret) && !ret);
        uics_armed=1;assert(!uics_transport_decide(8,frame,&ret));                   /* another entry's call */
        {const LONG64 refused=uics_refused;ret=7;(void)uics_transport_decide(9,frame,&ret);   /* no target, no capture: refused */
         assert(!ret && uics_refused==refused+1 && !uics_transports);InterlockedExchange64(&uics_refused,refused);}
        assert(!uics_is_zone(NULL));
        uics_armed=armed;uics_transport_index=was;
    }
    /* a station's control panel (header, hack): the question for slot 1 and a walking slot 2..N at a hack type only;
     * the Yes is one event (reference, 0, the class, the connection's name, the type's id); its shape is checked */
    {   const int farmed=pfslot_armed,fwalking=pfslots[2].walking,fwalking3=pfslots[3].walking,capturing=pstk_capturing,armed=uics_armed;const unsigned slot=pstk_capture_slot,was=uics_hack_index;
        const LONG64 refused=uics_hack_refused;uint64_t frame[12]={0},ret=7;
        uics_ishack_test=test_uics_ishack;pfslot_armed=1;pstk_capturing=1;
        assert(uics_verdict(1,UICS_CLASS_HACK) && uics_verdict(2,UICS_CLASS_HACK));
        pstk_capture_slot=1;assert(uics_hack_question(0x55,"con_hack_01") && !uics_hack_question(0x55,"con_access_01") && !uics_hack_question(0x56,"con_hack_01"));
        pstk_capture_slot=2;pfslots[2].walking=0;assert(!uics_hack_question(0x55,"con_hack_01"));   /* seated: no panel */
        pfslots[2].walking=1;assert(uics_hack_question(0x55,"con_hack_01") && !uics_hack_question(0x55,"con_access_01"));
        assert(!uics_hack_question(0x55,NULL) && uics_hack_refused==refused+5);
        pstk_capture_slot=3;pfslots[3].walking=0;assert(!uics_hack_question(0x55,"con_hack_01"));
        {   unsigned char data[UIREP_REF+6+9+1+12];const char *why="-";unsigned n=0;
            uirep_put_ref(data,0x55);n=UIREP_REF;data[n++]=0;
            for(unsigned i=0;i<4;i++) data[n++]=(unsigned char)(UICS_CLASS_HACK>>(8*i));
            data[n++]=9;memcpy(data+n,"con_hack1",9);n+=9;data[n++]=12;memcpy(data+n,"hack_storage",12);n+=12;
            assert(n==sizeof(data));
            uics_armed=1;assert(uics_event_ok(2,UICS_OP,data,n,&why) && uics_event_ok(1,UICS_OP,data,n,&why));
            why="-";assert(!uics_event_ok(2,UICS_OP,data,n-1,&why) && !strcmp(why,"ui_compslot"));                 /* the type cut short */
            why="-";assert(!uics_event_ok(2,UICS_OP,data,UIREP_REF+6+9,&why) && !strcmp(why,"ui_compslot"));       /* no type: not a hack's shape */
            data[UIREP_REF+6+9]=0;why="-";assert(!uics_event_ok(2,UICS_OP,data,UIREP_REF+6+9+1,&why) && !strcmp(why,"ui_compslot"));
            data[UIREP_REF+6+9]=UICS_TYPE_MAX+1;why="-";assert(!uics_event_ok(2,UICS_OP,data,n,&why) && !strcmp(why,"ui_compslot"));
        }
        /* the export's claim: not armed or another entry is not this module's; outside a capture refused */
        uics_armed=0;uics_hack_index=11;assert(!uics_hack_decide(11,frame,&ret) && !ret);
        uics_armed=1;assert(!uics_hack_decide(10,frame,&ret));
        pstk_capturing=0;ret=7;(void)uics_hack_decide(11,frame,&ret);assert(!ret && !uics_hack_captured);
        InterlockedExchange64(&uics_hack_refused,refused);
        uics_ishack_test=NULL;pfslot_armed=farmed;pfslots[2].walking=fwalking;pfslots[3].walking=fwalking3;pstk_capturing=capturing;pstk_capture_slot=slot;uics_armed=armed;uics_hack_index=was;
    }
    test_ui_compslot_goto();
    test_ui_compslot_scan();
    test_ui_compslot_workbench();
    test_ui_compslot_crate();
    test_ui_compslot_parts();
    {char out[512];assert(uics_status(out,sizeof(out)) && strstr(out," goto=") && strstr(out," compslot=") && strstr(out," last=") && strstr(out," seat=") && strstr(out," instant=") && strstr(out," terminal=") && strstr(out," hack=") && strstr(out," bombs="));}
    uics_perform_test[0]=uics_perform_test[1]=NULL;uics_export_test=NULL;uics_seen=uics_expected=0;uics_ran=0;
    InterlockedExchange64(&uics_passed,passed);pnat_base=saved_base;
    puts("ui compslot: the action's class from a single and a multi container, peek and apply through the perform hooks, the event's shape, the click and the own seat of slots 2..N, a control panel's question and hack event PASS");
}
