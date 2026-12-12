/* A conversation's owner slot (lockstep_conversation_owner.h) on stand-ins: taking (idle and free only), who may answer,
 * the release (idle again after it left idle, or the grace when the start never took), the dispatch wrapper (no owner
 * and slot 1: X4's own; an owner inside its own scope: the generation opened and closed; an owner without a scope to
 * enter: X4's own, counted), the four vtable slots swapped on a private region and put back, the join state. On the
 * pinned image: the four vtables' type and dispatch entries. */
static int tcvo_state_value=1,tcvo_current_value;
static int tcvo_state(int *state,int *current) {*state=tcvo_state_value;*current=tcvo_current_value;return 1;}
static unsigned tcvo_calls,tcvo_generating_seen,tcvo_scope_seen;
static uint64_t tcvo_original(void *e,void *l,void *s,double t) {
    (void)e;(void)l;(void)s;++tcvo_calls;tcvo_generating_seen=mpp_generating;tcvo_scope_seen=pstk_scope_slot;return (uint64_t)t+7u;
}
static unsigned tcvo_dialogs;static double tcvo_dialog_time;
/* MD's start action on stand-ins: a manager whose request list end moves when the action queues one */
static unsigned char tcvo_manager_bytes[0x200];static int tcvo_queue;
static void *tcvo_manager(void) {return tcvo_manager_bytes;}
static uint64_t tcvo_execute(void *a,void *st,void *f) {
    (void)a;(void)st;(void)f;
    if(tcvo_queue) {uintptr_t end;memcpy(&end,tcvo_manager_bytes+CVO_START_QUEUE+8u,8);end+=0x40;memcpy(tcvo_manager_bytes+CVO_START_QUEUE+8u,&end,8);}
    return 99;
}
static void tcvo_dialog(void *l,void *s,double t) {(void)l;(void)s;++tcvo_dialogs;tcvo_dialog_time=t;}
static void test_conversation_owner(void) {
    const int armed=cvo_armed,installed=cvo_installed,mpp=mpp_armed;const unsigned owner=cvo_owner,scope=pstk_scope_slot,generating=mpp_generating;
    int (*const state)(int *,int *)=cvo_state;cvo_dispatch_fn originals[CVO_EVENTS];memcpy(originals,cvo_original,sizeof(originals));
    cvo_state=tcvo_state;cvo_owner=0;cvo_owner_left_idle=0;cvo_installed=0;
    cvo_taken=cvo_busy=cvo_released=cvo_expired=cvo_dispatches=cvo_scoped=cvo_inside=cvo_unscoped=cvo_leave_failed=cvo_refused=0;
    /* not armed: slot 1 alone may, nothing is taken */
    cvo_armed=0;assert(cvo_may(1) && !cvo_may(2) && !cvo_take(2,10) && !cvo_frame(10) && !cvo_refused);
    cvo_armed=1;tcvo_state_value=1;tcvo_current_value=0;
    /* nobody owns it: slot 1 as before, the others not */
    assert(cvo_may(1) && !cvo_may(2) && cvo_refused==1);
    /* a take: idle and free only */
    assert(!cvo_take(0,100) && !cvo_take(PILOT_SLOTS+1,100));
    assert(cvo_take(2,100) && cvo_owner==2 && cvo_taken==1 && cvo_may(2) && !cvo_may(1) && !cvo_may(3));
    assert(!cvo_take(3,101) && cvo_busy==1);                                           /* somebody owns it */
    /* its own again while nothing started (header, again): taken from that tick, not busy */
    {const LONG64 again=cvo_again;assert(cvo_take(2,101) && cvo_owner==2 && cvo_owner_tick==101 && cvo_busy==1 && cvo_again==again+1 && cvo_taken==1);}
    assert(!cvo_take(3,101) && cvo_busy==2);
    /* the start takes: the manager leaves idle, the owner stays; idle again: released */
    assert(cvo_frame(101)==2);tcvo_state_value=4;tcvo_current_value=1;
    assert(cvo_frame(102)==2 && cvo_owner_left_idle && cvo_frame(500)==2);              /* a long conversation stays its owner's */
    tcvo_state_value=1;tcvo_current_value=0;assert(cvo_frame(501)==0 && !cvo_owner && cvo_released==1);
    /* a conversation of nobody's (MD started it): no take while the manager is busy */
    tcvo_state_value=5;tcvo_current_value=1;assert(!cvo_take(2,600) && cvo_busy==3 && cvo_may(1) && !cvo_may(2));
    tcvo_state_value=1;tcvo_current_value=1;assert(!cvo_take(2,601));                    /* state idle but a conversation held */
    tcvo_current_value=0;
    /* a start that never took: the grace */
    assert(cvo_take(3,700) && cvo_frame(700+CVO_GRACE)==3 && cvo_frame(701+CVO_GRACE)==0 && cvo_expired==1);
    /* an answer (header, answer): its short hold; the owner's own answer again renews it; nobody else's in that time */
    {   const LONG64 expired=cvo_expired;
        assert(cvo_take_for(2,800,CVO_ANSWER_GRACE) && cvo_owner_grace==CVO_ANSWER_GRACE && cvo_frame(800+CVO_ANSWER_GRACE)==2);
        assert(!cvo_take(3,800+CVO_ANSWER_GRACE) && cvo_take_for(2,810,CVO_ANSWER_GRACE) && cvo_frame(810+CVO_ANSWER_GRACE)==2);
        assert(cvo_frame(811+CVO_ANSWER_GRACE)==0 && cvo_expired==expired+1);
        /* an answer whose conversation starts: kept until the manager is idle again, as a start */
        assert(cvo_take_for(3,850,CVO_ANSWER_GRACE));tcvo_state_value=4;tcvo_current_value=1;
        assert(cvo_frame(851)==3 && cvo_frame(851+3*CVO_ANSWER_GRACE)==3);
        tcvo_state_value=1;tcvo_current_value=0;assert(cvo_frame(852+3*CVO_ANSWER_GRACE)==0 && cvo_expired==expired+1);
        /* a start after an answer: the start's hold again */
        assert(cvo_take_for(2,860,CVO_ANSWER_GRACE) && cvo_take(2,861) && cvo_owner_grace==CVO_GRACE && cvo_frame(861+CVO_ANSWER_GRACE+1)==2);
        cvo_owner=0;
    }
    assert(cvo_take(1,900) && cvo_may(1) && !cvo_may(2));                                /* slot 1 takes too */
    /* the join state */
    {char text[64];int n=cvo_join_state(text,sizeof(text));assert(n>0 && !strcmp(text,"v3|1:900:0:0:0:150"));
     cvo_owner_grace=CVO_ANSWER_GRACE;assert(cvo_join_restore("v3|2:5:0:0:0:30",15) && cvo_owner==2 && cvo_owner_grace==CVO_ANSWER_GRACE);
     assert(!cvo_join_restore("v3|2:5:0:0:0:31",15) && cvo_join_restore("v2|2:5:0:0:0",12) && cvo_owner_grace==CVO_GRACE);
     cvo_owner=0;assert(cvo_join_restore(text,(size_t)n) && cvo_owner==1 && cvo_owner_tick==900 && !cvo_owner_left_idle);
     assert(cvo_join_restore("v1|2:1234:1",11) && cvo_owner==2 && cvo_owner_tick==1234 && cvo_owner_left_idle==1);
     assert(!cvo_join_restore("v2|2:1:1",8) && !cvo_join_restore("v1|9:1:0",8) && !cvo_join_restore("v1|2:1:2",8) && !cvo_join_restore("v1|2:1:0x",9) &&
            !cvo_join_restore("v1|",3) && cvo_owner==2);
     assert(cvo_join_restore("v1|0:0:0",8) && !cvo_owner);}
    /* the dispatch */
    for(unsigned i=0;i<CVO_EVENTS;i++) cvo_original[i]=tcvo_original;
    tcvo_calls=0;pstk_scope_slot=0;mpp_generating=0;mpp_armed=1;
    assert(cvo_wrappers[0]((void*)1,(void*)2,(void*)3,5.0)==12 && tcvo_calls==1 && !tcvo_generating_seen && !cvo_scoped && !cvo_inside && !cvo_unscoped);   /* nobody's */
    cvo_owner=1;assert(cvo_wrappers[1]((void*)1,(void*)2,(void*)3,6.0)==13 && tcvo_calls==2 && !tcvo_generating_seen && !cvo_unscoped);                     /* slot 1's */
    cvo_owner=2;pstk_scope_slot=2;                                                       /* slot 2's, inside its scope: the generation, opened and closed */
    assert(cvo_wrappers[2]((void*)1,(void*)2,(void*)3,7.0)==14 && tcvo_calls==3 && tcvo_generating_seen==2 && tcvo_scope_seen==2 && cvo_inside==1 && !mpp_generating);
    mpp_generating=2;assert(cvo_wrappers[3]((void*)1,(void*)2,(void*)3,8.0)==15 && tcvo_generating_seen==2 && mpp_generating==2 && cvo_inside==2);   /* open already: left open */
    mpp_generating=0;pstk_scope_slot=3;                                                  /* inside another slot's scope: as it is */
    assert(cvo_wrappers[0]((void*)1,(void*)2,(void*)3,9.0)==16 && !tcvo_generating_seen && tcvo_scope_seen==3 && cvo_unscoped==1);
    {unsigned char *const player=pslots[2].player;pslots[2].player=NULL;pstk_scope_slot=0;    /* no scope to enter (no live slot here): X4's own, counted */
     assert(cvo_wrappers[1]((void*)1,(void*)2,(void*)3,10.0)==17 && tcvo_calls==6 && cvo_unscoped==2 && !cvo_scoped && !pstk_scope_slot);
     pslots[2].player=player;}
    assert(cvo_dispatches==6 && !cvo_leave_failed);
    /* md (header): a started event inside slot k's own frame takes the conversation for k when nobody owns it (hyperion-4:
     * the Hyperion's chapter 2 conversation); no frame, slot 1's frame, another event or an owner already: as before */
    {   const unsigned depth=mpp_depth,depth1=mpp_depth1;const LONG64 md=cvo_md_taken;const uint64_t issued=stats.issued;
        stats.issued=4242;cvo_owner=0;pstk_scope_slot=0;mpp_depth=0;mpp_depth1=0;
        assert(cvo_wrappers[0]((void*)1,(void*)2,(void*)3,1.0)==8 && !cvo_owner && cvo_md_taken==md);           /* no frame */
        mpp_depth1=1;assert(cvo_wrappers[0]((void*)1,(void*)2,(void*)3,1.0)==8 && !cvo_owner && cvo_md_taken==md);   /* slot 1's */
        mpp_depth1=0;pstk_scope_slot=2;mpp_depth=1;
        assert(cvo_wrappers[1]((void*)1,(void*)2,(void*)3,1.0)==8 && !cvo_owner && cvo_md_taken==md);           /* not a start */
        assert(cvo_wrappers[0]((void*)1,(void*)2,(void*)3,1.0)==8 && cvo_owner==2 && cvo_owner_tick==4242 && cvo_md_taken==md+1);
        assert(cvo_owner_grace==CVO_GRACE && !cvo_owner_left_idle && cvo_may(2) && !cvo_may(1) && tcvo_scope_seen==2 && !mpp_generating);
        cvo_owner=0;pstk_scope_slot=8;mpp_depth=1;
        assert(cvo_wrappers[0]((void*)1,(void*)2,(void*)3,1.0)==8 && cvo_owner==8 && cvo_md_taken==md+2);       /* slot 8 */
        cvo_owner=3;pstk_scope_slot=2;
        assert(cvo_wrappers[0]((void*)1,(void*)2,(void*)3,1.0)==8 && cvo_owner==3 && cvo_md_taken==md+2);       /* owned: kept */
        {char text[768];assert(cvo_status(text,sizeof(text))>0 && strstr(text," md="));}
        cvo_armed=0;cvo_owner=0;assert(cvo_wrappers[0]((void*)1,(void*)2,(void*)3,1.0)==8 && !cvo_owner);cvo_armed=1;   /* not armed */
        /* queued (header, md): X4's action queues the request inside slot k's frame, the manager's Move starts it later
         * in no frame: the next started event takes it for k; a request of no frame or slot 1's clears the mark; a mark
         * older than CVO_MD_PENDING ticks or an owner already: as before */
        {   cvo_execute_fn original=cvo_start_original;void *(*manager)(void)=cvo_manager;const LONG64 queued=cvo_md_queued;
            cvo_start_original=tcvo_execute;cvo_manager=tcvo_manager;memset(tcvo_manager_bytes,0,sizeof(tcvo_manager_bytes));cvo_md_pending=0;
            pstk_scope_slot=2;mpp_depth=1;tcvo_queue=0;
            assert(cvo_start_execute(NULL,NULL,NULL)==99 && !cvo_md_pending && cvo_md_queued==queued);   /* nothing queued */
            tcvo_queue=1;assert(cvo_start_execute(NULL,NULL,NULL)==99 && cvo_md_pending==2 && cvo_md_pending_tick==4242 && cvo_md_queued==queued+1);
            pstk_scope_slot=0;mpp_depth=0;cvo_owner=0;stats.issued=4242+CVO_MD_PENDING;
            assert(cvo_wrappers[1]((void*)1,(void*)2,(void*)3,1.0)==8 && !cvo_owner && cvo_md_pending==2);   /* not a start */
            assert(cvo_wrappers[0]((void*)1,(void*)2,(void*)3,1.0)==8 && cvo_owner==2 && !cvo_md_pending && cvo_md_taken==md+3);
            assert(cvo_may(2) && !cvo_may(1));
            cvo_owner=0;assert(cvo_wrappers[0]((void*)1,(void*)2,(void*)3,1.0)==8 && !cvo_owner);       /* used once */
            stats.issued=5000;pstk_scope_slot=3;mpp_depth=1;assert(cvo_start_execute(NULL,NULL,NULL)==99 && cvo_md_pending==3);
            pstk_scope_slot=0;mpp_depth=0;mpp_depth1=1;assert(cvo_start_execute(NULL,NULL,NULL)==99 && !cvo_md_pending);   /* slot 1's: clears */
            mpp_depth1=0;assert(cvo_wrappers[0]((void*)1,(void*)2,(void*)3,1.0)==8 && !cvo_owner);
            pstk_scope_slot=3;mpp_depth=1;assert(cvo_start_execute(NULL,NULL,NULL)==99 && cvo_md_pending==3);
            pstk_scope_slot=0;mpp_depth=0;assert(cvo_start_execute(NULL,NULL,NULL)==99 && !cvo_md_pending);   /* no frame: clears */
            pstk_scope_slot=3;mpp_depth=1;assert(cvo_start_execute(NULL,NULL,NULL)==99 && cvo_md_pending==3);
            pstk_scope_slot=0;mpp_depth=0;stats.issued=5000+CVO_MD_PENDING+1;
            assert(cvo_wrappers[0]((void*)1,(void*)2,(void*)3,1.0)==8 && !cvo_owner);                  /* too old */
            stats.issued=5001;cvo_owner=4;assert(cvo_wrappers[0]((void*)1,(void*)2,(void*)3,1.0)==8 && cvo_owner==4);   /* owned: kept */
            cvo_owner=0;cvo_armed=0;pstk_scope_slot=2;mpp_depth=1;cvo_md_pending=0;
            assert(cvo_start_execute(NULL,NULL,NULL)==99 && !cvo_md_pending);cvo_armed=1;                  /* not armed: X4's alone */
            cvo_manager=NULL;assert(cvo_start_execute(NULL,NULL,NULL)==99 && !cvo_md_pending);             /* no manager */
            {char text[768],want[64];snprintf(want,sizeof(want)," md=%lld/%lld",(long long)(md+3),(long long)(queued+4));
             cvo_start_installed=1;assert(cvo_status(text,sizeof(text))>0 && strstr(text,want));
             cvo_start_installed=0;assert(cvo_status(text,sizeof(text))>0 && strstr(text,"/-"));}
            cvo_start_original=original;cvo_manager=manager;cvo_md_pending=0;tcvo_queue=0;
        }
        cvo_owner=0;pstk_scope_slot=0;mpp_depth=depth;mpp_depth1=depth1;stats.issued=issued;cvo_dispatches=6;cvo_inside=2;cvo_unscoped=2;cvo_scoped=0;
    }
    /* the four slots on a private region */
    {   static unsigned char *region;if(!region) region=VirtualAlloc(NULL,0x2c10000,MEM_RESERVE|MEM_COMMIT,PAGE_READWRITE);
        assert(region);
        for(unsigned i=0;i<CVO_EVENTS;i++) {
            uintptr_t slots[3]={0,(uintptr_t)region+cvo_events[i].type,(uintptr_t)region+cvo_events[i].dispatch};memcpy(region+cvo_events[i].vtable,slots,sizeof(slots));
        }
        assert(cvo_pins(region,(uintptr_t)region) && !cvo_intact_at(region));
        cvo_installed=0;assert(cvo_install_at(region) && cvo_installed && cvo_intact_at(region));
        for(unsigned i=0;i<CVO_EVENTS;i++) assert(*cvo_slot(region,i)==(void*)cvo_wrappers[i] && (uintptr_t)cvo_original[i]==(uintptr_t)region+cvo_events[i].dispatch);
        {void **slot=cvo_slot(region,2);void *keep=*slot;*slot=(void*)tcvo_original;assert(!cvo_intact_at(region));*slot=keep;}
        cvo_owner=2;cvo_restore_at(region);assert(!cvo_installed && !cvo_owner && cvo_pins(region,(uintptr_t)region));
        {uintptr_t bad=1;memcpy(region+cvo_events[3].vtable+8,&bad,8);assert(!cvo_pins(region,(uintptr_t)region));}
        /* MD's start action slot: pinned, swapped, intact, put back */
        {   uintptr_t fn=(uintptr_t)region+CVO_START_FN;memcpy(region+CVO_START_VTABLE+8u*CVO_START_SLOT,&fn,8);
            cvo_execute_fn original=cvo_start_original;
            assert(cvo_start_pins(region,(uintptr_t)region) && !cvo_start_installed && cvo_start_intact_at(region));
            assert(cvo_start_install_at(region) && cvo_start_installed && *cvo_start_slot(region)==(void*)cvo_start_execute && cvo_start_intact_at(region));
            assert((uintptr_t)cvo_start_original==fn && !cvo_start_pins(region,(uintptr_t)region));
            {void **slot=cvo_start_slot(region);void *keep=*slot;*slot=(void*)tcvo_execute;assert(!cvo_start_intact_at(region));*slot=keep;}
            cvo_md_pending=2;cvo_start_restore_at(region);
            assert(!cvo_start_installed && !cvo_md_pending && cvo_start_pins(region,(uintptr_t)region));
            fn+=8;memcpy(region+CVO_START_VTABLE+8u*CVO_START_SLOT,&fn,8);assert(!cvo_start_pins(region,(uintptr_t)region));
            cvo_start_original=original;}
    }
    {char text[768];cvo_owner=2;cvo_owner_tick=77;assert(cvo_status(text,sizeof(text))>0 && strstr(text,"armed=1") && strstr(text,"owner=2 since=77") && strstr(text,"dispatches=6"));}
    /* ends (native_gate_conversation_ends): X4 delivers the finished event as a due event, after the frame's release;
     * in the CVO_ENDED ticks after it that event is the ended owner's (here inside slot 3's scope: its generation), before
     * a new owner's; another event, a later tick and the switch off as before; the join state carries it */
    {   const uint64_t issued=stats.issued;
        for(unsigned i=0;i<CVO_EVENTS;i++) cvo_original[i]=tcvo_original;   /* the region's install above left its fake slots */
        cvo_owner=0;cvo_owner_left_idle=0;cvo_ends_on=0;cvo_ended=0;cvo_ended_dispatches=0;tcvo_state_value=1;tcvo_current_value=0;
        assert(cvo_take(2,1000));tcvo_state_value=4;tcvo_current_value=1;assert(cvo_frame(1001)==2);
        tcvo_state_value=1;tcvo_current_value=0;assert(cvo_frame(1050)==0 && !cvo_ended);                  /* off: nothing kept */
        assert(cvo_ends_arm() && cvo_ends_on);
        assert(cvo_take(3,1100));tcvo_state_value=4;tcvo_current_value=1;assert(cvo_frame(1101)==3 && !cvo_ended);
        tcvo_state_value=1;tcvo_current_value=0;assert(cvo_frame(1150)==0 && cvo_ended==3 && cvo_ended_tick==1150);
        mpp_generating=0;pstk_scope_slot=3;stats.issued=1151;
        assert(cvo_wrappers[CVO_FINISHED]((void*)1,(void*)2,(void*)3,8.0)==15 && tcvo_generating_seen==3 && cvo_ended_dispatches==1 && !mpp_generating);
        assert(cvo_wrappers[1]((void*)1,(void*)2,(void*)3,8.0)==15 && !tcvo_generating_seen && cvo_ended_dispatches==1);   /* next_section: nobody's */
        cvo_owner=2;                                                                         /* a new owner already: still the ended one's */
        assert(cvo_wrappers[CVO_FINISHED]((void*)1,(void*)2,(void*)3,8.0)==15 && tcvo_generating_seen==3 && cvo_ended_dispatches==2);
        cvo_owner=0;stats.issued=1150+CVO_ENDED+1;                                           /* too late: X4's own */
        assert(cvo_wrappers[CVO_FINISHED]((void*)1,(void*)2,(void*)3,8.0)==15 && !tcvo_generating_seen && cvo_ended_dispatches==2);
        cvo_ends_on=0;stats.issued=1151;
        assert(cvo_wrappers[CVO_FINISHED]((void*)1,(void*)2,(void*)3,8.0)==15 && !tcvo_generating_seen && cvo_ended_dispatches==2);
        cvo_ends_on=1;pstk_scope_slot=0;
        {char text[64];int n=cvo_join_state(text,sizeof(text));assert(n>0 && !strcmp(text,"v3|0:1100:0:3:1150:150"));
         cvo_ended=0;cvo_ended_tick=0;assert(cvo_join_restore(text,(size_t)n) && cvo_ended==3 && cvo_ended_tick==1150 && !cvo_owner);
         assert(!cvo_join_restore("v2|0:0:0:9:1",12) && !cvo_join_restore("v2|0:0:0:1",10) && !cvo_join_restore("v2|0:0:0:1:5x",13) && cvo_ended==3);
         {char st[768];assert(cvo_status(st,sizeof(st))>0 && strstr(st," ends=1/3/1150/2"));}
         assert(cvo_join_restore("v1|0:0:0",8) && !cvo_ended && !cvo_ended_tick);}
        cvo_ends_on=0;cvo_ended=0;cvo_ended_dispatches=0;stats.issued=issued;tcvo_state_value=1;tcvo_current_value=0;}
    /* the event check the capture (gate.ui_missions_push) and the apply ask: slot 2's start passes with owners armed, not
     * without (the first live run, crew --conversations of 19 Nov, was refused at the push: it asked for slot 1 alone);
     * the answer to a ship's question too, with owners (it takes the conversation that follows for its slot), not without */
    {const unsigned families=uirep_families;const char *why="-";uirep_families|=UIREP_FAMILY_CONVERSATION;
     const unsigned char start[2]={UIMIS_C_START,0},answer[11]={UIMIS_C_ANSWER,1,3,0,0,0,0,0,0,0xf0,0x3f};
     cvo_armed=1;assert(uimis_event_ok(2,UIMIS_OP_CONVERSATION,start,2,&why) && uimis_event_ok(1,UIMIS_OP_CONVERSATION,answer,11,&why));
     assert(uimis_event_ok(2,UIMIS_OP_CONVERSATION,answer,11,&why));
     cvo_armed=0;assert(!uimis_event_ok(2,UIMIS_OP_CONVERSATION,start,2,&why) && uimis_event_ok(1,UIMIS_OP_CONVERSATION,start,2,&why));
     assert(!uimis_event_ok(2,UIMIS_OP_CONVERSATION,answer,11,&why) && uimis_event_ok(1,UIMIS_OP_CONVERSATION,answer,11,&why));
     uirep_families=families;}
    /* the owner's screen: the dialog and the conversation branch's menu are held back on a client of another slot */
    {const unsigned own=stats.slot;cvo_dialog_fn dialog=cvo_dialog_original;
     cvo_dialog_original=tcvo_dialog;tcvo_dialogs=0;cvo_dialogs_shown=cvo_dialogs_hidden=0;cvo_armed=1;
     stats.slot=1;cvo_owner=0;assert(!cvo_foreign());cvo_dialog_start(NULL,NULL,1.5);assert(tcvo_dialogs==1 && tcvo_dialog_time==1.5);   /* nobody's: shown */
     cvo_owner=1;assert(!cvo_foreign());cvo_dialog_start(NULL,NULL,2.0);assert(tcvo_dialogs==2);                                        /* its own */
     cvo_owner=2;assert(cvo_foreign());cvo_dialog_start(NULL,NULL,3.0);assert(tcvo_dialogs==2 && cvo_dialogs_hidden==1 && cvo_dialogs_shown==2);
     assert(cvo_menu_hide((uintptr_t)X4P(CVO_MENU_RET)) && !cvo_menu_hide((uintptr_t)X4P(CVO_MENU_RET)+1) && !cvo_menu_hide((uintptr_t)X4P(0xbf4600u)));
     stats.slot=2;assert(!cvo_foreign() && !cvo_menu_hide((uintptr_t)X4P(CVO_MENU_RET)));cvo_dialog_start(NULL,NULL,4.0);assert(tcvo_dialogs==3);
     cvo_armed=0;stats.slot=1;assert(!cvo_foreign() && !cvo_menu_hide((uintptr_t)X4P(CVO_MENU_RET)));                                    /* not armed: as X4 */
     stats.slot=own;cvo_dialog_original=dialog;cvo_owner=0;cvo_dialogs_shown=cvo_dialogs_hidden=0;}
    /* the screen pins on a private region: the call site, the holder's reference, the dialog listener's slot */
    {static unsigned char *region;if(!region) region=VirtualAlloc(NULL,0x3900000,MEM_RESERVE|MEM_COMMIT,PAGE_READWRITE);
     assert(region);memset(region+0xbf4540u,0xcc,0x40);
     const unsigned char mov[3]={0x48,0x8b,0x0d},call[6]={0xff,0x90,0xd8,0x01,0x00,0x00};int32_t rel=(int32_t)(CVO_MENU_HOLDER-0xbf4556u);
     memcpy(region+0xbf454fu,mov,3);memcpy(region+0xbf4552u,&rel,4);memcpy(region+CVO_MENU_CALL,call,6);
     uintptr_t fn=(uintptr_t)region+CVO_DIALOG_FN;memcpy(region+CVO_DIALOG_VTABLE+8u*CVO_DIALOG_SLOT,&fn,8);
     assert(cvo_screen_pins(region,(uintptr_t)region));
     region[CVO_MENU_CALL+2]^=1;assert(!cvo_screen_pins(region,(uintptr_t)region));region[CVO_MENU_CALL+2]^=1;
     rel+=8;memcpy(region+0xbf4552u,&rel,4);assert(!cvo_screen_pins(region,(uintptr_t)region));rel-=8;memcpy(region+0xbf4552u,&rel,4);
     fn+=16;memcpy(region+CVO_DIALOG_VTABLE+8u*CVO_DIALOG_SLOT,&fn,8);assert(!cvo_screen_pins(region,(uintptr_t)region));
     fn-=16;memcpy(region+CVO_DIALOG_VTABLE+8u*CVO_DIALOG_SLOT,&fn,8);assert(cvo_screen_pins(region,(uintptr_t)region));}
    cvo_armed=armed;cvo_installed=installed;cvo_owner=owner;cvo_owner_left_idle=0;cvo_state=state;memcpy(cvo_original,originals,sizeof(originals));
    pstk_scope_slot=scope;mpp_generating=generating;mpp_armed=mpp;
    cvo_taken=cvo_busy=cvo_released=cvo_expired=cvo_dispatches=cvo_scoped=cvo_inside=cvo_unscoped=cvo_leave_failed=cvo_refused=0;
    printf("conversation owner: take, may, release, grace, join state, the dispatch (nobody, slot 1, inside, another scope, no scope), the four slots PASS\n");
}
static void test_conversation_owner_native_image(const char *path) {
    unsigned char *mapped=test_pmath_map(path);
    assert(cvo_pins(mapped,(uintptr_t)mapped));
    {unsigned char copy[8];memcpy(copy,X4B(mapped,cvo_events[0].vtable)+16,8);X4B(mapped,cvo_events[0].vtable)[16]^=1;assert(!cvo_pins(mapped,(uintptr_t)mapped));
     memcpy(X4B(mapped,cvo_events[0].vtable)+16,copy,8);}
    assert(cvo_pins(mapped,(uintptr_t)mapped));
    assert(cvo_screen_pins(mapped,(uintptr_t)mapped));   /* the conversation branch's menu call, the holder, the dialog listener's slot */
    {unsigned char keep=X4B(mapped,CVO_MENU_CALL)[2];X4B(mapped,CVO_MENU_CALL)[2]^=1;assert(!cvo_screen_pins(mapped,(uintptr_t)mapped));X4B(mapped,CVO_MENU_CALL)[2]=keep;}
    assert(cvo_start_pins(mapped,(uintptr_t)mapped));   /* MD's start_conversation action: Execute in its vtable's slot 3 */
    VirtualFree(mapped,0,MEM_RELEASE);
    printf("pinned native image conversation owner verified (the four conversation events' vtables: type and dispatch; the owner's screen: the dialog listener's slot, the menu call; MD's start action)\n");
}

/* lockstep_conversation_cancel.h: a menu open's cancel of the conversation of now, decided from its owner and this
 * client's slot; any other caller is X4's own. */
static unsigned test_cvc_calls;static void *test_cvc_manager;
static unsigned char test_cvc_original(void *manager,unsigned char force) {assert(!force);test_cvc_manager=manager;++test_cvc_calls;return 1;}
static void test_conversation_cancel(void) {
    const uint32_t active_was=stats.active,slot_was=stats.slot;const DWORD ui_was=ui_thread;
    const int armed_was=cvo_armed;const unsigned owner_was=cvo_owner;unsigned char manager[0x200]={0};
    stats.active=1;ui_thread=GetCurrentThreadId();cvo_armed=1;cvc_original_test=test_cvc_original;cvc_kept=cvc_refused=cvc_passed=0;
    /* player 1 talks; player 2's client opens the map (Lua OpenMenu) or a menu by name: the menu opens, nothing cancelled */
    cvo_owner=1;stats.slot=2;
    for(unsigned i=0;i<CVC_SITES;i++) assert(cvc_rule(cvc_sites[i])==1 && cvc_dispatch(cvc_sites[i],manager,0)==1);
    assert(cvc_kept==CVC_SITES && !test_cvc_calls);
    /* ...player 1's own client without the conversation family's capture: refused, nothing cancelled, the menu not opened */
    stats.slot=1;assert(cvc_dispatch(0x2d4863u,manager,0)==0 && cvc_refused==1 && !test_cvc_calls && !cvc_sent);
    /* the interact menu (its key or a click) on player 1's own client: the same (10 Dec: it ended the conversation there
     * alone); on player 2's: kept */
    assert(cvc_dispatch(0xaf3f3du,manager,0)==0 && cvc_refused==2 && !test_cvc_calls);
    stats.slot=2;assert(cvc_rule(0xaf3f3du)==1);stats.slot=1;
    assert(cvc_rule(0x35d705u)==0 && cvc_rule(0x362c90u)==0);   /* the transporter terminal, the hack's question: the owner's */
    stats.slot=2;assert(cvc_rule(0x35d705u)==1 && cvc_rule(0x362c90u)==1);stats.slot=1;
    assert(cvc_rule(0x35d700u)==-1 && cvc_rule(0x362c8bu)==-1);  /* the call itself is no return address */
    /* ...with the capture live (a session): the owner's menu opens at once (answered 1), nothing cancelled here, and the
     * cancel is the owner's CancelConversation event for every client: op 0x49, the global's number, no arguments */
    {   const int rep_was=uirep_armed,capturing_was=pstk_capturing,mis_was=uimis_armed;const unsigned families_was=uirep_families,capture_was=pstk_capture_slot;
        const uint64_t start_was=pstk_capture_start,stop_was=pilot_stop,issued_was=stats.issued;
        const unsigned head_was=uirep_queue_head,count_was=uirep_queue_count;const LONG64 conv_was=uimis_conv_captured[UIMIS_C_CANCEL];
        uirep_queue_head=uirep_queue_count=0;uirep_armed=1;pstk_capturing=1;pstk_capture_start=10;pilot_stop=1000;stats.issued=100;pstk_capture_slot=1;
        uirep_families=UIREP_FAMILY_CONVERSATION;uimis_armed=0;
        assert(cvc_dispatch(0xaf3f3du,manager,0)==0 && cvc_refused==3 && !uirep_queue_count);   /* the family not armed: refused */
        uimis_armed=1;
        assert(cvc_dispatch(0xaf3f3du,manager,0)==1 && cvc_sent==1 && cvc_refused==3 && !test_cvc_calls && uirep_queue_count==1);
        {unsigned char op=0,data[UIREP_EVENT_MAX];assert(test_uimis_queued(0,&op,data)==2 && op==UIMIS_OP_CONVERSATION && data[0]==UIMIS_C_CANCEL && !data[1]);}
        assert(uimis_conv_captured[UIMIS_C_CANCEL]==conv_was+1);
        assert(cvc_dispatch(0x2d4863u,manager,0)==1 && cvc_sent==2 && uirep_queue_count==2);   /* the map / Escape the same */
        stats.issued=2000;assert(cvc_dispatch(0x2d4863u,manager,0)==0 && cvc_refused==4 && uirep_queue_count==2);   /* the capture over */
        uirep_families=families_was;uimis_armed=mis_was;uirep_armed=rep_was;pstk_capturing=capturing_was;pstk_capture_slot=capture_was;
        pstk_capture_start=start_was;pilot_stop=stop_was;stats.issued=issued_was;uirep_queue_head=head_was;uirep_queue_count=count_was;
        uimis_conv_captured[UIMIS_C_CANCEL]=conv_was;uimis_row_head=uimis_row_tail=0;cvc_refused=2;cvc_sent=0;}
    /* nobody's conversation (MD's): slot 1's */
    cvo_owner=0;assert(cvc_rule(0x8c8593u)==0);stats.slot=3;assert(cvc_rule(0x8c8593u)==1);
    cvo_owner=3;assert(cvc_rule(0x8c86eeu)==0);   /* slot 3's own */
    /* any other caller, another thread, a stopped session: X4's own cancel */
    assert(cvc_dispatch(0xbf45a1u,manager,0)==1 && test_cvc_calls==1 && test_cvc_manager==manager && cvc_passed==1);   /* MD open_menu */
    assert(cvc_rule(0x2d4864u)==-1 && cvc_rule(0x2d4862u)==-1);
    ui_thread=GetCurrentThreadId()+1;assert(cvc_rule(0x2d4863u)==-1);ui_thread=GetCurrentThreadId();
    stats.active=0;assert(cvc_rule(0x2d4863u)==-1);stats.active=1;
    /* the synthetic image: no pins, nothing installed, the status says so */
    assert(!cvc_installed && !cvc_install() && !strcmp(cvc_why,"pins") && cvc_intact());
    {char text[768];assert(cvo_status(text,sizeof(text))>0 && strstr(text," cancel=0/8/2/1/0:pins"));}
    cvc_original_test=NULL;cvc_kept=cvc_refused=cvc_passed=cvc_sent=0;test_cvc_calls=0;cvc_why="off";
    stats.active=active_was;stats.slot=slot_was;ui_thread=ui_was;cvo_armed=armed_was;cvo_owner=owner_was;
    printf("conversation cancel: another player's menu keeps the conversation, the owner's own sent to every client (refused unsent), X4's other callers "
           "pass PASS\n");
}
/* The real image: the entry's pin, each site a call of the entry; installed on the mapped image, the entry runs through
 * the trampoline (a manager that is not idle, no force, nothing to end: X4 answers 0 at once) and is restored. */
static void test_conversation_cancel_native_image(const char *path) {
    unsigned char *const prior=image;const uint32_t active_was=stats.active;
    image=test_pmath_map(path);
    assert(cvc_pins());
    for(unsigned i=0;i<CVC_SITES;i++) {X4P(cvc_sites[i]-5u)[0]^=1;assert(!cvc_pins());X4P(cvc_sites[i]-5u)[0]^=1;}
    assert(cvc_pins() && cvc_install() && cvc_installed && cvc_intact() && X4P(CVC_ENTRY)[0]==0xe9);
    {   static unsigned char manager[0x200];int state=4;memcpy(manager+0x1a0,&state,4);manager[0x1a7]=0;
        stats.active=0;cvc_passed=0;
        assert(((cvc_fn)(void *)X4P(CVC_ENTRY))(manager,0)==0 && cvc_passed==1);   /* stub, our rule (not a site), trampoline, X4 */
        stats.active=active_was;}
    X4P(CVC_ENTRY+1)[0]^=1;assert(!cvc_intact());X4P(CVC_ENTRY+1)[0]^=1;
    cvc_restore();assert(!cvc_installed && !memcmp(X4P(CVC_ENTRY),cvc_head,CVC_HEAD) && cvc_pins());
    cvc_passed=0;cvc_why="off";VirtualFree(image,0,MEM_RELEASE);image=prior;
    printf("pinned native image conversation cancel verified (the entry, eight menu-open sites; hooked, run through the trampoline, restored)\n");
}
