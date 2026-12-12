/* Component slot player actions (the interact menu's PerformCompSlotPlayerAction), captured and replayed.
 * Part of native_gate_ui_replay with native_gate_ui_compslot (a session default since the seat click and the transporter
 * terminal ran live with real clicks, 12 Nov; stop reason 164 through the replay). Package 1 "suit and seat"; the class
 * table is shared with package 3 (on-foot clicks).
 *
 * What X4 does [F, pinned 9.00]. The export PerformCompSlotPlayerAction 0x1b5450(UIComponentSlot *slot, uint32_t index)
 * (slot = {UniverseID component; const char *connection}) finds the component (0xced70, mode 4), resolves the connection
 * by the hash of its name and asks the component for its action container (vtable +0x1338; Ship 0x7d84d0). A container
 * is U::SingleActionContainer / InstantActionContainer / MainTypeInstantActionContainer (one action at +0x10, perform
 * 0x3508e0) or U::MultiActionContainer (a vector of actions +0x10..+0x18, perform 0x350d60); the export calls
 * container->perform(index) (vtable +0x90), which runs the action's own execute (the action's vtable +0x10), and
 * destroys the container. The actions are U::Action classes, most of them U::TimedAction<5>: U::CycleAirlockAction
 * (vtable 0x2b45758: its execute posts U::AirlockCycledEvent, whose handler in the room 0x773340 puts the player into a
 * spacesuit through 0x70efd0, the eject of lockstep_pilot_death.h), U::ControlPositionAction (0x2b45548: take a control
 * position, the seat), U::ActivateTransporterRoomAction (0x2b45a38), U::TeleportLuaAction (0x2b84840), the consoles, the
 * crates, the doors and more. The menu (menu_interactmenu.lua) lists them with GetCompSlotPlayerActions and calls the
 * export for the one clicked. Until now the guard refused the export (group flight), so nothing on foot could be used.
 *
 * Here:
 *   claim     the export's guard entry is this module's (uiguard_claim, as the docked menu's GetUp is the foot module's).
 *   class     two entry hooks sit on the containers' perform functions. Outside a call of ours they pass (X4's own
 *             callers). In a PEEK they note the class of the action asked for (its vtable's RVA) and answer 0 without
 *             running it; in an APPLY they run X4's perform when the class is the one the event names.
 *   capture   in a local phase on the capturing client: the export runs once as a PEEK through the guard's trampoline
 *             (the container is made and destroyed, nothing is performed), the class is looked up in the verdict table
 *             for this client's slot; allowed: one native event (op 0x08: the component's reference, the action's index,
 *             its class, the connection's name) and the menu gets true; else the guard's refusal with its info line.
 *   apply     every client at capture + delay, slot 1 canonical, slot k in its scope (the replay's native events): the
 *             reference resolved (gone: stale), the export through the trampoline as an APPLY. An action that is no
 *             longer there, or is of another class now, performs nothing on any client (stale).
 *   verdict   uics_verdicts[]: per class which slots may use it; a class goes in with the handling it needs. Slot 1: the
 *             airlock and the control position (X4's own player; lockstep_pilot_death.h adopts the vehicle X4 puts it
 *             into). Every other class and every other slot is refused, its class named in the status (last=).
 *   seat      slots 2..N, walking: the control position of a seat in the slot's own ship is not performed (X4 would seat
 *             its own player, slot 1's). The click becomes the slot's GET_UP with the value PFOOT_SEAT_CLICK in its stock
 *             record, which is its sit-down while it walks (lockstep_pilot_foot_slots.h pfslot_get_up; the get-up key
 *             itself, value 0, does nothing while it walks, as for X4's own player); no event of this module. A seat of
 *             another ship stays refused.
 *   airlock   slots 2..N, walking: the airlock of the slot's own ship is captured as an event of this module and at the
 *             apply never performed (X4's event would eject its own player): the death module takes the slot out into a
 *             spacesuit of its own (lockstep_pilot_death.h pvehk_*, needs native_gate_pilot_death_suit).
 *   instant   the same actions without the menu. On foot the target system (targetsystem.lua startSofttargetInteraction)
 *             shows a target element for what the crosshair is on (a seat: "Take Command of Ship") and, for an element
 *             with an instant action, a click or the interact key calls the Lua global PerformAction(messageID, n)
 *             [F b10b70: the message of the id (ad6ec0), its action container at +0x90, perform(n-1) through the same
 *             vtable slot +0x90]. The guard refused it (group flight): in the plain game one click on the pilot's seat
 *             sits the player down, in a session nothing happened (the user's session of 11 Nov 22:25; a real click
 *             in a test window, `refused by=PerformAction`). Its guard entry is claimed too: the message's component
 *             and connection come from X4's own GetMessageDetails3, the class from the container read in place
 *             (nothing is called that performs), and from there the capture is the menu's: slot k's own seat is
 *             its sit-down, an allowed class becomes the same event (the action's index as the container takes it).
 *   terminal  the transporter room's terminal (U::ActivateTransporterRoomAction, an instant action; in a small ship the
 *             keypad at the back of the cockpit: "Use Transporter Room"). Its execute (35d5c0) only opens the menu
 *             TransporterMenu for the room (UI, this client's), so for a walking slot at any transporter's terminal (its
 *             own ship's, or a station's booth: the room tests of 21 Nov, where the own-ship rule refused player 2's
 *             click on its dock bay's booth) X4's own PerformAction runs (through the guard's trampoline, in the
 *             presentation scope the UI is in; no event), and X4's own check of the action (the floor under the player
 *             must be the transporter's) decides as for its own player.
 *             The menu lists the room's targets (GetValidTransporterTargets2); every way out of it ends in the export
 *             TransportPlayerToTarget(UIComponentSlot) [F 1bcc70], which moves X4's own player and is refused by the
 *             guard. Its entry is claimed: the target "Use Spacesuit" is a zone (the menu's own test, class 0x6d),
 *             and for a walking slot 2..N that may leave it becomes this module's event with the airlock's class on
 *             the slot's ship: at the apply the slot goes out into its own spacesuit as through the airlock
 *             (lockstep_pilot_death.h pvehk_*). Slot 1 is X4's own player: its terminal opens the menu the same way,
 *             and its "Use Spacesuit" is the event with the command's own class (U::TransportPlayerToTargetAction,
 *             vtable 0x2c49cb8), applied on every client by X4's export itself: its execute ef3bf0 finds the zone
 *             (class 0x6d) and runs the eject 70efd0 at once, the airlock's way, and the walking pass adopts the suit
 *             (pveh_*). Any other target stays refused for every slot.
 *   crosshair slot 1's seat at the apply. U::ControlPositionAction's execute (35b8a0) first asks the action's own
 *             "possible" (its vtable +8, 35b400) and does nothing when that says no. The check reads the crosshair
 *             of the process it runs in [F]: X4's player's pick record (+0x6c80 the hit, +0x6c88 the component,
 *             +0x6c90 the element, whose interactable 8c2c00 walks up to) must be on this seat. The record is the
 *             frame pick of this client's own camera, so on every client but slot 1's the replayed action passed the
 *             class test here, entered X4's execute and performed nothing. Live 12 Nov (two people): slot 1's click
 *             applied at 2044, both clients counted it applied, first digest mismatch 2048; the seat's call stack
 *             (…,716cce,35bdcd) allocated ids on client 1 only. The click was offered by X4 on the capturing
 *             client with the check true there; what is left of the check is simulation state (the seat's owner,
 *             the distance) and the same everywhere. So for the apply of this class the check is answered yes on
 *             every client, slot 1's included: the action object gets a copy of its vtable with the one slot
 *             replaced for the length of the call and its own back right after (also after a fault); the image and
 *             the class's real vtable are not touched. Only with both functions pinned and the vtable's two slots
 *             being them; else X4's execute runs as it is (seat=..:plain).
 *   hack      a station's control panel (in station interiors; md/gm_hackpanel.xml, rml_hack_object.xml). Aiming at one
 *             offers U::HackPanelAction (vtable 0x2b45600), an instant action. [F 9.00] Its execute (362b40) tests the
 *             player (possible 3637c0: the frame pick on the panel, within 4 m, not hacked by this player before (the
 *             player's ControlPanelHackMemory at Player+0x883b0), the money, the panel type's wares in the player's
 *             inventory Player+0x398) and then, for a type that is a hack (the definition's flag, GetControlPanelInfo's
 *             ishack), only opens the question (UserQuestionMenu 'hackpanel', UI); its Yes calls the export
 *             StartControlPanelHack(UIComponentSlot, paneltypeid) [F 1bbf40], which finds the panel's connection and runs
 *             72a150 on X4's player at once: the same tests again, then the hack itself (the price and the wares off the
 *             player, the station's module hacked through 443850, the player's memory of the panel, events
 *             ControlPanelHacked on the station and U::PlayerHackedObjectEvent on the player: MD event_player_hacked_object).
 *             Nothing waits or runs later: the hack is that one call, made on X4's player. The guard refused both, so
 *             nobody hacked in a session. Here, for slot 1 and for a walking slot 2..N: the action of a hack type runs
 *             X4's own execute on the capturing client (the question, UI only; a type that is no hack, the access panels,
 *             would act at once and stays refused); the export's entry is claimed and its call is this module's event
 *             (the class UICS_CLASS_HACK, the panel's reference and connection name, the type's id). The apply runs X4's
 *             export itself, slot 1 canonical, slot k inside its scope, where X4's player is slot k's own: its memory,
 *             its inventory, its event; the station is everyone's. A slot that no longer walks, or a slot k outside its
 *             scope, does nothing (stale). The presentation's walking scope puts slot k's inventory on X4's player
 *             (lockstep_pilot_present.h pres_foot_enter), so client k's possible test and target monitor see slot k's
 *             wares. Not covered: the memory of panels slot k hacked is P_k's, which no save and no join package holds
 *             (a joiner's P_k forgets them); client k's possible test reads slot 1's memory.
 *   go to     another ship docked at the same station (several players on one ship, G3, 5 Dec 2026). The docked menu's
 *             "Go to Ship" (menu_docked.lua, offered to a player on foot) and the undock key on foot with more than one
 *             ship there open the PlatformUndockMenu (menu_platformundock.lua): the ships of the player faction docked at
 *             the station the player stands in, and for the one picked the export TeleportPlayerTo(ship, allowcontrolling
 *             false, instant true, force true) [F 2019c0, its guard entry pinned 9.00]: the universe's player
 *             (Universe+0x230) and the ship (1551c0) into Player::TeleportTo 7154b0(player, ship, allowcontrolling, instant,
 *             0, force, now, NULL, NULL, 0) (the undock key's own call, lockstep_pilot_teleport.h). For instant it posts
 *             the U::TeleportEvent with the place 7143c0 picks (the ship's bridge or cockpit transporter), on foot, not
 *             into control; force skips the player's own tests (0xcca590, 715080). In coop every player's ship is the
 *             player faction's, so the menu lists another player's docked ship as well: X4's way aboard it. The guard
 *             refused the export (group flight), and the transporter lists offer no other docked ship (live s13/s14, 5 Dec).
 *             Its entry is claimed: a call with allowcontrolling false and instant true by a player on foot (slot 1: X4's
 *             player holds no control position; slot k: walking, with the teleport module live) becomes this module's
 *             event: the class UICS_CLASS_TELEPORT, the ship's reference, force in the index byte, the name "ship". The
 *             apply is X4's export through the guard's trampoline, slot 1 canonical, slot k inside its scope (its player is
 *             X4's player there), so X4's TeleportTo tests and places the same on every client; slot 1's event is X4's
 *             own handler, slot k's reaches lockstep_pilot_teleport.h's entry (ptele_apply: P_k into that room as a walk,
 *             X4's place, MD's notices). A slot that sits by then (slot 1 at a control position, slot k not walking) does
 *             nothing on any client (stale). Never the pilot seat (allowcontrolling true is refused; the owner's priority
 *             on another player's pilot seat is G6). Refused and named in goto=: a seated caller (the docked menu shows
 *             "Undock" there, not "Go to Ship"), the map's remote teleport (instant false: X4's fade and delayed path,
 *             not covered) and a call that may seat the player.
 *   post aboard slot 1 at a secondary post (gunner, engineering, ...) of another player's ship (5 Dec 2026): slots 2..N
 *             sit there through lockstep_pilot_foot_slots.h pfslot_sit_post_aboard; slot 1's seat on such a ship was refused
 *             outright. Now its click on a seat whose control position (the action's +0x1c) is not the pilot's, while X4's
 *             player stands (no control position), is captured as any seat of slot 1 and applied by X4's own perform on
 *             every client (header, crosshair): X4 seats its player at the post (716670), as at a post of its own ship. The
 *             apply gives no adoption window (pveh_allow): slot 1's ship stays its own, and the walking pass takes X4's
 *             player at a post of a slot's ship as at a post (lockstep_pilot_foot.h pfoot_post_other, PFOOT_POST); a
 *             PlayerController there would stop the session as before (foot_controller). The pilot's seat of another
 *             player's ship stays refused for slot 1 (other_seats=). Status posts_aboard=<applied>.
 *   talk      a person, pointed at on foot (6 Dec 2026, the user as player 2: clicking a person did nothing; 17 clicks refused
 *             by the guard, class 2ae9150). [F 9.00] U::Entity's action list (55d9b0) is one instant action, U::FirstPersonAction
 *             (vtable 0x2ae9150), around a U::CommAction (its +8; vtable 0x2ae91f0), whose execute (358bd0) asks the
 *             conversation manager for the conversation "default" with that person: the interact menu's Comm without the
 *             menu. Captured as that: the person's ID is kept here and the Lua core takes it in its frame
 *             (gate.ui_compslot_talk) and calls StartConversationFromMenu('default', person) as this player's click, which
 *             the conversation family replays for any slot (lockstep_conversation_owner.h). Slot 1, and a walking slot 2..N.
 *             Another player's stand-in figure has nothing to say: the core leaves it alone. Status talk=<clicks>:<taken>.
 *   scan      a ship's (or a signal's) deep scan from its interact menu: U::BasicScanAction (vtable 0x2b87b90; U::Ship's and
 *             U::TargetPoint's action lists, 0x7c7f90), the one action the scan key 0x147 performs too (lockstep_scan_mode.h).
 *             Its execute, ScanAction::Perform 0x3581f0, only calls U::Player's start 0x735000(universe player, target, data,
 *             0), which is the UI replay's generic call StartScan: captured on the clicking client, run by every client at
 *             the slot's replay inside its scope. The class had no row, so the menu's "Scan" was refused for every player
 *             while the key worked (game of 7 Dec: player 2's three InteractMenu performs in scan mode did nothing). Now the
 *             menu's click runs X4's own perform on the clicking client, as the key does (no event of this module; slot 1
 *             and slots 2..N alike: X4's own tests in the start decide at the apply). Status scans=<clicks passed>.
 *   parts     a part pressed to move it: a ship's lift (the Eclipse's, the Boron ships' cockpit lifts that work only while
 *             docked, the Envoy's lift between its decks, the Odachi's), a locker, a hatch, a button, a press-to-open door
 *             (9 Dec 2026, asked for: the lifts that some ships have must work for every
 *             player; the class had no row, so nobody could use one in a session, player 1 included). [F 9.00] The
 *             crosshair on such a part (connection tags trigger_interact, ui) offers U::TriggerPartAction (vtable
 *             0x2b458c8; U::OpenDoorAction 0x2b45980 only names it otherwise), an instant action. Its possible (vtable +8,
 *             35c330) reads X4's player: the frame pick on the part, within 4 m, the player's entry for the part not
 *             moving, the part not locked, and with the tag require_docked the ship docked. Its execute (35c9a0) then calls
 *             the toggle 73c440(X4's player, component, the action's connection record +0x18): the player's own entry of
 *             the part (its list of interactables +0x8a698; 73ad30, or 73b060 for a tag above the part) has a state, 2 at
 *             rest one way, 4 at rest the other, 3 and 1 on the way: from 2 it starts the animation of every part of the
 *             group on the ship (73a9e0: U::TriggerAnimationEvent, and an Animation::ActivationStateListener that takes a
 *             new runtime ID) and goes to 3 (4 when nothing animates), from 4 to 1 (or 2) the same way, and posts
 *             U::PlatformTriggerActivatedEvent / ...DeactivatedEvent (MD event_player_activated_platform_trigger) on the
 *             player it is given. The listener's start (count +0x18, start time +0x58, length +0x60) and end (count down;
 *             3 -> 4, 1 -> 2) look the entry up on X4's universe player only, which outside a slot's scope is player 1's
 *             on every client, and player 1's list holds only what is near player 1.
 *             Here, for slot 1 and for a walking slot 2..N (the switch native_gate_ui_compslot_parts, a session default):
 *             the click is this module's event (its class, the part's component and connection, the action's index); at
 *             the apply on every client, slot k inside its scope, neither X4's export nor the action's execute runs (the
 *             export's container for that connection holds the ship's menu, not the part's action, which is its UI
 *             message's; the execute's possible reads each client's own crosshair): the part's connection record is
 *             found by its name in the component's template as the export finds it (X4's hash of the name, the records in
 *             the order of their hashes). The toggle runs on the part's record of the moving state: player 1's
 *             entry when player 1 has one (X4 completes only that one), else the presser's own, whose end nobody else
 *             sees, so a press finds it at its end state (the part's animation is the ship's either way). That state is
 *             copied onto the presser's entry, X4's toggle runs on the presser's player (its events go to that player),
 *             what the toggle left in the presser's entry is the record's again, and the presser's entry is set to the
 *             state the part comes to rest in (its client's own possible test reads it: never "moving" for good), as is
 *             every other player's entry of the part. So a
 *             second player's press sends the part the way it is not, as X4 would for its one player. A press while the
 *             part moves (the record 1 or 3 with player 1 there) does nothing on any client, as the stock check refuses it;
 *             a require_docked part of a ship that is not docked (no docking bay, class 0x28, above it) neither. The toggle
 *             and its new runtime ID come at the same tick, in the same order, on every client. No list entry for the
 *             presser at the part but one for player 1: the toggle runs on player 1 (counted p1=). Status parts=.
 *   bench     a crafting bench (12 Dec 2026, a live game: the crafting bench did nothing; its Use, an instant
 *             action, was refused by the guard, args=action/class2b45ba8, so the crafting menu never opened, for any
 *             player). [F 9.00] U::ActivateInventoryWorkbenchAction (vtable 0x2b45ba8): its execute (35ec00) asks the
 *             action's possible (35dff0, U::ActivateWorkbenchAction's: X4's player's frame pick on the bench, within 4 m)
 *             and then only opens the UI menu "CraftingMenu" (this client's UI), as the transporter's terminal opens its
 *             menu. So for slot 1 and a walking slot 2..N X4's own perform runs on the clicking client (in the presentation
 *             scope the UI is in: X4's own check decides as for its own player), no event of this module. The menu's Craft
 *             is the inventory family's event (native_gate_ui_inventory_core.lua, CraftingMenu.buttonInventoryCraft, kind
 *             craft), applied by every client in the slot's scope.
 *   consoles  the other actions whose execute only opens a menu of this client's UI ([F 9.00], each read: its possible, then
 *             the menu's arguments made of reads, then X4's UI dispatch of the menu's name; nothing of the world changes),
 *             refused like the bench until 12 Dec (uics_local_menus[]): the equipment-mod workbench (U::ActivateWorkbenchAction
 *             35e410: ShipConfigurationMenu; its mods are the build family's buttonInstallMod), a trader's inventory console
 *             (U::ActivateInventoryConsoleAction 360cd0: InventoryTraderMenu with the console's control entity; its Confirm
 *             is the inventory family's trade), the map console (U::ActivateMapConsoleAction 362530: MapMenu), a docking
 *             bay's ship console (U::ActivateShipConsoleAction 35f230: InteractMenu for the ship there), the venture
 *             console (U::ActivateVentureConsoleAction 35fee0: MapMenu in its venture mode), the station editor console
 *             (U::ActivateStationEditorConsoleAction 361ae0: MapMenu in its plots mode; the build family's plot and plan
 *             buttons), and two actions of a target, Info (U::InfoAction 35a540) and Trade (U::ContainerTradeAction
 *             35ae20), each MapMenu. The consoles are on foot: slot 1, or a walking slot 2..N; Info and Trade any slot.
 *             Each runs X4's own perform on the clicking client, no event; the menu's own buttons are their families'.
 *             Not here (they change the world, each needs an event of this module performed in the slot's scope at the
 *             apply, as the bombs; the crate and the lockbox below are): U::OpenScenarioMenuAction (368520:
 *             Player::EnterScenarioConsole 740ff0 writes the player's blackboard), the Toggle*Action family (363d50:
 *             the component's activate / deactivate), U::TowObjectAction, U::ProcessRecyclableAction,
 *             U::EjectRecyclableAction, U::TriggerAnimationAction (events posted), U::TeleportLuaAction (Player::TeleportTo),
 *             U::ToggleMatchSpeedAction. Status consoles=<menus opened> (the bench included).
 *   crate     a crate on foot (12 Dec 2026, the console audit). [F 9.00] U::OpenCrateAction (vtable 0x2b5b9d8): its possible
 *             (3627e0) wants the crate (class 0x1b) with something in it (+0x288 wares, +0x290 money, +0x298..+0x2a0 data)
 *             and X4's player's FRAME PICK on it (+0x6c80 / +0x6c88, this client's camera) within 4 m; its execute (3628b0)
 *             then calls the crate's vfunc 905 (+0x1c48, U::Crate 84b190) with X4's player: CrateOpenedEvent posted on
 *             the player, the crate's wares into that player's inventory (player vfunc +0x1cb8), its money to the player's
 *             faction, its data (collectibles) to the universe's player when that is the one given, then the crate
 *             deactivates. The world changes and the possible reads a camera, so the click is this module's event (slot
 *             1, a walking slot 2..N) and the apply runs neither the export nor the execute: on every client, slot k in
 *             its own scope (its player is X4's player there: the wares go to THAT player's inventory, the money to the
 *             player faction), the crate's vfunc 905 is called directly when the component's slot 905 is still X4's
 *             84b190 (the crate kinds share it) and the crate still holds something (else: stale, nothing anywhere); the
 *             distance was the clicking client's (its target system offered the action). Status crates=<applied>:<stale>.
 *   lockbox   U::OpenLockboxAction (vtable 0x2ab9b30): its possible (364a30) reads only the world (a lockbox, class 0x3f,
 *             ownerless, its locks list, within 500 m of X4's player) and its execute (364b00) opens it, 84dbb0(lockbox,
 *             6, X4's player's controlled ship): the loot and the effect. So it is a bombs-like event: slot 1 through X4's
 *             export at the apply, slot k through the same in its own scope (uics_slot_performs). Whether X4's distance and
 *             controlled ship answer for slot k's player inside its scope is for a live run (else stale on every client).
 * Status UI_REPLAY rows: compslot=on:claimed:captured:refused:applied:stale:passed last=<class RVA of the last peek>
 * seat=<clicks of slots 2..N on their own seat>:<slot 1's seat applies with the check answered>:<as X4 has it>
 * instant=<PerformAction calls decided here> terminal=<claimed>:<menus opened by X4's own>:<spacesuit asked through
 * the menu> hack=<claimed>:<question menus opened>:<refused>:<hacks captured>:<applied>:<stale>
 * goto=<claimed>:<captured>:<refused>:<applied>:<stale>
 * parts=<on>:<pressed at an apply>:<toggled>:<moving: refused>:<ended here (no player 1 entry)>:<undocked>:<no entry>:<p1>. */
#define UICS_SINGLE_PERFORM 0x3508e0u
#define UICS_MULTI_PERFORM 0x350d60u
#define UICS_NAME_MAX 60u
#define UICS_MESSAGE 0xad6ec0u            /* the UI message of an id (a leaf; PerformAction's and GetMessageDetails3's lookup) */
#define UICS_MESSAGE_SIZE 0xa8u
#define UICS_MESSAGE_SHA "702af72b68385c061cd08d4123bc8738bf5fc8e6cf2a962b8fb9c194dc125be2"
#define UICS_MESSAGE_CONTAINER 0x90u      /* the message's action container */
#define UICS_DETAILS 0xb03b70u            /* the export GetMessageDetails3(out, id): poi, component, type, connection, flags */
#define UICS_DETAILS_SIZE 0x58u
#define UICS_DETAILS_SHA "05ab4aa71add2181c1018dce0f59aa5190f636ce859a347561a5edc8a79af98c"
#define UICS_CONTAINER_PERFORM 0x90u      /* a container's vtable: perform(index) */
#define UICS_CONTROL_POSSIBLE 0x35b400u   /* U::ControlPositionAction: possible (vtable +8), execute (+0x10) */
#define UICS_CONTROL_POSSIBLE_SIZE 0x49au
#define UICS_CONTROL_POSSIBLE_SHA "b4e25d68763e96d1be629507cacde97cd1765ea9e4d5a021f4c2325a1e38f0d1"
#define UICS_CONTROL_EXECUTE 0x35b8a0u
#define UICS_CONTROL_EXECUTE_SIZE 0x534u
#define UICS_CONTROL_EXECUTE_SHA "21cf3cb1237650c26747101f4d94f94b8a13205850af9ec3d0bcae9da596d357"
#define UICS_SHADOW_SLOTS 16u             /* the class has 14; what follows is copied and never called */
typedef struct {uint64_t poi,component;const char *type,*connection;unsigned char flags[8];} uics_message_details;
enum {UICS_PASS=0,UICS_PEEK=1,UICS_APPLY=2};
enum {UICS_SLOT_ONE=1u,UICS_SLOT_OTHERS=2u};
typedef struct {uint32_t klass;unsigned slots;const char *name;} uics_verdict_row;
/* The classes a slot may use; a row is added with the handling its class needs.
 *   CycleAirlockAction     slot 1: X4's own eject into a spacesuit; the walking pass adopts the suit as the slot's ship and
 *                          takes the seat X4 gives after the suit (lockstep_pilot_death.h pveh_*). Slots 2..N: their own
 *                          ship's, while they walk (pvehk_*; uics_slot_airlock).
 *   ControlPositionAction  slot 1: X4 seats its own player; its own ship's seat was adopted before, another ship's is now. */
#define UICS_CLASS_AIRLOCK 0x2b45758u
#define UICS_CLASS_CONTROL 0x2b45548u
#define UICS_CLASS_TRANSPORTER 0x2b45a38u /* U::ActivateTransporterRoomAction: its execute opens the transporter menu */
#define UICS_CLASS_WORKBENCH 0x2b45ba8u   /* U::ActivateInventoryWorkbenchAction: its execute opens the crafting menu (header, bench) */
#define UICS_CLASS_MOD_BENCH 0x2b45af0u   /* U::ActivateWorkbenchAction: ShipConfigurationMenu (header, consoles) */
#define UICS_CLASS_INVENTORY_CONSOLE 0x2b45320u   /* U::ActivateInventoryConsoleAction: InventoryTraderMenu */
#define UICS_CLASS_MAP_CONSOLE 0x2b45490u   /* U::ActivateMapConsoleAction: MapMenu */
#define UICS_CLASS_SHIP_CONSOLE 0x2b45c60u  /* U::ActivateShipConsoleAction: InteractMenu */
#define UICS_CLASS_VENTURE_CONSOLE 0x2b45d18u   /* U::ActivateVentureConsoleAction: MapMenu (ventures) */
#define UICS_CLASS_EDITOR_CONSOLE 0x2b453d8u    /* U::ActivateStationEditorConsoleAction: MapMenu (plots) */
#define UICS_CLASS_INFO 0x2abd508u          /* U::InfoAction: MapMenu */
#define UICS_CLASS_CONTAINER_TRADE 0x2ab9d58u   /* U::ContainerTradeAction: MapMenu (trade) */
#define UICS_CLASS_CRATE 0x2b5b9d8u         /* U::OpenCrateAction (header, crate) */
#define UICS_CLASS_LOCKBOX 0x2ab9b30u       /* U::OpenLockboxAction (header, lockbox) */
#define UICS_CRATE_OPEN 0x84b190u           /* U::Crate::vfunc905: the crate opened for a player */
#define UICS_CRATE_OPEN_SLOT 905u
#define UICS_CRATE_WARES 0x288u             /* the crate's contents, as its possible reads them */
#define UICS_CRATE_MONEY 0x290u
#define UICS_CRATE_DATA 0x298u              /* begin, end */
#define UICS_CLASS_TRANSPORT 0x2c49cb8u   /* U::TransportPlayerToTargetAction: the menu's command (slot 1's event) */
#define UICS_CLASS_TELEPORT 0x2ba9890u    /* the event's class for TeleportPlayerTo (header, go to): U::TeleportEvent's vtable,
                                           * the event X4's TeleportTo posts; no action has it, so no peek can name it */
#define UICS_TELEPORT_NAME "ship"         /* the event's connection name for it */
/* A station's control panel (header, hack): U::HackPanelAction, its execute (vtable +0x10, 362b40) and the export the
 * question asks (StartControlPanelHack); GetControlPanelInfo answers whether a panel's type is a hack (its ishack: the
 * same flag of the panel type's definition the execute tests before it opens the question). */
#define UICS_CLASS_HACK 0x2b45600u
#define UICS_HACK_EXECUTE 0x362b40u
#define UICS_HACK_EXECUTE_SIZE 908u
#define UICS_HACK_EXECUTE_SHA "0f684100f9070c874b9342329212bf8daf925461049e51de23ebf98ec354132e"
#define UICS_PANEL_INFO 0x18ad60u
#define UICS_PANEL_INFO_SIZE 1234u
#define UICS_PANEL_INFO_SHA "2035fd6ce6020e139b433ebc2e4e9f03473f19fc7286da9c5d8cfff43510ab63"
#define UICS_PANEL_ISHACK 0x2cu           /* ControlPanelInfo (the Lua FFI's): type, name, desc, hackeddesc, price, numrequiredwares, ishack, hacked, ... */
#define UICS_PANEL_INFO_BYTES 0x40u
#define UICS_TYPE_MAX 40u                 /* a control panel type's id ("hack_shieldgenerators") */
#define UICS_CLASS_SCAN 0x2b87b90u        /* U::BasicScanAction: the deep scan's start (header, scan) */
#define UICS_CLASS_PERSON 0x2ae9150u       /* U::FirstPersonAction: a person's one action on foot (header, talk) */
#define UICS_CLASS_COMM 0x2ae91f0u         /* U::CommAction: what it holds at +8 */
#define UICS_ZONE_CLASS 0x6d              /* a zone: the transporter menu's spacesuit target (IsClass, vtable +0x11e8) */
#define UICS_TRANSPORT_NAME "transporter" /* the event's connection name for a spacesuit asked through the menu */
/* A placed bomb's interact menu [F 9.00: U::Bomb's action list 0x848460]: detonate it (U::TriggerBombAction, execute 0x359380:
 * the bomb's detonation with the universe's player as the one who sets it off), every bomb of the player (U::TriggerAllBombsAction,
 * 0x359640: 0x710970 on the universe's player's list +0x6a40, as its secondary trigger), defuse it (U::DefuseBombAction, 0x359ac0:
 * the universe's player's), detach it (U::DetachBombAction, 0x358fc0). In a session they were refused (no verdict row). Each acts
 * as X4's player: slot 1's canonically, slot k's in its scope (its player is X4's player there), on every client at the same
 * tick (uics_run); the suit's launcher throws the bombs (lockstep_pilot_bomb.h). */
#define UICS_CLASS_BOMB_TRIGGER 0x2abafb0u
#define UICS_CLASS_BOMB_TRIGGER_ALL 0x2abc200u
#define UICS_CLASS_BOMB_DEFUSE 0x2b65e58u
#define UICS_CLASS_BOMB_DETACH 0x2abc2a0u
static int uics_is_bomb(uint32_t klass) {
    return klass==UICS_CLASS_BOMB_TRIGGER || klass==UICS_CLASS_BOMB_TRIGGER_ALL || klass==UICS_CLASS_BOMB_DEFUSE || klass==UICS_CLASS_BOMB_DETACH;
}
/* A part pressed to move it (header, parts): the action, its execute (pinned: the record it passes is the action's +0x18),
 * X4's toggle and the two lookups of a player's entry of a part. */
#define UICS_CLASS_TRIGGER 0x2b458c8u     /* U::TriggerPartAction */
#define UICS_CLASS_DOOR 0x2b45980u        /* U::OpenDoorAction: the same possible and execute */
#define UICS_TRIGGER_EXECUTE 0x35c9a0u
#define UICS_TRIGGER_EXECUTE_SIZE 99u
#define UICS_TRIGGER_EXECUTE_SHA "c84a67f8a6cd1509697b6883875ccb347df19e6282143f7a20ffe83786b6dcd1"
#define UICS_TRIGGER_RECORD 0x18u         /* the action: its part's connection record */
#define UICS_PART_TOGGLE 0x73c440u        /* (player, component, record) */
#define UICS_PART_TOGGLE_SIZE 710u
#define UICS_PART_TOGGLE_SHA "59f50a350f9d6b8a1043dde3c4006814a5f634887d838b400df9bec50a6657b5"
#define UICS_PART_ENTRY 0x73ad30u         /* (player, component, record) -> the player's entry of the part */
#define UICS_PART_ENTRY_SIZE 381u
#define UICS_PART_ENTRY_SHA "d18e78d3cf1c1ac5098864dc41103c2fdf974a5cd746f20486b2b99ebc86b52f"
#define UICS_PART_ENTRY_ABOVE 0x73b060u   /* the same for a record whose tag is above the part */
#define UICS_PART_ENTRY_ABOVE_SIZE 382u
#define UICS_PART_ENTRY_ABOVE_SHA "fa5631f96b5699005ebe22e866e044f036e67955ff2809c5b9c5dd69aed1acb1"
#define UICS_RECORD_FLAGS 0xf0u           /* the record's flags: the bit below picks the lookup, as the toggle does */
#define UICS_RECORD_ABOVE 0x800000000ull
#define UICS_ENTRY_STATE 0x10u            /* an entry: state (2, 3, 4, 1), queued request, count of running animations */
#define UICS_ENTRY_QUEUED 0x14u
#define UICS_ENTRY_COUNT 0x18u
#define UICS_ENTRY_TIMES 0x58u            /* start time and length of the running animation (doubles; -1 none) */
#define UICS_REQUIRE_DOCKED_TAG 0x395cdf4u   /* image: the tag require_docked (runtime value) */
#define UICS_DOCK_CLASS 0x28              /* a docking bay */
#define UICS_TEMPLATE 0x58u               /* a component: its template, whose connection records lie at +0x170..+0x178 */
#define UICS_TEMPLATE_RECORDS 0x170u
#define UICS_RECORD_SIZE 0x160u           /* a record: the hash of its connection's name at +8 (the order of the array) */
#define UICS_RECORD_HASH 0x8u
static int uics_is_part(uint32_t klass) {return klass==UICS_CLASS_TRIGGER || klass==UICS_CLASS_DOOR;}
/* The events a slot 2..N captures beside its own seat, airlock and travel: X4's own perform at the apply in its scope (the
 * bombs, the lockbox), or the crate's own apply; a crate on foot only. */
static int uics_slot_performs(uint32_t klass) {return uics_is_bomb(klass) || klass==UICS_CLASS_LOCKBOX;}
static int uics_parts_on,uics_parts_wanted=1,uics_parts_pinned;
static const uics_verdict_row uics_verdicts[]={
    {UICS_CLASS_AIRLOCK,UICS_SLOT_ONE|UICS_SLOT_OTHERS,"CycleAirlockAction"},
    {UICS_CLASS_CONTROL,UICS_SLOT_ONE,"ControlPositionAction"},
    {UICS_CLASS_TRANSPORT,UICS_SLOT_ONE|UICS_SLOT_OTHERS,"TransportPlayerToTargetAction"},   /* a slot 2..N: a place only (uics_run) */
    {UICS_CLASS_HACK,UICS_SLOT_ONE|UICS_SLOT_OTHERS,"HackPanelAction"},   /* the question's Yes only (header, hack) */
    {UICS_CLASS_TELEPORT,UICS_SLOT_ONE|UICS_SLOT_OTHERS,"TeleportPlayerTo"},   /* on foot, instant, never the seat (header, go to) */
    {UICS_CLASS_BOMB_TRIGGER,UICS_SLOT_ONE|UICS_SLOT_OTHERS,"TriggerBombAction"},          /* a placed bomb's menu: as the */
    {UICS_CLASS_BOMB_TRIGGER_ALL,UICS_SLOT_ONE|UICS_SLOT_OTHERS,"TriggerAllBombsAction"},  /* slot's player (uics_run) */
    {UICS_CLASS_BOMB_DEFUSE,UICS_SLOT_ONE|UICS_SLOT_OTHERS,"DefuseBombAction"},
    {UICS_CLASS_BOMB_DETACH,UICS_SLOT_ONE|UICS_SLOT_OTHERS,"DetachBombAction"},
    {UICS_CLASS_TRIGGER,UICS_SLOT_ONE|UICS_SLOT_OTHERS,"TriggerPartAction"},   /* a lift, a locker, a hatch (header, parts): */
    {UICS_CLASS_DOOR,UICS_SLOT_ONE|UICS_SLOT_OTHERS,"OpenDoorAction"},
    {UICS_CLASS_CRATE,UICS_SLOT_ONE|UICS_SLOT_OTHERS,"OpenCrateAction"},       /* (header, crate) */
    {UICS_CLASS_LOCKBOX,UICS_SLOT_ONE|UICS_SLOT_OTHERS,"OpenLockboxAction"}};  /* (header, lockbox) */        /* with native_gate_ui_compslot_parts */
#define UICS_VERDICTS (sizeof(uics_verdicts)/sizeof(*uics_verdicts))
typedef struct {uint64_t component;const char *connection;} uics_slot_arg;
typedef unsigned char (*uics_export_fn)(const uics_slot_arg *,uint32_t);
typedef unsigned char (*uics_perform_fn)(void *,unsigned);
static int uics_on,uics_armed;
static unsigned uics_index=UINT_MAX;
static volatile LONG uics_mode;
static DWORD uics_thread;
static uint32_t uics_seen,uics_expected;
static int uics_seen_position;   /* a peeked U::ControlPositionAction's control position (+0x1c, 716670's), else 0 */
#define UICS_ACTION_POSITION 0x1cu
static int uics_ran;
static volatile LONG64 uics_captured,uics_refused,uics_applied,uics_stale,uics_passed,uics_peeks,uics_faults;
static uint32_t uics_last;
static volatile LONG64 uics_scans;   /* menu clicks of the deep scan run as X4's own on this client (header, scan) */
static volatile LONG64 uics_consoles;   /* benches and consoles used as X4's own on this client: their menu (header, bench, consoles) */
static volatile LONG64 uics_seat_clicks,uics_instant,uics_menus,uics_transports,uics_travels;   /* travels: slot 1 to a place (not a spacesuit) */
static unsigned uics_transport_index=UINT_MAX;   /* the guard's entry of TransportPlayerToTarget, when claimed */
static int (*uics_lua_original)(void *L);         /* tests: in place of the guard's trampoline of PerformAction */
static int (*uics_zone_test)(unsigned char *);    /* tests: in place of X4's class test */
static void (*uics_transport_test)(const void *); /* tests: in place of the guard's trampoline of TransportPlayerToTarget */
static unsigned uics_action_index=UINT_MAX;   /* the guard's entry of the Lua PerformAction, when claimed */
static unsigned char *(*uics_message_fn)(uint32_t);                                  /* ad6ec0, or a test's */
static uics_message_details *(*uics_details_fn)(uics_message_details *,uint32_t);   /* b03b70, or a test's */
static double (*uics_lua_number)(void *L,int index);                                /* lua_tonumber, set at the arming */
static unsigned uics_hack_index=UINT_MAX;                /* the guard's entry of StartControlPanelHack, when claimed */
static void (*uics_hack_test)(const void *,const char *);   /* tests: in place of the guard's trampoline of StartControlPanelHack */
static int (*uics_ishack_test)(uint64_t,const char *);      /* tests: in place of X4's GetControlPanelInfo */
/* "Go to Ship" (header, go to): the guard's entry of TeleportPlayerTo when claimed, the export's stand-in for tests. */
typedef unsigned char (*uics_teleport_fn)(uint64_t ship,unsigned char allowcontrolling,unsigned char instant,unsigned char force);
static unsigned uics_teleport_index=UINT_MAX;
static uics_teleport_fn uics_teleport_test;
static int (*uics_canon_seated_test)(void);       /* tests: in place of pfslot_canon_seated (X4's player sits) */
static volatile LONG64 uics_goto_captured,uics_goto_refused,uics_goto_applied,uics_goto_stale;
static void *(*uics_panel_info_fn)(void *,const void *);    /* 18ad60 (out, slot), with the execute pinned */
static int uics_hack_pinned;
static volatile LONG64 uics_hack_menus,uics_hack_refused,uics_hack_captured,uics_hack_applied,uics_hack_stale;
static uics_export_fn uics_export_test;        /* tests: in place of the guard's trampoline */
static uics_perform_fn uics_perform_test[2];   /* tests: in place of the hooks' trampolines */
static int uics_seat_pinned;                   /* possible and execute are the pinned ones (header, crosshair) */
static uint64_t uics_shadow[1+UICS_SHADOW_SLOTS];   /* the action's vtable for one apply; [0] is what precedes it */
static unsigned char *uics_shadow_action;      /* the action that has the copy now; NULL none */
static uint64_t *uics_shadow_vtable;           /* its own */
static volatile LONG64 uics_seat_forced,uics_seat_plain;
static unsigned char uics_possible_yes(void *action,void *component) {(void)action;(void)component;return 1;}
static int uics_hooks_wanted(void) {return uics_on;}
static unsigned uics_verdict(unsigned slot,uint32_t klass) {
    if(!klass || (uics_is_part(klass) && !uics_parts_on)) return 0;
    for(unsigned i=0;i<UICS_VERDICTS;i++)
        if(uics_verdicts[i].klass==klass) return uics_verdicts[i].slots&(slot==1?UICS_SLOT_ONE:UICS_SLOT_OTHERS);
    return 0;
}
/* component is ship or inside it (a room, a cockpit, a control position: the parent chain +0x70). */
static int uics_under(const unsigned char *component,const unsigned char *ship) {
    for(unsigned depth=0;component && ship && depth<8;depth++) {
        if(component==ship) return 1;
        if(!read_local(component+0x70,&component,8)) return 0;
    }
    return 0;
}
/* Slot k's click is on a seat of its own ship while it walks: its sit-down (header, seat). Or on a seat of another ship
 * of its faction it stands in: a secondary post's (several players on one ship, lockstep_pilot_foot_slots.h
 * pfslot_may_post), or the pilot's seat of a ship it may sit in (pfslot_may_sit: a ship it just claimed with the suit's
 * repair laser or by boarding, nobody else's; X4's own player takes the controls there, the replay reseats the slot,
 * pfslot_reseat). Until 6 Dec that pilot's seat was refused here, so the claim chain's reseat had no click to come from
 * (live hand test 6 Dec: player 2 could not sit down in the ship it had claimed). Another player's ship stays refused
 * (pfslot_may_sit: no other slot's ship, player 1 not in it). */
static const char *uics_seat_term(unsigned k,uint32_t klass,const unsigned char *component) {   /* NULL: a seat click; else why not */
    if(klass!=UICS_CLASS_CONTROL || k<2 || k>PILOT_SLOTS) return "class";
    if(!pfslot_own_walking()) return "not_walking";
    if(uics_under(component,pslots[k].ship)) return NULL;
    int pilot=0;unsigned char *here=pfslot_ship_here(k);
    if(!here) return "no_ship_here";
    if(!uics_under(component,here)) return "elsewhere";
    if(!read_local(X4B(pnat_base,PSLOT_PILOT_POSITION),&pilot,4) || !pilot) return "pilot_position";
    if(!uics_seen_position || uics_seen_position==pilot) return pdeath_armed?pfslot_sit_term(k,here):"death_off";
    return pfslot_may_post(k,here)?NULL:"post";
}
__attribute__((unused)) static int uics_slot_seat(unsigned k,uint32_t klass,const unsigned char *component) {return !uics_seat_term(k,klass,component);}   /* tests */
/* A refused seat click names its term in the guard's row (UI_GUARD_REFUSED args=seat/<term>/pos<the action's control
 * position>.<the pilot's>/here<the ship around the slot>/at<the clicked component>). */
static void uics_seat_note(const char *term,unsigned k,const unsigned char *component) {
    int pilot=0;uint64_t here=0,at=0;unsigned char *ship=k>=2 && k<=PILOT_SLOTS?pfslot_ship_here(k):NULL;
    if(pnat_base) (void)read_local(X4B(pnat_base,PSLOT_PILOT_POSITION),&pilot,4);
    if(ship) (void)read_local(ship+8,&here,8);
    if(component) (void)read_local(component+8,&at,8);
    snprintf(uiguard_detail,sizeof(uiguard_detail),"seat/%s/pos%d.%d/here%llx/at%llx",term,uics_seen_position,pilot,(unsigned long long)here,(unsigned long long)at);
}
/* The seat is on a ship a slot 2..N has as its own (its controlled ship or its seat's). */
static volatile LONG64 uics_other_seats;
static int uics_other_slot_seat(const unsigned char *component) {
    unsigned char *ship=component?pfslot_ship_of((unsigned char*)component):NULL;
    if(!ship) return 0;
    for(unsigned j=2;j<=PILOT_SLOTS && j<=pilot_slot_count;j++)
        if((pilot_slots[j-1].resolved && pilot_slots[j-1].object==ship) || (pslots[j].seated && pslots[j].ship==ship)) return 1;
    return 0;
}
/* Slot 1's seat on another player's ship (header, post aboard): the peeked action's control position is a secondary post
 * (not the pilot's) and X4's player is on foot. */
static volatile LONG64 uics_posts_aboard;
static int (*uics_post_seated_test)(void);   /* tests: in place of pfslot_canon_seated */
static int uics_pilot_position_test;          /* tests: the pilot's control position in place of X4's */
static int uics_post_aboard_ok(void) {
    int pilot=uics_pilot_position_test;
    if(!pilot && (!pnat_base || !read_local(X4B(pnat_base,PSLOT_PILOT_POSITION),&pilot,4))) return 0;
    if(!uics_seen_position || !pilot || uics_seen_position==pilot) return 0;
    return !(uics_post_seated_test?uics_post_seated_test():pfslot_canon_seated());
}
/* Slot k's click is on an airlock of its own ship while it walks and may leave (header, airlock). */
static int uics_slot_airlock(unsigned k,uint32_t klass,const unsigned char *component) {
    if(klass!=UICS_CLASS_AIRLOCK || k<2 || k>PILOT_SLOTS || !pvehk_may(k)) return 0;
    return uics_under(component,pslots[k].ship);
}
/* The action a container would perform for index; NULL unreadable or none. */
static unsigned char *uics_action(unsigned char *container,unsigned index,int multi) {
    unsigned char *action=NULL;
    if(!container) return NULL;
    if(multi) {
        unsigned char **begin=NULL,**end=NULL;
        if(!read_local(container+0x10,&begin,8) || !read_local(container+0x18,&end,8) || !begin || end<begin ||
           index>=(size_t)(end-begin) || !read_local(begin+index,&action,8)) return NULL;
    } else if(index || !read_local(container+0x10,&action,8)) return NULL;
    return action;
}
/* The class of the action a container would perform for index: its vtable's RVA; 0 unreadable or none. */
static uint32_t uics_action_class(unsigned char *action) {
    void *vtable=NULL;
    if(!action || !read_local(action,&vtable,8) || !pnat_base || (unsigned char *)vtable<pnat_base ||
       (uintptr_t)(X4RB(pnat_base,(unsigned char *)vtable))>0xffffffffu) return 0;
    return (uint32_t)(X4RB(pnat_base,(unsigned char *)vtable));
}
static uint32_t uics_class(unsigned char *container,unsigned index,int multi) {return uics_action_class(uics_action(container,index,multi));}
/* The action gets its own vtable back (after the call; again after a fault, from uics_call). */
static void uics_shadow_restore(void) {
    unsigned char *const action=uics_shadow_action;uint64_t *now=NULL;
    if(!action) return;
    uics_shadow_action=NULL;
    if(read_local(action,&now,8) && now==uics_shadow+1) *(uint64_t **)action=uics_shadow_vtable;
}
/* Slot 1's seat at the apply (header, crosshair): X4's perform with the action's check answered yes. */
static unsigned char uics_perform_seat(uics_perform_fn original,unsigned char *container,unsigned index,int multi) {
    unsigned char *const action=uics_action(container,index,multi);uint64_t *vtable=NULL;unsigned char done=0;
    if(!uics_seat_pinned || uics_shadow_action || !action || !read_local(action,&vtable,8) || !vtable ||
       !read_local(vtable-1,uics_shadow,sizeof(uics_shadow)) ||
       uics_shadow[2]!=(uint64_t)(uintptr_t)(X4B(pnat_base,UICS_CONTROL_POSSIBLE)) ||
       uics_shadow[3]!=(uint64_t)(uintptr_t)(X4B(pnat_base,UICS_CONTROL_EXECUTE))) {
        InterlockedIncrement64(&uics_seat_plain);return original(container,index);
    }
    uics_shadow[2]=(uint64_t)(uintptr_t)uics_possible_yes;
    uics_shadow_vtable=vtable;uics_shadow_action=action;*(uint64_t **)action=uics_shadow+1;
    done=original(container,index);
    uics_shadow_restore();
    InterlockedIncrement64(&uics_seat_forced);return done;
}
/* ---- parts (header, parts) ---- */
typedef unsigned char *(*uics_entry_fn)(void *player,void *component,void *record);
typedef void (*uics_toggle_fn)(void *player,void *component,void *record);
static uics_entry_fn uics_entry_fns[2];   /* 73ad30, 73b060 (with the pins) */
static uics_toggle_fn uics_toggle_x4;     /* 73c440 */
static uics_entry_fn uics_entry_test;     /* tests: in place of X4's lookups */
static uics_toggle_fn uics_toggle_test;   /* tests: in place of X4's toggle */
static int (*uics_docked_test)(unsigned char *component,unsigned char *record);   /* tests: in place of the dock test */
static volatile LONG64 uics_part_pressed,uics_part_toggled,uics_part_moving,uics_part_ended,uics_part_undocked,uics_part_none,uics_part_p1;
/* X4's player of a slot: slot 1's (the universe's outside a scope), slot k's own. */
static unsigned char *(*uics_slot_player_test)(unsigned);   /* tests: in place of the slots' players */
static unsigned char *uics_slot_player(unsigned k) {
    unsigned char *universe=NULL,*player=NULL;
    if(uics_slot_player_test) return uics_slot_player_test(k);
    if(k>=2 && k<=PILOT_SLOTS) return pslots[k].player;
    if(pslot_p1) return pslot_p1;
    if(!pnat_base || !read_local(X4B(pnat_base,VPL_UNIVERSE),&universe,8) || !universe || !read_local(universe+VPS_SINGLETON,&player,8)) return NULL;
    return player;
}
/* A player's entry of the part, as X4's toggle looks it up; NULL none. */
static unsigned char *uics_part_entry(unsigned char *player,unsigned char *component,unsigned char *record) {
    uint64_t flags=0;unsigned char *entry=NULL;int fault=0;
    if(!player || !component || !record) return NULL;
    if(uics_entry_test) return uics_entry_test(player,component,record);
    if(!uics_parts_pinned || !read_local(record+UICS_RECORD_FLAGS,&flags,8)) return NULL;
    __try {entry=uics_entry_fns[(flags&UICS_RECORD_ABOVE)?1:0](player,component,record);}
    __except(GetExceptionCode()==EXCEPTION_ACCESS_VIOLATION?EXCEPTION_EXECUTE_HANDLER:EXCEPTION_CONTINUE_SEARCH) {fault=1;}
    if(fault) {InterlockedIncrement64(&uics_faults);return NULL;}
    return entry;
}
/* A require_docked part may be pressed now: no such tag, or a docking bay above the component (X4's possible). */
static int uics_part_docked(unsigned char *component,unsigned char *record) {
    int tag=0,has=0,fault=0;
    if(uics_docked_test) return uics_docked_test(component,record);
    if(!pnat_base || !pfslot_fn.tag_has || !read_local(X4B(pnat_base,UICS_REQUIRE_DOCKED_TAG),&tag,4)) return 0;
    __try {has=pfslot_fn.tag_has(record+PFSLOT_RECORD_TAGS,&tag)!=0 && !pfslot_ancestor(component,UICS_DOCK_CLASS);}
    __except(GetExceptionCode()==EXCEPTION_ACCESS_VIOLATION?EXCEPTION_EXECUTE_HANDLER:EXCEPTION_CONTINUE_SEARCH) {fault=1;}
    if(fault) {InterlockedIncrement64(&uics_faults);return 0;}
    return !has;
}
static int uics_entry_int(const unsigned char *entry,unsigned at) {int v=0;memcpy(&v,entry+at,4);return v;}
static void uics_entry_set(unsigned char *entry,unsigned at,int v) {memcpy(entry+at,&v,4);}
static int uics_part_rest(int state) {return state==3?4:state==1?2:state;}   /* where a moving part comes to rest */
/* An entry at rest in `state`: no request queued, no animation counted, no times. */
static void uics_entry_rest(unsigned char *entry,int state) {
    const double none=-1.0;
    uics_entry_set(entry,UICS_ENTRY_STATE,state);uics_entry_set(entry,UICS_ENTRY_QUEUED,0);uics_entry_set(entry,UICS_ENTRY_COUNT,0);
    memcpy(entry+UICS_ENTRY_TIMES,&none,8);memcpy(entry+UICS_ENTRY_TIMES+8,&none,8);
}
/* The press of `presser` (X4's player of the event's slot) at the apply: NULL toggled, else why not (header, parts). */
static const char *uics_part_press(unsigned char *presser,unsigned char *p1,unsigned char *component,unsigned char *record) {
    InterlockedIncrement64(&uics_part_pressed);
    if(!uics_part_docked(component,record)) {InterlockedIncrement64(&uics_part_undocked);return "undocked";}
    unsigned char *own=uics_part_entry(presser,component,record);
    unsigned char *const first=!p1?NULL:p1==presser?own:uics_part_entry(p1,component,record);   /* player 1's: X4 ends it */
    if(!own && first) {own=first;presser=p1;InterlockedIncrement64(&uics_part_p1);}   /* no entry of its own there: as player 1 */
    if(!own) {InterlockedIncrement64(&uics_part_none);return "no_entry";}
    unsigned char *const rec=first?first:own;
    int state=uics_entry_int(rec,UICS_ENTRY_STATE);
    if(state==1 || state==3) {
        if(first) {InterlockedIncrement64(&uics_part_moving);return "moving";}
        state=uics_part_rest(state);InterlockedIncrement64(&uics_part_ended);   /* nobody ends the presser's own (not reached: below) */
    }
    if(state!=2 && state!=4) {InterlockedIncrement64(&uics_part_none);return "state";}
    uics_toggle_fn toggle=uics_toggle_test?uics_toggle_test:uics_toggle_x4;
    if(!toggle) {InterlockedIncrement64(&uics_part_none);return "toggle";}
    if(own!=rec || !first) uics_entry_rest(own,state);
    int fault=0;
    __try {toggle(presser,component,record);}
    __except(GetExceptionCode()==EXCEPTION_ACCESS_VIOLATION?EXCEPTION_EXECUTE_HANDLER:EXCEPTION_CONTINUE_SEARCH) {fault=1;}
    if(fault) {InterlockedIncrement64(&uics_faults);return "fault";}
    const int now=uics_entry_int(own,UICS_ENTRY_STATE);
    if(own!=rec) {memcpy(rec+UICS_ENTRY_STATE,own+UICS_ENTRY_STATE,12);memcpy(rec+UICS_ENTRY_TIMES,own+UICS_ENTRY_TIMES,16);}
    if(own!=rec || !first) uics_entry_rest(own,uics_part_rest(now));   /* X4 ends only player 1's: the others at their end now */
    /* Every other player's entry of the part at the state it comes to rest in: whoever presses next sends it the other way. */
    for(unsigned k=1;k<=PILOT_SLOTS;k++) {
        unsigned char *const player=k==1?p1:uics_slot_player(k),*const entry=player?uics_part_entry(player,component,record):NULL;
        if(entry && entry!=rec && entry!=own) uics_entry_rest(entry,uics_part_rest(now));
    }
    InterlockedIncrement64(&uics_part_toggled);return NULL;
}
/* The connection record of a component's connection by its name, as X4's PerformCompSlotPlayerAction finds a template's:
 * the name's hash (X4's: 0x811c9dc5, then times 0x1000193 xor each byte, 64 bits) in the template's records, which are
 * in the order of their hashes. NULL none. The press's event names the part by its connection (the UI message's). */
static unsigned char *uics_part_record(unsigned char *component,const char *name) {
    uint64_t hash=0x811c9dc5u;unsigned char *template_=NULL,*begin=NULL,*end=NULL;
    for(const char *c=name;c && *c;c++) hash=hash*0x1000193u^(uint64_t)(int64_t)(signed char)*c;
    if(!component || !name || !*name || !read_local(component+UICS_TEMPLATE,&template_,8) || !template_ ||
       !read_local(template_+UICS_TEMPLATE_RECORDS,&begin,8) || !read_local(template_+UICS_TEMPLATE_RECORDS+8,&end,8) || !begin || end<begin) return NULL;
    size_t lo=0,hi=(size_t)(end-begin)/UICS_RECORD_SIZE;
    while(lo<hi) {
        const size_t mid=lo+(hi-lo)/2;uint64_t at=0;
        if(!read_local(begin+mid*UICS_RECORD_SIZE+UICS_RECORD_HASH,&at,8)) return NULL;
        if(at<hash) lo=mid+1;else hi=mid;
    }
    uint64_t found=0;
    return lo<(size_t)(end-begin)/UICS_RECORD_SIZE && read_local(begin+lo*UICS_RECORD_SIZE+UICS_RECORD_HASH,&found,8) && found==hash?begin+lo*UICS_RECORD_SIZE:NULL;
}
static unsigned char *(*uics_part_record_test)(unsigned char *,const char *);   /* tests: in place of the template's records */
/* A part's press at the apply (uics_run): slot 1 canonical, slot k only inside its own scope while it walks, so X4's toggle
 * runs on slot k's player while X4's universe player is slot k's: the PlatformTrigger events it posts there at once
 * (EventSource::PostEvent, immediate) reach the listeners on slot k's player, and MD's event_player_*_platform_trigger
 * handlers take them (their source is the universe's player inside the scope): the missions and the story copies slot
 * k owns hear its press as player 1's hear player 1's. NULL toggled, else why not ("scope": outside the slot's scope). */
static const char *uics_part_run(unsigned slot,unsigned char *component,const char *name) {
    unsigned char *const record=uics_part_record_test?uics_part_record_test(component,name):uics_part_record(component,name);
    if(!record || (slot>=2 && (pstk_scope_slot!=slot || !pfslot_walking_fpc(slot)))) {InterlockedIncrement64(&uics_stale);return record?"scope":"record";}
    const char *refused=uics_part_press(uics_slot_player(slot),uics_slot_player(1),component,record);
    InterlockedIncrement64(refused?&uics_stale:&uics_applied);
    return refused;
}
static unsigned char uics_perform(unsigned which,unsigned char *container,unsigned index) {
    uics_perform_fn original=uics_perform_test[which]?uics_perform_test[which]:
        (uics_perform_fn)(void *)uirep_stride(which?UIREP_H_CS_MULTI:UIREP_H_CS_SINGLE);
    const LONG mode=InterlockedCompareExchange(&uics_mode,0,0);
    if(mode==UICS_PASS || GetCurrentThreadId()!=uics_thread) {InterlockedIncrement64(&uics_passed);return original(container,index);}
    const uint32_t klass=uics_class(container,index,(int)which);
    uics_seen=klass;
    {unsigned char *action=klass==UICS_CLASS_CONTROL?uics_action(container,index,(int)which):NULL;int position=0;
     uics_seen_position=action && read_local(action+UICS_ACTION_POSITION,&position,4) && position>0 && position<0xffffff?position:0;}
    if(mode==UICS_PEEK) return 0;                       /* asked, not done */
    if(!klass || klass!=uics_expected) return 0;        /* another action now: nothing on any client */
    uics_ran=1;
    return klass==UICS_CLASS_CONTROL?uics_perform_seat(original,container,index,(int)which):original(container,index);
}
static unsigned char uics_perform_single(void *container,unsigned index) {return uics_perform(0,container,index);}
static unsigned char uics_perform_multi(void *container,unsigned index) {return uics_perform(1,container,index);}
/* The export through the guard's trampoline in one mode; 0 with a fault counted. */
static int uics_call(LONG mode,uint64_t component,const char *connection,uint32_t index,uint32_t expected) {
    uics_export_fn f=uics_export_test?uics_export_test:(uics_index<UIGUARD_MAX?(uics_export_fn)uiguard_tramp[uics_index]:NULL);
    const uics_slot_arg slot={component,connection};int fault=0;
    if(!f) return 0;
    uics_thread=GetCurrentThreadId();uics_seen=0;uics_seen_position=0;uics_expected=expected;uics_ran=0;
    InterlockedExchange(&uics_mode,mode);
    __try {(void)f(&slot,index);}
    __except(GetExceptionCode()==EXCEPTION_ACCESS_VIOLATION?EXCEPTION_EXECUTE_HANDLER:EXCEPTION_CONTINUE_SEARCH) {fault=1;}
    InterlockedExchange(&uics_mode,UICS_PASS);
    uics_shadow_restore();   /* a fault inside a seat's apply: the action still has its own vtable after */
    if(fault) InterlockedIncrement64(&uics_faults);
    return !fault;
}
/* The guard's refusal (its row and info line) where its group is armed, else refused here. */
static int uics_refuse(unsigned index,uint64_t *ret) {
    InterlockedIncrement64(&uics_refused);*ret=0;
    return index<uiguard_count && uiguard_selected(&uiguard_tab[index])?0:1;
}
/* Slot k's click on its own seat into its stock record (header, seat): GET_UP marked as the seat's, never the key; the
 * value carries the seat's control position (the action's +0x1c, plus one, above the low byte; 0: the pilot's seat as
 * before), so a secondary post's seat sits the slot at that post (lockstep_pilot_foot_slots.h pfslot_sit_down). */
static int uics_seat_record(void) {
    return pnat_is_live() && pstk_record_event(PSTK_ACTION,PFOOT_GET_UP,PFOOT_SEAT_CLICK|((uint32_t)(uics_seen_position?uics_seen_position+1:0)<<8));
}
/* What a peeked action of this client's slot becomes: slot k's own seat its sit-down, an allowed class the event. `ok` is
 * the caller's answer for "done" (the export's true; the Lua function's no results). */
static int uics_capture(unsigned index,uint64_t *ret,uint64_t ok,uint64_t component_id,const char *name,size_t length,unsigned action,uint32_t klass) {
    uics_last=klass;
    if(pstk_capture_slot>=2 && klass==UICS_CLASS_CONTROL) {
        const unsigned char *component=uirep_component(component_id);
        const char *term=uics_seat_term(pstk_capture_slot,klass,component);
        if(!term && uics_seat_record()) {uiguard_detail[0]=0;InterlockedIncrement64(&uics_seat_clicks);*ret=ok;return 1;}
        uics_seat_note(term?term:"record",pstk_capture_slot,component);
        return uics_refuse(index,ret);   /* no other verdict of this class for a slot 2..N */
    }
    if(!uics_verdict(pstk_capture_slot,klass)) return uics_refuse(index,ret);
    /* Slot 1 (X4's own player) on a seat of another player's ship: a secondary post while it is on foot is X4's own
     * ControlPositionAction (header, post aboard); the pilot's seat there stays refused (X4 does not see slot k's player as
     * that ship's pilot, and the seat would adopt slot k's ship; the owner's priority is G6). */
    if(pstk_capture_slot==1 && klass==UICS_CLASS_CONTROL && uics_other_slot_seat(uirep_component(component_id)) && !uics_post_aboard_ok()) {
        InterlockedIncrement64(&uics_other_seats);return uics_refuse(index,ret);
    }
    /* A slot 2..N: its ship's airlock class, or the transporter's command to a place (uics_transport_decide). */
    if(pstk_capture_slot>=2 && klass!=UICS_CLASS_TRANSPORT && !uics_slot_performs(klass) &&
       !((uics_is_part(klass) || klass==UICS_CLASS_CRATE) && pfslot_own_walking()) &&
       !uics_slot_airlock(pstk_capture_slot,klass,uirep_component(component_id))) return uics_refuse(index,ret);
    if(!length || length>UICS_NAME_MAX || action>255u) return uics_refuse(index,ret);
    unsigned char data[UIREP_REF+1+4+1+UICS_NAME_MAX];unsigned n=0;
    uirep_put_ref(data,component_id);n=UIREP_REF;
    data[n++]=(unsigned char)action;
    for(unsigned i=0;i<4;i++) data[n++]=(unsigned char)(klass>>(8*i));
    data[n++]=(unsigned char)length;memcpy(data+n,name,length);n+=(unsigned)length;
    if(!uirep_push(UICS_OP,data,n)) return uics_refuse(index,ret);
    InterlockedIncrement64(&uics_captured);*ret=ok;return 1;
}
/* A connection's name out of X4's memory: its length, 0 unreadable, empty or longer than an event carries. */
static size_t uics_name(const char *from,char name[UICS_NAME_MAX+1]) {
    size_t length=0;
    for(;from && length<=UICS_NAME_MAX;length++) {
        char c=0;
        if(!read_local(from+length,&c,1)) return 0;
        name[length]=c;
        if(!c) return length;
    }
    return 0;
}
/* A transporter terminal whose menu this client may open: slot 1's (X4's own player and its own tests), or slot k's at
 * any transporter while it walks (header, terminal: X4's own action check decides the rest). */
static int uics_slot_terminal(unsigned k,uint32_t klass,const unsigned char *component) {
    if(klass!=UICS_CLASS_TRANSPORTER || !component) return 0;
    if(k==1) return 1;
    return k>=2 && k<=PILOT_SLOTS && pfslot_own_walking();
}
/* An action this client's UI runs as X4's own (no event): the scan's start, whose only effect is the UI replay's StartScan
 * (header, scan). Any slot: the start's own tests decide at the apply. */
static int uics_local_scan(unsigned k,uint32_t klass) {return klass==UICS_CLASS_SCAN && k>=1 && k<=PILOT_SLOTS;}
/* The actions whose execute only opens a menu of this client's UI (header, bench, consoles): on_foot 1 for a console (slot 1,
 * or a walking slot 2..N), 0 for any slot. */
typedef struct {uint32_t klass;int on_foot;const char *name,*menu;} uics_menu_row;
static const uics_menu_row uics_local_menus[]={
    {UICS_CLASS_WORKBENCH,1,"ActivateInventoryWorkbenchAction","CraftingMenu"},
    {UICS_CLASS_MOD_BENCH,1,"ActivateWorkbenchAction","ShipConfigurationMenu"},
    {UICS_CLASS_INVENTORY_CONSOLE,1,"ActivateInventoryConsoleAction","InventoryTraderMenu"},
    {UICS_CLASS_MAP_CONSOLE,1,"ActivateMapConsoleAction","MapMenu"},
    {UICS_CLASS_SHIP_CONSOLE,1,"ActivateShipConsoleAction","InteractMenu"},
    {UICS_CLASS_VENTURE_CONSOLE,1,"ActivateVentureConsoleAction","MapMenu"},
    {UICS_CLASS_EDITOR_CONSOLE,1,"ActivateStationEditorConsoleAction","MapMenu"},
    {UICS_CLASS_INFO,0,"InfoAction","MapMenu"},
    {UICS_CLASS_CONTAINER_TRADE,0,"ContainerTradeAction","MapMenu"}};
#define UICS_LOCAL_MENUS (sizeof(uics_local_menus)/sizeof(*uics_local_menus))
static const uics_menu_row *uics_menu_row_of(uint32_t klass) {
    for(unsigned i=0;i<UICS_LOCAL_MENUS;i++) if(uics_local_menus[i].klass==klass) return &uics_local_menus[i];
    return NULL;
}
/* A bench or console whose menu this client may open (X4's own check of the action decides the rest, as at the terminal). */
static int uics_local_workbench(unsigned k,uint32_t klass) {
    const uics_menu_row *row=uics_menu_row_of(klass);
    if(!row || k<1 || k>PILOT_SLOTS) return 0;
    return k==1 || !row->on_foot || pfslot_own_walking();
}
/* The counter of an action run as X4's own on this client. */
static volatile LONG64 *uics_local_counter(uint32_t klass) {
    return klass==UICS_CLASS_HACK?&uics_hack_menus:klass==UICS_CLASS_SCAN?&uics_scans:uics_menu_row_of(klass)?&uics_consoles:&uics_menus;
}
static int uics_is_zone(unsigned char *component) {
    int zone=0;
    if(!component) return 0;
    if(uics_zone_test) return uics_zone_test(component);
    __try {zone=pfslot_is(component,UICS_ZONE_CLASS,0x11e8u);}
    __except(GetExceptionCode()==EXCEPTION_ACCESS_VIOLATION?EXCEPTION_EXECUTE_HANDLER:EXCEPTION_CONTINUE_SEARCH) {zone=0;InterlockedIncrement64(&uics_faults);}
    return zone;
}
/* single 0, multi 1 by the container's own perform (its vtable +0x90); -1 another kind of container. */
static int uics_container_kind(unsigned char *container) {
    unsigned char *vtable=NULL,*perform=NULL;
    if(!container || !pnat_base || !read_local(container,&vtable,8) || !vtable || !read_local(vtable+UICS_CONTAINER_PERFORM,&perform,8)) return -1;
    return perform==X4B(pnat_base,UICS_SINGLE_PERFORM)?0:perform==X4B(pnat_base,UICS_MULTI_PERFORM)?1:-1;
}
/* May this client's slot use a station's control panel (header, hack): slot 1 (X4's own player), a slot 2..N while it walks. */
static int uics_hack_may(unsigned k) {return k==1 || (k>=2 && k<=PILOT_SLOTS && pfslot_own_walking());}
/* Is the panel's type a hack, whose execute only opens the question (header, hack)? 0 unpinned, unreadable or no hack. */
static int uics_panel_ishack(uint64_t component,const char *connection) {
    uint64_t info[UICS_PANEL_INFO_BYTES/8];const uics_slot_arg slot={component,connection};int fault=0;
    if(uics_ishack_test) return uics_ishack_test(component,connection);
    if(!uics_hack_pinned || !uics_panel_info_fn || !component || !connection) return 0;
    memset(info,0,sizeof(info));
    __try {(void)uics_panel_info_fn(info,&slot);}
    __except(GetExceptionCode()==EXCEPTION_ACCESS_VIOLATION?EXCEPTION_EXECUTE_HANDLER:EXCEPTION_CONTINUE_SEARCH) {fault=1;}
    if(fault) {InterlockedIncrement64(&uics_faults);return 0;}
    return ((const unsigned char *)info)[UICS_PANEL_ISHACK]!=0;
}
/* A control panel's action asked of this client (header, hack): 1 the question, X4's own (UI); 0 refused. */
static int uics_hack_question(uint64_t component,const char *connection) {
    char name[UICS_NAME_MAX+1];
    if(uics_hack_may(pstk_capture_slot) && uics_name(connection,name) && uics_panel_ishack(component,name)) return 1;
    InterlockedIncrement64(&uics_hack_refused);return 0;
}
/* A person clicked on foot (header, talk): kept for the Lua core's frame. The last click of a frame counts. */
static uint64_t uics_talk;
static volatile LONG64 uics_talks,uics_talks_taken;
static int uics_talk_click(unsigned slot,int walking,uint32_t klass,unsigned char *action,uint64_t person) {
    unsigned char *inner=NULL;
    if(klass!=UICS_CLASS_PERSON || !person || !action || !(slot==1 || (slot>=2 && slot<=PILOT_SLOTS && walking))) return 0;
    if(!read_local(action+8,&inner,8) || !inner || uics_action_class(inner)!=UICS_CLASS_COMM) return 0;
    uics_talk=person;InterlockedIncrement64(&uics_talks);return 1;
}
static uint64_t uics_talk_take(void) {
    const uint64_t person=uics_talk;
    uics_talk=0;
    if(person) InterlockedIncrement64(&uics_talks_taken);
    return person;
}
/* The Lua global PerformAction(messageID, n) of the target system (header, instant): frame argument 0 is the lua_State. */
static int uics_action_decide(unsigned index,const uint64_t *frame,uint64_t *ret) {
    *ret=0;
    if(!uics_armed || index!=uics_action_index) return 0;
    void *L=(void *)(uintptr_t)uiguard_arg(frame,0);char name[UICS_NAME_MAX+1];
    InterlockedIncrement64(&uics_instant);
    snprintf(uiguard_detail,sizeof(uiguard_detail),"action/state");   /* how far a refused call came (the guard's row) */
    if(!uirep_capture_now() || !pstk_capturing || !L || !uics_lua_number || !uics_message_fn || !uics_details_fn) return uics_refuse(index,ret);
    const double id=uics_lua_number(L,1),number=uics_lua_number(L,2);
    snprintf(uiguard_detail,sizeof(uiguard_detail),"action/message");
    if(!(id>=1.0 && id<4294967296.0) || !(number>=1.0 && number<=256.0)) return uics_refuse(index,ret);
    unsigned char *message=NULL,*container=NULL;uics_message_details details;int fault=0;
    memset(&details,0,sizeof(details));
    __try {message=uics_message_fn((uint32_t)id);if(message) (void)uics_details_fn(&details,(uint32_t)id);}
    __except(GetExceptionCode()==EXCEPTION_ACCESS_VIOLATION?EXCEPTION_EXECUTE_HANDLER:EXCEPTION_CONTINUE_SEARCH) {fault=1;}
    if(fault) {InterlockedIncrement64(&uics_faults);return uics_refuse(index,ret);}
    if(!message || !details.component || !read_local(message+UICS_MESSAGE_CONTAINER,&container,8) || !container) return uics_refuse(index,ret);
    const int kind=uics_container_kind(container);const unsigned action=(unsigned)number-1u;
    if(kind<0) {snprintf(uiguard_detail,sizeof(uiguard_detail),"action/container");return uics_refuse(index,ret);}
    InterlockedIncrement64(&uics_peeks);
    const uint32_t klass=uics_class(container,action,kind);
    snprintf(uiguard_detail,sizeof(uiguard_detail),"action/class%x",klass);
    {unsigned char *act=klass==UICS_CLASS_CONTROL?uics_action(container,action,kind):NULL;int position=0;   /* as the peek notes it */
     uics_seen_position=act && read_local(act+UICS_ACTION_POSITION,&position,4) && position>0 && position<0xffffff?position:0;}
    if(klass==UICS_CLASS_PERSON) {
        uics_last=klass;
        return uics_talk_click(pstk_capture_slot,pstk_capture_slot>=2 && pfslot_own_walking(),klass,uics_action(container,action,kind),details.component)?1:uics_refuse(index,ret);
    }
    if(klass==UICS_CLASS_HACK && !uics_hack_question(details.component,details.connection)) {uics_last=klass;return uics_refuse(index,ret);}
    if(klass==UICS_CLASS_HACK || uics_local_scan(pstk_capture_slot,klass) || uics_local_workbench(pstk_capture_slot,klass) ||
       uics_slot_terminal(pstk_capture_slot,klass,uirep_component(details.component))) {   /* the menu or the scan's start: X4's own, this client's */
        int (*original)(void *)=uics_lua_original?uics_lua_original:(index<UIGUARD_MAX?(int(*)(void *))uiguard_tramp[index]:NULL);int results=0;
        uics_last=klass;
        if(!original) return uics_refuse(index,ret);
        __try {results=original(L);}
        __except(GetExceptionCode()==EXCEPTION_ACCESS_VIOLATION?EXCEPTION_EXECUTE_HANDLER:EXCEPTION_CONTINUE_SEARCH) {fault=1;}
        if(fault) {InterlockedIncrement64(&uics_faults);return uics_refuse(index,ret);}
        InterlockedIncrement64(uics_local_counter(klass));*ret=(uint64_t)(int64_t)results;return 1;
    }
    return uics_capture(index,ret,0,details.component,name,uics_name(details.connection,name),action,klass);
}
/* The transporter menu's TransportPlayerToTarget(UIComponentSlot target) (header, terminal): the struct by reference. */
static int uics_transport_decide(unsigned index,const uint64_t *frame,uint64_t *ret) {
    *ret=0;
    if(!uics_armed || index!=uics_transport_index) return 0;
    uics_slot_arg target={0,NULL};const unsigned k=pstk_capture_slot;
    const unsigned char *arg=(const unsigned char *)(uintptr_t)uiguard_arg(frame,0);
    if(!uirep_capture_now() || !pstk_capturing || !arg || !read_local(arg,&target,sizeof(target)) || !target.component) return uics_refuse(index,ret);
    if(k==1) {   /* X4's own player: the command itself, on every client (header, terminal) */
        /* A zone is "Use Spacesuit". Any other target the menu offers is a place to travel to (a station's dock area
         * from a docked ship, a room, back to the ship: a component and the name of its transporter connection): the
         * same command with that name, X4's own transport of its own player on every client (16 Nov). */
        if(!uics_is_zone(uirep_component(target.component))) {
            char name[UICS_NAME_MAX+1];const size_t length=target.connection?uics_name(target.connection,name):0;
            if(!length || length>UICS_NAME_MAX) return uics_refuse(index,ret);
            InterlockedIncrement64(&uics_transports);InterlockedIncrement64(&uics_travels);
            return uics_capture(index,ret,0,target.component,name,length,0,UICS_CLASS_TRANSPORT);
        }
        InterlockedIncrement64(&uics_transports);
        return uics_capture(index,ret,0,target.component,UICS_TRANSPORT_NAME,sizeof(UICS_TRANSPORT_NAME)-1,0,UICS_CLASS_TRANSPORT);
    }
    /* A walking slot 2..N and a place: the same command as slot 1's, with the transporter connection's name
     * (17 Nov; lockstep_pilot_foot_transport.h carries the slot's player at the apply). */
    if(k>=2 && k<=PILOT_SLOTS && pftr_installed && pfslot_own_walking() && !uics_is_zone(uirep_component(target.component))) {
        char name[UICS_NAME_MAX+1];const size_t length=target.connection?uics_name(target.connection,name):0;
        if(!length || length>UICS_NAME_MAX) return uics_refuse(index,ret);
        InterlockedIncrement64(&uics_transports);InterlockedIncrement64(&uics_travels);
        return uics_capture(index,ret,0,target.component,name,length,0,UICS_CLASS_TRANSPORT);
    }
    if(k<2 || k>PILOT_SLOTS || !pfslot_own_walking() || !pvehk_may(k) || !pslots[k].runtime || !uics_is_zone(uirep_component(target.component)))
        return uics_refuse(index,ret);
    InterlockedIncrement64(&uics_transports);
    return uics_capture(index,ret,0,pslots[k].runtime,UICS_TRANSPORT_NAME,sizeof(UICS_TRANSPORT_NAME)-1,0,UICS_CLASS_AIRLOCK);
}
/* ---- "Go to Ship" (header, go to) ---- */
/* X4's own player holds a control position (slot 1 sits). */
static int uics_canon_seated(void) {return uics_canon_seated_test?uics_canon_seated_test():pfslot_canon_seated();}
/* May slot k's player go to another ship this way now: on foot (slot 1: X4's player at no control position; slot k: walking,
 * the teleport module live, whose entry puts P_k into the ship's room). The capture asks it of this client's slot, the
 * apply of the event's slot (the same simulation state on every client). */
static int uics_goto_may(unsigned k,int capture) {
    if(k==1) return pslot_p1 && !uics_canon_seated();
    if(k<2 || k>PILOT_SLOTS || !ptele_armed || !ptele_installed || ptele_failed) return 0;
    return capture?pfslot_own_walking():pfslot_walking_fpc(k)!=NULL;
}
/* The export's call (header, go to): TeleportPlayerTo(UniverseID ship, bool allowcontrolling, bool instant, bool force). */
static int uics_teleport_decide(unsigned index,const uint64_t *frame,uint64_t *ret) {
    *ret=0;
    if(!uics_armed || index!=uics_teleport_index) return 0;
    const uint64_t ship=uiguard_arg(frame,0);
    const unsigned char allow=(unsigned char)uiguard_arg(frame,1),instant=(unsigned char)uiguard_arg(frame,2),force=(unsigned char)uiguard_arg(frame,3);
    uics_last=UICS_CLASS_TELEPORT;
    if(!uirep_capture_now() || !pstk_capturing || !ship || allow || !instant || !uics_goto_may(pstk_capture_slot,1)) {
        InterlockedIncrement64(&uics_goto_refused);return uics_refuse(index,ret);
    }
    unsigned char data[UIREP_REF+6+sizeof(UICS_TELEPORT_NAME)-1];unsigned n=0;
    uirep_put_ref(data,ship);n=UIREP_REF;
    data[n++]=force?1u:0u;
    for(unsigned i=0;i<4;i++) data[n++]=(unsigned char)(UICS_CLASS_TELEPORT>>(8*i));
    data[n++]=(unsigned char)(sizeof(UICS_TELEPORT_NAME)-1);memcpy(data+n,UICS_TELEPORT_NAME,sizeof(UICS_TELEPORT_NAME)-1);n+=(unsigned)(sizeof(UICS_TELEPORT_NAME)-1);
    if(!uirep_push(UICS_OP,data,n)) {InterlockedIncrement64(&uics_goto_refused);return uics_refuse(index,ret);}
    InterlockedIncrement64(&uics_captured);InterlockedIncrement64(&uics_goto_captured);*ret=1;return 1;
}
/* The apply (header, go to): X4's export, slot 1 canonical, slot k inside its scope; a slot that sits by then: stale. */
static int uics_goto_run(unsigned slot,uint64_t runtime,unsigned char force,const char **why) {
    uics_teleport_fn go=uics_teleport_test?uics_teleport_test:(uics_teleport_index<UIGUARD_MAX?(uics_teleport_fn)uiguard_tramp[uics_teleport_index]:NULL);
    int fault=0;
    if(!go || !uics_goto_may(slot,0) || (slot>=2 && pstk_scope_slot!=slot)) {
        InterlockedIncrement64(&uics_stale);InterlockedIncrement64(&uics_goto_stale);return 1;
    }
    __try {(void)go(runtime,0,1,force?1:0);}
    __except(GetExceptionCode()==EXCEPTION_ACCESS_VIOLATION?EXCEPTION_EXECUTE_HANDLER:EXCEPTION_CONTINUE_SEARCH) {fault=1;}
    if(fault) {InterlockedIncrement64(&uics_faults);*why="ui_compslot_fault";return 0;}
    InterlockedIncrement64(&uics_applied);InterlockedIncrement64(&uics_goto_applied);
    return 1;
}
static int uics_claim_decide(unsigned index,const uint64_t *frame,uint64_t *ret) {
    *ret=0;
    if(!uics_armed || index!=uics_index) return 0;
    uics_slot_arg slot={0,NULL};char name[UICS_NAME_MAX+1];size_t length=0;
    const unsigned char *arg=(const unsigned char *)(uintptr_t)uiguard_arg(frame,0);const uint64_t action=uiguard_arg(frame,1)&0xffffffffu;
    if(!uirep_capture_now() || !pstk_capturing || !arg || !read_local(arg,&slot,sizeof(slot)) || !slot.component || !slot.connection || action>255u)
        return uics_refuse(index,ret);
    for(;length<=UICS_NAME_MAX;length++) {
        char c=0;
        if(!read_local(slot.connection+length,&c,1)) return uics_refuse(index,ret);
        name[length]=c;
        if(!c) break;
    }
    if(!length || length>UICS_NAME_MAX) return uics_refuse(index,ret);
    /* The class, asked of X4 itself: the export as a peek (nothing is performed). */
    InterlockedIncrement64(&uics_peeks);
    if(!uics_call(UICS_PEEK,slot.component,name,(uint32_t)action,0)) return uics_refuse(index,ret);
    if(uics_seen==UICS_CLASS_HACK && !uics_hack_question(slot.component,name)) {uics_last=uics_seen;return uics_refuse(index,ret);}
    if(uics_seen==UICS_CLASS_HACK || uics_local_scan(pstk_capture_slot,uics_seen) || uics_local_workbench(pstk_capture_slot,uics_seen) ||
       uics_slot_terminal(pstk_capture_slot,uics_seen,uirep_component(slot.component))) {   /* the menu or the scan's start: X4's own, this client's */
        const uint32_t klass=uics_seen;
        uics_last=klass;
        if(!uics_call(UICS_PASS,slot.component,name,(uint32_t)action,0)) return uics_refuse(index,ret);
        InterlockedIncrement64(uics_local_counter(klass));*ret=1;return 1;
    }
    return uics_capture(index,ret,1,slot.component,name,length,(unsigned)action,uics_seen);
}
/* The question's Yes: StartControlPanelHack(UIComponentSlot *target, const char *paneltypeid) (header, hack). The event:
 * the panel's reference, 0, the class, the connection's name, then the type's id (length, bytes). */
static int uics_hack_decide(unsigned index,const uint64_t *frame,uint64_t *ret) {
    *ret=0;
    if(!uics_armed || index!=uics_hack_index) return 0;
    uics_slot_arg target={0,NULL};char name[UICS_NAME_MAX+1],type[UICS_TYPE_MAX+1];size_t length=0,typed=0;
    const unsigned char *arg=(const unsigned char *)(uintptr_t)uiguard_arg(frame,0);
    const char *kind=(const char *)(uintptr_t)uiguard_arg(frame,1);
    if(!uirep_capture_now() || !pstk_capturing || !arg || !read_local(arg,&target,sizeof(target)) || !target.component || !target.connection || !kind ||
       !uics_hack_may(pstk_capture_slot)) {InterlockedIncrement64(&uics_hack_refused);return uics_refuse(index,ret);}
    length=uics_name(target.connection,name);
    for(;typed<=UICS_TYPE_MAX;typed++) {
        char c=0;
        if(!read_local(kind+typed,&c,1)) {typed=0;break;}
        type[typed]=c;
        if(!c) break;
    }
    if(!length || !typed || typed>UICS_TYPE_MAX) {InterlockedIncrement64(&uics_hack_refused);return uics_refuse(index,ret);}
    unsigned char data[UIREP_REF+6+UICS_NAME_MAX+1+UICS_TYPE_MAX];unsigned n=0;
    uirep_put_ref(data,target.component);n=UIREP_REF;
    data[n++]=0;
    for(unsigned i=0;i<4;i++) data[n++]=(unsigned char)(UICS_CLASS_HACK>>(8*i));
    data[n++]=(unsigned char)length;memcpy(data+n,name,length);n+=(unsigned)length;
    data[n++]=(unsigned char)typed;memcpy(data+n,type,typed);n+=(unsigned)typed;
    uics_last=UICS_CLASS_HACK;
    if(!uirep_push(UICS_OP,data,n)) {InterlockedIncrement64(&uics_hack_refused);return uics_refuse(index,ret);}
    InterlockedIncrement64(&uics_captured);InterlockedIncrement64(&uics_hack_captured);return 1;
}
static int uics_event_ok(unsigned slot,unsigned op,const unsigned char *data,unsigned n,const char **why) {
    (void)op;
    if(!uics_armed || n<UIREP_REF+1+4+1+1u || data[UIREP_REF+5]<1 || data[UIREP_REF+5]>UICS_NAME_MAX || n<UIREP_REF+6u+data[UIREP_REF+5]) {
        *why="ui_compslot";return 0;
    }
    uint32_t klass=0;for(unsigned i=0;i<4;i++) klass|=(uint32_t)data[UIREP_REF+1+i]<<(8*i);
    const unsigned at=UIREP_REF+6u+data[UIREP_REF+5];   /* a hack: the type's id follows the name */
    if(klass==UICS_CLASS_HACK?(n<at+2u || data[at]<1 || data[at]>UICS_TYPE_MAX || n!=at+1u+data[at]):n!=at) {*why="ui_compslot";return 0;}
    if(!uics_verdict(slot,klass)) {*why="ui_compslot_class";return 0;}   /* a class this build does not let the slot use */
    return 1;
}
/* The apply: slot 1 canonical, slot k in its scope (uirep_run_native). */
/* A crate opened by slot k (header, crate): its own vfunc 905 with slot k's player, slot 1 canonical, slot k while it walks in
 * its own scope only. NULL opened, else why not (counted stale: nothing on any client). */
static volatile LONG64 uics_crate_applied,uics_crate_stale;
static void (*uics_crate_open_test)(unsigned char *crate,unsigned char *player);   /* tests: in place of X4's 84b190 */
static const char *uics_crate_run(unsigned slot,unsigned char *crate) {
    unsigned char *vtable=NULL,*open=NULL,*player=NULL,*data[2]={NULL,NULL};uint64_t wares=0,money=0;int fault=0;const char *why=NULL;
    if(slot<1 || slot>PILOT_SLOTS || (slot>=2 && (pstk_scope_slot!=slot || !pfslot_walking_fpc(slot)))) why="scope";
    else if(!crate || !pnat_base || !read_local(crate,&vtable,8) || !vtable || !read_local(vtable+8u*UICS_CRATE_OPEN_SLOT,&open,8) ||
            open<pnat_base || X4RB(pnat_base,open)!=UICS_CRATE_OPEN) why="crate";   /* gone, or no crate now */
    else if(!read_local(crate+UICS_CRATE_WARES,&wares,8) || !read_local(crate+UICS_CRATE_MONEY,&money,8) ||
            !read_local(crate+UICS_CRATE_DATA,data,16) || (!wares && !money && data[0]==data[1])) why="empty";   /* opened before */
    else if(!(player=uics_slot_player(slot))) why="player";
    if(why) {InterlockedIncrement64(&uics_stale);InterlockedIncrement64(&uics_crate_stale);return why;}
    __try {
        if(uics_crate_open_test) uics_crate_open_test(crate,player);
        else ((void (*)(unsigned char *,unsigned char *))(void *)open)(crate,player);
    }
    __except(GetExceptionCode()==EXCEPTION_ACCESS_VIOLATION?EXCEPTION_EXECUTE_HANDLER:EXCEPTION_CONTINUE_SEARCH) {fault=1;}
    if(fault) {InterlockedIncrement64(&uics_faults);InterlockedIncrement64(&uics_crate_stale);return "fault";}
    InterlockedIncrement64(&uics_applied);InterlockedIncrement64(&uics_crate_applied);
    return NULL;
}
/* A placed bomb's action of slot k: X4's own perform as slot k's player, in its scope only (outside it: nothing anywhere). */
static volatile LONG64 uics_bomb_applied,uics_bomb_stale;
static int uics_bomb_run(unsigned slot,uint64_t runtime,const char *name,unsigned action,uint32_t klass,const char **why) {
    if(pstk_scope_slot!=slot) {InterlockedIncrement64(&uics_stale);InterlockedIncrement64(&uics_bomb_stale);return 1;}
    if(!uics_call(UICS_APPLY,runtime,name,action,klass)) {*why="ui_compslot_fault";return 0;}
    InterlockedIncrement64(uics_ran?&uics_applied:&uics_stale);InterlockedIncrement64(uics_ran?&uics_bomb_applied:&uics_bomb_stale);
    return 1;
}
static int uics_run(unsigned slot,const unsigned char *data,const char **why) {
    uint64_t runtime=0;unsigned char *component=NULL;char name[UICS_NAME_MAX+1];uint32_t klass=0;
    const int resolved=uirep_resolve(data,&runtime,&component);
    if(resolved<0) {*why="ui_ref_mismatch";return 0;}
    if(!resolved) {InterlockedIncrement64(&uics_stale);return 1;}
    for(unsigned i=0;i<4;i++) klass|=(uint32_t)data[UIREP_REF+1+i]<<(8*i);
    const unsigned length=data[UIREP_REF+5];
    memcpy(name,data+UIREP_REF+6,length);name[length]=0;
    if(klass==UICS_CLASS_HACK) {
        /* The question's Yes (header, hack): X4's export, which hacks as X4's player: slot 1's canonically, slot k's in
         * its scope. A slot 2..N that no longer walks, or outside its scope, does nothing on any client. */
        void (*hack)(const void *,const char *)=uics_hack_test?uics_hack_test:
            (uics_hack_index<UIGUARD_MAX?(void(*)(const void *,const char *))uiguard_tramp[uics_hack_index]:NULL);
        const unsigned typed=data[UIREP_REF+6+length];char type[UICS_TYPE_MAX+1];int fault=0;
        const uics_slot_arg target={runtime,name};
        memcpy(type,data+UIREP_REF+7+length,typed);type[typed]=0;
        if(!hack || (slot>=2 && (pstk_scope_slot!=slot || !pfslot_walking_fpc(slot)))) {InterlockedIncrement64(&uics_stale);InterlockedIncrement64(&uics_hack_stale);return 1;}
        __try {hack(&target,type);}
        __except(GetExceptionCode()==EXCEPTION_ACCESS_VIOLATION?EXCEPTION_EXECUTE_HANDLER:EXCEPTION_CONTINUE_SEARCH) {fault=1;}
        if(fault) {InterlockedIncrement64(&uics_faults);*why="ui_compslot_fault";return 0;}
        InterlockedIncrement64(&uics_applied);InterlockedIncrement64(&uics_hack_applied);
        return 1;
    }
    if(klass==UICS_CLASS_TELEPORT) return uics_goto_run(slot,runtime,data[UIREP_REF],why);   /* "Go to Ship" (header, go to) */
    if(slot>=2 && klass==UICS_CLASS_TRANSPORT) {
        /* A walking slot's travel to a place: X4's own export in the slot's scope (its player is X4's player there),
         * the event it posts is noted as the slot's (lockstep_pilot_foot_transport.h). Never a zone: a slot's
         * spacesuit is the airlock class below. */
        void (*transport)(const void *)=uics_transport_test?uics_transport_test:
            (uics_transport_index<UIGUARD_MAX?(void(*)(const void *))uiguard_tramp[uics_transport_index]:NULL);
        const uics_slot_arg target={runtime,name};int fault=0;
        if(!transport || !pftr_installed || uics_is_zone(component) || !pfslot_walking_fpc(slot) || pstk_scope_slot!=slot) {InterlockedIncrement64(&uics_stale);return 1;}
        pftr_note(slot,runtime);
        __try {transport(&target);}
        __except(GetExceptionCode()==EXCEPTION_ACCESS_VIOLATION?EXCEPTION_EXECUTE_HANDLER:EXCEPTION_CONTINUE_SEARCH) {fault=1;}
        if(fault) {InterlockedIncrement64(&uics_faults);*why="ui_compslot_fault";return 0;}
        InterlockedIncrement64(&uics_applied);
        return 1;
    }
    if(slot>=2 && uics_slot_performs(klass)) return uics_bomb_run(slot,runtime,name,data[UIREP_REF],klass,why);
    if(klass==UICS_CLASS_CRATE) {(void)uics_crate_run(slot,component);return 1;}   /* (header, crate) */
    if(uics_is_part(klass)) {
        /* A part pressed (header, parts): slot 1 canonical, slot k while it walks, in its scope only (outside it: nothing). */
        /* Not X4's export: a part's action is its UI message's (the crosshair's), which the export's container does not
         * hold; the record by the connection's name, the toggle on it (uics_part_press). */
        (void)uics_part_run(slot,component,name);
        return 1;
    }
    if(slot>=2) {   /* never X4's action for another player than its own: the slot's way out is the death module's */
        InterlockedIncrement64(uics_slot_airlock(slot,klass,component) && pvehk_ask(slot,stats.issued)?&uics_applied:&uics_stale);
        return 1;
    }
    if(klass==UICS_CLASS_TRANSPORT) {   /* slot 1's "Use Spacesuit": X4's export, its eject (header, terminal) */
        void (*transport)(const void *)=uics_transport_test?uics_transport_test:
            (uics_transport_index<UIGUARD_MAX?(void(*)(const void *))uiguard_tramp[uics_transport_index]:NULL);
        const int zone=uics_is_zone(component);
        const uics_slot_arg target={runtime,zone?"":name};int fault=0;   /* a place: its transporter connection's name */
        if(!transport) {InterlockedIncrement64(&uics_stale);return 1;}
        if(!zone) pftr_note(1,runtime);   /* slot 1's own travel: its event is not a slot's (lockstep_pilot_foot_transport.h) */
        __try {transport(&target);}
        __except(GetExceptionCode()==EXCEPTION_ACCESS_VIOLATION?EXCEPTION_EXECUTE_HANDLER:EXCEPTION_CONTINUE_SEARCH) {fault=1;}
        if(fault) {InterlockedIncrement64(&uics_faults);*why="ui_compslot_fault";return 0;}
        InterlockedIncrement64(&uics_applied);
        if(zone) pveh_allow(stats.issued);   /* the walking pass may adopt the suit */
        return 1;
    }
    if(!uics_call(UICS_APPLY,runtime,name,data[UIREP_REF],klass)) {*why="ui_compslot_fault";return 0;}
    InterlockedIncrement64(uics_ran?&uics_applied:&uics_stale);
    /* Slot 1's player is about to be in another vehicle: the walking pass may adopt it (lockstep_pilot_death.h). */
    /* ...except at a post of another player's ship (header, post aboard): no new ship for slot 1 there; its own stays its
     * own and the walking pass knows the post (lockstep_pilot_foot.h pfoot_post_other). */
    if(uics_ran && slot==1 && klass==UICS_CLASS_CONTROL && uics_other_slot_seat(component)) {InterlockedIncrement64(&uics_posts_aboard);return 1;}
    if(uics_ran && slot==1 && (klass==UICS_CLASS_AIRLOCK || klass==UICS_CLASS_CONTROL)) pveh_allow(stats.issued);
    return 1;
}
/* At the arming (gate.ui_compslot, after the replay and the guard's table are there, before the first tick). */
static int uics_arm(void) {
    if(uics_armed) return 1;
    if(!uirep_armed) return uirep_refuse("compslot_needs_replay");
    uics_index=UINT_MAX;
    for(unsigned i=0;i<uiguard_count && i<UIGUARD_MAX;i++)
        if(uiguard_tab[i].kind==UIGUARD_FFI && uiguard_tab[i].name && !strcmp(uiguard_tab[i].name,"PerformCompSlotPlayerAction")) {uics_index=i;break;}
    if(uics_index==UINT_MAX) return uirep_refuse("compslot_guard_entry");
    if(!uiguard_claim(uics_index,uics_claim_decide)) {uics_index=UINT_MAX;return uirep_refuse(uiguard_claim_why);}
    /* The target system's instant action (header): with its two functions pinned; without them the guard keeps refusing it. */
    uics_action_index=UINT_MAX;
    if(pnat_base && hash_ok(X4B(pnat_base,UICS_MESSAGE),UICS_MESSAGE_SIZE,UICS_MESSAGE_SHA) && hash_ok(X4B(pnat_base,UICS_DETAILS),UICS_DETAILS_SIZE,UICS_DETAILS_SHA)) {
        uics_message_fn=(unsigned char *(*)(uint32_t))(void *)(X4B(pnat_base,UICS_MESSAGE));
        uics_details_fn=(uics_message_details *(*)(uics_message_details *,uint32_t))(void *)(X4B(pnat_base,UICS_DETAILS));
        for(unsigned i=0;i<uiguard_count && i<UIGUARD_MAX;i++)
            if(uiguard_tab[i].kind==UIGUARD_LUA && uiguard_tab[i].name && !strcmp(uiguard_tab[i].name,"PerformAction")) {uics_action_index=i;break;}
        if(uics_action_index!=UINT_MAX && !uiguard_claim(uics_action_index,uics_action_decide)) uics_action_index=UINT_MAX;
    }
    /* The transporter menu's way out (header, terminal). */
    uics_transport_index=UINT_MAX;
    for(unsigned i=0;i<uiguard_count && i<UIGUARD_MAX;i++)
        if(uiguard_tab[i].kind==UIGUARD_FFI && uiguard_tab[i].name && !strcmp(uiguard_tab[i].name,"TransportPlayerToTarget")) {uics_transport_index=i;break;}
    if(uics_transport_index!=UINT_MAX && !uiguard_claim(uics_transport_index,uics_transport_decide)) uics_transport_index=UINT_MAX;
    uics_menus=uics_transports=0;uics_scans=0;uics_consoles=0;
    /* "Go to Ship" (header, go to). */
    uics_teleport_index=UINT_MAX;
    for(unsigned i=0;i<uiguard_count && i<UIGUARD_MAX;i++)
        if(uiguard_tab[i].kind==UIGUARD_FFI && uiguard_tab[i].name && !strcmp(uiguard_tab[i].name,"TeleportPlayerTo")) {uics_teleport_index=i;break;}
    if(uics_teleport_index!=UINT_MAX && !uiguard_claim(uics_teleport_index,uics_teleport_decide)) uics_teleport_index=UINT_MAX;
    uics_goto_captured=uics_goto_refused=uics_goto_applied=uics_goto_stale=0;
    /* A station's control panel (header, hack): the question's Yes, with the execute and the panel query pinned. */
    uics_hack_index=UINT_MAX;
    uics_hack_pinned=pnat_base && hash_ok(X4B(pnat_base,UICS_HACK_EXECUTE),UICS_HACK_EXECUTE_SIZE,UICS_HACK_EXECUTE_SHA) &&
        hash_ok(X4B(pnat_base,UICS_PANEL_INFO),UICS_PANEL_INFO_SIZE,UICS_PANEL_INFO_SHA);
    uics_panel_info_fn=uics_hack_pinned?(void *(*)(void *,const void *))(void *)(X4B(pnat_base,UICS_PANEL_INFO)):NULL;
    if(uics_hack_pinned)
        for(unsigned i=0;i<uiguard_count && i<UIGUARD_MAX;i++)
            if(uiguard_tab[i].kind==UIGUARD_FFI && uiguard_tab[i].name && !strcmp(uiguard_tab[i].name,"StartControlPanelHack")) {uics_hack_index=i;break;}
    if(uics_hack_index!=UINT_MAX && !uiguard_claim(uics_hack_index,uics_hack_decide)) uics_hack_index=UINT_MAX;
    uics_hack_menus=uics_hack_refused=uics_hack_captured=uics_hack_applied=uics_hack_stale=0;uics_bomb_applied=uics_bomb_stale=0;uics_crate_applied=uics_crate_stale=0;
    /* Slot 1's seat at the apply (header, crosshair). */
    uics_seat_pinned=pnat_base && hash_ok(X4B(pnat_base,UICS_CONTROL_POSSIBLE),UICS_CONTROL_POSSIBLE_SIZE,UICS_CONTROL_POSSIBLE_SHA) &&
        hash_ok(X4B(pnat_base,UICS_CONTROL_EXECUTE),UICS_CONTROL_EXECUTE_SIZE,UICS_CONTROL_EXECUTE_SHA);
    uics_seat_forced=uics_seat_plain=0;uics_shadow_action=NULL;
    /* Parts (header, parts): with the switch and the execute, the toggle and both lookups pinned; else the class stays refused. */
    uics_parts_pinned=pnat_base && hash_ok(X4B(pnat_base,UICS_TRIGGER_EXECUTE),UICS_TRIGGER_EXECUTE_SIZE,UICS_TRIGGER_EXECUTE_SHA) &&
        hash_ok(X4B(pnat_base,UICS_PART_TOGGLE),UICS_PART_TOGGLE_SIZE,UICS_PART_TOGGLE_SHA) &&
        hash_ok(X4B(pnat_base,UICS_PART_ENTRY),UICS_PART_ENTRY_SIZE,UICS_PART_ENTRY_SHA) &&
        hash_ok(X4B(pnat_base,UICS_PART_ENTRY_ABOVE),UICS_PART_ENTRY_ABOVE_SIZE,UICS_PART_ENTRY_ABOVE_SHA);
    if(uics_parts_pinned) {
        uics_toggle_x4=(uics_toggle_fn)(void *)(X4B(pnat_base,UICS_PART_TOGGLE));
        uics_entry_fns[0]=(uics_entry_fn)(void *)(X4B(pnat_base,UICS_PART_ENTRY));uics_entry_fns[1]=(uics_entry_fn)(void *)(X4B(pnat_base,UICS_PART_ENTRY_ABOVE));
    }
    uics_parts_on=uics_parts_wanted && uics_parts_pinned;
    uics_part_pressed=uics_part_toggled=uics_part_moving=uics_part_ended=uics_part_undocked=uics_part_none=uics_part_p1=0;
    uics_captured=uics_refused=uics_applied=uics_stale=uics_passed=uics_peeks=uics_faults=0;uics_last=0;uics_seat_clicks=0;uics_instant=0;uics_talk=0;uics_talks=uics_talks_taken=0;
    InterlockedExchange(&uics_mode,UICS_PASS);uics_on=1;uics_armed=1;return 1;
}
static int uics_status(char *out,size_t capacity) {
    int n=snprintf(out,capacity," compslot=%d:%d:%lld:%lld:%lld:%lld:%lld last=%x seat=%lld:%lld:%lld instant=%d:%lld terminal=%d:%lld:%lld hack=%d:%lld:%lld:%lld:%lld:%lld bombs=%lld:%lld other_seats=%lld",uics_on,
        uics_index<UIGUARD_MAX && uiguard_claimed[uics_index] && uiguard_claim_by[uics_index]==uics_claim_decide,(long long)uics_captured,
        (long long)uics_refused,(long long)uics_applied,(long long)uics_stale,(long long)uics_passed,uics_last,(long long)uics_seat_clicks,(long long)uics_seat_forced,(long long)uics_seat_plain,
        uics_action_index<UIGUARD_MAX && uiguard_claimed[uics_action_index] && uiguard_claim_by[uics_action_index]==uics_action_decide,(long long)uics_instant,
        uics_transport_index<UIGUARD_MAX && uiguard_claimed[uics_transport_index] && uiguard_claim_by[uics_transport_index]==uics_transport_decide,
        (long long)uics_menus,(long long)uics_transports,
        uics_hack_index<UIGUARD_MAX && uiguard_claimed[uics_hack_index] && uiguard_claim_by[uics_hack_index]==uics_hack_decide,
        (long long)uics_hack_menus,(long long)uics_hack_refused,(long long)uics_hack_captured,(long long)uics_hack_applied,(long long)uics_hack_stale,
        (long long)uics_bomb_applied,(long long)uics_bomb_stale,(long long)uics_other_seats);
    if(n>0 && (size_t)n<capacity)
        n+=snprintf(out+n,capacity-(size_t)n," goto=%d:%lld:%lld:%lld:%lld",
            uics_teleport_index<UIGUARD_MAX && uiguard_claimed[uics_teleport_index] && uiguard_claim_by[uics_teleport_index]==uics_teleport_decide,
            (long long)uics_goto_captured,(long long)uics_goto_refused,(long long)uics_goto_applied,(long long)uics_goto_stale);
    if(n>0 && (size_t)n<capacity) n+=snprintf(out+n,capacity-(size_t)n," posts_aboard=%lld talk=%lld:%lld scans=%lld consoles=%lld crates=%lld:%lld",(long long)uics_posts_aboard,(long long)uics_talks,(long long)uics_talks_taken,(long long)uics_scans,(long long)uics_consoles,(long long)uics_crate_applied,(long long)uics_crate_stale);
    if(n>0 && (size_t)n<capacity) n+=snprintf(out+n,capacity-(size_t)n," parts=%d:%lld:%lld:%lld:%lld:%lld:%lld:%lld",uics_parts_on,(long long)uics_part_pressed,(long long)uics_part_toggled,
        (long long)uics_part_moving,(long long)uics_part_ended,(long long)uics_part_undocked,(long long)uics_part_none,(long long)uics_part_p1);
    return n>0 && (size_t)n<capacity?n:0;
}
