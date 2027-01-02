#include "nwnx.hpp"

#include "API/CAppManager.hpp"
#include "API/CNWSCreature.hpp"
#include "API/CNWSCreatureStats.hpp"
#include "API/CServerExoApp.hpp"
#include "API/CNWSCombatRound.hpp"
#include "API/CNWRules.hpp"
#include "API/CNWCCMessageData.hpp"
#include "API/CNWSPlaceable.hpp"
#include "API/CNWSItem.hpp"
#include "API/CItemRepository.hpp"
#include "API/CPathfindInformation.hpp"
#include "API/CNWSArea.hpp"
#include "API/CNWSModule.hpp"
#include "API/CNWSInventory.hpp"
#include "API/CNWBaseItemArray.hpp"
#include "API/CNWBaseItem.hpp"
#include "API/CNWFeat.hpp"
#include "API/CServerAIMaster.hpp"
#include "API/CTwoDimArrays.hpp"
#include "API/CNWSAreaOfEffectObject.hpp"
#include "API/CNWSDoor.hpp"
#include "API/CGameEffect.hpp"
#include "API/CNWSTrigger.hpp"
#include "API/CNWSEffectListHandler.hpp"
#include "API/CNWSItemPropertyHandler.hpp"
#include "API/CNWItemProperty.hpp"
#include "External/subprocess.hpp"
#include "API/CNWSPlayer.hpp"
#include "API/CNWSStore.hpp"
#include <list>
#include <cmath>
#include <dlfcn.h>
#include <unordered_map>
#include <array>
#include <deque>
#include "API/CExoLinkedListInternal.hpp"
#include "API/CNWSScriptVar.hpp"
#include "API/CNWSScriptVarTable.hpp"
#include "API/NWSVMachineUtils.hpp"
#include "API/CServerExoAppInternal.hpp"
#include "API/CNetLayer.hpp"
#include "API/CNetLayerPlayerInfo.hpp"
#include "API/CNetLayerWindow.hpp"
#include "API/CServerInfo.hpp"
#include "API/CNWSFaction.hpp"
#include "API/CFactionManager.hpp"
#include <vector>
#include <unordered_set>
#include "API/CNWSMessage.hpp"
#include "API/CVirtualMachine.hpp"
#include "API/CNWSVirtualMachineCommands.hpp"
#include "API/CNWSPlayerInventoryGUI.hpp"
#include "API/CExoLinkedListNode.hpp"
#include "API/CNWSObjectActionNode.hpp"
#include "API/CLastUpdateObject.hpp"
#include "API/C2DA.hpp"
#include "API/CNWLevelStats.hpp"
#include "API/CWorldTimer.hpp"
#include "API/CServerAIEventNode.hpp"
#include <algorithm>
#include <chrono>
#include <cstring>
#include <cerrno>
#include <sys/socket.h>
#include <sys/ioctl.h>
#include <sched.h>
#include <atomic>
#include <memory>
#include "External/httplib.h"
#include "API/CExoResMan.hpp"
#include "API/CResRef.hpp"
#include "API/CNWVisibilityNode.hpp"
#include "API/CLoopingVisualEffect.hpp"
#include "API/CNWSpell.hpp"
#include "API/CNWSpellArray.hpp"
#include <atomic>
#include <future>
#include <thread>


using namespace NWNXLib;
using namespace NWNXLib::API;

// The item local that marks a use quickened ("Quickened item uses", below).
// Up here, outside the namespace, because the grenade wait swap inside it
// reads it too.
static CExoString s_sQuickenedUse = "QUICKENED_USE";


namespace Risenholm
{

static bool s_AddItemCastSpellGrenadeAction;

// ---------------------------------------------------------------------------
// AI update list trimming
// ---------------------------------------------------------------------------
//
// CServerAIMaster::UpdateState walks every object in every one of its five AI
// lists once per server frame and calls the object's AIUpdate. For an idle
// placeable -- no queued actions, no applied effects -- CNWSPlaceable::AIUpdate
// returns after a handful of field checks, and CNWSItem::AIUpdate does nothing
// at all unless the item carries an applied effect (both read straight from
// the 8193.37 disassembly: the placeable checks m_lQueuedActions then
// m_appliedEffects.num, the item checks only m_appliedEffects.num). The cost
// is the visit itself. With the ~45,000 placeables and the tens of thousands of
// items this module keeps in those lists, the 2026-09 dev profile put
// AIUpdatePlaceable at 68 ms per wall second with nobody online and 120 ms
// with one player, and AIUpdateItem at 21 ms -- roughly 28 ns a visit, every
// frame, forever.
//
// So: objects that cannot need the visit are kept out of the lists. Static
// placeables (34,785 of the 45,039 placed in this module) can never queue an
// action or run a script, and a non-static one with no heartbeat script that
// is not die-when-empty passes the same idle test AIUpdate itself uses, so
// both are removed as they are added to an area.
// Items are taken out as they are constructed. Both are put back the moment something
// arrives that AIUpdate would have to process: an applied effect
// (CNWSObject::ApplyEffect), a queued action (this file's CNWSObject::AddAction
// hook further down, and the CNWSObject::AddActionToFront hook below), or a
// heartbeat script set on one that had none. Membership is tracked by the engine's own
// m_nAILevel: RemoveObject sets it to -1, AddObject treats anything other than
// -1 as "already listed", so -1 is exactly "in no list".
//
// TrimAILists (exported below) sweeps the lists once for anything that reached
// them by another route -- CopyArea instances, objects created before the
// hooks saw them -- and is meant to be called from OnModuleLoad.
//
// Switches, each default on, so the start-up script can turn them off one at a
// time (NWNX_RISENHOLM_TRIM_AI_IDLE_PLACEABLES=n) to test against stock
// behaviour. Until 2027-01-02 each was default off, in the NWNX Optimizations
// style, and turned on by the start-up script:
//   NWNX_RISENHOLM_TRIM_AI_STATIC_PLACEABLES   static placeables
//   NWNX_RISENHOLM_TRIM_AI_IDLE_PLACEABLES     idle non-static placeables
//   NWNX_RISENHOLM_TRIM_AI_ITEMS               items without effects
//   NWNX_RISENHOLM_TRIM_AI_IDLE_DOORS          doors with no heartbeat script, actions, or effects
//   NWNX_RISENHOLM_TRIM_AI_IDLE_TRIGGERS       triggers with no heartbeat script or actions
// The state of each is logged once when the plugin loads.
//
// Doors share the placeable's idle test exactly (CNWSDoor::AIUpdate returns at
// once when m_sScripts[5], the heartbeat slot, is empty and there are no
// actions and no effects). Triggers have no early-out at all: every one of
// them does the world-time arithmetic and a heartbeat check every frame, though
// enter and exit detection is done by the moving creature, not here. Both from
// the 8193.37 decompilation.

struct TrimAISwitches
{
    bool bStaticPlaceables;
    bool bIdlePlaceables;
    bool bItems;
    bool bIdleDoors;
    bool bIdleTriggers;

    bool Any() const { return bStaticPlaceables || bIdlePlaceables || bItems || bIdleDoors || bIdleTriggers; }
};

static const TrimAISwitches& GetTrimAISwitches()
{
    static const TrimAISwitches s_switches = []() -> TrimAISwitches
    {
        TrimAISwitches c;
        c.bStaticPlaceables = Config::Get<bool>("TRIM_AI_STATIC_PLACEABLES", true);
        c.bIdlePlaceables   = Config::Get<bool>("TRIM_AI_IDLE_PLACEABLES", true);
        c.bItems            = Config::Get<bool>("TRIM_AI_ITEMS", true);
        c.bIdleDoors        = Config::Get<bool>("TRIM_AI_IDLE_DOORS", true);
        c.bIdleTriggers     = Config::Get<bool>("TRIM_AI_IDLE_TRIGGERS", true);

        LOG_INFO("AI update list trimming: static placeables %s, idle placeables %s, items %s, idle doors %s, idle triggers %s",
                 c.bStaticPlaceables ? "on" : "off", c.bIdlePlaceables ? "on" : "off", c.bItems ? "on" : "off",
                 c.bIdleDoors ? "on" : "off", c.bIdleTriggers ? "on" : "off");

        return c;
    }();

    return s_switches;
}

// Read (and so logged) at plugin load rather than on the first object.
static const bool s_bTrimAISwitchesLogged = (GetTrimAISwitches(), true);

static bool TrimAIListsEnabled()
{
    return GetTrimAISwitches().Any();
}

static bool GetIsIdleForAIList(CNWSObject *pObject)
{
    return pObject->m_appliedEffects.num == 0 &&
           pObject->m_lQueuedActions.m_pcExoLinkedListInternal->m_nCount == 0;
}

// m_sScripts slot of the placeable OnHeartbeat script (EVENT_SCRIPT_PLACEABLE_ON_HEARTBEAT is 9004).
static constexpr int PLACEABLE_SCRIPT_HEARTBEAT = 4;

static bool GetIsTrimmablePlaceable(CNWSObject *pObject)
{
    auto *pPlaceable = Utils::AsNWSPlaceable(pObject);

    if (!pPlaceable || !GetIsIdleForAIList(pObject)) return false;
    if (pPlaceable->m_bStaticObject) return GetTrimAISwitches().bStaticPlaceables;
    if (!GetTrimAISwitches().bIdlePlaceables) return false;

    // Non-static: the same test CNWSPlaceable::AIUpdate itself applies before
    // deciding it has nothing to do -- it returns at once when the heartbeat
    // script slot is empty, the action queue is empty, no effect is applied,
    // and m_bDieWhenEmpty is off (8193.37 disassembly, offsets 0x418, 0x100,
    // 0x150, 0x4fc). Containers are left in as well: there are 29 of them and
    // their open/close bookkeeping is not worth reasoning about for the gain.
    //
    // A script that later assigns a heartbeat to one of these with
    // SetEventScript puts it back (s_TrimEventScriptHook below). Nothing in
    // the module did that on 2027-01-01; pw_oh_* scripts only ever CLEAR
    // placeable heartbeats.
    return pPlaceable->m_sScripts[PLACEABLE_SCRIPT_HEARTBEAT].IsEmpty() &&
           !pPlaceable->m_bDieWhenEmpty &&
           !pPlaceable->m_bHasInventory;
}

static bool GetIsTrimmableItem(CNWSObject *pObject)
{
    return GetTrimAISwitches().bItems &&
           pObject->m_nObjectType == Constants::ObjectType::Item &&
           pObject->m_appliedEffects.num == 0;
}

// Door heartbeat slot: EVENT_SCRIPT_DOOR_ON_HEARTBEAT is 10005, slot 5.
static constexpr int DOOR_SCRIPT_HEARTBEAT = 5;
// Trigger heartbeat slot: EVENT_SCRIPT_TRIGGER_ON_HEARTBEAT is 7000, slot 0.
static constexpr int TRIGGER_SCRIPT_HEARTBEAT = 0;

static bool GetIsTrimmableDoor(CNWSObject *pObject)
{
    auto *pDoor = Utils::AsNWSDoor(pObject);

    return pDoor && GetTrimAISwitches().bIdleDoors && GetIsIdleForAIList(pObject) &&
           pDoor->m_sScripts[DOOR_SCRIPT_HEARTBEAT].IsEmpty();
}

static bool GetIsTrimmableTrigger(CNWSObject *pObject)
{
    auto *pTrigger = Utils::AsNWSTrigger(pObject);

    return pTrigger && GetTrimAISwitches().bIdleTriggers && GetIsIdleForAIList(pObject) &&
           pTrigger->m_sScripts[TRIGGER_SCRIPT_HEARTBEAT].IsEmpty();
}

static bool GetIsTrimmable(CNWSObject *pObject)
{
    return GetIsTrimmablePlaceable(pObject) || GetIsTrimmableItem(pObject) ||
           GetIsTrimmableDoor(pObject) || GetIsTrimmableTrigger(pObject);
}

static void RestoreToAIList(CNWSObject *pObject)
{
    if (pObject->m_nAILevel != -1) return;

    switch (pObject->m_nObjectType)
    {
        case Constants::ObjectType::Item:
        case Constants::ObjectType::Placeable:
        case Constants::ObjectType::Door:
        case Constants::ObjectType::Trigger:
            break;
        default:
            return;
    }

    Globals::AppManager()->m_pServerExoApp->GetServerAIMaster()->AddObject(pObject, 0);
}

// Items: taken out right after construction, which is where the engine adds
// them (the CNWSItem constructor ends with an AddObject at level 0). Hooking
// CServerAIMaster::AddObject itself is not an option: its five-byte prologue is
// a compare and a short conditional jump, which the hook engine refuses to
// relocate -- funchook_prepare asserts at plugin load. The constructor has an
// ordinary prologue. NWNX does not list constructors in Functions.hpp, so the
// address comes from the exported symbol.
static Hooks::Hook s_TrimItemCtorHook = []() -> Hooks::Hook
{
    void *pCtor = dlsym(RTLD_DEFAULT, "_ZN8CNWSItemC1Ej");

    if (!pCtor)
    {
        LOG_ERROR("CNWSItem constructor symbol not found; item AI list trimming is off");
        return nullptr;
    }

    return Hooks::HookFunction(pCtor,
        (void*)+[](CNWSItem *pItem, uint32_t nObjectId) -> void
        {
            s_TrimItemCtorHook->CallOriginal<void>(pItem, nObjectId);

            CNWSObject *pObject = pItem;

            if (TrimAIListsEnabled() && pObject->m_nAILevel != -1 && GetIsTrimmableItem(pObject))
                Globals::AppManager()->m_pServerExoApp->GetServerAIMaster()->RemoveObject(pObject);
        }, Hooks::Order::Earliest);
}();

// Rain shelters (2026-10-22). The module keeps each area's shelters from its
// placeables, worked out from the placeables.2da rows that shelter (the
// module's pw_inc_shslots and scripts/gen_shelters.py), and needs telling
// when one is put in an area or taken out: nothing in the engine or in
// NWNX_Events tells a script that, and 70 of the module's scripts make
// placeables. So a placeable whose appearance is one of those named by
// SetShelterAppearances sets SHELTER_LIVE_DIRTY on its area as it comes and
// goes, a local the module reads when it next wants the area's shelters.
// Set here, with no script run, since a town loads hundreds of placeables.
static std::unordered_set<uint16_t> s_ShelterAppearances;
static bool ShelterMarksSuppressed();

static void MarkShelterChanged(CNWSPlaceable *pPlaceable, CNWSArea *pArea)
{
    if (!pArea || s_ShelterAppearances.empty() || ShelterMarksSuppressed()) return;
    if (!s_ShelterAppearances.count(pPlaceable->m_nAppearance)) return;

    CExoString sVar("SHELTER_LIVE_DIRTY");
    pArea->m_ScriptVars.SetInt(sVar, 1);
}

// Static placeables: out as soon as they are placed. The static flag is read
// from the GIT in LoadPlaceable, which CNWSArea::LoadPlaceables calls before
// AddToArea, so it is set by the time this runs.
static Hooks::Hook s_TrimPlaceableAddToAreaHook = Hooks::HookFunction(&CNWSPlaceable::AddToArea,
    +[](CNWSPlaceable *pPlaceable, CNWSArea *pArea, float fX, float fY, float fZ, BOOL bRunScripts) -> void
    {
        s_TrimPlaceableAddToAreaHook->CallOriginal<void>(pPlaceable, pArea, fX, fY, fZ, bRunScripts);

        if (TrimAIListsEnabled() && pPlaceable->m_nAILevel != -1 && GetIsTrimmablePlaceable(pPlaceable))
            Globals::AppManager()->m_pServerExoApp->GetServerAIMaster()->RemoveObject(pPlaceable);

        MarkShelterChanged(pPlaceable, pArea);
    }, Hooks::Order::Earliest);

// The other half: a placeable leaving its area, destroyed or otherwise. The
// area is read before the original, which clears it.
static Hooks::Hook s_ShelterPlaceableRemoveHook = Hooks::HookFunction(&CNWSPlaceable::RemoveFromArea,
    +[](CNWSPlaceable *pPlaceable) -> void
    {
        CNWSArea *pArea = pPlaceable->GetArea();
        s_ShelterPlaceableRemoveHook->CallOriginal<void>(pPlaceable);
        MarkShelterChanged(pPlaceable, pArea);
    }, Hooks::Order::Earliest);

static Hooks::Hook s_TrimDoorAddToAreaHook = Hooks::HookFunction(&CNWSDoor::AddToArea,
    +[](CNWSDoor *pDoor, CNWSArea *pArea, float fX, float fY, float fZ, BOOL bRunScripts) -> void
    {
        s_TrimDoorAddToAreaHook->CallOriginal<void>(pDoor, pArea, fX, fY, fZ, bRunScripts);

        if (pDoor->m_nAILevel != -1 && GetIsTrimmableDoor(pDoor))
            Globals::AppManager()->m_pServerExoApp->GetServerAIMaster()->RemoveObject(pDoor);
    }, Hooks::Order::Earliest);

static Hooks::Hook s_TrimTriggerAddToAreaHook = Hooks::HookFunction(&CNWSTrigger::AddToArea,
    +[](CNWSTrigger *pTrigger, CNWSArea *pArea, float fX, float fY, float fZ, BOOL bRunScripts) -> void
    {
        s_TrimTriggerAddToAreaHook->CallOriginal<void>(pTrigger, pArea, fX, fY, fZ, bRunScripts);

        if (pTrigger->m_nAILevel != -1 && GetIsTrimmableTrigger(pTrigger))
            Globals::AppManager()->m_pServerExoApp->GetServerAIMaster()->RemoveObject(pTrigger);
    }, Hooks::Order::Earliest);

// Back in before anything AIUpdate would have to service.
static Hooks::Hook s_TrimApplyEffectHook = Hooks::HookFunction(&CNWSObject::ApplyEffect,
    +[](CNWSObject *pObject, CGameEffect *pEffect, BOOL bLoadingGame, BOOL bInitialApplication) -> void
    {
        if (TrimAIListsEnabled())
            RestoreToAIList(pObject);

        s_TrimApplyEffectHook->CallOriginal<void>(pObject, pEffect, bLoadingGame, bInitialApplication);
    }, Hooks::Order::Earliest);

// The action queue has a second way in. CNWSObject::AddAction adds at the
// back, and the AddAction hook further down puts a trimmed object back for
// it. CNWSObject::AddActionToFront adds at the front, and until 2027-01-01
// nothing here watched it. PlayAnimation goes that way: it clears the queue
// and puts its action at the front (ExecuteCommandPlayAnimation at 0x6d1183:
// ClearAllActions, then AddActionToFront), where ActionPlayAnimation goes to
// AddAction at 0x6d0b58 (8193.37 disassembly). So a trimmed placeable told to
// PlayAnimation kept the action in its queue for good, in no list, and
// nothing ever ran it. That is why production set TRIM_AI_IDLE_PLACEABLES to
// n in September 2026 ("this seems to stop transition placeables working"):
// a trapdoor's pw_ou_trapdoor opens it with PlayAnimation at the first use,
// and lets a creature through at the next only if GetIsOpen, which it never
// was. It is also the state animation that never played on the Dredgers'
// hull breach, for which dev set the switch to n on 2026-10-07.
// ActionPlayAnimation worked all along, which hid the cause.
//
// Reproduced and fixed on dev 2027-01-01 with that switch on: PlayAnimation
// on a placeable made idle left its Animation field at 0 for 14 s, and with
// this hook it changed within a second. The trapdoor likewise on 2027-01-02,
// on throwaway servers side by side: used twice by a creature, it stayed
// shut without this hook, and with it opened at the first use, let the
// creature through at the second, and shut itself 30 s later.
//
// That leaves no way into a queue from outside it unwatched. Of the other
// script commands that call AddActionToFront, DoDoorAction and JumpToObject
// act only for a creature, and PlayAnimation on a door sets its state at once
// with no action. The other callers of CExoLinkedListInternal's four inserts
// that touch an action queue are AddActionAfterFront, which only
// CNWSCreature's equip and unequip use, and RunActions and
// AIActionPlayAnimation, which run only for an object that is in a list
// already (from the same disassembly, by listing every caller).
static Hooks::Hook s_TrimAddActionToFrontHook = Hooks::HookFunction(&CNWSObject::AddActionToFront,
    +[](CNWSObject *thisPtr, uint32_t nActionId, uint16_t nGroupId, uint32_t nParamType1, void *pParameter1, uint32_t nParamType2, void *pParameter2,
               uint32_t nParamType3, void *pParameter3, uint32_t nParamType4, void *pParameter4, uint32_t nParamType5, void *pParameter5, uint32_t nParamType6, void *pParameter6,
               uint32_t nParamType7, void *pParameter7, uint32_t nParamType8, void *pParameter8, uint32_t nParamType9, void *pParameter9, uint32_t nParamType10, void *pParameter10,
               uint32_t nParamType11, void *pParameter11, uint32_t nParamType12, void *pParameter12) -> void
    {
        if (TrimAIListsEnabled())
            RestoreToAIList(thisPtr);

        s_TrimAddActionToFrontHook->CallOriginal<void>(thisPtr, nActionId, nGroupId,
                                                       nParamType1, pParameter1, nParamType2, pParameter2, nParamType3, pParameter3,
                                                       nParamType4, pParameter4, nParamType5, pParameter5, nParamType6, pParameter6,
                                                       nParamType7, pParameter7, nParamType8, pParameter8, nParamType9, pParameter9,
                                                       nParamType10, pParameter10, nParamType11, pParameter11, nParamType12, pParameter12);
    }, Hooks::Order::Earliest);

// A heartbeat script given to a placeable, door, or trigger that had none
// ends its idleness too, and nothing else would put it back: on dev
// (2027-01-01) a heartbeat set on a trimmed placeable had not run once 14 s
// later. GetEventScript and SetEventScript are one command
// (ExecuteCommandEventScriptManagement), which writes the script slot in
// place, so there is no setter to hook: the object, its first argument, is
// read off the stack and put back, as s_SetItemStackSizeHook does, and looked
// at again once the command has run.
static Hooks::Hook s_TrimEventScriptHook = Hooks::HookFunction(&CNWSVirtualMachineCommands::ExecuteCommandEventScriptManagement,
    +[](CNWSVirtualMachineCommands *pThis, int32_t nCommandId, int32_t nParameters) -> int32_t
    {
        if (!TrimAIListsEnabled())
            return s_TrimEventScriptHook->CallOriginal<int32_t>(pThis, nCommandId, nParameters);

        ObjectID oidObject = Constants::OBJECT_INVALID;

        if (!g_pVirtualMachine->StackPopObject(&oidObject))
            return Constants::VMError::StackUnderflow;

        if (!g_pVirtualMachine->StackPushObject(oidObject))
            return Constants::VMError::StackOverflow;

        auto nResult = s_TrimEventScriptHook->CallOriginal<int32_t>(pThis, nCommandId, nParameters);

        if (auto *pObject = Utils::AsNWSObject(Utils::GetGameObject(oidObject)))
        {
            if (pObject->m_nAILevel == -1 && !GetIsTrimmable(pObject))
                RestoreToAIList(pObject);
        }

        return nResult;
    }, Hooks::Order::Earliest);



// ---------------------------------------------------------------------------
// Idle creature AI throttling
// ---------------------------------------------------------------------------
//
// CNWSCreature::AIUpdate has no short path for a VERY_LOW creature. Every visit
// runs the world-time bookkeeping, UpdateEffectList, RunActions, a walkmesh
// ComputeHeight, ComputeAIState, UpdateTrapCheck, and the combat and
// attack-of-opportunity timers (Ghidra decompilation of 8193.37, ~nwserver-re/
// export/game/CNWSCreature.c). Only perception is spaced out for VERY_LOW, and
// that is done inside SpawnInHeartbeatPerception, not by skipping the call.
// With the placeables and items trimmed, the 1,142 creatures placed in this
// module's areas, nearly all of them standing in areas with nobody in them, are
// the largest remaining per-frame cost of the AI master.
//
// The function measures the world time elapsed since its previous visit
// (m_nLastUpdateCalendarDay / TimeOfDay) and advances every timer by that
// delta, so visiting an idle creature less often is safe for the timers: an
// effect expires and a heartbeat fires on the next visit, late by at most the
// frames skipped (about 0.3 s at a divisor of 20 and 70 fps). Nothing else is
// lost: the creature is at VERY_LOW, has no queued actions, is not in combat,
// and its area holds no player. The moment a player enters, the engine bumps
// the area's m_nPlayersInArea and raises the creature to LOW
// (CNWSArea::IncrementPlayersInArea), and both conditions stop the skip on
// the very next frame.
//
// Switch: NWNX_RISENHOLM_IDLE_CREATURE_AI_DIVISOR (integer, default 0 = off).
// A value of N visits each qualifying creature once every N frames, staggered
// by object id so the work spreads evenly across frames.

static int GetIdleCreatureAIDivisor()
{
    static const int s_nDivisor = []() -> int
    {
        int n = Config::Get<int>("IDLE_CREATURE_AI_DIVISOR", 0);
        LOG_INFO("Idle creature AI throttling: %s (divisor %d)", n > 1 ? "on" : "off", n);
        return n > 1 ? n : 0;
    }();

    return s_nDivisor;
}

static const bool s_bIdleCreatureAILogged = (GetIdleCreatureAIDivisor(), true);

// Counted in the AI master so every creature in a frame sees the same value.
static uint32_t s_nAIFrame = 0;

static Hooks::Hook s_IdleCreatureFrameHook = Hooks::HookFunction(&CServerAIMaster::UpdateState,
    +[](CServerAIMaster *pAIMaster) -> void
    {
        s_nAIFrame++;
        s_IdleCreatureFrameHook->CallOriginal<void>(pAIMaster);
    }, Hooks::Order::Earliest);

static bool GetIsIdleCreatureForAI(CNWSCreature *pCreature)
{
    if (pCreature->m_bPlayerCharacter) return false;
    if (pCreature->m_nAILevel != 0) return false;   // VERY_LOW only
    if (pCreature->m_bCombatState) return false;
    if (pCreature->m_lQueuedActions.m_pcExoLinkedListInternal->m_nCount != 0) return false;

    auto *pArea = pCreature->GetArea();
    return pArea && pArea->m_nPlayersInArea == 0;
}

static Hooks::Hook s_IdleCreatureAIUpdateHook = Hooks::HookFunction(Functions::_ZN12CNWSCreature8AIUpdateEv,
    (void*)+[](CNWSCreature *pCreature) -> void
    {
        int nDivisor = GetIdleCreatureAIDivisor();

        if (nDivisor && GetIsIdleCreatureForAI(pCreature) && (s_nAIFrame + pCreature->m_idSelf) % nDivisor != 0)
            return;

        s_IdleCreatureAIUpdateHook->CallOriginal<void>(pCreature);
    }, Hooks::Order::Earliest);

// ---------------------------------------------------------------------------
// Item AI throttling
// ---------------------------------------------------------------------------
//
// CNWSItem::AIUpdate is nothing but UpdateEffectList for an item that has
// applied effects (decompilation: it returns at once otherwise). Items with no
// effects are already kept out of the lists by TRIM_AI_ITEMS; the ~3,900 in
// this module that do carry effects were still walking their effect lists
// every frame, the largest remaining per-object cost after the creature
// throttle. Visiting them every Nth frame only makes an expiring effect on an
// item late by at most N frames. Switch: NWNX_RISENHOLM_ITEM_AI_DIVISOR
// (integer, default 0 = off).
static int GetItemAIDivisor()
{
    static const int s_nDivisor = []() -> int
    {
        int n = Config::Get<int>("ITEM_AI_DIVISOR", 0);
        LOG_INFO("Item AI throttling: %s (divisor %d)", n > 1 ? "on" : "off", n);
        return n > 1 ? n : 0;
    }();

    return s_nDivisor;
}

static const bool s_bItemAILogged = (GetItemAIDivisor(), true);

static Hooks::Hook s_ItemAIUpdateHook = Hooks::HookFunction(Functions::_ZN8CNWSItem8AIUpdateEv,
    (void*)+[](CNWSItem *pItem) -> void
    {
        int nDivisor = GetItemAIDivisor();

        if (nDivisor && (s_nAIFrame + pItem->m_idSelf) % nDivisor != 0)
            return;

        s_ItemAIUpdateHook->CallOriginal<void>(pItem);
    }, Hooks::Order::Earliest);


// ---------------------------------------------------------------------------
// NWNX_RISENHOLM_ON_REPOSITORY_MOVE_BEFORE/_AFTER: an item dragged into or
// within a bag
//
// BEFORE is signalled when an item is dragged into an item container, or from
// one slot of it to another, before the engine does anything, with the same
// OBJECT_SELF and ITEM as AFTER below. NWNX_Events_SkipEvent refuses the move
// the way the engine refuses one itself -- it tells the client the move is
// cancelled, which puts the item back where it was dragged from, and fails
// the action -- so nothing has been taken from anywhere yet and nothing can be
// lost. This is the safe place to keep an item out of a bag. Skipping
// NWNX_ON_INVENTORY_ADD_ITEM_BEFORE is not: CNWSItem::AcquireItem removes the
// item from where it was before it calls AddItem, and if that fails it just
// returns, leaving the item in neither place. The Scroll Case uses this to
// refuse anything that is not a scroll (pw_inc_scrlcase.nss).
//
// The cancel's BOOL says which inventory panel the client restores the item
// to: FALSE the player's own, TRUE the other-inventory panel of whatever else
// it came from, such as a chest being looted. The engine's own refusals (the
// feedback 0xf6 path, 0x4a4a4c) set it the same way: TRUE when the item's
// owner is neither the mover nor nothing.
//
// Dragging an item from one slot of a bag to another is
// CNWSCreature::AIActionRepositoryMove, which calls CItemRepository::MoveItem
// and nothing else -- no AddItem, no RemoveItem -- so the Events plugin's
// NWNX_ON_INVENTORY_ADD/REMOVE_ITEM never fire for it, and neither does any
// script event. The Scroll Case window (pw_inc_scrlcase.nss) mirrors its
// case's layout slot for slot, and needs to hear of it.
//
// So after the action, if the item ended up inside an item container, this
// signals NWNX_RISENHOLM_ON_REPOSITORY_MOVE_AFTER through the Events plugin,
// for a script subscribed with NWNX_Events_SubscribeEvent:
//
//     OBJECT_SELF = the container
//     ITEM        = the item moved (event data, an object id string)
//
// The same action also carries an item from the creature's own inventory
// into a bag (through AddItem, which the Events plugin does see), so that
// signals here too. So does dropping an item onto a matching stack in the
// bag, which merges it in and destroys it -- the item is gone by the time
// this looks, but the stack it joined has grown. A move the engine refused
// leaves the item where it was, outside the container, and a move out to
// the creature's own inventory has no container, so neither signals.
//
// The action's parameters, read from the disassembly (nwserver 8193.37): 0 is
// the item, 1 the container it goes into (INVALID for the creature's own
// inventory), 2 and 3 its x and y. They are read before the original runs:
// the node belongs to the action queue.
// ---------------------------------------------------------------------------

static_assert(offsetof(CNWSObjectActionNode, m_pParameter) == 0x38, "CNWSObjectActionNode layout changed");

// CNWSObject::ACTION_FAILED, read from the binary's .rodata (0xb42038, 8193.37):
// ACTION_IN_PROGRESS is 1, ACTION_COMPLETE 2, ACTION_FAILED 3. NWNXLib does
// not declare them.
static constexpr uint32_t ACTION_FAILED = 3;

// Set by the Events plugin's NWNX_EVENT_SIGNAL_EVENT_SKIPPED broadcast, which
// it sends synchronously at the end of every signal, before the broadcast
// that signalled it returns.
static bool s_bRepositoryMoveSkipped = false;

static auto s_idRepositoryMoveSkipped = MessageBus::Subscribe("NWNX_EVENT_SIGNAL_EVENT_SKIPPED",
    [](const std::vector<std::string> &message)
    {
        if (message.size() == 2 && message[0] == "NWNX_RISENHOLM_ON_REPOSITORY_MOVE_BEFORE")
            s_bRepositoryMoveSkipped = message[1] == "1";
    });

static Hooks::Hook s_RepositoryMoveHook = Hooks::HookFunction(&CNWSCreature::AIActionRepositoryMove,
    +[](CNWSCreature *pCreature, CNWSObjectActionNode *pNode) -> uint32_t
    {
        auto oidItem      = static_cast<ObjectID>(pNode->m_pParameter[0]);
        auto oidContainer = static_cast<ObjectID>(pNode->m_pParameter[1]);

        auto *pServer = Globals::AppManager()->m_pServerExoApp;

        {
            auto *pItem      = pServer->GetItemByGameObjectID(oidItem);
            auto *pContainer = pServer->GetItemByGameObjectID(oidContainer);

            if (pItem && pContainer && pContainer->m_pItemRepository)
            {
                s_bRepositoryMoveSkipped = false;

                MessageBus::Broadcast("NWNX_EVENT_PUSH_EVENT_DATA", {"ITEM", Utils::ObjectIDToString(oidItem)});
                MessageBus::Broadcast("NWNX_EVENT_SIGNAL_EVENT", {"NWNX_RISENHOLM_ON_REPOSITORY_MOVE_BEFORE", Utils::ObjectIDToString(oidContainer)});

                if (s_bRepositoryMoveSkipped)
                {
                    // The item's top-level owner: its possessor, or the
                    // possessor of the bag it is in.
                    ObjectID oidOwner = pItem->m_oidPossessor;

                    if (auto *pOwnerItem = pServer->GetItemByGameObjectID(oidOwner))
                        oidOwner = pOwnerItem->m_oidPossessor;

                    if (auto *pPlayer = pServer->GetClientObjectByObjectId(pCreature->m_idSelf))
                    {
                        pServer->GetNWSMessage()->SendServerToPlayerInventory_RepositoryMoveCancel(pPlayer->m_nPlayerID, oidItem,
                            oidOwner != pCreature->m_idSelf && oidOwner != Constants::OBJECT_INVALID);
                    }

                    return ACTION_FAILED;
                }
            }
        }

        auto nResult = s_RepositoryMoveHook->CallOriginal<uint32_t>(pCreature, pNode);

        auto *pItem      = pServer->GetItemByGameObjectID(oidItem);
        auto *pContainer = pServer->GetItemByGameObjectID(oidContainer);

        if (pContainer && pContainer->m_pItemRepository && (!pItem || pItem->m_oidPossessor == oidContainer))
        {
            MessageBus::Broadcast("NWNX_EVENT_PUSH_EVENT_DATA", {"ITEM", Utils::ObjectIDToString(oidItem)});
            MessageBus::Broadcast("NWNX_EVENT_SIGNAL_EVENT", {"NWNX_RISENHOLM_ON_REPOSITORY_MOVE_AFTER", Utils::ObjectIDToString(oidContainer)});
        }

        return nResult;
    });


// ---------------------------------------------------------------------------
// RunScript ON_REMOVED when the host creature is destroyed
// ---------------------------------------------------------------------------
//
// An EffectRunScript's removal script is run by
// CNWSEffectListHandler::OnRemoveRunScript, synchronously and with the host as
// OBJECT_SELF, but only when the effect goes through
// CNWSObject::RemoveEffect/RemoveEffectById. Destroying the host takes neither
// path: ~CNWSObject frees each CGameEffect directly. So DestroyObject, corpse
// decay and the spawn sweep all drop every RunScript effect on a creature
// without its ON_REMOVED, and whatever the module cleans up there leaks.
// (8193.37 disassembly, 2026-09-23.)
//
// Found on production 2026-09-23. pw_rs_provoke lives on the provoked NPC,
// and its ON_REMOVED is the only thing that removes the PERMANENT beam it put
// on the provoker. When the NPC was destroyed, the player kept a beam pointing
// at nothing, visible only to them, and saved into their .bic. The same
// mechanism leaked pw_rs_retal and pw_rs_dr_custom SQL rows keyed by the dead
// creature, and pw_rs_tele entries in the area's telegraph list.
//
// This removes every RunScript effect through RemoveEffectById at the start of
// ~CNWSCreature. The creature is still whole there and still in the object
// table, so ON_REMOVED sees a valid OBJECT_SELF. Anything the script queues on
// the creature itself (DelayCommand, AssignCommand to it) dies with it; queue
// on the module instead, as pw_rs_provoke does. All 58 ON_REMOVED branches in
// the module were audited against this on 2026-09-23.
//
// Deliberately not done:
//  - Player characters. Their effects are saved to the .bic and reapplied at
//    login, and OnApplyRunScript skips the ON_APPLIED script when it is loading
//    a save (its bLoadingGame argument), so firing ON_REMOVED at logout would
//    unbalance every apply/remove pair.
//  - Inside the area and module destructors and module unload, where the
//    engine is emptying containers a script could add to. DestroyArea is NOT
//    such a case: it queues an ordinary destroy for each creature in the area
//    first, so those creatures come through the normal path and their scripts
//    do run, after DestroyArea has returned. Verified on the dev server
//    2026-09-23 with a chicken carrying a logging RunScript effect: DestroyObject
//    and DestroyArea both ran ON_REMOVED with a valid OBJECT_SELF, and nothing
//    ran with the switch off.
//  - Creatures that are not in the object table, such as a temporary one built
//    to read a character file. Module scripts must not run against those.
//  - Placeables, doors and other object types. Creatures only, for now.
//
// Switch: NWNX_RISENHOLM_RUNSCRIPT_REMOVE_ON_DESTROY (bool, default false).

static bool GetRunScriptRemoveOnDestroy()
{
    static const bool s_bOn = []() -> bool
    {
        bool b = Config::Get<bool>("RUNSCRIPT_REMOVE_ON_DESTROY", false);
        LOG_INFO("RunScript ON_REMOVED on creature destruction: %s", b ? "on" : "off");
        return b;
    }();

    return s_bOn;
}

static const bool s_bRunScriptRemoveOnDestroyLogged = (GetRunScriptRemoveOnDestroy(), true);

// Depth of the teardown contexts (area destructor, module destructor, module
// unload) in which no removal script may run. They can nest.
static int s_nRunScriptRemoveSuppressed = 0;

// No shelter marks while an area or the module is being torn down: there is
// nothing left to tell.
static bool ShelterMarksSuppressed()
{
    return s_nRunScriptRemoveSuppressed > 0;
}

static void RemoveRunScriptEffectsBeforeDestroy(CNWSCreature *pCreature)
{
    if (!GetRunScriptRemoveOnDestroy() || s_nRunScriptRemoveSuppressed > 0)
        return;

    if (pCreature->m_bPlayerCharacter)
        return;

    if (Utils::GetGameObject(pCreature->m_idSelf) != static_cast<CGameObject*>(pCreature))
        return;

    // Ids first, as the RemoveEffect command does: a removal script may itself
    // remove other effects, and RemoveEffectById on an id that is already gone
    // finds nothing and does nothing. Linked effects share an id, so one call
    // takes the whole link, as a script RemoveEffect would.
    //
    // A removal script may also APPLY effects to the creature it is leaving.
    // pw_mod_aoemanage runs its AoE script on ON_REMOVED, and pw_aoem_provoke
    // used to answer by putting a fresh Provoke on the dying host, whose
    // ON_APPLIED hung a new beam on the player. A single pass never saw that
    // effect, so ~CNWSObject freed it without a handler and the beam stayed on
    // the player for good: the stuck Provoke beams on production (2026-09-29,
    // reproduced on dev). So sweep again until a pass finds nothing new, with
    // a cap against a script that re-applies on every removal.
    std::unordered_set<uint64_t> seen;
    auto &effects = pCreature->m_appliedEffects;

    for (int nPass = 0; nPass < 8; nPass++)
    {
        std::vector<uint64_t> ids;

        for (int32_t i = 0; i < effects.num; i++)
        {
            auto *pEffect = effects.element[i];
            if (pEffect && pEffect->m_nType == Constants::EffectTrueType::RunScript && !seen.count(pEffect->m_nID))
                ids.push_back(pEffect->m_nID);
        }

        if (ids.empty())
            return;

        for (uint64_t id : ids)
        {
            seen.insert(id);
            pCreature->RemoveEffectById(id);
        }
    }

    LOG_WARNING("RunScript effects kept reappearing on %x while it was destroyed; gave up after 8 passes", pCreature->m_idSelf);
}

// None of these are in NWNX's function table, so the addresses come from the
// exported symbols, as the item constructor hook above does it. All four have
// an ordinary push/mov prologue the hook engine can relocate.
static Hooks::Hook HookByName(const char *sSymbol, void *pHandler)
{
    void *pTarget = dlsym(RTLD_DEFAULT, sSymbol);

    if (!pTarget)
    {
        LOG_ERROR("%s not found; RunScript ON_REMOVED on creature destruction is off", sSymbol);
        return nullptr;
    }

    return Hooks::HookFunction(pTarget, pHandler, Hooks::Order::Earliest);
}

static Hooks::Hook s_RunScriptCreatureDtorHook;
static Hooks::Hook s_RunScriptAreaDtorHook;
static Hooks::Hook s_RunScriptModuleDtorHook;
static Hooks::Hook s_RunScriptUnloadModuleHook;

static const bool s_bRunScriptRemoveOnDestroyHooked = []() -> bool
{
    s_RunScriptCreatureDtorHook = HookByName("_ZN12CNWSCreatureD1Ev",
        (void*)+[](CNWSCreature *pCreature) -> void
        {
            RemoveRunScriptEffectsBeforeDestroy(pCreature);
            s_RunScriptCreatureDtorHook->CallOriginal<void>(pCreature);
        });

    s_RunScriptAreaDtorHook = HookByName("_ZN8CNWSAreaD1Ev",
        (void*)+[](CNWSArea *pArea) -> void
        {
            s_nRunScriptRemoveSuppressed++;
            s_RunScriptAreaDtorHook->CallOriginal<void>(pArea);
            s_nRunScriptRemoveSuppressed--;
        });

    s_RunScriptModuleDtorHook = HookByName("_ZN10CNWSModuleD1Ev",
        (void*)+[](CNWSModule *pModule) -> void
        {
            s_nRunScriptRemoveSuppressed++;
            s_RunScriptModuleDtorHook->CallOriginal<void>(pModule);
            s_nRunScriptRemoveSuppressed--;
        });

    s_RunScriptUnloadModuleHook = HookByName("_ZN21CServerExoAppInternal12UnloadModuleEv",
        (void*)+[](CServerExoAppInternal *pApp) -> int32_t
        {
            s_nRunScriptRemoveSuppressed++;
            int32_t bRet = s_RunScriptUnloadModuleHook->CallOriginal<int32_t>(pApp);
            s_nRunScriptRemoveSuppressed--;
            return bRet;
        });

    return true;
}();



// ---------------------------------------------------------------------------
// Native effect-list queries
// ---------------------------------------------------------------------------
//
// pw_inc_effect walks an object's effect list from NWScript for questions the
// base game has no command for: "is there an effect with this tag", "is there
// one whose string parameter N is X", "remove every effect with this tag".
// Each step of such a walk is two VM calls (GetNextEffect plus the accessor),
// a few microseconds a piece, and a buffed character carries dozens of
// effects, so a single question costs on the order of 100 us and the attack
// and damage handlers ask several per hit. The same loop in C++ over
// m_appliedEffects is a microsecond. Semantics match the script versions:
// tags compare exactly, and removal goes through CNWSObject::RemoveEffectById
// with the ids collected first, which is what the RemoveEffect command does.

static CNWSObject *ExtractNWSObject(ArgumentStack &args)
{
    return Utils::AsNWSObject(Utils::GetGameObject(args.extract<ObjectID>()));
}

NWNX_EXPORT ArgumentStack GetHasEffectByTag(ArgumentStack&& args)
{
    auto *pObject = ExtractNWSObject(args);
    const auto sTag = args.extract<std::string>();

    if (!pObject) return 0;

    const CExoString cTag(sTag.c_str());
    auto &effects = pObject->m_appliedEffects;

    for (int32_t i = 0; i < effects.num; i++)
    {
        if (effects.element[i] && effects.element[i]->m_sCustomTag == cTag)
            return 1;
    }

    return 0;
}

NWNX_EXPORT ArgumentStack GetHasEffectWithStringParam(ArgumentStack&& args)
{
    auto *pObject = ExtractNWSObject(args);
    const auto nIndex = args.extract<int32_t>();
    const auto sValue = args.extract<std::string>();

    if (!pObject || nIndex < 0 || nIndex > 5) return 0;

    const CExoString cValue(sValue.c_str());
    auto &effects = pObject->m_appliedEffects;

    for (int32_t i = 0; i < effects.num; i++)
    {
        if (effects.element[i] && effects.element[i]->m_sParamString[nIndex] == cValue)
            return 1;
    }

    return 0;
}

NWNX_EXPORT ArgumentStack RemoveEffectsByTag(ArgumentStack&& args)
{
    auto *pObject = ExtractNWSObject(args);
    const auto sTag = args.extract<std::string>();

    if (!pObject) return 0;

    const CExoString cTag(sTag.c_str());
    std::vector<uint64_t> aIds;
    auto &effects = pObject->m_appliedEffects;

    for (int32_t i = 0; i < effects.num; i++)
    {
        if (effects.element[i] && effects.element[i]->m_sCustomTag == cTag)
            aIds.push_back(effects.element[i]->m_nID);
    }

    int32_t nRemoved = 0;

    for (uint64_t nId : aIds)
    {
        if (pObject->RemoveEffectById(nId))
            nRemoved++;
    }

    return nRemoved;
}

// Give the temporary effects on an object that carry a tag a new length of
// time from now, where they are.
//
// An aura gives each ally in it a bonus that lasts a little longer than its
// own pulse, so that an ally it can no longer reach loses the bonus by
// itself. To keep the bonus going, each pulse took it off and put the same
// one on again: for every ally, every pulse, an effect removed and one
// applied, each with its NWNX events and the module's handler for them, and
// the creature's figures worked out afresh. This gives the effects already
// there their time again instead, so nothing is removed, applied, or sent.
//
// The expiry is worked out as CNWSObject::ApplyEffect works it out: the world
// time now, plus the duration as days and a time of day.
// CNWSObject::UpdateEffectList compares each temporary effect's expiry with
// the time at every update and keeps nothing of its own about it, so a later
// expiry is simply a later end (both read from the 8193.37 decompile).
//
// The effects of one link share an id, and all of them are given the time,
// tagged or not. A duration of 0 or less changes nothing, and only counts.
// Returns how many temporary effects carry the tag or are linked to one that
// does.
NWNX_EXPORT ArgumentStack ExtendEffectsByTag(ArgumentStack&& args)
{
    auto *pObject = ExtractNWSObject(args);
    const auto sTag = args.extract<std::string>();
    const auto fDuration = args.extract<float>();

    if (!pObject) return 0;

    const CExoString cTag(sTag.c_str());
    std::vector<uint64_t> aIds;
    auto &effects = pObject->m_appliedEffects;

    for (int32_t i = 0; i < effects.num; i++)
    {
        auto *pEffect = effects.element[i];

        // Duration type 1 is temporary, as the engine tests it.
        if (pEffect && (pEffect->m_nSubType & 7) == 1 && pEffect->m_sCustomTag == cTag &&
            std::find(aIds.begin(), aIds.end(), pEffect->m_nID) == aIds.end())
            aIds.push_back(pEffect->m_nID);
    }

    if (aIds.empty()) return 0;

    uint32_t nDay = 0, nTime = 0, nExpiryDay = 0, nExpiryTime = 0;

    if (fDuration > 0.0f)
    {
        auto *pTimer = Globals::AppManager()->m_pServerExoApp->GetWorldTimer();
        pTimer->GetWorldTime(&nDay, &nTime);
        pTimer->AddWorldTimes(nDay, nTime, pTimer->GetCalendarDayFromSeconds(fDuration),
                              pTimer->GetTimeOfDayFromSeconds(fDuration), &nExpiryDay, &nExpiryTime);
    }

    int32_t nExtended = 0;

    for (int32_t i = 0; i < effects.num; i++)
    {
        auto *pEffect = effects.element[i];

        if (!pEffect || (pEffect->m_nSubType & 7) != 1 ||
            std::find(aIds.begin(), aIds.end(), pEffect->m_nID) == aIds.end())
            continue;

        if (fDuration > 0.0f)
        {
            pEffect->m_fDuration = fDuration;
            pEffect->m_nExpiryCalendarDay = nExpiryDay;
            pEffect->m_nExpiryTimeOfDay = nExpiryTime;
        }

        nExtended++;
    }

    return nExtended;
}

// Whether an object carries an effect made by oidCreator with spell id nSpellId,
// among the effects a script's GetFirstEffect and GetNextEffect would show it:
// the exposed ones that are temporary or permanent
// (CNWSVirtualMachineCommands::ExecuteCommandGetEffect, 8193.37 decompile).
// The module's own loop over them, three engine calls an effect, was most of
// what a Contagion cost with a crowd of carriers together: each carrier asks
// it of every creature round it, every three seconds, for the Contagion and
// again for each effect it spreads.
NWNX_EXPORT ArgumentStack GetHasEffectByCreatorAndSpellId(ArgumentStack&& args)
{
    auto *pObject = ExtractNWSObject(args);
    const auto oidCreator = args.extract<ObjectID>();
    const auto nSpellId = args.extract<int32_t>();

    if (!pObject) return 0;

    auto &effects = pObject->m_appliedEffects;

    for (int32_t i = 0; i < effects.num; i++)
    {
        const auto *pEffect = effects.element[i];
        if (!pEffect || !pEffect->m_bExpose)
            continue;

        const uint16_t nDurationType = pEffect->m_nSubType & 7;
        if (nDurationType != 1 && nDurationType != 2)
            continue;

        if (pEffect->m_oidCreator == oidCreator && pEffect->m_nSpellId == (uint32_t)nSpellId)
            return 1;
    }

    return 0;
}

// Which of these calls on an object's effects this build has, so the module
// can tell it from an older one: 1 for ExtendEffectsByTag and
// GetHasEffectByCreatorAndSpellId. A later build with more answers higher.
NWNX_EXPORT ArgumentStack GetEffectCallsSupported(ArgumentStack&&)
{
    return (int32_t)1;
}

// ---------------------------------------------------------------------------
// DM visibility
// ---------------------------------------------------------------------------
//
// A DM avatar is "manifested" when the DM client's Appear button has been
// pressed and the players can see him; Disappear unmanifests him again, and a
// DM logs in unmanifested. The engine keeps that in
// CNWSCreatureStats::m_bDMManifested and consults it wherever an unmanifested
// DM should not count as being present -- another creature's perception update
// skips him, and so does the pathing line-of-sight test in CNWSArea -- but no
// NWScript command reads it. Scripts that react to a creature being somewhere
// want the same rule: pw_aoe_ballen, for one, stopped the rolling ball dead
// when a DM nobody could see happened to be standing in its path.
//
// The raw flag, so it is only meaningful on a DM avatar. It is left set on a
// player who was toggled in and out of DM with NWNX_Player_ToggleDM (that path
// sets it true both ways), so callers gate on GetIsDM() first.
// The placeables.2da rows that shelter from the rain, comma separated; see
// MarkShelterChanged.
NWNX_EXPORT ArgumentStack SetShelterAppearances(ArgumentStack&& args)
{
    const auto sRows = args.extract<std::string>();

    s_ShelterAppearances.clear();
    size_t nStart = 0;
    while (nStart < sRows.size())
    {
        size_t nEnd = sRows.find(',', nStart);
        if (nEnd == std::string::npos) nEnd = sRows.size();
        if (nEnd > nStart)
        {
            try { s_ShelterAppearances.insert((uint16_t)std::stoul(sRows.substr(nStart, nEnd - nStart))); }
            catch (...) { LOG_WARNING("SetShelterAppearances: not a row: '%s'", sRows.substr(nStart, nEnd - nStart).c_str()); }
        }
        nStart = nEnd + 1;
    }

    LOG_INFO("Rain shelters: %zu placeable appearances", s_ShelterAppearances.size());
    return {};
}

NWNX_EXPORT ArgumentStack GetIsDMManifested(ArgumentStack&& args)
{
    auto *pCreature = Utils::AsNWSCreature(Utils::GetGameObject(args.extract<ObjectID>()));

    if (!pCreature || !pCreature->m_pStats) return 0;

    return pCreature->m_pStats->m_bDMManifested ? 1 : 0;
}

// The name oObject's animation sOld is swapped for (ReplaceObjectAnimation),
// or "" if it has no swap. The server keeps each name in 16 characters
// (TextureReplaceInfo), so a longer sOld is cut to 16 to match, as
// CNWSObject::SetAnimationReplace cuts it. Read by the combat styles
// (pw_inc_styleswap.nss): after an equip each style swap is made twice, and
// the second time only where nothing else has swapped the name in between.
// Tell oPlayer's client to load sNew wherever it would load sOld, for one
// resource type (2002 a model, 2001 every texture type at once, as
// SetTextureOverride sends), or with sNew empty to take the override off.
// CNWSMessage::SendServerToPlayerResmanOverride already carries a type;
// nwscript only ever sends it 2001. The client hands any other type straight
// to CExoResMan::AddOverride (CNWCMessage::HandleServerToPlayerResman, read
// from nwmain-linux 2026-10-23). The client keeps the override until it
// leaves; nothing on the server remembers it.
NWNX_EXPORT ArgumentStack SetResourceOverride(ArgumentStack&& args)
{
    const auto oidPlayer = args.extract<ObjectID>();
    const auto nResType = args.extract<int32_t>();
    const auto sOld = args.extract<std::string>();
    const auto sNew = args.extract<std::string>();

    auto *pPlayer = Globals::AppManager()->m_pServerExoApp->GetClientObjectByObjectId(oidPlayer);
    auto *pMessage = Globals::AppManager()->m_pServerExoApp->GetNWSMessage();
    if (!pPlayer || !pMessage) return 0;

    pMessage->SendServerToPlayerResmanOverride(pPlayer->m_nPlayerID, (RESTYPE)nResType,
                                               CResRef(sOld.c_str()), CResRef(sNew.c_str()));
    return 1;
}

// Set oCreature's phenotype to any of 0-255. SetPhenoType refuses anything
// over 99 (an if in ExecuteCommandSetPhenoType), but the phenotype is a byte
// everywhere else: the creature's stats and appearance, the save, and the
// object update, which writes and reads it in 8 bits. This writes the same
// two bytes the script command does; the next object update sends it, and
// the client builds the creature's model names from it (p<g><r><pheno>),
// falling back to phenotype.2da's DefaultPhenoType, or 0 where the table has
// no row, for anything missing. Returns FALSE outside 0-255.
NWNX_EXPORT ArgumentStack SetPhenoType(ArgumentStack&& args)
{
    auto *pCreature = Utils::AsNWSCreature(Utils::GetGameObject(args.extract<ObjectID>()));
    const auto nPheno = args.extract<int32_t>();

    if (!pCreature || !pCreature->m_pStats || nPheno < 0 || nPheno > 255) return 0;

    pCreature->m_pStats->m_nPhenoType = (uint8_t)nPheno;
    pCreature->m_cAppearance.m_nPhenoType = (uint8_t)nPheno;
    return 1;
}

// Draw oCreature with head nHead without changing its head: the creature's
// appearance (what object updates send) is set, and its stats (what
// GetCreatureBodyPart reads and the save keeps) are not. nHead 0 puts the
// stats head back. Both are 16 bits. Anything that copies the stats head over
// the appearance's (SetCreatureBodyPart on the head among them) undoes it, so
// a caller sets it again after those. Returns FALSE for no creature.
NWNX_EXPORT ArgumentStack SetDisplayedHead(ArgumentStack&& args)
{
    auto *pCreature = Utils::AsNWSCreature(Utils::GetGameObject(args.extract<ObjectID>()));
    const auto nHead = args.extract<int32_t>();

    if (!pCreature || !pCreature->m_pStats || nHead < 0 || nHead > 0xFFFF) return 0;

    pCreature->m_cAppearance.m_nHeadVariation = nHead ? (uint16_t)nHead : pCreature->m_pStats->m_nHeadVariation;
    return 1;
}

// The head oCreature is drawn with (see SetDisplayedHead), or -1.
NWNX_EXPORT ArgumentStack GetDisplayedHead(ArgumentStack&& args)
{
    auto *pCreature = Utils::AsNWSCreature(Utils::GetGameObject(args.extract<ObjectID>()));
    return pCreature ? (int32_t)pCreature->m_cAppearance.m_nHeadVariation : -1;
}

// Give a creature that already exists the perception range a blueprint's
// PerceptionRange field gives one as it is created: nRange is that field's
// value, a ranges.2da row (8 short, 9 medium, 10 long), or 11 for the row the
// appearance's PERCEPTIONDIST names. Nothing else changes it once a creature
// exists. No script command, console command, or other NWNX call touches it.
//
// It writes what the engine does, read from the 8193.37 disassembly:
// CNWSCreatureStats::ReadStatsFromGff stores the byte in m_nPerceptionRange,
// and the row's PrimaryRange and SecondaryRange as the spot and listen
// distances. CNWSCreature::PostProcess then sets the pair used while the
// creature is in combat (GetSpotCheckDistance and GetListenCheckDistance
// return the max pair while m_bCombatState is set). A player character or a
// possessed familiar gets row 10. Any other creature gets row 10 if its spot
// distance is at least row 10's, and otherwise row 13 (PercepRngMonster), so a
// medium creature sees 20m out of combat and 28m in it. A perception update
// reads the distances each time it runs, so the next one uses the new range.
//
// The distance is measured in 3D, eye to eye, so height eats into it: from a
// 13m wall, a medium creature sees only about 15m along the ground below.
// Returns FALSE for a player character, which keeps the player row, and for a
// value outside 8-11 or a row whose ranges cannot be read.
static_assert(offsetof(CNWSCreature, m_nPerceptionRange) == 0x790);
static_assert(offsetof(CNWSCreature, m_fSpotCheckDistance) == 0x7a8);
static_assert(offsetof(CNWSCreature, m_fMaxSpotCheckDistance) == 0x7ac);
static_assert(offsetof(CNWSCreature, m_fListenCheckDistance) == 0x7b0);
static_assert(offsetof(CNWSCreature, m_fMaxListenCheckDistance) == 0x7b4);
NWNX_EXPORT ArgumentStack SetPerceptionRange(ArgumentStack&& args)
{
    auto *pCreature = Utils::AsNWSCreature(Utils::GetGameObject(args.extract<ObjectID>()));
    const auto nRange = args.extract<int32_t>();

    if (!pCreature || !pCreature->m_pStats || pCreature->m_bPlayerCharacter) return 0;
    if (nRange < 8 || nRange > 11) return 0;

    auto *p2DAs = Globals::Rules()->m_p2DArrays;
    C2DA *pRanges = p2DAs->GetRangesTable();
    if (!pRanges) return 0;

    int32_t nRow = nRange;
    if (nRange == 11)
    {
        C2DA *pAppearance = p2DAs->GetAppearanceTable();
        if (!pAppearance ||
            !pAppearance->GetINTEntry(pCreature->m_pStats->m_nAppearanceType, CExoString("PERCEPTIONDIST"), &nRow))
            return 0;
    }

    float fSpot, fListen, fLongSpot, fLongListen;
    if (!pRanges->GetFLOATEntry(nRow, CExoString("PrimaryRange"), &fSpot) ||
        !pRanges->GetFLOATEntry(nRow, CExoString("SecondaryRange"), &fListen) ||
        !pRanges->GetFLOATEntry(10, CExoString("PrimaryRange"), &fLongSpot) ||
        !pRanges->GetFLOATEntry(10, CExoString("SecondaryRange"), &fLongListen))
        return 0;

    float fMaxSpot = fLongSpot, fMaxListen = fLongListen;
    if (!pCreature->GetIsPossessedFamiliar() && fSpot < fLongSpot &&
        (!pRanges->GetFLOATEntry(13, CExoString("PrimaryRange"), &fMaxSpot) ||
         !pRanges->GetFLOATEntry(13, CExoString("SecondaryRange"), &fMaxListen)))
        return 0;

    pCreature->m_nPerceptionRange = (uint8_t)nRange;
    pCreature->m_fSpotCheckDistance = fSpot;
    pCreature->m_fListenCheckDistance = fListen;
    pCreature->m_fMaxSpotCheckDistance = fMaxSpot;
    pCreature->m_fMaxListenCheckDistance = fMaxListen;
    return 1;
}

// oCreature's perception range as SetPerceptionRange or its blueprint set it
// (8-11), or -1 for no creature. A player character's is 12.
NWNX_EXPORT ArgumentStack GetPerceptionRange(ArgumentStack&& args)
{
    auto *pCreature = Utils::AsNWSCreature(Utils::GetGameObject(args.extract<ObjectID>()));
    return pCreature ? (int32_t)pCreature->m_nPerceptionRange : -1;
}

NWNX_EXPORT ArgumentStack GetAnimationReplace(ArgumentStack&& args)
{
    auto *pObject = Utils::AsNWSObject(Utils::GetGameObject(args.extract<ObjectID>()));
    const auto sOld = args.extract<std::string>().substr(0, 16);

    if (!pObject) return std::string();

    for (int32_t i = 0; i < pObject->m_lAnimationReplaceInfo.num; i++)
    {
        const auto &info = pObject->m_lAnimationReplaceInfo.element[i];
        if (sOld == info.m_sOldName)
            return std::string(info.m_sNewName);
    }

    return std::string();
}

// One pass over every AI list, removing idle static placeables and effect-free
// items that got in by a route the hooks do not cover. Returns the number
// removed. Safe to call repeatedly; a no-op when every switch is off.
NWNX_EXPORT ArgumentStack TrimAILists(ArgumentStack&&)
{
    int32_t nRemoved = 0;

    if (!TrimAIListsEnabled())
        return nRemoved;

    auto *pAIMaster = Globals::AppManager()->m_pServerExoApp->GetServerAIMaster();

    for (int32_t nLevel = 0; nLevel <= 4; nLevel++)
    {
        // Copy first: RemoveObject edits the array being walked.
        std::vector<ObjectID> aObjects;
        auto &list = pAIMaster->m_apGameAIList[nLevel].m_aoGameObjects;
        for (int32_t i = 0; i < list.num; i++)
            aObjects.push_back(list.element[i]);

        for (ObjectID oid : aObjects)
        {
            auto *pObject = Utils::AsNWSObject(Utils::GetGameObject(oid));
            if (!pObject) continue;

            if (GetIsTrimmable(pObject))
            {
                if (pAIMaster->RemoveObject(pObject))
                    nRemoved++;
            }
        }
    }

    // The size left behind is the number the engine will visit every frame
    // from here on. Logged so a restart where trimming silently did not take
    // (seen once on 2026-09-21 and not reproduced since) shows up in the log
    // as an unexpectedly large figure instead of only as lag.
    int32_t nRemaining = 0;
    for (int32_t nLevel = 0; nLevel <= 4; nLevel++)
        nRemaining += pAIMaster->m_apGameAIList[nLevel].m_aoGameObjects.num;

    LOG_INFO("TrimAILists removed %d objects from the AI update lists; %d remain", nRemoved, nRemaining);

    return nRemoved;
}


// Hard control opens a target to Sneak Attack (2026-12-03): Confusion, Fear,
// Turning, Daze, Stun, Paralysis, Sleep, Petrification, and cutscene paralysis.
// Charm and Domination are left out on purpose. The engine knows none of the
// first four as flat-footed: Fear's SetState handler applies only -2 to saves
// and its icon, and Daze and Confusion change no AI state either (read from
// OnApplySetStateInternal's disassembly, 8193.37). Fear also stops a creature
// being flanked, since it runs off with nothing targeted, so a feared enemy
// could only be Sneak Attacked from stealth.
//
// The rule is for Sneak Attack alone. GetFlatFooted also takes a target's Dex
// out of its AC, blocks Deflect Arrows and Defensive Roll, and opens Death
// Attack, none of which these effects should change, so this only applies
// while the attack roll below is inside ResolveSneakAttack, its one caller.
// The states are SetState's own numbers, as pw_mod_effect.nss's
// NWNX_EFFECT_SETSTATE_* constants have them.
static bool s_bResolvingSneakAttack = false;

static bool RH_GetIsUnderSneakOpeningControl(CNWSCreature *pCreature)
{
    auto &effects = pCreature->m_appliedEffects;

    for (int32_t i = 0; i < effects.num; i++)
    {
        auto *pEffect = effects.element[i];

        if (!pEffect) continue;

        // Sorted ascending by type, as RH_HasMovementLimitEffect relies on.
        if (pEffect->m_nType > Constants::EffectTrueType::SetState) break;

        // An effect RemoveEffect has queued for removal is no longer exposed,
        // and no longer seen by scripts, so it should not count here either.
        if (pEffect->m_nType != Constants::EffectTrueType::SetState || !pEffect->m_bExpose)
            continue;

        switch (pEffect->GetInteger(0))
        {
            case 2:  // Confused
            case 3:  // Frightened
            case 4:  // Turned
            case 5:  // Dazed
            case 6:  // Stunned
            case 8:  // Held (Paralysis)
            case 9:  // Sleep
            case 15: // Petrified
            case 20: // Cutscene paralysis
                return true;
        }
    }

    return false;
}

static Hooks::Hook s_GetFlatFootedHook = Hooks::HookFunction(&CNWSCreature::GetFlatFooted,
    +[](CNWSCreature *pCreature) -> int32_t
    {
        auto *pCreatureStats = pCreature->m_pStats;
        auto *pScriptVarTable = Utils::GetScriptVarTable(pCreature);

        static CExoString sVarName = "FLAT_FOOTED_STATE";
        int32_t nFlatFootedState = pScriptVarTable->GetInt(sVarName);

        if (nFlatFootedState == 1)// Always FlatFooted
            return true;
        else if (nFlatFootedState == 2)// Never FlatFooted
            return false;

        if (pCreatureStats->HasFeat(Constants::Feat::UncannyReflex))
            return false;

        auto IsAIState = [&](uint16_t nAIState) -> bool {
            return ((pCreature->m_nAIState & nAIState) == nAIState);
        };

        if (pCreature->GetBlind() || pCreature->m_nState == 6/*Stunned*/ ||
            (!IsAIState(Constants::AIState::CanUseLegs) && !IsAIState(Constants::AIState::CanUseHands)) ||
            (pCreature->m_nAnimation == Constants::Animation::KnockdownFront || pCreature->m_nAnimation == Constants::Animation::KnockdownButt))
            return true;

        // After Uncanny Reflex and the local, which already shield a creature
        // from paralysis and the rest above.
        if (s_bResolvingSneakAttack && RH_GetIsUnderSneakOpeningControl(pCreature))
            return true;

        return false;
    }, Hooks::Order::Final);

static void ResolvePlaceableSneakAndDeathAttack(CNWSCreature *pThis, CNWSPlaceable *pPlaceable)
{
    static const float SNEAK_ATTACK_DISTANCE =
            std::pow(Globals::Rules()->GetRulesetFloatEntry(CRULES_HASHEDSTR("MAX_RANGED_SNEAK_ATTACK_DISTANCE"), 10.0f), 2);

    if (!pPlaceable)
        return;

    CNWSCombatAttackData* pAttackData = pThis->m_pcCombatRound->GetAttack(pThis->m_pcCombatRound->m_nCurrentAttack);

    if (pAttackData->m_nAttackType == Constants::Feat::WhirlwindAttack || pAttackData->m_nAttackType == Constants::Feat::ImprovedWhirlwind)
        return;

    const uint16_t sneakAttackFeats[] =
    {
        Constants::Feat::SneakAttack,
        Constants::Feat::SneakAttack2,
        Constants::Feat::SneakAttack3,
        Constants::Feat::SneakAttack4,
        Constants::Feat::SneakAttack5,
        Constants::Feat::SneakAttack6,
        Constants::Feat::SneakAttack7,
        Constants::Feat::SneakAttack8,
        Constants::Feat::SneakAttack9,
        Constants::Feat::SneakAttack10,
        Constants::Feat::SneakAttack11,
        Constants::Feat::SneakAttack12,
        Constants::Feat::SneakAttack13,
        Constants::Feat::SneakAttack14,
        Constants::Feat::SneakAttack15,
        Constants::Feat::SneakAttack16,
        Constants::Feat::SneakAttack17,
        Constants::Feat::SneakAttack18,
        Constants::Feat::SneakAttack19,
        Constants::Feat::SneakAttack20,
        Constants::Feat::BlackguardSneakAttack1d6,
        Constants::Feat::BlackguardSneakAttack2d6,
        Constants::Feat::BlackguardSneakAttack3d6,
        Constants::Feat::BlackguardSneakAttack4d6,
        Constants::Feat::BlackguardSneakAttack5d6,
        Constants::Feat::BlackguardSneakAttack6d6,
        Constants::Feat::BlackguardSneakAttack7d6,
        Constants::Feat::BlackguardSneakAttack8d6,
        Constants::Feat::BlackguardSneakAttack9d6,
        Constants::Feat::BlackguardSneakAttack10d6,
        Constants::Feat::BlackguardSneakAttack11d6,
        Constants::Feat::BlackguardSneakAttack12d6,
        Constants::Feat::BlackguardSneakAttack13d6,
        Constants::Feat::BlackguardSneakAttack14d6,
        Constants::Feat::BlackguardSneakAttack15d6,
        Constants::Feat::EpicImprovedSneakAttack1,
        Constants::Feat::EpicImprovedSneakAttack2,
        Constants::Feat::EpicImprovedSneakAttack3,
        Constants::Feat::EpicImprovedSneakAttack4,
        Constants::Feat::EpicImprovedSneakAttack5,
        Constants::Feat::EpicImprovedSneakAttack6,
        Constants::Feat::EpicImprovedSneakAttack7,
        Constants::Feat::EpicImprovedSneakAttack8,
        Constants::Feat::EpicImprovedSneakAttack9,
        Constants::Feat::EpicImprovedSneakAttack10
    };

    bool hasSneakAttack = false;
    for (auto sneakAttackFeat : sneakAttackFeats)
    {
        if (pThis->m_pStats->HasFeat(sneakAttackFeat))
        {
            hasSneakAttack = true;
            break;
        }
    }

    const uint16_t deathAttackFeats[] =
    {
        Constants::Feat::PrestigeDeathAttack1,
        Constants::Feat::PrestigeDeathAttack2,
        Constants::Feat::PrestigeDeathAttack3,
        Constants::Feat::PrestigeDeathAttack4,
        Constants::Feat::PrestigeDeathAttack5,
        Constants::Feat::PrestigeDeathAttack6,
        Constants::Feat::PrestigeDeathAttack7,
        Constants::Feat::PrestigeDeathAttack8,
        Constants::Feat::PrestigeDeathAttack9,
        Constants::Feat::PrestigeDeathAttack10,
        Constants::Feat::PrestigeDeathAttack11,
        Constants::Feat::PrestigeDeathAttack12,
        Constants::Feat::PrestigeDeathAttack13,
        Constants::Feat::PrestigeDeathAttack14,
        Constants::Feat::PrestigeDeathAttack15,
        Constants::Feat::PrestigeDeathAttack16,
        Constants::Feat::PrestigeDeathAttack17,
        Constants::Feat::PrestigeDeathAttack18,
        Constants::Feat::PrestigeDeathAttack19,
        Constants::Feat::PrestigeDeathAttack20
    };

    bool hasDeathAttack = false;
    for (auto deathAttackFeat : deathAttackFeats)
    {
        if (pThis->m_pStats->HasFeat(deathAttackFeat))
        {
            hasDeathAttack = true;
            break;
        }
    }

    if (!hasSneakAttack && !hasDeathAttack)
        return;

    if (pAttackData->m_bRangedAttack)
    {
        Vector v = pThis->m_vPosition;
        v.x -= pPlaceable->m_vPosition.x;
        v.y -= pPlaceable->m_vPosition.y;
        v.z -= pPlaceable->m_vPosition.z;
        float fDistance = v.x * v.x + v.y * v.y + v.z * v.z;
        if (fDistance >= SNEAK_ATTACK_DISTANCE)
            return;
    }

    pAttackData->m_bSneakAttack = hasSneakAttack;
    pAttackData->m_bDeathAttack = hasDeathAttack;
}
static Hooks::Hook s_ResolveAttackRollHook = Hooks::HookFunction(&CNWSCreature::ResolveAttackRoll,
    +[](CNWSCreature *pThis, CNWSObject *pTarget) -> void
    {
        if (!pTarget)
            return;

        CNWSCombatRound *pCombatRound = pThis->m_pcCombatRound;
        CNWSCombatAttackData *pAttackData = pCombatRound->GetAttack(pCombatRound->m_nCurrentAttack);
        int32_t nAttackRoll = Globals::Rules()->RollDice(1, 20);

        // DEBUG
        if (Globals::EnableCombatDebugging())
        {
            pAttackData->m_sAttackDebugText.Format("%s Attack Roll: %d", pThis->m_pStats->GetFullName().CStr(), nAttackRoll);
        }
        // /////

        CNWSCreature *pCreature = Utils::AsNWSCreature(pTarget);
        int32_t nAttackRollModifier, nArmorClass;

        if (pCreature)
        {
            nAttackRollModifier = pThis->m_pStats->GetAttackModifierVersus(pCreature);
            nArmorClass = pCreature->m_pStats->GetArmorClassVersus(pThis);
        }
        else
        {
            nAttackRollModifier = pThis->m_pStats->GetAttackModifierVersus();
            nArmorClass = 0;
        }

        // DEBUG
        if (Globals::EnableCombatDebugging())
        {
            CExoString sCurrent = pAttackData->m_sAttackDebugText;
            CExoString sAdd;

            sAdd.Format(" Versus AC %d", nArmorClass);
            pAttackData->m_sAttackDebugText = sCurrent + sAdd;
        }
        // /////

        if (pCreature)
        {
            // Hard control counts as flat-footed for this call only (see
            // RH_GetIsUnderSneakOpeningControl).
            s_bResolvingSneakAttack = true;
            pThis->ResolveSneakAttack(pCreature);
            s_bResolvingSneakAttack = false;
            pThis->ResolveDeathAttack(pCreature);
        }
        // RISENHOLM MODIFICATION: Sneak/Death Attack Placeables
        else if (auto *pPlaceable = Utils::AsNWSPlaceable(pTarget))
        {
            static CExoString sVarName = "SNEAK_ATTACK_IMMUNE";
            if (!Utils::GetScriptVarTable(pTarget)->GetInt(sVarName))
                ResolvePlaceableSneakAndDeathAttack(pThis, pPlaceable);
        }
        // END RISENHOLM MODIFICATION

        if (pAttackData->m_bCoupDeGrace)
        {
            pAttackData->m_nToHitRoll = 20;
            pAttackData->m_nToHitMod = nAttackRollModifier;
            pAttackData->m_nAttackResult = 7;/*Automatic Hit*/
            return;
        }

        pAttackData->m_nToHitRoll = nAttackRoll;
        pAttackData->m_nToHitMod = nAttackRollModifier;

        // RISENHOLM MODIFICATION: Deflect Missiles
        // The engine's Deflect Arrows ends ResolveDefensiveEffects, after the
        // concealment and miss chance rolls, and asks for a free hand (nothing
        // in the left, and no ranged or two-handed weapon in the right) and a
        // Reflex save against DEFLECT_ARROWS_DC. Ours, Deflect Missiles, asks
        // for no free hand, and in place of the save the creature rolls an
        // attack of its own against the missile's: d20 plus the attack bonus
        // its character sheet shows for what it holds (ranged if its right
        // hand has a ranged weapon, else melee), meeting or beating the
        // incoming total, as a Parry check does below. The first ranged
        // attack in a round that would hit a creature with the feat gets the
        // try, unless it is flat-footed, and the try is spent win or lose:
        // the engine clears the flag before its save as well (read from
        // ResolveDefensiveEffects' decompile, 8193.37; this hook is its only
        // caller). "Would hit" is the real test below, so a natural 1 never
        // spends it and a natural 20 can be deflected; the engine's own used
        // the bare total. Clearing the round's flag around the call keeps the
        // engine's own check out and leaves concealment resolving first, as
        // before. Its one other step, CalculateProjectileTimeToTarget for the
        // attacker's weapon, changes nothing and its result is discarded.
        // GetMeleeAttackBonus and GetRangedAttackBonus read only the creature
        // and its gear (the Weapon plugin's hooks on them too), unlike
        // GetAttackModifierVersus, which reads and counts up the creature's
        // own current attack in its combat round.
        static_assert(offsetof(CNWSCombatRound, m_bDeflectArrow) == 0x2f30, "CNWSCombatRound layout changed");
        static_assert(offsetof(CNWSCombatAttackData, m_bRangedAttack) == 0x5c, "CNWSCombatAttackData layout changed");
        static_assert(offsetof(CNWSCombatAttackData, m_bAttackDeflected) == 0x74, "CNWSCombatAttackData layout changed");
        static_assert(offsetof(CNWSCombatAttackData, m_nAttackResult) == 0x78, "CNWSCombatAttackData layout changed");
        const bool bWouldHit = nAttackRoll + nAttackRollModifier >= nArmorClass;
        CNWSCombatRound *pTargetRound = pCreature ? pCreature->m_pcCombatRound : nullptr;
        const BOOL bDeflectReady = pTargetRound ? pTargetRound->m_bDeflectArrow : false;

        if (pTargetRound)
            pTargetRound->m_bDeflectArrow = false;

        const BOOL bDefended = pThis->ResolveDefensiveEffects(pTarget, bWouldHit);

        if (pTargetRound)
            pTargetRound->m_bDeflectArrow = bDeflectReady;

        if (bDefended)
            return;

        if (nAttackRoll != 1 && (bWouldHit || nAttackRoll == 20) &&
            bDeflectReady && pAttackData->m_bRangedAttack &&
            !pCreature->GetFlatFooted() &&
            pCreature->m_pStats->HasFeat(Constants::Feat::DeflectArrows))
        {
            pTargetRound->SetDeflectArrow(false);

            const int32_t nDeflectRoll = Globals::Rules()->RollDice(1, 20);
            const int32_t nDeflectBonus = pCreature->GetRangeWeaponEquipped()
                ? pCreature->m_pStats->GetRangedAttackBonus(true, false)
                : pCreature->m_pStats->GetMeleeAttackBonus(false, true, false);
            const int32_t nIncoming = nAttackRoll + nAttackRollModifier;
            const bool bDeflected = nDeflectRoll + nDeflectBonus >= nIncoming;

            // The engine's save put its roll in the combat log; this puts the
            // opposed one in both sides'. SendFeedbackString does nothing for
            // a creature no player controls.
            CExoString sFeedback;
            sFeedback.Format("%s : %s : *%s* : (%d + %d = %d vs. %d)",
                pCreature->m_pStats->GetFullName().CStr(),
                Globals::Rules()->GetFeat(Constants::Feat::DeflectArrows)->GetNameText().CStr(),
                bDeflected ? "success" : "failure",
                nDeflectRoll, nDeflectBonus, nDeflectRoll + nDeflectBonus, nIncoming);
            pCreature->SendFeedbackString(sFeedback);
            pThis->SendFeedbackString(sFeedback);

            if (Globals::EnableCombatDebugging())
            {
                CExoString sAdd;
                sAdd.Format(" Deflect %d + %d vs. %d", nDeflectRoll, nDeflectBonus, nIncoming);
                pAttackData->m_sAttackDebugText = pAttackData->m_sAttackDebugText + sAdd;
            }

            if (bDeflected)
            {
                pAttackData->m_nAttackResult = 2;/*Deflected*/
                pAttackData->m_bAttackDeflected = true;
                return;
            }
        }
        // END RISENHOLM MODIFICATION

        // Parry Check
        if (pCreature)
        {
            if (nAttackRoll != 20)
            {
                if (pCreature->m_nCombatMode == Constants::CombatMode::Parry &&
                    pCreature->m_pcCombatRound->m_nParryActions > 0 &&
                    !pCreature->m_pcCombatRound->m_bRoundPaused &&
                    pCreature->m_nState != 6/*Stunned*/ &&
                    !pAttackData->m_bRangedAttack &&
                    !pCreature->GetRangeWeaponEquipped())
                {
                    static int32_t nParryRiposteDifference = Globals::Rules()->GetRulesetIntEntry(CRULES_HASHEDSTR("PARRY_RIPOSTE_DIFFERENCE"), 10);
                    int32_t nParryRoll = Globals::Rules()->RollDice(1, 20) +
                            pCreature->m_pStats->GetSkillRank(Constants::Skill::Parry, Utils::AsNWSObject(pThis));

                    if (nParryRoll >= nAttackRoll + nAttackRollModifier)
                    {
                        if (nParryRoll - nParryRiposteDifference >= nAttackRoll + nAttackRollModifier)
                        {
                            pCreature->m_pcCombatRound->AddParryAttack(pThis->m_idSelf);
                        }

                        pAttackData->m_nAttackResult = 2;/*Parried*/
                        pCreature->m_pcCombatRound->m_nParryActions--;
                        return;
                    }

                    pCreature->m_pcCombatRound->AddParryIndex();
                    pCreature->m_pcCombatRound->m_nParryActions--;
                }
            }
        }

        if (nAttackRoll != 1)
        {
            if ((nAttackRoll + nAttackRollModifier >= nArmorClass) || nAttackRoll == 20)
            {
                if (nAttackRoll >= pThis->m_pStats->GetCriticalHitRoll(pCombatRound->GetOffHandAttack()))
                {
                    int32_t nCriticalHitRoll = Globals::Rules()->RollDice(1, 20);

                    pAttackData->m_bCriticalThreat = true;
                    pAttackData->m_nThreatRoll = nCriticalHitRoll;

                    if (nCriticalHitRoll + nAttackRollModifier >= nArmorClass)
                    {
                        if (pCreature)
                        {
                            if (Globals::AppManager()->m_pServerExoApp->GetDifficultyOption(0/*No Critical Hits On PCs*/))
                            {
                                if (pCreature->m_bPlayerCharacter && !pThis->m_bPlayerCharacter)
                                {
                                    pAttackData->m_nAttackResult = 1;/*Successful Hit*/
                                    return;
                                }
                            }

                            if (pCreature->m_pStats->GetEffectImmunity(Constants::ImmunityType::CriticalHit, pThis))
                            {
                                auto *pData = new CNWCCMessageData;
                                pData->SetObjectID(0, pCreature->m_idSelf);
                                pData->SetInteger(0, 126/*Critical Hit Immunity Feedback*/);

                                pAttackData->m_alstPendingFeedback.Add(pData);
                                pAttackData->m_nAttackResult = 1;/*Successful Hit*/
                                return;
                            }
                        }

                        pAttackData->m_nAttackResult = 3;/*Critical Hit*/
                        return;
                    }
                }

                pAttackData->m_nAttackResult = 1;/*Successful Hit*/
                return;
            }
        }

        pAttackData->m_nAttackResult = 4;/*Miss*/

        if (nAttackRoll == 1)
            pAttackData->m_nMissedBy = 1;
        else
            pAttackData->m_nMissedBy = std::abs(nAttackRoll + nAttackRollModifier - nArmorClass);

    }, Hooks::Order::Final);


/*
static Hooks::Hook s_GetWeightHook = Hooks::HookFunction(Functions::_ZN8CNWSItem9GetWeightEv,
    (void*)+[](CNWSItem *pThis) -> int32_t
    {
        int32_t nWeight;

        if (auto *pItemRepository = pThis->m_pItemRepository)
            nWeight = pThis->m_nWeight + pItemRepository->CalculateContentsWeight();
        else if (pThis->m_nStackSize > 1)
            nWeight = pThis->m_nWeight * pThis->m_nStackSize;
        else
            nWeight = pThis->m_nWeight;

        if (auto *pCreature = Utils::AsNWSCreature(Utils::GetGameObject(pThis->m_oidPossessor)))
        {
            if (pCreature->m_pStats->HasFeat(12345))
                nWeight *= 0.5f;
        }

        return nWeight;
    }, Hooks::Order::Final);
static Hooks::Hook s_AcquireItemHook = Hooks::HookFunction(Functions::_ZN12CNWSCreature11AcquireItemEPP8CNWSItemjjhhii,
    (void*)+[](CNWSCreature* thisPtr, CNWSItem **ppItem, ObjectID oidPossessor, ObjectID oidTargetRepository,
            uint8_t x, uint8_t y, int32_t bOriginatingFromScript, int32_t bDisplayFeedback) -> int32_t
    {
        auto retVal = s_AcquireItemHook->CallOriginal<int32_t>(thisPtr, ppItem, oidPossessor, oidTargetRepository,
                                                                   x, y, bOriginatingFromScript, bDisplayFeedback);

        if (thisPtr->m_pStats->HasFeat(12345))
            thisPtr->UpdateEncumbranceState();

        return retVal;
    }, Hooks::Order::Earliest);
*/


static Hooks::Hook s_DoCombatStepHook = Hooks::HookFunction(&CNWSCreature::DoCombatStep,
    +[](CNWSCreature *pThis, uint8_t nStepType, int32_t nAnimationTime, ObjectID oidTarget) -> void
    {
        static CExoString sVarName = "DISABLE_COMBAT_SHUFFLE";
        if (!Utils::GetScriptVarTable(pThis)->GetInt(sVarName))
        {
            s_DoCombatStepHook->CallOriginal<void>(pThis, nStepType, nAnimationTime, oidTarget);
            return;
        }

        CNWSObject *pTarget = Utils::AsNWSObject(Utils::GetGameObject(oidTarget));
        CNWSCombatRound *pCombatRound = pThis->m_pcCombatRound;

        auto IsAIState = [&](uint16_t nAIState) -> bool { return ((pThis->m_nAIState & nAIState) == nAIState); };
        if (!pTarget || !pThis->GetArea() || !IsAIState(Constants::AIState::CanUseLegs))
        {
            pCombatRound->m_bRoundPaused = false;
            pCombatRound->SetPauseTimer(0);
            pThis->SetAnimation(Constants::Animation::Ready);
            return;
        }

        auto Normalize = [](const Vector& v, float fMagnitude) -> Vector
        {
            if (fMagnitude < 0.000000001)
                return Vector{1.0f, 0.0f, 0.0f};
            else
                return Vector{v.x / fMagnitude, v.y / fMagnitude, v.z /fMagnitude};
        };

        Vector vThis = pThis->m_vPosition;
        Vector vTarget = pTarget->m_vPosition;
        auto vPosition = Vector{vThis.x - vTarget.x, vThis.y - vTarget.y, vThis.z - vTarget.z};
        auto fDeltaRange = (float)sqrt((vPosition.x * vPosition.x) + (vPosition.y * vPosition.y) + (vPosition.z * vPosition.z));
        Vector vOrientation = Normalize(vPosition, fDeltaRange);

        int32_t nAnimation;
        float fDesiredAttackRange;
        if (nStepType == 0 || nStepType == 1)
        {
            nAnimation = Constants::Animation::CombatStepDummy;
            int32_t bRangedWeapon = pThis->GetRangeWeaponEquipped();

            if (bRangedWeapon)
            {
                auto *pCreature = Utils::AsNWSCreature(pTarget);
                if (pCreature && !pCreature->GetRangeWeaponEquipped())
                    fDesiredAttackRange = pCreature->MaxAttackRange(pThis->m_idSelf) + 2 * 0.25f;
                else
                    fDesiredAttackRange = pThis->DesiredAttackRange(oidTarget, true);
            }
            else
                fDesiredAttackRange = pThis->DesiredAttackRange(oidTarget);

            if (fDeltaRange < (fDesiredAttackRange - 0.25f))
                nAnimation = Constants::Animation::CombatStepBack;
            else if (bRangedWeapon)
            {
                pCombatRound->m_bRoundPaused = false;
                pCombatRound->SetPauseTimer(0);
                pThis->SetAnimation(Constants::Animation::Ready);
                return;
            }
            else if (fDeltaRange > (fDesiredAttackRange + 0.25f))
                nAnimation = Constants::Animation::CombatStepFront;
            else
            {
                // RISENHOLM MODIFICATION: Disable Left/Right Combat Step
                pCombatRound->m_bRoundPaused = false;
                pCombatRound->SetPauseTimer(0);
                pThis->SetAnimation(Constants::Animation::Ready);
                return;
                // END RISENHOLM MODIFICATION
            }
        }
        else if (nStepType == 2)
            nAnimation = Constants::Animation::CombatStepFront;
        else if (nStepType == 3)
            nAnimation = Constants::Animation::CombatStepBack;
        else if (nStepType == 4)
            nAnimation = Constants::Animation::CombatStepLeft;
        else if (nStepType == 5)
            nAnimation = Constants::Animation::CombatStepRight;
        else
        {
            pCombatRound->m_bRoundPaused = false;
            pCombatRound->SetPauseTimer(0);
            pThis->SetAnimation(Constants::Animation::Ready);
            return;
        }

        auto VectorAdd = [](const Vector& v1, const Vector& v2) -> Vector
        {
            return Vector{v1.x + v2.x, v1.y + v2.y, v1.z + v2.z};
        };

        auto VectorMultiply = [](const Vector& v1, float f) -> Vector
        {
            return Vector{v1.x * f, v1.y * f, v1.z * f};
        };

        float fRadianOrientation, fRadianTheta;
        Vector vDesiredPosition{};
        if (nAnimation == Constants::Animation::CombatStepLeft || nAnimation == Constants::Animation::CombatStepRight)
        {
            fRadianOrientation = (float)atan2(vOrientation.y, vOrientation.x);
            fRadianTheta = (float)asin((0.8f / 2) / fDeltaRange) * 2.0f;

            if (nAnimation == Constants::Animation::CombatStepLeft)
            {
                fRadianTheta = fRadianOrientation - fRadianTheta;
                if (fRadianTheta < 0)
                    fRadianTheta = (2 * M_PI) + fRadianTheta;
            }
            else
            {
                fRadianTheta = fRadianOrientation + fRadianTheta;
                if (fRadianTheta > (2 * M_PI))
                    fRadianTheta = (2 * M_PI) - fRadianTheta;
            }

            vDesiredPosition.x = (float)cos(fRadianTheta);
            vDesiredPosition.y = (float)sin(fRadianTheta);

            vDesiredPosition = VectorAdd(vTarget, VectorMultiply(vDesiredPosition, fDeltaRange));
        }
        else if (nAnimation == Constants::Animation::CombatStepFront || nAnimation == Constants::Animation::CombatStepBack)
        {
            float fTemp = 0.8f;

            if (nStepType == 0 || nStepType == 1)
            {
                if (nAnimation == Constants::Animation::CombatStepFront)
                {
                    if ((fDeltaRange - fDesiredAttackRange) > 0.8f)
                        fTemp = 0.8f;
                    else
                        fTemp = fDeltaRange - fDesiredAttackRange;
                }
                else
                {
                    if ((fDesiredAttackRange - fDeltaRange) > 0.8f)
                        fTemp = 0.8f;
                    else
                        fTemp = fDesiredAttackRange - fDeltaRange;
                }
            }

            Vector vStepDirection = nAnimation == Constants::Animation::CombatStepFront ?
                    Vector{-vOrientation.x, -vOrientation.y, -vOrientation.z} :
                    vOrientation;

            vDesiredPosition = VectorAdd(vThis, VectorMultiply(vStepDirection, fTemp));
        }

        float fPersonalSpace = pThis->m_pcPathfindInformation->m_fCreaturePersonalSpace;
        float fCreatureHeight = pThis->m_pcPathfindInformation->m_fHeight;
        pThis->GetArea()->m_pSearchInfo = pThis->m_pcPathfindInformation;
        ObjectID oidObjectMovingTo = pThis->m_pcPathfindInformation->m_oidMovingTo;

        pThis->m_pcPathfindInformation->m_oidMovingTo = Constants::OBJECT_INVALID;
        bool bDirectLine = pThis->GetArea()->TestDirectLine(vThis.x, vThis.y, vDesiredPosition.x, vDesiredPosition.y, fPersonalSpace, fCreatureHeight, false) == 1;
        pThis->m_pcPathfindInformation->m_oidMovingTo = oidObjectMovingTo;

        if (vDesiredPosition.x < 0.0f ||
            vDesiredPosition.x > pThis->GetArea()->m_nWidth * 10.0f ||
            vDesiredPosition.y < 0.0f ||
            vDesiredPosition.y > pThis->GetArea()->m_nHeight * 10.0f)
        {
            pCombatRound->m_bRoundPaused = false;
            pCombatRound->SetPauseTimer(0);
            pThis->SetAnimation(Constants::Animation::Ready);
            return;
        }

        if (bDirectLine)
        {
            pThis->UpdateSubareasOnMoveTo(vThis, vDesiredPosition, false, nullptr);
            pThis->SetPosition(vDesiredPosition);
        }
        else
        {
            pCombatRound->m_bRoundPaused = false;
            pCombatRound->SetPauseTimer(0);
            pThis->SetAnimation(Constants::Animation::Ready);
            return;
        }
    }, Hooks::Order::Latest);


// RISENHOLM MODIFICATION: bows, crossbows, and slings use no ammunition.
//
// The module used to get there with the Unlimited Ammunition property, which
// does not do without ammunition: it makes some. ApplyUnlimitedAmmo puts a new
// stack in the slot at every equip, the load included, and RemoveUnlimitedAmmo
// destroys whatever is in the slot as the launcher comes off. So anything put
// on the stack was lost at the next equip or relog (weapon oils, 2026-12-31),
// each equip and unequip ran the module's scripts a second time for the stack,
// and a shot flew as the plain stack's projectile whatever the Weapon Rune did.
//
// Now a launcher needs nothing in its slot. The functions below are every place
// the server asks for ammunition before or as a shot is fired (8193.37, read
// from the disassembly 2026-12-31). ResolveOnHitEffect, ResolveItemCastSpell,
// and GetTotalEffectBonus read its properties too, and skip an empty slot. The
// damage type and die are the launcher's own, never the ammunition's.
//
// A creature with ammunition in the slot, as many NPCs have from their
// blueprints, still shoots that: its damage and its projectile are as before,
// and it never runs out. The module refuses a player's (pw_mod_validequ).

static bool IsLauncher(const CNWSItem *pItem)
{
    return pItem &&
           (pItem->m_nBaseItem == Constants::BaseItem::Longbow ||
            pItem->m_nBaseItem == Constants::BaseItem::Shortbow ||
            pItem->m_nBaseItem == Constants::BaseItem::HeavyCrossbow ||
            pItem->m_nBaseItem == Constants::BaseItem::LightCrossbow ||
            pItem->m_nBaseItem == Constants::BaseItem::Sling);
}

static bool IsThrownWeapon(const CNWSItem *pItem)
{
    return pItem &&
           (pItem->m_nBaseItem == Constants::BaseItem::Dart ||
            pItem->m_nBaseItem == Constants::BaseItem::Shuriken ||
            pItem->m_nBaseItem == Constants::BaseItem::ThrowingAxe);
}

// Where a launcher's ammunition goes in CNWSInventory::m_pEquipSlot, which is
// indexed by the slot's bit: Arrows 0x800, Bullets 0x1000, Bolts 0x2000.
static int32_t GetAmmunitionSlotIndex(const CNWSItem *pLauncher)
{
    switch (pLauncher->m_nBaseItem)
    {
        case Constants::BaseItem::Longbow:
        case Constants::BaseItem::Shortbow:
            return __builtin_ctz(Constants::EquipmentSlot::Arrows);

        case Constants::BaseItem::HeavyCrossbow:
        case Constants::BaseItem::LightCrossbow:
            return __builtin_ctz(Constants::EquipmentSlot::Bolts);

        default:
            return __builtin_ctz(Constants::EquipmentSlot::Bullets);
    }
}

// Using up a shot's ammunition: nothing is ever used up, thrown weapons included.
static Hooks::Hook s_ResolveAmmunitionHook = Hooks::HookFunction(&CNWSCreature::ResolveAmmunition,
    +[](CNWSCreature*, uint32_t) -> void {}, Hooks::Order::Final);


// ResolveRangedAttack asks how many of an attack action's attacks may be fired:
// all of them. For a launcher the engine counts the stack, and with none in the
// slot looks in the pack for one to equip. For a dart, shuriken, or throwing axe
// it answers with the equipped stack size, and the module's throwing weapons do
// not stack (baseitems.2da Stacking 1), so each of the round's three attack
// actions fired one attack and every thrower had 3 APR.
static Hooks::Hook s_GetAmmunitionAvailableHook = Hooks::HookFunction(&CNWSCreature::GetAmmunitionAvailable,
    +[](CNWSCreature *pCreature, int32_t nNumAttacks) -> int32_t
    {
        auto *pItem = pCreature->m_pInventory->GetItemInSlot(Constants::EquipmentSlot::RightHand);

        if (IsLauncher(pItem) || IsThrownWeapon(pItem))
            return nNumAttacks;

        return s_GetAmmunitionAvailableHook->CallOriginal<int32_t>(pCreature, nNumAttacks);
    }, Hooks::Order::Early);


// Queues the projectile, by the id of the item that flies. With no ammunition
// it queues OBJECT_INVALID, logging a warning for every shot, and the event then
// sends no projectile at all. So the launcher stands in for its ammunition while
// the engine looks, as a thrown weapon is its own: the slot is put back before
// anything else can see it, and the event only reads the item's damage
// properties, to pick the projectile. A Weapon Rune's element is not among them:
// the module gives that in PROJECTILE_TYPE, below.
static Hooks::Hook s_ResolveSafeProjectileHook = Hooks::HookFunction(&CNWSCreature::ResolveSafeProjectile,
    +[](CNWSCreature *pCreature, uint32_t nTimeIndex, int32_t nAttackIndex) -> void
    {
        auto *pInventory = pCreature->m_pInventory;
        auto *pItem = pInventory->GetItemInSlot(Constants::EquipmentSlot::RightHand);

        if (!IsLauncher(pItem))
        {
            s_ResolveSafeProjectileHook->CallOriginal<void>(pCreature, nTimeIndex, nAttackIndex);
            return;
        }

        ObjectID &oidSlot = pInventory->m_pEquipSlot[GetAmmunitionSlotIndex(pItem)];
        const ObjectID oidAmmunition = oidSlot;

        if (!Utils::AsNWSItem(Utils::GetGameObject(oidAmmunition)))
            oidSlot = pItem->m_idSelf;

        s_ResolveSafeProjectileHook->CallOriginal<void>(pCreature, nTimeIndex, nAttackIndex);

        oidSlot = oidAmmunition;
    }, Hooks::Order::Early);


// The projectile a creature's shots and throws are drawn as, whatever it fires: its
// PROJECTILE_TYPE local, a DamageRangedProjectile of ammunitiontypes.2da, 0 or unset
// for the item's own. 1 to 5 are the base game's elements and 8 on are the module's.
// 6 and 7 are a spell's, which come through here too and are left alone.
// NWNX_Creature_OverrideRangedProjectileVFX does the same, but takes nothing over 6.
static Hooks::Hook s_BroadcastSafeProjectileHook = Hooks::HookFunction(&CNWSObject::BroadcastSafeProjectile,
    +[](CNWSObject *pThis, ObjectID oidOriginator, ObjectID oidTarget, Vector vOriginator, Vector vTarget, uint32_t nDelta,
        uint8_t nProjectileType, uint32_t nSpellID, uint8_t nAttackResult, uint8_t nProjectilePathType) -> void
    {
        if (nProjectileType != 6 && nProjectileType != 7)
        {
            static CExoString sVarName = "PROJECTILE_TYPE";

            if (auto *pCreature = Utils::AsNWSCreature(Utils::GetGameObject(oidOriginator)))
            {
                const int32_t nType = pCreature->m_ScriptVars.GetInt(sVarName);

                if (nType > 0 && nType <= 255 && nType != 6 && nType != 7)
                    nProjectileType = (uint8_t)nType;
            }
        }

        s_BroadcastSafeProjectileHook->CallOriginal<void>(pThis, oidOriginator, oidTarget, vOriginator, vTarget, nDelta,
            nProjectileType, nSpellID, nAttackResult, nProjectilePathType);
    }, Hooks::Order::Late);


// EquipMostDamagingRangedWeapon (ActionEquipMostDamagingRanged, and the AI's own
// choice) only equips a launcher it has found ammunition for.
static Hooks::Hook s_EquipMostDamagingAmmunitionHook = Hooks::HookFunction(&CNWSCreature::EquipMostDamagingAmmunition,
    +[](CNWSCreature *pCreature, ObjectID oidVersus, CNWSItem *pWeapon) -> int32_t
    {
        const int32_t bFound = s_EquipMostDamagingAmmunitionHook->CallOriginal<int32_t>(pCreature, oidVersus, pWeapon);
        return bFound || IsLauncher(pWeapon);
    }, Hooks::Order::Early);


// The property itself does nothing any more. Launchers made before this still
// carry it, until the module takes it off them (pw_mod_equ).
static Hooks::Hook s_ApplyUnlimitedAmmoHook = Hooks::HookFunction(&CNWSItemPropertyHandler::ApplyUnlimitedAmmo,
    +[](CNWSItemPropertyHandler*, CNWSItem*, CNWItemProperty*, CNWSCreature*, uint32_t, BOOL) -> int32_t
    {
        return 0;
    }, Hooks::Order::Final);

static Hooks::Hook s_RemoveUnlimitedAmmoHook = Hooks::HookFunction(&CNWSItemPropertyHandler::RemoveUnlimitedAmmo,
    +[](CNWSItemPropertyHandler*, CNWSItem*, CNWItemProperty*, CNWSCreature*, uint32_t) -> int32_t
    {
        return 0;
    }, Hooks::Order::Final);



// RISENHOLM MODIFICATION: the module decides on a Cleave when the blow lands.
//
// The engine decides on a Cleave when it RESOLVES an attack, in
// ResolvePostMeleeDamage (8193.37 disassembly at 0x4d2f20), long before the
// blow lands: if the rolled damage is at least the target's hit points, the
// attack is a killing blow and a Cleave is queued there and then. The attack
// event script (pw_mod_attack) runs later, from SignalMeleeDamage as the blow
// lands, and changes the damage a great deal: custom damage resistance,
// Parry and Monk Flow turning hits into misses, and more in the damage event
// after it. A hit that custom DR stopped short of killing still Cleaved, and
// players saw Great Cleave go off with the target still standing (Drallo,
// 2026-10-21). The other way round, script damage that turned a hit into a
// kill got no Cleave, which the module patched by calling
// NWNX_Creature_DoCleaveAttack itself.
//
// With SetScriptedCleave on, the engine's own Cleave is switched off and the
// module queues every Cleave through DoCleaveAttack below, from the damage
// event, where the damage is final. Switching it off means answering "no" to
// HasFeat(Cleave) and HasFeat(Great Cleave) while ResolvePostMeleeDamage
// runs: nothing else in that function asks about either feat, and the branch
// they gate holds every side effect of a Cleave (the new target, the passive
// attack flag, the plain Cleave's per-round count), so nothing is left half
// done. Ranged Cleave, ours alone, is skipped in the ResolvePostRangedDamage
// replacement below.
//
// QueueCleaveAttack is the engine's own branch, read from the disassembly at
// 0x4d31b3-0x4d376f: fewer than 50 attacks in the round, Great Cleave first
// and without limit, plain Cleave while m_nCleaveAttacks lasts, the new
// target from GetNewCombatTarget with the killed creature left out.
// NWNX_Creature_DoCleaveAttack differs in picking the target, by
// GetNearestEnemy within the weapon's reach.

static bool s_bScriptedCleave = false;
static bool s_bInPostMeleeDamage = false;

static_assert(offsetof(CNWSCombatRound, m_nCleaveAttacks) == 0x2f44, "CNWSCombatRound layout changed");
static_assert(offsetof(CNWSCombatRound, m_oidNewAttackTarget) == 0x2f4c, "CNWSCombatRound layout changed");
static_assert(offsetof(CNWSCreature, m_bPassiveAttackBehaviour) == 0x700, "CNWSCreature layout changed");

static bool QueueCleaveAttack(CNWSCreature *pThis, ObjectID oidKilled)
{
    CNWSCombatRound *pCombatRound = pThis->m_pcCombatRound;

    if (!pCombatRound || pCombatRound->GetTotalAttacks() >= 50)
        return false;

    if (pThis->m_pStats->HasFeat(Constants::Feat::GreatCleave))
    {
        if (auto *pNewTarget = pThis->GetNewCombatTarget(oidKilled))
        {
            pCombatRound->m_oidNewAttackTarget = pNewTarget->m_idSelf;
            pCombatRound->AddCleaveAttack(pNewTarget->m_idSelf, true);
            pThis->m_bPassiveAttackBehaviour = true;
            return true;
        }
    }
    else if (pThis->m_pStats->HasFeat(Constants::Feat::Cleave) && pCombatRound->m_nCleaveAttacks > 0)
    {
        if (auto *pNewTarget = pThis->GetNewCombatTarget(oidKilled))
        {
            pCombatRound->m_oidNewAttackTarget = pNewTarget->m_idSelf;
            pCombatRound->AddCleaveAttack(pNewTarget->m_idSelf);
            pThis->m_bPassiveAttackBehaviour = true;
            pCombatRound->m_nCleaveAttacks--;
            return true;
        }
    }

    return false;
}

static Hooks::Hook s_ResolvePostMeleeDamageHook = Hooks::HookFunction(&CNWSCreature::ResolvePostMeleeDamage,
    +[](CNWSCreature *pThis, CNWSObject *pTarget) -> void
    {
        s_bInPostMeleeDamage = s_bScriptedCleave;
        s_ResolvePostMeleeDamageHook->CallOriginal<void>(pThis, pTarget);
        s_bInPostMeleeDamage = false;
    }, Hooks::Order::Early);

static Hooks::Hook s_PostMeleeDamageHasFeatHook = Hooks::HookFunction(&CNWSCreatureStats::HasFeat,
    +[](CNWSCreatureStats *pThis, uint16_t nFeat) -> int32_t
    {
        if (s_bInPostMeleeDamage && (nFeat == Constants::Feat::Cleave || nFeat == Constants::Feat::GreatCleave))
            return false;

        return s_PostMeleeDamageHasFeatHook->CallOriginal<int32_t>(pThis, nFeat);
    }, Hooks::Order::Early);

NWNX_EXPORT ArgumentStack SetScriptedCleave(ArgumentStack&& args)
{
    s_bScriptedCleave = args.extract<int32_t>() != 0;
    LOG_INFO("Scripted Cleave: %s", s_bScriptedCleave ? "on" : "off");
    return {};
}

NWNX_EXPORT ArgumentStack DoCleaveAttack(ArgumentStack&& args)
{
    bool bQueued = false;

    if (auto *pCreature = Utils::PopCreature(args))
    {
        const auto oidKilled = args.extract<ObjectID>();
        bQueued = QueueCleaveAttack(pCreature, oidKilled);
    }

    return bQueued ? 1 : 0;
}


static Hooks::Hook s_ResolvePostRangedDamageHook = Hooks::HookFunction(&CNWSCreature::ResolvePostRangedDamage,
    +[](CNWSCreature *pThis, CNWSObject *pTarget) -> void
    {
        if (!pTarget)
            return;

        CNWSCombatRound *pCombatRound = pThis->m_pcCombatRound;
        CNWSCombatAttackData *pAttackData = pCombatRound->GetAttack(pCombatRound->m_nCurrentAttack);
        int32_t nTotalDamage = pAttackData->GetTotalDamage(true);

        if (!pThis->GetAttackResultHit(pAttackData))
            return;

        if (auto *pCreature = Utils::AsNWSCreature(pTarget))
        {
            if (nTotalDamage >= pCreature->m_nCurrentHitPoints || pAttackData->m_bCoupDeGrace)
            {
                if (!pCreature->m_bIsImmortal && !pCreature->m_bPlotObject)
                    pAttackData->m_bKillingBlow = true;
            }

            static int32_t nMaxRangedCoupDeGraceSquared = std::pow(Globals::Rules()->GetRulesetIntEntry(CRULES_HASHEDSTR("MAX_RANGED_COUP_DE_GRACE"), 10), 2);
            Vector v = pThis->m_vPosition;
            v.x -= pTarget->m_vPosition.x;
            v.y -= pTarget->m_vPosition.y;
            v.z -= pTarget->m_vPosition.z;
            float fMagnitudeSquared = v.x * v.x + v.y * v.y + v.z * v.z;

            if (pAttackData->m_bCoupDeGrace && fMagnitudeSquared <= nMaxRangedCoupDeGraceSquared)
            {
                auto *pEffect = new CGameEffect(true);
                pEffect->m_nType = Constants::EffectTrueType::Death;
                pEffect->m_nSubType = (pEffect->m_nSubType & ~0x7) | Constants::EffectDurationType::Instant;
                pEffect->m_oidCreator = pThis->m_idSelf;
                pEffect->SetInteger(0, false);
                pEffect->SetInteger(1, true);

                pAttackData->m_alstOnHitGameEffects.Add(pEffect);
            }

            // *****
            // NOTE: Devastating Critical stuff would go here.
            // *****

            // RISENHOLM MODIFICATION: Allow Ranged Cleave, unless the module
            // queues its Cleaves itself (SetScriptedCleave, above).
            if (!s_bScriptedCleave &&
                pAttackData->m_bKillingBlow &&
                pAttackData->m_nAttackType != Constants::Feat::WhirlwindAttack &&
                pAttackData->m_nAttackType != Constants::Feat::ImprovedWhirlwind)
            {
                QueueCleaveAttack(pThis, pTarget->m_idSelf);
            }
            // END RISENHOLM MODIFICATION
        }
        else
        {
            if (nTotalDamage >= pTarget->m_nCurrentHitPoints && !pTarget->m_bPlotObject)
                pAttackData->m_bKillingBlow = true;
        }

        if (nTotalDamage <= 0)
        {
            if (!pCombatRound->m_bWeaponSucks)
            {
                if (!pThis->GetIsWeaponEffective(pTarget->m_idSelf, pAttackData->m_nWeaponAttackType == 2))
                {
                    auto *pMessageData = new CNWCCMessageData;
                    pMessageData->m_nType = 3;
                    pMessageData->SetInteger(0, 117);
                    pAttackData->m_alstPendingFeedback.Add(pMessageData);

                    pCombatRound->m_bWeaponSucks = true;
                }
            }
        }
    }, Hooks::Order::Final);


static Hooks::Hook s_AIActionCastSpellHook = Hooks::HookFunction(&CNWSCreature::AIActionCastSpell,
    +[](CNWSCreature* thisPtr, CNWSObjectActionNode *pNode) -> uint32_t
    {
        BOOL bHasted = thisPtr->m_bHasted;

        thisPtr->m_bHasted = false;
        auto retVal = s_AIActionCastSpellHook->CallOriginal<uint32_t>(thisPtr, pNode);
        thisPtr->m_bHasted = bHasted;

        return retVal;
    }, Hooks::Order::Early);

// RISENHOLM MODIFICATION: Slow no longer reduces attacks per round.
//
// This replaces an older GetTotalAttacks hook (0d69b83662, "Risenholm: Slow
// halves amount of attacks", 2021-02-19) that summed the four attack-count
// members and halved the total when m_bSlowed. That hook NEVER DID ANYTHING,
// for five years: the engine has already clamped the count by the time it runs,
// so the sum was 1, and 1/2 == 0 floored straight back to 1 by the std::max(1)
// guard directly beneath it. Deleted rather than left commented out -- vanilla
// GetTotalAttacks (disassembled at 0x6500a0) is
// max(1, onHand + offHand + additional + bonusEffect), i.e. exactly what that
// hook did minus the dead halving, so removing it changes no behaviour.
//
// The real reduction is here, in InitializeNumberOfAttacks (disassembled at
// 0x65010d). Slow does not halve or decrement -- it OVERWRITES the count:
//
//     if (creature->m_bSlowed)
//         m_nOnHandAttacks = GetRulesetIntEntry("SLOWED_ATTACKS", 1);
//
// The ruleset label was recovered by hashing every ruleset.2da entry against
// the FNV-1a constant in the disassembly; ruleset.2da ships SLOWED_ATTACKS = 1.
// That is why the spell description ("lose a single attack per round") never
// matched what players saw, and why patching GetTotalAttacks accomplished
// nothing at all.
//
// Rather than reimplement a function whose body we cannot read, hide the flag
// from the original -- the same trick the AIActionCastSpell hook above uses on
// m_bHasted. This neutralises EVERY slow-based attack reduction inside the
// function, including branches nobody has disassembled, and leaves the other
// slow penalties (-2 AB/AC/reflex, halved movement) alone since those are
// applied elsewhere. Verified in game against Loew, Father of Clay, whose 5 APR
// collapsed to 1 while slowed under the old code.
//
// Editing SLOWED_ATTACKS in ruleset.2da is NOT an alternative: it assigns a
// fixed count, so it can express "slow leaves you 2 attacks" but never "slow
// changes nothing".
static Hooks::Hook s_InitializeNumberOfAttacksHook = Hooks::HookFunction(&CNWSCombatRound::InitializeNumberOfAttacks,
    +[](CNWSCombatRound* thisPtr) -> void
    {
        auto *pCreature = thisPtr->m_pBaseCreature;

        if (!pCreature)
        {
            s_InitializeNumberOfAttacksHook->CallOriginal<void>(thisPtr);
            return;
        }

        const BOOL bSlowed = pCreature->m_bSlowed;
        pCreature->m_bSlowed = false;
        s_InitializeNumberOfAttacksHook->CallOriginal<void>(thisPtr);
        pCreature->m_bSlowed = bSlowed;
    }, Hooks::Order::Early);
// END RISENHOLM MODIFICATION


// ---------------------------------------------------------------------------
// Ability bonuses from one item stack
// ---------------------------------------------------------------------------
//
// Every Ability Bonus and Decrease Ability property becomes an effect of its
// own, created by the item with no spell id
// (CNWSItemPropertyHandler::ApplyAbilityBonus), and stock
// CNWSCreature::GetTotalEffectBonus then counts only the largest of each
// item's effects on an ability -- it looks the creator up with
// GetItemByGameObjectID and keeps one entry per item. So +5 and +1 Strength on
// one item gave +5, and -2 and -1 gave -2.
//
// This replaces the Ability branch, the one GetTotalSTRBonus and its five
// siblings call on every ability read (nothing caches it), with the stock
// rules as read from the 8193.37 disassembly (0x45f4f2 onwards) minus the
// per-item one:
//
//  - an effect with a spell id counts only as the largest of that spell's
//    effects on the ability, bonuses and penalties apart;
//  - every other effect counts in full, an item's now included;
//  - bonuses and penalties are totalled separately, each capped by
//    GetAbilityBonusLimit / GetAbilityPenaltyLimit, and the penalty is taken
//    from the bonus.
//
// Stock keeps at most 50 entries a side and ignores the rest; this tracks at
// most 50 spells a side the same way. Nothing comes near either.
//
// The largest-per-item rule could have been hiding a worn item's effects
// applied twice, which would now double. Checked there is no such path:
// CNWSObject::SaveEffectList skips DURATION_TYPE_EQUIPPED, so a relog does not
// bring equipped effects back from the TURD on top of the re-equip, and
// NWNX_Risenholm_ApplyItemProperties only wakes a dormant item, whose
// permanent properties were never applied (pw_inc_loadout decides dormancy
// before an item goes on, never for one already worn).
//
// Saving throws have the same replacement of their own, below. Every other
// bonus type goes to the original untouched. NWNX_Feat and NWNX_Race hook this
// function Early and call through, so they still run.
//
// Switch: NWNX_RISENHOLM_STACK_ITEM_ABILITIES (bool, default false).

static bool GetStackItemAbilities()
{
    static const bool s_bOn = []() -> bool
    {
        bool b = Config::Get<bool>("STACK_ITEM_ABILITIES", false);
        LOG_INFO("Ability bonuses from one item stack: %s", b ? "on" : "off");
        return b;
    }();

    return s_bOn;
}

static const bool s_bStackItemAbilitiesLogged = (GetStackItemAbilities(), true);


// ---------------------------------------------------------------------------
// Saving throw bonuses from one item stack
// ---------------------------------------------------------------------------
//
// The per-item rule above holds for saves too: of all an item's save effects
// that apply to a roll, stock counts only the largest. A helm with +3 Will and
// +4 against mind-affecting therefore gave +3 on the sheet and +4 against a
// mind effect, the +3 lost, where the same two on separate items gave +7
// (Gerhardt's helm, 2026-12-28).
//
// This replaces the SavingThrow branch with the stock rules as read from the
// 8193.37 disassembly (0x460150 onwards) minus the per-item one:
//
//  - an effect counts if it is for this save or for all of them, for this kind
//    of danger or for any, and for the race and alignment of what is being
//    saved against. An area of effect stands for the creature that made it;
//    with no creature at all, only effects for any race and alignment count;
//  - an effect with a spell id counts only as the largest of that spell's, or
//    of its item's if an item made it, bonuses and penalties apart. An item's
//    properties carry no spell id, so all of them now count in full;
//  - bonuses and penalties are totalled separately, each capped by
//    GetSavingThrowBonusLimit, and the penalty is taken from the bonus;
//  - Sacred Defense adds half the Divine Champion levels, past the cap.
//
// SavingThrowRoll asks up to three times for one roll (the danger, then
// spells, less the general total), and they all come through here, so they
// agree on what the general total is.
//
// Switch: NWNX_RISENHOLM_STACK_ITEM_SAVES (bool, default true).

static bool GetStackItemSaves()
{
    static const bool s_bOn = []() -> bool
    {
        bool b = Config::Get<bool>("STACK_ITEM_SAVES", true);
        LOG_INFO("Saving throw bonuses from one item stack: %s", b ? "on" : "off");
        return b;
    }();

    return s_bOn;
}

static const bool s_bStackItemSavesLogged = (GetStackItemSaves(), true);

static int32_t GetStackedSaveBonus(CNWSCreature *pCreature, CNWSObject *pVersus, uint8_t nSave, uint8_t nSaveVersus)
{
    auto *pServerExoApp = Globals::AppManager()->m_pServerExoApp;
    CNWSCreature *pVersusCreature = nullptr;

    if (pVersus)
    {
        pVersusCreature = pVersus->AsNWSCreature();

        if (!pVersusCreature)
        {
            if (auto *pAreaOfEffect = pVersus->AsNWSAreaOfEffectObject())
                pVersusCreature = pServerExoApp->GetCreatureByGameObjectID(pAreaOfEffect->m_oidCreator);
        }
    }

    int32_t nVersusRace = -1;
    int32_t nVersusLawChaos = -1;
    int32_t nVersusGoodEvil = -1;

    if (pVersusCreature && pVersusCreature->m_pStats)
    {
        nVersusRace = pVersusCreature->m_pStats->m_nRace;
        nVersusLawChaos = pVersusCreature->m_pStats->GetSimpleAlignmentLawChaos();
        nVersusGoodEvil = pVersusCreature->m_pStats->GetSimpleAlignmentGoodEvil();
    }

    constexpr int32_t MaxSources = 50;

    // A spell's id, or the id of the item that made the effect.
    struct SourceEntry
    {
        bool bItem;
        uint32_t nId;
        int32_t nAmount;
    };

    // [0] bonuses, [1] penalties.
    SourceEntry sources[2][MaxSources];
    int32_t nSources[2] = {0, 0};
    int32_t nTotal[2] = {0, 0};

    // Sorted by type, as for abilities.
    auto &effects = pCreature->m_appliedEffects;

    for (int32_t i = pCreature->m_pStats->m_nSavingThrowBonusPtr; i < effects.num; i++)
    {
        auto *pEffect = effects.element[i];

        if (pEffect->m_nType < Constants::EffectTrueType::SavingThrowIncrease ||
            pEffect->m_nType > Constants::EffectTrueType::SavingThrowDecrease)
            break;

        const int32_t nEffectSave = pEffect->GetInteger(1);
        const int32_t nEffectVersus = pEffect->GetInteger(2);
        const int32_t nEffectRace = pEffect->GetInteger(3);
        const int32_t nEffectLawChaos = pEffect->GetInteger(4);
        const int32_t nEffectGoodEvil = pEffect->GetInteger(5);

        if ((nEffectSave != 0 && nEffectSave != nSave) ||
            (nEffectVersus != 0 && nEffectVersus != nSaveVersus) ||
            (nEffectRace != Constants::RacialType::Invalid && nEffectRace != nVersusRace) ||
            (nEffectLawChaos != 0 && nEffectLawChaos != nVersusLawChaos) ||
            (nEffectGoodEvil != 0 && nEffectGoodEvil != nVersusGoodEvil))
            continue;

        const int nSide = pEffect->m_nType == Constants::EffectTrueType::SavingThrowDecrease ? 1 : 0;
        const int32_t nAmount = pEffect->GetInteger(0);

        if (pEffect->m_nSpellId == ~0u)
        {
            nTotal[nSide] += nAmount;
            continue;
        }

        const bool bItem = pServerExoApp->GetItemByGameObjectID(pEffect->m_oidCreator) != nullptr;
        const uint32_t nId = bItem ? pEffect->m_oidCreator : pEffect->m_nSpellId;
        int32_t j = 0;

        while (j < nSources[nSide] && (sources[nSide][j].bItem != bItem || sources[nSide][j].nId != nId))
            j++;

        if (j < nSources[nSide])
            sources[nSide][j].nAmount = std::max(sources[nSide][j].nAmount, nAmount);
        else if (j < MaxSources)
            sources[nSide][nSources[nSide]++] = {bItem, nId, nAmount};
    }

    for (int nSide = 0; nSide < 2; nSide++)
    {
        for (int32_t j = 0; j < nSources[nSide]; j++)
            nTotal[nSide] += sources[nSide][j].nAmount;
    }

    const int32_t nLimit = pServerExoApp->GetSavingThrowBonusLimit();
    int32_t nBonus = std::min(nTotal[0], nLimit);
    const int32_t nPenalty = std::min(nTotal[1], nLimit);

    if (pCreature->m_pStats->HasFeat(Constants::Feat::SacredDefense1))
        nBonus += pCreature->m_pStats->GetNumLevelsOfClass(Constants::ClassType::DivineChampion) / 2;

    return nBonus - nPenalty;
}

static Hooks::Hook s_GetTotalEffectBonusHook = Hooks::HookFunction(&CNWSCreature::GetTotalEffectBonus,
    +[](CNWSCreature *thisPtr, uint8_t nEffectBonusType, CNWSObject *pObject, BOOL bElementalDamage, BOOL bForceMax,
            uint8_t nSaveType, uint8_t nSpecificType, uint8_t nSkill, uint8_t nAbilityScore, BOOL bOffHand) -> int32_t
    {
        if (nEffectBonusType == Constants::EffectBonusType::SavingThrow && GetStackItemSaves() && thisPtr->m_pStats)
            return GetStackedSaveBonus(thisPtr, pObject, nSaveType, nSpecificType);

        if (nEffectBonusType != Constants::EffectBonusType::Ability || !GetStackItemAbilities() || !thisPtr->m_pStats)
        {
            return s_GetTotalEffectBonusHook->CallOriginal<int32_t>(thisPtr, nEffectBonusType, pObject, bElementalDamage,
                                                                    bForceMax, nSaveType, nSpecificType, nSkill,
                                                                    nAbilityScore, bOffHand);
        }

        constexpr int32_t MaxSpells = 50;

        struct SpellEntry
        {
            uint32_t nSpellId;
            int32_t nAmount;
        };

        // [0] bonuses, [1] penalties.
        SpellEntry spells[2][MaxSpells];
        int32_t nSpells[2] = {0, 0};
        int32_t nTotal[2] = {0, 0};

        // The engine keeps applied effects sorted by type, and m_nAbilityPtr
        // is where the ability ones begin, as stock walks them.
        auto &effects = thisPtr->m_appliedEffects;

        for (int32_t i = thisPtr->m_pStats->m_nAbilityPtr; i < effects.num; i++)
        {
            auto *pEffect = effects.element[i];

            if (pEffect->m_nType < Constants::EffectTrueType::AbilityIncrease ||
                pEffect->m_nType > Constants::EffectTrueType::AbilityDecrease)
                break;

            if (pEffect->GetInteger(0) != nAbilityScore)
                continue;

            const int nSide = pEffect->m_nType == Constants::EffectTrueType::AbilityDecrease ? 1 : 0;
            const int32_t nAmount = pEffect->GetInteger(1);

            if (pEffect->m_nSpellId == ~0u)
            {
                nTotal[nSide] += nAmount;
                continue;
            }

            int32_t j = 0;

            while (j < nSpells[nSide] && spells[nSide][j].nSpellId != pEffect->m_nSpellId)
                j++;

            if (j < nSpells[nSide])
                spells[nSide][j].nAmount = std::max(spells[nSide][j].nAmount, nAmount);
            else if (j < MaxSpells)
                spells[nSide][nSpells[nSide]++] = {pEffect->m_nSpellId, nAmount};
        }

        for (int nSide = 0; nSide < 2; nSide++)
        {
            for (int32_t j = 0; j < nSpells[nSide]; j++)
                nTotal[nSide] += spells[nSide][j].nAmount;
        }

        auto *pServerExoApp = Globals::AppManager()->m_pServerExoApp;
        const int32_t nBonus = std::min(nTotal[0], pServerExoApp->GetAbilityBonusLimit());
        const int32_t nPenalty = std::min(nTotal[1], pServerExoApp->GetAbilityPenaltyLimit());

        return nBonus - nPenalty;
    }, Hooks::Order::Final);


static Hooks::Hook s_GetDEXModHook = Hooks::HookFunction(&CNWSCreatureStats::GetDEXMod,
    +[](CNWSCreatureStats* thisPtr, BOOL bUseArmourPenalty) -> char
    {
        int32_t nMaxDexMod = 0;

        if (bUseArmourPenalty)
        {
            static CExoString sVarName = "MAGE_ARMOR";
            auto *pScriptVarTable = Utils::GetScriptVarTable(thisPtr->m_pBaseCreature);

            if (auto *pChestItem = thisPtr->m_pBaseCreature->m_pInventory->GetItemInSlot(Constants::EquipmentSlot::Chest))
            {
                int32_t nArmorClass = pChestItem->ComputeArmorClass();
                Globals::Rules()->m_p2DArrays->GetArmorTable()->GetINTEntry(nArmorClass, "DEXBONUS", &nMaxDexMod);

                // RISENHOLM MODIFICATION: If creature has Mage Armor, set max dex bonus limit to 5
                if (pScriptVarTable && pScriptVarTable->GetInt(sVarName))
                {
                    nMaxDexMod = std::min(5, nMaxDexMod);
                }
                // END RISENHOLM MODIFICATION
            }
            else
            {
                // RISENHOLM MODIFICATION: If creature has Mage Armor, set max dex bonus limit to 5
                if (pScriptVarTable && pScriptVarTable->GetInt(sVarName))
                    nMaxDexMod = 5;
                else
                    nMaxDexMod = 10;
                // END RISENHOLM MODIFICATION
            }
        }

        if (nMaxDexMod > 0)
        {
            // RISENHOLM MODIFICATION: Add highest mental ability mod to dex mod if creature has the Strategic Defense feat
            // Or Constitution mod with Robust Defense
            char nDexMod = thisPtr->m_nDexterityModifier;
            if (thisPtr->HasFeat(1237/*Strategic Defense*/))
                nDexMod += std::max({thisPtr->m_nWisdomModifier, thisPtr->m_nIntelligenceModifier, thisPtr->m_nCharismaModifier});
            if (thisPtr->HasFeat(1376/*Robust Defense*/))
                nDexMod += thisPtr->m_nConstitutionModifier;
            // END RISENHOLM MODIFICATION

            return std::min(nDexMod, (char)nMaxDexMod);
        }
        else
            return thisPtr->m_nDexterityModifier;
    }, Hooks::Order::Final);
static Hooks::Hook s_ItemComputeArmorClassHook = Hooks::HookFunction(&CNWSItem::ComputeArmorClass,
    +[](CNWSItem *thisPtr) -> int32_t
    {
        if (Globals::Rules()->m_pBaseItemArray->GetBaseItem(thisPtr->m_nBaseItem)->m_nModelType != 3)
        {
            switch (thisPtr->m_nBaseItem)
            {
                case Constants::BaseItem::SmallShield:
                case Constants::BaseItem::LargeShield:
                case Constants::BaseItem::TowerShield:
                    return 2;

                default:
                    return 0;
            }
        }

        float fACBonus;
        Globals::Rules()->m_p2DArrays->GetPartsChest()->GetFLOATEntry(thisPtr->m_nArmorModelPart[7], "ACBonus", &fACBonus);

        // RISENHOLM MODIFICATION: If creature has Mage Armor, return 5 if ACBonus is lower than 5
        if (auto *pCreature = Utils::AsNWSCreature(Utils::GetGameObject(thisPtr->m_oidPossessor)))
        {
            static CExoString sVarName = "MAGE_ARMOR";
            auto *pScriptVarTable = Utils::GetScriptVarTable(pCreature);
            if (pScriptVarTable && pScriptVarTable->GetInt(sVarName))
            {
                return std::max(5, (int32_t)fACBonus);
            }
        }
        // END RISENHOLM MODIFICATION

        return (int32_t)fACBonus;
    }, Hooks::Order::Final);
static Hooks::Hook s_CreatureComputeArmourClassHook = Hooks::HookFunction(&CNWSCreature::ComputeArmourClass,
    +[](CNWSCreature *thisPtr, CNWSItem *pItemToEquip, BOOL, BOOL) -> void
    {
        bool bSendFeedbackMessage = false;
        auto *pInventory = thisPtr->m_pInventory;
        auto *pArmorTable = Globals::Rules()->m_p2DArrays->GetArmorTable();
        auto *pStats = thisPtr->m_pStats;

        if (auto *pChestItem = pInventory->GetItemInSlot(Constants::EquipmentSlot::Chest))
        {
            if (pChestItem == pItemToEquip)
            {
                int32_t nACArmor = pItemToEquip->ComputeArmorClass();
                int32_t nArcaneSpellFailure = 0;
                int32_t nArmorCheckPenalty = 0;

                pArmorTable->GetINTEntry(nACArmor, "ARCANEFAILURE%", &nArcaneSpellFailure);

                // RISENHOLM MODIFICATION: The check penalty follows the armour actually worn, not
                // nACArmor. Under Mage Armor, ComputeArmorClass floors the armour at base AC 5
                // (s_ItemComputeArmorClassHook), and row 5's ACCHECK is -5, so a robe cost its
                // wearer a chainmail coat's penalty. The spell grants base AC 5 and caps Dex at
                // +5; it was never meant to cost skills. Read from the chest part the same way
                // the item hook does, before its floor.
                float fWornAC = 0.0f;
                Globals::Rules()->m_p2DArrays->GetPartsChest()->GetFLOATEntry(pItemToEquip->m_nArmorModelPart[7], "ACBonus", &fWornAC);
                pArmorTable->GetINTEntry((int32_t)fWornAC, "ACCHECK", &nArmorCheckPenalty);
                // END RISENHOLM MODIFICATION

                // NOTE: Monk/Ranger Too High Armor AC Warning Messages would go here.

                pStats->m_nBaseArmorArcaneSpellFailure = nArcaneSpellFailure;
                pStats->m_nArmorCheckPenalty = nArmorCheckPenalty;
                pStats->m_nACArmorBase = nACArmor;

                bSendFeedbackMessage = true;
            }
        }
        else
        {
            // RISENHOLM MODIFICATION: Do Mage Armor stuff when creature is not wearing chest armor
            static CExoString sVarName = "MAGE_ARMOR";
            auto *pScriptVarTable = Utils::GetScriptVarTable(thisPtr);
            if (pScriptVarTable && pScriptVarTable->GetInt(sVarName))
            {
                int32_t nACArmor = 5;
                int32_t nArcaneSpellFailure = 0;

                pArmorTable->GetINTEntry(nACArmor, "ARCANEFAILURE%", &nArcaneSpellFailure);

                // No ACCHECK read: an unarmoured Mage Armor wearer has no check penalty. Taking
                // row 5's gave every such caster -5 (see the chest-item branch above).
                pStats->m_nBaseArmorArcaneSpellFailure = nArcaneSpellFailure;
                pStats->m_nArmorCheckPenalty = 0;
                pStats->m_nACArmorBase = nACArmor;
            }
            else
            {
                pStats->m_nBaseArmorArcaneSpellFailure = 0;
                pStats->m_nArmorCheckPenalty = 0;
                pStats->m_nACArmorBase = 0;
            }

            if (!pItemToEquip || pItemToEquip->m_nBaseItem == Constants::BaseItem::Armor)
                bSendFeedbackMessage = true;
            // END RISENHOLM MODIFICATION
        }

        auto IsShield = [](CNWSItem *pItem) -> bool
        {
            return pItem->m_nBaseItem == Constants::BaseItem::SmallShield ||
                   pItem->m_nBaseItem == Constants::BaseItem::LargeShield ||
                   pItem->m_nBaseItem == Constants::BaseItem::TowerShield;
        };

        if (auto *pShieldItem = pInventory->GetItemInSlot(Constants::EquipmentSlot::LeftHand))
        {
            if (pShieldItem == pItemToEquip && IsShield(pShieldItem))
            {
                CNWBaseItem *pBaseItem = Globals::Rules()->m_pBaseItemArray->GetBaseItem(pShieldItem->m_nBaseItem);

                pStats->m_nBaseShieldArcaneSpellFailure = pBaseItem->m_nArcaneSpellFailure;
                pStats->m_nShieldCheckPenalty = pBaseItem->m_nArmorCheckPenalty;
                pStats->m_nACShieldBase = pItemToEquip->ComputeArmorClass();

                bSendFeedbackMessage = true;
            }
        }
        else if (pItemToEquip && IsShield(pItemToEquip))
        {
            pStats->m_nBaseShieldArcaneSpellFailure = 0;
            pStats->m_nShieldCheckPenalty = 0;
            pStats->m_nACShieldBase = 0;

            bSendFeedbackMessage = true;
        }

        if (bSendFeedbackMessage)
        {
            int32_t nTotalArcaneSpellFailure = std::max(0, std::min(100, (char)(pStats->m_nBaseArmorArcaneSpellFailure +
                                               pStats->m_nBaseShieldArcaneSpellFailure) + pStats->m_nArcaneSpellFailure));
            int32_t nTotalArmorCheckPenalty = pStats->m_nShieldCheckPenalty + pStats->m_nArmorCheckPenalty;

            auto *pMessageData = new CNWCCMessageData;
            pMessageData->SetInteger(0, nTotalArcaneSpellFailure);
            pMessageData->SetInteger(1, nTotalArmorCheckPenalty);

            thisPtr->SendFeedbackMessage(71, pMessageData);
        }
    }, Hooks::Order::Final);

// ---------------------------------------------------------------------------
// Dormant equipment
// ---------------------------------------------------------------------------
//
// A character's loadout is the Bound equipment they last rested in, or last
// wore at Well Water (pw_inc_loadout.nss). Anything else Bound they put on is
// DORMANT: it is worn and looks the part, but none of its own properties reach
// the wearer, so a player can change clothes or swap a helmet for a hat without
// changing their build. The module marks a dormant item with the
// LOADOUT_DORMANT local, and this is what honours the mark.
//
// Every passive property reaches the wearer through
// CNWSItemPropertyHandler::OnItemPropertyApplied -- on equip
// (CNWSItem::ApplyItemProperties, from CNWSCreature::EquipItem), at login (the
// same call with bLoadingGame set, from ReadItemsFromGff), and when a property
// is added to an item already worn (CNWSEffectListHandler::OnApplyItemProperty).
// Read from the 8193.37 decompilation. Refusing it there covers all three, and
// leaves the item itself untouched: its properties stay on it, so Examine,
// item value, the orbs, and every other reader still see a whole item.
//
// Order::Early puts this outside NWNX_Events' hook on the same function, which
// sits at Order::Latest, so a dormant item skips that too -- and with it
// pw_mod_iprpappb, the module's handler for its custom properties (Stamina,
// Dash Speed, DR Threshold, and the rest), which is what we want.
//
// Only the item's own PERMANENT properties sleep. A temporary one is something
// cast on the item while it is worn -- an oil, a weapon enhancement, Magic
// Vestment, elemental damage on a monk's gloves -- and the spell paid for it,
// so it applies whatever the item underneath is doing. The engine keeps the
// distinction in CNWItemProperty::m_nDurationType, 1 for temporary and 2 for
// permanent, the same values as the DURATION_TYPE_* constants
// (CNWSEffectListHandler::OnApplyItemProperty, 8193.37).
//
// Removal is refused in step, by the same test. A dormant item's permanent
// properties were never applied, so there is nothing to take off, and the
// Events docs warn that skipping the apply of Bonus Spell Slot or Unlimited
// Ammunition without also skipping its removal goes wrong. The engine runs the
// module's OnUnequip script BEFORE it removes the properties
// (CNWSCreature::UnequipItem), so pw_mod_unequ leaves the mark for a zero
// delay to clear, and both halves see it.
static bool GetIsItemDormant(CNWSItem *pItem)
{
    static CExoString sVarName = "LOADOUT_DORMANT";
    auto *pScriptVarTable = pItem ? Utils::GetScriptVarTable(pItem) : nullptr;
    return pScriptVarTable && pScriptVarTable->GetInt(sVarName);
}

static bool GetIsItemPropertyDormant(CNWSItem *pItem, CNWItemProperty *pItemProperty)
{
    constexpr uint8_t DurationTypeTemporary = 1;

    return (!pItemProperty || pItemProperty->m_nDurationType != DurationTypeTemporary) && GetIsItemDormant(pItem);
}

// For the Cast Spell refusals, which unlike the property hooks can meet an
// item that is not being worn. The mark is only meant to exist while it is,
// but an unequip the engine makes without running OnUnequip would leave it
// behind, and an item in a pack should never be refused for it.
static bool GetIsWornItemDormant(CNWSItem *pItem)
{
    if (!GetIsItemDormant(pItem))
        return false;

    auto *pCreature = Utils::AsNWSCreature(Utils::GetGameObject(pItem->m_oidPossessor));
    return pCreature && pCreature->m_pInventory && pCreature->m_pInventory->GetSlotFromItem(pItem);
}

// Hooked by mangled symbol, as NWNX_Events does, NOT &CNWSItemPropertyHandler::
// OnItemPropertyApplied: both functions are virtual (overrides of
// CItemPropertyApplierRemover), so the member pointer holds a vtable offset
// rather than a code address, and hooking it segfaulted the server as the
// plugin loaded (2026-09-26).
static Hooks::Hook s_DormantItemPropertyAppliedHook = Hooks::HookFunction(Functions::_ZN23CNWSItemPropertyHandler21OnItemPropertyAppliedEP8CNWSItemP15CNWItemPropertyP12CNWSCreatureji,
    +[](CNWSItemPropertyHandler *thisPtr, CNWSItem *pItem, CNWItemProperty *pItemProperty, CNWSCreature *pCreature,
            uint32_t nInventorySlot, BOOL bLoadingGame) -> int32_t
    {
        if (GetIsItemPropertyDormant(pItem, pItemProperty))
            return 0;

        return s_DormantItemPropertyAppliedHook->CallOriginal<int32_t>(thisPtr, pItem, pItemProperty, pCreature,
                                                                       nInventorySlot, bLoadingGame);
    }, Hooks::Order::Early);

static Hooks::Hook s_DormantItemPropertyRemovedHook = Hooks::HookFunction(Functions::_ZN23CNWSItemPropertyHandler21OnItemPropertyRemovedEP8CNWSItemP15CNWItemPropertyP12CNWSCreaturej,
    +[](CNWSItemPropertyHandler *thisPtr, CNWSItem *pItem, CNWItemProperty *pItemProperty, CNWSCreature *pCreature,
            uint32_t nInventorySlot) -> int32_t
    {
        if (GetIsItemPropertyDormant(pItem, pItemProperty))
            return 0;

        return s_DormantItemPropertyRemovedHook->CallOriginal<int32_t>(thisPtr, pItem, pItemProperty, pCreature,
                                                                       nInventorySlot);
    }, Hooks::Order::Early);

// Wakes an item that was dormant while worn, once the module has cleared its
// LOADOUT_DORMANT mark: at a rest, or on reaching Well Water. The same steps
// CNWSCreature::EquipItem takes around putting an item in its slot, minus the
// slot itself, which it already holds. Nothing to do for an item not worn by
// oCreature -- GetSlotFromItem answers 0 for that.
//
// Permanent properties only. CNWSItem::ApplyItemProperties would do the loop
// below over every passive property, but the temporary ones were never asleep
// -- the hooks above let them through -- so they are on the wearer already, and
// applying them again would stack a second Magic Vestment on the first.
NWNX_EXPORT ArgumentStack ApplyItemProperties(ArgumentStack&& args)
{
    constexpr uint8_t DurationTypeTemporary = 1;

    auto *pCreature = Utils::PopCreature(args);
    auto *pItem = Utils::PopItem(args);

    if (!pCreature || !pItem || GetIsItemDormant(pItem))
        return false;

    const uint32_t nSlot = pCreature->m_pInventory->GetSlotFromItem(pItem);

    if (!nSlot)
        return false;

    auto *pAIMaster = Globals::AppManager()->m_pServerExoApp->GetServerAIMaster();

    for (int32_t i = 0; i < pItem->m_lstPassiveProperties.num; i++)
    {
        auto *pItemProperty = pItem->GetPassiveProperty(i);

        if (pItemProperty && pItemProperty->m_nDurationType != DurationTypeTemporary)
            pAIMaster->OnItemPropertyApplied(pItem, pItemProperty, pCreature, nSlot, false);
    }

    pCreature->ComputeArmourClass(pItem, true, false);
    pCreature->m_pStats->UpdateCombatInformation();

    return true;
}

// ---------------------------------------------------------------------------
// Equipped weight
// ---------------------------------------------------------------------------
//
// The engine keeps a creature's equipped weight as a running total,
// CNWSCreature::m_nEquippedWeight: EquipItem adds the item's weight once it is
// in its slot, UnequipItem subtracts it once it is out, and nothing recomputes
// it. ComputeTotalWeightCarried is that total plus a fresh sum of the pack
// (CItemRepository::CalculateContentsWeight walks the pack every time), and
// UpdateEncumbranceState stores the result in m_nTotalWeightCarried, which is
// the figure CNWSMessage sends the client.
//
// So a worn item whose weight changes leaves the total wrong by the
// difference: EquipItem added one weight and UnequipItem subtracts another.
// The item's own weight stays right throughout -- CNWSItem::ComputeWeight
// rebuilds it from its base item and its Base Item Weight Reduction, Weight
// Increase, and Enhanced Container properties (types 11, 81, and 32) whenever
// one is added or removed -- but the running total is never told.
//
// The module does exactly this on every equip. OnPlayerEquipItem is queued as
// a CScriptEvent from EquipItem and runs after the weight went on; pw_mod_equ
// then adds Magic Vestment's 80% weight reduction to the armour and mirrors a
// main hand's Base Item Weight Reduction onto the off-hand. pw_mod_unequ
// removes them again, but OnPlayerUnEquipItem runs synchronously at the top of
// UnequipItem and RemoveItemProperty is queued (CServerAIMaster::
// AddEventDeltaTime), so the property is still on when UnequipItem subtracts
// the reduced weight. Every cycle leaked the difference upward -- 80% of the
// armour's weight per swap under Magic Vestment. Reported 2026-09-29 as weight
// going up on unequipping and re-equipping.
//
// Rather than chase every path that changes a worn item's weight, stop
// trusting the running total: rebuild it from the slots before every
// UpdateEncumbranceState. ComputeTotalEquippedWeight is the engine's own sum
// over the fourteen equipment slots, and MergeItem already assigns it to the
// same field. The engine calls UpdateEncumbranceState after every equip,
// unequip, pack change, and weight-property change, so the total is right
// whenever anyone looks, and a character carrying a leak from before heals on
// their next update. Fourteen slot lookups per call; it is on no per-frame
// path.
//
// Read from the 8193.37 decompilation and disassembly, 2026-09-29: EquipItem,
// UnequipItem, ComputeTotalWeightCarried, UpdateEncumbranceState,
// ExecuteCommandRemoveItemProperty, and CNWSEffectListHandler's item property
// apply and remove, which recompute the item and call UpdateEncumbranceState
// but never touch m_nEquippedWeight.
static Hooks::Hook s_UpdateEncumbranceStateHook = Hooks::HookFunction(&CNWSCreature::UpdateEncumbranceState,
    +[](CNWSCreature *pThis, BOOL bDisplayFeedback) -> void
    {
        pThis->m_nEquippedWeight = pThis->ComputeTotalEquippedWeight();

        s_UpdateEncumbranceStateHook->CallOriginal<void>(pThis, bDisplayFeedback);
    }, Hooks::Order::Early);

// ---------------------------------------------------------------------------
// Bag contents and the encumbrance slow
// ---------------------------------------------------------------------------
//
// UpdateEncumbranceState is the only thing that refreshes
// m_nTotalWeightCarried, and the engine skips it whenever something goes into
// or out of a bag that has no Enhanced Container: Reduced Weight (item
// property 32). CItemRepository::AddItem and RemoveItem call it on the bag's
// owner only when the bag has that property, and a DestroyObject of an item in
// a bag (CNWSItem::EventHandler, event 11) goes through that RemoveItem and
// nothing else. A plain bag emptied by a script leaves its owner carrying the
// old weight, and the old encumbrance, until something else updates them.
// Production, 2026-10-29: players handing in sacks of Building Stone at the
// Material Stores (pw_inc_matstore's HandInMaterial destroys every stack,
// bags included) were left heavy and slowed.
//
// The slow is the second half. UpdateEncumbranceState calls
// ComputeModifiedMovementRate only when the encumbrance state CHANGES, and
// that is what applies the slow: one innate (duration type 4)
// EFFECT_MOVEMENT_SPEED_DECREASE marked with integer 0 = 1, summing the
// detect mode, stealth, and encumbrance penalties. Innate effects go into the
// TURD (SaveEffectList keeps all but equipped ones) and EatTURD applies the
// TURD's effects back onto the freshly loaded creature at a relog. Its state
// was already worked out from its real weight while it loaded, so no change is
// ever seen and the stale slow stays. Toggling stealth or detect mode calls
// ComputeModifiedMovementRate, which removes every such marked effect and
// applies the right one; that is how players got rid of it.
//
// Script SetItemStackSize never updates anyone, bag or not. It writes the new
// count and sends the holder, when the item's own possessor is a creature, a
// feedback message, and that is all (ExecuteCommandSetItemStackSize, 0x6a5620).
// An item's weight is its unit weight times its count (CNWSItem::GetWeight),
// so every stack a script shrinks or grows leaves its carrier's weight stale:
// the one stack the hand-in leaves when a store runs out of room among them.
//
// So: update the owner after any add to or remove from a bag the engine left
// alone, and after any stack size a script sets, and recompute the movement
// rate once the TURD has been eaten.
//
// Read from the 8193.37 decompilation and disassembly, 2026-10-29:
// CItemRepository::AddItem and RemoveItem, CNWSItem::EventHandler,
// UpdateEncumbranceState (0x4931a0, ComputeModifiedMovementRate behind
// "new state != old state"), ComputeModifiedMovementRate,
// CNWSObject::SaveEffectList, CNWSPlayer::EatTURD, and
// ExecuteCommandSetItemStackSize.
static void RH_UpdateBagOwnerEncumbrance(CItemRepository *pRepository)
{
    auto *pBag = Utils::AsNWSItem(Utils::GetGameObject(pRepository->m_oidParent));

    // A creature's own pack (its repository's parent is the creature) is
    // handled by the creature's AcquireItem and RemoveItem; a bag with
    // Reduced Weight by the engine itself.
    if (!pBag || pBag->GetPropertyByTypeExists(32))
        return;

    if (auto *pOwner = Utils::AsNWSCreature(Utils::GetGameObject(pBag->m_oidPossessor)))
        pOwner->UpdateEncumbranceState(true);
}

static Hooks::Hook s_BagAddItemHook = Hooks::HookFunction(&CItemRepository::AddItem,
    +[](CItemRepository *pThis, CNWSItem **ppItem, uint8_t x, uint8_t y, BOOL bAllowEncumbrance, BOOL bMergeItem) -> BOOL
    {
        auto bResult = s_BagAddItemHook->CallOriginal<BOOL>(pThis, ppItem, x, y, bAllowEncumbrance, bMergeItem);

        if (bResult)
            RH_UpdateBagOwnerEncumbrance(pThis);

        return bResult;
    }, Hooks::Order::Late);

static Hooks::Hook s_BagRemoveItemHook = Hooks::HookFunction(&CItemRepository::RemoveItem,
    +[](CItemRepository *pThis, CNWSItem *pItem) -> BOOL
    {
        auto bResult = s_BagRemoveItemHook->CallOriginal<BOOL>(pThis, pItem);

        if (bResult)
            RH_UpdateBagOwnerEncumbrance(pThis);

        return bResult;
    }, Hooks::Order::Late);

// The item is the command's first argument, so on top of the stack: read it
// and put it back for the original, as Plugins/Effect's ApplyEffectOnObject
// hook does with its duration type.
static Hooks::Hook s_SetItemStackSizeHook = Hooks::HookFunction(&CNWSVirtualMachineCommands::ExecuteCommandSetItemStackSize,
    +[](CNWSVirtualMachineCommands *pThis, int32_t nCommandId, int32_t nParameters) -> int32_t
    {
        ObjectID oidItem = Constants::OBJECT_INVALID;

        if (!g_pVirtualMachine->StackPopObject(&oidItem))
            return Constants::VMError::StackUnderflow;

        if (!g_pVirtualMachine->StackPushObject(oidItem))
            return Constants::VMError::StackOverflow;

        auto nResult = s_SetItemStackSizeHook->CallOriginal<int32_t>(pThis, nCommandId, nParameters);

        if (auto *pItem = Utils::AsNWSItem(Utils::GetGameObject(oidItem)))
        {
            ObjectID oidHolder = pItem->m_oidPossessor;

            // In a bag: the bag's holder carries it.
            if (auto *pBag = Utils::AsNWSItem(Utils::GetGameObject(oidHolder)))
                oidHolder = pBag->m_oidPossessor;

            if (auto *pHolder = Utils::AsNWSCreature(Utils::GetGameObject(oidHolder)))
                pHolder->UpdateEncumbranceState(true);
        }

        return nResult;
    }, Hooks::Order::Late);

static Hooks::Hook s_EatTURDMovementHook = Hooks::HookFunction(&CNWSPlayer::EatTURD,
    +[](CNWSPlayer *pPlayer, CNWSPlayerTURD *pTURD) -> void
    {
        s_EatTURDMovementHook->CallOriginal<void>(pPlayer, pTURD);

        if (auto *pCreature = Utils::AsNWSCreature(pPlayer->GetGameObject()))
        {
            pCreature->UpdateEncumbranceState(false);
            pCreature->ComputeModifiedMovementRate();
        }
    }, Hooks::Order::Late);

// ---------------------------------------------------------------------------
// Item uses fire once, and a charged item is never used up
// ---------------------------------------------------------------------------
//
// CNWSCreature::AIActionItemCastSpell (0x499f60, 8193.37) runs in two phases,
// told apart by the time since the action started, which it keeps in the
// node's parameters 7 and 8. Until the conjure time is up (500ms, 2500 for
// some base items) it checks GetUsedActivePropertyUsesLeft, fails the action
// if there are none, and clears m_bLastSpellCast. From then on, EVERY call
// that finds m_bLastSpellCast clear casts -- SpellCastAndImpact, which sets
// the flag -- and then runs the consumption switch, with no second look at
// the uses left. The action stays in the queue until its whole duration is
// up, so the flag is all that stops the cast repeating through that tail.
//
// The flag belongs to the creature, not to the action, and it gets cleared
// under a running item use: NWNX_Creature_AddCastSpellActions clears it for
// an instant cast added to the front of the queue (it has to: RunActions
// times a spell action from the object's action timer, which the item use
// already started, so the spell action skips the start that would clear it).
// The instant cast sets it again when it goes off, but AIActionCastSpell has
// a dozen exits before that, and after any of them the item use resumes with
// the flag clear. It then casts a second time for nothing and consumes a
// second time: another one off a stack, another use of the day, or, for a
// charged item now at 0 charges, a spent property on an item that is not
// plot, which the engine destroys 500ms after the projectile time.
// NWNX_TWEAKS_PRESERVE_DEPLETED_ITEMS does not catch that: it holds the item
// plot only for a call entered with 1 to 5 charges.
//
// A Prayer ring was lost this way on production (2026-10-01): 3 charges and 3
// a use, used in a fight, and gone. It had survived the same use twice before
// with the same charges and properties, which is what ruled out the item
// itself. Which instant cast cut in on that player was not established. The
// engine half above is read from the disassembly and was reproduced on the
// dev server the same day, with an NPC wearing a ring of 3 charges: an
// instant cast queued in front 1s into the use, at a target destroyed before
// it could run, had Prayer cast a second time at 0 charges and the ring gone
// within the second. An instant cast that went off did nothing of the kind,
// and nor did a use left alone.
//
// Two things here, then. A use that has cast is remembered, by its node, its
// item, and its start time, and if it comes round again with the flag clear
// the flag is set before the engine looks, so the tail runs out as it would
// have. Whatever cleared it has had its turn by then: RunActions always runs
// the head of the queue, so a cast queued in front has finished or failed
// before the item use is called again. And a use of a charges-per-use
// property (cost table values 2 to 6) holds the item plot for the call
// whatever its charges, so no path through the consumption switch can
// destroy a charged item. The module never wants one destroyed: it recharges
// them at rest and on kills. With the hook, the dev server case above casts
// once and keeps the ring.
//
// The node's parameters are read before the original runs and the node is
// not touched after it: a script run from the cast can clear the queue.
struct FiredItemCast
{
    CNWSObjectActionNode *pNode;
    ObjectID oidItem;
    intptr_t nStartDay;
    intptr_t nStartTime;
};

static std::unordered_map<ObjectID, FiredItemCast> s_FiredItemCasts;

static constexpr uint32_t ACTION_IN_PROGRESS = 1;

static Hooks::Hook s_AIActionItemCastSpellHook = Hooks::HookFunction(&CNWSCreature::AIActionItemCastSpell,
    +[](CNWSCreature *pThis, CNWSObjectActionNode *pNode) -> uint32_t
    {
        const ObjectID oidSelf = pThis->m_idSelf;
        const FiredItemCast thisCast = { pNode, (ObjectID)(uintptr_t)pNode->m_pParameter[0],
                                         pNode->m_pParameter[7], pNode->m_pParameter[8] };
        const auto nPropertyIndex = (int32_t)pNode->m_pParameter[1];

        bool bFired = false;
        auto it = s_FiredItemCasts.find(oidSelf);

        if (it != s_FiredItemCasts.end())
        {
            bFired = it->second.pNode == thisCast.pNode && it->second.oidItem == thisCast.oidItem &&
                     it->second.nStartDay == thisCast.nStartDay && it->second.nStartTime == thisCast.nStartTime;

            // A different use: the one remembered ended without this hook
            // seeing it, cleared out of the queue.
            if (!bFired)
                s_FiredItemCasts.erase(it);
        }

        if (bFired && !pThis->m_bLastSpellCast)
            pThis->m_bLastSpellCast = true;

        auto *pItem = Utils::AsNWSItem(Utils::GetGameObject(thisCast.oidItem));
        BOOL bPlot = false;
        bool bHoldPlot = false;

        if (pItem)
        {
            auto *pProperty = pItem->GetActiveProperty(nPropertyIndex);

            if (pProperty && pProperty->m_nPropertyName == Constants::ItemProperty::CastSpell &&
                pProperty->m_nCostTableValue >= 2 && pProperty->m_nCostTableValue <= 6)
            {
                bPlot = pItem->m_bPlotObject;
                pItem->m_bPlotObject = true;
                bHoldPlot = true;
            }
        }

        const BOOL bCastBefore = pThis->m_bLastSpellCast;

        auto retVal = s_AIActionItemCastSpellHook->CallOriginal<uint32_t>(pThis, pNode);

        // Still there: the engine destroys an item through a queued event.
        if (bHoldPlot)
            pItem->m_bPlotObject = bPlot;

        if (retVal != ACTION_IN_PROGRESS)
            s_FiredItemCasts.erase(oidSelf);
        // Entered with the flag clear, a call either starts the use, which
        // writes m_bLastItemCastSpell 0, or casts, which writes it 1. That
        // tells them apart where m_bLastSpellCast afterwards would not: a
        // script run from the cast can queue an instant cast of its own and
        // have the flag cleared again before the original returns.
        else if (!bFired && !bCastBefore && pThis->m_bLastItemCastSpell && (thisCast.nStartDay || thisCast.nStartTime))
            s_FiredItemCasts[oidSelf] = thisCast;

        return retVal;
    }, Hooks::Order::Early);

static Hooks::Hook s_AddItemCastSpellActionsHook = Hooks::HookFunction(&CNWSCreature::AddItemCastSpellActions,
    +[](CNWSCreature *thisPtr, ObjectID oidItemUsed, int32_t nActivePropertyIndex, int32_t nSubPropertyIndex,
            Vector vTargetLocation, ObjectID oidTarget, int32_t bAreaTarget, int32_t bDecrementCharges) -> int32_t
    {
        if (auto *pItem = Utils::AsNWSItem(Utils::GetGameObject(oidItemUsed)))
        {
            // A dormant item's Cast Spell properties are as asleep as the rest
            // of it. pw_mod_useitemb refuses the inventory's Use with a
            // message; this is the backstop for every other route here.
            if (GetIsWornItemDormant(pItem))
                return false;

            // A grenade's wait for the end of the round (action 16) is swapped
            // for a quarter-second wait in the AddAction hook below (a 2021
            // tweak), so that grenades go one after another. Not for a use the
            // module marks quickened (the Gadgeteer's gadgets, since
            // 2026-12-02): that wait is the very one that holds the next use
            // back through a quickened use's 3 s round. Without it the next
            // use started a quarter second after the last ended, inside that
            // round: queued gadgets went 1.75 s apart on dev, three to a round.
            s_AddItemCastSpellGrenadeAction = pItem->m_nBaseItem == Constants::BaseItem::Grenade &&
                                              !pItem->m_ScriptVars.GetInt(s_sQuickenedUse);
            auto retVal = s_AddItemCastSpellActionsHook->CallOriginal<int32_t>(thisPtr, oidItemUsed, nActivePropertyIndex,
                                                                               nSubPropertyIndex, vTargetLocation, oidTarget, bAreaTarget, bDecrementCharges);
            s_AddItemCastSpellGrenadeAction = false;

            return retVal;
        }

        return false;
    }, Hooks::Order::Early);
static Hooks::Hook s_AddActionHook = Hooks::HookFunction(&CNWSObject::AddAction,
    +[](CNWSObject *thisPtr, uint32_t nActionId, uint16_t nGroupId, uint32_t nParamType1, void *pParameter1, uint32_t nParamType2, void *pParameter2,
               uint32_t nParamType3, void *pParameter3, uint32_t nParamType4, void *pParameter4, uint32_t nParamType5, void *pParameter5, uint32_t nParamType6, void *pParameter6,
               uint32_t nParamType7, void *pParameter7, uint32_t nParamType8, void *pParameter8, uint32_t nParamType9, void *pParameter9, uint32_t nParamType10, void *pParameter10,
               uint32_t nParamType11, void *pParameter11, uint32_t nParamType12, void *pParameter12) -> void
    {
        // AI update list trimming (see the block near the top of this file):
        // a trimmed placeable that is handed an action has to be back in the
        // list for the action to ever run. s_TrimAddActionToFrontHook does
        // the same for an action put at the front of the queue.
        if (TrimAIListsEnabled())
            RestoreToAIList(thisPtr);

        if (s_AddItemCastSpellGrenadeAction && nActionId == 16)
        {
            float fDuration = 0.25f;
            s_AddActionHook->CallOriginal<void>(thisPtr, 30, nGroupId, 2, (float*)&fDuration,
                                                0, nullptr, 0, nullptr, 0, nullptr, 0, nullptr, 0, nullptr, 0, nullptr,
                                                0, nullptr, 0, nullptr, 0, nullptr, 0, nullptr, 0, nullptr);
        }
        else
        {
            s_AddActionHook->CallOriginal<void>(thisPtr, nActionId, nGroupId,
                                                nParamType1, pParameter1, nParamType2, pParameter2, nParamType3, pParameter3,
                                                nParamType4, pParameter4, nParamType5, pParameter5, nParamType6, pParameter6,
                                                nParamType7, pParameter7, nParamType8, pParameter8, nParamType9, pParameter9,
                                                nParamType10, pParameter10, nParamType11, pParameter11, nParamType12, pParameter12);
        }
    }, Hooks::Order::Late);

// ---------------------------------------------------------------------------
// Factions locked against attacks
// ---------------------------------------------------------------------------
//
// CServerAIMaster::AdjustTargetAndWitnessReputations is everything the engine
// does to reputation when one creature hurts another. It is called with a row
// of repadjust.2da: 0 Attack (from ResolveAttack, and from CNWSCreature::
// EventHandler for a harmful spell cast at), 2 Kill (CNWSEffectListHandler::
// OnApplyDeath), and 3 Help (a harmless spell, all zeros). Read from the
// 8193.37 disassembly at 0x5f57a0, 2026-11-26, it does three things, with the
// stock table's numbers:
//
//  - the victim takes a personal dislike to the attacker, PERSONALREP (-100),
//    for 180 s;
//  - every creature within the visible distance that sees both, and is of the
//    victim's faction or likes it (90 and up), does the same, WITFRIB (-100);
//  - if the victim's faction is global (FactionGlobal, set on every faction in
//    our repute.fac), the attacker's standing with that whole faction drops by
//    FACTIONREP, -5, and by WITFRIA as well, -100, if any such witness saw it.
//    That is CNWSCreature::AdjustReputation on the attacker, which for a player
//    character is its own array (m_pReputation), kept in the TURD and never
//    decayed or reset by anything. For an NPC attacker it is CFactionManager::
//    SetNPCFactionReputation, which the module already vetoes through NWNX
//    Events (pw_mod_factrep), and that veto is all that ever covered.
//
// So a spell that clipped one villager in front of another took a player's
// Commoner standing from 50 to 0, and every Commoner in the module came after
// them until a DM reset it.
//
// For a victim whose faction is locked here, and who does not already count its
// attacker an enemy (standing over 10, personal dislike included), the whole
// function is skipped: no dislike, no witnesses, no change to any faction. An
// enemy's attack runs it as before, so invaders and monsters are treated as
// they always were. The scripts that answer an attack (pw_opa_default,
// pw_osp_default, and pw_odm_default) ask GetFactionReputationLocked and stand
// down too.
static std::unordered_set<int32_t> s_ReputationLockedFactions;

static_assert(offsetof(CNWSCreatureStats, m_nFactionId) == 0xc4);
static Hooks::Hook s_AdjustTargetAndWitnessReputationsHook = Hooks::HookFunction(
    &CServerAIMaster::AdjustTargetAndWitnessReputations,
    +[](CServerAIMaster *thisPtr, ObjectID oidTarget, ObjectID oidSource, int32_t nActionType) -> void
    {
        if (!s_ReputationLockedFactions.empty())
        {
            auto *pServer = Globals::AppManager()->m_pServerExoApp;
            auto *pTarget = pServer->GetCreatureByGameObjectID(oidTarget);
            auto *pSource = pServer->GetCreatureByGameObjectID(oidSource);

            // GetCreatureReputation on the SOURCE is how the target sees it:
            // a player's array holds how each faction sees the player, and a
            // personal dislike is kept on the one disliked, which is why the
            // engine adds the victim's to the attacker. An associate is seen
            // as its master is.
            if (pTarget && pSource && pTarget->m_pStats &&
                s_ReputationLockedFactions.count(pTarget->m_pStats->m_nFactionId) &&
                pSource->GetCreatureReputation(oidTarget, pTarget->m_pStats->m_nFactionId) > 10)
            {
                return;
            }
        }

        s_AdjustTargetAndWitnessReputationsHook->CallOriginal<void>(thisPtr, oidTarget, oidSource, nActionType);
    }, Hooks::Order::Early);

NWNX_EXPORT ArgumentStack SetFactionReputationLocked(ArgumentStack&& args)
{
    const auto nFactionId = args.extract<int32_t>();
    const auto bLocked    = args.extract<int32_t>();

    if (bLocked)
        s_ReputationLockedFactions.insert(nFactionId);
    else
        s_ReputationLockedFactions.erase(nFactionId);

    return {};
}

NWNX_EXPORT ArgumentStack GetFactionReputationLocked(ArgumentStack&& args)
{
    return (int32_t)s_ReputationLockedFactions.count(args.extract<int32_t>());
}

// ---------------------------------------------------------------------------
// One personal dislike per enemy, not one per swing
// ---------------------------------------------------------------------------
//
// The dislikes above are kept on the one disliked, in
// m_pPersonalReputationList, and CNWSCreature::AddToPersonalReputationList
// appends without looking for one already there (8193.37, 0x4c6410). So every
// swing at a monster adds an entry for it and for each ally watching, each
// good for 180 s, and CalculatePersonalReputationAdjustment walks the whole
// list for every enemy check made on that attacker: the AI's searches for a
// target, and every creature in every player's object updates.
//
// On prod (2027-01-01, some 36 players on one Aggravator) that walk was 8 to
// 11% of the main thread. On dev, 20 attackers on 40 goblins, one GetReputation
// went from 0.1 to 1.0 us in 44 s, and back to 0.1 with the lists cleared.
//
// So a new dislike takes the place of the same one from before: same creature,
// amount, and duration, decaying alike. Only where the other's faction counts
// the attacker an enemy without any personal dislike, and the other holds no
// personal liking for them either, because there the extra entries change no
// answer. Anywhere else they do: they add up, and each fades on its own, so a
// neutral creature hit five times stays hostile for longer than one hit once.
// Those keep stacking as stock.
//
// Switch: NWNX_RISENHOLM_MERGE_PERSONAL_REPUTATION (bool, default true).

static bool GetMergePersonalReputation()
{
    static const bool s_bOn = []() -> bool
    {
        bool b = Config::Get<bool>("MERGE_PERSONAL_REPUTATION", true);
        LOG_INFO("Merging repeated personal dislikes: %s", b ? "on" : "off");
        return b;
    }();

    return s_bOn;
}

static const bool s_bMergePersonalReputationLogged = (GetMergePersonalReputation(), true);

// Whether pOther's faction counts pCreature an enemy (10 or less, as the
// engine has it) with every personal feeling left out. GetCreatureReputation
// adds an associate's own to its master's, so each one's is taken off again.
static bool GetIsEnemyByFaction(CNWSCreature *pCreature, CNWSCreature *pOther)
{
    if (!pOther->m_pStats)
        return false;

    auto *pServer = Globals::AppManager()->m_pServerExoApp;
    int32_t nReputation = pCreature->GetCreatureReputation(pOther->m_idSelf, pOther->m_pStats->m_nFactionId);

    for (int32_t i = 0; pCreature && i < 4; i++)
    {
        const int32_t nPersonal = pCreature->CalculatePersonalReputationAdjustment(pOther->m_idSelf);

        // A master it likes, as one who charmed it: no enemy by faction alone.
        if (nPersonal > 0)
            return false;

        nReputation -= nPersonal;
        pCreature = pServer->GetCreatureByGameObjectID(pCreature->m_oidMaster);
    }

    return nReputation <= 10;
}

static_assert(sizeof(CNWSPersonalReputation) == 0x18);
static_assert(offsetof(CNWSPersonalReputation, m_oidCreature) == 0x10);
static_assert(offsetof(CNWSPersonalReputation, m_nAmount) == 0x14);
static_assert(offsetof(CNWSCreature, m_pPersonalReputationList) == 0x928);
static_assert(offsetof(CNWSCreature, m_oidMaster) == 0x8f4);
static Hooks::Hook s_AddToPersonalReputationListHook = Hooks::HookFunction(
    &CNWSCreature::AddToPersonalReputationList,
    +[](CNWSCreature *thisPtr, ObjectID oidOther, int32_t nAdjustment, BOOL bValueDecays, float fDurationInSeconds) -> void
    {
        auto *pList = thisPtr->m_pPersonalReputationList;
        const int32_t nBefore = pList ? pList->num : 0;

        // The engine's own conditions decide whether there is an entry at all.
        s_AddToPersonalReputationListHook->CallOriginal<void>(thisPtr, oidOther, nAdjustment, bValueDecays, fDurationInSeconds);

        if (!GetMergePersonalReputation() || !pList || pList->num != nBefore + 1 || nAdjustment >= 0 || !bValueDecays)
            return;

        // The older entry that the last one repeats. -1 if there is none, or if
        // the other holds any liking for this creature.
        auto FindRepeated = [&]() -> int32_t
        {
            const auto &last = pList->element[pList->num - 1];
            int32_t nFound = -1;

            for (int32_t i = pList->num - 2; i >= 0; i--)
            {
                const auto &entry = pList->element[i];

                if (entry.m_oidCreature != oidOther)
                    continue;
                if (entry.m_nAmount > 0)
                    return -1;
                if (entry.m_nAmount == last.m_nAmount && entry.m_bValueDecays == last.m_bValueDecays &&
                    entry.m_nDurationInSeconds == last.m_nDurationInSeconds)
                    nFound = i;
            }

            return nFound;
        };

        if (FindRepeated() < 0)
            return;

        auto *pOther = Globals::AppManager()->m_pServerExoApp->GetCreatureByGameObjectID(oidOther);

        if (!pOther || !GetIsEnemyByFaction(thisPtr, pOther))
            return;

        // Looked for again: the reads above drop entries that have run out,
        // which moves the ones after them. The new one cannot have.
        const int32_t nRepeated = FindRepeated();

        if (nRepeated < 0)
            return;

        pList->element[nRepeated] = pList->element[pList->num - 1];
        pList->num--;
    }, Hooks::Order::Early);

// ---------------------------------------------------------------------------
// Combat state to the party, without walking the whole faction
// ---------------------------------------------------------------------------
//
// CNWSCreature::BroadcastCombatStateToParty runs for the attacker and the
// victim of every attack, and for both ends of a harmful spell
// (CNWSCreature::EventHandler, AIActionAttackObject, and
// CNWSCombatRound::InitializeAttackActions). Read from the 8193.37 disassembly
// at 0x45a0d0, it puts the creature in combat and then, unless it is a plot
// object, walks its faction's whole member list, asking of each member whether
// a player is driving it (GetClientObjectByObjectId). Each one that is, in the
// same area and within 30 m, is put in combat and excited (SetExcitedState,
// which looks for its nearest enemy and starts its battle music).
//
// A party's list is its few members. An NPC faction's is every creature of
// that faction in the module (626 Hostiles on an idle dev server), so every
// swing at or by a monster walked them all to find, nearly always, nobody.
// That walk was 3.4% of the main thread on prod with some 36 players on one
// Aggravator (2027-01-01).
//
// This walks the players instead, who are few, and keeps those whose creature
// is of the same faction and on its member list. A creature's faction and the
// list change together (CNWSFaction::AddMember takes it off its old one, and
// NWNX_Creature_SetFaction goes through AddMember), so these are the creatures
// the engine's walk finds.
//
// Switches: NWNX_RISENHOLM_FAST_COMBAT_STATE_BROADCAST (bool, default true),
// and NWNX_RISENHOLM_FAST_COMBAT_STATE_BROADCAST_VERIFY (bool, default false),
// which makes the engine's walk as well, without acting on it, and logs any
// call where the two find different creatures (COMBATSTATE).

static bool GetFastCombatStateBroadcast()
{
    static const bool s_bOn = []() -> bool
    {
        bool b = Config::Get<bool>("FAST_COMBAT_STATE_BROADCAST", true);
        LOG_INFO("Combat state broadcast by the player list: %s", b ? "on" : "off");
        return b;
    }();

    return s_bOn;
}

static bool GetFastCombatStateBroadcastVerify()
{
    static const bool s_bOn = []() -> bool
    {
        bool b = Config::Get<bool>("FAST_COMBAT_STATE_BROADCAST_VERIFY", false);
        if (b)
            LOG_INFO("Combat state broadcast: checked against the engine's walk");
        return b;
    }();

    return s_bOn;
}

static const bool s_bFastCombatStateBroadcastLogged =
    (GetFastCombatStateBroadcast(), GetFastCombatStateBroadcastVerify(), true);

static_assert(offsetof(CNWSObject, m_oidArea) == 0xa0);
static_assert(offsetof(CNWSObject, m_vPosition) == 0xa4);
static_assert(offsetof(CNWSObject, m_bPlotObject) == 0xfc);
static_assert(offsetof(CNWSPlayer, m_oidNWSObject) == 0x54);

// Whether pObject is where the engine looks for pCreature's party: in the same
// area and no more than 30 m off (900.0 at 0xb3bd18, compared squared).
static bool GetIsInCombatStateReach(CNWSCreature *pCreature, CNWSObject *pObject)
{
    if (pCreature->m_oidArea != pObject->m_oidArea)
        return false;

    const float fX = pCreature->m_vPosition.x - pObject->m_vPosition.x;
    const float fY = pCreature->m_vPosition.y - pObject->m_vPosition.y;
    const float fZ = pCreature->m_vPosition.z - pObject->m_vPosition.z;

    return fX * fX + fY * fY + fZ * fZ <= 900.0f;
}

static Hooks::Hook s_BroadcastCombatStateToPartyHook = Hooks::HookFunction(
    &CNWSCreature::BroadcastCombatStateToParty,
    +[](CNWSCreature *thisPtr) -> void
    {
        if (!GetFastCombatStateBroadcast())
        {
            s_BroadcastCombatStateToPartyHook->CallOriginal<void>(thisPtr);
            return;
        }

        auto *pServer = Globals::AppManager()->m_pServerExoApp;
        const bool bVerify = GetFastCombatStateBroadcastVerify();

        // What the engine's walk finds, gathered before anything is changed.
        std::vector<ObjectID> byWalk;
        if (bVerify && !thisPtr->m_bPlotObject)
        {
            if (auto *pFaction = thisPtr->GetFaction())
            {
                for (int32_t i = 0; i < pFaction->m_listFactionMembers.num; i++)
                {
                    auto *pPlayer = pServer->GetClientObjectByObjectId(pFaction->m_listFactionMembers.element[i]);
                    auto *pObject = pPlayer ? pPlayer->GetGameObject() : nullptr;

                    if (pObject && GetIsInCombatStateReach(thisPtr, pObject))
                        byWalk.push_back(pObject->m_idSelf);
                }
            }
        }

        thisPtr->SetCombatState(true);

        // Found first and told afterwards, so nothing the telling does can
        // touch the list being read.
        std::vector<CNWSCreature *> found;
        if (!thisPtr->m_bPlotObject)
        {
            if (auto *pFaction = thisPtr->GetFaction())
            {
                for (auto *pPlayer : pServer->GetPlayerList())
                {
                    auto *pObject = pPlayer ? pPlayer->GetGameObject() : nullptr;
                    if (!pObject || !GetIsInCombatStateReach(thisPtr, pObject))
                        continue;

                    // The faction first, which is one read: only a creature of
                    // this faction is looked for on its list.
                    auto *pCreature = pObject->AsNWSCreature();
                    if (pCreature && pCreature->GetFaction() == pFaction &&
                        pFaction->m_listFactionMembers.Contains(pObject->m_idSelf))
                        found.push_back(pCreature);
                }
            }
        }

        if (bVerify)
        {
            std::vector<ObjectID> byPlayers;
            for (auto *pCreature : found)
                byPlayers.push_back(pCreature->m_idSelf);

            std::sort(byWalk.begin(), byWalk.end());
            std::sort(byPlayers.begin(), byPlayers.end());

            static uint32_t s_nChecked = 0, s_nDiffered = 0;
            s_nChecked++;

            if (byWalk != byPlayers && s_nDiffered++ < 50)
            {
                std::string sWalk, sPlayers;
                for (auto oid : byWalk)    sWalk    += Utils::ObjectIDToString(oid) + " ";
                for (auto oid : byPlayers) sPlayers += Utils::ObjectIDToString(oid) + " ";
                LOG_WARNING("COMBATSTATE: %x: the engine's walk finds [%s], the player list [%s]",
                            thisPtr->m_idSelf, sWalk.c_str(), sPlayers.c_str());
            }
            else if (s_nChecked % 500 == 0)
            {
                LOG_INFO("COMBATSTATE: %u calls checked, %u differed", s_nChecked, s_nDiffered);
            }
        }

        for (auto *pCreature : found)
        {
            pCreature->SetCombatState(true);
            pCreature->SetExcitedState(1);
        }
    }, Hooks::Order::Early);

// ---------------------------------------------------------------------------
// Per-player overrides on an object, without a search for every object
// ---------------------------------------------------------------------------
//
// NWNX_Player shows one player a looping visual effect, a discovery mask, a
// mouse cursor, or a highlight colour on an object that nobody else sees
// (ApplyLoopingVisualEffectToObject, SetObjectUiDiscoveryMaskOverride,
// SetObjectMouseCursorOverride, SetObjectHiliteColorOverride). Each keeps its
// value in the object's NWNX storage under a key made from the player's id,
// and each hooks CNWSMessage::ComputeGameObjectUpdateForObject, which runs for
// every player and every object in every update, to look for it. So every one
// of those runs built four keys and made four searches, and POS::Get copied the
// whole map it searched (`auto map = pOS->GetIntMap()`, a reference since), for the handful of
// objects that ever hold an override. On prod that was 2.6% of the main thread
// in a crowd and about a fifth of the client update path when quiet
// (2027-01-01).
//
// These are the same four, kept the same way (in the object's storage, under
// our own keys, so they are made, carried through a relog's TURD, and dropped
// exactly as NWNX_Player's are, which pw_inc_vfx's record beside them relies
// on), with one hook between them that first asks a table of object ids
// whether the object holds any override at all. That is one search by number
// for every other object. The table counts the overrides on each object and
// outlives the storage only for an object that is gone, which is never asked
// about again; a player character keeps its id through a relog.
//
// The looping effects are a comma-separated text rather than the pointer to a
// set that NWNX_Player keeps, so the storage owns them outright and a TURD's
// copy is a copy.
//
// NWNX_Player installs each hook the first time its function is called, so a
// module that calls these instead never pays for those.

static const char *const PLAYER_OVERRIDE_EFFECTS   = "PLO_V";
static const char *const PLAYER_OVERRIDE_DISCOVERY = "PLO_D";
static const char *const PLAYER_OVERRIDE_CURSOR    = "PLO_C";
static const char *const PLAYER_OVERRIDE_HILITE    = "PLO_H";

// How many overrides each object holds, for any player.
static std::unordered_map<ObjectID, int32_t> s_PlayerOverrideObjects;

static void CountPlayerOverride(ObjectID oidObject, bool bBefore, bool bAfter)
{
    if (bBefore == bAfter)
        return;

    if (bAfter)
    {
        s_PlayerOverrideObjects[oidObject]++;
        return;
    }

    auto it = s_PlayerOverrideObjects.find(oidObject);
    if (it != s_PlayerOverrideObjects.end() && --it->second <= 0)
        s_PlayerOverrideObjects.erase(it);
}

static std::vector<uint16_t> ParsePlayerOverrideEffects(const std::string &sList)
{
    std::vector<uint16_t> effects;
    size_t nAt = 0;

    while (nAt < sList.size())
    {
        size_t nEnd = sList.find(',', nAt);
        if (nEnd == std::string::npos)
            nEnd = sList.size();
        if (nEnd > nAt)
            effects.push_back((uint16_t)std::strtol(sList.substr(nAt, nEnd - nAt).c_str(), nullptr, 10));
        nAt = nEnd + 1;
    }

    return effects;
}

static void SetPlayerOverrideInt(CNWSPlayer *pPlayer, ObjectID oidTarget, const char *sKind, int32_t nValue)
{
    auto *pTarget = Utils::AsNWSObject(Utils::GetGameObject(oidTarget));
    if (!pTarget)
        return;

    const std::string sKey = sKind + Utils::ObjectIDToString(pPlayer->m_oidNWSObject);
    const bool bBefore = pTarget->nwnxGet<int>(sKey).has_value();

    if (nValue < 0)
        pTarget->nwnxRemove(sKey);
    else
        pTarget->nwnxSet(sKey, nValue);

    CountPlayerOverride(oidTarget, bBefore, nValue >= 0);
}

static Hooks::Hook s_PlayerOverrideComputeHook = Hooks::HookFunction(&CNWSMessage::ComputeGameObjectUpdateForObject,
    +[](CNWSMessage *pThis, CNWSPlayer *pPlayer, CNWSObject *pPlayerGameObject, CGameObjectArray *pGameObjectArray,
        ObjectID oidObjectToUpdate) -> void
    {
        auto CallOriginal = [&]()
        {
            s_PlayerOverrideComputeHook->CallOriginal<void>(pThis, pPlayer, pPlayerGameObject, pGameObjectArray,
                oidObjectToUpdate);
        };

        if (s_PlayerOverrideObjects.empty() || !pPlayer ||
            s_PlayerOverrideObjects.find(oidObjectToUpdate) == s_PlayerOverrideObjects.end())
        {
            CallOriginal();
            return;
        }

        auto *pObject = Utils::AsNWSObject(Utils::GetGameObject(oidObjectToUpdate));
        if (!pObject)
        {
            CallOriginal();
            return;
        }

        const std::string sViewer = Utils::ObjectIDToString(pPlayer->m_oidNWSObject);
        auto sEffects = pObject->nwnxGet<std::string>(PLAYER_OVERRIDE_EFFECTS + sViewer);
        auto nMask    = pObject->nwnxGet<int>(PLAYER_OVERRIDE_DISCOVERY + sViewer);
        auto nCursor  = pObject->nwnxGet<int>(PLAYER_OVERRIDE_CURSOR + sViewer);
        auto nHilite  = pObject->nwnxGet<int>(PLAYER_OVERRIDE_HILITE + sViewer);

        // Each is put on the object for the length of this one player's look at
        // it and taken off again, as NWNX_Player's hooks do.
        std::vector<uint16_t> effects;
        if (sEffects)
            effects = ParsePlayerOverrideEffects(*sEffects);

        for (auto nEffect : effects)
            pObject->AddLoopingVisualEffect(nEffect, Constants::OBJECT_INVALID, 0);

        if (nMask)
            std::swap(*nMask, pObject->m_nUiDiscoveryMask);

        if (nCursor)
            std::swap(*nCursor, pObject->m_nMouseCursor);

        Vector vHilite = {};
        if (nHilite)
        {
            vHilite.x = (float)((*nHilite >> 16) & 0xFF) / 255.0f; // R
            vHilite.y = (float)((*nHilite >> 8) & 0xFF) / 255.0f;  // G
            vHilite.z = (float)(*nHilite & 0xFF) / 255.0f;         // B
            std::swap(vHilite, pObject->m_vHiliteColor);
        }

        CallOriginal();

        if (nHilite)
            std::swap(vHilite, pObject->m_vHiliteColor);

        if (nCursor)
            std::swap(*nCursor, pObject->m_nMouseCursor);

        if (nMask)
            std::swap(*nMask, pObject->m_nUiDiscoveryMask);

        for (auto nEffect : effects)
            pObject->RemoveLoopingVisualEffect(nEffect);
    }, Hooks::Order::Early);

// As NWNX_Player_ApplyLoopingVisualEffectToObject: nVisualEffect goes on if it
// is off and off if it is on, and a negative one takes them all off.
NWNX_EXPORT ArgumentStack ApplyLoopingVisualEffectToObject(ArgumentStack&& args)
{
    if (auto *pPlayer = Utils::PopPlayer(args))
    {
        const auto oidTarget = args.extract<ObjectID>();
          ASSERT_OR_THROW(oidTarget != Constants::OBJECT_INVALID);
        const auto nVisualEffect = args.extract<int32_t>();
          ASSERT_OR_THROW(nVisualEffect <= 65535);

        if (auto *pTarget = Utils::AsNWSObject(Utils::GetGameObject(oidTarget)))
        {
            const std::string sKey = PLAYER_OVERRIDE_EFFECTS + Utils::ObjectIDToString(pPlayer->m_oidNWSObject);
            const auto sStored = pTarget->nwnxGet<std::string>(sKey);

            std::vector<uint16_t> effects;
            if (sStored)
                effects = ParsePlayerOverrideEffects(*sStored);

            if (nVisualEffect < 0)
            {
                effects.clear();
            }
            else
            {
                auto it = std::find(effects.begin(), effects.end(), (uint16_t)nVisualEffect);
                if (it != effects.end())
                    effects.erase(it);
                else
                    effects.push_back((uint16_t)nVisualEffect);
            }

            if (effects.empty())
            {
                pTarget->nwnxRemove(sKey);
            }
            else
            {
                std::string sList;
                for (auto nEffect : effects)
                    sList += (sList.empty() ? "" : ",") + std::to_string(nEffect);
                pTarget->nwnxSet(sKey, sList);
            }

            CountPlayerOverride(oidTarget, sStored.has_value(), !effects.empty());
        }
    }

    return {};
}

NWNX_EXPORT ArgumentStack SetObjectUiDiscoveryMaskOverride(ArgumentStack&& args)
{
    if (auto *pPlayer = Utils::PopPlayer(args))
    {
        const auto oidTarget = args.extract<ObjectID>();
          ASSERT_OR_THROW(oidTarget != Constants::OBJECT_INVALID);
        const auto nMask = args.extract<int32_t>();

        SetPlayerOverrideInt(pPlayer, oidTarget, PLAYER_OVERRIDE_DISCOVERY, nMask);
    }

    return {};
}

NWNX_EXPORT ArgumentStack SetObjectMouseCursorOverride(ArgumentStack&& args)
{
    if (auto *pPlayer = Utils::PopPlayer(args))
    {
        const auto oidTarget = args.extract<ObjectID>();
          ASSERT_OR_THROW(oidTarget != Constants::OBJECT_INVALID);
        const auto nCursor = args.extract<int32_t>();

        SetPlayerOverrideInt(pPlayer, oidTarget, PLAYER_OVERRIDE_CURSOR, nCursor);
    }

    return {};
}

NWNX_EXPORT ArgumentStack SetObjectHiliteColorOverride(ArgumentStack&& args)
{
    if (auto *pPlayer = Utils::PopPlayer(args))
    {
        const auto oidTarget = args.extract<ObjectID>();
          ASSERT_OR_THROW(oidTarget != Constants::OBJECT_INVALID);
        const auto nColour = args.extract<int32_t>();
          ASSERT_OR_THROW(nColour <= 0xFFFFFF);

        SetPlayerOverrideInt(pPlayer, oidTarget, PLAYER_OVERRIDE_HILITE, nColour);
    }

    return {};
}

// 1, so the module can tell a build that has these from one that does not.
NWNX_EXPORT ArgumentStack GetPlayerOverridesSupported(ArgumentStack&&)
{
    return (int32_t)1;
}

// ---------------------------------------------------------------------------
// Whose delayed calls the time goes on
// ---------------------------------------------------------------------------
//
// DelayCommand, AssignCommand, and ActionDoCommand each set a piece of a
// script aside to run later, and the engine runs every one of those through
// CVirtualMachine::RunScriptSituation. NWNX_Profiler times scripts, which go
// through RunScript, and none of these: their time shows only as the self
// time of whichever engine zone they ran in, AIMasterUpdateState as a rule.
// On prod with some 36 players in one fight, about 12% of the main thread ran
// in them and nothing could say whose they were (2027-01-01).
//
// This times each one, and keeps for every place one was made (the script's
// name and the offset in it where the delayed code starts) how many ran, how
// long they took in all, and how long the slowest took. A call's "own" time
// is its time less the scripts it ran in turn (ExecuteScript, an event's
// script), which the profiler has under their own names already.
//
// Every ten seconds the table is emptied. It is logged first (DELAYED), the
// eight places that took the longest, if the server ran slow in those ten
// seconds, under DELAYED_CALLS_BELOW_TICKS ticks a second, or if one call
// took DELAYED_CALLS_SLOW_MS or longer.
//
// scripts/ncs_where.py in the module's repository names the function that an
// offset is in.
//
// RunScriptSituation frees the situation it is given, so the name is read
// before the call. The cost is two clock reads and one table search a call,
// and a test of one number for every script run.
//
// Switches: NWNX_RISENHOLM_TIME_DELAYED_CALLS (bool, default true),
// NWNX_RISENHOLM_DELAYED_CALLS_BELOW_TICKS (int, default 40; 0 never logs for
// slowness, and a number above the server's tick rate logs every ten seconds),
// and NWNX_RISENHOLM_DELAYED_CALLS_SLOW_MS (int, default 100; 0 for never).

struct DelayedCallSettings
{
    bool bOn;
    int32_t nBelowTicks;
    int32_t nSlowMs;
};

static const DelayedCallSettings &GetDelayedCallSettings()
{
    static const DelayedCallSettings s_Settings = []() -> DelayedCallSettings
    {
        DelayedCallSettings c;
        c.bOn = Config::Get<bool>("TIME_DELAYED_CALLS", true);
        c.nBelowTicks = std::max(0, Config::Get<int>("DELAYED_CALLS_BELOW_TICKS", 40));
        c.nSlowMs = std::max(0, Config::Get<int>("DELAYED_CALLS_SLOW_MS", 100));

        if (c.bOn)
            LOG_INFO("Timing delayed calls: on (logged under %d ticks a second, or for a call of %d ms)",
                     c.nBelowTicks, c.nSlowMs);
        else
            LOG_INFO("Timing delayed calls: off");

        return c;
    }();

    return s_Settings;
}

static const bool s_bDelayedCallsLogged = (GetDelayedCallSettings(), true);

struct DelayedCallEntry
{
    std::string sScript;
    int32_t  nOffset = 0;
    uint32_t nCalls = 0;
    uint64_t nTotalNs = 0;
    uint64_t nOwnNs = 0;
    uint64_t nSlowestNs = 0;
};

// By a hash of the script's name and the offset, so that a call looks its
// place up without building a key.
static std::unordered_map<uint64_t, DelayedCallEntry> s_DelayedCalls;

static int32_t  s_nDelayedCallDepth = 0;     // calls being timed, one inside another
static int32_t  s_nDelayedScriptDepth = 0;   // scripts running inside the innermost of them
static uint64_t s_nDelayedScriptNs = 0;      // and how long its scripts have taken so far
static uint64_t s_nDelayedSlowestNs = 0;     // the slowest call since the table was emptied
static uint32_t s_nDelayedFrames = 0;        // frames since then
static std::chrono::steady_clock::time_point s_tDelayedWindow = std::chrono::steady_clock::now();

static uint64_t DelayedNsSince(std::chrono::steady_clock::time_point tStart)
{
    return (uint64_t)std::chrono::duration_cast<std::chrono::nanoseconds>(
        std::chrono::steady_clock::now() - tStart).count();
}

static Hooks::Hook s_DelayedCallHook = Hooks::HookFunction(&CVirtualMachine::RunScriptSituation,
    +[](CVirtualMachine *pThis, void *pScriptSituation, ObjectID oid, BOOL bOidValid) -> BOOL
    {
        if (!GetDelayedCallSettings().bOn || !pScriptSituation)
            return s_DelayedCallHook->CallOriginal<BOOL>(pThis, pScriptSituation, oid, bOidValid);

        // Read now: the engine frees the situation before it returns.
        const auto *pScript = static_cast<CVirtualMachineScript*>(pScriptSituation);
        const int32_t nOffset = pScript->m_nInstructPtr;
        const char *pName = pScript->m_sScriptName.CStr();
        char sName[40];
        std::strncpy(sName, pName ? pName : "", sizeof(sName) - 1);
        sName[sizeof(sName) - 1] = 0;

        // One situation does not run inside another, as far as is known. If
        // one ever does, each keeps its own count of the scripts it ran.
        const uint64_t nOuterScriptNs = s_nDelayedScriptNs;
        const int32_t nOuterScriptDepth = s_nDelayedScriptDepth;
        s_nDelayedScriptNs = 0;
        s_nDelayedScriptDepth = 0;
        s_nDelayedCallDepth++;

        const auto tStart = std::chrono::steady_clock::now();
        const BOOL bResult = s_DelayedCallHook->CallOriginal<BOOL>(pThis, pScriptSituation, oid, bOidValid);
        const uint64_t nNs = DelayedNsSince(tStart);
        const uint64_t nScriptNs = std::min(nNs, s_nDelayedScriptNs);

        s_nDelayedCallDepth--;
        s_nDelayedScriptNs = nOuterScriptNs;
        s_nDelayedScriptDepth = nOuterScriptDepth;

        // FNV-1a.
        uint64_t nKey = 1469598103934665603ULL;
        for (const char *p = sName; *p; p++)
            nKey = (nKey ^ (uint8_t)*p) * 1099511628211ULL;
        nKey = (nKey ^ (uint32_t)nOffset) * 1099511628211ULL;

        auto &entry = s_DelayedCalls[nKey];
        if (!entry.nCalls)
        {
            entry.sScript = sName;
            entry.nOffset = nOffset;
        }

        entry.nCalls++;
        entry.nTotalNs += nNs;
        entry.nOwnNs += nNs - nScriptNs;
        entry.nSlowestNs = std::max(entry.nSlowestNs, nNs);
        s_nDelayedSlowestNs = std::max(s_nDelayedSlowestNs, nNs);

        return bResult;
    }, Hooks::Order::Early);

// The scripts a delayed call runs, timed from outside the outermost of them.
static Hooks::Hook s_DelayedCallScriptHook = Hooks::HookFunction(&CVirtualMachine::RunScript,
    +[](CVirtualMachine *pThis, CExoString *psFileName, ObjectID oid, BOOL bOidValid, int32_t nScriptEventID) -> BOOL
    {
        if (s_nDelayedCallDepth == 0)
            return s_DelayedCallScriptHook->CallOriginal<BOOL>(pThis, psFileName, oid, bOidValid, nScriptEventID);

        if (s_nDelayedScriptDepth++ > 0)
        {
            const BOOL bInner = s_DelayedCallScriptHook->CallOriginal<BOOL>(pThis, psFileName, oid, bOidValid, nScriptEventID);
            s_nDelayedScriptDepth--;
            return bInner;
        }

        const auto tStart = std::chrono::steady_clock::now();
        const BOOL bResult = s_DelayedCallScriptHook->CallOriginal<BOOL>(pThis, psFileName, oid, bOidValid, nScriptEventID);
        s_nDelayedScriptNs += DelayedNsSince(tStart);
        s_nDelayedScriptDepth--;

        return bResult;
    }, Hooks::Order::Early);

static void ReportDelayedCalls()
{
    const auto &settings = GetDelayedCallSettings();
    if (!settings.bOn)
        return;

    s_nDelayedFrames++;

    const auto tNow = std::chrono::steady_clock::now();
    const auto tElapsed = tNow - s_tDelayedWindow;
    if (tElapsed < std::chrono::seconds(10))
        return;

    const double fSeconds = std::chrono::duration<double>(tElapsed).count();
    const double fTicks = s_nDelayedFrames / fSeconds;

    const bool bSlow = settings.nBelowTicks > 0 && fTicks < settings.nBelowTicks;
    const bool bLong = settings.nSlowMs > 0 && s_nDelayedSlowestNs >= (uint64_t)settings.nSlowMs * 1000000ULL;

    if ((bSlow || bLong) && !s_DelayedCalls.empty())
    {
        std::vector<const DelayedCallEntry *> order;
        uint64_t nTotalNs = 0, nOwnNs = 0, nCalls = 0;

        for (const auto &kv : s_DelayedCalls)
        {
            order.push_back(&kv.second);
            nTotalNs += kv.second.nTotalNs;
            nOwnNs += kv.second.nOwnNs;
            nCalls += kv.second.nCalls;
        }

        const size_t nShown = std::min<size_t>(8, order.size());
        std::partial_sort(order.begin(), order.begin() + nShown, order.end(),
            [](const DelayedCallEntry *a, const DelayedCallEntry *b) { return a->nTotalNs > b->nTotalNs; });

        std::string sList;
        char sItem[192];

        for (size_t i = 0; i < nShown; i++)
        {
            const auto *e = order[i];
            std::snprintf(sItem, sizeof(sItem), "%s%s+%d x%u %.1f ms (%.1f own, slowest %.1f)",
                i ? "; " : "", e->sScript.c_str(), e->nOffset, e->nCalls,
                e->nTotalNs / 1e6, e->nOwnNs / 1e6, e->nSlowestNs / 1e6);
            sList += sItem;
        }

        LOG_INFO("DELAYED: %.0f s at %.0f ticks a second, %llu delayed calls from %zu places took %.0f ms (%.0f ms their own): %s",
            fSeconds, fTicks, (unsigned long long)nCalls, order.size(), nTotalNs / 1e6, nOwnNs / 1e6, sList.c_str());
    }

    s_DelayedCalls.clear();
    s_nDelayedSlowestNs = 0;
    s_nDelayedFrames = 0;
    s_tDelayedWindow = tNow;
}

static Hooks::Hook s_DelayedCallFrameHook = Hooks::HookFunction(&CServerAIMaster::UpdateState,
    +[](CServerAIMaster *pAIMaster) -> void
    {
        ReportDelayedCalls();
        s_DelayedCallFrameHook->CallOriginal<void>(pAIMaster);
    }, Hooks::Order::Early);

// CNWSCreature::SetPVPPlayerLikesMe only MUTATES an entry it already finds in
// m_pPVPList -- it never inserts one -- and GetPVPPlayerLikesMe returns TRUE
// ("likes me") on a miss. The only caller of AddToPVPList in the whole binary is
// CNWSMessage::HandlePlayerToServerPVPListOperations subtype 1, which looks up
// the OTHER player named in the message, validates them, and then adds the
// SENDER's own oid to the SENDER's own list (verified in the 8193.37
// disassembly at 0x669f2f-0x669f74: every operand of the add comes from
// param_1). A creature's PvP list can therefore only ever contain itself, so
// every cross-player lookup misses and every script-driven attitude change --
// stock SetPCDislike included -- is a silent no-op.
//
// Insert the entry ourselves and the attitude sticks where GetPVPReputation
// reads it, which is what makes GetIsEnemy true and lets AI and the other
// player's associates acquire the target at all.
static void EnsurePVPListEntry(CNWSCreature *pCreature, ObjectID oidOther)
{
    if (!pCreature || !pCreature->m_pPVPList || oidOther == Constants::OBJECT_INVALID)
        return;

    for (int32_t i = 0; i < pCreature->m_pPVPList->num; i++)
    {
        if (pCreature->m_pPVPList->element[i].m_oidPC == oidOther)
            return;
    }

    pCreature->AddToPVPList(oidOther);
}

// GetClientObjectByObjectId matches only m_oidNWSObject -- the object the player
// is CONTROLLING -- so it returns null for a PC's own body while that player is
// possessing something else. That is exactly the state the invasion code calls
// SetPCLikeStatus in (pw_inc_invader.nss hands us the sleeping body), so match
// either the controlled object or the PC object.
static CNWSPlayer *FindPlayerForCreature(ObjectID oid)
{
    if (oid == Constants::OBJECT_INVALID)
        return nullptr;

    for (auto *pPlayer : Globals::AppManager()->m_pServerExoApp->GetPlayerList())
    {
        if (pPlayer && (pPlayer->m_oidNWSObject == oid || pPlayer->m_oidPCObject == oid))
            return pPlayer;
    }

    return nullptr;
}

NWNX_EXPORT ArgumentStack SetPCLikeStatus(ArgumentStack&& args)
{
    auto sourceOID      = args.extract<ObjectID>();
    auto targetOID      = args.extract<ObjectID>();
    auto bNewAttitude   = args.extract<int32_t>();
    auto bSetReciprocal = args.extract<int32_t>();

    auto *pServer = Globals::AppManager()->m_pServerExoApp;
    auto *pSource = pServer->GetCreatureByGameObjectID(sourceOID);

    if (!pSource)
        return {};

    EnsurePVPListEntry(pSource, targetOID);

    if (bSetReciprocal)
        EnsurePVPListEntry(pServer->GetCreatureByGameObjectID(targetOID), sourceOID);

    pSource->SetPVPPlayerLikesMe(targetOID, bNewAttitude, bSetReciprocal);

    // The server half above is only what the AI reads. PC-vs-PC hostility as the
    // players SEE it -- ring colour, and being able to attack without the game
    // arguing -- is client state, fed by this message; stock SetPCDislike sends
    // it in both directions and this export used not to send it at all, which is
    // why Scar Intruders rendered neutral however hostile the server thought
    // they were. The recipient is the side whose view just changed.
    auto *pMessage      = pServer->GetNWSMessage();
    auto *pSourcePlayer = FindPlayerForCreature(sourceOID);
    auto *pTargetPlayer = FindPlayerForCreature(targetOID);

    if (pMessage && pSourcePlayer && pTargetPlayer)
    {
        pMessage->SendServerToPlayerPVP_Attitude_Change(
            pSourcePlayer->m_nPlayerID, pTargetPlayer->m_nPlayerID, bNewAttitude);

        if (bSetReciprocal)
        {
            pMessage->SendServerToPlayerPVP_Attitude_Change(
                pTargetPlayer->m_nPlayerID, pSourcePlayer->m_nPlayerID, bNewAttitude);
        }
    }

    return {};
}

// -----------------------------------------------------------------------------
// A player who is driving something else, as other clients know them
//
// A client knows which creatures are players only from its own copy of the
// player list: CClientExoApp::GetPlayerByGameObjectID searches it for the
// object id each row came with (CNWCPlayer+0x34). A creature that is on no row
// is an NPC to it. It gets the Talk cursor (GetFeedbackInfoOnCreature), a click
// on it starts a conversation (PerformDefaultActionOnCreature), and its radial
// offers a conversation and no Barter (CGuiCreatureMenu::InitCommandRadialMenu).
// A line of chat gets its clickable reply portrait by the same search, for the
// speaker's id (HandleServerToPlayerChat).
//
// The engine fills the row from CNWSPlayer::m_oidNWSObject, the creature the
// player is driving as the row is sent, and sends one only as somebody enters
// the module, or, through NWNX_Rename, as a name changes. So a possession left
// everybody with the right row, the body's, until something sent another, and a
// tell from the possessed creature matched none and had no portrait.
//
// From 2026-09-23 RefreshPlayerListEntry was called to send the row again after
// an Intruder's possession, naming the Intruder. That mended the portrait and
// broke the body, which was then on no row: anyone could tell a player was away
// Intruding by the Talk cursor on their character and the missing Barter
// (reported 2026-12-27). It also made the Intruder a player, to its victims.
//
// So it is the other way about. While a player is driving something else,
// every other client's row for them names their own character, whatever sends
// it, and a tell they send comes from their own character too, under its name.
// Their own client is the exception. It keeps its own row on what it is driving
// (HandleServerToPlayerCreatureUpdate_ControlObject), and finds the row by that
// id when it is moved to another creature (HandleServerToPlayerUpdate_
// PlayerInfo), so it is always sent the driven creature.
//
// Whether a creature looks hostile does not come from the row: the server sends
// that with the creature (CNWCCreature+0x3a8), so an Intruder off the list is
// as red as before. Client functions read from the 8193.37 Linux disassembly,
// 2026-12-27.

// The player's own character, if they are driving something else.
static CNWSCreature *GetBodyLeftBehind(CNWSPlayer *pPlayer)
{
    if (!pPlayer || pPlayer->m_oidPCObject == pPlayer->m_oidNWSObject)
        return nullptr;

    auto *pBody = Globals::AppManager()->m_pServerExoApp->GetCreatureByGameObjectID(pPlayer->m_oidPCObject);
    return pBody && pBody->m_pStats ? pBody : nullptr;
}

// For as long as one of these lasts, the engine takes the player to be in their
// own character. Only for writing a message: nothing else may run meanwhile.
class AsOwnCharacter
{
public:
    explicit AsOwnCharacter(CNWSPlayer *pPlayer)
        : m_pPlayer(GetBodyLeftBehind(pPlayer) ? pPlayer : nullptr)
    {
        if (!m_pPlayer)
            return;

        m_oidDriven               = m_pPlayer->m_oidNWSObject;
        m_pPlayer->m_oidNWSObject = m_pPlayer->m_oidPCObject;
    }

    ~AsOwnCharacter()
    {
        if (m_pPlayer)
            m_pPlayer->m_oidNWSObject = m_oidDriven;
    }

    AsOwnCharacter(const AsOwnCharacter&) = delete;
    AsOwnCharacter& operator=(const AsOwnCharacter&) = delete;

private:
    CNWSPlayer *m_pPlayer;
    ObjectID    m_oidDriven = Constants::OBJECT_INVALID;
};

// A tell from a player who is driving something else comes from their own
// character. The message carries the name of the creature it is from, so it
// showed the possessed creature's. Not for a DM, who may mean to speak as the
// creature, nor the copy the engine sends back to the sender, whose own row is
// on the creature. NWNX_Chat's event, further out, still names the creature as
// the sender.
//
// Two hooks, either side of NWNX_Rename's, which puts the character's names on
// for whoever the tell is to (a disguise included). It looks the player up by
// the speaker's id, then takes the creature from the player. The lookup may be
// NWNX_Optimizations' table (PLAYER_LOOKUP, which we run with), kept by
// CNWSPlayer::SetGameObject and so still under the driven creature here, or the
// engine's own search, which goes by the field AsOwnCharacter has just changed.
// So Rename gets whichever id finds the player, and the message the character's.
static ObjectID s_oidTellFrom = Constants::OBJECT_INVALID;

static Hooks::Hook s_TellFromOwnCharacterHook = Hooks::HookFunction(&CNWSMessage::SendServerToPlayerChat_Tell,
    +[](CNWSMessage *pThis, uint32_t nTarget, ObjectID oidSpeaker, CExoString sMessage) -> int32_t
    {
        auto *pServer  = Globals::AppManager()->m_pServerExoApp;
        auto *pSpeaker = pServer->GetClientObjectByObjectId(oidSpeaker);
        if (!pSpeaker || pSpeaker->m_nPlayerID == nTarget || pSpeaker->GetIsDM() || !GetBodyLeftBehind(pSpeaker))
            return s_TellFromOwnCharacterHook->CallOriginal<int32_t>(pThis, nTarget, oidSpeaker, sMessage);

        AsOwnCharacter own(pSpeaker);
        s_oidTellFrom = pSpeaker->m_oidPCObject;
        if (pServer->GetClientObjectByObjectId(s_oidTellFrom) == pSpeaker)
            oidSpeaker = s_oidTellFrom;

        auto bSent = s_TellFromOwnCharacterHook->CallOriginal<int32_t>(pThis, nTarget, oidSpeaker, sMessage);
        s_oidTellFrom = Constants::OBJECT_INVALID;
        return bSent;
    }, Hooks::Order::Earliest);

static Hooks::Hook s_TellWrittenAsOwnCharacterHook = Hooks::HookFunction(&CNWSMessage::SendServerToPlayerChat_Tell,
    +[](CNWSMessage *pThis, uint32_t nTarget, ObjectID oidSpeaker, CExoString sMessage) -> int32_t
    {
        if (s_oidTellFrom != Constants::OBJECT_INVALID)
            oidSpeaker = s_oidTellFrom;

        return s_TellWrittenAsOwnCharacterHook->CallOriginal<int32_t>(pThis, nTarget, oidSpeaker, sMessage);
    }, Hooks::Order::Late);

// Barter with a character whose player is driving something else answers "busy".
// The engine says so itself while the driven creature is the character's
// familiar, as NWNX_Player makes it. If that link has been lost, it goes on to
// read the character's player without looking whether there is one, and the
// server crashes (CNWSCreature::StartBarter, 8193.37 disassembly).
//
// So does barter with a character holding a pose from the module's /pose, which
// marks it with a local (pw_inc_pose.nss). That is only so that "busy" does not
// by itself give a possessing player away: whoever gets it from somebody
// standing still cannot tell which of the two it is. Both are refused here, at
// any distance and before the engine looks at anything, so that nothing else
// differs either. A posed character can still start a barter.
static bool GetIsPosed(CNWSCreature *pCreature)
{
    static CExoString sVarName = "POSE_POSED";
    return pCreature->m_ScriptVars.GetInt(sVarName);
}

static Hooks::Hook s_RefuseBarterHook = Hooks::HookFunction(&CNWSCreature::StartBarter,
    +[](CNWSCreature *pThis, ObjectID oidTarget, ObjectID oidItem, BOOL bFromActionQueue) -> int32_t
    {
        constexpr uint8_t BARTER_START      = 1;
        constexpr uint8_t RECIPIENT_IS_BUSY = 2;    // CNWSBarter::STARTBARTER_REJECTION_BUSYRECIPIENT

        auto *pServer    = Globals::AppManager()->m_pServerExoApp;
        auto *pTarget    = pServer->GetCreatureByGameObjectID(oidTarget);
        auto *pInitiator = pServer->GetClientObjectByObjectId(pThis->m_idSelf);

        if (pInitiator && pTarget && pTarget->m_pStats && pTarget->m_pStats->m_bIsPC &&
            (!pServer->GetClientObjectByObjectId(oidTarget) || GetIsPosed(pTarget)))
        {
            pServer->GetNWSMessage()->SendServerToPlayerBarterReject(pInitiator->m_nPlayerID, BARTER_START,
                                                                     RECIPIENT_IS_BUSY, oidTarget);
            return false;
        }

        return s_RefuseBarterHook->CallOriginal<int32_t>(pThis, oidTarget, oidItem, bFromActionQueue);
    }, Hooks::Order::Early);

// Re-send the player-list entry of the player driving (or owning) a creature to
// every client. It names the player's own character (above), so it changes
// nothing that is already right. pw_inc_invader still calls it after a
// possession, for NWNX_Rename: that will not rename a creature a player drives
// (Impersonate, on an Intruder) until an Add has been sent with them driving it
// (m_RenameAddedToPlayerList).
//
// Safe at any point after the player has entered the module (NWNX_Rename warns
// against sending the list before the engine's own first Add). The client's
// handler looks the entry up by player id first and updates that row in place,
// so this never adds a second row, and nothing visible changes: an ordinary
// entry's name is the net layer's player name, which possession cannot touch,
// and the character-name block the engine builds follows m_oidMaster back to the
// PC body whenever the driven creature is not itself flagged a player character
// (m_bIsPC, which no possession path writes). Mirrors the engine's login
// broadcast, once to players and once to DMs; NWNX_Rename hooks both sends and
// applies its overrides exactly as it does at login.
NWNX_EXPORT ArgumentStack RefreshPlayerListEntry(ArgumentStack&& args)
{
    auto oidCreature = args.extract<ObjectID>();

    auto *pPlayer  = FindPlayerForCreature(oidCreature);
    auto *pMessage = Globals::AppManager()->m_pServerExoApp->GetNWSMessage();

    if (!pPlayer || !pMessage)
        return {};

    pMessage->SendServerToPlayerPlayerList_Add(Constants::PLAYERID_ALL_PLAYERS, pPlayer);
    pMessage->SendServerToPlayerPlayerList_Add(Constants::PLAYERID_ALL_GAMEMASTERS, pPlayer);

    return {};
}

// -----------------------------------------------------------------------------
// The player list under a disguise
//
// A player who puts on a disguise must not simply change name on the player
// list, and must not vanish from it the moment the disguise's name appears.
// So for a while the list shows both: the new name joins at once, with the
// client's "<name> has joined as a player." line, and the old name stays until
// the module takes it off 30-60 s later, with "<name> has left as a player."
// Taking a disguise off runs the same in reverse. DMs see the true list
// throughout. The module drives it (pw_inc_disgkit.nss):
// SwapPlayerListIdentity when the name a player goes by changes, and
// RemovePlayerListGhost when the old name should go.
//
// What the client does with the three player-list messages (Linux client
// disassembly, CNWCMessage::HandleServerToPlayerPlayerList, 2026-10-30):
//   - Full (minor 1) clears the list and fills it again, printing nothing.
//   - Add (minor 2) of an id the client does not have inserts a row and
//     prints the join line; of an id it has, updates that row in place and
//     prints nothing (RefreshPlayerListEntry above relies on the same).
//   - Delete (minor 3) removes the row and always prints the leave line for a
//     player. The BOOL every message opens with (the server's
//     bShowDMJoinMessage) only governs the lines for DMs.
// Every row is keyed by the player id it was sent with, and nothing makes it
// a real one. So each name a player is shown under is a row with an id of its
// own: their own player id for their character's name, a made-up one for each
// disguise. The engine's messages about the player name their own id, so the
// hooks below send them under whichever id other clients know that player by
// now; and the row of a name being left behind (a "ghost") keeps the id it
// already had, so that taking it off later prints the leave line.
//
// Chat routing needs two changes. /t and /tp are resolved on the client, from
// its own list (CGuiInGameChatPrompt::ParseChatString: GetPlayerByCreatureName
// and GetPlayerByPlayerName), into a tell to the row's player id, which the
// server passes to SendServerToPlayerChatMessage unchecked
// (HandlePlayerToServerChatMessage). So a tell to a player's current made-up
// id is sent on to them, and a tell to a ghost reaches no one: a disguised
// player answering a tell sent to their old name would give the disguise
// away. That covers a ghost under its player's own id, the usual case while a
// disguise is new, which is why DMs are left out: their list has the real row
// under that id. The sender still sees their own line, as for any tell. A
// name no longer on the list fails in the client, as it would after a real
// logout. Party requests carry object ids, not player ids, and need nothing.
//
// A ghost's row carries an object id of its own, made up and owned by
// nothing. Not OBJECT_INVALID: the client's player panel
// (CGuiIngamePVPPanel::BuildPlayerList) leaves out any row whose character is
// the viewer's own creature or that creature's master, and a player's master
// is OBJECT_INVALID, so a ghost sent with it was hidden from every list while
// its join and leave lines still printed (seen in game 2026-10-30). And not
// the player's real one: a chat line's clickable portrait is matched to a row
// by object id, and could find the ghost and give the old name away. Clicking
// a ghost in the panel sends its made-up id with the module's player-list GUI
// event, which looks nothing up; inviting it finds no one, as for someone who
// has just left.
//
// The character-select screen has a list of its own, sent by another message
// (SendServerToPlayerPlayModuleCharacterListResponse, whose rows go by object
// id alone) to whoever has it open (m_bPlayModuleListingCharacters), so a ghost
// is put there too, under the same made-up object id. The client's handler
// (CNWCMessage::HandleServerToPlayerPlayModuleCharacterList, Linux disassembly,
// 2026-10-30) inserts a row for every add, even of an id it has, and takes off
// the row of that id for a remove. So a real row changes name by a remove and
// an add, and nothing prints: this list has no join or leave lines. A ghost
// lists no classes: HIDE_CLASSES_ON_CHAR_LIST sends none for anyone here.
//
// The rows are written as the engine writes them (SendServerToPlayerPlayerList_
// Add and _All, 8193.37 server disassembly, 2026-10-30), field for field: an
// Add is the BOOL and one entry, a Full is the BOOL, a count byte of players
// with a game object, and their entries in player-list order. The hooks run
// inside NWNX_Rename's (Order::Late against its Early), so the names on the
// creatures are already the ones that observer is to be shown.

static_assert(offsetof(CNetLayerPlayerInfo, m_sPlayerName) == 0x8, "CNetLayerPlayerInfo layout changed");
static_assert(offsetof(CNetLayerPlayerInfo, m_sPSID) == 0xc8, "CNetLayerPlayerInfo layout changed");
static_assert(offsetof(CNetLayerPlayerInfo, m_nPlatformId) == 0xd8, "CNetLayerPlayerInfo layout changed");
static_assert(offsetof(CNWSCreatureStats, m_nGender) == 0xa4, "CNWSCreatureStats layout changed");
static_assert(offsetof(CNWSCreatureStats, m_bIsPC) == 0xb0, "CNWSCreatureStats layout changed");
static_assert(offsetof(CNWSCreatureStats, m_cPortrait) == 0xdd2, "CNWSCreatureStats layout changed");
static_assert(offsetof(CNWSCreature, m_sDisplayName) == 0x8b8, "CNWSCreature layout changed");
static_assert(offsetof(CNWSCreature, m_oidMaster) == 0x8f4, "CNWSCreature layout changed");
static_assert(offsetof(CServerInfo, m_PlayOptions.bShowDMJoinMessage) == 0x140, "CServerInfo layout changed");

// A row left behind under a name its player no longer goes by.
struct PlayerListGhost
{
    uint32_t   nListId;    // the id the clients have the row under
    ObjectID   oidFake;    // the object id it is sent with (see above)
    PlayerID   nOwner;     // the player it was
    CExoString sName;
    CResRef    cPortrait;
    uint8_t    nGender;
    uint8_t    nPlatformId;
    CExoString sPSID;
};

static std::vector<PlayerListGhost> s_PlayerListGhosts;
// A player shown under a made-up id now, by their own id. Absent: their own.
static std::unordered_map<PlayerID, uint32_t> s_PlayerListCurrentId;
// Every made-up id on the lists, current or a ghost's, to its player's own.
static std::unordered_map<uint32_t, PlayerID> s_PlayerListMadeUpIds;
// Clear of the engine's player ids, which are small, and its special ones
// (PLAYERID_ALL_PLAYERS and the rest, from 0xfffffff0).
static uint32_t s_PlayerListNextMadeUpId = 0x7e000000;
// Ghosts' object ids, far above any the server hands out, which count up from
// the bottom, and below OBJECT_INVALID (0x7f000000).
static ObjectID s_PlayerListNextFakeOid = 0x7d000000;

static bool PlayerListTargetIsDM(PlayerID nTarget)
{
    if (nTarget == Constants::PLAYERID_ALL_GAMEMASTERS)
        return true;
    if (nTarget == Constants::PLAYERID_ALL_PLAYERS || nTarget == Constants::PLAYERID_ALL_CLIENTS)
        return false;

    auto *pTarget = Globals::AppManager()->m_pServerExoApp->GetClientObjectByPlayerId(nTarget);
    return pTarget && pTarget->GetIsDM();
}

static uint32_t PlayerListIdOf(PlayerID nPlayerId)
{
    auto it = s_PlayerListCurrentId.find(nPlayerId);
    return it != s_PlayerListCurrentId.end() ? it->second : nPlayerId;
}

static void WritePlayerListPortrait(CNWSMessage *pMessage, uint16_t nPortraitId, uint8_t nGender, const CResRef &cPortrait)
{
    if (nPortraitId <= 0xfffd)
    {
        pMessage->WriteWORD(nPortraitId, 16);
        return;
    }

    // As the engine does it: a custom portrait goes as 0xfffe for a creature
    // of gender 1 and as its own id otherwise, with the resref after either.
    pMessage->WriteWORD(nGender == 1 ? 0xfffe : nPortraitId, 16);
    pMessage->WriteCResRef(cPortrait, 16);
}

// One player's entry, as the engine writes it, under nListId.
static bool WritePlayerListEntry(CNWSMessage *pMessage, CNWSPlayer *pPlayer, uint32_t nListId)
{
    auto *pServer = Globals::AppManager()->m_pServerExoApp;
    auto *pObject = pPlayer->GetGameObject();
    auto *pInfo   = pServer->GetNetLayer()->GetPlayerInfo(pPlayer->m_nPlayerID);

    if (!pObject || !pInfo)
        return false;

    BOOL bDM = pPlayer->GetIsDM() ? !pPlayer->GetIsPlayerDM() : false;

    // The character: what the player drives if it is a player character, else
    // that creature's master if THAT is one (a possession).
    auto oidCharacter = Constants::OBJECT_INVALID;
    if (auto *pCreature = Utils::AsNWSCreature(pObject); pCreature && pCreature->m_pStats)
    {
        if (pCreature->m_pStats->m_bIsPC)
            oidCharacter = pCreature->m_idSelf;
        else if (auto *pMaster = pServer->GetCreatureByGameObjectID(pCreature->m_oidMaster);
                 pMaster && pMaster->m_pStats && pMaster->m_pStats->m_bIsPC)
            oidCharacter = pMaster->m_idSelf;
    }
    auto *pCharacter = oidCharacter != Constants::OBJECT_INVALID ? pServer->GetCreatureByGameObjectID(oidCharacter) : nullptr;
    if (pCharacter && !pCharacter->m_pStats)
        pCharacter = nullptr;

    pMessage->WriteDWORD(nListId, 32);
    pMessage->WriteOBJECTIDServer(pObject->m_idSelf);
    pMessage->WriteBOOL(bDM);
    pMessage->WriteCExoString(pInfo->m_sPlayerName, 32);
    pMessage->WriteBOOL(pCharacter != nullptr);
    pMessage->WriteBYTE(pInfo->m_nPlatformId, 8, true);
    pMessage->WriteCExoString(pInfo->m_sPSID, 32);

    if (pCharacter)
    {
        // A display name, when the creature has one, stands in for the first
        // name with no last name (this is what NWNX_Rename sets).
        CExoLocString lsFirst, lsLast;
        if (pCharacter->m_sDisplayName.m_nStringLength)
        {
            lsFirst.AddString(0, pCharacter->m_sDisplayName.CStr(), 0);
        }
        else
        {
            lsFirst = pCharacter->m_pStats->m_lsFirstName;
            lsLast  = pCharacter->m_pStats->m_lsLastName;
        }

        pMessage->WriteOBJECTIDServer(oidCharacter);
        pMessage->WriteCExoLocStringServer(lsFirst, 0);
        pMessage->WriteCExoLocStringServer(lsLast, 0);
        WritePlayerListPortrait(pMessage, pCharacter->GetPortraitId(), pCharacter->m_pStats->m_nGender,
                                pCharacter->m_pStats->m_cPortrait);
    }

    return true;
}

// A ghost's entry: its name and portrait, and an object id owned by nothing,
// so nothing in the world or the chat log is matched to it.
static void WritePlayerListGhost(CNWSMessage *pMessage, const PlayerListGhost &ghost)
{
    CExoLocString lsFirst, lsLast;
    lsFirst.AddString(0, ghost.sName, 0);

    pMessage->WriteDWORD(ghost.nListId, 32);
    pMessage->WriteOBJECTIDServer(ghost.oidFake);
    pMessage->WriteBOOL(false);
    pMessage->WriteCExoString(ghost.sName, 32);
    pMessage->WriteBOOL(true);
    pMessage->WriteBYTE(ghost.nPlatformId, 8, true);
    pMessage->WriteCExoString(ghost.sPSID, 32);
    pMessage->WriteOBJECTIDServer(ghost.oidFake);
    pMessage->WriteCExoLocStringServer(lsFirst, 0);
    pMessage->WriteCExoLocStringServer(lsLast, 0);
    WritePlayerListPortrait(pMessage, 0xffff, ghost.nGender, ghost.cPortrait);
}

static BOOL PlayerListServerFlag()
{
    return Globals::AppManager()->m_pServerExoApp->GetServerInfo()->m_PlayOptions.bShowDMJoinMessage;
}

static BOOL SendPlayerListMessage(CNWSMessage *pMessage, PlayerID nTarget, uint8_t nMinor)
{
    uint8_t *pData = nullptr;
    uint32_t nSize = 0;

    if (!pMessage->GetWriteMessage(&pData, &nSize) || !nSize)
        return false;

    if (nTarget != Constants::PLAYERID_ALL_PLAYERS && nTarget != Constants::PLAYERID_ALL_CLIENTS)
        return pMessage->SendServerToPlayerMessage(nTarget, Constants::MessageMajor::PlayerList, nMinor, pData, nSize);

    // One by one, leaving out DMs. PLAYERID_ALL_PLAYERS reaches them too: a DM
    // connection has player privileges as well as DM ones (8193.37 disassembly,
    // CNetLayerInternal, 2026-10-31). A DM's party bar holds a panel for each
    // row's object id, rebuilt at every player-list message
    // (CPanelPartyBar::DungeonMasterAddEveryOne), and a ghost's Add took the
    // row's real id away, so the player's panel went and came back new. A new
    // panel's area is invalid until the player changes area, the server having
    // nothing else to send, and a creature on the party bar takes its area from
    // its panel (CNWCCreature::UpdateAreaId). One that does not match the
    // client's own area has its name bubble hidden. So a DM lost the name,
    // portrait, and background on hovering that player, and the name on Tab,
    // and leaving the area did not bring them back (seen 2026-10-31; the chain
    // is read from the client's disassembly, not yet proved by this fix).
    BOOL bSent = false;
    for (auto *pViewer : Globals::AppManager()->m_pServerExoApp->GetPlayerList())
    {
        if (pViewer && !pViewer->GetIsDM() &&
            pMessage->SendServerToPlayerMessage(pViewer->m_nPlayerID, Constants::MessageMajor::PlayerList, nMinor, pData, nSize))
        {
            bSent = true;
        }
    }
    return bSent;
}

static BOOL SendPlayerListAdd(CNWSMessage *pMessage, PlayerID nTarget, CNWSPlayer *pPlayer, uint32_t nListId)
{
    pMessage->CreateWriteMessage(0x100, Constants::PLAYERID_INVALIDID, true);
    pMessage->WriteBOOL(PlayerListServerFlag());
    if (!WritePlayerListEntry(pMessage, pPlayer, nListId))
        return false;
    return SendPlayerListMessage(pMessage, nTarget, Constants::MessagePlayerListMinor::Add);
}

static BOOL SendPlayerListGhostAdd(CNWSMessage *pMessage, PlayerID nTarget, const PlayerListGhost &ghost)
{
    pMessage->CreateWriteMessage(0x100, Constants::PLAYERID_INVALIDID, true);
    pMessage->WriteBOOL(PlayerListServerFlag());
    WritePlayerListGhost(pMessage, ghost);
    return SendPlayerListMessage(pMessage, nTarget, Constants::MessagePlayerListMinor::Add);
}

static BOOL SendPlayerListDelete(CNWSMessage *pMessage, PlayerID nTarget, uint32_t nListId)
{
    pMessage->CreateWriteMessage(4, Constants::PLAYERID_INVALIDID, true);
    pMessage->WriteBOOL(PlayerListServerFlag());
    pMessage->WriteDWORD(nListId, 32);
    return SendPlayerListMessage(pMessage, nTarget, Constants::MessagePlayerListMinor::Delete);
}

static void SendCharacterListGhost(CNWSMessage *pMessage, PlayerID nTarget, const PlayerListGhost &ghost, bool bAdd)
{
    pMessage->CreateWriteMessage(0x100, nTarget, true);
    pMessage->WriteBOOL(bAdd);
    pMessage->WriteDWORD(ghost.oidFake, 32);

    if (bAdd)
    {
        CExoLocString lsFirst, lsLast;
        lsFirst.AddString(0, ghost.sName, 0);

        pMessage->WriteCExoLocStringServer(lsFirst, 0);
        pMessage->WriteCExoLocStringServer(lsLast, 0);
        WritePlayerListPortrait(pMessage, 0xffff, ghost.nGender, ghost.cPortrait);
        pMessage->WriteBYTE(0, 8);
    }

    uint8_t *pData = nullptr;
    uint32_t nSize = 0;

    if (pMessage->GetWriteMessage(&pData, &nSize) && nSize)
    {
        pMessage->SendServerToPlayerMessage(nTarget, Constants::MessageMajor::PlayModuleCharacterList,
            Constants::MessagePlayModuleCharacterListMinor::Response, pData, nSize);
    }
}

// Takes a ghost off the list of everyone on the character-select screen.
static void RemoveCharacterListGhost(const PlayerListGhost &ghost)
{
    auto *pServer  = Globals::AppManager()->m_pServerExoApp;
    auto *pMessage = pServer->GetNWSMessage();
    if (!pMessage)
        return;

    for (auto *pViewer : pServer->GetPlayerList())
    {
        if (pViewer && pViewer->m_bPlayModuleListingCharacters && !pViewer->GetIsDM())
            SendCharacterListGhost(pMessage, pViewer->m_nPlayerID, ghost, false);
    }
}

// The screen's list is filled once, as it opens, so a ghost joins it here.
static Hooks::Hook s_CharacterListStartHook = Hooks::HookFunction(&CNWSMessage::HandlePlayerToServerPlayModuleCharacterList_Start,
    +[](CNWSMessage *pThis, CNWSPlayer *pPlayer) -> BOOL
    {
        auto bStarted = s_CharacterListStartHook->CallOriginal<BOOL>(pThis, pPlayer);

        if (bStarted && pPlayer && !pPlayer->GetIsDM())
        {
            for (auto &ghost : s_PlayerListGhosts)
                SendCharacterListGhost(pThis, pPlayer->m_nPlayerID, ghost, true);
        }

        return bStarted;
    }, Hooks::Order::Late);

static Hooks::Hook s_PlayerListAddHook = Hooks::HookFunction(&CNWSMessage::SendServerToPlayerPlayerList_Add,
    +[](CNWSMessage *pThis, PlayerID nTarget, CNWSPlayer *pPlayer) -> int32_t
    {
        auto Send = [&](PlayerID nTo) -> int32_t
        {
            if (pPlayer && !PlayerListTargetIsDM(nTo))
            {
                auto nListId = PlayerListIdOf(pPlayer->m_nPlayerID);
                if (nListId != pPlayer->m_nPlayerID)
                    return SendPlayerListAdd(pThis, nTo, pPlayer, nListId);
            }

            return s_PlayerListAddHook->CallOriginal<int32_t>(pThis, nTo, pPlayer);
        };

        // To everyone else, a player who is driving something else is their own
        // character (see AsOwnCharacter).
        if (!GetBodyLeftBehind(pPlayer) || nTarget == pPlayer->m_nPlayerID)
            return Send(nTarget);

        int32_t bSent;
        {
            AsOwnCharacter own(pPlayer);
            bSent = Send(nTarget);
        }

        // A broadcast that reached their own client has told it so too. Put it
        // right. The one to DMs reaches only a DM's, and must not be sent to
        // another player: NWNX_Rename puts no names on it, so their own row
        // would take their login name.
        if (nTarget == Constants::PLAYERID_ALL_PLAYERS || nTarget == Constants::PLAYERID_ALL_CLIENTS ||
            (nTarget == Constants::PLAYERID_ALL_GAMEMASTERS && pPlayer->GetIsDM()))
        {
            Send(pPlayer->m_nPlayerID);
        }

        return bSent;
    }, Hooks::Order::Late);

static Hooks::Hook s_PlayerListAllHook = Hooks::HookFunction(&CNWSMessage::SendServerToPlayerPlayerList_All,
    +[](CNWSMessage *pThis, CNWSPlayer *pObserver) -> int32_t
    {
        const auto &players = Globals::AppManager()->m_pServerExoApp->GetPlayerList();

        // Everyone but the player it goes to is their own character on it (see
        // AsOwnCharacter), until this returns.
        std::list<AsOwnCharacter> own;
        for (auto *pPlayer : players)
        {
            if (pPlayer != pObserver && GetBodyLeftBehind(pPlayer))
                own.emplace_back(pPlayer);
        }

        if (!pObserver || pObserver->GetIsDM() || (s_PlayerListCurrentId.empty() && s_PlayerListGhosts.empty()))
            return s_PlayerListAllHook->CallOriginal<int32_t>(pThis, pObserver);

        uint8_t nCount = 0;
        for (auto *pPlayer : players)
        {
            if (pPlayer && pPlayer->GetGameObject())
                nCount++;
        }
        nCount += (uint8_t)s_PlayerListGhosts.size();

        pThis->CreateWriteMessage(0x200, pObserver->m_nPlayerID, true);
        pThis->WriteBOOL(PlayerListServerFlag());
        pThis->WriteBYTE(nCount, 8, true);
        for (auto *pPlayer : players)
        {
            if (pPlayer)
                WritePlayerListEntry(pThis, pPlayer, PlayerListIdOf(pPlayer->m_nPlayerID));
        }
        for (auto &ghost : s_PlayerListGhosts)
            WritePlayerListGhost(pThis, ghost);

        return SendPlayerListMessage(pThis, pObserver->m_nPlayerID, Constants::MessagePlayerListMinor::Full);
    }, Hooks::Order::Late);

// A player leaving takes their row under whatever id it is now, and a ghost
// still under their own id with it: the engine hands that id to the next
// connection, which a later Delete of the ghost would then remove.
static Hooks::Hook s_PlayerListDeleteHook = Hooks::HookFunction(&CNWSMessage::SendServerToPlayerPlayerList_Delete,
    +[](CNWSMessage *pThis, PlayerID nTarget, CNWSPlayer *pPlayer) -> int32_t
    {
        if (pPlayer && !PlayerListTargetIsDM(nTarget))
        {
            auto nPlayerId = pPlayer->m_nPlayerID;
            auto nListId   = PlayerListIdOf(nPlayerId);
            if (nListId != nPlayerId)
            {
                bool bGhostHere = std::any_of(s_PlayerListGhosts.begin(), s_PlayerListGhosts.end(),
                    [&](const PlayerListGhost &ghost) { return ghost.nListId == nPlayerId; });

                auto bSent = SendPlayerListDelete(pThis, nTarget, nListId);
                if (bGhostHere)
                    SendPlayerListDelete(pThis, nTarget, nPlayerId);
                return bSent;
            }
        }

        return s_PlayerListDeleteHook->CallOriginal<int32_t>(pThis, nTarget, pPlayer);
    }, Hooks::Order::Late);

// The bookkeeping for a player goes once the engine has sent every Delete for
// them (and on entering, in case an id comes round again with state left on
// it). Ghosts under made-up ids stay: they are rows of their own, and the
// module takes them off on its own timer whether or not their player is here.
// Their remaining ghosts lose their owner and stop passing tells on, so that
// neither reaches whoever is given the id next.
static void ForgetPlayerListPlayer(PlayerID nPlayerId)
{
    s_PlayerListCurrentId.erase(nPlayerId);

    for (auto it = s_PlayerListMadeUpIds.begin(); it != s_PlayerListMadeUpIds.end();)
    {
        if (it->second == nPlayerId)
            it = s_PlayerListMadeUpIds.erase(it);
        else
            ++it;
    }

    s_PlayerListGhosts.erase(std::remove_if(s_PlayerListGhosts.begin(), s_PlayerListGhosts.end(),
        [&](const PlayerListGhost &ghost)
        {
            if (ghost.nListId != nPlayerId)
                return false;

            RemoveCharacterListGhost(ghost);
            return true;
        }), s_PlayerListGhosts.end());

    for (auto &ghost : s_PlayerListGhosts)
    {
        if (ghost.nOwner == nPlayerId)
            ghost.nOwner = Constants::PLAYERID_INVALIDID;
    }
}

static Hooks::Hook s_PlayerListChangeHook = Hooks::HookFunction(&CServerExoAppInternal::PlayerListChange,
    +[](CServerExoAppInternal *pThis, uint32_t nPlayerId, BOOL bEnter, BOOL bPrimaryPlayer) -> void
    {
        if (bEnter)
            ForgetPlayerListPlayer(nPlayerId);

        s_PlayerListChangeHook->CallOriginal<void>(pThis, nPlayerId, bEnter, bPrimaryPlayer);

        if (!bEnter)
            ForgetPlayerListPlayer(nPlayerId);
    }, Hooks::Order::Late);

// A tell to a made-up id goes to its player, and one to a ghost goes back to
// its sender alone: the engine sends a tell whose target is its sender once
// (8193.37 disassembly, 2026-10-30), which is the line a sender always sees.
// Earliest, so NWNX_Chat and the module's chat script see the real recipient.
static Hooks::Hook s_PlayerListTellHook = Hooks::HookFunction(&CNWSMessage::SendServerToPlayerChatMessage,
    +[](CNWSMessage *pThis, uint8_t nChatMessageType, ObjectID oidSpeaker, CExoString sSpeakerMessage,
        uint32_t nTellPlayerId, const CExoString &sTellName) -> int32_t
    {
        bool bToGhost = nChatMessageType == Constants::ChatChannel::PlayerTell &&
            std::any_of(s_PlayerListGhosts.begin(), s_PlayerListGhosts.end(),
                [&](const PlayerListGhost &ghost) { return ghost.nListId == nTellPlayerId; });

        auto *pSender = bToGhost ? Globals::AppManager()->m_pServerExoApp->GetClientObjectByObjectId(oidSpeaker) : nullptr;

        auto it = s_PlayerListMadeUpIds.find(nTellPlayerId);
        if (pSender && !pSender->GetIsDM())
            nTellPlayerId = pSender->m_nPlayerID;
        else if (it != s_PlayerListMadeUpIds.end())
            nTellPlayerId = it->second;

        return s_PlayerListTellHook->CallOriginal<int32_t>(pThis, nChatMessageType, oidSpeaker, sSpeakerMessage,
                                                           nTellPlayerId, sTellName);
    }, Hooks::Order::Earliest);

// The player behind oCreature has stopped going by sOldName (with sOldPortrait)
// and now goes by sNewName, which is their character's own name if bToOwn. The
// old row stays as a ghost, and the new name joins; returns the ghost's id for
// RemovePlayerListGhost, or -1 if nothing changed. Call after the name has
// changed (NWNX_Rename_SetPCNameOverride).
NWNX_EXPORT ArgumentStack SwapPlayerListIdentity(ArgumentStack&& args)
{
    auto oidCreature  = args.extract<ObjectID>();
    auto sOldName     = args.extract<std::string>();
    auto sOldPortrait = args.extract<std::string>();
    auto sNewName     = args.extract<std::string>();
    auto bToOwn       = !!args.extract<int32_t>();

    auto *pServer  = Globals::AppManager()->m_pServerExoApp;
    auto *pMessage = pServer->GetNWSMessage();
    auto *pPlayer  = FindPlayerForCreature(oidCreature);
    if (!pMessage || !pPlayer || !pPlayer->GetGameObject() || pPlayer->GetIsDM())
        return -1;

    auto nPlayerId = pPlayer->m_nPlayerID;
    auto *pInfo    = pServer->GetNetLayer()->GetPlayerInfo(nPlayerId);
    auto *pBody    = pServer->GetCreatureByGameObjectID(pPlayer->m_oidPCObject);
    if (!pInfo || !pBody || !pBody->m_pStats)
        return -1;

    auto nOldId = PlayerListIdOf(nPlayerId);

    // A ghost of the new name comes back to life, row and all, with no join
    // line, as nothing ever saw it leave; failing that, the character's own
    // name takes their own id, and a disguise a new one.
    uint32_t nNewId;
    auto ghostIt = std::find_if(s_PlayerListGhosts.begin(), s_PlayerListGhosts.end(),
        [&](const PlayerListGhost &ghost)
        {
            return ghost.nOwner == nPlayerId && (bToOwn ? ghost.nListId == nPlayerId : sNewName == ghost.sName.CStr());
        });
    if (ghostIt != s_PlayerListGhosts.end())
    {
        nNewId = ghostIt->nListId;
        RemoveCharacterListGhost(*ghostIt);
        s_PlayerListGhosts.erase(ghostIt);
    }
    else if (bToOwn)
    {
        nNewId = nPlayerId;
    }
    else
    {
        do { nNewId = s_PlayerListNextMadeUpId++; } while (s_PlayerListMadeUpIds.count(nNewId));
    }

    if (nNewId == nOldId)
        return -1;

    PlayerListGhost ghost;
    ghost.nListId     = nOldId;
    ghost.oidFake     = s_PlayerListNextFakeOid++;
    ghost.nOwner      = nPlayerId;
    ghost.sName       = sOldName.c_str();
    ghost.cPortrait   = CResRef(sOldPortrait.c_str());
    ghost.nGender     = pBody->m_pStats->m_nGender;
    ghost.nPlatformId = pInfo->m_nPlatformId;
    ghost.sPSID       = pInfo->m_sPSID;
    s_PlayerListGhosts.push_back(ghost);

    if (nNewId == nPlayerId)
    {
        s_PlayerListCurrentId.erase(nPlayerId);
    }
    else
    {
        s_PlayerListCurrentId[nPlayerId] = nNewId;
        s_PlayerListMadeUpIds[nNewId]    = nPlayerId;
    }

    // The old row stays where it is, losing its object (the clients have the
    // id, so this prints nothing), and the new one is added, through
    // NWNX_Rename and the hook above, printing the join line where it is new.
    SendPlayerListGhostAdd(pMessage, Constants::PLAYERID_ALL_PLAYERS, ghost);
    pMessage->SendServerToPlayerPlayerList_Add(Constants::PLAYERID_ALL_PLAYERS, pPlayer);

    // DMs keep the one true row, which takes the new name in place. NWNX_Rename
    // only refreshes the list of an observer who has this creature in their
    // object updates, so without this a DM elsewhere keeps the old name until
    // something else refreshes their list.
    pMessage->SendServerToPlayerPlayerList_Add(Constants::PLAYERID_ALL_GAMEMASTERS, pPlayer);

    // Anyone on the character-select screen sees the same: the player's row
    // takes the new name, through NWNX_Rename, and the old name stays beside it.
    for (auto *pViewer : pServer->GetPlayerList())
    {
        if (pViewer && pViewer->m_bPlayModuleListingCharacters && !pViewer->GetIsDM())
        {
            pMessage->SendServerToPlayerPlayModuleCharacterListResponse(pViewer->m_nPlayerID, pPlayer->m_oidPCObject, false);
            pMessage->SendServerToPlayerPlayModuleCharacterListResponse(pViewer->m_nPlayerID, pPlayer->m_oidPCObject, true);
            SendCharacterListGhost(pMessage, pViewer->m_nPlayerID, ghost, true);
        }
    }

    return (int32_t)nOldId;
}

// Take off the ghost row nListId (from SwapPlayerListIdentity), with the
// leave line. Nothing if it has gone already: brought back to life, or taken
// with its player.
NWNX_EXPORT ArgumentStack RemovePlayerListGhost(ArgumentStack&& args)
{
    auto nListId = (uint32_t)args.extract<int32_t>();

    auto ghostIt = std::find_if(s_PlayerListGhosts.begin(), s_PlayerListGhosts.end(),
        [&](const PlayerListGhost &ghost) { return ghost.nListId == nListId; });
    if (ghostIt == s_PlayerListGhosts.end())
        return {};

    auto nOwner = ghostIt->nOwner;
    RemoveCharacterListGhost(*ghostIt);
    s_PlayerListGhosts.erase(ghostIt);

    if (PlayerListIdOf(nOwner) != nListId)
        s_PlayerListMadeUpIds.erase(nListId);

    if (auto *pMessage = Globals::AppManager()->m_pServerExoApp->GetNWSMessage())
        SendPlayerListDelete(pMessage, Constants::PLAYERID_ALL_PLAYERS, nListId);

    return {};
}

// CServerExoAppInternal::RemovePCFromWorld (8193.37) segfaults when a player
// disconnects while driving a creature whose m_oidMaster no longer resolves to
// a creature, if any other client is on the character-select screen at that
// moment. Read from the disassembly after the 2026-09-22 production crash
// (RemovePCFromWorld+0xf3, reached from NWNX_Events' disconnect hook):
//
//   - if the driven creature's m_oidMaster is not OBJECT_INVALID, the function
//     stores GetCreatureByGameObjectID(m_oidMaster) WITHOUT a null check;
//   - it then walks the player list and, for every player with
//     m_bPlayModuleListingCharacters set, sends a character-list response
//     carrying that pointer's m_idSelf -- a read of NULL+8.
//
// The same lookup a few instructions later IS null-checked, and falls back to
// the driven creature itself (cmovne), and SaveServerCharacter separately
// refuses to save a possessed familiar whose master does not resolve. So
// clearing a dangling master here makes the first lookup agree with the
// engine's own fallback and changes nothing else: no character is saved that
// would not have been, and OnClientLeave sees the same object it would have.
//
// NWNX_Events hooks this at Order::Earliest, so NWNX_ON_CLIENT_DISCONNECT_BEFORE
// has already run by the time this sees the creature.
static Hooks::Hook s_RemovePCFromWorldHook = Hooks::HookFunction(&CServerExoAppInternal::RemovePCFromWorld,
    +[](CServerExoAppInternal *pThis, CNWSPlayer *pPlayer) -> void
    {
        auto *pServer   = Globals::AppManager()->m_pServerExoApp;
        auto *pCreature = pPlayer ? Utils::AsNWSCreature(Utils::GetGameObject(pPlayer->m_oidNWSObject)) : nullptr;

        if (pCreature && pCreature->m_oidMaster != Constants::OBJECT_INVALID &&
            !pServer->GetCreatureByGameObjectID(pCreature->m_oidMaster))
        {
            auto *pInfo = pServer->GetNetLayer()->GetPlayerInfo(pPlayer->m_nPlayerID);

            LOG_WARNING("RemovePCFromWorld: player '%s' is leaving while driving %x (tag '%s', associate type %d), "
                        "whose master %x no longer exists; clearing it to avoid the engine's null dereference",
                        pInfo ? pInfo->m_sPlayerName.CStr() : "?",
                        pCreature->m_idSelf, pCreature->m_sTag.CStr(),
                        pCreature->m_nAssociateType, pCreature->m_oidMaster);

            pCreature->m_oidMaster = Constants::OBJECT_INVALID;
        }

        s_RemovePCFromWorldHook->CallOriginal<void>(pThis, pPlayer);
    });

// The players listed on the character-select screen are named from whatever
// creature each one is DRIVING: HandlePlayerToServerPlayModuleCharacterList_Start
// passes GetGameObject()'s id to this message, which reads that creature's own
// name, portrait, and classes (8193.37 disassembly, 2026-10-28). So a player
// on an invasion was listed as "Intruder", which says who is invading. Name
// them by their PC body instead, as the in-game player list already does.
//
// It also makes the add match the remove: RemovePCFromWorld sends the master's
// id for a possessed creature, so a player who left mid-invasion was never
// taken off a list that had them under the Intruder's id. NWNX_Rename's own
// hook here (ON_MODULE_CHAR_LIST) runs after this one when it is on, and finds
// no player for the PC body of one driving something else, so it leaves the
// name alone. NWNX_Tweaks' HIDE_CLASSES_ON_CHAR_LIST replaces this message and
// dropped any entry whose id names no controlled creature; it looks the
// player up by their PC body too now (HideOnCharList.cpp).
static Hooks::Hook s_SendServerToPlayerPlayModuleCharacterListResponseHook = Hooks::HookFunction(
    &CNWSMessage::SendServerToPlayerPlayModuleCharacterListResponse,
    +[](CNWSMessage *pThis, PlayerID nPlayerId, ObjectID nCharacterId, int32_t bAdd) -> int32_t
    {
        auto *pServer = Globals::AppManager()->m_pServerExoApp;

        for (auto *pPlayer : pServer->GetPlayerList())
        {
            if (pPlayer && pPlayer->m_oidNWSObject == nCharacterId &&
                pPlayer->m_oidPCObject != Constants::OBJECT_INVALID && pPlayer->m_oidPCObject != nCharacterId &&
                pServer->GetCreatureByGameObjectID(pPlayer->m_oidPCObject))
            {
                nCharacterId = pPlayer->m_oidPCObject;
                break;
            }
        }

        return s_SendServerToPlayerPlayModuleCharacterListResponseHook->CallOriginal<int32_t>(pThis, nPlayerId, nCharacterId, bAdd);
    }, Hooks::Order::Earliest);

// CNWSPlayer::SaveServerCharacter (8193.37) writes whichever creature the
// client is driving (m_oidNWSObject) into the player's vault file. Only for a
// possessed familiar, or a DM possession (associate types 7 and 8), does it
// write the master instead, and it skips the save when that master does not
// resolve. Nothing checks that the creature it ends up with is a player
// character at all.
//
// So a player left driving a creature that has stopped being their possessed
// familiar gets that creature saved over their character. That happened on
// production on 2026-09-23: an Intruder really died, the module skipped the
// engine's forced unpossess (fixed in pw_mod_unpossesb since), OnApplyDeath
// removed it from its master's associates anyway, and the next save wrote the
// dead NPC into tyrese's ghost.bic. An NPC has class levels but no
// LvlStatList, so the next save of THAT -- CopyObject in the intro cutscene,
// its XP being 0 -- segfaulted in CNWSCreatureStats::SaveClassInfo, twice.
//
// Resolve the save target exactly the way the engine does and refuse to write
// anything that is not a player character. The player keeps their last good
// file; losing the progress since then is far better than losing the
// character, and a crash on every later login. FALSE is what the engine's
// callers already handle, since NWNX_Events' skip returns it too. Earliest, so
// a refused save does not raise the save events either.
//
// The engine saves only character types 3 and 4 (the byte at CNWSPlayer+0xb4)
// and returns before touching the creature otherwise; the same gate here keeps
// every other export (a DM's, for one) out of the check and out of the log.
static_assert(offsetof(CNWSPlayer, m_nCharacterType) == 0xb4);
static Hooks::Hook s_SaveServerCharacterHook = Hooks::HookFunction(&CNWSPlayer::SaveServerCharacter,
    +[](CNWSPlayer *pPlayer, int32_t bBackupPlayer) -> int32_t
    {
        auto *pServer   = Globals::AppManager()->m_pServerExoApp;
        auto *pCreature = pPlayer && (uint8_t)(pPlayer->m_nCharacterType - 3) < 2
            ? Utils::AsNWSCreature(Utils::GetGameObject(pPlayer->m_oidNWSObject))
            : nullptr;
        auto *pTarget   = pCreature;

        if (pCreature && (pCreature->GetIsPossessedFamiliar() ||
                          pCreature->m_nAssociateType == Constants::AssociateType::DMPossess ||
                          pCreature->m_nAssociateType == Constants::AssociateType::DMImpersonate))
        {
            pTarget = pServer->GetCreatureByGameObjectID(pCreature->m_oidMaster);
        }

        // A null target is a save the engine skips by itself.
        if (pTarget && !pTarget->m_bPlayerCharacter)
        {
            auto *pInfo = pServer->GetNetLayer()->GetPlayerInfo(pPlayer->m_nPlayerID);

            LOG_WARNING("SaveServerCharacter: refusing to save %x (tag '%s', associate type %d, master %x) "
                        "for player '%s': it is not a player character",
                        pTarget->m_idSelf, pTarget->m_sTag.CStr(), pTarget->m_nAssociateType,
                        pTarget->m_oidMaster, pInfo ? pInfo->m_sPlayerName.CStr() : "?");

            return false;
        }

        return s_SaveServerCharacterHook->CallOriginal<int32_t>(pPlayer, bBackupPlayer);
    }, Hooks::Order::Earliest);

// CNWSCreature::UnpossessFamiliar (8193.37) refuses, doing nothing at all but
// log "Unable to unpossess familiar. Player has no valid area.", when its
// first familiar exists but either the possessor or that familiar has no
// area -- e.g. the possessed creature is mid-jump while its client loads the
// destination. NWNX_Player's own hook on it, which PossessCreature installs,
// calls the engine and then cuts the associate link and restores the
// creature's old associate type WITHOUT checking whether the unpossess
// happened. After a refusal the player was left driving a creature that was
// no longer their familiar, which nothing could unpossess afterwards: the
// orphaned Intruder of 2026-09-27.
//
// When the engine is going to refuse, return before the hook chain, so
// neither the engine nor NWNX_Player's bookkeeping runs and the link survives
// for a later unpossess to succeed. The test is the engine's own, read from
// the 8193.37 decompile: the creature behind GetAssociateId(FAMILIAR, 1), then
// GetArea on it and on the possessor. Earliest, so this runs before
// NWNX_Player's Early hook however late that one is installed -- NWNX keeps
// hooks sorted by order, not by when they were made.
//
// This lives here rather than as a fix inside Plugins/Player, which comes from
// upstream and would lose the change at the next merge.
static Hooks::Hook s_UnpossessFamiliarHook = Hooks::HookFunction(&CNWSCreature::UnpossessFamiliar,
    +[](CNWSCreature *pPossessor) -> void
    {
        auto *pServer   = Globals::AppManager()->m_pServerExoApp;
        auto *pFamiliar = pServer->GetCreatureByGameObjectID(pPossessor->GetAssociateId(Constants::AssociateType::Familiar, 1));

        if (pFamiliar && (!pPossessor->GetArea() || !pFamiliar->GetArea()))
        {
            LOG_WARNING("UnpossessFamiliar: %x or its familiar %x has no area, so the engine would refuse; "
                        "keeping the familiar link for a later unpossess", pPossessor->m_idSelf, pFamiliar->m_idSelf);
            return;
        }

        s_UnpossessFamiliarHook->CallOriginal<void>(pPossessor);
    }, Hooks::Order::Earliest);

// CNWSPlayer::DropTURD (8193.37) makes a TURD for a leaving player only when
// the creature has an area, or failing that a desired area that still exists.
// Otherwise it deletes the TURD it just built and never adds it to the list.
// A login with no TURD to resume has neither: OnClientEnter is queued in
// LoadCharacterFinish, and m_oidDesiredArea is only set in
// InitiateModuleForPlayer, when the client's module message arrives later. So
// a player booted in OnClientEnter (a ban, a refused login), or who drops in
// that window, leaves no TURD at all. NWNXLib's POS hook on the same function runs
// after the engine and copies the leaver's NWNX_Object variables onto the TURD
// at the HEAD of the module's list, assuming it is the one just added. With no
// TURD added it is someone else's -- whoever left last -- and that character's
// variables are replaced wholesale by the leaver's. EatTURD restores them over
// the ones loaded from the .bic at that character's next login, so the next
// save writes another character's variables into their file.
//
// Production, 2026-09-28: Syclya Xao'se, banned and booted in OnClientEnter,
// twice, and Gers Fryar's and then Kitiara Vance's TURDs took her variables.
// The module's PC_UUID check (pw_inc_player) caught Kitiara holding Syclya's
// UUID and refused the login, and every refusal fed the same TURD back, so
// she was locked out until a restart. Before that check existed, the
// crossover would have been saved silently.
//
// When the engine is going to add no TURD, hide the list head from the POS
// hook for the duration of the call, so it has nothing to copy onto. The test
// is the engine's own, read from the 8193.37 disassembly: the driven creature
// (its master for a possessed familiar), then GetArea, then m_oidDesiredArea
// through GetAreaByGameObjectID. The engine does not touch the list on that
// path, so the head can go back afterwards unchanged. Earliest, so it wraps
// the POS hook (VeryEarly). A fix belongs upstream in NWNXLib/POS.cpp; this is
// here until then, because an upstream merge would lose an edit there.
static Hooks::Hook s_DropTURDHook = Hooks::HookFunction(&CNWSPlayer::DropTURD,
    +[](CNWSPlayer *pPlayer) -> void
    {
        auto *pServer   = Globals::AppManager()->m_pServerExoApp;
        auto *pObject   = pPlayer->GetGameObject();
        auto *pCreature = pObject ? pObject->AsNWSCreature() : nullptr;

        // No game object: the POS hook finds no source either, so nothing to guard.
        if (!pObject)
        {
            s_DropTURDHook->CallOriginal<void>(pPlayer);
            return;
        }

        if (pCreature && pCreature->GetIsPossessedFamiliar())
        {
            if (auto *pMaster = pServer->GetCreatureByGameObjectID(pCreature->m_oidMaster))
                pCreature = pMaster;
        }

        bool bAddsTURD = pCreature &&
            (pCreature->GetArea() ||
             (pCreature->m_oidDesiredArea != Constants::OBJECT_INVALID &&
              pServer->GetAreaByGameObjectID(pCreature->m_oidDesiredArea)));

        auto *pList = Utils::GetModule()->m_lstTURDList.m_pcExoLinkedListInternal;

        if (bAddsTURD || !pList || !pList->pHead)
        {
            s_DropTURDHook->CallOriginal<void>(pPlayer);
            return;
        }

        auto *pInfo = pServer->GetNetLayer()->GetPlayerInfo(pPlayer->m_nPlayerID);

        LOG_WARNING("DropTURD: %x ('%s', player '%s') leaves no TURD (no area, desired area %x); "
                    "hiding the TURD list from NWNX's POS copy so it cannot land on another character's",
                    pObject->m_idSelf, pCreature ? pCreature->m_pStats->GetFullName().CStr() : "?",
                    pInfo ? pInfo->m_sPlayerName.CStr() : "?",
                    pCreature ? pCreature->m_oidDesiredArea : Constants::OBJECT_INVALID);

        auto pHead = pList->pHead;
        pList->pHead = nullptr;
        s_DropTURDHook->CallOriginal<void>(pPlayer);
        pList->pHead = pHead;
    }, Hooks::Order::Earliest);

NWNX_EXPORT ArgumentStack ForceUpdateMageArmorStats(ArgumentStack&& args)
{
    auto oidCreature = args.extract<ObjectID>();

    if (auto *pCreature = Globals::AppManager()->m_pServerExoApp->GetCreatureByGameObjectID(oidCreature))
    {
        auto *pChestItem = pCreature->m_pInventory->GetItemInSlot(Constants::EquipmentSlot::Chest);
        pCreature->ComputeArmourClass(pChestItem, true);
    }

    return {};
}

// A creature whose appearance id is swapped wholesale (Risenholm wildshape, dodgeroll,
// DM appearance tools) renders naked to any player who entered the area DURING the swap.
// The engine only ever sends an appearance *delta*: it diffs live state against that
// player's CLastUpdateObject, and theirs cached the animal form -- empty armour part
// slots. The equipped items never changed, so flipping the appearance id back matches on
// equipment and only the appearance id is re-sent, leaving the humanoid model wearing the
// animal's (empty) parts. Players present before the swap are unaffected because their
// cache holds the correct humanoid part data from before.
//
// Poisoning the cached appearance block makes ComputeAppearanceUpdateRequired flag every
// field dirty, so the next WriteGameObjUpdate_UpdateAppearance re-sends the whole thing.
// NWNX_Item_SetItemAppearance already relies on this exact trick, but only invalidates the
// three armour item oids; a wholesale appearance swap needs the part variations, phenotype,
// and colours too.
//
// Clear() alone is NOT enough, because it parks every field at a value a creature really
// holds, and a field that compares equal is never written. The diff is field by field,
// each with its own dirty bit (tail 0x800, wing 0x1000), and WriteGameObjUpdate_
// UpdateAppearance writes the tail and wing DWORDs only under those bits. So clearing a
// tail and calling this in the same tick -- which pw_ee_endwildshp does on every unshift --
// left the cached tail at Clear()'s 0 and the live tail at CREATURE_TAIL_TYPE_NONE, also 0.
// The tail delta that would have gone out without this call was cancelled by it, and every
// observer kept rendering the wildshape tail until an area change rebuilt their cache.
// (Read from the nwserver 8193.37 disassembly, 2026-09-27.) Every field is therefore set
// to a value no creature can hold, not just the appearance type.
//
// The offsets are the ones ComputeAppearanceUpdateRequired compares, measured from the
// CLastUpdateObject it is handed.
static_assert(offsetof(CLastUpdateObject, m_cAppearance) + offsetof(CNWSPlayerLUOAppearanceInfo, m_nAppearanceType) == 0x14);
static_assert(offsetof(CLastUpdateObject, m_cAppearance) + offsetof(CNWSPlayerLUOAppearanceInfo, m_nTailVariation) == 0x44);
static_assert(offsetof(CLastUpdateObject, m_cAppearance) + offsetof(CNWSPlayerLUOAppearanceInfo, m_nWingVariation) == 0x48);
static void PoisonAppearanceCache(CNWSPlayerLUOAppearanceInfo &cAppearance)
{
    cAppearance.Clear();

    // Item oids and weapon VFX all feed the one items bit, 0x200.
    cAppearance.m_oidLeftHandItem   = 0xFFFFFFFF;
    cAppearance.m_oidRightHandItem  = 0xFFFFFFFF;
    cAppearance.m_oidChestItem      = 0xFFFFFFFF;
    cAppearance.m_oidHeadItem       = 0xFFFFFFFF;
    cAppearance.m_oidCloakItem      = 0xFFFFFFFF;
    cAppearance.m_nRightHandItemVFX = 0xFF;
    cAppearance.m_nLeftHandItemVFX  = 0xFF;

    cAppearance.m_nAppearanceType = 0xFFFF;
    cAppearance.m_nPhenoType      = 0xFF;
    cAppearance.m_nGender         = 0xFF;
    cAppearance.m_nSkinColor      = 0xFF;
    cAppearance.m_nHairColor      = 0xFF;
    cAppearance.m_nTattooColor1   = 0xFF;
    cAppearance.m_nTattooColor2   = 0xFF;
    cAppearance.m_nHeadVariation  = 0xFFFF;
    cAppearance.m_nTailVariation  = 0xFFFFFFFF;
    cAppearance.m_nWingVariation  = 0xFFFFFFFF;

    for (auto &nPart : cAppearance.m_pPartVariation)
        nPart = 0xFFFF;
}

NWNX_EXPORT ArgumentStack ForceAppearanceUpdate(ArgumentStack&& args)
{
    auto oidCreature      = args.extract<ObjectID>();
    auto bFullObjectUpdate = args.extract<int32_t>();

    if (oidCreature == Constants::OBJECT_INVALID)
        return {};

    auto *pMessage = Globals::AppManager()->m_pServerExoApp->GetNWSMessage();

    for (auto *pPlayer : Globals::AppManager()->m_pServerExoApp->GetPlayerList())
    {
        if (bFullObjectUpdate)
        {
            // Hammer: drop the cached record entirely, so the next tick takes the
            // CreateNewLastUpdateObject path and re-sends the object exactly as a client
            // walking into the area would receive it. Heavier -- it also re-sends position,
            // hit points, action queue and effect icons -- so only for cases the appearance
            // block alone does not cover.
            pMessage->DeleteLastUpdateObjectsForObject(pPlayer, oidCreature);
        }
        else if (auto *pLUO = pPlayer->GetLastUpdateObject(oidCreature))
        {
            PoisonAppearanceCache(pLUO->m_cAppearance);
        }
    }

    return {};
}

// ---------------------------------------------------------------------------
// Body parts re-tinted after a texture-replacing VFX
//
// When a duration VFX whose progfx.2da row is Type 1 (a texture replace:
// Stoneskin, Petrify, the jewel and bone skins, ShadowSkin, IceSkin...) ends,
// the client puts each body part's PLT back through
// CNWCAnimBaseParts::RestoreTexture, which re-applies every part with ONE
// stored block of ten palette colours -- the block written by the last part
// loaded (CNWCAnimBaseParts::ReplaceTexture keeps the resref per part but the
// colours in a single buffer at +0x18). Armour coloured per part
// (ITEM_APPR_TYPE_ARMOR_COLOR 6..119, the tailor's per-part mode) therefore
// comes back with one part's colours on all of them, usually the untouched
// whole-piece "defaults". Whole-piece colours are identical on every part and
// survive. Read from nwmain-linux 8193.37 and reproduced in game 2026-09-27
// with two tailor dummies in the same padded armour.
//
// Nothing the server re-sends repairs that on its own: the client only
// reloads a part whose VARIATION differs from the one it has
// (CNWCCreatureAppearance::CreateBodyParts skips the rest), so
// ForceAppearanceUpdate, its full-object variant, and an NWNX unequip+equip
// were each tried in game and changed nothing. A player's own re-equip works
// because the parts go naked and come back.
//
// So that is what this does, invisibly. On the first object update the
// player receives after the effect is removed -- the one carrying the VFX
// 'D' delta, and WriteGameObjUpdate_UpdateObject writes the appearance block
// BEFORE the 'U' block holding the VFX list -- two more appearance blocks are
// appended: the chest item gone and every part variation 0 (parts unloaded),
// then the chest item back and the real values. The client handles a whole
// message before it renders, so the parts reload with the right per-part
// colours and no frame ever shows the swap.
// Whole-piece armour gets the same treatment: two small blocks and one reload
// of the equipped parts is cheaper than telling the two apart.
// ---------------------------------------------------------------------------

static_assert(offsetof(CNWSCreature, m_cAppearance) + offsetof(CNWSCreatureAppearanceInfo, m_pPartVariation) == 0xa74);

// (player id << 32 | creature oid) -> when it was queued. Consumed by the
// update hook below; an entry the player's updates never reach (they stopped
// seeing the creature) is dropped, unused, once it is older than a few seconds.
static std::unordered_map<uint64_t, std::chrono::steady_clock::time_point> s_PendingPartRefresh;

// Make the player's next tick carry an appearance update for the creature
// even if nothing changed: a cached part value no creature has. The client
// gets the real value, which it already has, and ignores it. Only works
// BEFORE the tick's compare; the caller stores the tick's fields into the
// cache right after the update hook, which undoes a poison set there.
static void PoisonPartCache(CLastUpdateObject *pLUO)
{
    pLUO->m_cAppearance.m_pPartVariation[0] = 0xFFFF;
}

static uint64_t PartRefreshKey(uint32_t nPlayerId, ObjectID oidCreature)
{
    return (uint64_t(nPlayerId) << 32) | oidCreature;
}

// visualeffects.2da ProgFX_Duration -> progfx.2da Type == 1.
static bool IsTextureReplaceVfx(int32_t nRow)
{
    static std::unordered_map<int32_t, bool> s_Cache;

    auto it = s_Cache.find(nRow);
    if (it != s_Cache.end())
        return it->second;

    // Through the name cache, not the fixed table slots: the dedicated server
    // never fills the progfx slot (CTwoDimArrays::Load2DArrays loads it in a
    // client-only block), so GetProgFxTable() is null here and a check built
    // on it was silently false for every row (2026-09-27).
    bool bReplace = false;
    int32_t nProgFx = 0, nType = 0;
    auto *pVfx    = Globals::Rules()->m_p2DArrays->GetCached2DA("visualeffects", true);
    auto *pProgFx = Globals::Rules()->m_p2DArrays->GetCached2DA("progfx", true);

    if (pVfx && pProgFx
        && pVfx->GetINTEntry(nRow, "ProgFX_Duration", &nProgFx)
        && pProgFx->GetINTEntry(nProgFx, "Type", &nType))
        bReplace = nType == 1;

    s_Cache[nRow] = bReplace;
    return bReplace;
}

// Whether a texture replace is on the creature right now. The effect whose
// removal queued a refresh is already out of the list by the time the update
// hook asks.
static bool HasTextureReplaceVfx(CNWSCreature *pCreature)
{
    auto &effects = pCreature->m_appliedEffects;

    for (int32_t i = 0; i < effects.num; i++)
    {
        if (effects.element[i]
            && effects.element[i]->m_nType == Constants::EffectTrueType::VisualEffect
            && IsTextureReplaceVfx(effects.element[i]->GetInteger(0)))
            return true;
    }

    return false;
}

// Queue the refresh for every player currently tracking the creature.
// bForceUpdate poisons each player's cached part list so the next tick sends
// an update even when nothing else changed; the script export needs that,
// whereas a VFX removal already brings its own 'D'.
static void QueueBodyPartRefresh(CNWSCreature *pCreature, bool bForceUpdate)
{
    int32_t nQueued = 0;
    bool bHasParts = false;
    for (uint16_t nPart : pCreature->m_cAppearance.m_pPartVariation)
        bHasParts |= nPart != 0;

    if (!bHasParts)                                  // not a part-based body
        return;

    auto tNow = std::chrono::steady_clock::now();

    for (auto *pPlayer : Globals::AppManager()->m_pServerExoApp->GetPlayerList())
    {
        auto *pLUO = pPlayer->GetLastUpdateObject(pCreature->m_idSelf);
        if (!pLUO)
            continue;

        s_PendingPartRefresh[PartRefreshKey(pPlayer->m_nPlayerID, pCreature->m_idSelf)] = tNow;
        nQueued++;

        if (bForceUpdate)
            PoisonPartCache(pLUO);
    }

    LOG_DEBUG("Body part refresh queued for creature %x on %d player(s)", pCreature->m_idSelf, nQueued);
}

static Hooks::Hook s_OnRemoveVisualEffectHook = Hooks::HookFunction(&CNWSEffectListHandler::OnRemoveVisualEffect,
    +[](CNWSEffectListHandler *pThis, CNWSObject *pObject, CGameEffect *pEffect) -> int32_t
    {
        int32_t nRet = s_OnRemoveVisualEffectHook->CallOriginal<int32_t>(pThis, pObject, pEffect);

        if (auto *pCreature = Utils::AsNWSCreature(pObject))
            if (IsTextureReplaceVfx(pEffect->GetInteger(0)))
                QueueBodyPartRefresh(pCreature, false);

        return nRet;
    }, Hooks::Order::Late);

// ---------------------------------------------------------------------------
// Shoulders put back when one cloak is swapped for another
//
// cloakmodel.2da's HIDESHOL and HIDESHOR hide the left and right shoulder
// parts under a cloak. CNWCCreatureAppearance::CreateCloak applies them when
// it attaches a cloak, detaching part 15 or 14 if the new row says so, but
// nothing there puts a shoulder BACK when the new row says 0. The only restore
// is on its remove path (a cloak to no cloak), which rebuilds parts 14 and 15
// alone, through CreateBodyParts with the appearance's +0x11c flag set. So a
// swap straight from a cloak that hides them (Great Cloak, row 3) to one that
// does not (Dragon Knight, row 14) left the pauldrons off until something
// rebuilt the body: an armour colour change at the tailor brought them back
// (player report, 2026-10-10). Read from nwmain-linux 8193.37.
//
// The server already writes a swap as a delete of the cloak slot and an add
// (WriteGameObjUpdate_UpdateAppearance), but in one appearance block, which
// the client applies as one change from the old cloak to the new. So after
// the block carrying a swap, two more go out in the same message, as for the
// part refresh above: no cloak, then the new one. The client takes the remove
// path, restoring the shoulders, then attaches the new cloak and hides what
// ITS row hides: the same as taking one cloak off and putting the other on.
// No cloak's own behaviour changes. A body rebuild still brings the shoulders
// back under any cloak, as it always has, and players' looks are set up
// around that, so it is left alone.
// ---------------------------------------------------------------------------

static_assert(offsetof(CNWSCreature, m_cAppearance) + offsetof(CNWSCreatureAppearanceInfo, m_oidCloakItem) == 0xaa4);
static_assert(offsetof(CLastUpdateObject, m_cAppearance) + offsetof(CNWSPlayerLUOAppearanceInfo, m_oidCloakItem) == 0x4c);

static constexpr uint32_t APPEARANCE_ITEMS = 0x200;

// Whether the update about to be written swaps one worn cloak for another.
// Read before the original runs; the caller only moves the tick's fields into
// the cache after the update hook.
static bool IsCloakSwap(CNWSCreature *pCreature, CLastUpdateObject *pLUO, uint32_t nObjectAppearanceUpdatesRequired)
{
    if (!pCreature || !pLUO || !(nObjectAppearanceUpdatesRequired & APPEARANCE_ITEMS))
        return false;

    ObjectID oidWas = pLUO->m_cAppearance.m_oidCloakItem;
    ObjectID oidNow = pCreature->m_cAppearance.m_oidCloakItem;

    return oidWas != Constants::OBJECT_INVALID && oidNow != Constants::OBJECT_INVALID && oidWas != oidNow;
}

static void WriteCloakReattach(CNWSMessage *pMessage, CNWSPlayer *pPlayer, CNWSCreature *pCreature, CLastUpdateObject *pLUO)
{
    auto &cAppearance = pCreature->m_cAppearance;
    const ObjectID oidCloak = cAppearance.m_oidCloakItem;

    LOG_DEBUG("Cloak reattach written for creature %x to player %d", pCreature->m_idSelf, pPlayer->m_nPlayerID);

    // Each block lists only what differs from the cached copy, so the cache
    // follows each write, as in the part refresh.
    cAppearance.m_oidCloakItem = Constants::OBJECT_INVALID;
    pMessage->WriteGameObjUpdate_UpdateAppearance(pCreature, pLUO, APPEARANCE_ITEMS, pPlayer);
    pMessage->UpdateLastUpdateObjectAppearance(pCreature, pLUO, APPEARANCE_ITEMS);

    cAppearance.m_oidCloakItem = oidCloak;
    pMessage->WriteGameObjUpdate_UpdateAppearance(pCreature, pLUO, APPEARANCE_ITEMS, pPlayer);
    pMessage->UpdateLastUpdateObjectAppearance(pCreature, pLUO, APPEARANCE_ITEMS);
}

// Update tracing (SetUpdateTrace): a debug log line for every object update
// written for a traced object, to any player. Built to find why a /ride rider
// is drawn trailing its carrier on every client while the server has the two
// on one spot (2026-11-26). A client walks a moving creature along the
// waypoints its update carries and ignores the server's position until the
// walk ends (nwmain's CNWCCreature::WalkUpdateLocation), so a rider whose new
// path reaches a client a cycle after the carrier's would keep the offset to
// the end of the walk. Each line gives the time, the player and object, the
// update flags, the bytes the object took and the message size after it
// against the message limit, the walk the player's cache held before the
// write (path number, walk-to point, animation: the caller brings the cache
// up to date after the write, not the write itself), and the object's own
// animation and path now (waypoint count and client path number). Lines for
// objects written into one message share a time to the millisecond.
static std::unordered_set<ObjectID> s_UpdateTrace;

NWNX_EXPORT ArgumentStack SetUpdateTrace(ArgumentStack&& args)
{
    auto oid = args.extract<ObjectID>();
    auto bOn = args.extract<int32_t>();

    if (bOn) s_UpdateTrace.insert(oid);
    else     s_UpdateTrace.erase(oid);

    return {};
}

static void TraceUpdate(CNWSMessage *pMessage, CNWSPlayer *pPlayer, CNWSObject *pObject, CLastUpdateObject *pLUO,
    uint32_t nObjectUpdatesRequired, uint32_t nSizeBefore, uint8_t nPathBefore, Vector vWalkToBefore, int32_t nAnimBefore)
{
    auto nMicros = std::chrono::duration_cast<std::chrono::microseconds>(
        std::chrono::steady_clock::now().time_since_epoch()).count();
    uint32_t nSizeAfter = pMessage->PeekAtWriteMessageSize();
    int32_t nLimit = Globals::AppManager()->m_pServerExoApp->m_pcExoAppInternal->m_nGameObjectUpdateMessageLimit;

    int32_t nWayPoints = -1, nClientPath = -1;
    if (auto *pCreature = Utils::AsNWSCreature(pObject))
    {
        if (auto *pPath = pCreature->m_pcPathfindInformation)
        {
            nWayPoints = pPath->m_nWayPoints;
            nClientPath = pPath->m_nClientPathNumber;
        }
    }

    LOG_INFO("UPDATETRACE t=%lld.%03lld player=%d obj=%x flags=%08x bytes=%u msg=%u/%d"
        " cached path=%u walkto=(%.2f,%.2f) anim=%d | now anim=%d waypoints=%d clientpath=%d pos=(%.2f,%.2f)",
        (long long)(nMicros / 1000), (long long)(nMicros % 1000), pPlayer->m_nPlayerID, pObject->m_idSelf,
        nObjectUpdatesRequired, nSizeAfter - nSizeBefore, nSizeAfter, nLimit,
        nPathBefore, vWalkToBefore.x, vWalkToBefore.y, nAnimBefore,
        pObject->m_nAnimation, nWayPoints, nClientPath,
        pObject->m_vPosition.x, pObject->m_vPosition.y);
}

// NWNX_Rename's name updates come through the hook below with a FAKE cache.
// Rename::SendNameUpdate writes a name-only update (appearance flag 0x400)
// whenever a creature's name override is set or cleared, and since the engine
// writes no appearance block without a non-null cache, it passes 0xDEADBEEF
// for one. The engine never reads it for that flag, so nothing in the hook
// may either. The part refresh did: with a refresh pending for that player
// and creature, it wrote its two appearance blocks against 0xDEADBEEF, and
// the engine segfaulted reading it (production, 2026-12-12 04:40:10 UTC, an
// Intruder killed in a Scar: 24 ms after its invasion ended, a closure's
// NWNX_Rename_ClearPCNameOverride, most likely the teardown lifting the
// defenders' "ENEMY" names; the refresh can only have been queued by a
// texture-replacing VFX ending on that creature in the same moment). A name
// update is not the one carrying the VFX delete, so the refresh is left
// queued for the next real update, which follows within a tick.
static CLastUpdateObject *const RENAME_FAKE_LUO = reinterpret_cast<CLastUpdateObject*>(0xDEADBEEF);

static Hooks::Hook s_WriteGameObjUpdate_UpdateObjectHook = Hooks::HookFunction(&CNWSMessage::WriteGameObjUpdate_UpdateObject,
    +[](CNWSMessage *pThis, CNWSPlayer *pPlayer, CNWSObject *pObject, CLastUpdateObject *pLUO,
        uint32_t nObjectUpdatesRequired, uint32_t nObjectAppearanceUpdatesRequired) -> void
    {
        // The player's cache, or none for a name update from NWNX_Rename,
        // above. The original still gets pLUO as it came.
        CLastUpdateObject *pCache = pLUO == RENAME_FAKE_LUO ? nullptr : pLUO;

        bool bCloakSwap = IsCloakSwap(Utils::AsNWSCreature(pObject), pCache, nObjectAppearanceUpdatesRequired);

        // What the player's cache held going in, and the message size, for
        // the trace.
        bool bTrace = !s_UpdateTrace.empty() && s_UpdateTrace.count(pObject->m_idSelf);
        uint32_t nSizeBefore = 0;
        uint8_t nPathBefore = 0;
        Vector vWalkToBefore = {0.0f, 0.0f, 0.0f};
        int32_t nAnimBefore = -1;
        if (bTrace)
        {
            nSizeBefore = pThis->PeekAtWriteMessageSize();
            if (pCache)
            {
                nPathBefore = pCache->m_nPlayerPathNumber;
                vWalkToBefore = pCache->m_vWalkTo;
                nAnimBefore = pCache->m_nAnimation;
            }
        }

        s_WriteGameObjUpdate_UpdateObjectHook->CallOriginal<void>(pThis, pPlayer, pObject, pLUO,
            nObjectUpdatesRequired, nObjectAppearanceUpdatesRequired);

        if (bTrace)
            TraceUpdate(pThis, pPlayer, pObject, pCache, nObjectUpdatesRequired, nSizeBefore, nPathBefore, vWalkToBefore, nAnimBefore);

        // Right behind the block carrying the swap (see "Shoulders put back").
        if (bCloakSwap)
            WriteCloakReattach(pThis, pPlayer, Utils::AsNWSCreature(pObject), pCache);

        // Party members come through here with no LUO, and NWNX_Rename's name
        // updates with a fake one: nothing to refresh, and the refresh stays
        // queued. Past this point pLUO is the player's real cache.
        if (!pCache || s_PendingPartRefresh.empty())
            return;

        auto it = s_PendingPartRefresh.find(PartRefreshKey(pPlayer->m_nPlayerID, pObject->m_idSelf));
        if (it == s_PendingPartRefresh.end())
            return;

        auto *pCreature = Utils::AsNWSCreature(pObject);
        bool bFresh = std::chrono::steady_clock::now() - it->second < std::chrono::seconds(10);
        s_PendingPartRefresh.erase(it);

        if (!bFresh || !pCreature)
            return;

        // Not while another texture replace is still on the creature: the
        // reload would pull the parts out from under a replace the client has
        // live. The skin spells each flash VFX_DUR_PROT_STONESKIN for 3.0s, and
        // a hasted caster lands two spells exactly 3.0s apart, so Ironskin's
        // flash ends in the tick Stoneskin's begins. On production (2026-09-30)
        // a caster and the party member beside her both stopped answering the
        // server in that very second, twice in six minutes, and not when the
        // same two spells landed 4s apart unhasted. Not yet reproduced on a
        // client. Nothing is lost by waiting: the replace that is still up
        // queues a refresh of its own when it ends.
        if (HasTextureReplaceVfx(pCreature))
            return;

        // Written into the update carrying the removal, i.e. right behind the
        // VFX 'D' in the same message. That is the write that works: in game
        // (2026-09-27) a cycle sent only in a LATER tick, after the client had
        // swept the stopped effect, re-tinted some parts and left others,
        // however often it was repeated, whereas this one restored every part.
        LOG_DEBUG("Body part refresh written for creature %x to player %d", pObject->m_idSelf, pPlayer->m_nPlayerID);

        // Parts (0x100) and equipped items (0x200) together: the chest item
        // has to leave and come back with the parts, because the client keeps
        // the per-part colours only as long as it does. Its chest-delete
        // branch wipes them to "no override" and its chest-add branch re-reads
        // them from the item before the rebuild; a parts-only pair was tried
        // first and re-tinted just some of the parts.
        static constexpr uint32_t APPEARANCE_PARTS_AND_ITEMS = 0x300;
        auto &cAppearance = pCreature->m_cAppearance;
        uint16_t nSavedParts[19];
        memcpy(nSavedParts, cAppearance.m_pPartVariation, sizeof(nSavedParts));
        const ObjectID oidChest = cAppearance.m_oidChestItem;

        // Both blocks list only what differs from the player's cached copy, so
        // the cache has to follow each write, or the second block would be
        // empty and the client would keep the unloaded parts.
        memset(cAppearance.m_pPartVariation, 0, sizeof(nSavedParts));
        cAppearance.m_oidChestItem = Constants::OBJECT_INVALID;
        pThis->WriteGameObjUpdate_UpdateAppearance(pObject, pLUO, APPEARANCE_PARTS_AND_ITEMS, pPlayer);
        pThis->UpdateLastUpdateObjectAppearance(pObject, pLUO, APPEARANCE_PARTS_AND_ITEMS);

        memcpy(cAppearance.m_pPartVariation, nSavedParts, sizeof(nSavedParts));
        cAppearance.m_oidChestItem = oidChest;
        pThis->WriteGameObjUpdate_UpdateAppearance(pObject, pLUO, APPEARANCE_PARTS_AND_ITEMS, pPlayer);
        pThis->UpdateLastUpdateObjectAppearance(pObject, pLUO, APPEARANCE_PARTS_AND_ITEMS);
    }, Hooks::Order::Late);

NWNX_EXPORT ArgumentStack RefreshBodyParts(ArgumentStack&& args)
{
    if (auto *pCreature = Utils::AsNWSCreature(Utils::GetGameObject(args.extract<ObjectID>())))
        QueueBodyPartRefresh(pCreature, true);

    return {};
}

// Send a player's pending game object updates now, instead of on the server's
// own cycle. The server sends each player at most one object update every
// game-obj-update-interval (200 ms by default), timed from the last send rather
// than on a fixed beat (CServerExoAppInternal::UpdateClientGameObjectsForPlayer),
// so a change made by a script reaches the client anything up to 200 ms later,
// and the wait drifts from one send to the next. Scripted motion chained from
// one-second lerps -- the Dredgers' sea and rocks (pw_inc_dredgrock) -- shows
// that drift as a hitch: a leg that waits longer than the one before arrives
// after the last lerp has finished, and everything stands still until it does.
// Halving the interval only made the hitches smaller and more frequent
// (2026-10-06). Called straight after each leg is set, every leg goes out at
// once; the forced send also resets the player's own cycle to that moment.
// bForce with no time takes the engine's own "now" branch, as a player
// joining does.
NWNX_EXPORT ArgumentStack FlushObjectUpdates(ArgumentStack&& args)
{
    if (auto *pPlayer = FindPlayerForCreature(args.extract<ObjectID>()))
        Globals::AppManager()->m_pServerExoApp->m_pcExoAppInternal->UpdateClientGameObjectsForPlayer(pPlayer, true, 0);

    return {};
}

// The most bytes of game object updates the server writes into one message to a
// player (settings.tml server.tweaks.message-limit, m_nGameObjectUpdateMessageLimit;
// 400 by default). Once a message reaches it, the rest of what changed waits for
// that player's next update, a cycle later
// (CNWSMessage::ComputeGameObjectUpdateForCategory stops at PeekAtWriteMessageSize
// >= the limit). 400 bytes does not hold one second of the Dredgers' sea -- every
// rock and sheet rewrites its transform each leg -- so part of each leg arrived a
// cycle late: rocks and sea hitched every few seconds, and once a handover's
// "hide the old sheet" landed without its "show the new one", leaving the seabed
// bare for a frame (2026-10-06). The limit only caps one message; it sends no
// more in total. The loading limit is left alone. Returns the previous limit, and
// leaves it as it was for a limit of 0 or less.
NWNX_EXPORT ArgumentStack SetObjectUpdateMessageLimit(ArgumentStack&& args)
{
    auto nLimit     = args.extract<int32_t>();
    auto *pInternal = Globals::AppManager()->m_pServerExoApp->m_pcExoAppInternal;
    int32_t nOld    = pInternal->m_nGameObjectUpdateMessageLimit;

    if (nLimit > 0)
        pInternal->SetGameObjectUpdateMessageLimit(nLimit);

    return nOld;
}

// How many 2DAs the server keeps parsed: nUser for scripts (Get2DAString),
// nEngine for its own lookups (item property builders, level-up, spell levels,
// item visual effects). CTwoDimArrays keeps each as a most-recently-used list
// and parses a 2DA again from its file whenever one it dropped is asked for.
// The constructor sets 10 and 11 (m_nUser2daCacheSize, m_n2daCacheSize), and
// settings.tml's server.tweaks.2da-user-cache-size and 2da-engine-cache-size
// never reach them at startup: on dev, with both at 1000, a script's eleventh
// 2DA still dropped the first. Their config callbacks store only the low byte
// (mov %dl), and only when the value changes. A dropped visualeffects.2da
// (33,502 rows) took 30 to 48 ms to parse again, progfx.2da 30 ms, spells.2da
// 17 to 30 ms; GEARMOD reads both of the first two for every piece it draws, so
// a server running other 2DA-heavy scripts paid that per piece (2026-11-22).
// Both limits are one byte, so 1 to 255; 0 or less leaves one as it is. A
// smaller limit takes effect a 2DA at a time, as Update2DACache drops one tail
// per insert. Returns the previous user limit.
NWNX_EXPORT ArgumentStack Set2DACacheSize(ArgumentStack&& args)
{
    auto nUser   = args.extract<int32_t>();
    auto nEngine = args.extract<int32_t>();
    auto *p2DAs  = Globals::Rules()->m_p2DArrays;
    int32_t nOld = p2DAs->m_nUser2daCacheSize;

    if (nUser > 0)
        p2DAs->m_nUser2daCacheSize = static_cast<uint8_t>(std::min(nUser, 255));
    if (nEngine > 0)
        p2DAs->m_n2daCacheSize = static_cast<uint8_t>(std::min(nEngine, 255));

    return nOld;
}

NWNX_EXPORT ArgumentStack ExecuteCommand(ArgumentStack&& args)
{
    auto cmdPath = args.extract<std::string>();
    std::vector<std::string> cmdArgList;

    for (int i = 0; i < 6; i++)
    {
        auto cmdArg = args.extract<std::string>();

        if (cmdArg == "") break;

        cmdArgList.push_back(cmdArg);
    }

    std::stringstream input;

    try
    {
        subprocess::popen cmd(cmdPath, cmdArgList);
        input << cmd.stdout().rdbuf();
    }
    catch (const std::exception& err)
    {
        LOG_ERROR("Plugin 'Risenholm' failed popen. Error: %s", err.what());
    }

    return input.str();
}

NWNX_EXPORT ArgumentStack StartLevelUp(ArgumentStack&& args)
{
    if (auto *pPlayer = Utils::PopPlayer(args))
    {
        auto *pMessage = Globals::AppManager()->m_pServerExoApp->GetNWSMessage();
        pMessage->SendServerToPlayerLevelUp_Begin(pPlayer->m_nPlayerID, Utils::AsNWSCreature(pPlayer->GetGameObject()));
    }
    return {};
}

NWNX_EXPORT ArgumentStack CheckForShutdownFile(ArgumentStack&& args)
{
    std::string filePath = "/nwn/home/shutdown.txt";
    std::ifstream file(filePath);
    if (file.good()) {
        file.close();
        if (std::remove(filePath.c_str()) != 0) {
            LOG_ERROR("Error deleting file: %s", filePath);
        }
        return 1;
    }
    return 0;
}

}

NWNX_EXPORT ArgumentStack FixItemDestroySkipUseableState(ArgumentStack&& args)
{
    if (auto *pItem = Utils::PopItem(args))
    {
        pItem->RestoreUsedActiveProperties(false);
        pItem->UpdateUsedActiveProperties();
    }
    return {};
}

NWNX_EXPORT ArgumentStack AddAttackOfOpportunity(ArgumentStack&& args)
{
	if (auto *pCreature = Utils::PopCreature(args))
	{
		auto *pCombatRound = pCreature->m_pcCombatRound;
		if (pCombatRound->GetTotalAttacks() < 50)
		{
			auto oidTarget = args.extract<ObjectID>();
			if (oidTarget != Constants::OBJECT_INVALID)
				pCombatRound->AddAttackOfOpportunity(oidTarget); 
		}
	}

    return {};
} 

// RISENHOLM MODIFICATION: an attack of opportunity does not change the attacker's target.
//
// AddAttackOfOpportunity queues a combat round action of type 1 (attack) aimed at
// its own target with m_bActionRetargettable = 0 (disassembled at 0x651d10), as
// AddParryAttack and AddWhirlwindAttack also do. When AIActionAttackObject
// reaches such an action and its target is not the ATTACKOBJECT node's target,
// it does
//
//     m_oidAttemptedAttackTarget = action.m_oidTarget;
//
// before swinging (nwscreatureaicombat.cpp, AIActionAttackObject case 1), and
// nothing ever sets it back: the only other writers are ChangeAttackTarget, the
// INVALID -> node target fill-in at the top of the same function, and
// RunActions clearing it when the action queue empties. The node keeps the real
// target and later swings go there, but GetAttemptedAttackTarget() reports
// the AoO victim until the creature next changes target. That is how the
// maneuvers (pw_sp_mv_*), Action Surge, Shockwave, and the NPC AI pick their
// target, so a Shield Fighting AoO sent the next Knockdown to whoever had just
// hit the shield-bearer. It also hits the engine's own movement AoOs, Parry
// ripostes, and Whirlwind Attack, which go through the same code.
//
// The node's target is mirrored in m_oidCurrentActionTarget (RunActions sets it
// from m_pParameter[0], ChangeAttackTarget alongside the node), so a call that
// moves the attempted target without moving that is the case above, and it is
// put back. The node itself is not read after the call: the swing runs the
// attack event script, which can clear the action queue under us.
//
// m_oidAttackTarget (GetAttackTarget) and the facing lock are left alone. They
// follow whatever is being swung at, the AoO victim during the AoO, and the
// next ordinary swing sets them back to the node's target.
static_assert(offsetof(CNWSObject, m_oidCurrentActionTarget) == 0x94, "CNWSObject layout changed");
static_assert(offsetof(CNWSCreature, m_oidAttemptedAttackTarget) == 0x720, "CNWSCreature layout changed");

// RISENHOLM MODIFICATION: a creature that changes target keeps the rest of its combat round.
//
// StartCombatRound runs only when no round is in progress. It works out the
// attacks and schedules them as up to three combat round actions of type 1,
// about 0, 2, and 4 seconds into the round on the round's own clock (each one
// pauses that clock for its animation; InitializeAttackActions, 8193.37
// disassembly at 0x650af0). The actions carry the time they fall due, so the
// schedule is absolute within the round.
//
// Changing target alone does not disturb that: ChangeAttackTarget calls
// UpdateAttackTargetForAllActions, which re-aims every retargettable attack.
// Clearing the attack action does. CNWSCreature::ClearAction, for an
// interruptible ATTACKOBJECT node, runs ProcessPendingCombatActions and then
// RemoveAllActions and ClearAllAttacks on the round (disassembly at 0x46fce0),
// but leaves m_bRoundStarted set and the round's clock running. The next
// ATTACKOBJECT finds a round in progress with nothing in it, so it does
// nothing until IncrementTimer passes the round's length and EndCombatRound
// lets a fresh round start: up to six seconds of standing still, three on
// average. A player's click on a new target clears the queue
// (AddAttackActions with bClearActions, from CNWSMessage), and so does every
// script that calls ClearAllActions mid-round, nw_i0_generic's
// DetermineCombatRound included, even when it attacks the same target again.
//
// So the attacks the wipe throws away are kept here, and handed back to the
// round when the creature next runs an ATTACKOBJECT in that same round,
// re-aimed at that action's target. Only ordinary attacks are kept (type 1,
// m_bActionRetargettable): attacks of opportunity, parries, cleaves, and
// Whirlwind Attack are aimed at one particular creature and are dropped as
// before, and so are combat steps and equips. The kept attacks are moved, not
// copied, and anything that already fired is gone from the schedule, so a
// round never delivers more attacks than StartCombatRound scheduled. The
// attack counter (m_nCurrentAttack) is not reset by the wipe, so a later
// group keeps its iterative penalty, and the per-attack data ClearAllAttacks
// clears is filled in when an attack resolves, not at round start
// (InitializeNumberOfAttacks sets only counts).
//
// What is kept is dropped when a round starts (StartCombatRound,
// StartCombatRoundCast), when it ends (EndCombatRound), and with the round
// itself. An attack already due when it is handed back fires at once, or once
// the creature is in reach, exactly as an overdue attack does after a chase.
//
// Switches:
//   NWNX_RISENHOLM_KEEP_ROUND_ON_RETARGET (bool, default false)
//   NWNX_RISENHOLM_LOG_COMBAT_ROUND       (bool, default false) logs round
//     starts and ends, each kept and restored schedule, and each attack group
//     as it fires, with a millisecond clock, for measuring the gaps.

static bool GetKeepRoundOnRetarget()
{
    static const bool s_bOn = []() -> bool
    {
        bool b = Config::Get<bool>("KEEP_ROUND_ON_RETARGET", false);
        LOG_INFO("Keep the combat round on a change of target: %s", b ? "on" : "off");
        return b;
    }();

    return s_bOn;
}

static bool GetLogCombatRound()
{
    static const bool s_bOn = []() -> bool
    {
        bool b = Config::Get<bool>("LOG_COMBAT_ROUND", false);
        LOG_INFO("Combat round logging: %s", b ? "on" : "off");
        return b;
    }();

    return s_bOn;
}

static const bool s_bKeepRoundOnRetargetLogged = (GetKeepRoundOnRetarget(), GetLogCombatRound(), true);

static_assert(sizeof(CNWSCombatRoundAction) == 0x28, "CNWSCombatRoundAction layout changed");
static_assert(offsetof(CNWSCombatRoundAction, m_nActionType) == 0x10, "CNWSCombatRoundAction layout changed");
static_assert(offsetof(CNWSCombatRoundAction, m_oidTarget) == 0x14, "CNWSCombatRoundAction layout changed");
static_assert(offsetof(CNWSCombatRoundAction, m_bActionRetargettable) == 0x18, "CNWSCombatRoundAction layout changed");
static_assert(offsetof(CNWSCombatRound, m_bRoundStarted) == 0x2f04, "CNWSCombatRound layout changed");
static_assert(offsetof(CNWSCombatRound, m_pScheduledActions) == 0x2f70, "CNWSCombatRound layout changed");
static_assert(offsetof(CNWSObjectActionNode, m_bInterruptable) == 0x9c, "CNWSObjectActionNode layout changed");

static constexpr uint32_t ACTION_ATTACKOBJECT = 12;
static constexpr uint8_t COMBAT_ROUND_ACTION_ATTACK = 1;

struct KeptRoundAttack
{
    int32_t nActionTimer;
    uint16_t nAnimation;
    int32_t nAnimationTime;
    int32_t nNumAttacks;
    int32_t nRoundLength; // the round's length when this was kept
};

// Keyed by the round, which lives exactly as long as its creature.
static std::unordered_map<CNWSCombatRound*, std::vector<KeptRoundAttack>> s_KeptRoundAttacks;

static int64_t CombatRoundLogClock()
{
    return std::chrono::duration_cast<std::chrono::milliseconds>(
        std::chrono::steady_clock::now().time_since_epoch()).count();
}

// Ordinary attacks only. An attack of opportunity, parry riposte, cleave, or
// Whirlwind Attack queued since the wipe (m_bActionRetargettable 0) is an
// extra swing at one creature, not a new schedule: Thunderstrike's
// AddAttackOfOpportunity lands in the same instant as its ActionAttack, and
// counting it here threw the kept round away (player report, 2026-10-18).
static bool GetHasScheduledAttack(CNWSCombatRound *pRound)
{
    if (!pRound->m_pScheduledActions)
        return false;

    for (auto pos = pRound->m_pScheduledActions->GetHeadPos(); pos; pos = pos->pNext)
    {
        auto *pAction = static_cast<CNWSCombatRoundAction*>(pos->pObject);
        if (pAction && pAction->m_nActionType == COMBAT_ROUND_ACTION_ATTACK && pAction->m_bActionRetargettable)
            return true;
    }

    return false;
}

static void ForgetKeptRoundAttacks(CNWSCombatRound *pRound, const char *sWhy)
{
    auto it = s_KeptRoundAttacks.find(pRound);
    if (it == s_KeptRoundAttacks.end())
        return;

    if (GetLogCombatRound() && pRound->m_pBaseCreature)
        LOG_INFO("Combat round [%lld] %x: %zu kept attack group(s) dropped (%s)",
                 (long long)CombatRoundLogClock(), pRound->m_pBaseCreature->m_idSelf, it->second.size(), sWhy);

    s_KeptRoundAttacks.erase(it);
}

// Called just before the engine's ClearAction wipes the round.
static void KeepRoundAttacks(CNWSCreature *pCreature, CNWSObjectActionNode *pNode)
{
    auto *pRound = pCreature->m_pcCombatRound;

    if (!pNode || pNode->m_nActionId != ACTION_ATTACKOBJECT || !pNode->m_bInterruptable)
        return;

    if (!pRound || !pRound->m_bRoundStarted || pRound->m_bSpellCastRound || !pRound->m_pScheduledActions)
        return;

    std::vector<KeptRoundAttack> kept;

    for (auto pos = pRound->m_pScheduledActions->GetHeadPos(); pos; pos = pos->pNext)
    {
        auto *pAction = static_cast<CNWSCombatRoundAction*>(pos->pObject);

        if (pAction && pAction->m_nActionType == COMBAT_ROUND_ACTION_ATTACK && pAction->m_bActionRetargettable)
            kept.push_back({pAction->m_nActionTimer, pAction->m_nAnimation, pAction->m_nAnimationTime, pAction->m_nNumAttacks,
                            pRound->m_nRoundLength});
    }

    // One ClearAllActions can clear several ATTACKOBJECT nodes, and each one
    // wipes the round. Only the first finds anything; the rest must not
    // overwrite what it kept with nothing.
    if (kept.empty())
        return;

    if (GetLogCombatRound())
        LOG_INFO("Combat round [%lld] %x: kept %zu attack group(s) at round time %d of %d, first due at %d",
                 (long long)CombatRoundLogClock(), pCreature->m_idSelf, kept.size(),
                 pRound->m_nTimer, pRound->m_nRoundLength, kept.front().nActionTimer);

    s_KeptRoundAttacks[pRound] = std::move(kept);
}

// Called as an ATTACKOBJECT runs, before the engine looks at the round.
static void RestoreKeptRoundAttacks(CNWSCreature *pCreature, CNWSObjectActionNode *pNode)
{
    auto *pRound = pCreature->m_pcCombatRound;

    if (!pRound || s_KeptRoundAttacks.empty())
        return;

    auto it = s_KeptRoundAttacks.find(pRound);
    if (it == s_KeptRoundAttacks.end())
        return;

    if (!pRound->m_bRoundStarted || pRound->m_bSpellCastRound || !pRound->m_pScheduledActions)
    {
        s_KeptRoundAttacks.erase(it);
        return;
    }

    // The node's target is in m_pParameter[0]. An invalid one, or the creature
    // itself, makes the engine wipe the round again at once (ChangeAttackTarget
    // to OBJECT_INVALID), which would lose what is kept, so wait for a real one.
    const auto oidTarget = static_cast<ObjectID>(pNode->m_pParameter[0]);

    if (oidTarget == Constants::OBJECT_INVALID || oidTarget == pCreature->m_idSelf || !Utils::GetGameObject(oidTarget))
        return;

    // Something has scheduled ordinary attacks of its own since the wipe; leave it be.
    if (GetHasScheduledAttack(pRound))
    {
        s_KeptRoundAttacks.erase(it);
        return;
    }

    // An attack of opportunity, cleave, or Circle Kick added to a running round
    // shortens it to make room (DecrementRoundLength, 8193.37 decompile at
    // 0x74e700): the round's length drops by the extra attack's share and the
    // round's clock and every scheduled action's due time are scaled down by
    // the same factor. Kept attacks are out of the schedule then, so they miss
    // that scaling, and handed back at their old times the last of them fell
    // after the shortened round's end and was lost. Thunderstrike adds its AoO
    // between the wipe and the hand-back, and dropped one group in three
    // (dev, 2026-10-18: 2750 to 1834, the 2050 group never fired). So scale
    // them now as the engine would have.
    for (const auto &k : it->second)
    {
        auto *pAction = new CNWSCombatRoundAction();
        pAction->m_nActionTimer = (k.nRoundLength > 0 && pRound->m_nRoundLength != k.nRoundLength)
            ? (int32_t)((float)k.nActionTimer * ((float)pRound->m_nRoundLength / (float)k.nRoundLength))
            : k.nActionTimer;
        pAction->m_nAnimation = k.nAnimation;
        pAction->m_nAnimationTime = k.nAnimationTime;
        pAction->m_nNumAttacks = k.nNumAttacks;
        pAction->m_nActionType = COMBAT_ROUND_ACTION_ATTACK;
        pAction->m_oidTarget = oidTarget;
        pAction->m_bActionRetargettable = true;
        pRound->AddAction(pAction);
    }

    if (GetLogCombatRound())
        LOG_INFO("Combat round [%lld] %x: restored %zu attack group(s) against %x at round time %d of %d",
                 (long long)CombatRoundLogClock(), pCreature->m_idSelf, it->second.size(), oidTarget,
                 pRound->m_nTimer, pRound->m_nRoundLength);

    s_KeptRoundAttacks.erase(it);
}

// RISENHOLM MODIFICATION: a spell cast or item use in an attack round starts
// at once.
//
// AddCastSpellActions queues an action 16 (WAITFORENDOFROUND) ahead of the
// CASTSPELL, and AIActionWaitForEndOfRound holds while a round is running
// with no spell action in it. So a creature that casts mid-way through an
// attack round stands still until the round runs out, up to six seconds, and
// only then does AIActionCastSpell, finding no round, start its own spell
// round (StartCombatRoundCast: 6 s, or 3 s when Quickened or hasted, from
// the 8193.37 disassembly at 0x4be339). That spell round is also what makes
// the next spell wait, since the same wait holds through it.
//
// With NWNX_RISENHOLM_CAST_CUTS_ROUND, a player-controlled creature's wait
// (any creature's, with NWNX_RISENHOLM_CAST_CUTS_ROUND_NPCS too) ends an
// ATTACK round there and then, so the cast starts at once. A spell
// round still holds the wait as before: one spell per spell round, 6 s or 3 s.
// The round is ended with the engine's own EndCombatRound (pending equips,
// per-round AoO, Cleave, and Circle Kick counts, Epic Dodge, dodge target),
// with the OnEndCombatRound script slot blanked for the call: the module's
// creature end-round scripts call ClearAllActions, which would cancel the
// very cast the round is being ended for.
//
// Ending a round early must not hand out a fresh one. The wait runs BEFORE
// AIActionCastSpell checks spell uses, components, and line of sight, and
// the cast can be cancelled after it, so if nothing else were done a player
// could make the first attacks of a round, queue a spell, cancel it, and
// attack again in a new round. So when attacks were made in the round that
// is cut (m_nCurrentAttack > 0), the time at which it would have ended is
// kept, and the next ATTACK round that starts before then has its attacks
// pushed back to it. The creature attacks no sooner than if it had waited.
// When no attack was made yet, cutting gains nothing and nothing is kept.
//
// What the next SPELL round does with that time is the switch's value:
//   1  forgiven: the spell round is its normal length. Attacking for part of a
//      round and then casting gives the first attacks of a round on top of a
//      spell every spell round.
//   2  carried: the rest of the cut round is added to the spell round, so the
//      creature stands after its spell for the time it would otherwise have
//      stood before it. Nothing comes sooner than it did except the spell.
// 0 (default) leaves the engine alone.
//
// Item uses get the same since 2026-11-26. AddItemCastSpellActions queues the
// same wait ahead of the ITEMCASTSPELL (action 46) for every base item but a
// potion, and AIActionItemCastSpell starts a spell round of its own when it
// finds none: StartCombatRoundCast, 6 s, or FAST_SPELLCAST_ROUND for a potion
// (8193.37 disassembly at 0x49a3f4 and 0x49ab27). So an item use waited out
// an attack round, and its own round held the next wait, as a spell's does.
// This comment and the README said until then that an item use "starts no
// spell round", which was wrong. A potion queues a plain one-second
// AIActionWait instead (action 30), and is not touched here.

static int GetCastCutsRound()
{
    static const int s_nMode = []() -> int
    {
        int n = Config::Get<int>("CAST_CUTS_ROUND", 0);
        if (n < 0 || n > 2)
            n = 0;
        LOG_INFO("A spell cast in an attack round starts at once: %s",
                 n == 0 ? "off" : n == 1 ? "on, rest of the round forgiven" : "on, rest of the round carried into the spell round");
        return n;
    }();

    return s_nMode;
}

static const bool s_bCastCutsRoundLogged = (GetCastCutsRound(), true);

static constexpr uint32_t ACTION_CASTSPELL = 15;
static constexpr uint32_t ACTION_ITEMCASTSPELL = 46;
static constexpr int32_t SCRIPT_SLOT_END_COMBAT_ROUND = 6;

static_assert(offsetof(CNWSCreature, m_sScripts) + SCRIPT_SLOT_END_COMBAT_ROUND * sizeof(CExoString) == 0x398,
              "CNWSCreature::m_sScripts layout changed");
static_assert(offsetof(CNWSCombatRound, m_nCurrentAttack) == 0x2f2c, "CNWSCombatRound layout changed");

// When each cut round would have ended, on CombatRoundLogClock, by round.
static std::unordered_map<CNWSCombatRound*, int64_t> s_CutRoundEnds;

// How much of a cut round is still to run, taken once, or 0.
static int32_t TakeCutRoundRemainder(CNWSCombatRound *pRound)
{
    auto it = s_CutRoundEnds.find(pRound);
    if (it == s_CutRoundEnds.end())
        return 0;

    const int64_t nLeft = it->second - CombatRoundLogClock();
    s_CutRoundEnds.erase(it);
    return nLeft > 0 ? (int32_t)nLeft : 0;
}

// Called as an attack round starts (StartCombatRound, after the engine).
static void DelayAttackRoundForCutRound(CNWSCombatRound *pRound)
{
    const int32_t nDelay = TakeCutRoundRemainder(pRound);
    if (nDelay <= 0 || !pRound->m_pScheduledActions)
        return;

    for (auto pos = pRound->m_pScheduledActions->GetHeadPos(); pos; pos = pos->pNext)
    {
        if (auto *pAction = static_cast<CNWSCombatRoundAction*>(pos->pObject))
            pAction->m_nActionTimer += nDelay;
    }

    pRound->m_nRoundLength += nDelay;

    if (GetLogCombatRound() && pRound->m_pBaseCreature)
        LOG_INFO("Combat round [%lld] %x: attack round held back %d ms for the round a spell cut short",
                 (long long)CombatRoundLogClock(), pRound->m_pBaseCreature->m_idSelf, nDelay);
}

// NWNX_RISENHOLM_CAST_CUTS_ROUND_NPCS (bool, default false) gives NPCs the same.
static bool GetCastCutsRoundNPCs()
{
    static const bool s_bOn = []() -> bool
    {
        bool b = Config::Get<bool>("CAST_CUTS_ROUND_NPCS", false);
        LOG_INFO("NPCs too: %s", b ? "on" : "off");
        return b;
    }();

    return s_bOn;
}

static const bool s_bCastCutsRoundNPCsLogged = (GetCastCutsRoundNPCs(), true);

static bool GetCastCutsRoundFor(CNWSCreature *pCreature)
{
    return pCreature->m_bPlayerCharacter || pCreature->GetIsPossessedFamiliar() || GetCastCutsRoundNPCs();
}

static Hooks::Hook s_CastCutsRoundWaitHook = Hooks::HookFunction(&CNWSCreature::AIActionWaitForEndOfRound,
    +[](CNWSCreature *pCreature, CNWSObjectActionNode *pNode) -> uint32_t
    {
        auto *pRound = pCreature->m_pcCombatRound;

        if (!GetCastCutsRound() || !pRound || !pRound->m_bRoundStarted || pRound->m_bSpellCastRound ||
            !GetCastCutsRoundFor(pCreature) || pCreature->GetDead() || pCreature->GetIsPCDying())
        {
            return s_CastCutsRoundWaitHook->CallOriginal<uint32_t>(pCreature, pNode);
        }

        // Only a wait that a spell or an item use is queued behind. RunActions
        // takes the node it is running out of the queue for the call (seen in
        // the queue as logged from here), so the action after it is the
        // queue's head.
        auto *pNext = pCreature->m_lQueuedActions.GetHead();

        if (!pNext || (pNext->m_nActionId != ACTION_CASTSPELL && pNext->m_nActionId != ACTION_ITEMCASTSPELL))
            return s_CastCutsRoundWaitHook->CallOriginal<uint32_t>(pCreature, pNode);

        const bool bItemUse = pNext->m_nActionId == ACTION_ITEMCASTSPELL;

        // Let a swing already under way finish first: the round is paused by
        // the creature itself for the length of its attack animation.
        if (pRound->m_bRoundPaused && pRound->m_oidRoundPausedBy == pCreature->m_idSelf && pRound->m_nPauseTimer > 0)
            return s_CastCutsRoundWaitHook->CallOriginal<uint32_t>(pCreature, pNode);

        int32_t nLeft = pRound->m_nRoundLength - pRound->m_nTimer;
        if (pRound->m_bRoundPaused)
            nLeft += pRound->m_nPauseTimer;
        if (nLeft < 0)
            nLeft = 0;

        const bool bAttacked = pRound->m_nCurrentAttack > 0;

        CExoString sEndRoundScript(std::move(pCreature->m_sScripts[SCRIPT_SLOT_END_COMBAT_ROUND]));
        pRound->EndCombatRound();
        pCreature->m_sScripts[SCRIPT_SLOT_END_COMBAT_ROUND] = std::move(sEndRoundScript);

        if (bAttacked && nLeft > 0)
            s_CutRoundEnds[pRound] = CombatRoundLogClock() + nLeft;

        if (GetLogCombatRound())
            LOG_INFO("Combat round [%lld] %x: attack round cut for %s with %d ms left, %s",
                     (long long)CombatRoundLogClock(), pCreature->m_idSelf,
                     bItemUse ? "an item use" : "a spell", nLeft,
                     bAttacked ? "attacks made, so the rest is owed" : "no attacks made, nothing owed");

        return s_CastCutsRoundWaitHook->CallOriginal<uint32_t>(pCreature, pNode);
    }, Hooks::Order::Early);

// Before a call of a cast action: whether a cut round is owed something by
// the spell round this call may start.
static bool GetWatchCutRound(CNWSCombatRound *pRound)
{
    return GetCastCutsRound() && pRound && !pRound->m_bRoundStarted &&
           !s_CutRoundEnds.empty() && s_CutRoundEnds.count(pRound);
}

// After it: if the call started its spell round, settle what the cut round
// left owing. pRound is the creature's own and outlives the call.
static void SettleCutRound(CNWSCreature *pCreature, CNWSCombatRound *pRound, bool bWatch)
{
    if (!bWatch || !pRound->m_bRoundStarted || !pRound->m_bSpellCastRound)
        return;

    const int32_t nLeft = TakeCutRoundRemainder(pRound);

    if (GetCastCutsRound() == 2 && nLeft > 0)
        pRound->m_nRoundLength += nLeft;

    if (GetLogCombatRound())
        LOG_INFO("Combat round [%lld] %x: spell round started, %d ms of the cut round %s",
                 (long long)CombatRoundLogClock(), pCreature->m_idSelf, nLeft,
                 GetCastCutsRound() == 2 ? "added to it" : "forgiven");
}

static Hooks::Hook s_CastCutsRoundCastHook = Hooks::HookFunction(&CNWSCreature::AIActionCastSpell,
    +[](CNWSCreature *pCreature, CNWSObjectActionNode *pNode) -> uint32_t
    {
        auto *pRound = pCreature->m_pcCombatRound;
        const bool bWatch = GetWatchCutRound(pRound);

        auto retVal = s_CastCutsRoundCastHook->CallOriginal<uint32_t>(pCreature, pNode);

        SettleCutRound(pCreature, pRound, bWatch);
        return retVal;
    }, Hooks::Order::Early);

// ---------------------------------------------------------------------------
// Quickened item uses
// ---------------------------------------------------------------------------
//
// RISENHOLM MODIFICATION: an item use the module marks is paced as a
// Quickened spell is, two to a six-second round. First wanted for scrolls and
// the Lorekeeper's Scroll of Secrets in the hands of a character with Scribe
// Scroll (2026-11-26); which uses are marked is the module's business.
//
// CNWSCreature::AIActionItemCastSpell (0x499f60, 8193.37) times a use by its
// item's BASE item alone, read from the disassembly:
//   potion (49, 104)   cast at 750 ms, action 1500 ms, round FAST_SPELLCAST_ROUND (3 s)
//   scroll (75, 54)    cast at 2500 ms (a read, animation 0x47, to 1999 ms,
//                      then the cast gesture), action 2500 + CastTime, round 6 s
//   anything else      cast at 500 ms, action 500 + CastTime, round 6 s
// Haste is never read, and items take no Quicken. The round, started when the
// call finds none (StartCombatRoundCast), is what paces uses: the wait queued
// ahead of the next one holds through it. The round's length is cut by the
// action (DecrementRoundLength) and its timer paused for the action
// (SetPauseTimer), so a round outlasting its action takes exactly its length.
// A Quickened spell, for comparison: cast at 1000 ms (conjure 500, cast 500),
// action 1000 + CastTime, round 3 s.
//
// A marked use gets the 3 s round, and a scroll gets a 1000 ms read, so that
// a scroll's action is exactly a Quickened spell's. (A wand's or the Scroll of
// Secrets' is already shorter.) The read is cut by starting the action's clock
// QUICK_SCROLL_READ_CUT early: the engine keeps its start time in the node's
// parameters 7 and 8 (world day and time) and sets them only on a call that
// finds both 0, and every point in the use (read to gesture, cast, end) is
// measured from it, so all of them come that much sooner and nothing else in
// the use changes. The round must then be started on the engine's own numbers,
// as it cuts and pauses it by the uncut action: it is started at the fast
// length plus the cut, and the pause shortened by the cut after the call,
// which leaves both the round and its pause what a Quickened spell's would be.
// An action longer than its round (a 3 s CastTime) overruns it as a Quickened
// spell's does, through the engine's own overlap.
//
// The mark is the item's local int QUICKENED_USE, set or deleted by the
// module's NWNX_ON_USE_ITEM_BEFORE handler for every use: the client's,
// ActionUseItemOnObject's and AtLocation's, and a talent's
// (AddUseTalentOnObjectActions and AtLocation call CNWSCreature::UseItem too).
// It is read on the action's first call and left in place: several uses
// queued at once are all marked as they are queued, before the first starts,
// and each must find it. Deleting it on reading was tried first, on dev
// (2026-11-26): four scrolls queued together read the first quickened and the
// other three at the stock pace. The next use of the item sets or clears it
// afresh anyway.
//
// Only a first call that starts a round changes the round; one that finds a
// round running (an attack round left uncut, for a creature without
// NWNX_RISENHOLM_CAST_CUTS_ROUND) runs inside it, as the engine does then.
//
// A marked grenade keeps the wait AddItemCastSpellActions queues ahead of it,
// which the grenade swap otherwise turns into a quarter second (its hook, by
// AddItemCastSpellActions): that wait is what holds the next use back through
// this round. s_sQuickenedUse is defined at the top of the file.

static constexpr int32_t QUICK_SCROLL_READ_CUT = 1500;
static constexpr uint32_t BASE_ITEM_SCROLL_DELETED = 54;
static constexpr uint32_t BASE_ITEM_SPELLSCROLL = 75;

static_assert(offsetof(CNWSObjectActionNode, m_pParameter) == 0x38, "CNWSObjectActionNode layout changed");
static_assert(offsetof(CNWSCombatRound, m_nPauseTimer) == 0x2f24, "CNWSCombatRound layout changed");

// Set for the length of a first call that should start a quickened round, for
// the StartCombatRoundCast hook below.
static CNWSCombatRound *s_pQuickItemRound = nullptr;
static int32_t s_nQuickItemReadCut = 0;
static bool s_bQuickItemRoundStarted = false;

static int32_t GetFastSpellcastRound()
{
    return Globals::Rules()->GetRulesetIntEntry(CRULES_HASHEDSTR("FAST_SPELLCAST_ROUND"), 3000);
}

static Hooks::Hook s_ItemCastRoundHook = Hooks::HookFunction(&CNWSCreature::AIActionItemCastSpell,
    +[](CNWSCreature *pCreature, CNWSObjectActionNode *pNode) -> uint32_t
    {
        auto *pRound = pCreature->m_pcCombatRound;
        const bool bWatch = GetWatchCutRound(pRound);
        bool bQuick = false;
        int32_t nReadCut = 0;

        if (pRound && !pNode->m_pParameter[7] && !pNode->m_pParameter[8])
        {
            auto *pItem = Utils::AsNWSItem(Utils::GetGameObject((ObjectID)(uintptr_t)pNode->m_pParameter[0]));

            if (pItem && pItem->m_ScriptVars.GetInt(s_sQuickenedUse))
            {
                bQuick = true;

                if (pItem->m_nBaseItem == BASE_ITEM_SPELLSCROLL || pItem->m_nBaseItem == BASE_ITEM_SCROLL_DELETED)
                {
                    // The same timer the engine reads, as it reads it.
                    auto *pTimer = Globals::AppManager()->m_pServerExoApp->GetActiveTimer(pCreature->m_idSelf);
                    uint32_t nDay = 0, nTime = 0, nStartDay = 0, nStartTime = 0;

                    if (pTimer)
                    {
                        pTimer->GetWorldTime(&nDay, &nTime);

                        // Fails only in the module's first moments, before
                        // there is that much time to go back.
                        if (pTimer->SubtractWorldTimes(nDay, nTime, 0, QUICK_SCROLL_READ_CUT, &nStartDay, &nStartTime) == 0 &&
                            (nStartDay || nStartTime))
                        {
                            pNode->m_pParameter[7] = (intptr_t)nStartDay;
                            pNode->m_pParameter[8] = (intptr_t)nStartTime;
                            nReadCut = QUICK_SCROLL_READ_CUT;
                        }
                    }
                }

                if (!pRound->m_bRoundStarted)
                {
                    s_pQuickItemRound = pRound;
                    s_nQuickItemReadCut = nReadCut;
                    s_bQuickItemRoundStarted = false;
                }
            }
        }

        auto retVal = s_ItemCastRoundHook->CallOriginal<uint32_t>(pCreature, pNode);

        if (bQuick)
        {
            const bool bStarted = s_pQuickItemRound == pRound && s_bQuickItemRoundStarted;
            s_pQuickItemRound = nullptr;

            // The engine paused the round for the uncut action; take the cut
            // off. StartCombatRoundCast zeroed the pause, so this call's
            // SetPauseTimer is all it holds.
            if (bStarted && nReadCut > 0 && pRound->m_bRoundPaused && pRound->m_oidRoundPausedBy == pCreature->m_idSelf)
                pRound->m_nPauseTimer = std::max(0, pRound->m_nPauseTimer - nReadCut);

            if (GetLogCombatRound())
                LOG_INFO("Combat round [%lld] %x: quickened item use, read cut %d ms, %s (length left %d, paused %d)",
                         (long long)CombatRoundLogClock(), pCreature->m_idSelf, nReadCut,
                         bStarted ? "round started" : "no round started",
                         pRound->m_nRoundLength - pRound->m_nTimer, pRound->m_nPauseTimer);
        }

        SettleCutRound(pCreature, pRound, bWatch);
        return retVal;
    }, Hooks::Order::VeryEarly);

static Hooks::Hook s_KeepRoundClearActionHook = Hooks::HookFunction(Functions::_ZN12CNWSCreature11ClearActionEP20CNWSObjectActionNodei,
    (void*)+[](CNWSCreature *pCreature, CNWSObjectActionNode *pNode, BOOL bIsTopmostAction) -> BOOL
    {
        if (GetKeepRoundOnRetarget())
            KeepRoundAttacks(pCreature, pNode);

        return s_KeepRoundClearActionHook->CallOriginal<BOOL>(pCreature, pNode, bIsTopmostAction);
    }, Hooks::Order::Early);

// A json a script built can make the engine abort the whole server.
// JsonString converts a script string from the game's codepage to UTF-8
// (Encoding::ToUTF8), but JsonObjectSet takes its key as the raw bytes, and
// JsonDump and SqlBindJson serialise with nlohmann's strict error handler. A
// key holding a colour code or an accented letter throws type_error 316
// ("invalid UTF-8 byte at index N"), nothing in the engine catches it, and
// std::terminate aborts the process. Production went down this way on
// 2026-12-11, a Spice Rack save keying its summary by "Placeable: " and a
// chest's name, from JsonDump (ExecuteCommandJsonShared+0xc0b); dev did on
// 2026-12-02, from SqlBindJson. The module no longer builds those keys, but
// nothing stops another script doing it.
//
// CNWSVirtualMachineCommands::ExecuteCommand is where CVirtualMachine::
// ExecuteCode runs every engine command. It ends in a jump through a table to
// the command's handler (8193.37, 0x698730), so the handler returns, and
// throws, into this hook. An exception from nlohmann (its what() starts with
// "[json.exception.") is logged with the script, the command, and OBJECT_SELF,
// and the command returns a VM error, which ends that script the way any VM
// error does (seen on dev 2026-12-11: an ExecuteScriptChunk that threw ended
// and the script that ran it carried on). Anything else is thrown on, so a failure
// no one has seen still stops the server as it always did.
//
// The address comes from the exported symbol, as ExecuteCommand is virtual
// and not in Functions.hpp. Its prologue opens with a six-byte compare, which
// the hook engine relocates whole (it refused CServerAIMaster::AddObject,
// whose first five bytes are a compare and a short jump).
//
// On unless NWNX_RISENHOLM_SAFE_JSON_COMMANDS=n.
static bool GetSafeJsonCommands()
{
    static const bool s_bOn = []() -> bool
    {
        bool b = Config::Get<bool>("SAFE_JSON_COMMANDS", true);
        LOG_INFO("End the script, not the server, on a json exception in an engine command: %s", b ? "on" : "off");
        return b;
    }();

    return s_bOn;
}

// A VM error code; the engine shows error -N as dialog.tlk strref N, and 642
// is "ERROR: INVALID COMMAND". Not -639, the code a command returns
// when it cannot pop its arguments: that reads as STACK UNDERFLOW, which the
// module has engine bugs of its own under (PW_ spellbook wrappers).
static constexpr int32_t VM_ERROR_COMMAND_FAILED = -642;

static Hooks::Hook s_SafeJsonCommandHook = []() -> Hooks::Hook
{
    if (!GetSafeJsonCommands())
        return nullptr;

    void *pTarget = dlsym(RTLD_DEFAULT, "_ZN26CNWSVirtualMachineCommands14ExecuteCommandEii");

    if (!pTarget)
    {
        LOG_ERROR("CNWSVirtualMachineCommands::ExecuteCommand not found; json exceptions still abort the server");
        return nullptr;
    }

    return Hooks::HookFunction(pTarget,
        (void*)+[](CNWSVirtualMachineCommands *pThis, int32_t nCommandId, int32_t nParameters) -> int32_t
        {
            try
            {
                return s_SafeJsonCommandHook->CallOriginal<int32_t>(pThis, nCommandId, nParameters);
            }
            catch (const std::exception &e)
            {
                if (std::strncmp(e.what(), "[json.exception.", 16) != 0)
                    throw;

                ObjectID oidSelf = Constants::OBJECT_INVALID;
                auto *pVM = Globals::VirtualMachine();

                if (pVM && pVM->m_nRecursionLevel >= 0)
                    oidSelf = pVM->m_oidObjectRunScript[pVM->m_nRecursionLevel];

                LOG_ERROR("Script '%s' (OBJECT_SELF %x): engine command %d threw %s. The script ends here; the server carries on.",
                    Utils::GetCurrentScript().c_str(), oidSelf, nCommandId, e.what());

                return VM_ERROR_COMMAND_FAILED;
            }
        }, Hooks::Order::Earliest);
}();

// The engine's ClearHostileActionsVersus can loop forever, and was the
// ThreadWatchdog kills production had every few days from September: one,
// caught live with perf on 2026-11-15, had every sample in it, called from a
// boss's Contingency (invisibility) through NWNX_Creature_DoPerceptionUpdateOnCreature.
//
// It runs when a creature stops perceiving another. From the 8193.37
// disassembly (0x46e4c0): it counts the action groups ONCE, then walks them,
// and on a group whose action (GetActionByGroupId) is an ATTACKOBJECT (12),
// CASTSPELL (15), or 46 aimed at the creature it calls RemoveGroup and starts
// the walk again at group 1, never 0. RemoveGroup frees a node only if
// ClearAction returns 1, and ClearAction refuses any node whose
// m_bInterruptable is 0, which AIActionCastSpell sets once the conjure time
// has run and the spell is released (not as conjuring starts: a cast was
// still clearable through its whole conjure on dev). So a released cast with
// a group AHEAD of it (a cast added to the front, as many of the module's
// instant casts are) is found, kept, and found again, forever. In the first
// group it is harmless, as the walk never looks there twice, which is why
// this is rare.
//
// Reproduced on dev 2026-11-15 (a cheat Cure Light Wounds at a target, an
// instant cast added to the front 1.6 s in, the target made invisible, and
// a perception update): with this off the server hung at 100% CPU; with it
// on the node was skipped and the server carried on.
//
// The walk is left as it is. For the call, each such node outside the first
// group has its action id swapped for one GetActionByGroupId does not accept
// (GetAcceptableAction is false for anything from 0x3c up), and back
// afterwards. The walk would never have freed one, and now never matches one.
// The first group's are left alone, as the engine already copes with them,
// unless its group id comes round again later in the queue: GetActionByGroupId
// looks only in the first run of a group, so that later run would find the
// same node every time.
//
// On unless NWNX_RISENHOLM_SAFE_CLEAR_HOSTILE=n.
static constexpr uint32_t HIDDEN_HOSTILE_ACTION_ID = 0xffffff;

static bool GetSafeClearHostile()
{
    static const bool s_bOn = []() -> bool
    {
        bool b = Config::Get<bool>("SAFE_CLEAR_HOSTILE", true);
        LOG_INFO("Skip uncleanable actions in ClearHostileActionsVersus: %s", b ? "on" : "off");
        return b;
    }();

    return s_bOn;
}

static const bool s_bSafeClearHostileLogged = (GetSafeClearHostile(), true);

static ObjectID HostileActionTarget(const CNWSObjectActionNode *pNode)
{
    switch (pNode->m_nActionId)
    {
        case 12: return (ObjectID)pNode->m_pParameter[0];
        case 15: return (ObjectID)pNode->m_pParameter[5];
        case 46: return (ObjectID)pNode->m_pParameter[3];
        default: return Constants::OBJECT_INVALID;
    }
}

static_assert(offsetof(CNWSObjectActionNode, m_pParameter) == 0x38, "CNWSObjectActionNode layout changed");
static_assert(offsetof(CNWSObjectActionNode, m_nGroupActionId) == 0x98, "CNWSObjectActionNode layout changed");

// Below, with "a cast stops when its target hides".
static void RetargetCastsToDecoy(CNWSCreature *pCreature, CNWSCreature *pTarget);

static Hooks::Hook s_ClearHostileActionsHook = Hooks::HookFunction(&CNWSCreature::ClearHostileActionsVersus,
    +[](CNWSCreature *pCreature, CNWSCreature *pTarget) -> void
    {
        // A hostile cast at a creature with a decoy goes to the decoy before
        // the walk below can find it aimed at the creature.
        if (pTarget)
            RetargetCastsToDecoy(pCreature, pTarget);

        auto *pList = pCreature->m_lQueuedActions.m_pcExoLinkedListInternal;

        if (!GetSafeClearHostile() || !pTarget || !pList || !pList->pHead || !pList->pHead->pObject)
            return s_ClearHostileActionsHook->CallOriginal<void>(pCreature, pTarget);

        const uint16_t nHeadGroup = static_cast<CNWSObjectActionNode*>(pList->pHead->pObject)->m_nGroupActionId;

        // Does the first group's id come round again after its first run?
        bool bHeadGroupRecurs = false;
        bool bInHeadRun = true;
        for (auto pos = pList->pHead; pos; pos = pos->pNext)
        {
            auto *pNode = static_cast<CNWSObjectActionNode*>(pos->pObject);
            if (!pNode)
                continue;
            if (pNode->m_nGroupActionId != nHeadGroup)
                bInHeadRun = false;
            else if (!bInHeadRun)
                bHeadGroupRecurs = true;
        }

        std::vector<std::pair<CNWSObjectActionNode*, uint32_t>> hidden;
        bInHeadRun = true;
        int32_t nGroupIndex = 0;
        uint16_t nLastGroup = nHeadGroup;

        for (auto pos = pList->pHead; pos; pos = pos->pNext)
        {
            auto *pNode = static_cast<CNWSObjectActionNode*>(pos->pObject);
            if (!pNode)
                continue;

            if (pNode->m_nGroupActionId != nLastGroup)
            {
                nGroupIndex++;
                nLastGroup = pNode->m_nGroupActionId;
            }
            if (pNode->m_nGroupActionId != nHeadGroup)
                bInHeadRun = false;

            if (pNode->m_bInterruptable || HostileActionTarget(pNode) != pTarget->m_idSelf)
                continue;
            if (bInHeadRun && !bHeadGroupRecurs)
                continue;

            hidden.emplace_back(pNode, pNode->m_nActionId);

            // Rare, and the log is the only way to learn what put a group
            // ahead of a conjuring cast.
            std::string sQueue;
            for (auto q = pList->pHead; q; q = q->pNext)
            {
                if (auto *pQ = static_cast<CNWSObjectActionNode*>(q->pObject))
                {
                    char sEntry[48];
                    std::snprintf(sEntry, sizeof(sEntry), "%s%u/g%u%s", sQueue.empty() ? "" : " ",
                                  pQ->m_nActionId, pQ->m_nGroupActionId, pQ->m_bInterruptable ? "" : "!");
                    sQueue += sEntry;
                }
            }
            LOG_WARNING("ClearHostileActionsVersus: %s (%x) has an action it cannot clear against %s (%x) "
                        "in group %d (action %u, spell %d); the engine would loop on it forever, so it is skipped. "
                        "Queue (action/group, ! = cannot clear): %s",
                        pCreature->m_pStats ? pCreature->m_pStats->GetFullName().CStr() : "?", pCreature->m_idSelf,
                        pTarget->m_pStats ? pTarget->m_pStats->GetFullName().CStr() : "?", pTarget->m_idSelf,
                        nGroupIndex, pNode->m_nActionId,
                        pNode->m_nActionId == 15 ? (int32_t)pNode->m_pParameter[0] : -1, sQueue.c_str());
        }

        for (auto &h : hidden)
            h.first->m_nActionId = HIDDEN_HOSTILE_ACTION_ID;

        s_ClearHostileActionsHook->CallOriginal<void>(pCreature, pTarget);

        if (hidden.empty())
            return;

        // The walk cannot free a node it never matched, but it signals spell
        // events, whose scripts could, so put back only what is still queued.
        for (auto pos = pCreature->m_lQueuedActions.m_pcExoLinkedListInternal->pHead; pos; pos = pos->pNext)
        {
            auto *pNode = static_cast<CNWSObjectActionNode*>(pos->pObject);
            if (!pNode || pNode->m_nActionId != HIDDEN_HOSTILE_ACTION_ID)
                continue;

            for (auto &h : hidden)
            {
                if (h.first == pNode)
                {
                    pNode->m_nActionId = h.second;
                    break;
                }
            }
        }
    }, Hooks::Order::Early);

// RISENHOLM MODIFICATION: a cast stops when its target hides from its caster,
// until the spell is let go, or goes to the target's decoy.
//
// The engine drops a cast aimed at a creature that turns invisible to its
// caster, or that its caster fails to spot as it hides in plain sight
// (ClearHostileActionsVersus, above, from DoPerceptionUpdateOnCreature), but
// only while the conjure runs. The clear goes through ClearAction, which
// refuses the node once AIActionCastSpell has set m_bInterruptable to 0 at the
// end of the conjure (8193.37, 0x5bd8e0), and the spell is let go
// (SpellCastAndImpact) 500 ms after that. Measured on dev 2026-11-26 with a
// cheat Magic Missile (1,500 ms conjure) at a commoner made invisible, or
// hidden with Hide in Plain Sight: 0.6 s in, the cast was dropped; 1.7 s in,
// the missiles landed. A Shadow Step goes off 500 ms after it is pressed, so
// one pressed in answer to a spell's telegraph often fell in that half second.
//
// So each frame of a cast at another creature, until the spell is let go
// (m_bLastSpellCast, which the cast clears on its first frame and
// SpellCastAndImpact sets), asks whether the caster still sees its target: the
// node for it in the caster's VisibleList, m_bSeen. A target the caster has
// seen during the cast that is now unseen AND hidden -- in stealth mode,
// invisible to the caster (GetInvisible, which knows See Invisibility and the
// rest), or the caster blind, the three the perception update counts as
// hidden -- stops the cast there, as the engine's own line of sight failure
// stops one: feedback 21 ("cast lost target"), the spell taken out of the
// round. The slot is kept if the conjure had not run, and spent if it had,
// as with the engine's failures after that point.
//
// A target that only walked out of the caster's perception range, or behind
// a wall, is left alone, as before (the engine checks line of sight once, as
// the conjure ends): spells reach 40 m and most creatures perceive 20 m, so
// counting those would let anyone cancel a spell by running from it. Nor is a
// cast begun at a creature the caster did not see (one it only heard, or a
// script's cast) stopped, until the caster has seen it and lost it.
//
// A decoy: a hostile spell (spells.2da HostileSetting) at a creature carrying
// a CAST_DECOY local object that is a living creature in the caster's area
// goes to the decoy instead of stopping, both here and in the engine's own
// clear, which the hook above hands to RetargetCastsToDecoy first so that its
// walk no longer finds them. The caster then runs pw_cast_decoy at the top of
// the next frame, with CAST_DECOY_FROM and CAST_DECOY_TARGET locals naming the
// old target and the decoy, for the module to move what it had tied to the
// old target (the spell's telegraph follows it). Shadow Clone sets CAST_DECOY
// to the clone. A friendly spell is never given to a decoy; it stops.
//
// Item casts (AIActionItemCastSpell) and instant casts are left alone. On
// unless NWNX_RISENHOLM_CAST_LOSES_SIGHT=n.
static bool GetCastLosesSight()
{
    static const bool s_bOn = []() -> bool
    {
        bool b = Config::Get<bool>("CAST_LOSES_SIGHT", true);
        LOG_INFO("A cast stops when its target hides, until the spell is let go: %s", b ? "on" : "off");
        return b;
    }();

    return s_bOn;
}

static const bool s_bCastLosesSightLogged = (GetCastLosesSight(), true);

static_assert(offsetof(CNWSObject, m_bLastSpellCast) == 0x21c, "CNWSObject layout changed");
static_assert(offsetof(CNWSCreature, m_nStealthMode) == 0x6e5, "CNWSCreature layout changed");
static_assert(offsetof(CNWSCreature, m_bLastSpellUnReadied) == 0x814, "CNWSCreature layout changed");
static_assert(offsetof(CNWSObjectActionNode, m_bInterruptable) == 0x9c, "CNWSObjectActionNode layout changed");

// A cast's parameters, as AIActionCastSpell reads them: the spell, its target,
// the target's position (three floats, each in the low half of its slot), and
// the flags, in which 0x40000000 is an instant cast.
static constexpr int32_t CAST_PARAM_SPELL = 0;
static constexpr int32_t CAST_PARAM_TARGET = 5;
static constexpr int32_t CAST_PARAM_TARGET_X = 6;
static constexpr int32_t CAST_PARAM_FLAGS = 9;
static constexpr uint32_t CAST_FLAG_INSTANT = 0x40000000;

static constexpr uint16_t FEEDBACK_CAST_LOST_TARGET = 21;
// The animation the engine's own cast failures set.
static constexpr int32_t CAST_STOPPED_ANIMATION = 1;

struct CastSight
{
    CNWSObjectActionNode *pNode;    // compared only: it may be gone
    ObjectID oidTarget;
    bool bSeen;                     // the caster has seen the target during the cast
};

// By caster. An entry goes when its cast ends, fails, or is cleared.
static std::unordered_map<ObjectID, CastSight> s_CastSight;

static CExoString s_sCastDecoy = "CAST_DECOY";
static CExoString s_sCastDecoyFrom = "CAST_DECOY_FROM";
static CExoString s_sCastDecoyTarget = "CAST_DECOY_TARGET";

// A copy: GetFullName returns a temporary.
static std::string CastName(CNWSCreature *pCreature)
{
    return pCreature && pCreature->m_pStats ? std::string(pCreature->m_pStats->GetFullName().CStr()) : "?";
}

static bool GetCastSeesTarget(CNWSCreature *pCaster, ObjectID oidTarget)
{
    auto *pVisible = pCaster->GetVisibleListElement(oidTarget);
    return pVisible && pVisible->m_bSeen;
}

static bool GetCastTargetHidden(CNWSCreature *pCaster, CNWSCreature *pTarget)
{
    return pTarget->m_nStealthMode || pCaster->GetBlind() || pTarget->GetInvisible(pCaster);
}

static bool GetCastSpellHostile(const CNWSObjectActionNode *pNode)
{
    auto *pSpell = Globals::Rules()->m_pSpellArray->GetSpell((int32_t)pNode->m_pParameter[CAST_PARAM_SPELL]);
    return pSpell && pSpell->m_bHostile;
}

// The living creature in the caster's area that a cast at pTarget goes to
// instead, or null.
static CNWSCreature *GetCastDecoy(CNWSCreature *pCaster, CNWSCreature *pTarget)
{
    const ObjectID oidDecoy = pTarget->m_ScriptVars.GetObject(s_sCastDecoy);

    if (oidDecoy == Constants::OBJECT_INVALID || oidDecoy == pCaster->m_idSelf || oidDecoy == pTarget->m_idSelf)
        return nullptr;

    auto *pDecoy = Utils::AsNWSCreature(Utils::GetGameObject(oidDecoy));

    if (!pDecoy || pDecoy->m_oidArea != pCaster->m_oidArea || pDecoy->GetDead())
        return nullptr;

    return pDecoy;
}

// Points the cast in pNode at pDecoy, and has the module told next frame.
// The creature's own copies of the target are moved only where they still
// name the old one; the next cast's first frame sets them afresh anyway.
static void RetargetCast(CNWSCreature *pCaster, CNWSObjectActionNode *pNode, ObjectID oidFrom, CNWSCreature *pDecoy)
{
    const ObjectID oidCaster = pCaster->m_idSelf;
    const ObjectID oidDecoy = pDecoy->m_idSelf;
    const Vector vDecoy = pDecoy->m_vPosition;

    pNode->m_pParameter[CAST_PARAM_TARGET] = (intptr_t)oidDecoy;
    *reinterpret_cast<float*>(&pNode->m_pParameter[CAST_PARAM_TARGET_X])     = vDecoy.x;
    *reinterpret_cast<float*>(&pNode->m_pParameter[CAST_PARAM_TARGET_X + 1]) = vDecoy.y;
    *reinterpret_cast<float*>(&pNode->m_pParameter[CAST_PARAM_TARGET_X + 2]) = vDecoy.z;

    if (pCaster->m_oidLastSpellTarget == oidFrom)
    {
        pCaster->m_oidLastSpellTarget = oidDecoy;
        pCaster->m_vLastSpellTarget = vDecoy;
    }
    if (pCaster->m_oidSpellTarget == oidFrom)
        pCaster->m_oidSpellTarget = oidDecoy;
    if (pCaster->m_oidAttemptedSpellTarget == oidFrom)
        pCaster->m_oidAttemptedSpellTarget = oidDecoy;

    pCaster->m_ScriptVars.SetObject(s_sCastDecoyFrom, oidFrom);
    pCaster->m_ScriptVars.SetObject(s_sCastDecoyTarget, oidDecoy);

    auto *pFrom = Utils::AsNWSCreature(Utils::GetGameObject(oidFrom));
    LOG_INFO("Cast lost sight: %s (%x) lost sight of %s (%x) casting spell %d; the cast goes to the decoy %s (%x)",
             CastName(pCaster).c_str(), oidCaster, CastName(pFrom).c_str(), oidFrom,
             (int32_t)pNode->m_pParameter[CAST_PARAM_SPELL], CastName(pDecoy).c_str(), oidDecoy);

    Tasks::QueueOnMainThread([oidCaster]()
    {
        if (Utils::GetGameObject(oidCaster))
            Utils::ExecuteScript("pw_cast_decoy", oidCaster);
    });
}

static void RetargetCastsToDecoy(CNWSCreature *pCreature, CNWSCreature *pTarget)
{
    auto *pList = pCreature->m_lQueuedActions.m_pcExoLinkedListInternal;

    if (!GetCastLosesSight() || !pList || !pList->pHead)
        return;

    CNWSCreature *pDecoy = GetCastDecoy(pCreature, pTarget);
    if (!pDecoy)
        return;

    for (auto pos = pList->pHead; pos; pos = pos->pNext)
    {
        auto *pNode = static_cast<CNWSObjectActionNode*>(pos->pObject);

        if (pNode && pNode->m_nActionId == ACTION_CASTSPELL &&
            (ObjectID)pNode->m_pParameter[CAST_PARAM_TARGET] == pTarget->m_idSelf && GetCastSpellHostile(pNode))
        {
            RetargetCast(pCreature, pNode, pTarget->m_idSelf, pDecoy);
        }
    }
}

// Stops the cast the way AIActionCastSpell's own failures do, and returns
// what they return (3, failed).
static uint32_t StopCastLostSight(CNWSCreature *pCaster, CNWSObjectActionNode *pNode, CNWSCreature *pTarget)
{
    LOG_INFO("Cast lost sight: %s (%x) lost sight of %s (%x) casting spell %d; the cast stops (%s)",
             CastName(pCaster).c_str(), pCaster->m_idSelf, CastName(pTarget).c_str(), pTarget->m_idSelf,
             (int32_t)pNode->m_pParameter[CAST_PARAM_SPELL],
             pNode->m_bInterruptable ? "in the conjure" : "after the conjure, the slot spent");

    pCaster->SetAnimation(CAST_STOPPED_ANIMATION);
    pCaster->SetLockOrientationToObject(Constants::OBJECT_INVALID);
    pCaster->m_bLastSpellUnReadied = false;
    pCaster->SendFeedbackMessage(FEEDBACK_CAST_LOST_TARGET);
    pCaster->RemoveSpellActionFromRound();
    pCaster->ProcessPendingCombatActions();

    return 3;
}

// Entries whose caster has gone without its cast being cleared, once there
// are enough of them to matter.
static void PurgeCastSight()
{
    for (auto it = s_CastSight.begin(); it != s_CastSight.end();)
        it = Utils::GetGameObject(it->first) ? std::next(it) : s_CastSight.erase(it);
}

static Hooks::Hook s_CastLosesSightHook = Hooks::HookFunction(&CNWSCreature::AIActionCastSpell,
    +[](CNWSCreature *pCreature, CNWSObjectActionNode *pNode) -> uint32_t
    {
        if (!GetCastLosesSight() || !pNode)
            return s_CastLosesSightHook->CallOriginal<uint32_t>(pCreature, pNode);

        const ObjectID oidCaster = pCreature->m_idSelf;
        const ObjectID oidTarget = (ObjectID)pNode->m_pParameter[CAST_PARAM_TARGET];
        auto *pTarget = oidTarget == oidCaster ? nullptr : Utils::AsNWSCreature(Utils::GetGameObject(oidTarget));

        const bool bWatch = pTarget &&
                            !((uint32_t)pNode->m_pParameter[CAST_PARAM_FLAGS] & CAST_FLAG_INSTANT) &&
                            pTarget->m_oidArea == pCreature->m_oidArea &&
                            !(pCreature->m_pStats && pCreature->m_pStats->GetIsDM()) &&
                            !(pTarget->m_pStats && pTarget->m_pStats->GetIsDM());

        if (!bWatch)
        {
            s_CastSight.erase(oidCaster);
        }
        else
        {
            const bool bSeen = GetCastSeesTarget(pCreature, oidTarget);
            auto it = s_CastSight.find(oidCaster);

            if (it == s_CastSight.end() || it->second.pNode != pNode || it->second.oidTarget != oidTarget)
            {
                if (s_CastSight.size() >= 1024)
                    PurgeCastSight();

                s_CastSight[oidCaster] = {pNode, oidTarget, bSeen};
            }
            else if (bSeen)
            {
                it->second.bSeen = true;
            }
            else if (it->second.bSeen && !pCreature->m_bLastSpellCast && GetCastTargetHidden(pCreature, pTarget))
            {
                CNWSCreature *pDecoy = GetCastSpellHostile(pNode) ? GetCastDecoy(pCreature, pTarget) : nullptr;

                if (!pDecoy)
                {
                    s_CastSight.erase(it);
                    return StopCastLostSight(pCreature, pNode, pTarget);
                }

                RetargetCast(pCreature, pNode, oidTarget, pDecoy);
                it->second = {pNode, pDecoy->m_idSelf, GetCastSeesTarget(pCreature, pDecoy->m_idSelf)};
            }
        }

        const uint32_t nResult = s_CastLosesSightHook->CallOriginal<uint32_t>(pCreature, pNode);

        if (nResult != 1)
            s_CastSight.erase(oidCaster);

        return nResult;
    }, Hooks::Order::Early);

static Hooks::Hook s_CastLosesSightClearHook = Hooks::HookFunction(Functions::_ZN12CNWSCreature11ClearActionEP20CNWSObjectActionNodei,
    (void*)+[](CNWSCreature *pCreature, CNWSObjectActionNode *pNode, BOOL bIsTopmostAction) -> BOOL
    {
        const BOOL bCleared = s_CastLosesSightClearHook->CallOriginal<BOOL>(pCreature, pNode, bIsTopmostAction);

        // Only a node the engine agreed to clear. One it refused (a cast whose
        // conjure has run) carries on, and must keep its watch.
        if (bCleared && !s_CastSight.empty())
        {
            auto it = s_CastSight.find(pCreature->m_idSelf);
            if (it != s_CastSight.end() && it->second.pNode == pNode)
                s_CastSight.erase(it);
        }

        return bCleared;
    }, Hooks::Order::Early);

static Hooks::Hook s_KeepRoundStartHook = Hooks::HookFunction(&CNWSCombatRound::StartCombatRound,
    +[](CNWSCombatRound *pRound, ObjectID oidTarget) -> void
    {
        ForgetKeptRoundAttacks(pRound, "round started");
        s_KeepRoundStartHook->CallOriginal<void>(pRound, oidTarget);
        DelayAttackRoundForCutRound(pRound);

        if (GetLogCombatRound() && pRound->m_pBaseCreature)
            LOG_INFO("Combat round [%lld] %x: round started against %x, %d attack(s), length %d",
                     (long long)CombatRoundLogClock(), pRound->m_pBaseCreature->m_idSelf, oidTarget,
                     (int)pRound->GetTotalAttacks(), pRound->m_nRoundLength);
    }, Hooks::Order::Early);

static Hooks::Hook s_KeepRoundStartCastHook = Hooks::HookFunction(&CNWSCombatRound::StartCombatRoundCast,
    +[](CNWSCombatRound *pRound, uint32_t nRoundLength) -> void
    {
        ForgetKeptRoundAttacks(pRound, "cast round started");

        // A quickened item use (above): the fast length, plus the read cut
        // that its caller takes back off the pause.
        if (pRound == s_pQuickItemRound && !s_bQuickItemRoundStarted)
        {
            s_bQuickItemRoundStarted = true;
            nRoundLength = std::min<uint32_t>(nRoundLength, GetFastSpellcastRound()) + s_nQuickItemReadCut;
        }

        s_KeepRoundStartCastHook->CallOriginal<void>(pRound, nRoundLength);

        if (GetLogCombatRound() && pRound->m_pBaseCreature)
            LOG_INFO("Combat round [%lld] %x: spell round started, length %u",
                     (long long)CombatRoundLogClock(), pRound->m_pBaseCreature->m_idSelf, nRoundLength);
    }, Hooks::Order::Early);

static Hooks::Hook s_KeepRoundEndHook = Hooks::HookFunction(&CNWSCombatRound::EndCombatRound,
    +[](CNWSCombatRound *pRound) -> void
    {
        ForgetKeptRoundAttacks(pRound, "round ended");

        if (GetLogCombatRound() && pRound->m_pBaseCreature)
            LOG_INFO("Combat round [%lld] %x: round ended at round time %d of %d",
                     (long long)CombatRoundLogClock(), pRound->m_pBaseCreature->m_idSelf,
                     pRound->m_nTimer, pRound->m_nRoundLength);

        s_KeepRoundEndHook->CallOriginal<void>(pRound);
    }, Hooks::Order::Early);

// Not in NWNX's function table; D1 and D2 share one address.
static Hooks::Hook s_KeepRoundDtorHook = []() -> Hooks::Hook
{
    void *pDtor = dlsym(RTLD_DEFAULT, "_ZN15CNWSCombatRoundD1Ev");

    if (!pDtor)
    {
        LOG_ERROR("CNWSCombatRound destructor symbol not found; kept round attacks of destroyed creatures leak");
        return nullptr;
    }

    return Hooks::HookFunction(pDtor,
        (void*)+[](CNWSCombatRound *pRound) -> void
        {
            s_KeptRoundAttacks.erase(pRound);
            s_CutRoundEnds.erase(pRound);
            s_KeepRoundDtorHook->CallOriginal<void>(pRound);
        }, Hooks::Order::Early);
}();

static Hooks::Hook s_AIActionAttackObjectHook = Hooks::HookFunction(&CNWSCreature::AIActionAttackObject,
    +[](CNWSCreature *pCreature, CNWSObjectActionNode *pNode) -> uint32_t
    {
        if (GetKeepRoundOnRetarget())
            RestoreKeptRoundAttacks(pCreature, pNode);

        // For the log: an attack group about to fire, read the way the engine
        // decides it (a due action at the head, the round not paused).
        auto *pRound = pCreature->m_pcCombatRound;
        const bool bGroupDue = GetLogCombatRound() && pRound && pRound->m_bRoundStarted &&
                               !pRound->m_bRoundPaused && pRound->GetAttackActionPending();
        const int32_t nRoundTimeIn = bGroupDue ? pRound->m_nTimer : 0;

        const ObjectID oidNodeTarget  = pCreature->m_oidCurrentActionTarget;
        const ObjectID oidAttemptedIn = pCreature->m_oidAttemptedAttackTarget;

        auto retVal = s_AIActionAttackObjectHook->CallOriginal<uint32_t>(pCreature, pNode);

        if (bGroupDue)
            LOG_INFO("Combat round [%lld] %x: attack group fired against %x at round time %d",
                     (long long)CombatRoundLogClock(), pCreature->m_idSelf,
                     pCreature->m_oidAttemptedAttackTarget, nRoundTimeIn);

        if (oidNodeTarget != Constants::OBJECT_INVALID &&
            pCreature->m_oidCurrentActionTarget == oidNodeTarget &&
            pCreature->m_oidAttemptedAttackTarget != oidAttemptedIn &&
            pCreature->m_oidAttemptedAttackTarget != oidNodeTarget &&
            pCreature->m_oidAttemptedAttackTarget != Constants::OBJECT_INVALID)
        {
            pCreature->m_oidAttemptedAttackTarget = oidNodeTarget;
        }

        return retVal;
    }, Hooks::Order::Early);

// RISENHOLM MODIFICATION: combat log lines kept only when they are about the reader.
//
// The Combat Log page of the module's Options window (pw_inc_cmbtlog.nss) lets
// a player keep a kind of combat log line only when it is about them or their
// allies: say, attack rolls they make and attack rolls against them, and no
// one else's. NWNX_Feedback can drop a kind of line for a player outright, but
// its hook knows only the kind (the minor) and the reader, not who it names.
//
// Every combat log line carries the creatures it names in its message data's
// object list, and CNWSMessage::SendServerToPlayerCCMessage writes them from
// there with CNWCCMessageData::GetObjectID (read from the 8193.37-17
// disassembly, 2026-11-30). A line naming two puts the one acting in slot 0
// and the one acted on in slot 1: damage (3), death (4), attack (5), special
// attack (6), spellcasting (8), counterspell (12), and touch attack (13). The
// rest name one creature: saving throw (7), skill (9), spell resistance (10),
// initiative (14), and dispel (15).
//
// A scope for each player and minor, as four flags, the four columns the page
// shows under You and Associates. A line is kept when it matches any flag set:
//   COMBATLOG_SCOPE_INCOMING: slot 1 is the player (attacks on them).
//   COMBATLOG_SCOPE_OUTGOING: slot 0 is the player (their attacks).
//   COMBATLOG_SCOPE_ALLY_INCOMING: slot 1 is an ally.
//   COMBATLOG_SCOPE_ALLY_OUTGOING: slot 0 is an ally.
// No flag at all keeps every line. A line naming one creature counts that one
// as both the actor and the acted on, so a player's own saving throws and skill
// checks match either of the player's flags. A line naming none is kept, as
// there is nothing to judge it by. "The player" is both their PC
// (m_oidPCObject) and whatever they control (m_oidNWSObject, a possessed
// familiar). An ally is a creature whose master, or whose master's master and
// so on a few steps up, is either: a summon, an animal companion, a familiar,
// a henchman, a henchman's summon, and a dominated creature.
//
// The caller owns the message data, which NWNX_Feedback relies on too when it
// drops a line, so dropping one send leaks nothing. Kept in memory by the PC's
// object id, which a PC keeps through a relog within a server run; the module
// sets every scope again at each login (pw_mod_en_clog), so nothing is saved.
constexpr uint8_t COMBATLOG_SCOPE_ALL           = 0;
constexpr uint8_t COMBATLOG_SCOPE_INCOMING      = 1;
constexpr uint8_t COMBATLOG_SCOPE_OUTGOING      = 2;
constexpr uint8_t COMBATLOG_SCOPE_ALLY_INCOMING = 4;
constexpr uint8_t COMBATLOG_SCOPE_ALLY_OUTGOING = 8;
constexpr uint8_t COMBATLOG_SCOPE_EVERY         = 15;   // every flag above
constexpr int32_t COMBATLOG_MINOR_COUNT         = 32;   // a minor is a byte; the engine's own switch stops at 0x17

static std::unordered_map<ObjectID, std::array<uint8_t, COMBATLOG_MINOR_COUNT>> s_CombatLogScopes;   // PC -> scope per minor

// The scope flags a creature matches in a line: as the actor, OUTGOING for the
// player and ALLY_OUTGOING for an ally; as the one acted on, the INCOMING pair.
static uint8_t CombatLogFlagsFor(const CNWSPlayer *pPlayer, ObjectID oid, bool bActor, bool bActedOn)
{
    for (int32_t nStep = 0; nStep < 5 && oid != Constants::OBJECT_INVALID; nStep++)
    {
        if (oid == pPlayer->m_oidPCObject || oid == pPlayer->m_oidNWSObject)
        {
            const bool bAlly = nStep > 0;
            return (bActor   ? (bAlly ? COMBATLOG_SCOPE_ALLY_OUTGOING : COMBATLOG_SCOPE_OUTGOING) : 0) |
                   (bActedOn ? (bAlly ? COMBATLOG_SCOPE_ALLY_INCOMING : COMBATLOG_SCOPE_INCOMING) : 0);
        }

        auto *pCreature = Utils::AsNWSCreature(Utils::GetGameObject(oid));
        if (!pCreature)
            return 0;

        oid = pCreature->m_oidMaster;
    }

    return 0;
}

// TRUE when the reader's scope for this minor leaves the line out.
static bool CombatLogScopeDrops(uint32_t nPlayerId, uint8_t nMinor, CNWCCMessageData *pMessageData)
{
    if (s_CombatLogScopes.empty() || nMinor >= COMBATLOG_MINOR_COUNT || !pMessageData)
        return false;

    auto *pPlayer = Globals::AppManager()->m_pServerExoApp->GetClientObjectByPlayerId(nPlayerId);
    if (!pPlayer)
        return false;

    auto it = s_CombatLogScopes.find(pPlayer->m_oidPCObject);
    if (it == s_CombatLogScopes.end())
        return false;

    const uint8_t nScope   = it->second[nMinor];
    const int32_t nObjects = pMessageData->m_oidParamObjectID.num;
    if (nScope == COMBATLOG_SCOPE_ALL || nObjects <= 0)
        return false;

    const uint8_t nMatched = nObjects == 1
        ? CombatLogFlagsFor(pPlayer, pMessageData->GetObjectID(0), true, true)
        : CombatLogFlagsFor(pPlayer, pMessageData->GetObjectID(0), true, false) |
          CombatLogFlagsFor(pPlayer, pMessageData->GetObjectID(1), false, true);

    return !(nMatched & nScope);
}

// Keep oPlayer's combat log lines of minor nMinor (NWNX_FEEDBACK_COMBATLOG_*)
// only when they are about the player or an ally (above): nScope 0 keeps all,
// and otherwise is a sum of flags, 1 for those aimed at the player, 2 for those
// they made, and 4 and 8 for the same of an ally. oPlayer is the PC or
// whatever its player controls. Returns TRUE, or FALSE for no player, or a
// minor or scope out of range.
NWNX_EXPORT ArgumentStack SetCombatLogScope(ArgumentStack&& args)
{
    const auto oid    = args.extract<ObjectID>();
    const auto nMinor = args.extract<int32_t>();
    const auto nScope = args.extract<int32_t>();

    if (nMinor < 0 || nMinor >= COMBATLOG_MINOR_COUNT || nScope < 0 || (nScope & ~COMBATLOG_SCOPE_EVERY))
        return 0;

    auto *pPlayer = Risenholm::FindPlayerForCreature(oid);
    if (!pPlayer)
        return 0;

    const ObjectID oidPC = pPlayer->m_oidPCObject;
    auto it = s_CombatLogScopes.find(oidPC);
    if (it == s_CombatLogScopes.end())
    {
        if (nScope == COMBATLOG_SCOPE_ALL)
            return 1;

        it = s_CombatLogScopes.emplace(oidPC, std::array<uint8_t, COMBATLOG_MINOR_COUNT>{}).first;
    }

    it->second[nMinor] = (uint8_t)nScope;

    // A player with every scope at All costs the hook nothing: no entry at all.
    bool bAnySet = false;
    for (auto nEach : it->second)
        bAnySet |= nEach != COMBATLOG_SCOPE_ALL;
    if (!bAnySet)
        s_CombatLogScopes.erase(it);

    return 1;
}

// oPlayer's scope for minor nMinor, or -1 for no player or a minor out of
// range. A build without this answers 0 for anything, so the module's -1 test
// on a non-player tells whether the server has it.
NWNX_EXPORT ArgumentStack GetCombatLogScope(ArgumentStack&& args)
{
    const auto oid    = args.extract<ObjectID>();
    const auto nMinor = args.extract<int32_t>();

    auto *pPlayer = Risenholm::FindPlayerForCreature(oid);
    if (!pPlayer || nMinor < 0 || nMinor >= COMBATLOG_MINOR_COUNT)
        return -1;

    auto it = s_CombatLogScopes.find(pPlayer->m_oidPCObject);
    return it == s_CombatLogScopes.end() ? 0 : (int32_t)it->second[nMinor];
}

// RISENHOLM MODIFICATION: no damage message about a creature the reader cannot perceive.
//
// CNWSEffectListHandler::OnApplyDamage builds the damage message with the
// damager in object slot 0 and the target in slot 1, and hands it to
// CNWSCreature::BroadcastDamageDataToParty, which sends it as combat message
// minor 3 to every player within 30m whose faction is the target's or the
// damager's (DMs too). Nothing there asks whether the reader can see the
// target. So a PC who drops an AoE such as Condemnation on empty ground gets
// "X damages Someone" in the log for every stealthed or invisible creature it
// caught, and so does the PC's party. Players were using this to find hidden
// characters.
//
// Minor 3 has no other sender (every SendServerToPlayerCCMessage call site in
// the 8193.37 disassembly was listed: Broadcast{Attack,Death,Floaty,SavingThrow,
// Skill}Data and the rest use other minors), so slot 1 is always the damaged
// object. Each recipient is tested the way CNWSMessage::TestObjectVisible
// decides whether a client is told about a creature at all: the node for the
// target in the reader's perception VisibleList must be seen or heard.
// Without either the client has never been told the creature exists, and the
// message would be the only thing telling it. DMs, the target itself, and
// damage to placeables and doors (which are not perceived this way) are left
// alone. Saving throw messages need nothing: BroadcastSavingThrowData sends
// only to the creature that saved and its master.
//
// The message data belongs to OnApplyDamage, which frees it after the
// broadcast, so dropping one send leaks nothing.
//
// The same hook first asks the reader's combat log scope (above), for every
// minor.
static Hooks::Hook s_CombatLogMessageHook = Hooks::HookFunction(&CNWSMessage::SendServerToPlayerCCMessage,
    +[](CNWSMessage *pMessage, uint32_t nPlayerId, uint8_t nMinor, CNWCCMessageData *pMessageData,
        CNWSCombatAttackData *pAttackData) -> int32_t
    {
        constexpr uint8_t CC_MESSAGE_DAMAGE = 3;

        if (CombatLogScopeDrops(nPlayerId, nMinor, pMessageData))
            return false;

        if (nMinor == CC_MESSAGE_DAMAGE && pMessageData && pMessageData->m_oidParamObjectID.num > 1)
        {
            const ObjectID oidTarget = pMessageData->GetObjectID(1);
            auto *pPlayer = Globals::AppManager()->m_pServerExoApp->GetClientObjectByPlayerId(nPlayerId);
            auto *pReader = pPlayer ? Utils::AsNWSCreature(pPlayer->GetGameObject()) : nullptr;

            if (pReader && pReader->m_idSelf != oidTarget && !pPlayer->GetIsDM() &&
                Utils::AsNWSCreature(Utils::GetGameObject(oidTarget)))
            {
                auto *pNode = pReader->GetVisibleListElement(oidTarget);
                if (!pNode || !(pNode->m_bSeen || pNode->m_bHeard))
                    return false;
            }
        }

        return s_CombatLogMessageHook->CallOriginal<int32_t>(pMessage, nPlayerId, nMinor, pMessageData, pAttackData);
    }, Hooks::Order::Early);

// RISENHOLM MODIFICATION: use a single-use Cast Spell item at once.
//
// The item counterpart of NWNX_Creature_AddCastSpellActions's bInstant, which
// the module's QuickUse Menu uses to drink potions and read scrolls out
// of combat the way QuickCast's Autocast casts buffs: no action queued, no
// drink or read animation, no conjure time. The engine offers no such thing
// for items -- AddItemCastSpellActions has no instant flag -- so this is the
// completion half of CNWSCreature::AIActionItemCastSpell, done directly.
// Disassembled at 0x499f60 (8193.37-17); the order of each step below is the
// engine's.
//
// It deliberately goes through CNWSObject::SpellCastAndImpact with the item
// id, exactly as the engine does, rather than casting the spell some other
// way. That is what makes the use indistinguishable from an ordinary one to
// everything downstream: NWNX_ON_CAST_SPELL fires with ITEM_OBJECT_ID set (the
// module's Stability cost and free item uses live there), GetSpellCastItem
// returns the item in the spell script, and the caster level is the item's
// iprp_spells CasterLvl.
//
// Consumption also follows the engine, and runs AFTER the cast for the same
// reason it does there: a free use refunds by adding one to the stack from
// inside the cast event, and the decrement here then nets it out. The last of
// a stack is destroyed 500ms after the spell's projectile time rather than on
// the spot, because the impact script is queued, not run inline, and still
// needs GetSpellCastItem to answer.
//
// Single-use properties only. Charges and uses/day go through other branches
// of the engine's consumption switch and nothing here needs them.
NWNX_EXPORT ArgumentStack UseItemInstant(ArgumentStack&& args)
{
    auto *pCreature = Utils::PopCreature(args);
    auto *pItem = Utils::PopItem(args);
    const auto oidTarget = args.extract<ObjectID>();

    if (!pCreature || !pItem || pCreature->GetDead() || pCreature->GetIsPCDying())
        return false;

    // A dormant item's powers are asleep -- see GetIsItemDormant. This skips
    // AddItemCastSpellActions, so it needs the refusal of its own.
    if (Risenholm::GetIsWornItemDormant(pItem))
        return false;

    auto *pTarget = Utils::AsNWSObject(Utils::GetGameObject(oidTarget));
    if (!pTarget || pTarget->m_oidArea != pCreature->m_oidArea)
        return false;

    // Carried by the creature, loose or one bag down -- the same reach the
    // inventory's own Use has.
    if (pItem->m_oidPossessor != pCreature->m_idSelf)
    {
        auto *pBag = Utils::AsNWSItem(Utils::GetGameObject(pItem->m_oidPossessor));
        if (!pBag || pBag->m_oidPossessor != pCreature->m_idSelf)
            return false;
    }

    if (!pCreature->CanUseItem(pItem, false))
        return false;

    // Refuse while a spell or item cast is running. Both keep their state in
    // the very m_nLastSpell* / m_bLastSpellCast fields written below, so
    // cutting in would clobber the conjure in progress -- with m_bLastSpellCast
    // left set, its own SpellCastAndImpact would then do nothing at all. 15
    // and 17 are the ids AddCastSpellActions and AddItemCastSpellActions queue.
    // Only the head matters: a cast still waiting in the queue writes those
    // fields afresh when it starts.
    if (auto *pHead = pCreature->m_lQueuedActions.m_pcExoLinkedListInternal->pHead)
    {
        auto *pAction = static_cast<CNWSObjectActionNode*>(pHead->pObject);
        if (pAction && (pAction->m_nActionId == 15 || pAction->m_nActionId == 17))
            return false;
    }

    CNWItemProperty *pProperty = nullptr;
    for (int32_t i = 0; i < pItem->m_lstActiveProperties.num; i++)
    {
        auto *pCandidate = pItem->GetActiveProperty(i);

        if (pCandidate && pCandidate->m_nPropertyName == Constants::ItemProperty::CastSpell &&
            pCandidate->m_nCostTableValue == 1 && pCandidate->m_bUseable)
        {
            pProperty = pCandidate;
            break;
        }
    }

    if (!pProperty)
        return false;

    auto *pIPRPSpells = Globals::Rules()->m_p2DArrays->GetIPRPSpells();
    int32_t nSpellId = -1;
    int32_t nCasterLevel = 0;

    if (!pIPRPSpells->GetINTEntry(pProperty->m_nSubType, "SpellIndex", &nSpellId) || nSpellId < 0)
        return false;

    pIPRPSpells->GetINTEntry(pProperty->m_nSubType, "CasterLvl", &nCasterLevel);

    // The fields AIActionItemCastSpell fills in just before its own
    // SpellCastAndImpact call. m_bLastSpellCast in particular must be clear:
    // SpellCastAndImpact does nothing at all while it is set.
    const Vector vTarget = pTarget->m_vPosition;

    pCreature->m_oidSpellTarget = oidTarget;
    pCreature->m_vLastSpellTarget = vTarget;
    pCreature->m_oidLastSpellTarget = oidTarget;
    pCreature->m_nLastSpellId = nSpellId;
    pCreature->m_bLastSpellCast = false;
    pCreature->m_bLastSpellCastSpontaneous = false;
    pCreature->m_nLastSpellCastMetaType = 0;
    pCreature->m_nLastSpellCastFeat = 0xFFFF;
    pCreature->m_oidLastSpellCastItem = pItem->m_idSelf;
    pCreature->m_bLastItemCastSpell = true;
    pCreature->m_nLastItemCastSpellLevel = nCasterLevel;
    pItem->m_bRecalculateCost = true;
    pCreature->CalculateLastSpellProjectileTime(0);

    pCreature->SpellCastAndImpact(nSpellId, vTarget, oidTarget, 0xFF, pItem->m_idSelf, false, false, 0, false);

    // The engine's single-use consumption. A plot item's last use leaves the
    // property spent but keeps the item.
    bool bDestroy = false;

    if (pItem->m_nStackSize > 1)
        pItem->m_nStackSize--;
    else
    {
        pProperty->m_bUseable = false;
        bDestroy = !pItem->m_bPlotObject;
    }

    if (bDestroy)
    {
        Globals::AppManager()->m_pServerExoApp->GetServerAIMaster()->AddEventDeltaTime(0,
            pCreature->m_nLastSpellProjectileTime + 500, pCreature->m_idSelf, pItem->m_idSelf,
            Constants::AIMasterEvent::DestroyObject);
    }
    else
        pItem->UpdateUsedActiveProperties(false);

    return true;
}
// END RISENHOLM MODIFICATION

NWNX_EXPORT ArgumentStack ForceExamineWindow(ArgumentStack&& args)
{
    if (auto* pPlayer = Utils::PopPlayer(args))
    {
        const auto oidObject = args.extract<ObjectID>();
        if (auto* pGameObject = Utils::GetGameObject(oidObject))
        {
            auto* pMessage = Globals::AppManager()->m_pServerExoApp->GetNWSMessage();

            switch (pGameObject->m_nObjectType)
            {
                case Constants::ObjectType::Creature:
                    pMessage->SendServerToPlayerExamineGui_CreatureData(pPlayer, oidObject);
                break;

                case Constants::ObjectType::Item:
                    if (auto* pCreature = Utils::AsNWSCreature(pPlayer->GetGameObject()))
                        pCreature->UseLoreOnItem(oidObject);
                    pMessage->SendServerToPlayerExamineGui_ItemData(pPlayer, oidObject);
                break;

                case Constants::ObjectType::Placeable:
                    pMessage->SendServerToPlayerExamineGui_PlaceableData(pPlayer, oidObject);
                break;

                case Constants::ObjectType::Trigger:
                    if (auto* pCreature = Utils::AsNWSCreature(pPlayer->GetGameObject()))
                        pCreature->UseSkill(2, 102, oidObject, Vector(), pCreature->m_oidArea);
                break;

                case Constants::ObjectType::Door:
                    pMessage->SendServerToPlayerExamineGui_DoorData(pPlayer, oidObject);
                break;
            }
        }
    }

    return {};
}

static Hooks::Hook s_GetSkillRankHook = Hooks::HookFunction(&CNWSCreatureStats::GetSkillRank,
    +[](CNWSCreatureStats* pThis, uint8_t nSkill, CNWSObject* pVersus, BOOL bBaseOnly) -> char
    {
        if (nSkill == Constants::Skill::OpenLock ||
            nSkill == Constants::Skill::SetTrap ||
            nSkill == Constants::Skill::DisableTrap)
        {
            nSkill = 22; // Tinkering
        }
        return s_GetSkillRankHook->CallOriginal<BOOL>(pThis, nSkill, pVersus, bBaseOnly);
    }, Hooks::Order::VeryEarly);
	


static Hooks::Hook s_GetCanUseSkillHook = Hooks::HookFunction(&CNWSCreatureStats::GetCanUseSkill,
    +[](CNWSCreatureStats* pThis, uint8_t nSkill) -> BOOL
    {
        uint8_t nTempSkill = nSkill;
        if (nTempSkill == 100 || nTempSkill == 101 || nTempSkill == 102)
            nTempSkill = Constants::Skill::DisableTrap;
        if (nTempSkill == Constants::Skill::OpenLock ||
            nTempSkill == Constants::Skill::SetTrap ||
            nTempSkill == Constants::Skill::DisableTrap)
        {
            return true;
        }
        return s_GetCanUseSkillHook->CallOriginal<BOOL>(pThis, nSkill);
    }, Hooks::Order::VeryEarly);


// ---------------------------------------------------------------------------
// Afterimage clones
// ---------------------------------------------------------------------------
//
// Native replacement for the ObjectToJson -> GffReplace* -> JsonToObject path
// that pw_inc_attack's CreateAfterimageClonesToAttackTarget used to run for
// every Wave Crash and afterimage flurry (558 ms per run on production,
// 2026-09-21). The clone carries its source's action queue and combat round,
// which is what lets it pick up the attack, so this serialises the way
// NWNX's own serialiser does (SaveObjectState, then SaveCreature) and takes
// these out of the picture for the duration of the save:
//
//  * the backpack: the repository's item list is swapped for an empty one.
//    Player inventories here run to hundreds of items, and the JSON path
//    serialised all of them only to JsonObjectDel the list a moment later,
//    then paid for GFF->JSON->GFF on the rest. Equipped items live in the
//    CNWSInventory equip slots, not the repository, so the image still
//    looks like its owner;
//  * the local variables: the script replaced the VarTable wholesale, and a
//    PC's class-state locals have no business on a two-second image. The one
//    an image does need is DISABLE_COMBAT_SHUFFLE, which the DoCombatStep
//    hook above reads; it is the module's switch, so the script that makes
//    the images sets it on each (pw_inc_attack);
//  * the PC flags, plot, and useable bits, which the script used to patch
//    into the JSON;
//  * every effect but the kinds that decide what the source looks like
//    (AfterimageKeepsEffect): visual effects, which are also how the module
//    draws accessories and stowed gear, and polymorph. An image is there to
//    be looked at. Until 2026-11-11 it carried them all, on the belief that
//    it would not pick up the attack fluidly without them. It does: on dev
//    an image of a fighter in combat carrying 61 effects swung 0.6 s after
//    it was made, with all 61 and with only its 6 visual ones alike (30
//    images each way, none failing to swing), and three images cost 24 ms
//    to make with them and 7 without. The belief came from one experiment
//    that took out the action queue, the perception list, and the
//    reputation list along with the effects (module commits 3987cad8ce and
//    a12c350190, 2026-09-21). What the effects did do on an image:
//      - each ran the module's effect script as the image loaded and again
//        as it was destroyed, and each scripted one its own apply handler,
//        as if for a player (a Well water charge bonus made every image a
//        Well bottle, seen on dev);
//      - a hiding effect, like the stealth mode below, hid the image as its
//        source was hidden, and the module's stealth detection stages every
//        player near a hidden creature as its detector, here of one gone in
//        two seconds;
//      - for every AoE effect whose AoE object is gone, the engine makes a
//        NEW one as the creature loads (OnApplyAreaOfEffect, from the
//        nwserver decompile). The module's stealth detection used to end an
//        aura by destroying its object and leaving its effect behind, so in
//        a big fight on production players carried up to 290 dead ones,
//        each of their images arrived under that many live auras, and the
//        AI's NORMAL list, which AoE objects share with creatures in
//        combat, went from 40 objects to 15,000 while those creatures stood
//        idle (2026-11-10). On dev a source with 100 dead ones gave three
//        images 303 objects with its AoE effects, and 3 without;
//  * the equipped items' properties, all but their visual effects, and the
//    items' own effects (their temporary properties). The items are saved
//    inside the creature, and equipping each as the creature loads applies
//    its properties to the creature as effects;
//  * stealth mode, which is saved with the creature itself. On dev a source
//    standing in stealth gave images that were not.
//
// The GFF is then loaded straight back into a new creature (the same
// DeserializeGameObject that NWNX_Object_Deserialize uses), given full hit
// points, the requested faction, a zeroed UI discovery mask, and the two
// marker locals, and added to the area facing the way the source faces. It
// is then dressed as an afterimage: not lootable, VFX_DUR_INVISIBILITY, a
// permanent 100% miss chance, a permanent cutscene ghost (an image must
// never block anyone), and the caller's animation speed. Two things are left
// to the script that makes it, as both are the module's own: the
// DISABLE_COMBAT_SHUFFLE local above, and the head its source is DRAWN with
// when that is not its own. SetDisplayedHead writes only a creature's
// appearance, and a save keeps the head in its stats, so an image of a
// character whose helmet is shown as its head loads bareheaded (seen on dev
// 2026-11-11: source drawn with head 1044, images with its own head 1) until
// the script copies the shown head over.
//
// The serialisation is the expensive half and a flurry wants three clones of
// the same instant, so it is split: PrepareAfterimage serialises once into a
// one-slot cache keyed by the source, CreateAfterimage builds a clone from
// that snapshot (serialising on the spot only if the cache holds a different
// source), and ReleaseAfterimage drops it. The cache is deliberately not kept
// across calls: the image has to reflect the source's state at the moment of
// the attack, so a snapshot from an earlier Wave Crash is not good enough.
//
// That SaveCreature reads the backpack through m_pcItemRepository->m_oidItems
// and nothing else could not be read from the decompile (Ghidra truncates
// the function), but it holds: on dev a source with 140 backpack items and 9
// equipped gave each image 10 items, the tenth a Well bottle that one of the
// source's own effect handlers made for the image as it loaded (2026-11-10).

static ObjectID s_AfterimageSource = Constants::OBJECT_INVALID;
static std::vector<uint8_t> s_AfterimageData;

// Whether an image keeps one of its source's effects: only the kinds that
// decide what the source looks like.
static bool AfterimageKeepsEffect(const CGameEffect *pEffect)
{
    switch (pEffect->m_nType)
    {
        case Constants::EffectTrueType::VisualEffect:
        case Constants::EffectTrueType::Polymorph:
            return true;

        default:
            return false;
    }
}

// One equipped item's property lists and effect list as they really are,
// while the save is shown shorter ones.
struct AfterimageItemLists
{
    CNWSItem *pItem;
    CNWItemProperty *pActive;
    int32_t nActive;
    CNWItemProperty *pPassive;
    int32_t nPassive;
    int32_t nEffects;
    std::vector<CNWItemProperty> keptActive;
    std::vector<CNWItemProperty> keptPassive;
};

static void AfterimageKeepVisualProperties(const CNWItemProperty *pProperties, int32_t nProperties, std::vector<CNWItemProperty> &kept)
{
    for (int32_t i = 0; i < nProperties; i++)
    {
        if (pProperties[i].m_nPropertyName == Constants::ItemProperty::VisualEffect)
            kept.push_back(pProperties[i]);
    }
}

static std::vector<uint8_t> SerializeAfterimage(CNWSCreature *pSource)
{
    // --- detach what the image must not carry, for the duration of the save
    CExoLinkedList<OBJECT_ID> emptyItems;
    if (pSource->m_pcItemRepository)
        std::swap(pSource->m_pcItemRepository->m_oidItems.m_pcExoLinkedListInternal, emptyItems.m_pcExoLinkedListInternal);

    std::unordered_map<CExoString, CNWSScriptVar> savedVars;
    std::swap(pSource->m_ScriptVars.m_vars, savedVars);

    const BOOL bPlot = pSource->m_bPlotObject;
    const BOOL bUseable = pSource->m_bUseable;
    const uint8_t nStealthMode = pSource->m_nStealthMode;
    pSource->m_bPlotObject = true;
    pSource->m_bUseable = false;
    pSource->m_nStealthMode = 0;

    // The effect list is read through its element pointer and count, so the
    // save is shown a list of only the effects an image keeps and the real
    // one is put back after it. Nothing is added to or taken from the list
    // in between.
    auto &effects = pSource->m_appliedEffects;
    CGameEffect **pAllEffects = effects.element;
    const int32_t nAllEffects = effects.num;
    std::vector<CGameEffect*> keptEffects;
    keptEffects.reserve(nAllEffects > 0 ? nAllEffects : 0);

    for (int32_t i = 0; i < nAllEffects; i++)
    {
        if (!pAllEffects[i] || AfterimageKeepsEffect(pAllEffects[i]))
            keptEffects.push_back(pAllEffects[i]);
    }

    const bool bEffectsSwapped = (int32_t)keptEffects.size() != nAllEffects;
    if (bEffectsSwapped)
    {
        effects.element = keptEffects.data();
        effects.num = (int32_t)keptEffects.size();
    }

    // The same for each equipped item, which is saved inside the creature:
    // its property lists are shown with only their visual effects, and its
    // own effect list (its temporary properties) empty.
    std::vector<AfterimageItemLists> itemLists;

    if (pSource->m_pInventory)
    {
        const size_t nSlots = sizeof(pSource->m_pInventory->m_pEquipSlot) / sizeof(pSource->m_pInventory->m_pEquipSlot[0]);
        itemLists.reserve(nSlots);

        for (size_t nSlot = 0; nSlot < nSlots; nSlot++)
        {
            auto *pItem = Utils::AsNWSItem(Utils::GetGameObject(pSource->m_pInventory->m_pEquipSlot[nSlot]));

            if (!pItem)
                continue;

            itemLists.emplace_back();
            auto &lists = itemLists.back();

            lists.pItem = pItem;
            lists.pActive = pItem->m_lstActiveProperties.element;
            lists.nActive = pItem->m_lstActiveProperties.num;
            lists.pPassive = pItem->m_lstPassiveProperties.element;
            lists.nPassive = pItem->m_lstPassiveProperties.num;
            lists.nEffects = pItem->m_appliedEffects.num;

            AfterimageKeepVisualProperties(lists.pActive, lists.nActive, lists.keptActive);
            AfterimageKeepVisualProperties(lists.pPassive, lists.nPassive, lists.keptPassive);

            pItem->m_lstActiveProperties.element = lists.keptActive.data();
            pItem->m_lstActiveProperties.num = (int32_t)lists.keptActive.size();
            pItem->m_lstPassiveProperties.element = lists.keptPassive.data();
            pItem->m_lstPassiveProperties.num = (int32_t)lists.keptPassive.size();
            pItem->m_appliedEffects.num = 0;
        }
    }

    // bStripPCFlags: SerializeGameObject zeroes m_bPlayerCharacter and
    // m_pStats->m_bIsPC around the save, which is the JSON path's IsPC = 0.
    std::vector<uint8_t> data = Utils::SerializeGameObject(pSource, true);

    for (auto &lists : itemLists)
    {
        lists.pItem->m_lstActiveProperties.element = lists.pActive;
        lists.pItem->m_lstActiveProperties.num = lists.nActive;
        lists.pItem->m_lstPassiveProperties.element = lists.pPassive;
        lists.pItem->m_lstPassiveProperties.num = lists.nPassive;
        lists.pItem->m_appliedEffects.num = lists.nEffects;
    }

    if (bEffectsSwapped)
    {
        effects.element = pAllEffects;
        effects.num = nAllEffects;
    }

    pSource->m_bPlotObject = bPlot;
    pSource->m_bUseable = bUseable;
    pSource->m_nStealthMode = nStealthMode;
    std::swap(pSource->m_ScriptVars.m_vars, savedVars);
    if (pSource->m_pcItemRepository)
        std::swap(pSource->m_pcItemRepository->m_oidItems.m_pcExoLinkedListInternal, emptyItems.m_pcExoLinkedListInternal);

    return data;
}

// A creature as ObjectToJson(oCreature, TRUE) saves it, less three things a
// copy made to fight has no use for, set aside for the save and put back
// after it: its backpack, its locals, and its own SQLite database. Every
// effect is kept, and the equipped items in full. Shadow Step's clone
// (pw_sp_shadowstep) is made from it.
//
// ObjectToJson saves the whole inventory, bags and all, and the clone's
// patch then dropped it: on prod a step held up the server 150 ms at the
// 90th percentile and up to 390 ms (2026-12-10). On dev the save cost about
// 85 us for each item carried, and the patch, which copies its whole input,
// about 25 us more, while building the clone itself took about 1 ms.
//
// The backpack is set aside as SerializeAfterimage sets it aside. The
// locals are replaced by the clone's own anyway. The database goes because
// CNWSObject::SaveSqliteDatabase writes one only when m_sqlite_db is set
// (read from the decompile), and a player's is serialised and compressed
// with every save; the patch dropped it too.
struct CloneSourceSetAside
{
    CNWSCreature *pCreature;
    CExoLinkedList<OBJECT_ID> emptyItems;
    std::unordered_map<CExoString, CNWSScriptVar> vars;
    std::shared_ptr<NWSQLite::Database> db;

    explicit CloneSourceSetAside(CNWSCreature *p) : pCreature(p)
    {
        Swap();
    }

    // Put back even if the save throws: emptyItems must not be left holding
    // the creature's real list when it is destroyed.
    ~CloneSourceSetAside()
    {
        Swap();
    }

    void Swap()
    {
        if (pCreature->m_pcItemRepository)
            std::swap(pCreature->m_pcItemRepository->m_oidItems.m_pcExoLinkedListInternal, emptyItems.m_pcExoLinkedListInternal);
        std::swap(pCreature->m_ScriptVars.m_vars, vars);
        std::swap(pCreature->m_sqlite_db, db);
    }
};

NWNX_EXPORT ArgumentStack CreatureToCloneJson(ArgumentStack&& args)
{
    auto *pCreature = Utils::PopCreature(args);

    if (!pCreature)
        return JsonEngineStructure(json(), CExoString(""));

    CloneSourceSetAside setAside(pCreature);
    return NWSVMachineUtils::SerializeToJson(pCreature, true);
}

// 1, for a script to learn once a load that this build has
// CreatureToCloneJson: a call to a function an older build lacks logs an
// error and gives 0.
NWNX_EXPORT ArgumentStack GetCloneJsonSupported(ArgumentStack&&)
{
    return 1;
}

NWNX_EXPORT ArgumentStack PrepareAfterimage(ArgumentStack&& args)
{
    if (auto *pSource = Utils::PopCreature(args))
    {
        s_AfterimageData = SerializeAfterimage(pSource);
        s_AfterimageSource = s_AfterimageData.empty() ? Constants::OBJECT_INVALID : pSource->m_idSelf;
        return (int32_t)s_AfterimageData.size();
    }

    return 0;
}

NWNX_EXPORT ArgumentStack ReleaseAfterimage(ArgumentStack&&)
{
    s_AfterimageSource = Constants::OBJECT_INVALID;
    std::vector<uint8_t>().swap(s_AfterimageData);
    return {};
}

NWNX_EXPORT ArgumentStack CreateAfterimage(ArgumentStack&& args)
{
    auto *pSource = Utils::PopCreature(args);
    const auto oidArea   = args.extract<ObjectID>();
    const auto x         = args.extract<float>();
    const auto y         = args.extract<float>();
    const auto z         = args.extract<float>();
    const auto fFacing   = args.extract<float>();
    const auto nFaction  = args.extract<int32_t>();
    const auto fAnimationSpeed = args.extract<float>();

    auto *pArea = Utils::AsNWSArea(Utils::GetGameObject(oidArea));

    if (!pSource || !pArea)
        return Constants::OBJECT_INVALID;

    const bool bCached = (s_AfterimageSource == pSource->m_idSelf && !s_AfterimageData.empty());
    const std::vector<uint8_t> data = bCached ? s_AfterimageData : SerializeAfterimage(pSource);

    // --- build the clone
    auto *pClone = Utils::AsNWSCreature(Utils::DeserializeGameObject(data));

    if (!pClone)
    {
        LOG_WARNING("CreateAfterimage: could not deserialize a clone of %x (%d bytes, %s)", pSource->m_idSelf, (int)data.size(), bCached ? "cached" : "fresh");
        return Constants::OBJECT_INVALID;
    }

    pClone->m_nCurrentHitPoints = pClone->GetMaxHitPoints();
    pClone->m_nUiDiscoveryMask = 0;

    CExoString sSetPiece("IS_SET_PIECE");
    CExoString sVfx("IS_VFX");
    pClone->m_ScriptVars.SetInt(sSetPiece, 1);
    pClone->m_ScriptVars.SetInt(sVfx, 1);

    if (auto *pFaction = Globals::AppManager()->m_pServerExoApp->m_pcExoAppInternal->m_pFactionManager->GetFaction(nFaction))
        pFaction->AddMember(pClone->m_idSelf);
    else
        LOG_WARNING("CreateAfterimage: faction %d does not exist; clone keeps its source's faction", nFaction);

    Utils::AddToArea(pClone, pArea, x, y, z);

    const float fRadians = fFacing * (float)M_PI / 180.0f;
    pClone->SetOrientation(Vector{std::cos(fRadians), std::sin(fRadians), 0.0f});

    // --- dress it as an afterimage
    pClone->m_bLootable = false;

    // EffectVisualEffect(VFX_DUR_INVISIBILITY): ints are id, miss flag, and
    // a third the handler reads (OnApplyVisualEffect reads ints 0-2 and
    // float 0, the scale); subtype magical like a script-made effect.
    auto *pVfx = new CGameEffect(true);
    pVfx->m_nType = Constants::EffectTrueType::VisualEffect;
    pVfx->m_nSubType = Constants::EffectSubType::Magical | Constants::EffectDurationType::Permanent;
    pVfx->m_oidCreator = pSource->m_idSelf;
    pVfx->SetNumIntegers(3);
    pVfx->SetInteger(0, 6);   // VFX_DUR_INVISIBILITY
    pVfx->SetInteger(1, 0);
    pVfx->SetInteger(2, 0);
    pVfx->SetFloat(0, 1.0f);
    pClone->ApplyEffect(pVfx, false, true);

    // ExtraordinaryEffect(EffectMissChance(100)): int 0 is the percentage
    // (OnApplyMissChance reads only that), int 1 the MISS_CHANCE_TYPE.
    auto *pMiss = new CGameEffect(true);
    pMiss->m_nType = Constants::EffectTrueType::MissChance;
    pMiss->m_nSubType = Constants::EffectSubType::Extraordinary | Constants::EffectDurationType::Permanent;
    pMiss->m_oidCreator = pSource->m_idSelf;
    pMiss->SetNumIntegers(2);
    pMiss->SetInteger(0, 100);
    pMiss->SetInteger(1, 0);  // MISS_CHANCE_TYPE_NORMAL
    pClone->ApplyEffect(pMiss, false, true);

    // ExtraordinaryEffect(EffectCutsceneGhost()), permanent: the handler
    // reads no parameters. The source's own temporary ghost (the script puts
    // one on it for 0.7 s) is not among the effects an image keeps, so there
    // is no copy on the clone for the engine to drop this one as a duplicate
    // of, as it did while an image carried every effect (seen on dev
    // 2026-09-21: the clone kept only the 0.7 s copy).
    auto *pGhost = new CGameEffect(true);
    pGhost->m_nType = Constants::EffectTrueType::CutsceneGhost;
    pGhost->m_nSubType = Constants::EffectSubType::Extraordinary | Constants::EffectDurationType::Permanent;
    pGhost->m_oidCreator = pSource->m_idSelf;
    pClone->ApplyEffect(pGhost, false, true);

    // SetObjectVisualTransform(OBJECT_VISUAL_TRANSFORM_ANIMATION_SPEED, f) on
    // the base scope: the clone is brand new, so its first object update
    // carries whatever transform data it holds when the clients meet it.
    // 1.0 (or anything non-positive) leaves the transform untouched.
    if (fAnimationSpeed > 0.0f && fAnimationSpeed != 1.0f)
    {
        if (!pClone->m_pVisualTransformData)
            pClone->m_pVisualTransformData = new ObjectVisualTransformData();
        pClone->m_pVisualTransformData->m_scopes[0].m_animationSpeed = LerpFloat(fAnimationSpeed);
    }

    return pClone->m_idSelf;
}


// ---------------------------------------------------------------------------
// Afterimage ghosts
// ---------------------------------------------------------------------------
//
// An afterimage that is in no area. CreateAfterimage's clone is a creature in
// the world for the second it lasts: the area's enter and exit scripts run
// for it, everything near perceives it and runs its perception script, it
// holds a place in the AI's lists, it fights a real combat round, which
// pauses its target's round while the target dodges, and the module's attack
// script runs for a swing that cannot hit. All of that is there for one
// thing, which is that players see a figure swing. A ghost is that figure and
// nothing more:
//
//  * It is built as the clone is, from the same snapshot, so it looks the
//    same, but it is never added to an area. Its m_oidArea is set and that is
//    all (CNWSObject::SetArea writes only that field): it is in none of the
//    area's lists, so nothing perceives it, nothing that walks an area finds
//    it, and nothing collides with it.
//  * It is taken out of the AI's lists, which a creature joins in its
//    constructor, so it has no AIUpdate: no heartbeat, no perception of its
//    own, no actions, no combat round.
//  * The engine's object update never reaches it, as that walks the area's
//    object list. It is written to each player here instead, with the
//    engine's own calls for one object: TestObjectUpdateDifferences, which
//    makes the player's CLastUpdateObject and writes the 'A' record,
//    WriteGameObjUpdate_UpdateObject, and StoreValuesInLastUpdateObject, as
//    NWNX's own alternate update strings them together
//    (Optimizations/LuoLookup.cpp), in a message of its own, sent at once.
//  * THE ENGINE INTRODUCES A NEW CREATURE IN TWO UPDATES, so the write is
//    done twice over. CreateNewLastUpdateObject hands back update flags
//    0x3967 for a creature and records only those in the CLastUpdateObject;
//    the rest go out in the next update, 200 ms on, when the diff finds them
//    unrecorded. Among them are 0x200000, the material values (the robe and
//    helmet slots' colours, picked colours, wetness), 0x400000, the useable
//    bit and the UI discovery mask, and 0x800000 and 0x1000000, texture and
//    animation swaps (a combat style). A ghost has no next update, so the
//    first ghosts drew in the wrong colours and could be highlighted,
//    clicked, and talked to (seen 2026-11-11). Its second pass runs here at
//    once, and the swing is held back to it, so that the swaps are in before
//    the attack starts (the writer puts both in one record, swaps first).
//    Read from CreateNewLastUpdateObject and the writer's flag tests in the
//    nwserver disassembly.
//  * Its swing is state, not an event. An update carries a creature's
//    animation, and for Animation::Attack the writer follows it with the
//    latest attacks of the creature's combat round: for each, the target,
//    its reaction and how long that takes, the swing's length, the result,
//    and the hand. So the ghost's round is given one attack by hand, a miss,
//    and its animation set, before it is written. Nothing is rolled, nothing
//    is logged, and no script runs.
//  * Its swing can wait (fSwingDelay). A flurry's three images must swing
//    one after another, each with its own hit: clones did, as each ran a
//    combat round of its own and the rounds drifted apart, and three ghosts
//    swinging as one read as one figure (the user, 2026-11-11). A ghost that
//    waits is shown at the ready, and its swing goes to each client holding
//    it when the time comes, as an ordinary update of the attack animation.
//    Its lifetime runs from the swing, as a clone's did from its attack.
//  * When its time is up it is taken off each client that was shown it here
//    too (DeleteLastUpdateObjectsForObject: the 'D' record, and the player's
//    CLastUpdateObject gone), then its area is cleared and it is destroyed
//    by the ordinary event. The area is cleared first because the destroy
//    event reaches CNWSArea::RemoveObjectFromArea, which signals the area's
//    exit script for any living creature whose GetArea() is that area, in
//    its lists or not. A player who changes area meanwhile loses it with the
//    rest of the old area's objects.
//
// Who is shown one: each player in the area whose client is being shown the
// source, which is to say holds a CLastUpdateObject for it, and the source's
// own player. Whoever cannot see a hidden character does not see its images.
//
// The writer's attack block, the two sweeps that drop a CLastUpdateObject,
// SetArea, RemoveObjectFromArea, and the destroy event's path were read from
// the nwserver disassembly (2026-11-11). A ghost does not walk: it swings
// from where it is put, so the caller puts it within reach of its target.
// One is not made for a source holding a ranged weapon, whose shot has more
// to it than this record.

struct AfterimageGhost
{
    ObjectID oidGhost;
    std::chrono::steady_clock::time_point tSwing;   // when its swing goes out, if it has not yet
    std::chrono::steady_clock::time_point tUntil;
    bool bSwung;
};

static std::vector<AfterimageGhost> s_AfterimageGhosts;

// Writes pGhost, new to every client, to each player who is being shown
// pSource. Returns how many it went to.
static int32_t ShowAfterimageGhost(CNWSCreature *pGhost, CNWSCreature *pSource, uint32_t *pBytes)
{
    auto *pServer = Globals::AppManager()->m_pServerExoApp;
    auto *pMessage = pServer->GetNWSMessage();
    int32_t nViewers = 0;

    if (!pMessage)
        return 0;

    for (auto *pPlayer : pServer->GetPlayerList())
    {
        auto *pViewer = pPlayer ? pPlayer->GetGameObject() : nullptr;

        if (!pViewer || pViewer->m_oidArea != pGhost->m_oidArea)
            continue;
        if (pViewer->m_idSelf != pSource->m_idSelf && !pPlayer->GetLastUpdateObject(pSource->m_idSelf))
            continue;

        pMessage->CreateWriteMessage(0x2000, pPlayer->m_nPlayerID, true);

        // The first pass introduces it, held at the ready, and the second
        // sends what the first leaves for later, with the swing.
        const int32_t nAnimation = pGhost->m_nAnimation;
        CLastUpdateObject *pLUO = nullptr;
        uint32_t nPassFlags[3] = {};

        pGhost->m_nAnimation = Constants::Animation::Ready;

        for (int32_t nPass = 0; nPass < 3; nPass++)
        {
            uint32_t nUpdates = 0, nAppearance = 0;

            if (nPass == 1)
                pGhost->m_nAnimation = nAnimation;

            pMessage->TestObjectUpdateDifferences(pPlayer, pGhost, &pLUO, &nUpdates, &nAppearance);
            if (!pLUO)
                break;

            nPassFlags[nPass] = nUpdates;
            if (nUpdates || nAppearance)
                pMessage->WriteGameObjUpdate_UpdateObject(pPlayer, pGhost, pLUO, nUpdates, nAppearance);
            pMessage->StoreValuesInLastUpdateObject(pPlayer, pLUO, pGhost, nUpdates, nAppearance);

            if (nPass >= 1 && !nUpdates && !nAppearance)
                break;
        }

        pGhost->m_nAnimation = nAnimation;

        if (!pLUO)
            continue;

        LOG_DEBUG("AfterimageGhost: %x to player %u, update flags %x then %x then %x", pGhost->m_idSelf, pPlayer->m_nPlayerID,
            nPassFlags[0], nPassFlags[1], nPassFlags[2]);

        uint8_t *pData = nullptr;
        uint32_t nSize = 0;

        if (pMessage->GetWriteMessage(&pData, &nSize) && nSize &&
            pMessage->SendServerToPlayerMessage(pPlayer->m_nPlayerID, Constants::MessageMajor::GameObjectUpdate,
                Constants::MessageGameObjectUpdateMinor::ObjectList, pData, nSize))
        {
            nViewers++;
            if (pBytes) *pBytes += nSize;
        }
    }

    return nViewers;
}

// Sends what has changed about pGhost to every client holding it: its swing,
// when that waited. Returns how many it went to.
static int32_t UpdateAfterimageGhost(CNWSCreature *pGhost)
{
    auto *pServer = Globals::AppManager()->m_pServerExoApp;
    auto *pMessage = pServer->GetNWSMessage();
    int32_t nViewers = 0;

    if (!pMessage)
        return 0;

    for (auto *pPlayer : pServer->GetPlayerList())
    {
        // Only a client already shown it: with no record, the call below
        // would introduce it afresh.
        if (!pPlayer || !pPlayer->GetLastUpdateObject(pGhost->m_idSelf))
            continue;

        pMessage->CreateWriteMessage(0x800, pPlayer->m_nPlayerID, true);

        CLastUpdateObject *pLUO = nullptr;
        uint32_t nUpdates = 0, nAppearance = 0;

        pMessage->TestObjectUpdateDifferences(pPlayer, pGhost, &pLUO, &nUpdates, &nAppearance);
        if (!pLUO || (!nUpdates && !nAppearance))
            continue;

        pMessage->WriteGameObjUpdate_UpdateObject(pPlayer, pGhost, pLUO, nUpdates, nAppearance);
        pMessage->StoreValuesInLastUpdateObject(pPlayer, pLUO, pGhost, nUpdates, nAppearance);

        uint8_t *pData = nullptr;
        uint32_t nSize = 0;

        if (pMessage->GetWriteMessage(&pData, &nSize) && nSize &&
            pMessage->SendServerToPlayerMessage(pPlayer->m_nPlayerID, Constants::MessageMajor::GameObjectUpdate,
                Constants::MessageGameObjectUpdateMinor::ObjectList, pData, nSize))
        {
            nViewers++;
        }
    }

    return nViewers;
}

// Takes ghost oidGhost off every client that was shown it: the delete record,
// and the player's CLastUpdateObject for it gone, in a message of its own.
static void HideAfterimageGhost(ObjectID oidGhost)
{
    auto *pServer = Globals::AppManager()->m_pServerExoApp;
    auto *pMessage = pServer->GetNWSMessage();

    if (!pMessage)
        return;

    for (auto *pPlayer : pServer->GetPlayerList())
    {
        if (!pPlayer || !pPlayer->GetLastUpdateObject(oidGhost))
            continue;

        pMessage->CreateWriteMessage(0x40, pPlayer->m_nPlayerID, true);
        pMessage->DeleteLastUpdateObjectsForObject(pPlayer, oidGhost);

        uint8_t *pData = nullptr;
        uint32_t nSize = 0;

        if (pMessage->GetWriteMessage(&pData, &nSize) && nSize)
        {
            pMessage->SendServerToPlayerMessage(pPlayer->m_nPlayerID, Constants::MessageMajor::GameObjectUpdate,
                Constants::MessageGameObjectUpdateMinor::ObjectList, pData, nSize);
        }
    }
}

// 1, for a script to learn once a load that this build has ghosts: a call
// to a function an older build lacks logs an error and gives 0.
NWNX_EXPORT ArgumentStack GetAfterimageGhostsSupported(ArgumentStack&&)
{
    return 1;
}

NWNX_EXPORT ArgumentStack CreateAfterimageGhost(ArgumentStack&& args)
{
    auto *pSource = Utils::PopCreature(args);
    const auto oidArea   = args.extract<ObjectID>();
    const auto x         = args.extract<float>();
    const auto y         = args.extract<float>();
    const auto z         = args.extract<float>();
    const auto fFacing   = args.extract<float>();
    const auto oidTarget = args.extract<ObjectID>();
    const auto nFaction  = args.extract<int32_t>();
    const auto fAnimationSpeed = args.extract<float>();
    const auto fLifetime = args.extract<float>();
    const auto nSwingMs  = args.extract<int32_t>();
    const auto nReaction = args.extract<int32_t>();
    const auto fSwingDelay = args.extract<float>();

    auto *pServer = Globals::AppManager()->m_pServerExoApp;
    auto *pArea = Utils::AsNWSArea(Utils::GetGameObject(oidArea));

    if (!pSource || !pArea || nSwingMs <= 0 || nSwingMs > 0xFFFF || fLifetime <= 0.0f || fLifetime > 10.0f)
        return Constants::OBJECT_INVALID;
    if (fSwingDelay < 0.0f || fSwingDelay > 5.0f)
        return Constants::OBJECT_INVALID;
    if (pSource->GetRangeWeaponEquipped())
        return Constants::OBJECT_INVALID;

    const bool bCached = (s_AfterimageSource == pSource->m_idSelf && !s_AfterimageData.empty());
    const std::vector<uint8_t> data = bCached ? s_AfterimageData : SerializeAfterimage(pSource);

    // --- build it, and keep it out of the world
    auto *pGhost = Utils::AsNWSCreature(Utils::DeserializeGameObject(data));

    if (!pGhost)
    {
        LOG_WARNING("CreateAfterimageGhost: could not deserialize a ghost of %x (%d bytes, %s)", pSource->m_idSelf, (int)data.size(), bCached ? "cached" : "fresh");
        return Constants::OBJECT_INVALID;
    }

    pServer->GetServerAIMaster()->RemoveObject(pGhost);

    pGhost->m_nCurrentHitPoints = pGhost->GetMaxHitPoints();
    pGhost->m_nUiDiscoveryMask = 0;
    pGhost->m_bLootable = false;

    CExoString sSetPiece("IS_SET_PIECE");
    CExoString sVfx("IS_VFX");
    pGhost->m_ScriptVars.SetInt(sSetPiece, 1);
    pGhost->m_ScriptVars.SetInt(sVfx, 1);

    if (auto *pFaction = pServer->m_pcExoAppInternal->m_pFactionManager->GetFaction(nFaction))
        pFaction->AddMember(pGhost->m_idSelf);

    // The area by id only, and the place by its fields: SetPosition and
    // AddToArea would file it in the area.
    auto *pTarget = Utils::AsNWSObject(Utils::GetGameObject(oidTarget));
    const float fRadians = fFacing * (float)M_PI / 180.0f;
    Vector vFacing{std::cos(fRadians), std::sin(fRadians), 0.0f};

    if (pTarget)
    {
        const float dx = pTarget->m_vPosition.x - x;
        const float dy = pTarget->m_vPosition.y - y;
        const float fGap = std::sqrt(dx * dx + dy * dy);

        if (fGap > 0.05f)
            vFacing = Vector{dx / fGap, dy / fGap, 0.0f};
    }

    pGhost->SetArea(pArea);
    pGhost->m_vPosition = Vector{x, y, z};
    pGhost->SetOrientation(vFacing);

    // --- dress it. VFX_DUR_INVISIBILITY goes straight into the list an
    // update sends, where an effect of it would end up: with no effect there
    // is no effect script, and nothing to expire.
    pGhost->AddLoopingVisualEffect(6 /*VFX_DUR_INVISIBILITY*/, pSource->m_idSelf, 0, ObjectVisualTransformData());

    // The head the source is drawn with. SetDisplayedHead writes only a
    // creature's appearance, and the snapshot holds the head in its stats.
    pGhost->m_cAppearance.m_nHeadVariation = pSource->m_cAppearance.m_nHeadVariation;

    if (fAnimationSpeed > 0.0f && fAnimationSpeed != 1.0f)
    {
        if (!pGhost->m_pVisualTransformData)
            pGhost->m_pVisualTransformData = new ObjectVisualTransformData();
        pGhost->m_pVisualTransformData->m_scopes[0].m_animationSpeed = LerpFloat(fAnimationSpeed);
    }

    // --- the swing: one attack in the round, a miss, and the animation that
    // has the writer send it. The hand is the engine's own choice for a first
    // attack (CNWSCombatRound::GetWeaponAttackType): 1 with something in the
    // right hand, 7 unarmed. nReaction is what the target is shown doing,
    // Animation::Ready for nothing; the engine pauses a target's round for a
    // reaction, and nothing does here.
    if (auto *pRound = pGhost->m_pcCombatRound)
    {
        auto *pAttack = pRound->GetAttack(0);
        const bool bReact = pTarget && nReaction != Constants::Animation::Ready;

        pAttack->ClearAttackData();
        pAttack->m_nAttackGroup = 1;
        pAttack->m_nAnimationLength = (uint16_t)nSwingMs;
        pAttack->m_oidReactObject = pTarget ? oidTarget : Constants::OBJECT_INVALID;
        pAttack->m_nReactionDelay = 0;
        pAttack->m_nReactionAnimation = (uint16_t)(bReact ? nReaction : Constants::Animation::Ready);
        pAttack->m_nReactionAnimationLength = (uint16_t)(bReact ? nSwingMs : 0);
        pAttack->m_nWeaponAttackType = (pGhost->m_pInventory && pGhost->m_pInventory->GetItemInSlot(Constants::EquipmentSlot::RightHand)) ? 1 : 7;
        pAttack->m_bRangedAttack = false;
        pAttack->m_bKillingBlow = false;
        pAttack->m_nAttackResult = 4;   // a miss
        pAttack->m_nAttackType = 0;

        pRound->m_nCurrentAttack = 1;
    }

    // Swinging now, it is shown with the attack; else at the ready, and the
    // attack goes out when its time comes.
    const bool bSwingNow = fSwingDelay <= 0.0f;
    pGhost->m_nAnimation = bSwingNow ? Constants::Animation::Attack : Constants::Animation::Ready;

    // --- show it, and set its swing and its end
    uint32_t nBytes = 0;
    const int32_t nViewers = ShowAfterimageGhost(pGhost, pSource, &nBytes);
    const auto tNow = std::chrono::steady_clock::now();
    const auto tSwing = tNow + std::chrono::milliseconds((int64_t)(fSwingDelay * 1000.0f));

    // One nobody was shown has nothing to last for, nor to swing.
    s_AfterimageGhosts.push_back({pGhost->m_idSelf, tSwing,
        nViewers ? tSwing + std::chrono::milliseconds((int64_t)(fLifetime * 1000.0f)) : tNow,
        bSwingNow || !nViewers});

    LOG_DEBUG("CreateAfterimageGhost: %x of %x shown to %d (%u bytes), target %x", pGhost->m_idSelf, pSource->m_idSelf, nViewers, nBytes, oidTarget);

    return pGhost->m_idSelf;
}

// Ghosts whose swing is due swing. Ghosts whose time is up: off every client,
// out of their area by id, so that the destroy event signals no area exit,
// and destroyed by that event, in this frame's events.
static Hooks::Hook s_AfterimageGhostFrameHook = Hooks::HookFunction(&CServerAIMaster::UpdateState,
    +[](CServerAIMaster *pAIMaster) -> void
    {
        if (!s_AfterimageGhosts.empty())
        {
            const auto tNow = std::chrono::steady_clock::now();

            for (size_t i = 0; i < s_AfterimageGhosts.size(); )
            {
                auto &ghost = s_AfterimageGhosts[i];

                if (!ghost.bSwung && tNow >= ghost.tSwing)
                {
                    ghost.bSwung = true;

                    if (auto *pGhost = Utils::AsNWSCreature(Utils::GetGameObject(ghost.oidGhost)))
                    {
                        pGhost->m_nAnimation = Constants::Animation::Attack;
                        UpdateAfterimageGhost(pGhost);
                    }
                }

                if (tNow < ghost.tUntil)
                {
                    i++;
                    continue;
                }

                if (auto *pGhost = Utils::AsNWSCreature(Utils::GetGameObject(s_AfterimageGhosts[i].oidGhost)))
                {
                    HideAfterimageGhost(pGhost->m_idSelf);
                    pGhost->SetArea(nullptr);
                    pAIMaster->AddEventDeltaTime(0, 0, pGhost->m_idSelf, pGhost->m_idSelf, Constants::AIMasterEvent::DestroyObject);
                }

                s_AfterimageGhosts[i] = s_AfterimageGhosts.back();
                s_AfterimageGhosts.pop_back();
            }
        }

        s_AfterimageGhostFrameHook->CallOriginal<void>(pAIMaster);
    }, Hooks::Order::Early);


// ---------------------------------------------------------------------------
// Forced walk
// ---------------------------------------------------------------------------
//
// Stands in for NWNX_Player_SetAlwaysWalk, which is broken in a way that
// matters here. Both write the same engine flag, CNWSCreature::m_bForcedWalk,
// which is what stops a creature running. The engine only ever sets that flag
// from CNWSEffectListHandler::OnApplyLimitMovementSpeed and clears it from
// OnRemoveLimitMovementSpeed, keyed on effect true-type 59,
// EFFECT_MOVEMENT_SPEED_DECREASE -- the engine's own numbering, not the
// EFFECT_TYPE_* constant of that name in nwscript.nss.
//
// That single effect is also how the engine expresses stealth, Slow and
// encumbrance. CNWSCreature::SetStealthMode calls ComputeModifiedMovementRate,
// which sums the detect-mode, stealth and encumbrance ruleset penalties and
// applies one type-59 effect for the total. So an override that clears
// m_bForcedWalk has to first ask whether one of those is holding it.
//
// Upstream tries to, with a std::bsearch over m_appliedEffects whose comparator
// casts its arguments straight to CGameEffect*. The list holds CGameEffect*, so
// what the comparator is handed is CGameEffect**, and reading ->m_nType off
// that reads two bytes out of the pointer slot rather than out of the effect --
// for the search key and for every element. It has never matched anything. The
// symptom players saw was that toggling Force Walk off while sneaking cleared
// the stealth walk lock along with their own, letting them run while hidden.
//
// Deliberately kept here rather than fixed in Plugins/Player: that is upstream's
// file and the fix would be lost at the next canon merge. pw_sp_forcewalk.nss
// and pw_mod_enter.nss call this instead, and nothing in the module calls the
// Player version any more, so only one of the two OnRemoveLimitMovementSpeed
// hooks is ever installed.
//
// Engine behaviour above was read from the 8193.37 disassembly, 2026-09-22, not
// inferred: m_bForcedWalk (offset 0x764) is written in exactly two places, both
// in CNWSEffectListHandler, and ComputeModifiedMovementRate's tail applies
// EFFECT_MOVEMENT_SPEED_DECREASE with SetInteger(0, 1).

constexpr uint16_t RH_EFFECT_MOVEMENT_SPEED_DECREASE = 59;

// Creatures whose walk we are forcing. Deliberately not the persistent nwnx
// object variable upstream marks them with: m_bForcedWalk is per-session state,
// and a marker that outlives the session can only ever disagree with it. The
// player's *preference* is module state -- the PC local IS_FORCE_WALK_ON, which
// pw_mod_enter re-pushes on login. A set lookup is also far cheaper than
// POS::Get, which allocates object storage on a miss and copies the object's
// entire int map on a hit; that matters in a hook which fires for every
// creature in the world, not just players.
static std::unordered_set<ObjectID> s_ForcedWalk;

static bool RH_HasMovementLimitEffect(CNWSObject *pObject)
{
    auto &effects = pObject->m_appliedEffects;

    for (int32_t i = 0; i < effects.num; i++)
    {
        if (!effects.element[i]) continue;

        const uint16_t nType = effects.element[i]->m_nType;

        // The list is kept sorted ascending by type, which is what lets the
        // engine's own loop in OnRemoveLimitMovementSpeed stop early as well.
        if (nType > RH_EFFECT_MOVEMENT_SPEED_DECREASE) break;
        if (nType == RH_EFFECT_MOVEMENT_SPEED_DECREASE) return true;
    }

    return false;
}

// Without this, any other movement limit expiring takes our override with it:
// the engine recomputes the flag from the effects that remain and knows nothing
// about us. Sneaking and then unsneaking with Force Walk on was enough to do it.
static Hooks::Hook s_OnRemoveLimitMovementSpeedHook =
    Hooks::HookFunction(&CNWSEffectListHandler::OnRemoveLimitMovementSpeed,
    +[](CNWSEffectListHandler *pThis, CNWSObject *pObject, CGameEffect *pEffect) -> int32_t
    {
        auto it = s_ForcedWalk.find(pObject->m_idSelf);

        if (it != s_ForcedWalk.end())
        {
            auto *pCreature = Utils::AsNWSCreature(pObject);

            // Still the player we set it on, so hold the flag.
            if (pCreature && pCreature->m_bPlayerCharacter)
                return 1;

            // The object id has been recycled onto something else since that
            // player left. Drop the stale entry and let the engine have its way.
            s_ForcedWalk.erase(it);
        }

        return s_OnRemoveLimitMovementSpeedHook->CallOriginal<int32_t>(pThis, pObject, pEffect);
    }, Hooks::Order::Late);

NWNX_EXPORT ArgumentStack SetAlwaysWalk(ArgumentStack&& args)
{
    auto *pCreature = Utils::AsNWSCreature(Utils::GetGameObject(args.extract<ObjectID>()));
    const auto bWalk = args.extract<int32_t>();

    if (!pCreature) return {};

    if (bWalk)
    {
        s_ForcedWalk.insert(pCreature->m_idSelf);
        pCreature->m_bForcedWalk = true;
        return {};
    }

    s_ForcedWalk.erase(pCreature->m_idSelf);

    // Hand the flag back to whatever else is holding it, if anything is.
    pCreature->m_bForcedWalk = RH_HasMovementLimitEffect(pCreature);

    // Encumbrance reaches m_bForcedWalk through a type-59 effect like everything
    // else, so the scan above has normally already caught it. Kept because it is
    // the one source with a state field of its own to consult, and re-deriving
    // it costs nothing on a path that runs once per button press.
    if (!pCreature->m_bForcedWalk)
    {
        pCreature->UpdateEncumbranceState(false);
        pCreature->m_bForcedWalk = (pCreature->m_nEncumbranceState != 0);
    }

    return {};
}

// ---- PackEffect without the leak ----
//
// Stands in for NWNX_Effect_PackEffect, which loses two effects on every call
// for an effect with no links. Its ResolvePack (Plugins/Effect/Effect.cpp) pops
// both link effects off the argument stack and keeps each only when its
// bLink*Valid flag is set; one it does not keep is never freed. And one is
// always there to drop: the script's NWNX_EffectUnpacked always carries both
// links, and for an unlinked effect UnpackEffect hands back null ones, which
// NWNXPopEffect turns into empty default effects. Pushing those back gives
// NWNX a fresh copy of each, and both were lost.
//
// Measured on dev 2026-12-22 with malloc's in-use bytes: about 675 bytes a
// call, two 288-byte CGameEffects and their 48-byte integer arrays, and
// nothing with this version. On prod 68,794 such empty effects were still
// allocated from 3.5 hours of play, a quarter of the heap grown in that time,
// and the server ran out of memory every five days: the module unpacks and
// repacks an effect to change one field of it (pw_inc_effect's
// SetEffectInteger and the rest). Upstream's code is unchanged as of
// 2026-12-20.
//
// Upstream's ResolvePack with bReplace false, field for field and in the same
// order, so the script side is NWNX_Effect's own __NWNX_Effect_ResolvePack.
// Only what happens to an unused link differs.
NWNX_EXPORT ArgumentStack PackEffect(ArgumentStack&& args)
{
    CGameEffect *eff = new CGameEffect(true);

    eff->m_nItemPropertySourceId = std::stoull(args.extract<std::string>());

    eff->m_sCustomTag = args.extract<std::string>().c_str();

    eff->m_vParamVector[1] = args.extract<Vector>();
    eff->m_vParamVector[0] = args.extract<Vector>();

    eff->m_oidParamObjectID[3] = args.extract<ObjectID>();
    eff->m_oidParamObjectID[2] = args.extract<ObjectID>();
    eff->m_oidParamObjectID[1] = args.extract<ObjectID>();
    eff->m_oidParamObjectID[0] = args.extract<ObjectID>();

    eff->m_sParamString[5] = args.extract<std::string>().c_str();
    eff->m_sParamString[4] = args.extract<std::string>().c_str();
    eff->m_sParamString[3] = args.extract<std::string>().c_str();
    eff->m_sParamString[2] = args.extract<std::string>().c_str();
    eff->m_sParamString[1] = args.extract<std::string>().c_str();
    eff->m_sParamString[0] = args.extract<std::string>().c_str();

    eff->m_nParamFloat[3] = args.extract<float>();
    eff->m_nParamFloat[2] = args.extract<float>();
    eff->m_nParamFloat[1] = args.extract<float>();
    eff->m_nParamFloat[0] = args.extract<float>();

    eff->SetNumIntegers(8); // allocate array
    eff->m_nParamInteger[7] = args.extract<int32_t>();
    eff->m_nParamInteger[6] = args.extract<int32_t>();
    eff->m_nParamInteger[5] = args.extract<int32_t>();
    eff->m_nParamInteger[4] = args.extract<int32_t>();
    eff->m_nParamInteger[3] = args.extract<int32_t>();
    eff->m_nParamInteger[2] = args.extract<int32_t>();
    eff->m_nParamInteger[1] = args.extract<int32_t>();
    eff->m_nParamInteger[0] = args.extract<int32_t>();
    // Overwrite num integers from 8
    eff->m_nNumIntegers = args.extract<int32_t>();

    // Each link popped here is the VM's own copy, handed over to NWNX: kept,
    // it becomes the new effect's, and is freed with it; not kept, it is
    // freed now. Upstream's version stops at the first half.
    auto bRightLinkValid = args.extract<int32_t>();
    auto *pRightLink = args.extract<CGameEffect*>();
    if (bRightLinkValid)
        eff->m_pLinkRight = pRightLink;
    else
    {
        eff->m_pLinkRight = nullptr;
        Utils::DestroyGameEffect(pRightLink);
    }

    auto bLeftLinkValid = args.extract<int32_t>();
    auto *pLeftLink = args.extract<CGameEffect*>();
    if (bLeftLinkValid)
        eff->m_pLinkLeft = pLeftLink;
    else
    {
        eff->m_pLinkLeft = nullptr;
        Utils::DestroyGameEffect(pLeftLink);
    }

    eff->m_nCasterLevel       = args.extract<int32_t>();
    eff->m_bShowIcon          = args.extract<int32_t>();
    eff->m_bExpose            = args.extract<int32_t>();
    eff->m_nSpellId           = args.extract<int32_t>();
    eff->m_oidCreator         = args.extract<ObjectID>();
    eff->m_nExpiryTimeOfDay   = args.extract<int32_t>();
    eff->m_nExpiryCalendarDay = args.extract<int32_t>();
    eff->m_fDuration          = args.extract<float>();
    eff->m_nSubType           = args.extract<int32_t>();
    eff->m_nType              = args.extract<int32_t>();

    if (bLeftLinkValid || bRightLinkValid)
        eff->UpdateLinked();

    return eff;
}

// 1, for the script side to learn once a load that this build has PackEffect
// above, and to call NWNX_Effect's where it does not.
NWNX_EXPORT ArgumentStack GetPackEffectSupported(ArgumentStack&&)
{
    return 1;
}

// ---- Read-only inventories of other creatures ----
//
// A player's "other inventory" panel (CNWSPlayer::m_pOtherInventoryGUI) exists
// so they can manage a henchman's pack, and the engine trusts it completely:
// for any item whose possessor is that panel's owner, it carries out the
// player's request on the owner's behalf. Read from the decompilation, 8193.37:
//
//   HandlePlayerToServerInventoryMessage   equip onto the owner (minor 1), and
//                                          move/unequip out of the owner's
//                                          inventory into any repository,
//                                          the player's own included (minor 7)
//   HandlePlayerToServerInputMessage       split and merge the owner's stacks
//   HandlePlayerToServerGroupInputMessage  the same, as a group input
//   HandlePlayerToServerStoreMessage       RequestSell sells the owner's items
//                                          for the player's gold; RequestBuy
//                                          buys into the owner's inventory
//
// None of those ask whether the player is a DM, or whether the owner is an
// associate of theirs -- and nothing restricts who the owner can be. The
// client sets it itself with GuiInventory minor 1 (any object id, no checks),
// and NWNX_Player_OpenInventory sets it to anyone. So opening another PC's
// inventory to let a player LOOK, which is what /search does, also let them
// take everything that is not cursed.
//
// The fix: while a non-DM's panel shows anyone other than their own body, the
// creature they drive, or an associate of either, any message on those four
// handlers that names that owner -- or an item the owner carries, bags
// included -- is refused before the engine reads it: the message is consumed
// and, for the inventory minors, the matching cancel is sent so the client
// drops the item back where it was. Store messages are refused outright while
// such a panel is open, since selling is the one path whose layout was not
// worth guessing at and nobody needs a merchant mid-search.
//
// DISPROVED, 2026-09-23: the first version faked the panel closed for the
// length of each handler instead (open 0, owner OBJECT_INVALID), on the theory
// that every trust check would then fail the way it does with no panel open.
// Tested in game, the searcher could still rearrange the target's pack and drag
// items out of it into their own. With the owner blanked, Unequip (minor 7)
// does not refuse a stranger's item; it takes its OTHER branch and queues the
// move on the searcher's own creature, with the target's item, and nothing on
// that path checks whose the item is. Blanking rerouted the theft rather than
// stopping it, so do not go back to it.
//
// Input and group input only refuse the owner's ITEMS, never the owner
// themselves: those messages also carry the creature being attacked, cast on,
// or healed, and a search must not stop anyone doing any of that to the person
// being searched. UseObject on a container is let through too -- it is how the
// client opens a bag inside the other panel, through AIActionUseObject and
// CNWSItem::OpenInventory, and a bag's contents are part of what is on show.
// Inventory messages refuse the owner as well, since there it can only be a
// destination repository, i.e. an item being planted on them.
//
// Peeked fields: the first three DWORDs of the message, as object ids -- the
// item, then the destination or target, in every item message these handlers
// take (Equip: item, creature, slot; Unequip and RepositoryMove: item,
// repository, x, y; split: item, count). A field that is not an object id is
// vanishingly unlikely to equal one of the owner's items, and even then the
// only cost is one refused input while a search is open.
//
// Hooked at Latest so NWNX_Events' Early hooks, and the module scripts they
// run, still see every message as sent.

static bool GetIsTrustedOtherInventoryOwner(CNWSPlayer *pPlayer, ObjectID oidOwner)
{
    if (oidOwner == Constants::OBJECT_INVALID)
        return true;

    if (pPlayer->GetIsDM())
        return true;

    // Their own body while driving something else, and whatever they drive.
    if (oidOwner == pPlayer->m_oidNWSObject || oidOwner == pPlayer->m_oidPCObject)
        return true;

    auto *pOwner = Utils::AsNWSCreature(Utils::GetGameObject(oidOwner));
    if (!pOwner)
        return false;

    return pOwner->m_oidMaster != Constants::OBJECT_INVALID &&
           (pOwner->m_oidMaster == pPlayer->m_oidNWSObject || pOwner->m_oidMaster == pPlayer->m_oidPCObject);
}

// The owner of oPlayer's other-inventory panel when it is open on someone
// they have no business handling, or OBJECT_INVALID.
static ObjectID GetUntrustedOtherInventoryOwner(CNWSPlayer *pPlayer)
{
    if (!pPlayer || !pPlayer->m_pOtherInventoryGUI || !pPlayer->m_pOtherInventoryGUI->m_bGuiInventoryOpen)
        return Constants::OBJECT_INVALID;

    const ObjectID oidOwner = pPlayer->m_pOtherInventoryGUI->m_oidInventoryOwner;

    return GetIsTrustedOtherInventoryOwner(pPlayer, oidOwner) ? Constants::OBJECT_INVALID : oidOwner;
}

// Utils::PeekMessage without the bounds check it does not do. Masked the way
// NWNX_Events masks the ids it peeks.
static bool PeekMessageObjectID(CNWSMessage *pMessage, int32_t offset, ObjectID &oid)
{
    if (!pMessage || !pMessage->m_pnReadBuffer ||
        pMessage->m_nReadBufferPtr + offset + sizeof(ObjectID) > pMessage->m_nReadBufferSize)
        return false;

    oid = Utils::PeekMessage<ObjectID>(pMessage, offset) & 0x7FFFFFFF;
    return true;
}

static bool GetIsOwnerOrOwnersItem(ObjectID oid, ObjectID oidOwner, bool bOwnerItself)
{
    if (oid == oidOwner)
        return bOwnerItself;

    auto *pItem = Utils::AsNWSItem(Utils::GetGameObject(oid));
    if (!pItem)
        return false;

    ObjectID oidHolder = pItem->m_oidPossessor;
    if (auto *pBag = Utils::AsNWSItem(Utils::GetGameObject(oidHolder)))
        oidHolder = pBag->m_oidPossessor;

    return oidHolder == oidOwner;
}

static bool GetMessageTouchesOwner(CNWSMessage *pMessage, ObjectID oidOwner, bool bOwnerItself)
{
    for (int32_t offset = 0; offset <= 8; offset += 4)
    {
        ObjectID oid;
        if (PeekMessageObjectID(pMessage, offset, oid) && GetIsOwnerOrOwnersItem(oid, oidOwner, bOwnerItself))
            return true;
    }

    return false;
}

static bool GetIsContainerItem(ObjectID oid)
{
    auto *pItem = Utils::AsNWSItem(Utils::GetGameObject(oid));
    return pItem && pItem->m_pItemRepository;
}

static void RefuseOtherInventoryMessage(CNWSPlayer *pPlayer)
{
    Utils::ClearReadMessage();

    if (auto *pCreature = Utils::AsNWSCreature(Utils::GetGameObject(pPlayer->m_oidNWSObject)))
        pCreature->SendFeedbackString("You can look, but not handle anything.");
}

static Hooks::Hook s_ReadOnlyInventoryMessageHook = Hooks::HookFunction(&CNWSMessage::HandlePlayerToServerInventoryMessage,
    +[](CNWSMessage *pThis, CNWSPlayer *pPlayer, uint8_t nMinor) -> int32_t
    {
        const ObjectID oidOwner = GetUntrustedOtherInventoryOwner(pPlayer);

        if (oidOwner == Constants::OBJECT_INVALID || !GetMessageTouchesOwner(pThis, oidOwner, true))
            return s_ReadOnlyInventoryMessageHook->CallOriginal<int32_t>(pThis, pPlayer, nMinor);

        ObjectID oidItem = Constants::OBJECT_INVALID;
        PeekMessageObjectID(pThis, 0, oidItem);

        uint32_t nSlot = 0;
        if (pThis->m_nReadBufferPtr + 12 <= pThis->m_nReadBufferSize)
            nSlot = Utils::PeekMessage<uint32_t>(pThis, 8);

        RefuseOtherInventoryMessage(pPlayer);

        using namespace Constants::MessageInventoryMinor;
        switch (nMinor)
        {
            case Equip:          pThis->SendServerToPlayerInventory_EquipCancel(pPlayer->m_nPlayerID, oidItem, nSlot); break;
            case Drop:           pThis->SendServerToPlayerInventory_DropCancel(pPlayer->m_nPlayerID, oidItem);         break;
            case Pickup:         pThis->SendServerToPlayerInventory_PickupCancel(pPlayer->m_nPlayerID, oidItem);       break;
            case Unequip:        pThis->SendServerToPlayerInventory_UnequipCancel(pPlayer->m_nPlayerID, oidItem);      break;
            case RepositoryMove: pThis->SendServerToPlayerInventory_RepositoryMoveCancel(pPlayer->m_nPlayerID, oidItem); break;
            default: break;
        }

        return true;
    }, Hooks::Order::Latest);

static Hooks::Hook s_ReadOnlyInputMessageHook = Hooks::HookFunction(&CNWSMessage::HandlePlayerToServerInputMessage,
    +[](CNWSMessage *pThis, CNWSPlayer *pPlayer, uint8_t nMinor) -> int32_t
    {
        const ObjectID oidOwner = GetUntrustedOtherInventoryOwner(pPlayer);

        if (oidOwner != Constants::OBJECT_INVALID && GetMessageTouchesOwner(pThis, oidOwner, false))
        {
            ObjectID oidObject;
            const bool bOpeningBag = nMinor == Constants::MessageInputMinor::UseObject &&
                                     PeekMessageObjectID(pThis, 0, oidObject) && GetIsContainerItem(oidObject);

            if (!bOpeningBag)
            {
                RefuseOtherInventoryMessage(pPlayer);
                return true;
            }
        }

        return s_ReadOnlyInputMessageHook->CallOriginal<int32_t>(pThis, pPlayer, nMinor);
    }, Hooks::Order::Latest);

static Hooks::Hook s_ReadOnlyGroupInputMessageHook = Hooks::HookFunction(&CNWSMessage::HandlePlayerToServerGroupInputMessage,
    +[](CNWSMessage *pThis, CNWSPlayer *pPlayer, uint8_t nMinor) -> int32_t
    {
        const ObjectID oidOwner = GetUntrustedOtherInventoryOwner(pPlayer);

        if (oidOwner != Constants::OBJECT_INVALID && GetMessageTouchesOwner(pThis, oidOwner, false))
        {
            RefuseOtherInventoryMessage(pPlayer);
            return true;
        }

        return s_ReadOnlyGroupInputMessageHook->CallOriginal<int32_t>(pThis, pPlayer, nMinor);
    }, Hooks::Order::Latest);

static Hooks::Hook s_ReadOnlyStoreMessageHook = Hooks::HookFunction(&CNWSMessage::HandlePlayerToServerStoreMessage,
    +[](CNWSMessage *pThis, CNWSPlayer *pPlayer, uint8_t nMinor) -> int32_t
    {
        if (GetUntrustedOtherInventoryOwner(pPlayer) != Constants::OBJECT_INVALID)
        {
            RefuseOtherInventoryMessage(pPlayer);
            return true;
        }

        return s_ReadOnlyStoreMessageHook->CallOriginal<int32_t>(pThis, pPlayer, nMinor);
    }, Hooks::Order::Latest);

// Whose inventory oPlayer's other-inventory panel is showing, or
// OBJECT_INVALID if it is closed. The module polls this to close a /search
// view when the two separate, and to stop polling once the searcher has
// closed it themselves.
NWNX_EXPORT ArgumentStack GetOtherInventoryOwner(ArgumentStack&& args)
{
    ObjectID oidOwner = Constants::OBJECT_INVALID;

    if (auto *pPlayer = Utils::PopPlayer(args))
    {
        if (auto *pGUI = pPlayer->m_pOtherInventoryGUI; pGUI && pGUI->m_bGuiInventoryOpen)
            oidOwner = pGUI->m_oidInventoryOwner;
    }

    return oidOwner;
}

// ---- Items concealed from one viewer ----
//
// /hideitem lets a character keep an item out of a /search, and the searcher
// only sees it if they win a roll-off for it. The search view is the engine's
// own other-inventory panel, so hiding has to happen in what the engine
// streams to that one client.
//
// Every item in that panel -- the backpack (update list 1) and a bag opened
// inside it (list 0) -- reaches the client through
// CNWSMessage::WriteRepositoryUpdate. It walks the repository's item list
// from the tail with GetPrev and diffs it against a per-viewer, per-panel
// "last sent" list (CNWSPlayerLUOInventory), sending A(dd) for anything new
// and D(elete) for anything gone. So for the length of one call for one
// viewer, the concealed items' nodes are taken out of the list; the diff never
// adds them, and deletes them if an earlier update had sent them. The nodes
// are relinked in reverse order the moment the call returns -- the same node
// objects, with their own pPrev/pNext never touched, so the list comes back
// exactly as it was. Nothing else runs in between; the server is single
// threaded here.
//
// Only lists 0 and 1, and only repositories owned by the registered owner or
// by a bag that owner is carrying. The other caller is the barter window
// (list 2), and an item hidden from a search must never be hidden from
// someone about to accept it in a trade. The viewer's own inventory is not
// the owner's, so an item that somehow changes hands stays visible to its
// new holder.
//
// Registered per viewer by the module when a search opens and cleared when
// it closes; with nothing registered the hook returns straight away.

struct ConcealedItems
{
    ObjectID oidOwner = Constants::OBJECT_INVALID;
    std::unordered_set<ObjectID> items;
};

static std::unordered_map<ObjectID, ConcealedItems> s_ConcealedItems;

static const ConcealedItems *FindConcealedItems(CNWSPlayer *pPlayer)
{
    if (s_ConcealedItems.empty() || !pPlayer)
        return nullptr;

    auto it = s_ConcealedItems.find(pPlayer->m_oidNWSObject);
    if (it == s_ConcealedItems.end())
        it = s_ConcealedItems.find(pPlayer->m_oidPCObject);

    return (it == s_ConcealedItems.end() || it->second.items.empty()) ? nullptr : &it->second;
}

static bool GetIsRepositoryOfOwner(CItemRepository *pRepository, ObjectID oidOwner)
{
    if (pRepository->m_oidParent == oidOwner)
        return true;

    auto *pBag = Utils::AsNWSItem(Utils::GetGameObject(pRepository->m_oidParent));
    return pBag && pBag->m_oidPossessor == oidOwner;
}

static Hooks::Hook s_ConcealWriteRepositoryUpdateHook = Hooks::HookFunction(&CNWSMessage::WriteRepositoryUpdate,
    +[](CNWSMessage *pThis, CNWSPlayer *pPlayer, CNWSObject *pPlayerGameObject, CItemRepository *pRepository,
        CNWSPlayerLUOInventory *pLastUpdateInventory, uint8_t nLastUpdateList, char cGuiElementByte,
        uint8_t nCurrentPanel) -> void
    {
        auto CallOriginal = [&]()
        {
            s_ConcealWriteRepositoryUpdateHook->CallOriginal<void>(pThis, pPlayer, pPlayerGameObject, pRepository,
                pLastUpdateInventory, nLastUpdateList, cGuiElementByte, nCurrentPanel);
        };

        const auto *pConcealed = FindConcealedItems(pPlayer);

        if (!pConcealed || nLastUpdateList > 1 || !pRepository ||
            !GetIsRepositoryOfOwner(pRepository, pConcealed->oidOwner))
        {
            CallOriginal();
            return;
        }

        auto *pList = pRepository->m_oidItems.m_pcExoLinkedListInternal;
        std::vector<CExoLinkedListNode*> unlinked;

        for (auto *pNode = pList->pHead; pNode; )
        {
            auto *pNext = pNode->pNext;
            auto *pOid  = static_cast<ObjectID*>(pNode->pObject);

            if (pOid && pConcealed->items.count(*pOid))
            {
                if (pNode->pPrev) pNode->pPrev->pNext = pNode->pNext; else pList->pHead = pNode->pNext;
                if (pNode->pNext) pNode->pNext->pPrev = pNode->pPrev; else pList->pTail = pNode->pPrev;
                pList->m_nCount--;
                unlinked.push_back(pNode);
            }

            pNode = pNext;
        }

        CallOriginal();

        for (auto it = unlinked.rbegin(); it != unlinked.rend(); ++it)
        {
            auto *pNode = *it;
            if (pNode->pPrev) pNode->pPrev->pNext = pNode; else pList->pHead = pNode;
            if (pNode->pNext) pNode->pNext->pPrev = pNode; else pList->pTail = pNode;
            pList->m_nCount++;
        }
    }, Hooks::Order::Latest);

// Hide oItem, which oOwner is carrying, from oViewer's view of oOwner's
// inventory. Registering against a different owner drops what was registered
// for the last one.
NWNX_EXPORT ArgumentStack ConcealItemFromViewer(ArgumentStack&& args)
{
    const auto oidViewer = args.extract<ObjectID>();
    const auto oidOwner  = args.extract<ObjectID>();
    const auto oidItem   = args.extract<ObjectID>();

    if (oidViewer == Constants::OBJECT_INVALID || oidOwner == Constants::OBJECT_INVALID || oidItem == Constants::OBJECT_INVALID)
        return {};

    auto &entry = s_ConcealedItems[oidViewer];

    if (entry.oidOwner != oidOwner)
    {
        entry.oidOwner = oidOwner;
        entry.items.clear();
    }

    entry.items.insert(oidItem);

    return {};
}

NWNX_EXPORT ArgumentStack ClearConcealedItems(ArgumentStack&& args)
{
    s_ConcealedItems.erase(args.extract<ObjectID>());

    return {};
}

// Whether oItem is registered as concealed from oViewer. The module checks one
// registration with this before opening a search view, so a server on a build
// without concealment refuses the search instead of showing hidden items.
NWNX_EXPORT ArgumentStack GetIsItemConcealedFrom(ArgumentStack&& args)
{
    const auto oidViewer = args.extract<ObjectID>();
    const auto oidItem   = args.extract<ObjectID>();

    auto it = s_ConcealedItems.find(oidViewer);

    return (int32_t)(it != s_ConcealedItems.end() && it->second.items.count(oidItem) != 0);
}

// ---- An animation played for one player alone ----
//
// A pickpocket's steal plays for the thief, for the victim only if they
// notice it, and later for a bystander only if they do (the module's
// pw_inc_pickpock). The creature itself plays nothing: what one player is
// sent of it is overridden instead.
//
// An object update carries a creature's animation as state, not as an event.
// For each player and object, CNWSMessage::ComputeUpdateRequired diffs the
// object's m_nAnimation and m_fAnimSpeed against that player's
// CLastUpdateObject (what their client was last told of it),
// WriteGameObjUpdate_UpdateObject writes the object's fields, and
// StoreValuesInLastUpdateObject and UpdateLastUpdateObject copy them into the
// LUO. So for a player with an override on a creature, all four run with the
// creature's animation and speed swapped for the override's, put back the
// moment each returns (the Rename plugin swaps a name around the write the
// same way). The change is seen, sent, and recorded for that player alone.
//
// The recorders count as much as the diff. With only the diff and the write
// swapped, the LUO took the creature's real animation while the client had
// been sent the override, so the two disagreed ever after, and every later
// update to that player sent the animation again: the thief saw the first
// frames of one replayed each time anything else about them changed, three
// times over a lift (the purse coming in, its worn effect going on), once
// over a failure (2026-11-07).
//
// Only the diff decides that an override has run out (bExpire), and the
// others go by what it decided, so all four agree within one update. Once one
// runs out, the creature's real animation differs from what that player was
// last told, and goes out to them, and is recorded, as ever.
//
// A player who first sees the creature during an override is sent its real
// animation, as a new LUO is built without these calls.

struct AnimationOverride
{
    int32_t nAnimation;
    float fSpeed;
    std::chrono::steady_clock::time_point tUntil;
};

static std::unordered_map<ObjectID, std::unordered_map<ObjectID, AnimationOverride>> s_AnimationOverrides;   // player -> creature

static const AnimationOverride *FindAnimationOverride(CNWSPlayer *pPlayer, CNWSObject *pObject, bool bExpire)
{
    if (s_AnimationOverrides.empty() || !pPlayer || !pObject)
        return nullptr;

    auto it = s_AnimationOverrides.find(pPlayer->m_oidNWSObject);
    if (it == s_AnimationOverrides.end())
        it = s_AnimationOverrides.find(pPlayer->m_oidPCObject);
    if (it == s_AnimationOverrides.end())
        return nullptr;

    auto jt = it->second.find(pObject->m_idSelf);
    if (jt == it->second.end())
        return nullptr;

    // Run out: forgotten, so the real animation goes out on this diff.
    if (bExpire && std::chrono::steady_clock::now() >= jt->second.tUntil)
    {
        it->second.erase(jt);
        if (it->second.empty())
            s_AnimationOverrides.erase(it);
        return nullptr;
    }

    return &jt->second;
}

// Runs fn with pObject's animation and speed swapped for pOverride's.
template <typename Fn>
static auto WithAnimationOverride(CNWSObject *pObject, const AnimationOverride *pOverride, Fn fn)
{
    const auto nAnimation = pObject->m_nAnimation;
    const auto fSpeed     = pObject->m_fAnimSpeed;
    pObject->m_nAnimation = pOverride->nAnimation;
    pObject->m_fAnimSpeed = pOverride->fSpeed;
    auto result = fn();
    pObject->m_nAnimation = nAnimation;
    pObject->m_fAnimSpeed = fSpeed;
    return result;
}

static Hooks::Hook s_AnimationOverrideComputeHook = Hooks::HookFunction(&CNWSMessage::ComputeUpdateRequired,
    +[](CNWSMessage *pThis, CNWSPlayer *pPlayer, CNWSObject *pGameObject, CLastUpdateObject *pLastUpdateObject,
        BOOL bPlayerObject) -> uint32_t
    {
        auto CallOriginal = [&]()
        {
            return s_AnimationOverrideComputeHook->CallOriginal<uint32_t>(pThis, pPlayer, pGameObject,
                pLastUpdateObject, bPlayerObject);
        };

        const auto *pOverride = FindAnimationOverride(pPlayer, pGameObject, true);
        return pOverride ? WithAnimationOverride(pGameObject, pOverride, CallOriginal) : CallOriginal();
    }, Hooks::Order::Early);

static Hooks::Hook s_AnimationOverrideWriteHook = Hooks::HookFunction(&CNWSMessage::WriteGameObjUpdate_UpdateObject,
    +[](CNWSMessage *pThis, CNWSPlayer *pPlayer, CNWSObject *pAreaObject, CLastUpdateObject *pLastUpdateObject,
        uint32_t nObjectUpdatesRequired, uint32_t nObjectAppearanceUpdatesRequired) -> void
    {
        auto CallOriginal = [&]()
        {
            s_AnimationOverrideWriteHook->CallOriginal<void>(pThis, pPlayer, pAreaObject, pLastUpdateObject,
                nObjectUpdatesRequired, nObjectAppearanceUpdatesRequired);
            return 0;
        };

        const auto *pOverride = FindAnimationOverride(pPlayer, pAreaObject, false);
        if (pOverride) WithAnimationOverride(pAreaObject, pOverride, CallOriginal); else CallOriginal();
    }, Hooks::Order::Early);

static Hooks::Hook s_AnimationOverrideStoreHook = Hooks::HookFunction(&CNWSMessage::StoreValuesInLastUpdateObject,
    +[](CNWSMessage *pThis, CNWSPlayer *pPlayer, CLastUpdateObject *pLastUpdateObject, CNWSObject *pAreaObject,
        uint32_t nObjectUpdatesRequired, uint32_t nObjectAppearanceUpdatesRequired) -> void
    {
        auto CallOriginal = [&]()
        {
            s_AnimationOverrideStoreHook->CallOriginal<void>(pThis, pPlayer, pLastUpdateObject, pAreaObject,
                nObjectUpdatesRequired, nObjectAppearanceUpdatesRequired);
            return 0;
        };

        const auto *pOverride = FindAnimationOverride(pPlayer, pAreaObject, false);
        if (pOverride) WithAnimationOverride(pAreaObject, pOverride, CallOriginal); else CallOriginal();
    }, Hooks::Order::Early);

static Hooks::Hook s_AnimationOverrideUpdateLuoHook = Hooks::HookFunction(&CNWSMessage::UpdateLastUpdateObject,
    +[](CNWSMessage *pThis, CNWSPlayer *pPlayer, CNWSObject *pGameObject, CLastUpdateObject *pLastUpdateObject,
        uint32_t nObjectUpdatesRequired) -> void
    {
        auto CallOriginal = [&]()
        {
            s_AnimationOverrideUpdateLuoHook->CallOriginal<void>(pThis, pPlayer, pGameObject, pLastUpdateObject,
                nObjectUpdatesRequired);
            return 0;
        };

        const auto *pOverride = FindAnimationOverride(pPlayer, pGameObject, false);
        if (pOverride) WithAnimationOverride(pGameObject, pOverride, CallOriginal); else CallOriginal();
    }, Hooks::Order::Early);

// Show oPlayer oCreature playing the engine animation nAnimation at fSpeed for
// fDuration seconds, whatever it is really doing; everyone else sees what it
// really does. A second call for the pair replaces the first. A duration of 0
// or less takes an override off at once.
NWNX_EXPORT ArgumentStack PlayAnimationForPlayer(ArgumentStack&& args)
{
    const auto oidPlayer   = args.extract<ObjectID>();
    const auto oidCreature = args.extract<ObjectID>();
    const auto nAnimation  = args.extract<int32_t>();
    const auto fSpeed      = args.extract<float>();
    const auto fDuration   = args.extract<float>();

    if (oidPlayer == Constants::OBJECT_INVALID || oidCreature == Constants::OBJECT_INVALID)
        return {};

    if (fDuration <= 0.0f)
    {
        if (auto it = s_AnimationOverrides.find(oidPlayer); it != s_AnimationOverrides.end())
        {
            it->second.erase(oidCreature);
            if (it->second.empty())
                s_AnimationOverrides.erase(it);
        }
        return {};
    }

    s_AnimationOverrides[oidPlayer][oidCreature] = { nAnimation, fSpeed,
        std::chrono::steady_clock::now() + std::chrono::milliseconds((int64_t)(fDuration * 1000.0f)) };

    return {};
}

// Whether an override for oCreature is showing to oPlayer: FALSE on a build
// without them too, so the module can tell.
NWNX_EXPORT ArgumentStack GetIsPlayingAnimationForPlayer(ArgumentStack&& args)
{
    const auto oidPlayer   = args.extract<ObjectID>();
    const auto oidCreature = args.extract<ObjectID>();

    auto it = s_AnimationOverrides.find(oidPlayer);
    if (it == s_AnimationOverrides.end())
        return (int32_t)0;

    auto jt = it->second.find(oidCreature);
    return (int32_t)(jt != it->second.end() && std::chrono::steady_clock::now() < jt->second.tUntil);
}

// ---- Visual effects drawn with other rows ----
//
// A left-handed character is drawn on a body whose root is turned half round,
// and the client hangs a light (progfx.2da's type 4) on the root and gives it
// no transform, so theirs shone up from under the floor. The module has copies
// of the light rows made for such a body (its gen_left_lights.py), and this
// sends those in place of the stock ones, whatever put the light there: a
// spell, or the engine for an item's Light property.
//
// Done as the hide below is, and inside it: the rows are changed on the object
// for the length of one player's update of it and then put back. The diff, the
// write, and the copy into the player's CLastUpdateObject all see the shifted
// row, so they agree, and turning a shift on or off sends a delete of the one
// and an add of the other by itself. In between, the object's list has the
// effects' own rows, which is what RemoveLoopingVisualEffect looks for.
//
// Keyed by object id. An entry whose object is gone is dropped the next time
// one is set: a logged-out player's may go so, and the module sets it again at
// every login.

struct ShiftedRows
{
    uint16_t nFirst;
    uint16_t nLast;
    int32_t  nShift;
};

static std::unordered_map<ObjectID, ShiftedRows> s_ShiftedVisualEffects;

// oidObject's rows shifted for as long as this lives.
class ShiftedForUpdate
{
public:
    explicit ShiftedForUpdate(ObjectID oidObject)
    {
        if (s_ShiftedVisualEffects.empty())
            return;
        auto it = s_ShiftedVisualEffects.find(oidObject);
        if (it == s_ShiftedVisualEffects.end())
            return;
        m_pObject = Utils::AsNWSObject(Utils::GetGameObject(oidObject));
        if (!m_pObject)
            return;

        const auto &rows = it->second;
        m_nShift = rows.nShift;
        auto &list = m_pObject->m_lstLoopingVisualEffects;
        for (int32_t i = 0; i < list.num; i++)
        {
            auto &nId = list.element[i].m_nId;
            if (nId >= rows.nFirst && nId <= rows.nLast)
            {
                m_shifted.emplace_back(i, nId);
                nId = (uint16_t)(nId + m_nShift);
            }
        }
    }

    ~ShiftedForUpdate()
    {
        for (const auto &[i, nId] : m_shifted)
        {
            auto &list = m_pObject->m_lstLoopingVisualEffects;
            if (i < list.num && list.element[i].m_nId == (uint16_t)(nId + m_nShift))
                list.element[i].m_nId = nId;
            else
                LOG_WARNING("Looping visual effects of %x changed during an update; row %d not put back", m_pObject->m_idSelf, nId);
        }
    }

    ShiftedForUpdate(const ShiftedForUpdate&) = delete;
    ShiftedForUpdate& operator=(const ShiftedForUpdate&) = delete;

private:
    CNWSObject *m_pObject = nullptr;
    int32_t m_nShift = 0;
    std::vector<std::pair<int32_t, uint16_t>> m_shifted;
};

// Draw visualeffects rows nFirst to nLast on oObject as the rows nShift further
// on, for every player; an nShift of 0 stops it. One range an object. Returns
// 1, so the module can tell a build that has this from one that does not.
NWNX_EXPORT ArgumentStack ShiftVisualEffects(ArgumentStack&& args)
{
    const auto oidObject = args.extract<ObjectID>();
    const auto nFirst    = args.extract<int32_t>();
    const auto nLast     = args.extract<int32_t>();
    const auto nShift    = args.extract<int32_t>();

    if (oidObject == Constants::OBJECT_INVALID)
        return (int32_t)0;

    if (nShift == 0)
    {
        s_ShiftedVisualEffects.erase(oidObject);
        return (int32_t)1;
    }

    if (nFirst < 0 || nLast < nFirst || nLast > 65535 || nFirst + nShift < 0 || nLast + nShift > 65535)
        return (int32_t)0;

    for (auto it = s_ShiftedVisualEffects.begin(); it != s_ShiftedVisualEffects.end(); )
        it = Utils::GetGameObject(it->first) ? std::next(it) : s_ShiftedVisualEffects.erase(it);

    s_ShiftedVisualEffects[oidObject] = { (uint16_t)nFirst, (uint16_t)nLast, nShift };
    return (int32_t)1;
}

// ---- A visual effect hidden from one player ----
//
// A pickpocket who has just robbed someone must not see that victim's worn
// Coin Purse for a while (the module's pw_inc_pickpock, THE COOLDOWN), while
// everyone else goes on seeing it. A creature's duration visual effects are
// one list, m_lstLoopingVisualEffects, and every client is sent the same one.
//
// NWNX_Player_ApplyLoopingVisualEffectToObject shows the way, the other way
// round: it hooks CNWSMessage::ComputeGameObjectUpdateForObject, the whole of
// one object's update for one player (the diff against their
// CLastUpdateObject, the write, and the copy into it, a first sight's new
// LUO included), and adds its rows to the object for the length of that one
// call. Here the hidden rows are taken OUT for the length of the call, so for
// that player alone the diff finds them gone, sends a delete if they had been
// sent, and records them as gone, and no later update sends them while the
// hide lasts. The diff and the record are made in the one call, so they
// cannot disagree (the trap the animation override above fell into when it
// swapped only some of its four).
//
// The entries are MOVED out and back, not copied: each holds its transform
// (scale, translate, rotate), an ObjectVisualTransformData with a std::map
// inside, and goes back exactly as it was, at the index it had, never moved
// onto itself (see the loop putting them back). Nothing else runs in between;
// the server is single threaded here.
//
// A hide runs out by itself (tUntil), checked as each update is computed, so
// the row comes back in the first update for that player after it ends: the
// object then has it and their LUO does not. So the module needs no timer of
// its own, and a hide cannot outlive what it is for. Keyed by object ids, as
// the module's cooldown is, so it holds through either side relogging, and a
// restart forgets it, as it does every id.
//
// Hooked Late: inside NWNX_Player's own (Early), so a row it adds for a
// player can be hidden from them as well, and its additions are back off the
// list by the time this one puts the hidden rows back.

struct HiddenVisualEffect
{
    std::chrono::steady_clock::time_point tUntil;
};

// player -> object -> visualeffects row
static std::unordered_map<ObjectID, std::unordered_map<ObjectID, std::unordered_map<uint16_t, HiddenVisualEffect>>> s_HiddenVisualEffects;

// The rows still hidden from pPlayer on oidObject, with any run out dropped;
// nullptr if none.
static const std::unordered_map<uint16_t, HiddenVisualEffect> *FindHiddenVisualEffects(CNWSPlayer *pPlayer, ObjectID oidObject)
{
    if (s_HiddenVisualEffects.empty() || !pPlayer)
        return nullptr;

    auto it = s_HiddenVisualEffects.find(pPlayer->m_oidNWSObject);
    if (it == s_HiddenVisualEffects.end())
        it = s_HiddenVisualEffects.find(pPlayer->m_oidPCObject);
    if (it == s_HiddenVisualEffects.end())
        return nullptr;

    auto jt = it->second.find(oidObject);
    if (jt == it->second.end())
        return nullptr;

    const auto tNow = std::chrono::steady_clock::now();
    for (auto kt = jt->second.begin(); kt != jt->second.end(); )
        kt = tNow >= kt->second.tUntil ? jt->second.erase(kt) : std::next(kt);

    if (jt->second.empty())
    {
        it->second.erase(jt);
        if (it->second.empty())
            s_HiddenVisualEffects.erase(it);
        return nullptr;
    }

    return &jt->second;
}

static Hooks::Hook s_HiddenVisualEffectComputeHook = Hooks::HookFunction(&CNWSMessage::ComputeGameObjectUpdateForObject,
    +[](CNWSMessage *pThis, CNWSPlayer *pPlayer, CNWSObject *pPlayerGameObject, CGameObjectArray *pGameObjectArray,
        ObjectID oidObjectToUpdate) -> void
    {
        auto CallOriginal = [&]()
        {
            ShiftedForUpdate shifted(oidObjectToUpdate);
            s_HiddenVisualEffectComputeHook->CallOriginal<void>(pThis, pPlayer, pPlayerGameObject, pGameObjectArray,
                oidObjectToUpdate);
        };

        const auto *pHidden = FindHiddenVisualEffects(pPlayer, oidObjectToUpdate);
        auto *pObject = pHidden ? Utils::AsNWSObject(Utils::GetGameObject(oidObjectToUpdate)) : nullptr;
        if (!pObject)
        {
            CallOriginal();
            return;
        }

        auto &list = pObject->m_lstLoopingVisualEffects;
        const int32_t nAll = list.num;

        // Out: the hidden entries with their indices, the rest closed up.
        std::vector<std::pair<int32_t, CLoopingVisualEffect>> removed;
        int32_t nKept = 0;
        for (int32_t i = 0; i < nAll; i++)
        {
            if (pHidden->count(list.element[i].m_nId))
                removed.emplace_back(i, std::move(list.element[i]));
            else
            {
                if (nKept != i)
                    list.element[nKept] = std::move(list.element[i]);
                nKept++;
            }
        }

        if (removed.empty())
        {
            CallOriginal();
            return;
        }

        list.num = nKept;
        CallOriginal();

        // Back: the list is as it was left, so each entry goes back where it
        // was, filled from the end. If the update had somehow changed it, the
        // hidden ones go on the end instead, rather than over anything.
        if (list.num != nKept)
        {
            LOG_WARNING("Looping visual effects of %x changed during an update; hidden rows put back at the end", oidObjectToUpdate);
            for (auto &entry : removed)
                list.Add(std::move(entry.second));
            return;
        }

        //
        // Below the first hidden entry nothing moved, and an entry must never
        // be moved onto itself: libstdc++'s map move assignment clears the
        // target before taking the source's nodes, so a map moved onto itself
        // comes out EMPTY. Until 2026-11-10 this loop did that to every entry
        // before the first hidden one, on every update the hide was computed
        // for, wiping their transforms on the object itself: the victim's VFX
        // accessories and stowed gear jumped to their anchors at scale 1, for
        // every viewer, until re-applied. So stop once the hidden ones are in.
        list.num = nAll;
        int32_t nFrom = nKept - 1;
        size_t nRemoved = removed.size();
        for (int32_t i = nAll - 1; i >= 0 && nRemoved > 0; i--)
        {
            if (removed[nRemoved - 1].first == i)
                list.element[i] = std::move(removed[--nRemoved].second);
            else
                list.element[i] = std::move(list.element[nFrom--]);
        }
    }, Hooks::Order::Late);

// Hide visualeffects row nVisualEffect on oObject from oPlayer for fDuration
// seconds; everyone else goes on seeing it. A second call for the same row
// replaces the first; a duration of 0 or less shows it again at once. Returns
// 1, so the module can tell a build that has this from one that does not.
NWNX_EXPORT ArgumentStack HideVisualEffectFromPlayer(ArgumentStack&& args)
{
    const auto oidPlayer     = args.extract<ObjectID>();
    const auto oidObject     = args.extract<ObjectID>();
    const auto nVisualEffect = args.extract<int32_t>();
    const auto fDuration     = args.extract<float>();

    if (oidPlayer == Constants::OBJECT_INVALID || oidObject == Constants::OBJECT_INVALID ||
        nVisualEffect < 0 || nVisualEffect > 65535)
        return (int32_t)0;

    const auto nRow = (uint16_t)nVisualEffect;

    if (fDuration <= 0.0f)
    {
        if (auto it = s_HiddenVisualEffects.find(oidPlayer); it != s_HiddenVisualEffects.end())
        {
            if (auto jt = it->second.find(oidObject); jt != it->second.end())
            {
                jt->second.erase(nRow);
                if (jt->second.empty())
                    it->second.erase(jt);
            }
            if (it->second.empty())
                s_HiddenVisualEffects.erase(it);
        }
        return (int32_t)1;
    }

    s_HiddenVisualEffects[oidPlayer][oidObject][nRow] = {
        std::chrono::steady_clock::now() + std::chrono::milliseconds((int64_t)(fDuration * 1000.0f)) };

    return (int32_t)1;
}

// ---- A creature facing another way for one player alone ----
//
// A pickpocket must not give themselves away by turning to face their victim
// (the module's pw_inc_pickpock), but a steal played facing anywhere else
// looks wrong. So the thief stays facing where they did, and is shown facing
// the victim only to the players shown the steal: the thief, and a victim or
// witness who noticed it.
//
// A creature's facing goes out as m_vOrientation. CNWSMessage::
// ComputeUpdateRequired sends it to a player when its dot product with the
// orientation in their CLastUpdateObject falls under a threshold, for their
// own character as for anyone else's (read from the nwserver disassembly,
// 2026-11-08). So, as for the hidden visual effects above, the orientation is
// swapped for the length of ComputeGameObjectUpdateForObject, the whole of one
// object's update for one player (the diff, the write, and the copy into the
// LUO, a first sight's new LUO included), and the change is seen, sent, and
// recorded for that player alone. The player's own character comes through
// the same call (ComputeGameObjectUpdateForYourself jumps straight to it).
//
// An override runs out by itself (tUntil), checked as each update is computed,
// and the creature's real facing then differs from what that player was last
// told, and goes out to them in their next update.

struct FacingOverride
{
    Vector vOrientation;
    std::chrono::steady_clock::time_point tUntil;
};

static std::unordered_map<ObjectID, std::unordered_map<ObjectID, FacingOverride>> s_FacingOverrides;   // player -> object

static Hooks::Hook s_FacingOverrideComputeHook = Hooks::HookFunction(&CNWSMessage::ComputeGameObjectUpdateForObject,
    +[](CNWSMessage *pThis, CNWSPlayer *pPlayer, CNWSObject *pPlayerGameObject, CGameObjectArray *pGameObjectArray,
        ObjectID oidObjectToUpdate) -> void
    {
        auto CallOriginal = [&]()
        {
            s_FacingOverrideComputeHook->CallOriginal<void>(pThis, pPlayer, pPlayerGameObject, pGameObjectArray,
                oidObjectToUpdate);
        };

        if (s_FacingOverrides.empty() || !pPlayer)
        {
            CallOriginal();
            return;
        }

        auto it = s_FacingOverrides.find(pPlayer->m_oidNWSObject);
        if (it == s_FacingOverrides.end())
            it = s_FacingOverrides.find(pPlayer->m_oidPCObject);
        if (it == s_FacingOverrides.end())
        {
            CallOriginal();
            return;
        }

        auto jt = it->second.find(oidObjectToUpdate);
        if (jt == it->second.end())
        {
            CallOriginal();
            return;
        }

        // Run out: forgotten, so the real facing goes out on this diff.
        if (std::chrono::steady_clock::now() >= jt->second.tUntil)
        {
            it->second.erase(jt);
            if (it->second.empty())
                s_FacingOverrides.erase(it);
            CallOriginal();
            return;
        }

        auto *pObject = Utils::AsNWSObject(Utils::GetGameObject(oidObjectToUpdate));
        if (!pObject)
        {
            CallOriginal();
            return;
        }

        const Vector vOwn = pObject->m_vOrientation;
        pObject->m_vOrientation = jt->second.vOrientation;
        CallOriginal();
        pObject->m_vOrientation = vOwn;
    }, Hooks::Order::Late);

// Show oPlayer oObject facing fFacing (degrees, as SetFacing takes) for
// fDuration seconds, whatever way it really faces; everyone else sees it as it
// is. A second call for the pair replaces the first; a duration of 0 or less
// shows its real facing again at once. Returns 1, so the module can tell a
// build that has this from one that does not.
NWNX_EXPORT ArgumentStack SetFacingForPlayer(ArgumentStack&& args)
{
    const auto oidPlayer = args.extract<ObjectID>();
    const auto oidObject = args.extract<ObjectID>();
    const auto fFacing   = args.extract<float>();
    const auto fDuration = args.extract<float>();

    if (oidPlayer == Constants::OBJECT_INVALID || oidObject == Constants::OBJECT_INVALID)
        return (int32_t)0;

    if (fDuration <= 0.0f)
    {
        if (auto it = s_FacingOverrides.find(oidPlayer); it != s_FacingOverrides.end())
        {
            it->second.erase(oidObject);
            if (it->second.empty())
                s_FacingOverrides.erase(it);
        }
        return (int32_t)1;
    }

    const float fRadians = fFacing * 3.14159265f / 180.0f;
    s_FacingOverrides[oidPlayer][oidObject] = { Vector{ std::cos(fRadians), std::sin(fRadians), 0.0f },
        std::chrono::steady_clock::now() + std::chrono::milliseconds((int64_t)(fDuration * 1000.0f)) };

    return (int32_t)1;
}

// ---- An object usable, or not, for one player alone ----
//
// A treasure container in a Scar is looted by each player in turn, and once
// one has looted it, it must stop lighting up and taking clicks for them while
// staying usable for the rest (the module's pw_inc_treasure).
//
// NWNX_Player_SetPlaceableUsable does that with one message to the client, and
// nothing remembers it. A player who walks far enough off is told to delete the
// placeable, and is sent it afresh when they come back, with its real useable
// flag, so every container they had emptied lit up again (reported 2026-12-27).
//
// The flag (CNWSObject::m_bUseable) is one of the values ComputeUpdateRequired
// compares with the player's CLastUpdateObject, under the same bit as the
// highlight colour, mouse cursor, and discovery mask, and a new LUO's first
// update carries it for every placeable, door, item, and creature
// (CreateNewLastUpdateObject, read from the nwserver disassembly). So, as for
// the facing above, it is swapped for the length of
// ComputeGameObjectUpdateForObject: the first sight, the diff, the write, and
// the record all see the player's own value, however often they come and go.
//
// SetUseableFlag also sends every player in the area the new value directly
// (SendServerToPlayerObjectUpdate_Useable), overridden or not, behind the
// LUO's back. The second hook records what they were just told, so their next
// update sees that it differs from their override and puts it right.
//
// Kept until cleared, by object id, so it holds through a relog, and a restart
// forgets it. Object first, then player: the hook runs for every object in
// every player's update, and nearly all of them have no override, so nearly
// all of them cost one failed lookup. Ids are never given out twice, so an
// entry for a destroyed object is only waste; SweepUsableOverrides drops them.

static std::unordered_map<ObjectID, std::unordered_map<ObjectID, bool>> s_UsableOverrides;   // object -> player -> usable

// pPlayer's override for oidObject, or nullptr if they have none.
static const bool *FindUsableOverride(CNWSPlayer *pPlayer, ObjectID oidObject)
{
    if (s_UsableOverrides.empty() || !pPlayer)
        return nullptr;

    auto it = s_UsableOverrides.find(oidObject);
    if (it == s_UsableOverrides.end())
        return nullptr;

    auto jt = it->second.find(pPlayer->m_oidNWSObject);
    if (jt == it->second.end())
        jt = it->second.find(pPlayer->m_oidPCObject);

    return jt == it->second.end() ? nullptr : &jt->second;
}

// Forget the overrides of objects that are gone, each time the table has
// doubled since the last sweep.
static void SweepUsableOverrides()
{
    static size_t s_nSweepAt = 256;

    if (s_UsableOverrides.size() < s_nSweepAt)
        return;

    for (auto it = s_UsableOverrides.begin(); it != s_UsableOverrides.end(); )
        it = Utils::GetGameObject(it->first) ? std::next(it) : s_UsableOverrides.erase(it);

    s_nSweepAt = std::max<size_t>(256, s_UsableOverrides.size() * 2);
}

static Hooks::Hook s_UsableOverrideComputeHook = Hooks::HookFunction(&CNWSMessage::ComputeGameObjectUpdateForObject,
    +[](CNWSMessage *pThis, CNWSPlayer *pPlayer, CNWSObject *pPlayerGameObject, CGameObjectArray *pGameObjectArray,
        ObjectID oidObjectToUpdate) -> void
    {
        const bool *pUsable = FindUsableOverride(pPlayer, oidObjectToUpdate);
        auto *pObject = pUsable ? Utils::AsNWSObject(Utils::GetGameObject(oidObjectToUpdate)) : nullptr;

        const BOOL bOwn = pObject ? pObject->m_bUseable : false;
        if (pObject)
            pObject->m_bUseable = *pUsable;

        s_UsableOverrideComputeHook->CallOriginal<void>(pThis, pPlayer, pPlayerGameObject, pGameObjectArray,
            oidObjectToUpdate);

        if (pObject)
            pObject->m_bUseable = bOwn;
    }, Hooks::Order::Late);

static Hooks::Hook s_UsableOverrideBroadcastHook = Hooks::HookFunction(&CNWSMessage::SendServerToPlayerObjectUpdate_Useable,
    +[](CNWSMessage *pThis, CNWSObject *pObject) -> BOOL
    {
        const BOOL bSent = s_UsableOverrideBroadcastHook->CallOriginal<BOOL>(pThis, pObject);

        if (pObject && s_UsableOverrides.count(pObject->m_idSelf))
        {
            for (auto *pPlayer : Globals::AppManager()->m_pServerExoApp->GetPlayerList())
            {
                if (!FindUsableOverride(pPlayer, pObject->m_idSelf))
                    continue;

                if (auto *pLUO = pPlayer->GetLastUpdateObject(pObject->m_idSelf))
                    pLUO->m_bUseable = pObject->m_bUseable;
            }
        }

        return bSent;
    }, Hooks::Order::Late);

// Make oObject usable (nUsable 1) or not (0) for oPlayer alone, whatever its
// own flag says, until cleared (-1). The client is told in the player's next
// object update. Returns 1, so the module can tell a build that has this from
// one that does not.
NWNX_EXPORT ArgumentStack SetUsableForPlayer(ArgumentStack&& args)
{
    const auto oidPlayer = args.extract<ObjectID>();
    const auto oidObject = args.extract<ObjectID>();
    const auto nUsable   = args.extract<int32_t>();

    if (oidPlayer == Constants::OBJECT_INVALID || oidObject == Constants::OBJECT_INVALID)
        return (int32_t)0;

    if (nUsable < 0)
    {
        if (auto it = s_UsableOverrides.find(oidObject); it != s_UsableOverrides.end())
        {
            it->second.erase(oidPlayer);
            if (it->second.empty())
                s_UsableOverrides.erase(it);
        }
        return (int32_t)1;
    }

    SweepUsableOverrides();
    s_UsableOverrides[oidObject][oidPlayer] = nUsable != 0;

    return (int32_t)1;
}

// ---- "[Hidden]" under a hidden item's name, for its holder only ----
//
// The holder needs to see which of their items /hideitem has marked, and a
// searcher must never see it: a revealed item that says [Hidden] would tell
// them it was deliberately hidden. A SetName would be global, so the item's
// real name is left alone and the extra line is added per viewer instead, at
// the three places an item's name is sent to a client (read from the
// 8193.37 disassembly):
//
//   AddActiveItemPropertiesToMessage       every item as it is listed in a
//                                          panel -- own pack, search panel,
//                                          bags, barter -- copying m_sName
//                                          (CNWSItem+0x418) into the message
//   SendServerToPlayerUpdateItemName       SetName, and NWNX_Player_UpdateItemName,
//                                          which /hideitem calls after a toggle
//   SendServerToPlayerExamineGui_ItemData  the examine window
//
// For the length of one call, when the viewer is the character carrying the
// item (bags included) AND the item's SEARCH_HIDDEN_BY local holds that
// character's UUID AND it is not equipped, m_sName is swapped for the name
// with "\n[Hidden]" beneath it -- the same two-line shape as a Powered item's
// tooltip -- and put back as soon as the call returns. Equipped items are in
// plain sight whatever the mark says, so they do not get the line. Anyone else
// is sent the name exactly as it is.
//
// An unidentified item shows its base name on the client whatever name is
// sent, so it does not get the line either -- a limitation, not a leak.

static bool GetShowsHiddenLine(CNWSPlayer *pPlayer, CNWSItem *pItem)
{
    if (!pPlayer || !pItem)
        return false;

    auto *pVars = Utils::GetScriptVarTable(pItem);
    if (!pVars)
        return false;

    CExoString sVarName = "SEARCH_HIDDEN_BY";
    const CExoString sHiddenBy = pVars->GetString(sVarName);
    if (sHiddenBy.IsEmpty())
        return false;

    ObjectID oidHolder = pItem->m_oidPossessor;
    if (auto *pBag = Utils::AsNWSItem(Utils::GetGameObject(oidHolder)))
        oidHolder = pBag->m_oidPossessor;

    if (oidHolder == Constants::OBJECT_INVALID ||
        (oidHolder != pPlayer->m_oidNWSObject && oidHolder != pPlayer->m_oidPCObject))
        return false;

    auto *pHolder = Utils::AsNWSCreature(Utils::GetGameObject(oidHolder));
    if (!pHolder)
        return false;

    if (pHolder->m_pInventory && pHolder->m_pInventory->GetItemInInventory(pItem))
        return false;

    return pHolder->m_pUUID.GetOrAssignRandom() == sHiddenBy;
}

class HiddenItemNameScope
{
public:
    HiddenItemNameScope(CNWSPlayer *pPlayer, CNWSItem *pItem)
    {
        if (!GetShowsHiddenLine(pPlayer, pItem))
            return;

        const std::string sName = Utils::ExtractLocString(pItem->m_sName);
        if (sName.empty())
            return;

        m_pItem  = pItem;
        m_sSaved = pItem->m_sName;
        pItem->m_sName = Utils::CreateLocString(sName + "\n[Hidden]");
    }

    ~HiddenItemNameScope()
    {
        if (m_pItem)
            m_pItem->m_sName = m_sSaved;
    }

    HiddenItemNameScope(const HiddenItemNameScope&) = delete;
    HiddenItemNameScope& operator=(const HiddenItemNameScope&) = delete;

private:
    CNWSItem *m_pItem = nullptr;
    CExoLocString m_sSaved;
};

static Hooks::Hook s_HiddenNameActivePropertiesHook = Hooks::HookFunction(&CNWSMessage::AddActiveItemPropertiesToMessage,
    +[](CNWSMessage *pThis, CNWSPlayer *pPlayer, CNWSItem *pItem, CNWSCreature *pCreature) -> void
    {
        HiddenItemNameScope scope(pPlayer, pItem);
        s_HiddenNameActivePropertiesHook->CallOriginal<void>(pThis, pPlayer, pItem, pCreature);
    }, Hooks::Order::Latest);

static Hooks::Hook s_HiddenNameUpdateItemNameHook = Hooks::HookFunction(&CNWSMessage::SendServerToPlayerUpdateItemName,
    +[](CNWSMessage *pThis, CNWSPlayer *pPlayer, CNWSItem *pItem) -> int32_t
    {
        HiddenItemNameScope scope(pPlayer, pItem);
        return s_HiddenNameUpdateItemNameHook->CallOriginal<int32_t>(pThis, pPlayer, pItem);
    }, Hooks::Order::Latest);

static Hooks::Hook s_HiddenNameExamineItemHook = Hooks::HookFunction(&CNWSMessage::SendServerToPlayerExamineGui_ItemData,
    +[](CNWSMessage *pThis, CNWSPlayer *pPlayer, ObjectID oidItem) -> int32_t
    {
        HiddenItemNameScope scope(pPlayer, Utils::AsNWSItem(Utils::GetGameObject(oidItem)));
        return s_HiddenNameExamineItemHook->CallOriginal<int32_t>(pThis, pPlayer, oidItem);
    }, Hooks::Order::Latest);

// ---------------------------------------------------------------------------
// Damage bonus limit
// ---------------------------------------------------------------------------
//
// CNWSCreatureStats::GetDamageRoll adds the PHYSICAL damage bonus from effects
// to the weapon roll, and takes it from CNWSCreature::GetTotalEffectBonus with
// bElementalDamage off, which returns min(increases, limit) - min(decreases,
// limit) where limit is CServerExoApp::GetDamageBonusLimit() -- 100 by
// default. Elemental types go through ResolveElementalDamage instead, which
// adds each one straight onto the attack and never meets the limit (it skips
// damage indices 0-2, bludgeoning/piercing/slashing, so the physical ones are
// only ever counted in GetDamageRoll). Read from the 8193.37 disassembly.
//
// The module's threat system gives an Elite Solo creature a physical bonus of
// nearly 300, so every one of them was quietly hitting for +100.
//
// SetDamageBonusLimit the NWScript command can only go to 255: it passes the
// value through the DamageBonusLimit server setting's constraints before
// storing it. The engine setter itself takes any int, and with
// isModuleOverride writes the override that GetDamageBonusLimit returns
// whenever it is not negative. GetDamageRoll carries the total in a short, so
// anything up to 32767 survives the trip. Nothing else reads the limit.
NWNX_EXPORT ArgumentStack SetDamageBonusLimit(ArgumentStack&& args)
{
    const auto nLimit = args.extract<int32_t>();
    ASSERT_OR_THROW(nLimit >= 0);

    Globals::AppManager()->m_pServerExoApp->SetDamageBonusLimit(nLimit, true);

    return {};
}



// ---------------------------------------------------------------------------
// Level history: delevel for low-level content, relevel without the dialog
// ---------------------------------------------------------------------------
//
// Giving a PC back the XP it lost makes the client offer the level-up dialog,
// but the client never decides that for itself: it reads a flag the server
// computes as CNWSCreatureStats::CanLevelUp() when it writes the periodic
// player update (CNWCMessage::HandleServerToPlayerUpdate_PlayerInfo passes
// that BOOL straight to CGuiInGame::SetLevelUpMode). So if the levels are
// back before the next update goes out, the client never sees the flag.
//
// Each level's choices live in m_lstLevelStats, one CNWLevelStats per level:
// class, hit die, ability gain, skill rank changes, feats, and known spells
// added and removed. The engine already knows how to replay one --
// SetExperience, on an XP gain, runs LevelUp() on every entry the list holds
// past the current level -- but nothing is ever left there to replay:
// LevelDown removes the entry and deletes it, SaveClassInfo writes only
// GetLevel() entries, and ReadStatsFromGff reads only that many back. All
// read from the 8193.37 disassembly.
//
// GetLevelHistory copies the list out as JSON for the module to keep, and
// RestoreLevelHistory puts levels back from it with LevelUp(), the call
// SetExperience's replay and ValidateLevelUp both end in. The entries are
// replayed as stored, deliberately without ValidateLevelUp: the module's
// OnPlayerLevelUp rewrites each level after the engine applies it (feats by
// level, auto-levelled skill ranks, redistributed hit points, the ability
// gain revoked), so a stored entry is the finished level, not something a
// client could have submitted, and validating it would reject it. For the
// same reason no OnPlayerLevelUp fires; ValidateLevelUp is what queues it.

namespace
{

// A feat in a level's record that the creature no longer has was taken away
// after the level, and is left out. NWNX_Creature_RemoveFeat removes a feat
// from the creature's list only, never from the level that granted it, and
// the module relies on that in all 37 archetype scripts (pw_at_arch*): they
// add the archetype's feats by level but remove the placeholder
// FEAT_ARCHETYPE_SELECTION_* with plain RemoveFeat. Replaying the record
// as-is gave a Barbarian Agitator the selection feat back, and at the next
// level EnforceArchetypeSelection saw it and pushed him back down (seen
// 2026-09-29). m_lstFeats rather than HasFeat, which also counts
// m_lstBonusFeats, so a feat an item grants cannot keep a removed one here.
json LevelStatsToJson(CNWLevelStats *pLevelStats, CExoArrayList<uint16_t> &creatureFeats)
{
    json jSkills = json::array();
    for (uint16_t nSkill = 0; nSkill < Globals::Rules()->m_nNumSkills; nSkill++)
        jSkills.push_back((int32_t)pLevelStats->GetSkillRankChange(nSkill));

    json jFeats = json::array();
    for (int32_t i = 0; i < pLevelStats->m_lstFeats.num; i++)
    {
        const uint16_t nFeat = pLevelStats->m_lstFeats.element[i];
        if (creatureFeats.Contains(nFeat))
            jFeats.push_back(nFeat);
    }

    json jAdded = json::array();
    json jRemoved = json::array();
    for (int32_t nSpellLevel = 0; nSpellLevel < 10; nSpellLevel++)
    {
        json jAddedAtLevel = json::array();
        auto &added = pLevelStats->m_pAddedKnownSpellList[nSpellLevel];
        for (int32_t i = 0; i < added.num; i++)
            jAddedAtLevel.push_back(added.element[i]);
        jAdded.push_back(jAddedAtLevel);

        json jRemovedAtLevel = json::array();
        auto &removed = pLevelStats->m_pRemovedKnownSpellList[nSpellLevel];
        for (int32_t i = 0; i < removed.num; i++)
            jRemovedAtLevel.push_back(removed.element[i]);
        jRemoved.push_back(jRemovedAtLevel);
    }

    return {
        {"class",       pLevelStats->m_nClass},
        {"hitdie",      pLevelStats->m_nHitDie},
        {"ability",     pLevelStats->m_nAbilityGain},
        {"epic",        pLevelStats->m_bEpic ? 1 : 0},
        {"skillpoints", pLevelStats->m_nSkillPointsRemaining},
        {"skills",      jSkills},
        {"feats",       jFeats},
        {"known",       jAdded},
        {"unknown",     jRemoved},
    };
}

// Throws on a malformed entry; the caller owns the result.
CNWLevelStats *LevelStatsFromJson(const json &jLevel)
{
    auto pLevelStats = std::make_unique<CNWLevelStats>();

    pLevelStats->m_nClass = jLevel.at("class").get<uint8_t>();
    pLevelStats->m_nHitDie = jLevel.at("hitdie").get<uint8_t>();
    pLevelStats->m_nAbilityGain = jLevel.at("ability").get<uint8_t>();
    pLevelStats->m_bEpic = jLevel.at("epic").get<int32_t>();
    pLevelStats->m_nSkillPointsRemaining = jLevel.at("skillpoints").get<uint16_t>();

    const auto &jSkills = jLevel.at("skills");
    for (uint16_t nSkill = 0; nSkill < jSkills.size() && nSkill < Globals::Rules()->m_nNumSkills; nSkill++)
        pLevelStats->SetSkillRankChange(nSkill, (char)jSkills.at(nSkill).get<int32_t>());

    for (const auto &jFeat : jLevel.at("feats"))
        pLevelStats->AddFeat(jFeat.get<uint16_t>());

    const auto &jAdded = jLevel.at("known");
    const auto &jRemoved = jLevel.at("unknown");
    for (int32_t nSpellLevel = 0; nSpellLevel < 10; nSpellLevel++)
    {
        for (const auto &jSpell : jAdded.at(nSpellLevel))
            pLevelStats->m_pAddedKnownSpellList[nSpellLevel].Add(jSpell.get<uint32_t>());
        for (const auto &jSpell : jRemoved.at(nSpellLevel))
            pLevelStats->m_pRemovedKnownSpellList[nSpellLevel].Add(jSpell.get<uint32_t>());
    }

    return pLevelStats.release();
}

}

NWNX_EXPORT ArgumentStack GetLevelHistory(ArgumentStack&& args)
{
    json jLevels = json::array();
    json jClasses = json::array();

    if (auto *pCreature = Utils::PopCreature(args))
    {
        auto *pStats = pCreature->m_pStats;
        const int32_t nLevel = std::min<int32_t>(pStats->GetLevel(false), pStats->m_lstLevelStats.num);

        for (int32_t i = 0; i < nLevel; i++)
            jLevels.push_back(LevelStatsToJson(pStats->m_lstLevelStats.element[i], pStats->m_lstFeats));

        // LevelUp only sets domains and school when it adds a class the
        // creature does not have yet, so they have to be kept alongside the
        // levels for a class that deleveling removes entirely.
        for (uint8_t nMultiClass = 0; nMultiClass < pStats->m_nNumMultiClasses; nMultiClass++)
        {
            const auto &classInfo = pStats->m_ClassInfo[nMultiClass];
            jClasses.push_back({
                {"class",   classInfo.m_nClass},
                {"domain1", classInfo.m_nDomain[0]},
                {"domain2", classInfo.m_nDomain[1]},
                {"school",  classInfo.m_nSchool},
            });
        }
    }

    return JsonEngineStructure(json{{"levels", jLevels}, {"classes", jClasses}}, CExoString(""));
}

NWNX_EXPORT ArgumentStack RestoreLevelHistory(ArgumentStack&& args)
{
    auto *pCreature = Utils::PopCreature(args);
    const auto history = args.extract<JsonEngineStructure>();
    const auto nXP = args.extract<int32_t>();
    ASSERT_OR_THROW(nXP >= 0);

    if (!pCreature)
        return -1;

    auto *pStats = pCreature->m_pStats;
    const uint8_t nLevel = pStats->GetLevel(false);

    if (pStats->GetIsDM())
        return -1;

    // A list out of step with the level would have LevelUp replay the wrong
    // entries; a PC's never is, so refuse rather than guess.
    if (pStats->m_lstLevelStats.num != nLevel)
    {
        LOG_WARNING("RestoreLevelHistory: %x has %d level stats for level %d; refusing.",
            pCreature->m_idSelf, pStats->m_lstLevelStats.num, nLevel);
        return -1;
    }

    std::vector<std::unique_ptr<CNWLevelStats>> pending;
    std::unordered_map<uint8_t, json> classes;

    try
    {
        const auto &jHistory = history.m_shared->m_json;
        const auto &jLevels = jHistory.at("levels");

        // The levels the creature still has must be the history's own, class
        // for class, or this history belongs to someone else or to a build
        // that has since been changed by hand.
        if (jLevels.size() < nLevel)
        {
            LOG_WARNING("RestoreLevelHistory: %x is level %d but the history holds %d levels; refusing.",
                pCreature->m_idSelf, nLevel, (int32_t)jLevels.size());
            return -1;
        }

        for (uint8_t i = 0; i < nLevel; i++)
        {
            if (jLevels.at(i).at("class").get<uint8_t>() != pStats->m_lstLevelStats.element[i]->m_nClass)
            {
                LOG_WARNING("RestoreLevelHistory: %x level %d is not the history's class; refusing.",
                    pCreature->m_idSelf, i + 1);
                return -1;
            }
        }

        // Build every entry before applying any, so a malformed one leaves
        // the creature untouched.
        for (size_t i = nLevel; i < jLevels.size(); i++)
            pending.emplace_back(LevelStatsFromJson(jLevels.at(i)));

        for (const auto &jClass : jHistory.at("classes"))
            classes[jClass.at("class").get<uint8_t>()] = jClass;
    }
    catch (const std::exception &e)
    {
        LOG_ERROR("RestoreLevelHistory: malformed history for %x: %s", pCreature->m_idSelf, e.what());
        return -1;
    }

    // Written straight to the field rather than through SetExperience, which
    // would send "XP gained" and "you can level up" feedback and, on a gain,
    // run its own replay. CanLevelUp then gives the same stopping point as
    // that replay: the next level's XP, the module's level cap, and 40.
    pStats->m_nExperience = nXP;

    int32_t nApplied = 0;

    for (auto &pLevelStats : pending)
    {
        if (!pStats->CanLevelUp())
            break;

        uint8_t nDomain1 = 0, nDomain2 = 0, nSchool = 0;
        auto it = classes.find(pLevelStats->m_nClass);

        if (it != classes.end())
        {
            nDomain1 = it->second.value("domain1", 0);
            nDomain2 = it->second.value("domain2", 0);
            nSchool = it->second.value("school", 0);
        }

        // bAddStatsToList: the list takes ownership, as it does for a level
        // the client submits; LevelDown deletes it again.
        pStats->LevelUp(pLevelStats.release(), nDomain1, nDomain2, nSchool, true);
        nApplied++;
    }

    // What ValidateLevelUp does after LevelUp, plus the spell slot recount
    // LevelUpAutomatic does before it; LevelUp itself does neither.
    pStats->UpdateCombatInformation();
    pStats->UpdateNumberMemorizedSpellSlots();

    return nApplied;
}

// Replaces the spells one level records as picked and as given up there (its
// m_pAddedKnownSpellList and m_pRemovedKnownSpellList, the "known" and
// "unknown" of GetLevelHistory), for a level whose spells were changed
// afterwards: /debug respell (pw_inc_respell.nss) records a re-pick on the
// class's latest level, as the engine records a level-up's spell swap. The
// spellbook itself is left alone; NWNX_Creature_AddKnownSpell and
// RemoveKnownSpell change that. LevelDown takes the picked spells out of the
// level's class's spellbook and puts the given-up ones back, and the .bic
// saves both with the level (SaveClassInfo's KnownList and KnownRemoveList),
// so a record left as it was had a delevel give and take the wrong spells.
//
// jKnown and jUnknown are ten arrays of spell ids each, spell levels 0 to 9.
// All are checked before any is written, so a malformed one changes nothing.
// LevelDown counts each list in a byte, hence 255 at most.
namespace
{

bool SpellListsFromJson(const json &jLists, std::vector<std::vector<uint32_t>> &lists)
{
    if (!jLists.is_array() || jLists.size() != 10)
        return false;

    lists.assign(10, {});

    for (int32_t nSpellLevel = 0; nSpellLevel < 10; nSpellLevel++)
    {
        const auto &jSpells = jLists.at(nSpellLevel);

        if (!jSpells.is_array() || jSpells.size() > 255)
            return false;

        for (const auto &jSpell : jSpells)
        {
            const int32_t nSpellId = jSpell.get<int32_t>();
            if (nSpellId < 0)
                return false;

            lists[nSpellLevel].push_back(static_cast<uint32_t>(nSpellId));
        }
    }

    return true;
}

}

NWNX_EXPORT ArgumentStack SetLevelKnownSpells(ArgumentStack&& args)
{
    auto *pCreature = Utils::PopCreature(args);
    const auto nLevel = args.extract<int32_t>();
    const auto known = args.extract<JsonEngineStructure>();
    const auto unknown = args.extract<JsonEngineStructure>();

    if (!pCreature)
        return 0;

    auto *pStats = pCreature->m_pStats;

    if (nLevel < 1 || nLevel > pStats->m_lstLevelStats.num)
        return 0;

    auto *pLevelStats = pStats->m_lstLevelStats.element[nLevel - 1];
    if (!pLevelStats)
        return 0;

    std::vector<std::vector<uint32_t>> added, removed;

    try
    {
        if (!SpellListsFromJson(known.m_shared->m_json, added) ||
            !SpellListsFromJson(unknown.m_shared->m_json, removed))
            return 0;
    }
    catch (const std::exception &e)
    {
        LOG_ERROR("SetLevelKnownSpells: malformed spell lists for %x: %s", pCreature->m_idSelf, e.what());
        return 0;
    }

    for (int32_t nSpellLevel = 0; nSpellLevel < 10; nSpellLevel++)
    {
        auto &addedList = pLevelStats->m_pAddedKnownSpellList[nSpellLevel];
        addedList.num = 0;
        for (const uint32_t nSpellId : added[nSpellLevel])
            addedList.Add(nSpellId);

        auto &removedList = pLevelStats->m_pRemovedKnownSpellList[nSpellLevel];
        removedList.num = 0;
        for (const uint32_t nSpellId : removed[nSpellLevel])
            removedList.Add(nSpellId);
    }

    return 1;
}



// ---------------------------------------------------------------------------
// Item bonus spell slots only for spell levels the class can reach
// ---------------------------------------------------------------------------
//
// The engine keeps two kinds of bonus slot and gates only one of them.
// Ability bonus slots are worked out inside GetSpellGainWithBonus, which
// returns 0 whenever the class's spell gain table has **** in that column,
// so a high WIS never opens a level the class cannot cast yet. A Bonus Spell
// Slot item property instead bumps a per-class counter
// (CNWSCreatureStats_ClassInfo::m_nBonusSpellsList, via ModifyNumberBonusSpells)
// that three consumers add flat on top of the gated value, with no check at
// all (Ghidra decompilation of 8193.37, nwserver-re/export/game/
// CNWSCreatureStats.c):
//
//   UpdateNumberMemorizedSpellSlots  gain + bonus -> SetNumberMemorizedSpellSlots
//   ModifyNumberBonusSpells          the same, for the one level, on equip/unequip
//   AdjustSpellUsesPerDay            gain + bonus -> SetMaxSpellsPerDayLeft
//   ResetSpellsPerDayLeft            gain + bonus -> SpellsPerDayLeft, at rest
//
// So a level 3 cleric wearing a Cleric 4 slot item gets 0 + 1 = 1 slot at
// level 4, prepares a spell in it, and casts it. The module's own tooling
// (quickcast, metamagic restore) derives the castable ceiling from class
// level and never saw the slot, which is how it was noticed (2026-09-30).
//
// Each consumer is hooked and the result clamped to 0 for any level above 0
// whose GetSpellGainWithBonus is 0. That is the engine's own test for the
// ability slots, and it is exact for this module: every spell gain table it
// uses has a positive base count in every reachable column, so 0 means ****
// (the stock paladin and ranger tables have a 0 at class level 4, but the
// module ships its own with a 1 there). The item counter itself is left
// alone, so the slot appears by itself on the recount that follows the
// level-up that makes the level reachable, with no re-equip needed. Spells
// prepared in a slot that goes away are dropped with it.
//
// The two computing callers are hooked rather than SetNumberMemorizedSpellSlots
// beneath them: the setter is also how the slot lists are sized while a
// character loads, and clamping there would have to trust the class and
// ability fields being populated already. The client needs nothing -- its
// spellbook shows the count the server sends (CNWCCreatureStats::
// GetNumberMemorizedSpellSlots is a plain field read).

static bool IsUnreachableSpellLevel(CNWSCreatureStats *pStats, uint8_t nMultiClass, uint8_t nSpellLevel)
{
    return nSpellLevel > 0 && nSpellLevel < 10
        && nMultiClass < pStats->m_nNumMultiClasses
        && pStats->GetSpellGainWithBonus(nMultiClass, nSpellLevel) == 0;
}

static void ClearUnreachableMemorizedSlots(CNWSCreatureStats *pStats)
{
    for (uint8_t nMultiClass = 0; nMultiClass < pStats->m_nNumMultiClasses; nMultiClass++)
    {
        for (uint8_t nSpellLevel = 1; nSpellLevel < 10; nSpellLevel++)
        {
            if (pStats->GetNumberMemorizedSpellSlots(nMultiClass, nSpellLevel)
                && IsUnreachableSpellLevel(pStats, nMultiClass, nSpellLevel))
            {
                pStats->SetNumberMemorizedSpellSlots(nMultiClass, nSpellLevel, 0);
            }
        }
    }
}

static void ClearUnreachableSpellsPerDay(CNWSCreatureStats *pStats, uint8_t nMultiClass, uint8_t nSpellLevel)
{
    if (!IsUnreachableSpellLevel(pStats, nMultiClass, nSpellLevel))
        return;

    auto &classInfo = pStats->m_ClassInfo[nMultiClass];

    if (classInfo.GetMaxSpellsPerDayLeft(nSpellLevel) || classInfo.GetSpellsPerDayLeft(nSpellLevel))
    {
        classInfo.SetMaxSpellsPerDayLeft(nSpellLevel, 0);
        classInfo.SetSpellsPerDayLeft(nSpellLevel, 0);
    }
}

// Memorising classes: level-up, class and ability changes, and the plugin's
// own LevelUp replay above all recount through here.
static Hooks::Hook s_UpdateNumberMemorizedSpellSlotsHook = Hooks::HookFunction(&CNWSCreatureStats::UpdateNumberMemorizedSpellSlots,
    +[](CNWSCreatureStats *pStats) -> void
    {
        s_UpdateNumberMemorizedSpellSlotsHook->CallOriginal<void>(pStats);
        ClearUnreachableMemorizedSlots(pStats);
    }, Hooks::Order::Late);

// Memorising classes: equipping or removing the item, which includes the
// equipped items being applied as a character loads.
static Hooks::Hook s_ModifyNumberBonusSpellsHook = Hooks::HookFunction(&CNWSCreatureStats::ModifyNumberBonusSpells,
    +[](CNWSCreatureStats *pStats, uint8_t nMultiClass, uint8_t nSpellLevel, int32_t nDelta) -> void
    {
        s_ModifyNumberBonusSpellsHook->CallOriginal<void>(pStats, nMultiClass, nSpellLevel, nDelta);

        if (nMultiClass < pStats->m_nNumMultiClasses && nSpellLevel < 10
            && pStats->GetNumberMemorizedSpellSlots(nMultiClass, nSpellLevel)
            && IsUnreachableSpellLevel(pStats, nMultiClass, nSpellLevel))
        {
            pStats->SetNumberMemorizedSpellSlots(nMultiClass, nSpellLevel, 0);
        }
    }, Hooks::Order::Late);

// Spontaneous classes: the recount after an equip, unequip, or ability change.
static Hooks::Hook s_AdjustSpellUsesPerDayHook = Hooks::HookFunction(&CNWSCreatureStats::AdjustSpellUsesPerDay,
    +[](CNWSCreatureStats *pStats) -> void
    {
        s_AdjustSpellUsesPerDayHook->CallOriginal<void>(pStats);

        for (uint8_t nMultiClass = 0; nMultiClass < pStats->m_nNumMultiClasses; nMultiClass++)
            for (uint8_t nSpellLevel = 1; nSpellLevel < 10; nSpellLevel++)
                ClearUnreachableSpellsPerDay(pStats, nMultiClass, nSpellLevel);
    }, Hooks::Order::Late);

// Spontaneous classes: the reset at rest (ReadySpellLevel) and from the
// NWScript restore commands.
static Hooks::Hook s_ResetSpellsPerDayLeftHook = Hooks::HookFunction(&CNWSCreatureStats::ResetSpellsPerDayLeft,
    +[](CNWSCreatureStats *pStats, uint8_t nMultiClass, uint8_t nSpellLevel) -> void
    {
        s_ResetSpellsPerDayLeftHook->CallOriginal<void>(pStats, nMultiClass, nSpellLevel);
        ClearUnreachableSpellsPerDay(pStats, nMultiClass, nSpellLevel);
    }, Hooks::Order::Late);



// ---------------------------------------------------------------------------
// Budging creatures out of doors and placeables
// ---------------------------------------------------------------------------
//
// CNWSArea::BudgeCreatures runs whenever a door opens or closes
// (CNWSDoor::SetOpenState) and whenever a placeable is added to an area
// (CNWSPlaceable::AddToArea). It walks the creatures within 5m of the object's
// bounding box, and any whose own position fails TestSafeLocationPoint is
// moved with SetPosition to a ComputeSafeLocation result up to 10m from the
// object's nearest action point -- the engine's way of getting a creature out
// of a doorway that has just closed on it.
//
// It is switched off: this hook never moves anyone. It kept throwing players
// through walls, into sealed pockets, and into the next room, and taming it
// did not stop that:
//
// - TestSafeLocationPoint fails for a creature that merely stands close to
//   another one (it ends in NoCreaturesOnLine, vtable slot 2 of CNWSArea), so
//   a crowd at a doorway was thrown about whenever the door opened. Seen on
//   dev 2026-10-08, two creatures 0.3m apart on open floor 3m from the Prize's
//   hatch.
// - The engine's search passes bWalkStraightLineRequired = FALSE, so the spot
//   it finds need not connect to anything: the first clear point of a square
//   spiral round the action point, which can be the far side of a wall.
//   ComputeSafeLocation also drops the line requirement on its own when its
//   start point is not walkable.
// - A creature the module stands on unwalkable ground on purpose (a Stocks
//   prisoner, on the placeable's origin) was thrown out by the tailor's door
//   beside the stocks (2026-09-30).
//
// The version of 2026-10-08 (83a3a60dd4) lifted every other creature out of
// the test, required a straight walkable line back to the action point, and
// skipped a NO_BUDGE local, and players were still kidnapped by doors after
// it (2026-10-16). With nothing budged, a creature a door closes on is left
// inside it and can open the door again, and one a placeable is spawned on is
// left where it stands. NO_BUDGE is kept for the module's sake but no longer
// needed. Read from the 8193.37 decompile and disassembly, 2026-10-01 and
// 2026-10-08: BudgeCreatures, TestSafeLocationPoint, ComputeSafeLocation, and
// the two callers.
//
// The three vectors are references in the engine's signature. They are taken
// as pointers here because the hook's argument types are deduced, and a
// reference would be handed on BY VALUE (crashed at module load, 2026-10-01).
static Hooks::Hook s_BudgeCreaturesHook = Hooks::HookFunction(&CNWSArea::BudgeCreatures,
    +[](CNWSArea *, const Vector *, const Vector *, const Vector *, ObjectID, BOOL) -> void
    {
    }, Hooks::Order::Early);



// ---------------------------------------------------------------------------
// No bumping friends through fences and walls
// ---------------------------------------------------------------------------
//
// A creature walking into an idle friend moves the friend out of its way
// (CNWSCreature::BumpFriends, from both a clicked move and the keyboard's). It
// tries a spot beside the walker's line on the side the friend is already on,
// then around there, then the other side, then behind the walker, and
// SetPositions the friend to the first that passes TestSafeLocationPoint.
//
// That asks whether the spot is good to stand on, not whether the friend could
// get to it. For the first spot the engine looks only for a door in between;
// for the rest it tests from the walker's line and not from the friend, and
// never against placeables. The first spot is as far off the line as the two are
// wide, 1.1m for two humans, and a fence is 0.5m thick: a bystander within
// about a metre of one was put down on the far side of it, out of bounds.
// Reported from Taking Stock, whose fences are placeables, with a player on
// their way to a chest (2026-12-26). In that area on a test server, with a
// runner coming up to a bystander beside a fence, 65 bystanders in 73 went
// through it.
//
// So while a bump is being worked out, a spot is only good if the straight line
// to it from where the friend stands is clear of walls, placeables, and closed
// doors. Every spot the engine tries goes through TestSafeLocationPoint, so
// refusing one there sends it on to the next. With none left the bump fails, as
// the engine's own can, and the walker is stopped by the friend as by anyone it
// may not bump.
//
// It must also be out of the walker's way. The engine measures the later spots
// in steps it rounds down, and puts one human 0.96m to the side of another who
// needs 1m: the friend was moved, and the walker's step refused all the same,
// which ended their walk. With spots by the fence refused that came up in 8 more
// runs of 115.
//
// TestDirectLine answers 1 for clear, -1 for a wall, -2 for a placeable or
// door, and -3 for a creature, looked for last. Creatures are let by: the
// walker is one, and stands between the friend and two of the spots.
//
// The two vectors are pointers for the reason given above for BudgeCreatures.
// Read from the 8193.37 decompile and disassembly, 2026-12-26.
struct BumpInProgress
{
    CNWSCreature *pFriend;
    float fStartX, fStartY;     // the walker's own place: the engine moves it onto the line for the search
    float fAlongX, fAlongY;     // the way it is walking, 0 0 when it is not
    float fRoom;                // how far apart the two must be
};

static const BumpInProgress *s_pBump = nullptr;

static Hooks::Hook s_BumpFriendsHook = Hooks::HookFunction(&CNWSCreature::BumpFriends,
    +[](CNWSCreature *pThis, CNWSCreature *pFriend, const Vector *pStart, const Vector *pEnd) -> BOOL
    {
        if (!pFriend || !pFriend->m_pcPathfindInformation || !pThis->m_pcPathfindInformation)
            return s_BumpFriendsHook->CallOriginal<BOOL>(pThis, pFriend, pStart, pEnd);

        const float fX = pEnd->x - pStart->x;
        const float fY = pEnd->y - pStart->y;
        const float fLength = std::sqrt(fX * fX + fY * fY);

        BumpInProgress bump;
        bump.pFriend = pFriend;
        bump.fStartX = pStart->x;
        bump.fStartY = pStart->y;
        bump.fAlongX = fLength > 0.0f ? fX / fLength : 0.0f;
        bump.fAlongY = fLength > 0.0f ? fY / fLength : 0.0f;
        bump.fRoom   = pThis->m_pcPathfindInformation->m_fCreaturePersonalSpace +
                       pFriend->m_pcPathfindInformation->m_fCreaturePersonalSpace;

        const auto *pOuter = s_pBump;

        s_pBump = &bump;
        const BOOL bBumped = s_BumpFriendsHook->CallOriginal<BOOL>(pThis, pFriend, pStart, pEnd);
        s_pBump = pOuter;

        return bBumped;
    }, Hooks::Order::Late);

static Hooks::Hook s_BumpSafeLocationHook = Hooks::HookFunction(&CNWSArea::TestSafeLocationPoint,
    +[](CNWSArea *pThis, Vector vSpot, CPathfindInformation *pInfo, bool bDisregardCurrentTarget) -> BOOL
    {
        const BOOL bSafe = s_BumpSafeLocationHook->CallOriginal<BOOL>(pThis, vSpot, pInfo, bDisregardCurrentTarget);

        if (!bSafe || !s_pBump || !pInfo || pInfo != s_pBump->pFriend->m_pcPathfindInformation)
            return bSafe;

        const float fX = vSpot.x - s_pBump->fStartX;
        const float fY = vSpot.y - s_pBump->fStartY;
        const float fAhead = fX * s_pBump->fAlongX + fY * s_pBump->fAlongY;
        const float fAside = std::fabs(fY * s_pBump->fAlongX - fX * s_pBump->fAlongY);

        if (fAhead > 0.0f && fAside < s_pBump->fRoom)
            return false;

        const Vector &vFrom = s_pBump->pFriend->m_vPosition;
        const int32_t nLine = pThis->TestDirectLine(vFrom.x, vFrom.y, vSpot.x, vSpot.y,
                                                    pInfo->m_fPersonalSpace, pInfo->m_fHeight, false);

        return nLine == 1 || nLine == -3;
    }, Hooks::Order::Late);



// ---------------------------------------------------------------------------
// A swimmer's flinch from a critical hit
// ---------------------------------------------------------------------------
//
// Struck, a creature flinches with whatever reaction the server puts on the
// attack: CNWSCreature::ResolveMeleeAnimations and ResolveRangedAnimations
// set m_nReactionAnimation to 14 for any hit, critical or not, and the client
// turns 14 into damagel, damager, or damages by where the blow came from
// (CNWCCreature::UpdateShortRangeAttack). Any other id it plays as it stands.
//
// A swimmer -- a PC carrying the module's SWIM_STATE local (pw_inc_swim) --
// struck by a critical hit is given the fire-and-forget spasm instead (engine
// id 23, "spasm" in the client's CNWCAnimBase::GetAnimationName), which
// pw_inc_swim swaps for Sekiro's heavy hit while they swim: the body knocked
// over and righting itself (scripts/gen_swim_anim.py). Anyone else, and a
// swimmer hit any other way, flinches as before. Attack result 3 is a critical
// hit, as NWNX_Damage numbers them.
//
// It must be a fire-and-forget animation. The first try gave a free looping
// custom slot (132, Custom32lp), and the client took it as the swimmer's
// looping animation: every flinch after the crit went back into the tumble
// until they attacked (seen in game 2026-10-08). No custom slot is
// fire-and-forget, so a stock one a swimmer has no other use for is borrowed.
//
// Read from the 8193.37 decompile, 2026-10-08.
static void SwimmerCriticalFlinch(CNWSCreature *pThis, CNWSObject *pTarget)
{
    static CExoString sVarName = "SWIM_STATE";

    const uint16_t nHitReaction      = 14;
    const uint16_t nCriticalReaction = 23;    // spasm, fire-and-forget
    const uint8_t  nCriticalHit      = 3;

    if (!pTarget || !pThis->m_pcCombatRound)
        return;

    auto *pCreature = Utils::AsNWSCreature(pTarget);
    if (!pCreature || !Utils::GetScriptVarTable(pCreature)->GetInt(sVarName))
        return;

    auto *pAttack = pThis->m_pcCombatRound->GetAttack(pThis->m_pcCombatRound->m_nCurrentAttack);
    if (pAttack && pAttack->m_nAttackResult == nCriticalHit && pAttack->m_nReactionAnimation == nHitReaction)
        pAttack->m_nReactionAnimation = nCriticalReaction;
}

static Hooks::Hook s_ResolveMeleeAnimationsHook = Hooks::HookFunction(&CNWSCreature::ResolveMeleeAnimations,
    +[](CNWSCreature *pThis, int32_t nAttackIndex, int32_t nAttacks, CNWSObject *pTarget, int32_t nTimeAnimation) -> void
    {
        s_ResolveMeleeAnimationsHook->CallOriginal<void>(pThis, nAttackIndex, nAttacks, pTarget, nTimeAnimation);
        SwimmerCriticalFlinch(pThis, pTarget);
    }, Hooks::Order::Late);

static Hooks::Hook s_ResolveRangedAnimationsHook = Hooks::HookFunction(&CNWSCreature::ResolveRangedAnimations,
    +[](CNWSCreature *pThis, CNWSObject *pTarget, int32_t nTimeAnimation) -> void
    {
        s_ResolveRangedAnimationsHook->CallOriginal<void>(pThis, pTarget, nTimeAnimation);
        SwimmerCriticalFlinch(pThis, pTarget);
    }, Hooks::Order::Late);



// ---------------------------------------------------------------------------
// Telling a script when a player has been sent their own animation swaps
// ---------------------------------------------------------------------------
//
// A creature's animation swaps (ReplaceObjectAnimation) reach a client in its
// object updates, as one list, flag 0x1000000 of
// CNWSMessage::WriteGameObjUpdate_UpdateObject, written only when the list
// has changed since that client last had it. Nothing tells a script when
// that has happened, and the module's swimming needs to know: a swimmer's
// two-hander's resting hold can only be swapped away once the client has
// their other swaps (pw_inc_swim's THE RESTING HOLD), and just after an area
// load it was guessed at with a delay.
//
// A creature carrying the SWIM_HOLD_WAIT local, when the server writes its
// update with the swap list to the creature's own player, has the script
// pw_swim_sent run on it at the top of the next frame -- not from inside the
// message writer, which is no place to run a script. The script clears the
// local, so it runs once per wait.
static Hooks::Hook s_SwapsSentHook = Hooks::HookFunction(&CNWSMessage::WriteGameObjUpdate_UpdateObject,
    +[](CNWSMessage *pThis, CNWSPlayer *pPlayer, CNWSObject *pAreaObject, CLastUpdateObject *pLastUpdateObject,
            uint32_t nObjectUpdatesRequired, uint32_t nObjectAppearanceUpdatesRequired) -> void
    {
        s_SwapsSentHook->CallOriginal<void>(pThis, pPlayer, pAreaObject, pLastUpdateObject,
                                            nObjectUpdatesRequired, nObjectAppearanceUpdatesRequired);

        static CExoString sVarName = "SWIM_HOLD_WAIT";
        const uint32_t nAnimationReplace = 0x1000000;

        if (!(nObjectUpdatesRequired & nAnimationReplace) || !pPlayer || !pAreaObject ||
            pAreaObject->m_idSelf != pPlayer->m_oidNWSObject)
            return;

        auto *pCreature = Utils::AsNWSCreature(pAreaObject);
        if (!pCreature || !Utils::GetScriptVarTable(pCreature)->GetInt(sVarName))
            return;

        const ObjectID oidCreature = pCreature->m_idSelf;
        LOG_INFO("Swaps sent: %x has had its animation swaps written; running pw_swim_sent", oidCreature);

        Tasks::QueueOnMainThread([oidCreature]()
        {
            if (Utils::GetGameObject(oidCreature))
                Utils::ExecuteScript("pw_swim_sent", oidCreature);
        });
    }, Hooks::Order::Late);



// ---------------------------------------------------------------------------
// No size limits on equipping
// ---------------------------------------------------------------------------
//
// The engine refuses a weapon whose size is more than one category above the
// creature's ("You are too small to equip that weapon", feedback 0x78) or more
// than two below it (feedback 0x104), and refuses a tower shield to a Tiny or
// Small creature. Risenholm does not use size categories, so none of these
// should ever stop an equip.
//
// Three engine functions carry the tests, each against m_nCreatureSize:
// CanEquipWeapon (the base item's WeaponSize minus the creature's size must
// be in -2..1), CanEquipShield (tower shield, creature size 3 or more), and
// CanUseItem (both of the same tests, for a creature using the item).
//
// CanEquipWeapon and CanUseItem are hooked to move m_nCreatureSize for the
// length of the call just far enough to pass, then put it back. Nothing else
// reads the field during those calls, and no message goes to the client for
// it. CanEquipShield is different: after the tower shield test it checks the
// weapon in the right hand against the creature's size, and a raised size
// would let a Small creature add a shield to a weapon it holds two-handed.
// So there the shield itself is passed off as a large shield for the call
// (its base item is read by the tower test and by nothing after it), and the
// size is left alone. CanUseItem cannot take that route, since it checks the
// tower shield proficiency.
//
// Clamping to weapon size - 1 rather than to the weapon's own size means an
// oversized weapon is passed as two-handed (a difference of exactly 1), so it
// takes both hands, the same as a greatsword in a Medium creature's.
// Afterwards, outside the hook, the difference is the real one: 2 for a Small
// creature holding a Large weapon. CanEquipShield and CanEquipWeapon test a
// held weapon with "difference above 0", so the off hand stays blocked, and
// CalculateOffHandAttacks gives no off-hand attacks. The engine's 1.5x
// Strength damage (GetMeleeDamageBonus, GetDamageBonus) tests "exactly 1", so
// it does not apply in that case.
//
// Read from the 8193.37 decompilation, 2026-10-02: CanEquipWeapon,
// CanEquipShield, CanUseItem, and the other readers of m_nCreatureSize.
static int32_t GetSizeToEquip(CNWSCreature *pCreature, CNWSItem *pItem)
{
    int32_t nSize = pCreature->m_nCreatureSize;
    if (!pItem)
        return nSize;

    // CanUseItem only; CanEquipShield takes the base item route above.
    if (pItem->m_nBaseItem == Constants::BaseItem::TowerShield)
        nSize = std::max(nSize, 3); // Medium

    // WeaponSize 0 is an item that is not a weapon (shields among them),
    // which CanEquipWeapon and CanUseItem never put to the weapon test.
    if (auto *pBaseItem = Globals::Rules()->m_pBaseItemArray->GetBaseItem(pItem->m_nBaseItem))
    {
        const int32_t nWeaponSize = pBaseItem->m_nWeaponSize;
        if (nWeaponSize > 0)
            nSize = std::clamp(nSize, nWeaponSize - 1, nWeaponSize + 2);
    }

    return nSize;
}

struct ScopedSizeToEquip
{
    CNWSCreature *pCreature;
    int32_t nSaved;

    ScopedSizeToEquip(CNWSCreature *pCreature, CNWSItem *pItem)
        : pCreature(pCreature), nSaved(pCreature->m_nCreatureSize)
    {
        pCreature->m_nCreatureSize = GetSizeToEquip(pCreature, pItem);
    }

    ~ScopedSizeToEquip()
    {
        pCreature->m_nCreatureSize = nSaved;
    }
};

static Hooks::Hook s_CanEquipWeaponHook = Hooks::HookFunction(&CNWSCreature::CanEquipWeapon,
    +[](CNWSCreature *pThis, CNWSItem *pItem, uint32_t *pnEquipToSlot, BOOL bEquipping,
            BOOL bDisplayFeedback, CNWSPlayer *pFeedbackPlayer) -> uint8_t
    {
        ScopedSizeToEquip size(pThis, pItem);
        return s_CanEquipWeaponHook->CallOriginal<uint8_t>(pThis, pItem, pnEquipToSlot, bEquipping,
                                                           bDisplayFeedback, pFeedbackPlayer);
    }, Hooks::Order::Early);

static Hooks::Hook s_CanEquipShieldHook = Hooks::HookFunction(&CNWSCreature::CanEquipShield,
    +[](CNWSCreature *pThis, CNWSItem *pItem, BOOL bEquipping, BOOL bDisplayFeedback) -> uint8_t
    {
        if (!pItem || pItem->m_nBaseItem != Constants::BaseItem::TowerShield)
            return s_CanEquipShieldHook->CallOriginal<uint8_t>(pThis, pItem, bEquipping, bDisplayFeedback);

        pItem->m_nBaseItem = Constants::BaseItem::LargeShield;
        const uint8_t nResult = s_CanEquipShieldHook->CallOriginal<uint8_t>(pThis, pItem, bEquipping, bDisplayFeedback);
        pItem->m_nBaseItem = Constants::BaseItem::TowerShield;
        return nResult;
    }, Hooks::Order::Early);

static Hooks::Hook s_CanUseItemHook = Hooks::HookFunction(&CNWSCreature::CanUseItem,
    +[](CNWSCreature *pThis, CNWSItem *pItem, BOOL bIgnoreIdentifiedFlag) -> BOOL
    {
        ScopedSizeToEquip size(pThis, pItem);
        return s_CanUseItemHook->CallOriginal<BOOL>(pThis, pItem, bIgnoreIdentifiedFlag);
    }, Hooks::Order::Early);



// ---------------------------------------------------------------------------
// Player characters are always Medium
// ---------------------------------------------------------------------------
//
// CNWSCreature::UpdateAppearanceDependantInfo sets m_nCreatureSize from the
// SIZECATEGORY column of appearance.2da. It runs on every appearance change:
// at load (PostProcess, so on every login, whatever CreatureSize the .bic
// holds), from SetCreatureAppearanceType, and from Polymorph and UnPolymorph.
// A PC given a Large appearance so became a Large creature, a greatsword was
// a one-handed weapon to them, and they could dual-wield a pair.
//
// Risenholm does not use size categories, so a player character is put back
// to Medium after each of those calls. That reaches everything the engine
// reads the size for, not only weapons: the size modifiers to AC, attack,
// and Hide, the knockdown size checks, unarmed damage, and GetCreatureSize in
// scripts. pw_mod_1st_login already set new characters Medium (a 2021 fix for
// druid wildshape), but the next appearance change or login undid it.
//
// A PC is CNWSCreatureStats::m_bIsPC, read from the character file's IsPC
// field before PostProcess, which copies it to m_bPlayerCharacter after this
// has run. A creature a player only possesses keeps the size of its own
// appearance. NWNX_Creature_SetSize still works on a PC until the next
// appearance change.
//
// Read from the 8193.37 decompilation and disassembly, 2026-10-02.
static Hooks::Hook s_UpdateAppearanceDependantInfoHook = Hooks::HookFunction(&CNWSCreature::UpdateAppearanceDependantInfo,
    +[](CNWSCreature *pThis) -> void
    {
        s_UpdateAppearanceDependantInfoHook->CallOriginal<void>(pThis);

        if (pThis->m_pStats && pThis->m_pStats->m_bIsPC)
            pThis->m_nCreatureSize = 3; // CREATURE_SIZE_MEDIUM
    }, Hooks::Order::Early);



// ---------------------------------------------------------------------------
// A split stack keeps its local variables
// ---------------------------------------------------------------------------
//
// CNWSItem::SplitItem makes the split-off stack with CopyItem(this, FALSE),
// and CopyItem's second argument is the only thing that decides whether it
// calls CopyScriptVars. So the new stack came out with no locals at all, and
// the module keeps item behaviour in them: a meal split off a stack lost
// IS_MEAL and BEFORE_USE_SCRIPT, so it skipped the meal cooldown and the
// town-or-campfire check and was eaten as a snack, and a snack lost
// FOOD_SCRIPT, so eating it cleared the eater's food buff instead of setting
// one. The half left behind is the original object and always kept them.
//
// The two halves of a stack are the same thing, so the new one gets a copy of
// the original's locals. CNWSCreature::SplitItem, the player's inventory
// split, is SplitItem's only caller, and it adds the new stack to an inventory
// only after this returns, so the locals are in place before anything sees it.
//
// Read from the 8193.37 disassembly, 2026-10-04.
static Hooks::Hook s_SplitItemHook = Hooks::HookFunction(&CNWSItem::SplitItem,
    +[](CNWSItem *pThis, int32_t nNumberToSplitOff) -> CNWSItem*
    {
        auto *pNewItem = s_SplitItemHook->CallOriginal<CNWSItem*>(pThis, nNumberToSplitOff);

        if (pNewItem)
            pNewItem->CopyScriptVars(&pThis->m_ScriptVars);

        return pNewItem;
    }, Hooks::Order::Early);



// ---------------------------------------------------------------------------
// A DM's saved character keeps its items' local variables
// ---------------------------------------------------------------------------
//
// A DM's character lives in the DM's own vault on their machine, never in the
// servervault, so saving one goes through CNWSPlayer::PackCreatureIntoMessage,
// which packs the creature for the client to write. That calls
// CNWSCreature::SaveCreature with its last flag set, and SaveCreature hands
// the flag to CNWSItem::SaveItem for every item, equipped or carried, and
// SaveItem to SaveContainerItems for whatever is in a bag. With the flag set,
// SaveItem skips CNWSObject::SaveObjectState, the item's local variables and
// effects. SaveServerCharacter passes 0, which is why a player's items keep
// theirs.
//
// The module keeps an item's whole scripted identity in locals (ITEM_POWER,
// ITEM_INSTABILITY, the base stats, the core bonus, the slot counts), so a
// Powered ring made with the Orb of Genesis and handed to another DM came
// back as a plain ring after that DM saved and logged in again. Its item
// properties survived; GetIsPoweredEquipment did not, and Examine fell back to
// the stock window (production, 2026-10-10).
//
// So while a DM's character is being packed, every item is saved the way a
// servervault save does it. Loading needs nothing: CNWSItem::LoadItem calls
// LoadObjectState unconditionally, and nothing on the load path clears an
// item's locals. A player's export is untouched -- the engine strips it on
// purpose, since a local-vault file is the player's to edit, and Risenholm's
// players are all servervault anyway. GetIsDM is the client having logged in
// as a DM.
//
// PackCreatureIntoMessage's only callers are the export reply and the
// character download reply. Read from the 8193.37 disassembly, 2026-10-10.
static bool s_bKeepItemStateInPack = false;

static Hooks::Hook s_PackCreatureIntoMessageHook = Hooks::HookFunction(&CNWSPlayer::PackCreatureIntoMessage,
    +[](CNWSPlayer *pThis) -> int32_t
    {
        bool bWas = s_bKeepItemStateInPack;
        s_bKeepItemStateInPack = pThis && pThis->GetIsDM();

        auto bResult = s_PackCreatureIntoMessageHook->CallOriginal<int32_t>(pThis);

        s_bKeepItemStateInPack = bWas;
        return bResult;
    }, Hooks::Order::Early);

static Hooks::Hook s_SaveItemHook = Hooks::HookFunction(&CNWSItem::SaveItem,
    +[](CNWSItem *pThis, CResGFF *pRes, CResStruct *pStruct, int32_t bExportingChar) -> int32_t
    {
        if (s_bKeepItemStateInPack)
            bExportingChar = false;

        return s_SaveItemHook->CallOriginal<int32_t>(pThis, pRes, pStruct, bExportingChar);
    }, Hooks::Order::Early);



// ---------------------------------------------------------------------------
// NUI window logging
// ---------------------------------------------------------------------------
//
// A window whose JSON the client cannot read -- the wrong shape in the layout
// or in a bind, e.g. an array where a colour object belongs -- is replaced on
// the client by an error box reading "[json.exception.type_error.304] cannot
// use at() with ...". The server does not validate NUI JSON, so nothing about
// it reaches the server log, and a player's report ("I got a json error while
// opening seeds") gives no way of telling which window it was: NuiCreate and
// NuiSetGroupLayout log nothing, and the engine's own NUI messages ("bind not
// found", "window does not exist") name no player. Reported 2026-09-28 on
// seed-cracking at an anvil, where the hammer swap rebuilds several windows
// at once, with no way to say which one failed.
//
// This logs every window the server sends a client, and every group layout
// it replaces, naming the character, the account, the window id and token,
// and the script that asked. Matching a report's time and character against
// these lines names the window.
//
// That names the window only when the player's report can be matched to one
// create. Leandra's, on 2026-10-28, could not: her first login after a restart
// sent eleven windows in five seconds, and the error box names none. So the
// JSON is also checked for the shapes the client reads with at(): every
// window's layout as it is sent, and every bind value as it is sent after.
// The client's JsonWindow::Initialize reads the bind values as well as the
// layout (nwmain-linux 0x883c10), so a bind holding the wrong shape fails
// there just as a bad layout does. A problem is logged as "NUI shape:" with
// the window, the JSON path or bind, and what was there; nothing is logged
// for a window that is sound. See CheckNuiShape below for what is checked.
//
// Hooked by symbol: SendServerToPlayerNui_Create and _SetLayout take an
// nlohmann::json, so the API headers leave them commented out. The json is
// passed through untouched as an opaque pointer. The window id is a
// std::string taken BY VALUE, which the Itanium ABI passes as a pointer to a
// caller-owned temporary; the caller also destroys it, so the pointer is
// forwarded as it came.
//
// Switch: NWNX_RISENHOLM_LOG_NUI (bool, default false).

static bool GetLogNui()
{
    static const bool s_bOn = []() -> bool
    {
        bool b = Config::Get<bool>("LOG_NUI", false);
        LOG_INFO("NUI window logging: %s", b ? "on" : "off");
        return b;
    }();

    return s_bOn;
}

static const bool s_bLogNuiLogged = (GetLogNui(), true);

// The innermost running script, or "(engine)" when none is -- a window can be
// sent from a DelayCommand closure, which runs under its originating script's
// name, but never from outside the VM.
static std::string GetNuiCallingScript()
{
    auto *pVM = Globals::VirtualMachine();

    if (pVM && pVM->m_nRecursionLevel >= 0 && pVM->m_nRecursionLevel < 8)
    {
        auto &script = pVM->m_pVirtualMachineScript[pVM->m_nRecursionLevel];

        if (!script.m_sScriptName.IsEmpty())
            return script.m_sScriptName.CStr();
    }

    return "(engine)";
}

// "Character (account)". The character is the PC, not whatever creature the
// player is driving, since NUI belongs to the client and a possessed creature's
// windows are the player's own.
static std::string GetNuiPlayerLabel(CNWSPlayer *pPlayer)
{
    std::string sAccount = pPlayer->GetPlayerName().CStr();
    auto *pCreature = Utils::AsNWSCreature(Utils::GetGameObject(pPlayer->m_oidPCObject));

    if (pCreature && pCreature->m_pStats)
        return std::string(pCreature->m_pStats->GetFullName().CStr()) + " (" + sAccount + ")";

    return "(" + sAccount + ")";
}

// The shape checks. Only the fields the client reads as an OBJECT are checked,
// since at() on anything else is exactly the reported error: a rect (x, y, w,
// h), a colour (r, g, b, a), a point (x, y), and an element (its "type" and
// the rest). Each may also be null, which the client takes as unset (a window
// with no size constraint passes null), or a bind, an object of its own whose
// value is then checked as it is sent. Scalars (a label's text, a width) are
// left alone: a wrong one there would be a different error, and nothing has
// reported one.

enum class NuiShape { Rect, Colour, Point };

static const char *GetNuiShapeName(NuiShape shape)
{
    switch (shape)
    {
        case NuiShape::Rect:   return "rect";
        case NuiShape::Colour: return "colour";
        default:               return "point";
    }
}

// What a bind used in an object field must hold. A bind inside a list's row
// template, or in a draw list item with "arrayBinds", holds an array with one
// entry per row; anywhere else, one value. bArray is true only while EVERY use
// seen is an array one, so a single plain use is enough to flag an array.
struct NuiBindShape
{
    NuiShape shape;
    bool bArray;
    std::string sPath;
};

using NuiBindShapes = std::unordered_map<std::string, NuiBindShape>;

// Per player and window token. Entries go when the window is destroyed, and
// any left by a window the engine dropped some other way (a create with an id
// already open replaces the old window) are cleared at the player's next
// create.
static std::unordered_map<uint64_t, NuiBindShapes> s_NuiBindShapes;

static uint64_t GetNuiShapeKey(CNWSPlayer *pPlayer, int32_t nToken)
{
    return (uint64_t(pPlayer->m_nPlayerID) << 32) | uint32_t(nToken);
}

static const char *GetNuiJsonTypeName(const json &j)
{
    return j.type_name();
}

// The value, cut short: enough to recognise in a log line.
static std::string GetNuiJsonExcerpt(const json &j)
{
    std::string s = j.dump(-1, ' ', true, json::error_handler_t::replace);
    return s.size() > 160 ? s.substr(0, 157) + "..." : s;
}

struct NuiShapeCheck
{
    CNWSPlayer *pPlayer;
    std::string sWindowId;
    int32_t nToken;
    NuiBindShapes *pBinds;
    int nProblems = 0;

    void Report(const std::string &sPath, const json &j, const char *sWanted)
    {
        // A broken window can repeat one fault per row; the first few say it.
        if (++nProblems > 5)
            return;

        LOG_WARNING("NUI shape: %s window '%s' token %d: %s is %s where %s belongs: %s (from %s)",
            GetNuiPlayerLabel(pPlayer).c_str(), sWindowId.c_str(), nToken, sPath.c_str(),
            GetNuiJsonTypeName(j), sWanted, GetNuiJsonExcerpt(j).c_str(), GetNuiCallingScript().c_str());
    }

    static bool IsBind(const json &j)
    {
        return j.is_object() && j.contains("bind") && j["bind"].is_string();
    }

    void NoteBind(const json &j, NuiShape shape, bool bArray, const std::string &sPath)
    {
        const std::string &sBind = j["bind"].get_ref<const std::string&>();
        auto it = pBinds->find(sBind);

        if (it == pBinds->end())
            pBinds->emplace(sBind, NuiBindShape{shape, bArray, sPath});
        else if (!bArray)
            it->second.bArray = false;
    }

    // An object field: a rect, a colour, or a point. A bind is noted, to be
    // checked when its value is sent.
    void CheckObjectField(const json &jParent, const char *sKey, NuiShape shape, bool bArray, const std::string &sPath)
    {
        auto it = jParent.find(sKey);

        if (it == jParent.end() || it->is_null())
            return;

        std::string sFieldPath = sPath + "." + sKey;

        if (IsBind(*it))
            NoteBind(*it, shape, bArray, sFieldPath);
        else if (!it->is_object())
            Report(sFieldPath, *it, GetNuiShapeName(shape));
    }

    void CheckDrawList(const json &jList, bool bInList, const std::string &sPath)
    {
        if (jList.is_null() || IsBind(jList))
            return;

        if (!jList.is_array())
        {
            Report(sPath, jList, "an array of draw list items");
            return;
        }

        for (size_t i = 0; i < jList.size(); i++)
        {
            const json &jItem = jList[i];
            std::string sItemPath = sPath + "[" + std::to_string(i) + "]";

            if (!jItem.is_object())
            {
                Report(sItemPath, jItem, "a draw list item");
                continue;
            }

            auto itArrays = jItem.find("arrayBinds");
            bool bArray = bInList || (itArrays != jItem.end() && itArrays->is_boolean() && itArrays->get<bool>());

            CheckObjectField(jItem, "color", NuiShape::Colour, bArray, sItemPath);
            CheckObjectField(jItem, "rect", NuiShape::Rect, bArray, sItemPath);
            CheckObjectField(jItem, "image_region", NuiShape::Rect, bArray, sItemPath);
            CheckObjectField(jItem, "a", NuiShape::Point, bArray, sItemPath);
            CheckObjectField(jItem, "b", NuiShape::Point, bArray, sItemPath);
            CheckObjectField(jItem, "ctrl0", NuiShape::Point, bArray, sItemPath);
            CheckObjectField(jItem, "ctrl1", NuiShape::Point, bArray, sItemPath);
            CheckObjectField(jItem, "c", NuiShape::Point, bArray, sItemPath);
        }
    }

    void CheckElement(const json &jElem, bool bInList, const std::string &sPath)
    {
        if (!jElem.is_object())
        {
            Report(sPath, jElem, "an element");
            return;
        }

        CheckObjectField(jElem, "foreground_color", NuiShape::Colour, bInList, sPath);
        CheckObjectField(jElem, "image_region", NuiShape::Rect, bInList, sPath);

        auto itDraw = jElem.find("draw_list");
        if (itDraw != jElem.end())
            CheckDrawList(*itDraw, bInList, sPath + ".draw_list");

        // A chart's slots each carry a colour.
        auto itType = jElem.find("type");
        auto itValue = jElem.find("value");
        if (itType != jElem.end() && *itType == "chart" && itValue != jElem.end() && itValue->is_array())
        {
            for (size_t i = 0; i < itValue->size(); i++)
            {
                if ((*itValue)[i].is_object())
                    CheckObjectField((*itValue)[i], "color", NuiShape::Colour, bInList, sPath + ".value[" + std::to_string(i) + "]");
            }
        }

        auto itChildren = jElem.find("children");
        if (itChildren != jElem.end() && !itChildren->is_null())
        {
            if (!itChildren->is_array())
                Report(sPath + ".children", *itChildren, "an array of elements");
            else
            {
                for (size_t i = 0; i < itChildren->size(); i++)
                    CheckElement((*itChildren)[i], bInList, sPath + ".children[" + std::to_string(i) + "]");
            }
        }

        // A list's row template is an array of cells, each [element, width,
        // variable]; everything bound inside it holds one value per row.
        auto itTemplate = jElem.find("row_template");
        if (itTemplate != jElem.end() && !itTemplate->is_null())
        {
            if (!itTemplate->is_array())
                Report(sPath + ".row_template", *itTemplate, "an array of cells");
            else
            {
                for (size_t i = 0; i < itTemplate->size(); i++)
                {
                    const json &jCell = (*itTemplate)[i];
                    std::string sCellPath = sPath + ".row_template[" + std::to_string(i) + "]";

                    if (!jCell.is_array() || jCell.empty())
                        Report(sCellPath, jCell, "a cell [element, width, variable]");
                    else
                        CheckElement(jCell[0], true, sCellPath + "[0]");
                }
            }
        }
    }

    void CheckWindow(const json &jWindow)
    {
        if (!jWindow.is_object())
        {
            Report("window", jWindow, "a window object");
            return;
        }

        CheckObjectField(jWindow, "geometry", NuiShape::Rect, false, "window");
        CheckObjectField(jWindow, "size_constraint", NuiShape::Rect, false, "window");
        CheckObjectField(jWindow, "edge_constraint", NuiShape::Rect, false, "window");

        auto itRoot = jWindow.find("root");
        if (itRoot == jWindow.end())
            Report("window.root", json(), "an element");
        else
            CheckElement(*itRoot, false, "window.root");
    }

    // A value sent for a bind noted above.
    void CheckBindValue(const std::string &sBind, const json &jValue)
    {
        auto it = pBinds->find(sBind);

        if (it == pBinds->end() || jValue.is_null() || jValue.is_object())
            return;

        const NuiBindShape &bind = it->second;
        std::string sWhere = "bind '" + sBind + "' (used at " + bind.sPath + ")";

        if (!jValue.is_array() || !bind.bArray)
        {
            Report(sWhere, jValue, GetNuiShapeName(bind.shape));
            return;
        }

        for (size_t i = 0; i < jValue.size(); i++)
        {
            if (!jValue[i].is_null() && !jValue[i].is_object())
            {
                Report(sWhere + "[" + std::to_string(i) + "]", jValue[i], GetNuiShapeName(bind.shape));
                return;
            }
        }
    }
};

static std::string GetNuiWindowId(CNWSPlayer *pPlayer, int32_t nToken)
{
    auto &windows = pPlayer->m_cNuiState.m_windows;
    auto it = windows.find(nToken);
    return it != windows.end() ? it->second.m_id : std::string();
}

// A window's layout, as it is created. Starts the window's bind record afresh,
// and drops any the player's closed windows left behind.
static void CheckNuiWindowShape(CNWSPlayer *pPlayer, int32_t nToken, const std::string &sId, const json &jWindow)
{
    auto &windows = pPlayer->m_cNuiState.m_windows;

    for (auto it = s_NuiBindShapes.begin(); it != s_NuiBindShapes.end(); )
    {
        bool bThisPlayer = (it->first >> 32) == pPlayer->m_nPlayerID;
        int32_t nOtherToken = int32_t(uint32_t(it->first));

        if (bThisPlayer && nOtherToken != nToken && windows.find(nOtherToken) == windows.end())
            it = s_NuiBindShapes.erase(it);
        else
            ++it;
    }

    NuiBindShapes &binds = s_NuiBindShapes[GetNuiShapeKey(pPlayer, nToken)];
    binds.clear();

    NuiShapeCheck check{pPlayer, sId, nToken, &binds};
    check.CheckWindow(jWindow);
}

// A group's new children: their binds join the window's record.
static void CheckNuiLayoutShape(CNWSPlayer *pPlayer, int32_t nToken, const std::string &sElement, const json &jLayout)
{
    NuiBindShapes &binds = s_NuiBindShapes[GetNuiShapeKey(pPlayer, nToken)];
    NuiShapeCheck check{pPlayer, GetNuiWindowId(pPlayer, nToken), nToken, &binds};
    check.CheckElement(jLayout, false, "layout '" + sElement + "'");
}

static Hooks::Hook s_NuiCreateHook;
static Hooks::Hook s_NuiSetLayoutHook;
static Hooks::Hook s_NuiBindsHook;
static Hooks::Hook s_NuiDestroyHook;

static Hooks::Hook HookNuiByName(const char *sSymbol, void *pHandler)
{
    void *pTarget = dlsym(RTLD_DEFAULT, sSymbol);

    if (!pTarget)
    {
        LOG_ERROR("%s not found; NUI window logging is incomplete", sSymbol);
        return nullptr;
    }

    return Hooks::HookFunction(pTarget, pHandler, Hooks::Order::Earliest);
}

static const bool s_bLogNuiHooked = []() -> bool
{
    if (!GetLogNui())
        return false;

    s_NuiCreateHook = HookNuiByName(
        "_ZN11CNWSMessage28SendServerToPlayerNui_CreateEP10CNWSPlayeriNSt7__cxx1112basic_stringIcSt11char_traitsIcESaIcEEERKN8nlohmann10basic_jsonISt3mapSt6vectorS7_blmdSaNS8_14adl_serializerESB_IhSaIhEEEE",
        (void*)+[](CNWSMessage *pMessage, CNWSPlayer *pPlayer, int32_t nToken, const std::string *pId, const void *pJson) -> int32_t
        {
            if (pPlayer)
            {
                LOG_INFO("NUI create: %s window '%s' token %d from %s",
                    GetNuiPlayerLabel(pPlayer).c_str(), pId ? pId->c_str() : "", nToken, GetNuiCallingScript().c_str());

                // Only ever a log line: a fault in the check must not stop the
                // window going out.
                try
                {
                    if (pJson)
                        CheckNuiWindowShape(pPlayer, nToken, pId ? *pId : std::string(), *static_cast<const json*>(pJson));
                }
                catch (const std::exception &e)
                {
                    LOG_ERROR("NUI shape check failed on create: %s", e.what());
                }
            }

            return s_NuiCreateHook->CallOriginal<int32_t>(pMessage, pPlayer, nToken, pId, pJson);
        });

    s_NuiSetLayoutHook = HookNuiByName(
        "_ZN11CNWSMessage31SendServerToPlayerNui_SetLayoutEP10CNWSPlayeriRK10CExoStringRKN8nlohmann10basic_jsonISt3mapSt6vectorNSt7__cxx1112basic_stringIcSt11char_traitsIcESaIcEEEblmdSaNS5_14adl_serializerES8_IhSaIhEEEE",
        (void*)+[](CNWSMessage *pMessage, CNWSPlayer *pPlayer, int32_t nToken, const CExoString *pElement, const void *pJson) -> int32_t
        {
            if (pPlayer)
            {
                // The token is all the engine passes; its window id is in the
                // player's NUI state, which the layout command has just looked
                // the token up in, so it is there.
                std::string sId = GetNuiWindowId(pPlayer, nToken);

                LOG_INFO("NUI layout: %s window '%s' token %d element '%s' from %s",
                    GetNuiPlayerLabel(pPlayer).c_str(), sId.c_str(), nToken,
                    pElement ? pElement->CStr() : "", GetNuiCallingScript().c_str());

                try
                {
                    if (pJson)
                        CheckNuiLayoutShape(pPlayer, nToken, pElement ? pElement->CStr() : "", *static_cast<const json*>(pJson));
                }
                catch (const std::exception &e)
                {
                    LOG_ERROR("NUI shape check failed on layout: %s", e.what());
                }
            }

            return s_NuiSetLayoutHook->CallOriginal<int32_t>(pMessage, pPlayer, nToken, pElement, pJson);
        });

    // Bind values, sent as each NuiSetBind runs. The vector is taken by
    // reference, so it is hooked and forwarded as a pointer, and walked by
    // hand: the engine's BindUpdate is 64 bytes, while NWNX's API header
    // declares one of 56 (nwn_api.hpp), so iterating it as the header's type
    // read the second update from the middle of the first and crashed hashing
    // a garbage name (dev, 2026-10-28). SendServerToPlayerNui_Binds itself
    // reads the token at +4, the name's std::string at +8, and the value at
    // +0x28, stepping 0x40 (nwserver-linux 0x5c42e2). What the last 8 bytes
    // hold was not looked into.
    s_NuiBindsHook = HookNuiByName(
        "_ZN11CNWSMessage27SendServerToPlayerNui_BindsEP10CNWSPlayerRKSt6vectorIN3Nui4JSON10BindUpdateESaIS5_EE",
        (void*)+[](CNWSMessage *pMessage, CNWSPlayer *pPlayer, const void *pUpdates) -> int32_t
        {
            struct EngineBindUpdate
            {
                uint32_t m_player;
                int32_t m_token;
                std::string m_bind;
                json m_value;
                uint64_t m_unknown;
            };
            static_assert(sizeof(EngineBindUpdate) == 0x40, "the engine's BindUpdate is 64 bytes");
            static_assert(offsetof(EngineBindUpdate, m_bind) == 0x08, "name at +8");
            static_assert(offsetof(EngineBindUpdate, m_value) == 0x28, "value at +0x28");

            if (pPlayer && pUpdates)
            {
                try
                {
                    // A std::vector is three pointers: begin, end, capacity.
                    auto *pRange = static_cast<const EngineBindUpdate* const*>(pUpdates);

                    for (const EngineBindUpdate *pUpdate = pRange[0]; pUpdate < pRange[1]; ++pUpdate)
                    {
                        auto it = s_NuiBindShapes.find(GetNuiShapeKey(pPlayer, pUpdate->m_token));

                        if (it == s_NuiBindShapes.end())
                            continue;

                        NuiShapeCheck check{pPlayer, GetNuiWindowId(pPlayer, pUpdate->m_token), pUpdate->m_token, &it->second};
                        check.CheckBindValue(pUpdate->m_bind, pUpdate->m_value);
                    }
                }
                catch (const std::exception &e)
                {
                    LOG_ERROR("NUI shape check failed on binds: %s", e.what());
                }
            }

            return s_NuiBindsHook->CallOriginal<int32_t>(pMessage, pPlayer, pUpdates);
        });

    s_NuiDestroyHook = HookNuiByName(
        "_ZN11CNWSMessage29SendServerToPlayerNui_DestroyEP10CNWSPlayeri",
        (void*)+[](CNWSMessage *pMessage, CNWSPlayer *pPlayer, int32_t nToken) -> int32_t
        {
            if (pPlayer)
                s_NuiBindShapes.erase(GetNuiShapeKey(pPlayer, nToken));

            return s_NuiDestroyHook->CallOriginal<int32_t>(pMessage, pPlayer, nToken);
        });

    return true;
}();

// ---------------------------------------------------------------------------
// RPC: run a script for a request from outside the game, and send back its answer
// ---------------------------------------------------------------------------
//
// Wellkeeper (the DMs' web tool) reached the game only through MySQL: it wrote
// a row, and a script polling that table on a DelayCommand picked it up some
// seconds later. That is slow, costs a query per poll with nothing to find,
// and cannot answer -- "where is this character standing" has no row to read.
//
// This is a small HTTP listener inside the server process. A request's body is
// handed to a script on the main thread at the top of the next server frame
// (Tasks::QueueOnMainThread, drained by Core's MainLoop hook before the frame
// runs), and whatever the script passes to SetRpcResponse goes back as the
// reply. A round trip is one frame, about 16ms on an idle server, and nothing
// runs at all between requests.
//
//   POST /rpc/<name>   Authorization: Bearer <NWNX_RISENHOLM_RPC_SECRET>
//   body         anything; the module's scripts take a JSON object
//   200          the script's answer, sent as application/json
//   401          wrong or missing secret
//   404          no such script
//   500          the script ran and set no answer
//   503          no module is loaded yet
//   504          the main thread did not get to it within 5 seconds
//
// The path names the script: /rpc/teleport runs pw_rpc_teleport. The module
// keeps one script for each thing the outside world may ask of it, all under
// that prefix, and the prefix is the boundary. <name> is put after it and
// nothing else is ever run, so that holding the secret is leave to call what
// the module wrote to be called this way, not to run any script it has
// (pw_mod_load, a DM tool). A name is lower-case letters, digits, and
// underscores, and short enough for the whole to be a resref.
//
// The script runs with the module as OBJECT_SELF and reads the body with
// GetRpcRequest. Only one runs at a time, since they all run on the main
// thread, so "the current request" is a single pointer.
//
// A request that timed out is marked abandoned and is NOT run when the main
// thread finally reaches it: an action nobody is waiting on any more (a
// teleport, say) must not land half a minute late, after its sender has been
// told it failed and has maybe tried something else. The mark is checked as
// the task starts, so a script already running when the wait ends still
// finishes; its sender is told 504 regardless.
//
// The listener's worker threads never touch the engine. They parse HTTP, queue
// the task, and block on its future.
//
// Keep-alive is off (one request per connection). The pool is four threads,
// and an idle kept-alive connection would hold one of them for its whole
// timeout.
//
// What it is and is not protected against. It is plain HTTP with a shared
// secret, for a loopback or a private container network on one host; it must
// never be published. Within that:
//
// - The secret is checked BEFORE the body is read (a pre-routing handler), so
//   a sender without it gets nothing buffered on its behalf but its headers.
//   The first version checked in the route handler, by which time the library
//   had read the whole body, and an attack on the dev server on 2026-10-02
//   showed what that was worth: cpp-httplib 0.16.2 took a 64 MiB chunked body
//   from an unauthenticated sender straight past the 64 KiB payload limit, and
//   200,000 header lines likewise, the process growing to match. External/
//   httplib.h is now 0.57.1, which caps a request at 100 header lines of 8 KiB
//   and applies the payload limit to chunked bodies too.
// - A rejected request is logged with its sender's address, at most once
//   every ten seconds, so that probing shows up in the server log without
//   being able to flood it.
// - Anything that can connect can still DENY the listener: each silent
//   connection holds a worker until its two-second read timeout, and there are
//   four workers. The queue behind them is capped, so such a flood is turned
//   away rather than stored. It costs the game itself nothing, because no
//   worker touches the main thread until a request has authenticated.
// - A sender WITH the secret can spend main-thread time: every request runs a
//   script. Keep the secret to the one service that needs it.
//
// Switches (all NWNX_RISENHOLM_*):
//   RPC_PORT    port to listen on. Unset or 0: no listener at all.
//   RPC_SECRET  shared secret, at least 16 characters. Required: with a port
//               and no secret, or a short one, the listener refuses to start
//               rather than run open. Generate one: openssl rand -hex 32
//   RPC_BIND    address to bind [127.0.0.1]. In Docker this must be 0.0.0.0
//               for another container to reach it; do NOT publish the port.
//   RPC_SCRIPT_PREFIX  what every RPC script's name starts with [pw_rpc_].
//               Must not be empty, which would make every script callable.

struct RpcCall
{
    std::string sRequest;
    std::string sResponse;
    bool bAnswered = false;
    std::atomic<bool> bAbandoned { false };
    std::promise<void> done;
};

// The call whose script is running. Main thread only.
static RpcCall *s_pRpcCall = nullptr;

// Constant time in the length of the secret, so that a wrong guess's timing
// says nothing about how much of it was right.
static bool RpcSecretMatches(const std::string &sGiven, const std::string &sExpected)
{
    unsigned char nDiff = sGiven.size() == sExpected.size() ? 0 : 1;

    for (size_t i = 0; i < sExpected.size(); i++)
        nDiff |= (unsigned char)(i < sGiven.size() ? sGiven[i] : 0) ^ (unsigned char)sExpected[i];

    return nDiff == 0;
}

// Whether a string is made only of what a script's name may be. Upper case is
// left out on purpose: resrefs are lower case, and one name per script keeps
// the log readable.
static bool RpcIsResRefText(const std::string &s)
{
    for (char c : s)
    {
        if (!((c >= 'a' && c <= 'z') || (c >= '0' && c <= '9') || c == '_'))
            return false;
    }

    return true;
}

static const bool s_bRpcListening = []() -> bool
{
    int nPort = Config::Get<int>("RPC_PORT", 0);

    if (nPort <= 0)
    {
        LOG_INFO("RPC listener: off");
        return false;
    }

    std::string sSecret = Config::Get<std::string>("RPC_SECRET", "");

    // Guessing is the one attack the secret has to stand up to on its own, and
    // a short one does not. Its length is all that is ever logged of it.
    if (sSecret.size() < 16)
    {
        LOG_ERROR("RPC listener: NWNX_RISENHOLM_RPC_PORT is set but NWNX_RISENHOLM_RPC_SECRET is %s; not listening",
            sSecret.empty() ? "not" : "shorter than 16 characters");
        return false;
    }

    std::string sBind   = Config::Get<std::string>("RPC_BIND", "127.0.0.1");
    std::string sPrefix = Config::Get<std::string>("RPC_SCRIPT_PREFIX", "pw_rpc_");

    // The prefix is what keeps a request to the scripts written for it. An
    // empty one would make every script in the module callable, and one that
    // leaves no room for a name makes none.
    if (sPrefix.empty() || sPrefix.size() >= 16 || !RpcIsResRefText(sPrefix))
    {
        LOG_ERROR("RPC listener: NWNX_RISENHOLM_RPC_SCRIPT_PREFIX '%s' is not 1 to 15 of a-z, 0-9, and _; not listening", sPrefix.c_str());
        return false;
    }

    // Never freed: its thread is detached and runs until the process exits,
    // and tearing a listening server down from a static destructor at exit is
    // a crash waiting for the wrong moment.
    auto *pServer = new httplib::Server();

    // Four workers and no more, with at most 32 connections waiting for one:
    // past that a new connection is closed at once instead of queued.
    pServer->new_task_queue = [] { return new httplib::ThreadPool(4, 4, 32); };
    pServer->set_keep_alive_max_count(1);
    pServer->set_payload_max_length(64 * 1024);
    pServer->set_read_timeout(2, 0);
    pServer->set_write_timeout(5, 0);

    // Runs once the headers are in and before any of the body is read, which
    // is the point of doing it here rather than in the route.
    pServer->set_pre_routing_handler([sSecret](const httplib::Request &req, httplib::Response &res)
    {
        if (RpcSecretMatches(req.get_header_value("Authorization"), "Bearer " + sSecret))
            return httplib::Server::HandlerResponse::Unhandled;

        static std::atomic<int64_t> s_nLastLogged { 0 };
        static std::atomic<uint32_t> s_nUnlogged { 0 };

        int64_t nNow = std::chrono::duration_cast<std::chrono::seconds>(
            std::chrono::steady_clock::now().time_since_epoch()).count();
        int64_t nLast = s_nLastLogged.load();

        if (nNow - nLast >= 10 && s_nLastLogged.compare_exchange_strong(nLast, nNow))
        {
            LOG_WARNING("RPC listener: rejected a request from %s with a wrong or missing secret (%u more since the last such line)",
                req.remote_addr.c_str(), s_nUnlogged.exchange(0));
        }
        else
        {
            s_nUnlogged++;
        }

        res.status = 401;
        res.set_content("{\"error\":\"Unauthorised.\"}", "application/json");
        return httplib::Server::HandlerResponse::Handled;
    });

    pServer->Post("/rpc/:name", [sPrefix](const httplib::Request &req, httplib::Response &res)
    {
        // Checked here, on the worker, so that a name that could not be a
        // script never costs the main thread anything.
        auto name = req.path_params.find("name");
        std::string sScript = sPrefix + (name != req.path_params.end() ? name->second : "");

        if (sScript.size() <= sPrefix.size() || sScript.size() > 16 || !RpcIsResRefText(sScript))
        {
            res.status = 404;
            res.set_content("{\"error\":\"No such RPC script.\"}", "application/json");
            return;
        }

        auto pCall = std::make_shared<RpcCall>();
        pCall->sRequest = req.body;
        auto done = pCall->done.get_future();

        // How far the main thread got: written there, read here once `done`
        // is ready.
        enum { NoModule, NoScript, Ran };
        auto pReached = std::make_shared<int>(NoModule);

        Tasks::QueueOnMainThread([pCall, pReached, sScript]()
        {
            if (!pCall->bAbandoned.load())
            {
                if (auto *pModule = Utils::GetModule())
                {
                    // Asked rather than found out by running it: a script
                    // that is not there and one that set no answer would
                    // otherwise look the same.
                    if (Globals::ExoResMan()->Exists(CResRef(sScript.c_str()), Constants::ResRefType::NCS, nullptr))
                    {
                        *pReached = Ran;
                        s_pRpcCall = pCall.get();
                        Utils::ExecuteScript(sScript, pModule->m_idSelf);
                        s_pRpcCall = nullptr;
                    }
                    else
                    {
                        *pReached = NoScript;
                    }
                }
            }

            pCall->done.set_value();
        });

        if (done.wait_for(std::chrono::seconds(5)) != std::future_status::ready)
        {
            pCall->bAbandoned.store(true);
            res.status = 504;
            res.set_content("{\"error\":\"The game server did not answer in time.\"}", "application/json");
            return;
        }

        if (*pReached == NoModule)
        {
            res.status = 503;
            res.set_content("{\"error\":\"The module is not loaded yet.\"}", "application/json");
            return;
        }

        if (*pReached == NoScript)
        {
            res.status = 404;
            res.set_content("{\"error\":\"No such RPC script.\"}", "application/json");
            return;
        }

        if (!pCall->bAnswered)
        {
            res.status = 500;
            res.set_content("{\"error\":\"The game's RPC script gave no answer.\"}", "application/json");
            return;
        }

        res.set_content(pCall->sResponse, "application/json");
    });

    if (!pServer->bind_to_port(sBind, nPort))
    {
        LOG_ERROR("RPC listener: could not bind %s:%d; not listening", sBind.c_str(), nPort);
        delete pServer;
        return false;
    }

    std::thread([pServer]() { pServer->listen_after_bind(); }).detach();

    LOG_INFO("RPC listener: %s:%d, scripts '%s*'", sBind.c_str(), nPort, sPrefix.c_str());
    return true;
}();

NWNX_EXPORT ArgumentStack GetRpcRequest(ArgumentStack&&)
{
    return s_pRpcCall ? s_pRpcCall->sRequest : std::string();
}

NWNX_EXPORT ArgumentStack SetRpcResponse(ArgumentStack&& args)
{
    auto sResponse = args.extract<std::string>();

    if (s_pRpcCall)
    {
        s_pRpcCall->sResponse = std::move(sResponse);
        s_pRpcCall->bAnswered = true;
    }

    return {};
}

// ---------------------------------------------------------------------------
// Damage level base (moodlets)
// ---------------------------------------------------------------------------
//
// The health line under a creature's name on mouse-over ("Unscathed") is a row
// of damagelevels.2da, and the SERVER picks the row: CNWSObject::GetDamageLevel
// turns the HP fraction into 0-4 (5 is dead), and the object update writes that
// one byte (WriteGameObjUpdate_UpdateObject, flag 0x800) for the client to look
// up. Each update compares the byte last sent with a fresh GetDamageLevel, so a
// change here reaches every observer on the next update with nothing else to do.
//
// NWNX_Creature_OverrideDamageLevel pins the row to one value, which suits a
// state like Subdued but freezes the health text. This instead shifts the five
// live HP levels by a base, so a creature with base 8 shows rows 8-12 and still
// tracks its HP. pw_inc_mood gives each mood a block of five rows with its own
// strrefs, and sends those strrefs to each player with SetTlkOverride. Anything
// above 4 -- dead, or another plugin's override (Creature's hook is Late, inside
// this one) -- passes through untouched.
//
// Keyed by object id rather than stored on the object: this runs for every
// object in every update to every player, and the map is usually empty. A PC
// keeps its id over a relog, so an entry outlives a logout; pw_inc_mood sets it
// again at login anyway.
static std::unordered_map<ObjectID, uint8_t> s_DamageLevelBase;

static Hooks::Hook s_GetDamageLevelHook = Hooks::HookFunction(&CNWSObject::GetDamageLevel,
    +[](CNWSObject *pThis) -> uint8_t
    {
        auto nLevel = s_GetDamageLevelHook->CallOriginal<uint8_t>(pThis);

        if (nLevel > 4 || s_DamageLevelBase.empty())
            return nLevel;

        auto it = s_DamageLevelBase.find(pThis->m_idSelf);
        return it == s_DamageLevelBase.end() ? nLevel : static_cast<uint8_t>(it->second + nLevel);
    }, Hooks::Order::Early);

NWNX_EXPORT ArgumentStack SetDamageLevelBase(ArgumentStack&& args)
{
    auto oidObject = args.extract<ObjectID>();
    auto nBase     = args.extract<int32_t>();
      ASSERT_OR_THROW(nBase <= 251); // the row is one byte, and the base carries up to +4

    if (nBase <= 0)
        s_DamageLevelBase.erase(oidObject);
    else
        s_DamageLevelBase[oidObject] = static_cast<uint8_t>(nBase);

    return {};
}


// ---------------------------------------------------------------------------
// Text bubble override per viewer
// ---------------------------------------------------------------------------
//
// SetObjectTextBubbleOverride puts text into an object's mouse-over and TAB
// bubble: in place of it, before it, or after the health line. It is one string
// per object, the same for everyone. This lets a script give one viewer a text of
// their own for one object, which the module's hover resources use
// (pw_inc_hoverres) to show only those viewers who have read a player.
//
// How the engine sends it, from the 8193.37 decompilation and the client's code
// (2026-11-08): CNWSObject holds the mode and text (m_nTextBubbleOverrideType,
// 0x268, and m_sTextBubbleOverrideText, 0x270). Each player's CLastUpdateObject
// keeps a copy of what that player was last sent; ComputeUpdateRequired compares
// the two and sets flag 0x400000 on a difference, WriteGameObjUpdate_UpdateObject
// writes the pair, and StoreValuesInLastUpdateObject (through
// UpdateLastUpdateObject) copies it into the player's record. The client takes
// the text as it comes, with no TLK parsing, so colour codes and newlines work,
// and refreshes an open bubble when an update carries the flag.
//
// Since each of those three runs for one player and one object, the viewer's own
// text is swapped into the object around each call and swapped back after it. The
// player's record then holds the viewer's text, and the comparison finds a change
// to it the next update, so nothing needs sending by hand. The swap trades the
// string's pointer and length, so it allocates nothing; none of the three runs a
// script, so the entry cannot move while it is swapped in. Optimizations'
// LuoLookup calls the same three functions, so it goes through these hooks too.
//
// A viewer is matched on the creature its player is controlling, then on the
// player's own character, so either may be passed. An object with no entry for a
// viewer shows that viewer its own override, as before. Entries are held by object
// id and not saved, and outlive a logout until ClearTextBubbleOverrides.
static_assert(offsetof(CNWSObject, m_nTextBubbleOverrideType) == 0x268, "CNWSObject layout changed");
static_assert(offsetof(CNWSObject, m_sTextBubbleOverrideText) == 0x270, "CNWSObject layout changed");
static_assert(offsetof(CExoString, m_nStringLength) == 8, "CExoString layout changed");

struct ViewerTextBubble
{
    int32_t nType;
    CExoString sText;
};

static std::unordered_map<ObjectID, std::unordered_map<ObjectID, ViewerTextBubble>> s_ViewerTextBubbles;

static ViewerTextBubble *FindViewerTextBubble(CNWSPlayer *pPlayer, CNWSObject *pObject)
{
    if (s_ViewerTextBubbles.empty() || !pPlayer || !pObject)
        return nullptr;

    auto it = s_ViewerTextBubbles.find(pObject->m_idSelf);
    if (it == s_ViewerTextBubbles.end())
        return nullptr;

    auto &viewers = it->second;
    auto v = viewers.find(pPlayer->m_oidNWSObject);
    if (v == viewers.end())
        v = viewers.find(pPlayer->m_oidPCObject);

    return v == viewers.end() ? nullptr : &v->second;
}

static void SwapViewerTextBubble(CNWSObject *pObject, ViewerTextBubble *pEntry)
{
    std::swap(pObject->m_nTextBubbleOverrideType, pEntry->nType);
    // All three fields: the engine reads the length (m_nStringLength, 0x278)
    // as well as the pointer. Swapping the pointer and the buffer size alone
    // sent each viewer their text cut to the length of the object's own
    // override, so to nothing on an object without one (seen 2026-11-08).
    std::swap(pObject->m_sTextBubbleOverrideText.m_sString, pEntry->sText.m_sString);
    std::swap(pObject->m_sTextBubbleOverrideText.m_nStringLength, pEntry->sText.m_nStringLength);
    std::swap(pObject->m_sTextBubbleOverrideText.m_nBufferLength, pEntry->sText.m_nBufferLength);
}

// Swaps the viewer's text in for the life of the guard.
struct ViewerTextBubbleGuard
{
    CNWSObject *m_pObject;
    ViewerTextBubble *m_pEntry;

    ViewerTextBubbleGuard(CNWSPlayer *pPlayer, CNWSObject *pObject)
        : m_pObject(pObject), m_pEntry(FindViewerTextBubble(pPlayer, pObject))
    {
        if (m_pEntry) SwapViewerTextBubble(m_pObject, m_pEntry);
    }

    ~ViewerTextBubbleGuard()
    {
        if (m_pEntry) SwapViewerTextBubble(m_pObject, m_pEntry);
    }
};

static Hooks::Hook s_ViewerBubbleComputeHook = Hooks::HookFunction(&CNWSMessage::ComputeUpdateRequired,
    +[](CNWSMessage *pThis, CNWSPlayer *pPlayer, CNWSObject *pObject, CLastUpdateObject *pLUO, BOOL bPlayerObject) -> uint32_t
    {
        ViewerTextBubbleGuard guard(pPlayer, pObject);
        return s_ViewerBubbleComputeHook->CallOriginal<uint32_t>(pThis, pPlayer, pObject, pLUO, bPlayerObject);
    }, Hooks::Order::Early);

static Hooks::Hook s_ViewerBubbleWriteHook = Hooks::HookFunction(&CNWSMessage::WriteGameObjUpdate_UpdateObject,
    +[](CNWSMessage *pThis, CNWSPlayer *pPlayer, CNWSObject *pObject, CLastUpdateObject *pLUO,
        uint32_t nObjectUpdatesRequired, uint32_t nObjectAppearanceUpdatesRequired) -> void
    {
        ViewerTextBubbleGuard guard(pPlayer, pObject);
        s_ViewerBubbleWriteHook->CallOriginal<void>(pThis, pPlayer, pObject, pLUO,
                                                    nObjectUpdatesRequired, nObjectAppearanceUpdatesRequired);
    }, Hooks::Order::Early);

static Hooks::Hook s_ViewerBubbleStoreHook = Hooks::HookFunction(&CNWSMessage::StoreValuesInLastUpdateObject,
    +[](CNWSMessage *pThis, CNWSPlayer *pPlayer, CLastUpdateObject *pLUO, CNWSObject *pObject,
        uint32_t nObjectUpdatesRequired, uint32_t nObjectAppearanceUpdatesRequired) -> void
    {
        ViewerTextBubbleGuard guard(pPlayer, pObject);
        s_ViewerBubbleStoreHook->CallOriginal<void>(pThis, pPlayer, pLUO, pObject,
                                                    nObjectUpdatesRequired, nObjectAppearanceUpdatesRequired);
    }, Hooks::Order::Early);

NWNX_EXPORT ArgumentStack SetTextBubbleOverrideFor(ArgumentStack&& args)
{
    auto oidObject = args.extract<ObjectID>();
    auto oidViewer = args.extract<ObjectID>();
    auto nType     = args.extract<int32_t>();
    auto sText     = args.extract<std::string>();
      ASSERT_OR_THROW(nType >= 0 && nType <= 3);

    if (nType == 0)
    {
        auto it = s_ViewerTextBubbles.find(oidObject);
        if (it != s_ViewerTextBubbles.end())
        {
            it->second.erase(oidViewer);
            if (it->second.empty())
                s_ViewerTextBubbles.erase(it);
        }
        return {};
    }

    auto &entry = s_ViewerTextBubbles[oidObject][oidViewer];
    entry.nType = nType;
    if (sText != entry.sText.CStr())
        entry.sText = sText.c_str();

    return {};
}

NWNX_EXPORT ArgumentStack GetTextBubbleOverrideFor(ArgumentStack&& args)
{
    auto oidObject = args.extract<ObjectID>();
    auto oidViewer = args.extract<ObjectID>();

    auto it = s_ViewerTextBubbles.find(oidObject);
    if (it == s_ViewerTextBubbles.end())
        return std::string("");

    auto v = it->second.find(oidViewer);
    return std::string(v == it->second.end() ? "" : v->second.sText.CStr());
}

NWNX_EXPORT ArgumentStack ClearTextBubbleOverrides(ArgumentStack&& args)
{
    auto oidObject = args.extract<ObjectID>();

    s_ViewerTextBubbles.erase(oidObject);

    for (auto it = s_ViewerTextBubbles.begin(); it != s_ViewerTextBubbles.end();)
    {
        it->second.erase(oidObject);
        it = it->second.empty() ? s_ViewerTextBubbles.erase(it) : std::next(it);
    }

    return {};
}


// ---------------------------------------------------------------------------------------------
// Store markup above 1000%
// ---------------------------------------------------------------------------------------------
//
// NWNX_Store_SetMarkUp refuses anything above 1000, a limit of the plugin's own: the engine holds
// m_nMarkUp as an int32, reads it as a short in CNWSStore::GetCustomerSellRate (adding the
// customer's signed-byte adjustment), and sends that short to the client in
// SendServerToPlayerOpenStoreInventory (WriteSHORT, read from the disassembly 2026-10-14). So the
// real ceiling is 32767 less the adjustment. A refusal throws and leaves the old markup in place,
// which had the Millers' Provisioner selling taxed Snacks at the blueprint's 100 when scarcity and
// the village's sales tax together asked for 1142.

static constexpr int32_t RH_STORE_MAX_MARKUP = 30000;

NWNX_EXPORT ArgumentStack SetStoreMarkUp(ArgumentStack&& args)
{
    if (auto *pStore = Utils::PopStore(args))
    {
        const auto nValue = args.extract<int32_t>();
          ASSERT_OR_THROW(nValue >= 1);
          ASSERT_OR_THROW(nValue <= RH_STORE_MAX_MARKUP);
        pStore->m_nMarkUp = nValue;
    }
    return {};
}


// ---------------------------------------------------------------------------------------------
// Removing a weapon hit's queued immunity messages
// ---------------------------------------------------------------------------------------------
//
// A weapon hit's damage immunity is worked out in GetDamageRoll, before the NWNX_Damage attack
// event runs, by CNWSObject::DoDamageImmunity. With an attacker given and its last argument 1, it
// does not send "Damage Immunity absorbs" there and then: it builds a CNWCCMessageData of type 0
// (Integer 0 the feedback id 62, Integer 1 the amount absorbed, Integer 2 the damage type's flag,
// ObjectID 0 the target) and adds it to the attacker's current attack's m_alstPendingFeedback
// (read from the disassembly, 2026-10-20). SignalMeleeDamage and SignalRangedDamage post that
// list as EVENT_FEEDBACK_MESSAGE events, a ranged one delayed by the projectile's flight and by
// each earlier shot of the flurry.
//
// The module's Energy Affinity replaces a damage type's number in the attack event, with the
// target's lowest immunity of any type in place of that type's own, so the queued message reports
// an amount that was never taken. It used to hide feedback 62 for everyone for half a second,
// which a bolt's flight outlasted, and which hid immunity that really did apply as well. This
// removes the stale entries from the one attack instead.

NWNX_EXPORT ArgumentStack RemoveAttackImmunityFeedback(ArgumentStack&& args)
{
    auto *pCreature          = Utils::PopCreature(args);
    const auto nAttackNumber = args.extract<int32_t>();
    const auto nDamageTypes  = args.extract<int32_t>();

    if (!pCreature || !pCreature->m_pcCombatRound || nAttackNumber < 1 || !nDamageTypes)
        return {};

    // 1-based, as NWNX_Damage's attack event data gives it.
    auto *pAttackData = pCreature->m_pcCombatRound->GetAttack(nAttackNumber - 1);
    if (!pAttackData)
        return {};

    auto &lstFeedback = pAttackData->m_alstPendingFeedback;

    for (int32_t i = lstFeedback.num - 1; i >= 0; i--)
    {
        auto *pData = lstFeedback[i];

        if (!pData || pData->m_nType != 0 || pData->m_nParamInteger.num < 3)
            continue;

        if (pData->m_nParamInteger[0] != 62/*Damage Immunity Feedback*/ || !(pData->m_nParamInteger[2] & nDamageTypes))
            continue;

        // The list owns its entries; the feedback events take them over only once the attack is signalled.
        delete pData;
        lstFeedback.DelIndex(i);
    }

    return {};
}

// ---------------------------------------------------------------------------------------------
// What the engine's mitigation took off a weapon hit
// ---------------------------------------------------------------------------------------------
//
// GetDamageRoll runs a weapon hit through the target's damage immunity, resistance, and reduction
// (CNWSObject::DoDamageImmunity, DoDamageResistance, DoDamageReduction, in that order) before the
// NWNX_Damage attack event, so a script only ever sees what they left. Each of the three, given
// an attacker and its feedback argument, queues a CNWCCMessageData on the attacker's current
// attack's m_alstPendingFeedback, holding the feedback id in Integer 0 and the amount it took off
// in Integer 1: 62 for immunity (Integer 2 the damage type's flag), 63 for resistance (the lesser
// of the damage and the resistance), 64 for reduction. Read from the 8193.37 disassembly,
// 2026-10-30. SignalMeleeDamage and SignalRangedDamage post the list as feedback only after the
// attack event, so it is all still there while the event runs.
//
// The module adds these back to measure an Intruder's damage before the defenders' mitigation
// (pw_inc_invraw). Read it before RemoveAttackImmunityFeedback takes any of them out.

NWNX_EXPORT ArgumentStack GetAttackAbsorbed(ArgumentStack&& args)
{
    auto *pCreature          = Utils::PopCreature(args);
    const auto nAttackNumber = args.extract<int32_t>();

    if (!pCreature || !pCreature->m_pcCombatRound || nAttackNumber < 1)
        return 0;

    // 1-based, as NWNX_Damage's attack event data gives it.
    auto *pAttackData = pCreature->m_pcCombatRound->GetAttack(nAttackNumber - 1);
    if (!pAttackData)
        return 0;

    int32_t nAbsorbed = 0;

    for (auto *pData : pAttackData->m_alstPendingFeedback)
    {
        if (!pData || pData->m_nType != 0 || pData->m_nParamInteger.num < 2)
            continue;

        const int32_t nFeedback = pData->m_nParamInteger[0];

        if (nFeedback == 62/*Damage Immunity*/ || nFeedback == 63/*Damage Resistance*/ || nFeedback == 64/*Damage Reduction*/)
            nAbsorbed += pData->m_nParamInteger[1];
    }

    return nAbsorbed;
}

// ---------------------------------------------------------------------------
// Logging what strips a player's effects
// ---------------------------------------------------------------------------
//
// Reported on production 2026-10-25: a Summoner lost every buff and their
// summon, twice, each time within a second of a bard's Echo onto them (00:13:49
// and 00:19:21 UTC; the summon left the area in the same second as the first).
// Nothing in the Echo cascade can do that when read as written, and it would
// not reproduce on dev, so this records what does it next time.
//
// Every removal of an effect goes through CServerAIMaster::OnEffectRemoved,
// whichever path asked for it, so that is where a player's losses are seen. A
// script's RemoveEffect does not remove anything itself: it hides the effect
// and queues EVENT_REMOVE_EFFECT carrying a raw pointer to it, and the creature
// later removes whatever id it reads through that pointer
// (ExecuteCommandRemoveEffect; CNWSCreature::EventHandler -> RemoveEffectById;
// 8193.37 disassembly). So each queued removal on a player is recorded with
// the script that asked and the id at that moment, which lets a loss name its
// script, and lets the event be checked: if the effect was freed in between
// and its memory reused, the id read when the event runs is some other
// effect's, and a removal nobody asked for happens. That is logged as stale.
//
// Lines start EFFECT_LOSS:
//  - a player's summon effect removed (which unsummons the summon), always;
//  - a player's temporary and permanent effects falling by BURST_COUNT or more
//    within BURST_SECONDS, net of those applied, once per window. Net, because
//    every recast removes the old copy as it applies the new one, so Autocast
//    or an ordinary Echo removes a dozen effects in a second and loses none.
//    A Long Rest or Debuff Self still logs, as it should;
//  - a player's summon unsummoned (CNWSCreature::UnsummonMyself), unless the
//    summon was made undestroyable first: nw_s0_summon does that around every
//    new summon, because the engine's AddAssociate unsummons the first one;
//  - a stale removal event.
// The first three carry a native backtrace, which names the engine path
// (the binary has symbols). At most LINES_PER_MINUTE lines a minute.
//
// Switch: NWNX_RISENHOLM_LOG_EFFECT_LOSS (bool, default true).

static bool GetLogEffectLoss()
{
    static const bool s_bOn = []() -> bool
    {
        bool b = Config::Get<bool>("LOG_EFFECT_LOSS", true);
        LOG_INFO("Effect loss logging: %s", b ? "on" : "off");
        return b;
    }();

    return s_bOn;
}

static const bool s_bLogEffectLossLogged = (GetLogEffectLoss(), true);

namespace EffectLoss
{
    constexpr int32_t BURST_COUNT      = 12;
    constexpr int32_t BURST_SECONDS    = 2;
    constexpr int32_t LINES_PER_MINUTE = 60;
    constexpr size_t  MAX_PENDING      = 2048;
    constexpr int32_t PENDING_SECONDS  = 30;
    constexpr uint8_t BACKTRACE_LEVELS = 20;

    using Clock = std::chrono::steady_clock;

    struct Pending
    {
        uint64_t nId;
        ObjectID oidTarget;
        ObjectID oidCaller;
        std::string sScript;
        Clock::time_point tPosted;
    };

    struct Burst
    {
        Clock::time_point tStart;
        int32_t nCount = 0;     // removed minus applied
        bool bLogged = false;
    };

    // Keyed by the pointer the event carries; a deque because the same address
    // can be queued twice before the first event runs, which is the stale case.
    static std::unordered_map<void*, std::deque<Pending>> s_Pending;
    static size_t s_nPending = 0;

    // The queued removal whose event is being handled right now, if any.
    static const Pending *s_pCurrent = nullptr;

    static std::unordered_map<ObjectID, Burst> s_Bursts;

    static Clock::time_point s_tLineWindow;
    static int32_t s_nLines = 0;

    static bool MayLog()
    {
        auto tNow = Clock::now();

        if (tNow - s_tLineWindow > std::chrono::minutes(1))
        {
            if (s_nLines > LINES_PER_MINUTE)
                LOG_WARNING("EFFECT_LOSS %d more line(s) in the last minute were not logged", s_nLines - LINES_PER_MINUTE);

            s_tLineWindow = tNow;
            s_nLines = 0;
        }

        return ++s_nLines <= LINES_PER_MINUTE;
    }

    // One a player plays, whether or not anyone is driving it at the moment.
    static CNWSCreature *AsPlayerCharacter(ObjectID oid)
    {
        auto *pCreature = Utils::AsNWSCreature(Utils::GetGameObject(oid));
        return pCreature && pCreature->m_bPlayerCharacter ? pCreature : nullptr;
    }

    static std::string Name(CNWSCreature *pCreature)
    {
        char sId[16];
        std::snprintf(sId, sizeof(sId), " (%x)", pCreature->m_idSelf);
        return std::string(pCreature->m_pStats ? pCreature->m_pStats->GetFullName().CStr() : "?") + sId;
    }

    static void Prune()
    {
        if (s_nPending < MAX_PENDING)
            return;

        auto tCutoff = Clock::now() - std::chrono::seconds(PENDING_SECONDS);

        for (auto it = s_Pending.begin(); it != s_Pending.end(); )
        {
            auto &q = it->second;

            while (!q.empty() && q.front().tPosted < tCutoff)
            {
                q.pop_front();
                s_nPending--;
            }

            it = q.empty() ? s_Pending.erase(it) : std::next(it);
        }
    }

    // Who asked for this effect to come off this object.
    static std::string Origin(ObjectID oidTarget, uint64_t nId)
    {
        const Pending *p = nullptr;

        if (s_pCurrent && s_pCurrent->oidTarget == oidTarget && s_pCurrent->nId == nId)
            p = s_pCurrent;

        for (auto it = s_Pending.begin(); !p && it != s_Pending.end(); ++it)
            for (auto &r : it->second)
                if (r.oidTarget == oidTarget && r.nId == nId) { p = &r; break; }

        if (!p)
            return "no script asked for it (engine path, see backtrace)";

        char sCaller[16];
        std::snprintf(sCaller, sizeof(sCaller), "%x", p->oidCaller);
        return "RemoveEffect from " + p->sScript + " run by " + sCaller;
    }

    static bool CountsTowardBurst(CGameEffect *pEffect)
    {
        auto nDuration = pEffect->GetDurationType();
        return nDuration == Constants::EffectDurationType::Temporary || nDuration == Constants::EffectDurationType::Permanent;
    }

    static Burst &CurrentBurst(ObjectID oid)
    {
        auto tNow = Clock::now();
        auto &burst = s_Bursts[oid];

        if (tNow - burst.tStart > std::chrono::seconds(BURST_SECONDS))
            burst = Burst{tNow, 0, false};

        return burst;
    }

    static void NoteApplied(CNWSObject *pObject, CGameEffect *pEffect)
    {
        if (!CountsTowardBurst(pEffect) || !AsPlayerCharacter(pObject->m_idSelf))
            return;

        CurrentBurst(pObject->m_idSelf).nCount--;
    }

    static void NoteRemoved(CNWSObject *pObject, CGameEffect *pEffect)
    {
        auto *pCreature = AsPlayerCharacter(pObject->m_idSelf);
        if (!pCreature)
            return;

        if (pEffect->m_nType == Constants::EffectTrueType::SummonCreature)
        {
            if (MayLog())
                LOG_WARNING("EFFECT_LOSS %s lost its summon effect (effect %llu, summon %x, spell %d, creator %x): %s; running script %s%s",
                    Name(pCreature).c_str(), (unsigned long long)pEffect->m_nID, pEffect->m_oidParamObjectID[1],
                    (int32_t)pEffect->m_nSpellId, pEffect->m_oidCreator, Origin(pObject->m_idSelf, pEffect->m_nID).c_str(),
                    GetNuiCallingScript().c_str(), Platform::GetStackTrace(BACKTRACE_LEVELS).c_str());
            return;
        }

        if (!CountsTowardBurst(pEffect))
            return;

        auto &burst = CurrentBurst(pObject->m_idSelf);

        if (++burst.nCount < BURST_COUNT || burst.bLogged)
            return;

        burst.bLogged = true;

        if (MayLog())
            LOG_WARNING("EFFECT_LOSS %s lost %d more effects than it gained within %d s; this one: effect %llu, type %d, spell %d, creator %x, %s; running script %s%s",
                Name(pCreature).c_str(), burst.nCount, BURST_SECONDS, (unsigned long long)pEffect->m_nID, pEffect->m_nType,
                (int32_t)pEffect->m_nSpellId, pEffect->m_oidCreator, Origin(pObject->m_idSelf, pEffect->m_nID).c_str(),
                GetNuiCallingScript().c_str(), Platform::GetStackTrace(BACKTRACE_LEVELS).c_str());

        if (s_Bursts.size() > 1024)
            s_Bursts.clear();
    }
}

static Hooks::Hook s_EffectLossQueueHook = Hooks::HookFunction(&CServerAIMaster::AddEventDeltaTime,
    +[](CServerAIMaster *pThis, uint32_t nDays, uint32_t nTime, ObjectID oidCaller, ObjectID oidObject,
        uint32_t nEventId, void *pScript) -> BOOL
    {
        if (nEventId == Constants::AIMasterEvent::RemoveEffect && pScript && GetLogEffectLoss()
            && EffectLoss::AsPlayerCharacter(oidObject))
        {
            EffectLoss::Prune();
            EffectLoss::s_Pending[pScript].push_back({static_cast<CGameEffect*>(pScript)->m_nID, oidObject, oidCaller,
                                                      GetNuiCallingScript(), EffectLoss::Clock::now()});
            EffectLoss::s_nPending++;
        }

        return s_EffectLossQueueHook->CallOriginal<BOOL>(pThis, nDays, nTime, oidCaller, oidObject, nEventId, pScript);
    }, Hooks::Order::Earliest);

static Hooks::Hook s_EffectLossEventHook = Hooks::HookFunction(Functions::_ZN12CNWSCreature12EventHandlerEjjPvjj,
    (void*)+[](CNWSCreature *pThis, uint32_t nEventId, ObjectID oidCaller, void *pScript, uint32_t nDay, uint32_t nTime) -> void
    {
        using namespace EffectLoss;

        auto it = (nEventId == Constants::AIMasterEvent::RemoveEffect && pScript && !s_Pending.empty())
                  ? s_Pending.find(pScript) : s_Pending.end();

        if (it == s_Pending.end())
        {
            s_EffectLossEventHook->CallOriginal<void>(pThis, nEventId, oidCaller, pScript, nDay, nTime);
            return;
        }

        Pending r = std::move(it->second.front());
        it->second.pop_front();
        s_nPending--;

        if (it->second.empty())
            s_Pending.erase(it);

        // The engine reads this word next, whatever now lives there.
        uint64_t nNow = static_cast<CGameEffect*>(pScript)->m_nID;

        if ((nNow != r.nId || r.oidTarget != pThis->m_idSelf) && MayLog())
        {
            auto *pTarget = AsPlayerCharacter(r.oidTarget);
            double fAge = std::chrono::duration<double>(Clock::now() - r.tPosted).count();

            LOG_WARNING("EFFECT_LOSS stale removal on %s: %s (run by %x) asked to remove effect %llu, the event %.2f s later reads %llu",
                pTarget ? Name(pTarget).c_str() : "?", r.sScript.c_str(), r.oidCaller,
                (unsigned long long)r.nId, fAge, (unsigned long long)nNow);
        }

        s_pCurrent = &r;
        s_EffectLossEventHook->CallOriginal<void>(pThis, nEventId, oidCaller, pScript, nDay, nTime);
        s_pCurrent = nullptr;
    }, Hooks::Order::Earliest);

static Hooks::Hook s_EffectLossRemovedHook = Hooks::HookFunction(&CServerAIMaster::OnEffectRemoved,
    +[](CServerAIMaster *pThis, CNWSObject *pObject, CGameEffect *pEffect) -> int32_t
    {
        int32_t nRet = s_EffectLossRemovedHook->CallOriginal<int32_t>(pThis, pObject, pEffect);

        // 1 is CNWSEffectListHandler::DELETE_EFFECT: the effect really comes off.
        if (nRet == 1 && pObject && pEffect && GetLogEffectLoss())
            EffectLoss::NoteRemoved(pObject, pEffect);

        return nRet;
    }, Hooks::Order::Earliest);

static Hooks::Hook s_EffectLossAppliedHook = Hooks::HookFunction(&CServerAIMaster::OnEffectApplied,
    +[](CServerAIMaster *pThis, CNWSObject *pObject, CGameEffect *pEffect, BOOL bLoadingGame) -> int32_t
    {
        int32_t nRet = s_EffectLossAppliedHook->CallOriginal<int32_t>(pThis, pObject, pEffect, bLoadingGame);

        // DELETE_EFFECT here means the effect was refused and never lands.
        if (nRet != 1 && pObject && pEffect && GetLogEffectLoss())
            EffectLoss::NoteApplied(pObject, pEffect);

        return nRet;
    }, Hooks::Order::Earliest);

static Hooks::Hook s_EffectLossUnsummonHook = Hooks::HookFunction(&CNWSCreature::UnsummonMyself,
    +[](CNWSCreature *pThis) -> void
    {
        if (GetLogEffectLoss() && pThis->m_bDestroyable)
        {
            if (auto *pMaster = EffectLoss::AsPlayerCharacter(pThis->m_oidMaster))
            {
                if (EffectLoss::MayLog())
                    LOG_WARNING("EFFECT_LOSS summon %s of %s unsummoned; running script %s%s",
                        EffectLoss::Name(pThis).c_str(), EffectLoss::Name(pMaster).c_str(),
                        GetNuiCallingScript().c_str(), Platform::GetStackTrace(EffectLoss::BACKTRACE_LEVELS).c_str());
            }
        }

        s_EffectLossUnsummonHook->CallOriginal<void>(pThis);
    }, Hooks::Order::Earliest);

// ---------------------------------------------------------------------------
// Stuck client guard
// ---------------------------------------------------------------------------
//
// One client can take every other player's input away. All the netlayer's
// windows keep their frames in ONE store (CNetLayerInternal's
// CExoNetExtendableBuffer, at +0xa4e10): 256 blocks of 64, 16,384 frames in
// all, and it never grows past that. A frame waiting to go to a client stays
// there until the client acknowledges it, and nothing in the engine limits how
// many one client may have waiting. Its only cut-off is the 60 s in-frame
// timeout, and every frame a client sends restarts that, whether or not the
// frame acknowledges anything.
//
// Production, 2026-11-21: one client stopped acknowledging at about 08:00 but
// went on sending a frame every 1.7 s or so. By 10:11:45 its queue (16,067
// frames, 16,128 held in all) had filled the store, and from then on
// CNetLayerWindow::FrameReceive found no free frame for anything any client
// sent and dropped it (GetUnusedFrame gives 0xffff, and the assert it logs is
// at a level no server prints). The server heard nothing from anyone: players
// froze and timed out, and rejoins got as far as "Joined as Player", whose
// packets bypass the store, and no further. Tick rate, scripts, and SQL ran on
// as normal, and neither log had a word of it. All of this was read from the
// live process's memory. A firewall drop of that one client, which let the
// timeout take it, emptied the store (338 frames held) and everyone's input
// came back, with no restart.
//
// Once a second, after the engine's own UpdateStatusLoop (where that timeout
// runs), a window in use is disconnected when:
//   - frames are in flight to it and its acknowledgement has not moved for
//     NWNX_RISENHOLM_NET_GUARD_STALL seconds (default 120, twice the engine's
//     own timeout, so a client is given longer to acknowledge than it would
//     be given to send anything at all);
//   - it has NWNX_RISENHOLM_NET_GUARD_QUEUE frames or more waiting to go
//     (default 4096, a quarter of the store; the largest NUI window, about
//     165 KB, is under 200);
//   - or, failing both, when the store is NWNX_RISENHOLM_NET_GUARD_STORE
//     percent full (default 75): the window with the most frames waiting, if
//     that is at least 256, as a full store with no one queueing much is not
//     something a disconnect would mend.
// It is disconnected exactly as the timeout does it: CNetLayerWindow::
// FrameTimeout (8193.37, 0x2a9e8d) calls CNetLayerInternal::DisconnectPlayer
// (id, 5838, 1, 1, ""), and CNetLayer::DisconnectPlayer(id, 5838, TRUE, "")
// passes exactly that on (0x293110). So the player leaves as from a timeout,
// OnClientLeave and all, and the window's ShutDown hands every frame it held
// back to the store. Each disconnect is a warning in the log, and so is the
// store passing each quarter of its size on the way up.
//
// Tested on dev 2026-11-21 through a UDP relay in front of the server, which
// could hold back the server's frames while passing the client's, and resend
// the client's last frame once it went quiet. That resend kept the connection
// open past the 60 s timeout, as on production. Each rule fired at a test
// setting (10 s; 16 frames; 10% of the store, at 1,715 held) and the player
// left as from a timeout, OnClientLeave and all. A healthy client entering the
// game had 134 frames waiting on dev, which the 16-frame test setting caught,
// so keep the queue limit far above a login. Production with 8 players,
// sampled for 5 minutes, peaked at 77 frames waiting for one client, a 2.8 s
// wait for an acknowledgement, and 458 frames in the store.
//
// On unless NWNX_RISENHOLM_NET_GUARD=n.
namespace NetGuard
{

// CNetLayerInternal is not in NWNXLib. Its windows are at +0x68, one per
// player slot (ProcessReceivedFrames refuses a slot over 0xfe), and the frame
// store pointer at +0xa4e10 (FrameReceive), the offsets Plugins/Experimental's
// UFMHotfix mirrors too.
static constexpr size_t   WINDOWS_OFFSET       = 0x68;
static constexpr size_t   FRAME_STORE_OFFSET   = 0xa4e10;
static constexpr uint32_t NUM_WINDOWS          = 255;
static constexpr uint32_t APPLICATION_SERVER   = 0x800000;
static constexpr uint32_t DISCONNECT_STRREF    = 5838;
static constexpr uint32_t STORE_DROP_MINIMUM   = 256;
static constexpr uint32_t FRAME_STORE_CAPACITY = 256 * 64;

static_assert(sizeof(CNetLayerWindow) == 0x960, "CNetLayerWindow layout changed");
static_assert(offsetof(CNetLayerWindow, m_bWindowInUse) == 0x10, "CNetLayerWindow layout changed");
static_assert(offsetof(CNetLayerWindow, m_nPlayerId) == 0x14, "CNetLayerWindow layout changed");
static_assert(offsetof(CNetLayerWindow, m_nConnectionId) == 0x18, "CNetLayerWindow layout changed");
static_assert(offsetof(CNetLayerWindow, m_nAckExpected) == 0x1c, "CNetLayerWindow layout changed");
static_assert(offsetof(CNetLayerWindow, m_nNextFrameToSend) == 0x20, "CNetLayerWindow layout changed");
static_assert(offsetof(CNetLayerWindow, m_nNumBuffered) == 0x2c, "CNetLayerWindow layout changed");
static_assert(offsetof(CNetLayerWindow, m_lQueueOutgoingHiFrames) == 0x168, "CNetLayerWindow layout changed");
static_assert(offsetof(CNetLayerWindow, m_lQueueOutgoingLoFrames) == 0x178, "CNetLayerWindow layout changed");

// The head of CExoNetExtendableBuffer: frames held at +8 (GetCurrentUsage) and
// the most ever held at +0xc (GetMaximumUsage).
struct FrameStore
{
    uint16_t m_nFirstUsedFrame;
    uint32_t m_nCurrentBlock;
    uint32_t m_nFramesUsed;
    uint32_t m_nMostFramesUsed;
    uint32_t m_nBlocks;
    uint32_t m_nMostBlocks;
};
static_assert(offsetof(FrameStore, m_nFramesUsed) == 0x8, "FrameStore layout");
static_assert(offsetof(FrameStore, m_nMostFramesUsed) == 0xc, "FrameStore layout");

struct Settings
{
    bool bOn;
    int32_t nStallSeconds;
    uint32_t nQueueLimit;
    uint32_t nStoreLimit;
};

static const Settings &GetSettings()
{
    static const Settings s_settings = []() -> Settings
    {
        Settings s;
        s.bOn = Config::Get<bool>("NET_GUARD", true);
        s.nStallSeconds = std::max(5, Config::Get<int>("NET_GUARD_STALL", 120));
        s.nQueueLimit = (uint32_t)std::max(16, Config::Get<int>("NET_GUARD_QUEUE", 4096));
        int nStorePercent = std::clamp(Config::Get<int>("NET_GUARD_STORE", 75), 10, 100);
        s.nStoreLimit = FRAME_STORE_CAPACITY * nStorePercent / 100;
        LOG_INFO("Stuck client guard: %s (acknowledgement stalled %d s, %u frames waiting, frame store %d%% full)",
            s.bOn ? "on" : "off", s.nStallSeconds, s.nQueueLimit, nStorePercent);
        return s;
    }();

    return s_settings;
}

static const bool s_bSettingsLogged = (GetSettings(), true);

struct Watch
{
    bool bTracking = false;
    uint32_t nConnectionId = 0;
    uint32_t nAckExpected = 0;
    std::chrono::steady_clock::time_point tProgress;
};

static Watch s_aWatch[NUM_WINDOWS];
static std::chrono::steady_clock::time_point s_tLastCheck;
static uint32_t s_nStoreQuarter = 0;

static std::string Label(uint32_t nPlayerId)
{
    auto *pServer = Globals::AppManager()->m_pServerExoApp;

    if (auto *pPlayer = pServer->GetClientObjectByPlayerId(nPlayerId))
        return GetNuiPlayerLabel(pPlayer);

    if (auto *pInfo = pServer->GetNetLayer()->GetPlayerInfo(nPlayerId))
        return "(" + std::string(pInfo->m_sPlayerName.CStr()) + ")";

    return "(unknown)";
}

static uint32_t FramesWaiting(const CNetLayerWindow *pWindow)
{
    return (uint32_t)std::max(0, pWindow->m_lQueueOutgoingHiFrames.num) +
           (uint32_t)std::max(0, pWindow->m_lQueueOutgoingLoFrames.num);
}

static void Check(CNetLayer *pNetLayer)
{
    const auto &settings = GetSettings();
    const auto now = std::chrono::steady_clock::now();

    if (now - s_tLastCheck < std::chrono::seconds(1))
        return;
    s_tLastCheck = now;

    auto *pInternal = reinterpret_cast<uint8_t*>(pNetLayer->m_pcNetLayerInternal);
    if (!pInternal)
        return;

    auto *pStore = *reinterpret_cast<FrameStore**>(pInternal + FRAME_STORE_OFFSET);
    auto *pWindows = reinterpret_cast<CNetLayerWindow*>(pInternal + WINDOWS_OFFSET);
    const uint32_t nHeld = pStore ? pStore->m_nFramesUsed : 0;

    struct Drop { uint32_t nWindow; std::string sWhy; };
    std::vector<Drop> drops;
    uint32_t nBiggestWindow = NUM_WINDOWS;
    uint32_t nBiggestWaiting = 0;

    for (uint32_t i = 0; i < NUM_WINDOWS; i++)
    {
        CNetLayerWindow *pWindow = &pWindows[i];
        Watch &watch = s_aWatch[i];

        if (!pWindow->m_bWindowInUse)
        {
            watch.bTracking = false;
            continue;
        }

        const uint32_t nWaiting = FramesWaiting(pWindow);

        // A fresh connection in the slot, or one with nothing in flight, or
        // one whose acknowledgement has moved, is not stalled.
        if (!watch.bTracking || watch.nConnectionId != pWindow->m_nConnectionId ||
            pWindow->m_nNumBuffered == 0 || watch.nAckExpected != pWindow->m_nAckExpected)
        {
            watch.bTracking = true;
            watch.nConnectionId = pWindow->m_nConnectionId;
            watch.nAckExpected = pWindow->m_nAckExpected;
            watch.tProgress = now;
        }

        const auto nStalled = std::chrono::duration_cast<std::chrono::seconds>(now - watch.tProgress).count();

        if (nStalled >= settings.nStallSeconds)
            drops.push_back({i, "no acknowledgement for " + std::to_string(nStalled) + " s"});
        else if (nWaiting >= settings.nQueueLimit)
            drops.push_back({i, std::to_string(nWaiting) + " frames waiting to go"});

        if (nWaiting > nBiggestWaiting)
        {
            nBiggestWaiting = nWaiting;
            nBiggestWindow = i;
        }
    }

    if (drops.empty() && nHeld >= settings.nStoreLimit && nBiggestWaiting >= STORE_DROP_MINIMUM)
        drops.push_back({nBiggestWindow, "frame store " + std::to_string(nHeld) + " of " +
            std::to_string(FRAME_STORE_CAPACITY) + " full, most of it waiting for this client"});

    const uint32_t nQuarter = nHeld * 4 / FRAME_STORE_CAPACITY;
    if (nQuarter > s_nStoreQuarter)
    {
        if (nBiggestWindow < NUM_WINDOWS)
            LOG_WARNING("Stuck client guard: network frame store holds %u of %u frames; most waiting: %u for %s (window %u)",
                nHeld, FRAME_STORE_CAPACITY, nBiggestWaiting, Label(pWindows[nBiggestWindow].m_nPlayerId).c_str(), nBiggestWindow);
        else
            LOG_WARNING("Stuck client guard: network frame store holds %u of %u frames, none of them waiting to go",
                nHeld, FRAME_STORE_CAPACITY);
    }
    else if (nQuarter < s_nStoreQuarter)
    {
        LOG_INFO("Stuck client guard: network frame store back down to %u of %u frames", nHeld, FRAME_STORE_CAPACITY);
    }
    s_nStoreQuarter = nQuarter;

    // After the walk, as a disconnect shuts its window down.
    for (const auto &drop : drops)
    {
        CNetLayerWindow *pWindow = &pWindows[drop.nWindow];
        if (!pWindow->m_bWindowInUse)
            continue;

        const uint32_t nPlayerId = pWindow->m_nPlayerId;
        LOG_WARNING("Stuck client guard: disconnecting %s (player %u, window %u): %s; acknowledged up to %u of %u sent, %u frames waiting, frame store %u of %u",
            Label(nPlayerId).c_str(), nPlayerId, drop.nWindow, drop.sWhy.c_str(),
            pWindow->m_nAckExpected, pWindow->m_nNextFrameToSend, FramesWaiting(pWindow), nHeld, FRAME_STORE_CAPACITY);

        pNetLayer->DisconnectPlayer(nPlayerId, DISCONNECT_STRREF, true, "");
        s_aWatch[drop.nWindow].bTracking = false;

        if (pWindow->m_bWindowInUse)
            LOG_WARNING("Stuck client guard: window %u still in use after the disconnect", drop.nWindow);
    }
}

}

// ---------------------------------------------------------------------------
// UDP receive buffer
// ---------------------------------------------------------------------------
//
// The engine makes its one UDP socket (CExoNetInternal::InitializeUDP: socket,
// bind, SO_BROADCAST) and never sizes its receive buffer, so the kernel gives
// it net.core.rmem_default, 212,992 bytes. Every client's frames land in it
// and wait there until the main loop's next netlayer pass reads them, so a
// frame that runs long lets it fill, and the kernel then drops whatever
// arrives. Production, 2026-11-22, with 70 players in one area: the socket
// dropped 550 datagrams in the 14 minutes after a restart and over 1,500 in
// 25, in bursts of 50 to 75, and its queue was seen at 148,800 bytes during
// one (`/proc/<pid>/net/udp`'s drops column, `ss -uam`'s skmem). Sends were
// fine: SndbufErrors stayed 0.
//
// A dropped datagram is a frame of a player's input, or an acknowledgement,
// and the netlayer gets it back only when the other side notices a gap and
// asks for it again, or when its 3.5 s resend timer runs out
// (CNetLayerWindow::FrameTimeout, m_nPacketTimeout 0xdac). Three of those
// timeouts in a row also halve that player's window (CutOutgoingBufferSize,
// down to 4 frames in flight), and a window doubles back only after 100
// clean acknowledgements.
//
// So the socket is given NWNX_RISENHOLM_UDP_RECEIVE_BUFFER bytes, 2 MiB by
// default, once it exists, and again should it ever be made anew. The kernel
// caps the request at net.core.rmem_max (4 MiB inside production's container)
// and reports back twice what it kept, for its own bookkeeping. 0 leaves the
// kernel's default alone. A bigger buffer is no cure by itself: the engine
// takes in only so many datagrams a pass (see UDP drain), and under a steady
// overload any size fills, so a large one only makes every player's input
// wait longer before the same drops. With the drain emptying it each pass, it
// has only to hold what arrives during one long frame.
namespace UdpBuffer
{

// CNetLayerInternal +0x58 holds its CExoNet (ProcessReceivedFrames hands it
// to CExoNet::EndIncomingMessageProcessing), CExoNet +8 its CExoNetInternal
// (every CExoNet wrapper passes that on), and CExoNetInternal +0x60 the UDP
// socket and +0x64 its port (InitializeUDP, whose assert names m_nUdpSocket).
// None of the three is in NWNXLib. Read from the 8193.37-17 decompile, and
// checked on production 2026-11-22: the chain gave fd 9 and port 5121, the
// socket /proc lists as bound to 5121.
static constexpr size_t EXONET_OFFSET          = 0x58;
static constexpr size_t EXONET_INTERNAL_OFFSET = 0x8;
static constexpr size_t UDP_SOCKET_OFFSET      = 0x60;
static constexpr size_t UDP_PORT_OFFSET        = 0x64;

static int GetRequestedSize()
{
    static const int s_nSize = []()
    {
        // At most 256 MiB, so twice it still fits an int.
        int nSize = std::clamp(Config::Get<int>("UDP_RECEIVE_BUFFER", 2 * 1024 * 1024), 0, 256 * 1024 * 1024);
        if (nSize)
            LOG_INFO("UDP receive buffer: %d bytes asked for", nSize);
        else
            LOG_INFO("UDP receive buffer: left at the kernel's default");
        return nSize;
    }();

    return s_nSize;
}

static int s_nSizedSocket = -1;

static void Apply(CNetLayer *pNetLayer)
{
    const int nSize = GetRequestedSize();
    if (nSize == 0)
        return;

    auto *pInternal = reinterpret_cast<uint8_t*>(pNetLayer->m_pcNetLayerInternal);
    if (!pInternal)
        return;

    auto *pExoNet = *reinterpret_cast<uint8_t**>(pInternal + EXONET_OFFSET);
    if (!pExoNet)
        return;

    auto *pExoNetInternal = *reinterpret_cast<uint8_t**>(pExoNet + EXONET_INTERNAL_OFFSET);
    if (!pExoNetInternal)
        return;

    const int nSocket = *reinterpret_cast<int32_t*>(pExoNetInternal + UDP_SOCKET_OFFSET);
    if (nSocket < 0 || nSocket == s_nSizedSocket)
        return;

    // Once per socket, whatever the outcome, so a refusal is logged once.
    s_nSizedSocket = nSocket;
    const uint32_t nPort = *reinterpret_cast<uint32_t*>(pExoNetInternal + UDP_PORT_OFFSET);

    int nBefore = 0;
    socklen_t nLength = sizeof(nBefore);
    getsockopt(nSocket, SOL_SOCKET, SO_RCVBUF, &nBefore, &nLength);

    if (setsockopt(nSocket, SOL_SOCKET, SO_RCVBUF, &nSize, sizeof(nSize)) != 0)
    {
        LOG_WARNING("UDP receive buffer: setting %d bytes on port %u failed: %s", nSize, nPort, strerror(errno));
        return;
    }

    int nAfter = 0;
    nLength = sizeof(nAfter);
    getsockopt(nSocket, SOL_SOCKET, SO_RCVBUF, &nAfter, &nLength);

    // A set keeps min(asked, rmem_max) and reports it doubled; the default
    // (nBefore) is reported as it is. Both are logged as the kernel gives them.
    if (nAfter < 2 * (int64_t)nSize)
        LOG_WARNING("UDP receive buffer: port %u is %d (asked for %d, doubled %d; was %d): net.core.rmem_max caps it",
            nPort, nAfter, nSize, nSize * 2, nBefore);
    else
        LOG_INFO("UDP receive buffer: port %u is %d (asked for %d; was %d)", nPort, nAfter, nSize, nBefore);
}

}

// ---------------------------------------------------------------------------
// UDP drain
// ---------------------------------------------------------------------------
//
// The server takes in at most 16 datagrams per main-loop pass. Its receive
// thread (CExoNetInternal::UdpReceiveThread) recvfrom()s into a pool of 16
// buffers (CExoNetInternal +0x80, 0x10018 bytes each) and queues each one
// filled; the main thread's netlayer pass (CNetLayerInternal::
// ProcessReceivedFrames -> StartIncomingMessageProcessing ->
// PumpUdpMessageQueue) takes up to 16 off that queue in one bulk dequeue,
// hands each to UdpMessageArrived (address lookup, decryption, then
// StoreMessage into ExoNet's own frame store at +0x48), and gives the buffers
// back through a semaphore. Between two passes the thread can fill 16 and
// then waits; everything else waits in the kernel's socket buffer, and is
// dropped when that is full. So intake is 16 times the tick rate: ample at
// 300 passes a second, short at 70 with 70 players fighting, who sent
// 900-1,500 datagrams a second (production, 2026-11-22). Sampled over 30 s,
// 100-430 a second were dropped, the socket queue sat at 140-195 KB of its
// 212,992, the semaphore read -1 (the thread waiting for a buffer) in 400
// samples of 400, and ExoNet's store had never held more than 16 frames.
// Each dropped datagram is input or an acknowledgement, recovered only when
// the other side asks again or a 3.5 s resend timer runs out, and three such
// timeouts halve that player's window (see UDP receive buffer).
//
// So, just before the engine's own pass starts, the pump is run again for as
// long as the socket has datagrams waiting and the pass's budget lasts
// (NWNX_RISENHOLM_UDP_DRAIN_BUDGET microseconds, default 2000): wait until
// the receive thread has refilled the pool (the semaphore at +0x100460 is 0
// or less, every free buffer taken), pump, and again. What a pump takes in is
// stored as it always is and read by the same pass that follows, so nothing
// runs at a new point in the frame; the engine's own pump, in
// StartIncomingMessageProcessing, then takes the last of it. Never while a
// pass is walking the store (+0x50 set), which this cannot be called inside
// anyway. A summary is logged each minute that the drain took anything in.
// On unless NWNX_RISENHOLM_UDP_DRAIN=n.
namespace UdpDrain
{

// CExoNetInternal fields, from the 8193.37-17 decompile and disassembly:
// +0x48 ExoNet's frame store (CExoNetExtendableBuffer; frames held at +8),
// +0x50 set from StartIncomingMessageProcessing to EndIncomingMessageProcessing,
// +0x60 the UDP socket (InitializeUDP), +0x100460 the receive pool's
// semaphore (moodycamel LightweightSemaphore: the count, an int64, first;
// PumpUdpMessageQueue adds one per buffer given back and posts if it was
// below 0, the receive thread takes one per buffer and waits below 1).
// Read on production 2026-11-22: fd 9 (the socket bound to 5121), flag 0
// between passes, the semaphore at -1, the store separate from the netlayer's.
static constexpr size_t STORE_OFFSET      = 0x48;
static constexpr size_t PROCESSING_OFFSET = 0x50;
static constexpr size_t UDP_SOCKET_OFFSET = 0x60;
static constexpr size_t SEMAPHORE_OFFSET  = 0x100460;
static constexpr size_t STORE_HELD_OFFSET = 0x8;

// How long the receive thread may leave the free-buffer count unchanged, with
// the socket not empty, before a pass stops waiting on it.
static constexpr std::chrono::microseconds STALL(200);

struct Settings
{
    bool bOn;
    std::chrono::microseconds budget;
};

static const Settings &GetSettings()
{
    static const Settings s_settings = []() -> Settings
    {
        Settings s;
        s.bOn = Config::Get<bool>("UDP_DRAIN", true);
        s.budget = std::chrono::microseconds(std::clamp(Config::Get<int>("UDP_DRAIN_BUDGET", 2000), 100, 20000));
        LOG_INFO("UDP drain: %s (budget %lld us a pass)", s.bOn ? "on" : "off", (long long)s.budget.count());
        return s;
    }();

    return s_settings;
}

using PumpFn = void (*)(void *);
static PumpFn s_pPump = nullptr;

// Over the current minute, for the log.
static uint64_t s_nPumps = 0;
static uint64_t s_nFrames = 0;
static uint64_t s_nPasses = 0;
static uint32_t s_nMostInPass = 0;
static uint64_t s_nBudgetHits = 0;
static uint64_t s_nStalls = 0;
static std::chrono::steady_clock::time_point s_tReport;

static bool SocketHasData(int nSocket)
{
    // For UDP, the size of the next datagram waiting, or 0 for none.
    int nNext = 0;
    return ioctl(nSocket, FIONREAD, &nNext) == 0 && nNext > 0;
}

static void Report(std::chrono::steady_clock::time_point now)
{
    if (s_tReport.time_since_epoch().count() == 0)
        s_tReport = now;

    if (now - s_tReport < std::chrono::seconds(60))
        return;

    if (s_nPumps)
        LOG_INFO("UDP drain: last %lld s, %llu frames stored by %llu extra pumps in %llu passes (most in one pass %u), budget reached %llu times, receive thread stalled %llu times",
            (long long)std::chrono::duration_cast<std::chrono::seconds>(now - s_tReport).count(),
            (unsigned long long)s_nFrames, (unsigned long long)s_nPumps, (unsigned long long)s_nPasses,
            s_nMostInPass, (unsigned long long)s_nBudgetHits, (unsigned long long)s_nStalls);

    s_tReport = now;
    s_nPumps = s_nFrames = s_nPasses = s_nBudgetHits = s_nStalls = 0;
    s_nMostInPass = 0;
}

static void Drain(uint8_t *pExoNetInternal)
{
    const auto &settings = GetSettings();
    const auto tStart = std::chrono::steady_clock::now();
    Report(tStart);

    if (*reinterpret_cast<int32_t*>(pExoNetInternal + PROCESSING_OFFSET) != 0)
        return;

    const int nSocket = *reinterpret_cast<int32_t*>(pExoNetInternal + UDP_SOCKET_OFFSET);
    auto *pCount = *reinterpret_cast<std::atomic<int64_t>**>(pExoNetInternal + SEMAPHORE_OFFSET);
    auto *pStore = *reinterpret_cast<uint8_t**>(pExoNetInternal + STORE_OFFSET);
    if (nSocket < 0 || !pCount || !pStore)
        return;

    const auto tEnd = tStart + settings.budget;
    uint32_t nPumps = 0;
    uint32_t nFrames = 0;

    while (SocketHasData(nSocket))
    {
        // Let the receive thread refill the pool first, so each pump takes a
        // full 16. It takes the buffers as fast as datagrams are there; if the
        // socket runs dry first, the engine's own pump takes what it has. If
        // the count stops falling with the socket still not empty, what waits
        // there is something the thread discards without taking a buffer (it
        // queues only the engine's own packet types, B C I M R r), or the
        // thread is not getting the CPU: take what there is and stop for this
        // pass, rather than spin out the budget.
        bool bOutOfTime = false;
        bool bStalled = false;
        int64_t nFree = pCount->load(std::memory_order_acquire);
        auto tChanged = std::chrono::steady_clock::now();
        for (uint32_t nSpin = 0; nFree > 0; nSpin++)
        {
            if ((nSpin & 31) == 31)
            {
                const auto now = std::chrono::steady_clock::now();
                if (!SocketHasData(nSocket))
                    break;
                if (now >= tEnd)
                {
                    bOutOfTime = true;
                    break;
                }
                if (now - tChanged >= STALL)
                {
                    bStalled = true;
                    break;
                }
                sched_yield();
            }
            else
            {
                __builtin_ia32_pause();
            }

            const int64_t nNow = pCount->load(std::memory_order_acquire);
            if (nNow != nFree)
            {
                nFree = nNow;
                tChanged = std::chrono::steady_clock::now();
            }
        }

        if (bOutOfTime)
        {
            s_nBudgetHits++;
            break;
        }

        const uint32_t nHeldBefore = *reinterpret_cast<uint32_t*>(pStore + STORE_HELD_OFFSET);
        s_pPump(pExoNetInternal);
        const uint32_t nHeldAfter = *reinterpret_cast<uint32_t*>(pStore + STORE_HELD_OFFSET);

        nPumps++;
        if (nHeldAfter > nHeldBefore)
            nFrames += nHeldAfter - nHeldBefore;

        if (bStalled)
        {
            s_nStalls++;
            break;
        }

        if (std::chrono::steady_clock::now() >= tEnd)
        {
            if (SocketHasData(nSocket))
                s_nBudgetHits++;
            break;
        }
    }

    if (nPumps)
    {
        s_nPumps += nPumps;
        s_nFrames += nFrames;
        s_nPasses++;
        s_nMostInPass = std::max(s_nMostInPass, nFrames);
    }
}

}

static Hooks::Hook s_UdpDrainHook = []() -> Hooks::Hook
{
    if (!UdpDrain::GetSettings().bOn)
        return nullptr;

    void *pStart = dlsym(RTLD_DEFAULT, "_ZN15CExoNetInternal30StartIncomingMessageProcessingEv");
    UdpDrain::s_pPump = reinterpret_cast<UdpDrain::PumpFn>(dlsym(RTLD_DEFAULT, "_ZN15CExoNetInternal19PumpUdpMessageQueueEv"));

    if (!pStart || !UdpDrain::s_pPump)
    {
        LOG_ERROR("UDP drain: CExoNetInternal symbols not found; the drain is off");
        return nullptr;
    }

    return Hooks::HookFunction(pStart,
        (void*)+[](uint8_t *pExoNetInternal) -> int32_t
        {
            UdpDrain::Drain(pExoNetInternal);
            return s_UdpDrainHook->CallOriginal<int32_t>(pExoNetInternal);
        }, Hooks::Order::Early);
}();

static Hooks::Hook s_NetGuardHook = Hooks::HookFunction(&CNetLayer::UpdateStatusLoop,
    +[](CNetLayer *pNetLayer, uint32_t nApplicationType) -> BOOL
    {
        BOOL bRet = s_NetGuardHook->CallOriginal<BOOL>(pNetLayer, nApplicationType);

        if (nApplicationType != NetGuard::APPLICATION_SERVER)
            return bRet;

        UdpBuffer::Apply(pNetLayer);

        if (NetGuard::GetSettings().bOn)
            NetGuard::Check(pNetLayer);

        return bRet;
    }, Hooks::Order::Late);

// ---------------------------------------------------------------------------
// Messages to nobody
// ---------------------------------------------------------------------------
//
// A message to PLAYERID_INVALIDID is queued for every EMPTY player slot. Each
// netlayer window not in use has that id, and CNetLayerInternal::
// PacketizeSmallMessageToPlayer gives a message to every window whose player
// id is the one asked for, in use or not. Nothing takes those frames out again
// until somebody connects into the slot, so each such message costs a piece of
// some 220 frames of the one store all players share (see Stuck client guard,
// which cannot see them: it looks at windows in use).
//
// The engine's audio stream commands send them. CServerExoApp::
// GetPlayerIDByGameObjectID gives PLAYERID_INVALIDID (-2) for an object no
// player is driving, and ExecuteCommandAudioStreamManagement checks for -1.
// GetFirstPC and GetNextPC return a player's own character even while they
// drive another creature, so every step of the rain's fade sent one for each
// player driving an Intruder whose character lay in the rain. Production,
// 2026-12-24: 12,284 of the store's 16,384 frames, all of them pw_rainlight's,
// after 3.7 days up, with the store 90% full. Full, it stops every player's
// input.
//
// So a message to PLAYERID_INVALIDID goes nowhere, and the script that sent it
// is logged the first time. Everything the game sends a player comes through
// CNetLayer::SendMessageToPlayer, which only hands it on to CNetLayerInternal's
// (hooked here, as the wrapper is 15 bytes and one jump).
//
// On unless NWNX_RISENHOLM_DROP_UNADDRESSED=n.
static Hooks::Hook s_UnaddressedHook = []() -> Hooks::Hook
{
    if (!Config::Get<bool>("DROP_UNADDRESSED", true))
    {
        LOG_INFO("Messages to nobody: left to the engine");
        return nullptr;
    }

    void *pSend = dlsym(RTLD_DEFAULT, "_ZN17CNetLayerInternal19SendMessageToPlayerEjPhjj");
    if (!pSend)
    {
        LOG_ERROR("Messages to nobody: CNetLayerInternal::SendMessageToPlayer not found; they are left to the engine");
        return nullptr;
    }

    LOG_INFO("Messages to nobody: dropped");
    return Hooks::HookFunction(pSend,
        (void*)+[](void *pInternal, uint32_t nPlayerId, uint8_t *pData, uint32_t nSize, uint32_t nFlags) -> BOOL
        {
            if (nPlayerId != Constants::PLAYERID_INVALIDID)
                return s_UnaddressedHook->CallOriginal<BOOL>(pInternal, nPlayerId, pData, nSize, nFlags);

            static std::set<std::string> s_logged;
            const std::string sScript = GetNuiCallingScript();
            if (s_logged.insert(sScript).second)
                LOG_WARNING("Messages to nobody: dropped one from %s, type %u/%u, %u bytes (logged once for each script)",
                    sScript.c_str(), nSize > 1 ? pData[1] : 0, nSize > 2 ? pData[2] : 0, nSize);

            return false;
        }, Hooks::Order::Early);
}();

// ---------------------------------------------------------------------------
// Send window doubling
// ---------------------------------------------------------------------------
//
// A window holds the frames it has sent and not had acknowledged in
// m_pOutgoingBuffers, each at its sequence number modulo
// m_nOutgoingNumBuffers. Three resend timeouts in a row halve that number (16,
// 8, 4), and CutOutgoingBufferSize moves the frames in flight to their new
// places. A hundred clean acknowledgements double it again, and
// CNetLayerWindow::DoubleOutgoingBufferSize moves nothing. FrameTimeout, its
// only caller, does not wait for the window to be empty either.
//
// So a frame in flight whose place changes is lost track of. Its
// acknowledgement (FrameReceive) looks in the new place, finds the id of some
// frame sent long before, and releases THAT: the frame in flight is never
// released, and if the old id has since been given to another player's frame,
// theirs is freed while it still waits to go, and given away again. That player
// is sent somebody else's frame in place of their own. Should theirs have been
// compressed, their client's zlib history is short of it from then on, and
// later text that refers back past the gap comes out as other text of the same
// length. Nothing checks it, as a stream flushed for each message never reaches
// its checksum.
//
// Production, 2026-12-24, after 3.7 days up: 2,445 frames no window referred
// to, every one of them outgoing, and every one with a sequence number whose
// place moves when 4 doubles to 8 or 8 to 16. That evening a player's client
// was sent a window's "button_image" and read "button_i34</", which this would
// explain, though nobody saw the frame itself go astray.
//
// Tried the same day with a real client through a relay (100 ms each way, 45%
// loss for 3 s in every 15), a minute a run. Left to the engine: two runs, 10
// doublings, 27 frames stranded, and one of the runs froze the player for good,
// with the place of one frame in flight holding a later one. With this: two
// runs, 12 doublings, none stranded, and no freeze.
//
// So the frames in flight are moved here, as CutOutgoingBufferSize does it. At
// most m_nOutgoingNumBuffers are in flight, all at different places, and each
// either stays or moves up by the old size into the half that was not in use,
// so none lands on another. The sizes are powers of 2, so the sequence number
// going from 65535 to 0 changes nothing. (The client has the same function and
// the same bug for what it sends, which cannot be mended from here.)
//
// On unless NWNX_RISENHOLM_NET_WINDOW_FIX=n.
namespace NetWindow
{

static constexpr uint32_t MOST_BUFFERS = 16;

static_assert(offsetof(CNetLayerWindow, m_pOutgoingBuffers) == 0x64, "CNetLayerWindow layout changed");
static_assert(offsetof(CNetLayerWindow, m_pbTimeOutSet) == 0x84, "CNetLayerWindow layout changed");
static_assert(offsetof(CNetLayerWindow, m_pnTimeOut) == 0xc4, "CNetLayerWindow layout changed");
static_assert(offsetof(CNetLayerWindow, m_nOutgoingNumBuffers) == 0x930, "CNetLayerWindow layout changed");

static void Double(CNetLayerWindow *pWindow)
{
    const uint32_t nOld = pWindow->m_nOutgoingNumBuffers;
    if (nOld == 0 || nOld >= MOST_BUFFERS)
        return;

    const uint32_t nNew = nOld * 2;

    for (uint32_t nFrame = pWindow->m_nAckExpected; nFrame != pWindow->m_nNextFrameToSend; nFrame = (nFrame + 1) & 0xffff)
    {
        const uint32_t nFrom = nFrame % nOld;
        const uint32_t nTo = nFrame % nNew;
        if (nFrom == nTo)
            continue;

        pWindow->m_pOutgoingBuffers[nTo] = pWindow->m_pOutgoingBuffers[nFrom];
        pWindow->m_pbTimeOutSet[nTo] = pWindow->m_pbTimeOutSet[nFrom];
        pWindow->m_pnTimeOut[nTo] = pWindow->m_pnTimeOut[nFrom];
        pWindow->m_pOutgoingBuffers[nFrom] = 0;
        pWindow->m_pbTimeOutSet[nFrom] = false;
        pWindow->m_pnTimeOut[nFrom] = 0;
    }

    pWindow->m_nOutgoingNumBuffers = nNew;
}

}

static Hooks::Hook s_NetWindowHook = []() -> Hooks::Hook
{
    if (!Config::Get<bool>("NET_WINDOW_FIX", true))
    {
        LOG_INFO("Send window doubling: left to the engine");
        return nullptr;
    }

    LOG_INFO("Send window doubling: frames in flight are moved");
    return Hooks::HookFunction(&CNetLayerWindow::DoubleOutgoingBufferSize,
        +[](CNetLayerWindow *pWindow) -> void { NetWindow::Double(pWindow); },
        Hooks::Order::Final);
}();

// ---------------------------------------------------------------------------
// The module's tag table, as a hash map
// ---------------------------------------------------------------------------
//
// The engine keeps every tagged object in one array, CNWSModule::
// m_aTagLookupTable: a CNWSTagNode per object (the tag in a char[65], then the
// object id, 72 bytes), sorted by strcmp. AddObjectToLookupTable searches for
// the first entry not below the tag and inserts there, and
// RemoveObjectFromLookupTable deletes by index, so each moves every entry
// after that place along: up to the whole table, for every object created or
// destroyed. Measured on dev 2026-12-02: a waypoint whose tag sorts first took
// 195 us to create, one whose tag sorts last 19 us, 300 of each. Stack samples
// of CopyArea on the Docks Scar's main area (49 creatures, 384 placeables)
// found 17 of 40 in that memmove, from placeables, creatures' items, and the
// creatures themselves: about 40% of a copy that froze the server for 220 ms,
// and prod holds more objects than dev. Entering a multi-area Scar was prod's
// most frequent script hitch.
//
// So the five functions that use the table are replaced by a map from each tag
// to its objects, and the engine's array is left empty. Read from the 8193.37
// disassembly: nothing else in the engine touches the array's fields, and
// FindTagPositionInTable has no caller outside the other four. What they did,
// all of which this keeps:
//
// - Every tag is cut to 64 characters (CExoString::Left(0x40)) and compared as
//   a C string, by strcmp. A key here is the C string of that cut.
// - An object goes IN FRONT of those already holding its tag, since the insert
//   is at the first entry not below it, so GetObjectByTag(sTag, 0) is the one
//   added most recently. A group here is kept newest LAST, so an add is a push.
// - FindObjectByTagOrdinal finds nothing for a tag of length 0, and otherwise
//   the nth of the tag's entries, whether its object still exists or not.
// - FindObjectByTagTypeOrdinal walks the tag's entries in order, counting only
//   those whose object exists and is of the type asked. An empty tag is looked
//   up like any other (GetWaypoint and CNWSTransition::LookupTarget call it).
// - RemoveObjectFromLookupTable takes out the first of the tag's entries for
//   the object id, and says whether there was one. It searched on past the
//   tag's own entries, to the end of the table, but an entry found under
//   another tag failed its tag check and stayed, so only the tag's own count.
// - An entry with an empty tag equals a search tag of length 0 only
//   (CExoString's operator== against an empty C string). A tag starting with
//   a NUL byte is filed as empty, and finds and removes nothing.
//
// NWNX_RISENHOLM_FAST_TAG_LOOKUP=n leaves the engine's table as it was. With
// NWNX_RISENHOLM_FAST_TAG_LOOKUP_VERIFY=y the engine's table is kept as well,
// every answer is the engine's, and the map's answer is checked against it,
// with the whole table compared every 20,000 changes; any difference is
// logged as TAGLOOKUP. That is for testing: it pays the engine's cost and more.
namespace TagLookup
{
    static_assert(offsetof(CNWSModule, m_aTagLookupTable) == 0x318, "CNWSModule layout changed");
    static_assert(sizeof(CNWSTagNode) == 0x48, "CNWSTagNode layout changed");
    static_assert(offsetof(CNWSTagNode, m_oidObjectId) == 0x44, "CNWSTagNode layout changed");
    static_assert(offsetof(CExoString, m_nStringLength) == 8, "CExoString layout changed");
    static_assert(offsetof(CGameObject, m_nObjectType) == 0xc, "CGameObject layout changed");

    enum class Mode { Engine, Map, Verify };

    static Mode GetMode()
    {
        static const Mode s_eMode = []() -> Mode
        {
            const bool bOn = Config::Get<bool>("FAST_TAG_LOOKUP", true);
            const bool bVerify = bOn && Config::Get<bool>("FAST_TAG_LOOKUP_VERIFY", false);
            const Mode e = !bOn ? Mode::Engine : bVerify ? Mode::Verify : Mode::Map;
            LOG_INFO("Module tag table as a hash map: %s",
                e == Mode::Engine ? "off" : e == Mode::Verify ? "on, checked against the engine's" : "on");
            return e;
        }();

        return s_eMode;
    }

    static const bool s_bModeLogged = (GetMode(), true);

    // Each tag's objects, newest last.
    static std::unordered_map<std::string, std::vector<ObjectID>> s_Groups;
    static bool s_bImported = false;
    static uint32_t s_nChanges = 0;
    static uint32_t s_nMismatches = 0;

    // The key the engine would file or search a tag under. False when the tag
    // can match nothing at all: its C string is empty but its length is not.
    static bool MakeKey(const CExoString *pTag, std::string &sKey)
    {
        const CExoString sCut = pTag->Left(64);
        sKey.assign(sCut.m_sString ? sCut.m_sString : "");
        return !sKey.empty() || sCut.GetLength() == 0;
    }

    // Entries made before the hooks were in (none are expected: the hooks go
    // in as the plugin loads, before the module does).
    static void Import(CNWSModule *pModule)
    {
        if (s_bImported)
            return;

        s_bImported = true;
        auto &aTable = pModule->m_aTagLookupTable;

        if (aTable.num <= 0 || !aTable.element)
            return;

        // The array holds a tag's newest entry first.
        for (int32_t i = aTable.num - 1; i >= 0; i--)
            s_Groups[aTable.element[i].m_szTag].push_back(aTable.element[i].m_oidObjectId);

        LOG_INFO("Module tag table: took over %d entries the engine already held", aTable.num);

        if (GetMode() == Mode::Map)
            aTable.num = 0;
    }

    static void Add(const CExoString *pTag, ObjectID oid)
    {
        std::string sKey;
        MakeKey(pTag, sKey);
        s_Groups[sKey].push_back(oid);
    }

    static BOOL Remove(const CExoString *pTag, ObjectID oid)
    {
        std::string sKey;
        if (!MakeKey(pTag, sKey))
            return false;

        auto it = s_Groups.find(sKey);
        if (it == s_Groups.end())
            return false;

        auto &aGroup = it->second;
        for (size_t i = aGroup.size(); i-- > 0; )
        {
            if (aGroup[i] == oid)
            {
                aGroup.erase(aGroup.begin() + i);
                if (aGroup.empty())
                    s_Groups.erase(it);
                return true;
            }
        }

        return false;
    }

    static ObjectID FindOrdinal(const CExoString *pTag, uint32_t nNth)
    {
        if (pTag->GetLength() == 0)
            return Constants::OBJECT_INVALID;

        std::string sKey;
        if (!MakeKey(pTag, sKey))
            return Constants::OBJECT_INVALID;

        auto it = s_Groups.find(sKey);
        if (it == s_Groups.end() || nNth >= it->second.size())
            return Constants::OBJECT_INVALID;

        return it->second[it->second.size() - 1 - nNth];
    }

    static ObjectID FindTypeOrdinal(const CExoString *pTag, int32_t nObjectType, uint32_t nNth)
    {
        std::string sKey;
        if (!MakeKey(pTag, sKey))
            return Constants::OBJECT_INVALID;

        auto it = s_Groups.find(sKey);
        if (it == s_Groups.end())
            return Constants::OBJECT_INVALID;

        const auto &aGroup = it->second;
        for (size_t i = aGroup.size(); i-- > 0; )
        {
            CGameObject *pObject = Utils::GetGameObject(aGroup[i]);

            if (pObject && pObject->m_nObjectType == nObjectType)
            {
                if (nNth == 0)
                    return aGroup[i];
                nNth--;
            }
        }

        return Constants::OBJECT_INVALID;
    }

    // Verify mode only.
    static void LogMismatch(const char *sWhat, const CExoString *pTag, uint32_t nArg,
                            uint32_t nEngine, uint32_t nMap)
    {
        s_nMismatches++;
        if (s_nMismatches <= 100 || s_nMismatches % 1000 == 0)
        {
            LOG_WARNING("TAGLOOKUP: %s '%s' (%u) gave %x from the engine and %x from the map, mismatch %u",
                sWhat, pTag->m_sString ? pTag->m_sString : "", nArg, nEngine, nMap, s_nMismatches);
        }
    }

    // Verify mode only: the engine's whole table against the map, group by group.
    static void CompareAll(CNWSModule *pModule)
    {
        const auto &aTable = pModule->m_aTagLookupTable;
        size_t nMapEntries = 0;
        for (const auto &group : s_Groups)
            nMapEntries += group.second.size();

        uint32_t nBadGroups = 0;
        int32_t i = 0;
        while (i < aTable.num)
        {
            const char *sTag = aTable.element[i].m_szTag;
            int32_t nEnd = i;
            while (nEnd < aTable.num && strcmp(aTable.element[nEnd].m_szTag, sTag) == 0)
                nEnd++;

            auto it = s_Groups.find(sTag);
            bool bSame = it != s_Groups.end() && it->second.size() == (size_t)(nEnd - i);
            for (int32_t j = i; bSame && j < nEnd; j++)
                bSame = it->second[it->second.size() - 1 - (j - i)] == aTable.element[j].m_oidObjectId;

            if (!bSame && ++nBadGroups <= 20)
            {
                LOG_WARNING("TAGLOOKUP: tag '%s' holds %d entries in the engine's table and %zu in the map, or in another order",
                    sTag, nEnd - i, it == s_Groups.end() ? (size_t)0 : it->second.size());
            }

            i = nEnd;
        }

        if (nBadGroups || nMapEntries != (size_t)aTable.num)
        {
            LOG_WARNING("TAGLOOKUP: table check after %u changes: %d entries in the engine's, %zu in the map, %u tags differ",
                s_nChanges, aTable.num, nMapEntries, nBadGroups);
        }
        else
        {
            LOG_INFO("TAGLOOKUP: table check after %u changes: all %d entries and %zu tags agree",
                s_nChanges, aTable.num, s_Groups.size());
        }
    }

    static void Changed(CNWSModule *pModule)
    {
        if (++s_nChanges % 20000 == 0)
            CompareAll(pModule);
    }
}

static Hooks::Hook s_TagAddHook = Hooks::HookFunction(&CNWSModule::AddObjectToLookupTable,
    +[](CNWSModule *pModule, CExoString *pTag, ObjectID oid) -> BOOL
    {
        const auto eMode = TagLookup::GetMode();

        if (eMode == TagLookup::Mode::Engine)
            return s_TagAddHook->CallOriginal<BOOL>(pModule, pTag, oid);

        TagLookup::Import(pModule);
        TagLookup::Add(pTag, oid);

        if (eMode == TagLookup::Mode::Map)
            return true;

        BOOL bRet = s_TagAddHook->CallOriginal<BOOL>(pModule, pTag, oid);
        TagLookup::Changed(pModule);
        return bRet;
    }, Hooks::Order::Final);

static Hooks::Hook s_TagRemoveHook = Hooks::HookFunction(&CNWSModule::RemoveObjectFromLookupTable,
    +[](CNWSModule *pModule, CExoString *pTag, ObjectID oid) -> BOOL
    {
        const auto eMode = TagLookup::GetMode();

        if (eMode == TagLookup::Mode::Engine)
            return s_TagRemoveHook->CallOriginal<BOOL>(pModule, pTag, oid);

        TagLookup::Import(pModule);
        const BOOL bMap = TagLookup::Remove(pTag, oid);

        if (eMode == TagLookup::Mode::Map)
            return bMap;

        const BOOL bEngine = s_TagRemoveHook->CallOriginal<BOOL>(pModule, pTag, oid);
        if (!bEngine != !bMap)
            TagLookup::LogMismatch("remove", pTag, oid, bEngine, bMap);
        TagLookup::Changed(pModule);
        return bEngine;
    }, Hooks::Order::Final);

static Hooks::Hook s_TagFindHook = Hooks::HookFunction(&CNWSModule::FindObjectByTagOrdinal,
    +[](CNWSModule *pModule, const CExoString *pTag, uint32_t nNth) -> ObjectID
    {
        const auto eMode = TagLookup::GetMode();

        if (eMode == TagLookup::Mode::Engine)
            return s_TagFindHook->CallOriginal<ObjectID>(pModule, pTag, nNth);

        TagLookup::Import(pModule);
        const ObjectID oidMap = TagLookup::FindOrdinal(pTag, nNth);

        if (eMode == TagLookup::Mode::Map)
            return oidMap;

        // The engine reads outside its array for an ordinal this large.
        if (nNth >= 0x10000000)
            return oidMap;

        const ObjectID oidEngine = s_TagFindHook->CallOriginal<ObjectID>(pModule, pTag, nNth);
        if (oidEngine != oidMap)
            TagLookup::LogMismatch("find", pTag, nNth, oidEngine, oidMap);
        return oidEngine;
    }, Hooks::Order::Final);

static Hooks::Hook s_TagFindTypeHook = Hooks::HookFunction(&CNWSModule::FindObjectByTagTypeOrdinal,
    +[](CNWSModule *pModule, const CExoString *pTag, int32_t nObjectType, uint32_t nNth) -> ObjectID
    {
        const auto eMode = TagLookup::GetMode();

        if (eMode == TagLookup::Mode::Engine)
            return s_TagFindTypeHook->CallOriginal<ObjectID>(pModule, pTag, nObjectType, nNth);

        TagLookup::Import(pModule);
        const ObjectID oidMap = TagLookup::FindTypeOrdinal(pTag, nObjectType, nNth);

        if (eMode == TagLookup::Mode::Map)
            return oidMap;

        const ObjectID oidEngine = s_TagFindTypeHook->CallOriginal<ObjectID>(pModule, pTag, nObjectType, nNth);
        if (oidEngine != oidMap)
            TagLookup::LogMismatch("find by type", pTag, nNth, oidEngine, oidMap);
        return oidEngine;
    }, Hooks::Order::Final);


// ---------------------------------------------------------------------------
// The AI event queue: events due now placed without walking the queue
// ---------------------------------------------------------------------------
//
// CServerAIMaster keeps every pending event in m_lEventQueue, a linked list
// sorted by world time: a script's SignalEvent, AssignCommand, and
// DelayCommand, an OnConversation for each creature that hears a shout, what a
// destroyed creature sends each creature that perceived it, and the rest.
// Read from the 8193.37 disassembly:
//
// - AddEventDeltaTime gives an event with a delay to AddEventAbsoluteTimeViaTail,
//   which walks back from the tail and puts it after the last event earlier
//   than it. An event due now goes to AddEventAbsoluteTime, which walks from
//   the head and puts it in front of the first event later than it
//   (CWorldTimer::CompareWorldTimes == 1), so events due at one moment keep
//   the order they were queued in, and each new one walks past every one
//   already queued for that moment.
// - Events leave the list only from its head, in GetPendingEvent (UpdateState's
//   dispatch loop) and ClearEventQueue. No other engine function removes from
//   it (every RemoveHead, RemoveTail, and Remove call site checked), and no
//   other plugin touches it.
//
// UpdateState dispatches until nothing due is left, and what it runs queues
// more, so a frame that queues thousands of events at once is quadratic.
// Caught in gdb on dev, 2026-12-07: 60 of 200 creatures hit by one spell, each
// shouting to all 200 and each answer signalling its AI, froze the server for
// 3.7 s, and destroying 200 creatures that had seen each other (an event to
// every perceiver of each) froze it for 12.6 s, nearly all of both in
// AddEventAbsoluteTime's walk. On production the same Temple Defense horde
// froze everyone for 1 to 5 s at a time.
//
// The hook places an event exactly where AddEventAbsoluteTime would, without
// that walk:
//
// - If the last event it placed is still queued and due at the same moment,
//   and the one after it is later, the new one goes straight after it. That is
//   every event of a burst but the first. The last event is forgotten before
//   GetPendingEvent or ClearEventQueue takes it off the head, so its node is
//   never read once freed.
// - Otherwise it walks from both ends at once, for the first event later than
//   the new one from the head or the last one not later from the tail. In a
//   sorted list that is one place, found in the fewer steps.
//
// NWNX_RISENHOLM_FAST_EVENT_QUEUE=n leaves the engine's walk as it was. With
// NWNX_RISENHOLM_FAST_EVENT_QUEUE_VERIFY=y every event is placed where the
// engine's walk puts it, and the place the hook would have used is checked
// against it; any difference is logged as EVENTQUEUE. That pays the engine's
// cost, so it is for testing.
namespace EventQueue
{
    static_assert(offsetof(CServerAIMaster, m_lEventQueue) == 0x80, "CServerAIMaster layout changed");
    static_assert(sizeof(CServerAIEventNode) == 0x20, "CServerAIEventNode layout changed");
    static_assert(offsetof(CServerAIEventNode, m_pEventData) == 0x18, "CServerAIEventNode layout changed");

    enum class Mode { Engine, Fast, Verify };

    static Mode GetMode()
    {
        static const Mode s_eMode = []() -> Mode
        {
            const bool bOn = Config::Get<bool>("FAST_EVENT_QUEUE", true);
            const bool bVerify = bOn && Config::Get<bool>("FAST_EVENT_QUEUE_VERIFY", false);
            const Mode e = !bOn ? Mode::Engine : bVerify ? Mode::Verify : Mode::Fast;
            LOG_INFO("AI event queue, events due now placed without a walk: %s",
                e == Mode::Engine ? "off" : e == Mode::Verify ? "on, checked against the engine's walk" : "on");
            return e;
        }();

        return s_eMode;
    }

    static const bool s_bModeLogged = (GetMode(), true);

    // The node of the last event placed here, while it is still in the queue.
    static CExoLinkedListNode *s_pLast = nullptr;

    // For the summary: a minute's events, how many went straight after the
    // last, and the longest walk.
    static uint32_t s_nPlaced = 0;
    static uint32_t s_nAfterLast = 0;
    static uint32_t s_nLongestWalk = 0;
    static uint32_t s_nLongestQueue = 0;
    static uint32_t s_nMismatches = 0;
    static std::chrono::steady_clock::time_point s_tSummary = std::chrono::steady_clock::now();

    static int32_t Compare(CWorldTimer *pTimer, CExoLinkedListNode *pNode, uint32_t nDay, uint32_t nTime)
    {
        const auto *pEvent = static_cast<CServerAIEventNode*>(pNode->pObject);
        return pTimer->CompareWorldTimes(pEvent->m_nCalendarDay, pEvent->m_nTimeOfDay, nDay, nTime);
    }

    // Where AddEventAbsoluteTime puts it: in front of the first event later
    // than it, or at the tail (nullptr).
    static CExoLinkedListNode *EnginePlace(CExoLinkedListInternal *pList, CWorldTimer *pTimer,
        uint32_t nDay, uint32_t nTime)
    {
        for (auto *pNode = pList->pHead; pNode; pNode = pNode->pNext)
        {
            if (Compare(pTimer, pNode, nDay, nTime) == 1)
                return pNode;
        }

        return nullptr;
    }

    // The same place, found straight after the last event placed (bAfterLast)
    // or from both ends at once, nSteps steps each way.
    static CExoLinkedListNode *FastPlace(CExoLinkedListInternal *pList, CWorldTimer *pTimer,
        uint32_t nDay, uint32_t nTime, bool &bAfterLast, uint32_t &nSteps)
    {
        nSteps = 0;
        bAfterLast = s_pLast && Compare(pTimer, s_pLast, nDay, nTime) == 0 &&
            (!s_pLast->pNext || Compare(pTimer, s_pLast->pNext, nDay, nTime) == 1);

        if (bAfterLast)
            return s_pLast->pNext;

        auto *pFront = pList->pHead;
        auto *pBack = pList->pTail;

        while (pFront && pBack)
        {
            if (Compare(pTimer, pFront, nDay, nTime) == 1)
                return pFront;

            if (Compare(pTimer, pBack, nDay, nTime) != 1)
                return pBack->pNext;

            pFront = pFront->pNext;
            pBack = pBack->pPrev;
            ++nSteps;
        }

        // An empty list, or (not in a sorted one) a walk off an end: the tail
        // as the engine's walk ends, or the head when every event is later.
        return pFront ? pList->pHead : nullptr;
    }

    static void Summarise(CExoLinkedListInternal *pList)
    {
        s_nLongestQueue = std::max(s_nLongestQueue, pList->m_nCount);

        const auto tNow = std::chrono::steady_clock::now();
        if (tNow - s_tSummary < std::chrono::seconds(60))
            return;

        // Only a minute in which the hook mattered: a burst it walked through
        // or skipped, rather than the few steps of an ordinary event.
        if (s_nLongestWalk >= 1000 || s_nAfterLast >= 10000)
        {
            LOG_INFO("Event queue: last 60 s, %u events due now placed, %u straight after the last, longest walk %u steps, queue up to %u%s",
                s_nPlaced, s_nAfterLast, s_nLongestWalk, s_nLongestQueue,
                s_nMismatches ? ", PLACES DIFFERED FROM THE ENGINE'S (EVENTQUEUE)" : "");
        }

        s_tSummary = tNow;
        s_nPlaced = s_nAfterLast = s_nLongestWalk = s_nLongestQueue = 0;
    }

    static BOOL Add(CServerAIMaster *pThis, uint32_t nDay, uint32_t nTime, ObjectID oidCaller, ObjectID oidObject,
        uint32_t nEventId, void *pEventData, bool bVerify)
    {
        auto *pList = pThis->m_lEventQueue.m_pcExoLinkedListInternal;
        auto *pTimer = pThis->m_pExoAppInternal->m_pWorldTimer;

        // As the engine builds it, freed by GetPendingEvent with a sized delete of 0x20.
        auto *pEvent = new CServerAIEventNode;
        pEvent->m_nCalendarDay = nDay;
        pEvent->m_nTimeOfDay = nTime;
        pEvent->m_nCallerObjectId = oidCaller;
        pEvent->m_nObjectId = oidObject;
        pEvent->m_nEventId = nEventId;
        pEvent->m_pEventData = pEventData;

        bool bAfterLast;
        uint32_t nSteps;
        auto *pBefore = FastPlace(pList, pTimer, nDay, nTime, bAfterLast, nSteps);

        if (bVerify)
        {
            auto *pEngine = EnginePlace(pList, pTimer, nDay, nTime);

            if (pEngine != pBefore)
            {
                if (++s_nMismatches <= 50)
                {
                    LOG_WARNING("EVENTQUEUE: event %u for %x due %u/%u placed where the engine's walk puts it, not before %p (%s), in a queue of %u",
                        nEventId, oidObject, nDay, nTime, (void*)pBefore,
                        bAfterLast ? "after the last" : "walked", pList->m_nCount);
                }
                pBefore = pEngine;
            }
        }

        if (pBefore)
            pList->AddBefore(pEvent, pBefore);
        else
            pList->AddTail(pEvent);

        // The new node, found by its place rather than AddBefore's return.
        s_pLast = pBefore ? pBefore->pPrev : pList->pTail;

        ++s_nPlaced;
        s_nAfterLast += bAfterLast;
        s_nLongestWalk = std::max(s_nLongestWalk, nSteps);
        Summarise(pList);

        return true;
    }
}

static Hooks::Hook s_EventQueueAddHook = Hooks::HookFunction(&CServerAIMaster::AddEventAbsoluteTime,
    +[](CServerAIMaster *pThis, uint32_t nDay, uint32_t nTime, OBJECT_ID oidCaller, OBJECT_ID oidObject,
        uint32_t nEventId, void *pEventData) -> BOOL
    {
        const auto eMode = EventQueue::GetMode();

        if (eMode == EventQueue::Mode::Engine)
            return s_EventQueueAddHook->CallOriginal<BOOL>(pThis, nDay, nTime, oidCaller, oidObject, nEventId, pEventData);

        return EventQueue::Add(pThis, nDay, nTime, oidCaller, oidObject, nEventId, pEventData,
            eMode == EventQueue::Mode::Verify);
    }, Hooks::Order::Final);

// The only two places an event leaves the queue, both from its head.
static Hooks::Hook s_EventQueuePendingHook = Hooks::HookFunction(&CServerAIMaster::GetPendingEvent,
    +[](CServerAIMaster *pThis, uint32_t *pDay, uint32_t *pTime, OBJECT_ID *pCaller, OBJECT_ID *pObject,
        uint32_t *pEventId, void **ppEventData) -> BOOL
    {
        if (EventQueue::s_pLast && EventQueue::s_pLast == pThis->m_lEventQueue.m_pcExoLinkedListInternal->pHead)
            EventQueue::s_pLast = nullptr;

        return s_EventQueuePendingHook->CallOriginal<BOOL>(pThis, pDay, pTime, pCaller, pObject, pEventId, ppEventData);
    }, Hooks::Order::Earliest);

static Hooks::Hook s_EventQueueClearHook = Hooks::HookFunction(&CServerAIMaster::ClearEventQueue,
    +[](CServerAIMaster *pThis) -> void
    {
        EventQueue::s_pLast = nullptr;
        s_EventQueueClearHook->CallOriginal<void>(pThis);
    }, Hooks::Order::Earliest);


// RISENHOLM MODIFICATION: cast data, carried with a spell cast to its script.
//
// NWNX_Risenholm_AddCastSpellActions queues a cast as NWNX_Creature_AddCastSpellActions
// does, with a string of the module's (JSON by convention) that goes with that cast and no
// other. NWNX_Risenholm_GetCastData reads it back wherever the cast is being dealt with:
// its input event (NWNX_ON_INPUT_CAST_SPELL), anything run while its action casts
// (NWNX_ON_DECREMENT_SPELL_COUNT, NWNX_ON_CAST_SPELL), and the spell's own script, with
// whatever that runs through ExecuteScript (the spellhook). NWNX_Risenholm_SetCastData
// changes it from any of those, for the stages after.
//
// Nothing the engine keeps was this cast's in all of those places. The module's scripted
// casts went in as class 255 with facts hidden in other fields: the cast class in metamagic
// bits, a free cast in the domain level, or a counted mark on the caster that a later
// script took off. In the spell's script even the hidden fields are not the cast's own:
// the engine runs the script on an AIMasterEvent::SpellImpact posted for after the
// projectile's flight, and for it puts back the cast's spell, target, position, item, and
// feat on the caster (CNWSCreature::EventHandler, 8193.37 @ 0x4807a3), but not its domain
// level, class, or metamagic, which a cast begun since has overwritten.
//
// The data follows the cast through four stages:
//   - Queued: CNWSCreature::AddCastSpellActions. Every cast queued is given an entry, with
//     data or none, and each new cast action it adds is filed under it. This hook wraps
//     NWNX_Events' (Earliest against its Early), so the input event runs inside it and
//     reads the entry. A cast queued inside another's input event, by the same creature
//     and with no data of its own, takes that cast's: that is a script putting another
//     cast in its place, as pw_mod_inp_sp_b's Polarized re-queue does.
//   - Cast: CNWSCreature::AIActionCastSpell, every frame of the action. Its node's entry
//     is current (one is made for a node filed under none); a result other than 1 ends the
//     action and unfiles the node, and so does CNWSCreature::ClearAction.
//   - Impact posted: the outermost CNWSObject::SpellCastAndImpact made inside the caster's
//     own cast action, of the spell it casts, with no item, is the cast's own. Any other (an
//     item's, or one a script brings about inside a cast's events, which come deeper than
//     the cast's own) pushes an empty frame, so its cast events read no cast's data.
//     NWNX_Creature_DoItemCastSpell (Doublecast's, from pw_mod_spafter) goes through none of
//     these hooks: it posts an ItemOnHitSpellImpact, whose script runs later outside any cast
//     and reads "" (seen on dev 2026-12-07). The SpellImpact event it posts
//     through CServerAIMaster::AddEventDeltaTime is filed under the cast by the script data
//     the event carries. Any other SpellImpact posted unfiles its pointer, so a freed one
//     the allocator hands out again never brings a stale cast with it.
//   - Script: CNWSCreature::EventHandler for that event, which runs the spell's script
//     inline (RunScript @ 0x4808fc). The entry is current while it runs, then dropped.
// Each stage pushes the cast it is about onto a stack and pops it after, so a script that
// queues another cast, or an event run inside another's, reads its own.
//
// Not covered: casts by placeables and doors (their own AIActionCastSpell and
// EventHandler), item casts (AIActionItemCastSpell, NWNX_Creature_DoItemCastSpell), and
// the scripts of an area of effect a spell leaves, which run later on the AoE object.
// NWNX_Risenholm_GetCastData gives "" there.
//
// NWNX_RISENHOLM_CAST_DATA=n leaves every hook to the engine, and GetCastData gives "".
namespace CastData
{
    struct Entry
    {
        ObjectID oidCaster;
        int32_t nSpellId;       // as queued: a node found casting another spell is not this cast
        uint64_t nSerial;       // later entries have larger ones
        std::string sData;
    };
    using EntryPtr = std::shared_ptr<Entry>;

    // Other: a spell cast and impact that is not a followed cast's own (an item cast, or one a
    // script makes from inside another cast's events), whose events read no cast's data.
    enum class Stage { Queue, Cast, Script, Other };

    struct Frame
    {
        Stage eStage;
        EntryPtr pEntry;        // null for a stage no followed cast is in
    };

    static bool GetEnabled()
    {
        static const bool s_bEnabled = []()
        {
            const bool bOn = Config::Get<bool>("CAST_DATA", true);
            LOG_INFO("Cast data carried with spell casts: %s", bOn ? "on" : "off");
            return bOn;
        }();

        return s_bEnabled;
    }

    static const bool s_bEnabledLogged = (GetEnabled(), true);

    static uint64_t s_nSerial = 0;
    // Queued and casting actions, by node (compared only: one may be gone).
    static std::unordered_map<CNWSObjectActionNode*, EntryPtr> s_ByNode;
    // Posted SpellImpact events, by the script data each carries.
    static std::unordered_map<void*, EntryPtr> s_ByImpact;
    static std::vector<Frame> s_Stack;
    // The data NWNX_Risenholm_AddCastSpellActions queues with, for the AddCastSpellActions
    // it calls. Set only around that call.
    static std::optional<std::string> s_sNext;
    // SpellCastAndImpact's nesting, and the cast whose own impact the outermost is posting.
    static int32_t s_nImpactDepth = 0;
    static EntryPtr s_pImpactPending;

    static constexpr size_t PURGE_AT = 1024;

    static EntryPtr MakeEntry(ObjectID oidCaster, int32_t nSpellId)
    {
        auto pEntry = std::make_shared<Entry>();
        pEntry->oidCaster = oidCaster;
        pEntry->nSpellId = nSpellId;
        pEntry->nSerial = ++s_nSerial;
        return pEntry;
    }

    // Entries whose caster has gone without its cast being seen to an end, once there are
    // enough of them to matter.
    template <typename Map>
    static void Purge(Map &map)
    {
        if (map.size() < PURGE_AT)
            return;

        for (auto it = map.begin(); it != map.end();)
            it = Utils::GetGameObject(it->second->oidCaster) ? std::next(it) : map.erase(it);
    }

    static void GetCastNodes(CNWSObject *pObject, std::vector<CNWSObjectActionNode*> &nodes)
    {
        nodes.clear();

        auto *pList = pObject->m_lQueuedActions.m_pcExoLinkedListInternal;
        if (!pList)
            return;

        for (auto pos = pList->pHead; pos; pos = pos->pNext)
        {
            auto *pNode = static_cast<CNWSObjectActionNode*>(pos->pObject);
            if (pNode && pNode->m_nActionId == ACTION_CASTSPELL)
                nodes.push_back(pNode);
        }
    }

    static Frame *GetCurrent()
    {
        return s_Stack.empty() ? nullptr : &s_Stack.back();
    }
}

static Hooks::Hook s_CastDataQueueHook = Hooks::HookFunction(&CNWSCreature::AddCastSpellActions,
    +[](CNWSCreature *pCreature, uint32_t nSpellId, int32_t nMultiClass, int32_t nDomainLevel, int32_t nMetaType,
        BOOL bSpontaneousCast, Vector vTargetLocation, ObjectID oidTarget, BOOL bAreaTarget, BOOL bAddToFront,
        BOOL bFake, uint8_t nProjectilePathType, BOOL bInstant, BOOL bAllowPolymorphedCast, int32_t nFeat,
        uint8_t nCasterLevel) -> BOOL
    {
        auto CallOriginal = [&]() -> BOOL
        {
            return s_CastDataQueueHook->CallOriginal<BOOL>(pCreature, nSpellId, nMultiClass, nDomainLevel, nMetaType,
                bSpontaneousCast, vTargetLocation, oidTarget, bAreaTarget, bAddToFront, bFake, nProjectilePathType,
                bInstant, bAllowPolymorphedCast, nFeat, nCasterLevel);
        };

        if (!CastData::GetEnabled())
            return CallOriginal();

        using namespace CastData;

        EntryPtr pEntry = MakeEntry(pCreature->m_idSelf, (int32_t)nSpellId);

        if (s_sNext)
        {
            pEntry->sData = std::move(*s_sNext);
            s_sNext.reset();
        }
        else if (auto *pFrame = GetCurrent(); pFrame && pFrame->eStage == Stage::Queue && pFrame->pEntry &&
                 pFrame->pEntry->oidCaster == pCreature->m_idSelf)
        {
            // Queued from the input event of the cast it replaces.
            pEntry->sData = pFrame->pEntry->sData;
        }

        std::vector<CNWSObjectActionNode*> before, after;
        GetCastNodes(pCreature, before);

        s_Stack.push_back({Stage::Queue, pEntry});
        const BOOL bResult = CallOriginal();
        s_Stack.pop_back();

        GetCastNodes(pCreature, after);

        for (auto *pNode : after)
        {
            if (std::find(before.begin(), before.end(), pNode) != before.end())
                continue;

            // Queued under its own entry by a cast made inside this one's input event.
            auto it = s_ByNode.find(pNode);
            if (it != s_ByNode.end() && it->second->nSerial > pEntry->nSerial)
                continue;

            s_ByNode[pNode] = pEntry;
        }

        Purge(s_ByNode);
        return bResult;
    }, Hooks::Order::Earliest);

static Hooks::Hook s_CastDataCastHook = Hooks::HookFunction(&CNWSCreature::AIActionCastSpell,
    +[](CNWSCreature *pCreature, CNWSObjectActionNode *pNode) -> uint32_t
    {
        if (!CastData::GetEnabled() || !pNode)
            return s_CastDataCastHook->CallOriginal<uint32_t>(pCreature, pNode);

        using namespace CastData;

        const int32_t nSpellId = (int32_t)pNode->m_pParameter[CAST_PARAM_SPELL];
        EntryPtr pEntry;

        auto it = s_ByNode.find(pNode);
        if (it != s_ByNode.end() && it->second->oidCaster == pCreature->m_idSelf && it->second->nSpellId == nSpellId)
        {
            pEntry = it->second;
        }
        else
        {
            // A cast queued some way the queue hook did not see, or a node the allocator
            // has handed out again since a cast that was never seen to an end.
            pEntry = MakeEntry(pCreature->m_idSelf, nSpellId);
            s_ByNode[pNode] = pEntry;
            Purge(s_ByNode);
        }

        s_Stack.push_back({Stage::Cast, pEntry});
        const uint32_t nResult = s_CastDataCastHook->CallOriginal<uint32_t>(pCreature, pNode);
        s_Stack.pop_back();

        if (nResult != 1)
            s_ByNode.erase(pNode);

        return nResult;
    }, Hooks::Order::Earliest);

static Hooks::Hook s_CastDataClearHook = Hooks::HookFunction(Functions::_ZN12CNWSCreature11ClearActionEP20CNWSObjectActionNodei,
    (void*)+[](CNWSCreature *pCreature, CNWSObjectActionNode *pNode, BOOL bIsTopmostAction) -> BOOL
    {
        const BOOL bCleared = s_CastDataClearHook->CallOriginal<BOOL>(pCreature, pNode, bIsTopmostAction);

        // Only a node the engine agreed to clear: a cast past its conjure carries on.
        if (bCleared && !CastData::s_ByNode.empty())
            CastData::s_ByNode.erase(pNode);

        return bCleared;
    }, Hooks::Order::Early);

static Hooks::Hook s_CastDataImpactHook = Hooks::HookFunction(&CNWSObject::SpellCastAndImpact,
    +[](CNWSObject *pObject, uint32_t nSpellId, Vector vTargetPosition, ObjectID oidTarget, uint8_t nMultiClass,
        ObjectID oidItem, BOOL bSpellCountered, BOOL bCounteringSpell, uint8_t nProjectilePathType,
        BOOL bInstantSpell) -> void
    {
        auto CallOriginal = [&]()
        {
            s_CastDataImpactHook->CallOriginal<void>(pObject, nSpellId, vTargetPosition, oidTarget, nMultiClass,
                oidItem, bSpellCountered, bCounteringSpell, nProjectilePathType, bInstantSpell);
        };

        if (!CastData::GetEnabled())
            return CallOriginal();

        using namespace CastData;

        bool bOwn = false;

        if (s_nImpactDepth == 0)
        {
            s_pImpactPending.reset();

            auto *pFrame = GetCurrent();
            if (pFrame && pFrame->eStage == Stage::Cast && pFrame->pEntry &&
                pFrame->pEntry->oidCaster == pObject->m_idSelf && pFrame->pEntry->nSpellId == (int32_t)nSpellId &&
                oidItem == Constants::OBJECT_INVALID)
            {
                s_pImpactPending = pFrame->pEntry;
                bOwn = true;
            }
        }

        // Any other is no cast's: its NWNX_ON_CAST_SPELL events, run inside this call, must not
        // read a cast whose events it was made inside.
        if (!bOwn)
            s_Stack.push_back({Stage::Other, nullptr});

        s_nImpactDepth++;
        CallOriginal();
        s_nImpactDepth--;

        if (!bOwn)
            s_Stack.pop_back();

        if (s_nImpactDepth == 0)
            s_pImpactPending.reset();
    }, Hooks::Order::Earliest);

static Hooks::Hook s_CastDataPostHook = Hooks::HookFunction(&CServerAIMaster::AddEventDeltaTime,
    +[](CServerAIMaster *pThis, uint32_t nDaysFromNow, uint32_t nTimeFromNow, ObjectID oidCaller,
        ObjectID oidObject, uint32_t nEventId, void *pScript) -> BOOL
    {
        if (nEventId == Constants::AIMasterEvent::SpellImpact && pScript && CastData::GetEnabled())
        {
            using namespace CastData;

            if (s_pImpactPending && s_nImpactDepth == 1 && oidObject == s_pImpactPending->oidCaster)
            {
                s_ByImpact[pScript] = s_pImpactPending;
                s_pImpactPending.reset();
                Purge(s_ByImpact);
            }
            else if (!s_ByImpact.empty())
            {
                s_ByImpact.erase(pScript);
            }
        }

        return s_CastDataPostHook->CallOriginal<BOOL>(pThis, nDaysFromNow, nTimeFromNow, oidCaller, oidObject,
                                                      nEventId, pScript);
    }, Hooks::Order::Earliest);

static Hooks::Hook s_CastDataScriptHook = Hooks::HookFunction(Functions::_ZN12CNWSCreature12EventHandlerEjjPvjj,
    (void*)+[](CNWSCreature *pCreature, uint32_t nEventId, ObjectID oidCaller, void *pScript,
               uint32_t nCalendarDay, uint32_t nTimeOfDay) -> void
    {
        if (nEventId != Constants::AIMasterEvent::SpellImpact || !CastData::GetEnabled())
            return s_CastDataScriptHook->CallOriginal<void>(pCreature, nEventId, oidCaller, pScript, nCalendarDay,
                                                            nTimeOfDay);

        using namespace CastData;

        EntryPtr pEntry;

        if (pScript)
        {
            auto it = s_ByImpact.find(pScript);
            if (it != s_ByImpact.end())
            {
                pEntry = std::move(it->second);
                s_ByImpact.erase(it);
            }
        }

        // A frame even for an impact not followed, so that its script never reads a cast
        // further out.
        s_Stack.push_back({Stage::Script, pEntry});
        s_CastDataScriptHook->CallOriginal<void>(pCreature, nEventId, oidCaller, pScript, nCalendarDay, nTimeOfDay);
        s_Stack.pop_back();
    }, Hooks::Order::Earliest);

NWNX_EXPORT ArgumentStack AddCastSpellActions(ArgumentStack&& args)
{
    auto *pCreature                = Utils::PopCreature(args);
    auto oidTarget                 = args.extract<ObjectID>();
    const auto vTargetLocation     = args.extract<Vector>();
    const auto nSpellId            = args.extract<int32_t>();
    const auto nMultiClass         = args.extract<int32_t>();
    const auto nMetaType           = args.extract<int32_t>();
    const auto nDomainLevel        = args.extract<int32_t>();
    auto nProjectilePathType       = args.extract<int32_t>();
    const bool bInstant            = !!args.extract<int32_t>();
    const bool bClearActions       = !!args.extract<int32_t>();
    const bool bAddToFront         = !!args.extract<int32_t>();
    auto sCastData                 = args.extract<std::string>();

    if (!pCreature)
        return 0;

    // As NWNX_Creature_AddCastSpellActions, of which this is a copy but for the cast data.
    ASSERT_OR_THROW(oidTarget != Constants::OBJECT_INVALID);
    ASSERT_OR_THROW(nSpellId >= 0);
    ASSERT_OR_THROW(nMultiClass >= 0);
    ASSERT_OR_THROW(nMetaType >= 0);
    ASSERT_OR_THROW(nMetaType <= 32);
    ASSERT_OR_THROW(nDomainLevel >= 0);
    ASSERT_OR_THROW(nProjectilePathType >= 0);
    ASSERT_OR_THROW(nProjectilePathType <= 4);

    if (nProjectilePathType == 4)
        nProjectilePathType = 5;

    bool bAreaTarget = false;
    if (Utils::AsNWSArea(Utils::GetGameObject(oidTarget)))
    {
        bAreaTarget = true;
        oidTarget = Constants::OBJECT_INVALID;
    }

    if (bClearActions)
        pCreature->ActionManager(0x00000001);

    uint8_t nCasterLevel = 0xFF;
    if (nMultiClass == 254)
    {
        nCasterLevel = pCreature->m_pStats->GetSpellLikeAbilityCasterLevel(nSpellId);
        if (nCasterLevel == 0xFF)
            return 0;
    }

    if (!sCastData.empty())
        CastData::s_sNext = std::move(sCastData);

    const int32_t nResult = pCreature->AddCastSpellActions(nSpellId, nMultiClass, nDomainLevel, nMetaType, false,
        vTargetLocation, oidTarget, bAreaTarget, bAddToFront, false, (uint8_t)nProjectilePathType, bInstant, false, -1,
        nCasterLevel);

    // Not taken if the queue hook never ran.
    CastData::s_sNext.reset();

    if (nResult && bAddToFront && bInstant && !bClearActions)
        pCreature->m_bLastSpellCast = false;

    return nResult;
}

NWNX_EXPORT ArgumentStack GetCastData(ArgumentStack&&)
{
    auto *pFrame = CastData::GetCurrent();
    return std::string(pFrame && pFrame->pEntry ? pFrame->pEntry->sData : "");
}

NWNX_EXPORT ArgumentStack SetCastData(ArgumentStack&& args)
{
    const auto sCastData = args.extract<std::string>();

    if (auto *pFrame = CastData::GetCurrent(); pFrame && pFrame->pEntry)
        pFrame->pEntry->sData = sCastData;

    return {};
}

// ---------------------------------------------------------------------------
// Memory the engine and NWNX_Optimizations lose
// ---------------------------------------------------------------------------
//
// Found 2026-12-22 by walking every malloc chunk of the production server and
// looking for those nothing points to. 19 hours into a run it had lost 241 MB:
// 135 to NWNX_Effect's PackEffect (see PackEffect above), and the rest nearly
// all to the four below. Each frees what was lost and changes nothing else,
// and each has a switch, on unless set to n.
static bool GetFreeLostMemory(const char *sSwitch, const char *sWhat)
{
    const bool bOn = Config::Get<bool>(sSwitch, true);
    LOG_INFO("Free %s: %s", sWhat, bOn ? "on" : "off");
    return bOn;
}

// 1. RemoveItemProperty. The command pops its own copy of the item property,
// reads the id from it, clears the register that held it to use as "found
// nothing yet", and never frees it, except when the item is not valid. So
// every call lost a CGameEffect, its integers, and its tag. About 3,000 an hour
// on production, nine in ten of them weapon oils: refreshing an oil removes a
// property for each race it covers.
//
// The engine's own command (8193.37, read from the disassembly) with that copy
// freed on every path. As there, every applied effect with the id is hidden
// from scripts at once, and the last one found goes to the item's queued
// RemoveEffect event.
static Hooks::Hook s_RemoveItemPropertyHook = []() -> Hooks::Hook
{
    if (!GetFreeLostMemory("FREE_REMOVED_ITEMPROPERTIES", "the copies RemoveItemProperty is given"))
        return nullptr;

    return Hooks::HookFunction(&CNWSVirtualMachineCommands::ExecuteCommandRemoveItemProperty,
        +[](CNWSVirtualMachineCommands *pThis, int32_t, int32_t) -> int32_t
        {
            auto *pVM = Globals::VirtualMachine();
            ObjectID oidItem = Constants::OBJECT_INVALID;
            CGameEffect *pCopy = nullptr;

            if (!pVM->StackPopObject(&oidItem) ||
                !pVM->StackPopEngineStructure(Constants::VMStructure::ItemProperty, (void**)&pCopy))
                return Constants::VMError::StackUnderflow;

            if (!pCopy)
                return Constants::VMError::Success;

            SCOPEGUARD(Utils::DestroyGameEffect(pCopy));

            auto *pItem = Utils::AsNWSItem(Utils::GetGameObject(oidItem));

            if (!pItem)
                return Constants::VMError::Success;

            CGameEffect *pApplied = nullptr;

            for (auto *pEffect : pItem->m_appliedEffects)
            {
                if (pEffect->m_nID == pCopy->m_nID)
                {
                    pEffect->m_bExpose = false;
                    pApplied = pEffect;
                }
            }

            if (pApplied)
            {
                Globals::AppManager()->m_pServerExoApp->GetServerAIMaster()->AddEventDeltaTime(0, 0,
                    pThis->m_oidObjectRunScript, oidItem, Constants::AIMasterEvent::RemoveEffect, pApplied);
            }

            return Constants::VMError::Success;
        }, Hooks::Order::Final);
}();

// 2. Keyboard movement. CNWSCreature::AIActionDrive gives the creature a new
// one-point path, `new float[2]`, for every step it generates, over the
// pointer to the last one. The old list is freed here once the new one is in.
//
// It must not be freed twice. Driving into a friend can reach
// ResetWayPointData, which frees the list itself (BumpFriends, through an
// associate's ClearAllActions; found by walking the call graph), so a reset of
// the path being driven stands this down. Nothing else that frees the list,
// PlotPathInArea and SmoothPointsOnPath, can be reached from there.
static CPathfindInformation *s_pDrivePath = nullptr;
static float *s_pDriveOldPoints = nullptr;

static const bool s_bFreeDrivePaths = GetFreeLostMemory("FREE_DRIVE_PATHS", "the paths keyboard movement replaces");

static Hooks::Hook s_DriveResetWayPointDataHook = !s_bFreeDrivePaths ? nullptr :
    Hooks::HookFunction(&CPathfindInformation::ResetWayPointData,
    +[](CPathfindInformation *pThis) -> void
    {
        if (pThis == s_pDrivePath)
            s_pDriveOldPoints = nullptr;

        s_DriveResetWayPointDataHook->CallOriginal<void>(pThis);
    }, Hooks::Order::Early);

static Hooks::Hook s_DriveActionHook = !s_bFreeDrivePaths ? nullptr :
    Hooks::HookFunction(&CNWSCreature::AIActionDrive,
    +[](CNWSCreature *pThis, CNWSObjectActionNode *pNode) -> uint32_t
    {
        auto *pPath = pThis->m_pcPathfindInformation;
        const ObjectID oidSelf = pThis->m_idSelf;

        s_pDrivePath = pPath;
        s_pDriveOldPoints = pPath ? pPath->m_pfWayPoints : nullptr;

        const auto nResult = s_DriveActionHook->CallOriginal<uint32_t>(pThis, pNode);

        float *pOld = s_pDriveOldPoints;
        s_pDrivePath = nullptr;
        s_pDriveOldPoints = nullptr;

        // Looked up again: the creature may not have outlived its own step.
        if (pOld && Utils::AsNWSCreature(Utils::GetGameObject(oidSelf)) == pThis &&
            pThis->m_pcPathfindInformation == pPath && pPath->m_pfWayPoints != pOld)
        {
            ::operator delete[](pOld);
        }

        return nResult;
    }, Hooks::Order::Early);

// 3. Path searches that run out of time. CNWTileSurfaceMesh::IntraTileDFS
// parks the lists it was working through, one for each level it was deep, in
// the creature's CPathfindInformation, to carry on next time.
// Carrying on, it lowers m_nFirstTileFValueAlternativeSize to the level it is
// at, and DeleteFirstTileFValueAlternatives frees only up to that. Any list
// still parked above it was lost with the array. A filled slot always owns its
// list (taking one out clears the slot), so the rest of the array, up to the
// size it was made with, is freed first.
static std::unordered_map<CPathfindInformation*, int32_t> s_ParkedSearchSize;

static const bool s_bFreeParkedSearches =
    GetFreeLostMemory("FREE_PARKED_SEARCHES", "path searches given up half way");

static Hooks::Hook s_CreateParkedSearchHook = !s_bFreeParkedSearches ? nullptr :
    Hooks::HookFunction(&CPathfindInformation::CreateFirstTileFValueAlternatives,
    +[](CPathfindInformation *pThis, int32_t nSize) -> void
    {
        s_CreateParkedSearchHook->CallOriginal<void>(pThis, nSize);
        s_ParkedSearchSize[pThis] = nSize;
    }, Hooks::Order::Early);

static Hooks::Hook s_DeleteParkedSearchHook = !s_bFreeParkedSearches ? nullptr :
    Hooks::HookFunction(&CPathfindInformation::DeleteFirstTileFValueAlternatives,
    +[](CPathfindInformation *pThis) -> void
    {
        if (auto it = s_ParkedSearchSize.find(pThis); it != s_ParkedSearchSize.end())
        {
            if (auto **pLists = pThis->m_pcFirstTileFValueComputedAlternatives)
            {
                for (int32_t i = std::max(0, pThis->m_nFirstTileFValueAlternativeSize); i < it->second; i++)
                {
                    ::operator delete[](pLists[i]);
                    pLists[i] = nullptr;
                }
            }

            s_ParkedSearchSize.erase(it);
        }

        s_DeleteParkedSearchHook->CallOriginal<void>(pThis);
    }, Hooks::Order::Early);

// 4. What a player was last sent about each object. NWNX_Optimizations'
// LUO_LOOKUP takes every CLastUpdateObject off the player's own list, which the
// engine frees with the player, and keeps it in a table of its own. When the
// player goes it deletes the table, and the table does not free what is in it:
// about 52 records a logout. Fixed here and not in Plugins/Optimizations, which
// is upstream's (canon has the same code as of 2026-12-22).
//
// The records are noted as the engine makes them. Order::Late, because the
// lookup's own caller goes straight past any hook set earlier than its own.
// The table is gone by the time CNWSPlayer's destructor returns, so whatever
// is still noted for that player has no owner left.
static std::unordered_map<CLastUpdateObject*, CNWSPlayer*> s_UpdateRecordOwner;

//
// This rests on seeing every record destroyed: one that went unseen would be
// freed again at logout. Everything that destroys one, in the engine and in
// the lookup, calls this destructor (8193.37), and without it none of this
// runs.
static void *s_pUpdateRecordDestructor = dlsym(RTLD_DEFAULT, "_ZN17CLastUpdateObjectD1Ev");

static const bool s_bFreeUpdateRecords = []() -> bool
{
    if (!GetFreeLostMemory("FREE_UPDATE_RECORDS", "a leaving player's last-update records"))
        return false;

    if (!s_pUpdateRecordDestructor)
        LOG_ERROR("CLastUpdateObject's destructor not found; a leaving player's last-update records are still lost");

    return s_pUpdateRecordDestructor != nullptr;
}();

static Hooks::Hook s_NoteUpdateRecordHook = !s_bFreeUpdateRecords ? nullptr :
    Hooks::HookFunction(&CNWSMessage::CreateNewLastUpdateObject,
    +[](CNWSMessage *pThis, CNWSPlayer *pPlayer, CNWSObject *pObject, uint32_t *pUpdates, uint32_t *pAppearanceUpdates)
        -> CLastUpdateObject*
    {
        auto *pRecord = s_NoteUpdateRecordHook->CallOriginal<CLastUpdateObject*>(pThis, pPlayer, pObject, pUpdates,
            pAppearanceUpdates);

        if (pRecord)
            s_UpdateRecordOwner[pRecord] = pPlayer;

        return pRecord;
    }, Hooks::Order::Late);

static Hooks::Hook s_ForgetUpdateRecordHook = !s_bFreeUpdateRecords ? nullptr :
    Hooks::HookFunction(s_pUpdateRecordDestructor,
    (void*)+[](CLastUpdateObject *pThis) -> void
    {
        s_UpdateRecordOwner.erase(pThis);
        s_ForgetUpdateRecordHook->CallOriginal<void>(pThis);
    }, Hooks::Order::Early);

static Hooks::Hook s_FreeUpdateRecordsHook = !s_bFreeUpdateRecords ? nullptr :
    Hooks::HookFunction(Functions::_ZN10CNWSPlayerD1Ev,
    (void*)+[](CNWSPlayer *pThis) -> void
    {
        s_FreeUpdateRecordsHook->CallOriginal<void>(pThis);

        std::vector<CLastUpdateObject*> lost;

        for (const auto &[pRecord, pOwner] : s_UpdateRecordOwner)
        {
            if (pOwner == pThis)
                lost.push_back(pRecord);
        }

        // The destructor's hook above takes each out of the map.
        for (auto *pRecord : lost)
            delete pRecord;

        if (!lost.empty())
            LOG_INFO("Freed %zu last-update records of a player who left", lost.size());
    }, Hooks::Order::Earliest);

// ---------------------------------------------------------------------------------------------
// Off-hand items that are weapons to the client alone
// ---------------------------------------------------------------------------------------------
//
// The client lets two items share a quickbar slot, equipping both at one press, only when each
// passes CNWCCreature::CanDualWield. That takes the stock shields and the torch by their row
// numbers (14, 15, 56, and 57), and anything else only if baseitems.2da gives it a WeaponType. So
// a shield-slot item of our own (the Shield Gauntlet, the Parrying Dagger, and the censers) needs
// a WeaponType in the 2da to pair with a weapon as a shield does.
//
// The server reads the same column, and there it makes the item a second weapon: the two-weapon
// attack penalty on the main hand (GetAttackModifierVersus, GetMeleeAttackBonus), and off-hand
// attacks too unless its WeaponWield is 7 (CalculateOffHandAttacks). So as the server loads the
// 2da, every item that can only go in the off hand has its WeaponType put back to None, which is
// what the stock shields and the torch have. (Read from the disassembly of 8193.37, 2026-12-22.)
//
// CanDualWield answers 2, not 1, for an item with a RangedWeapon in the 2da, and SetButtonItem then
// pairs it with those four rows alone, so a sling or a thrown weapon would still not pair with an
// off-hand item of ours. Their rows leave RangedWeapon blank for that reason. The client's own code
// reads it nowhere else but the character select page; the server goes by it for range, attack
// bonus, and ammunition, so here it is filled in with the stock value: a thrown weapon's own row
// number, and the bullets' for a sling. The bows and crossbows keep theirs in the 2da: they take
// both hands, and never pair. (Same disassembly, 2026-12-23.)

static Hooks::Hook s_LoadBaseItemsHook = Hooks::HookFunction(&CNWBaseItemArray::Load,
    +[](CNWBaseItemArray *pThis) -> void
    {
        s_LoadBaseItemsHook->CallOriginal<void>(pThis);

        for (int32_t nBaseItem = 0; nBaseItem < pThis->m_nNumBaseItems; nBaseItem++)
        {
            auto *pBaseItem = pThis->GetBaseItem(nBaseItem);

            if (pBaseItem && pBaseItem->m_nWeaponType &&
                pBaseItem->m_nEquipableSlots == Constants::EquipmentSlot::LeftHand)
            {
                LOG_INFO("Base item %d only goes in the off hand: WeaponType %d is the client's alone",
                    nBaseItem, (int)pBaseItem->m_nWeaponType);
                pBaseItem->m_nWeaponType = 0;
            }

            // WeaponWield 10 is a sling, 11 a thrown weapon.
            if (pBaseItem && !pBaseItem->m_nWeaponRanged &&
                (pBaseItem->m_nWeaponWield == 10 || pBaseItem->m_nWeaponWield == 11))
            {
                pBaseItem->m_nWeaponRanged = pBaseItem->m_nWeaponWield == 11 ? nBaseItem : (int)Constants::BaseItem::Bullet;
                LOG_INFO("Base item %d is a ranged weapon to the server alone: RangedWeapon set to %d",
                    nBaseItem, (int)pBaseItem->m_nWeaponRanged);
            }
        }
    }, Hooks::Order::Early);
