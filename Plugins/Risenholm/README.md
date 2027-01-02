@page risenholm Readme
@ingroup risenholm

## Environment Variables

| Variable Name | Value | Notes |
| ------------- | :----: | ----- |
| `NWNX_RISENHOLM_TRIM_AI_STATIC_PLACEABLES` | true/false | Default true. Keeps static placeables out of the engine's per-frame AI update lists. They can never queue an action or run a script; they are put back if an effect is applied to one. |
| `NWNX_RISENHOLM_TRIM_AI_IDLE_PLACEABLES` | true/false | Default true. Same for non-static placeables with no heartbeat script that are not die-when-empty and have no inventory (the test `CNWSPlaceable::AIUpdate` itself uses to do nothing). Put back when an effect lands, an action is queued at either end of its queue, or `SetEventScript` gives it a heartbeat. Until 2027-01-01 an action put at the front of the queue was missed, which is what `PlayAnimation` does, so state animations never played with this on. |
| `NWNX_RISENHOLM_TRIM_AI_ITEMS` | true/false | Default true. Keeps items with no applied effects out of the AI update lists from creation; put back when an effect is applied. |
| `NWNX_RISENHOLM_TRIM_AI_IDLE_DOORS` | true/false | Default true. Same idle test for doors (heartbeat slot empty, no actions, no effects). Opening, closing, locking and bashing all put a door back. |
| `NWNX_RISENHOLM_TRIM_AI_IDLE_TRIGGERS` | true/false | Default true. Triggers with no heartbeat script and no actions leave the lists. Enter and exit detection is unaffected; it is done by the moving creature. |
| `NWNX_RISENHOLM_ITEM_AI_DIVISOR` | integer | 0 (default) leaves item updates alone. N runs `CNWSItem::AIUpdate` (an effect-list walk for items carrying effects) every Nth frame, staggered by object id; an expiring effect on an item runs late by at most N frames. 10 is a reasonable value. |
| `NWNX_RISENHOLM_IDLE_CREATURE_AI_DIVISOR` | integer | 0 (default) leaves creature AI alone. N runs `CNWSCreature::AIUpdate` only every Nth frame, staggered by object id, for creatures that are at VERY_LOW, not in combat, with no queued actions, in an area with no players. Timers catch up on the next visit; effects and heartbeats in empty areas run late by at most N frames. 20 is a reasonable value. |
| `NWNX_RISENHOLM_RUNSCRIPT_REMOVE_ON_DESTROY` | true/false | Runs the ON_REMOVED script of every `EffectRunScript` on a non-player creature when the creature is destroyed. The engine frees a destroyed object's effects without their removal handlers, so without this any cleanup done in ON_REMOVED silently never happens for DestroyObject, corpse decay, or the spawn sweep. The script runs just before deletion with a valid OBJECT_SELF; anything it queues on the creature itself is lost with it. Player characters are skipped, because their effects persist in the .bic and the engine does not run ON_APPLIED when reloading them. |
| `NWNX_RISENHOLM_STACK_ITEM_ABILITIES` | true/false | Makes every ability bonus on one item count, and every ability penalty. The engine counts only the largest of an item's effects on each ability, so +5 and +1 Strength on one item gave +5; with this on it gives +6. Spell effects keep the stock rule (only the largest of each spell's counts), and the totals are still capped by `SetAbilityBonusLimit` and `SetAbilityPenaltyLimit`. Replaces the Ability branch of `CNWSCreature::GetTotalEffectBonus`. |
| `NWNX_RISENHOLM_STACK_ITEM_SAVES` | true/false | Default true. The same for saving throws: every save bonus on one item that applies to a roll counts, and every penalty. The engine counts only the largest, so +3 Will and +4 against mind-affecting on one item gave +4 against a mind effect; with this on it gives +7. Spell effects keep the stock rule, and the totals are still capped by `SetSavingThrowBonusLimit`. Replaces the SavingThrow branch of `CNWSCreature::GetTotalEffectBonus`. |
| `NWNX_RISENHOLM_MERGE_PERSONAL_REPUTATION` | true/false | Default true. A creature that attacks an enemy again renews that enemy's personal dislike instead of adding another. See "One personal dislike per enemy" below. |
| `NWNX_RISENHOLM_FAST_COMBAT_STATE_BROADCAST` | true/false | Default true. An attack tells the attacker's and the victim's party of it by looking through the players, not through every member of the faction. See "Combat state to the party" below. |
| `NWNX_RISENHOLM_FAST_COMBAT_STATE_BROADCAST_VERIFY` | true/false | Default false. Makes the engine's walk too, without acting on it, and logs any call where it finds different creatures (`COMBATSTATE`). For testing only. |
| `NWNX_RISENHOLM_TIME_DELAYED_CALLS` | true/false | Default true. Times every delayed call (`DelayCommand`, `AssignCommand`, `ActionDoCommand`) by the place in a script that made it. See "Delayed calls, timed" below. |
| `NWNX_RISENHOLM_DELAYED_CALLS_BELOW_TICKS` | number | Default 40. Ten seconds in which the server ran under this many ticks a second have their delayed calls logged (`DELAYED`). 0 never logs for slowness. |
| `NWNX_RISENHOLM_DELAYED_CALLS_SLOW_MS` | number | Default 100. Ten seconds with one delayed call this long are logged too. 0 for never. |
| `NWNX_RISENHOLM_LOG_NUI` | true/false | Logs every NUI window the server sends a client (`NUI create:`) and every group layout it replaces (`NUI layout:`), with the character, account, window id, token, and calling script. A window with malformed JSON fails only on the client, as an error box reading `json.exception.type_error...`, and the server logs nothing, so these lines are the way to tell which window a player hit. Hooks `CNWSMessage::SendServerToPlayerNui_Create` and `_SetLayout` by symbol. |
| `NWNX_RISENHOLM_KEEP_ROUND_ON_RETARGET` | true/false | A creature whose attack action is cleared mid-round keeps the round's unfired attacks and makes them, on schedule, against whatever it attacks next in that round. See "A change of target keeps the combat round" below. |
| `NWNX_RISENHOLM_CAST_CUTS_ROUND` | 0/1/2 | A player's spell cast or item use during an attack round starts at once instead of waiting for the round to end. 0 (default) off; 1 the rest of the attack round is forgiven; 2 the rest is added to the spell round. See "A spell cast or item use in an attack round starts at once" below. |
| `NWNX_RISENHOLM_CAST_CUTS_ROUND_NPCS` | true/false | Gives NPCs the same. Default off. |
| `NWNX_RISENHOLM_CAST_LOSES_SIGHT` | true/false | Default true. A cast stops when its target hides from the caster at any point before the spell is let go, or goes to the target's `CAST_DECOY`. See "A cast stops when its target hides" below. |
| `NWNX_RISENHOLM_CAST_DATA` | true/false | Default true. Carries the data a cast was queued with (`NWNX_Risenholm_AddCastSpellActions`) to its events and its spell script. See "Cast data" below. |
| `NWNX_RISENHOLM_LOG_EFFECT_LOSS` | true/false | Default true. Logs `EFFECT_LOSS` lines when a player character loses its summon effect, has 12 or more timed or permanent effects removed within 2 s net of those applied (so recasts do not count), or has its summon unsummoned, each with the script that asked (a queued `RemoveEffect` is traced back to its caller) and a native backtrace; and when a queued removal event reads a different effect id than the one the script asked to remove (the effect was freed and its memory reused). At most 60 lines a minute. Hooks `CServerAIMaster::AddEventDeltaTime` and `OnEffectRemoved`, `CNWSCreature::EventHandler` and `UnsummonMyself`. |
| `NWNX_RISENHOLM_LOG_COMBAT_ROUND` | true/false | Logs every combat round start and end, each attack group as it fires, and each schedule kept and restored, with a millisecond clock (`Combat round [ms] <creature>: ...`). For measuring; every creature in combat logs, so leave it off on a live server. |
| `NWNX_RISENHOLM_FAST_TAG_LOOKUP` | true/false | Default true. Keeps the module's tag table in a hash map instead of the engine's sorted array, which every object created or destroyed had to shift. See "The module's tag table, as a hash map" below. |
| `NWNX_RISENHOLM_FAST_TAG_LOOKUP_VERIFY` | true/false | Default false. Keeps the engine's table too and logs any answer that differs (`TAGLOOKUP`). For testing only. |
| `NWNX_RISENHOLM_FAST_EVENT_QUEUE` | true/false | Default true. Puts each event due now in the AI event queue where the engine would without walking the queue to find the place. See "The AI event queue, without the walk" below. |
| `NWNX_RISENHOLM_FAST_EVENT_QUEUE_VERIFY` | true/false | Default false. Places every event where the engine's walk puts it and logs any place the hook would have chosen differently (`EVENTQUEUE`). For testing only. |
| `NWNX_RISENHOLM_RPC_PORT` | integer | Port for the RPC listener (see below). Unset or 0 (default): no listener. |
| `NWNX_RISENHOLM_RPC_SECRET` | string | Shared secret every RPC request must carry, at least 16 characters (`openssl rand -hex 32`). Required: with a port and no secret, or a short one, the listener refuses to start. |
| `NWNX_RISENHOLM_RPC_BIND` | address | Address the RPC listener binds. Default `127.0.0.1`. In Docker set `0.0.0.0` so another container can reach it, and do not publish the port. |
| `NWNX_RISENHOLM_RPC_SCRIPT_PREFIX` | string | What every script the RPC listener may run is named with. Default `pw_rpc_`. Must not be empty. |

Each switch is logged at plugin load. Measured together on the dev module (2026-09-21, idle): objects visited per frame 53,835 -> 7,579, `AIMasterUpdateState` 367 -> 240 ms per second. Call `NWNX_Risenholm_TrimAILists()` once from OnModuleLoad to sweep objects created by routes the hooks do not see.

## Local Variables

| Variable Name | VariableType | ObjectType | Values |
| -----------| ------------- | ------------- | ------ |
| `FLAT_FOOTED_STATE` | int | Creature | 1 = Always FlatFooted, 2 = Never FlatFooted |
| `SNEAK_ATTACK_IMMUNE` | int | Placeable | 1 = Immune to SneakAttacks |
| `DISABLE_COMBAT_SHUFFLE` | int | Creature | 1 = Disable Combat Shuffle |
| `LOADOUT_DORMANT` | int | Item | 1 = Dormant: none of its properties reach its wearer (see below) |
| `NO_BUDGE` | int | Creature | No longer read: the budge is off for every creature (see below) |
| `POSE_POSED` | int | Creature | 1 = Holding a pose: barter with them answers "busy" (see RefreshPlayerListEntry) |
| `PROJECTILE_TYPE` | int | Creature | The projectile its shots and throws are drawn as, a `DamageRangedProjectile` of `ammunitiontypes.2da`; 0 or unset = the item's own (see "No ammunition") |
| `CAST_DECOY` | object | Creature | A hostile spell at this creature goes to the decoy named when it hides from the caster (see "A cast stops when its target hides") |
| `CAST_DECOY_FROM`, `CAST_DECOY_TARGET` | object | Creature | Set by the plugin on a caster whose cast went to a decoy, for `pw_cast_decoy`: the old target and the decoy |
| `QUICKENED_USE` | int | Item | 1 = the item's uses go two to a round, as a Quickened spell (see "Quickened item uses"). Read when each use's action starts; the module sets or clears it for every use |

### Dormant equipment

Hooks on `CNWSItemPropertyHandler::OnItemPropertyApplied` and `OnItemPropertyRemoved`, at
`Order::Early` so they sit outside NWNX_Events' hooks on the same functions. While an item carries
the `LOADOUT_DORMANT` local, both do nothing for its permanent properties: those never reach the
wearer, whether on equip, at login, or when one is added to it while worn, and skipping the removal
in step keeps Bonus Spell Slot balanced. Temporary properties (an oil,
Magic Vestment, anything cast on the item) apply as normal. Because the Events hooks are skipped too,
`NWNX_ON_ITEMPROPERTY_EFFECT_*` does not fire for a dormant item's permanent properties.
`AddItemCastSpellActions` and `UseItemInstant` refuse a worn dormant item's Cast Spell properties.

The engine runs the module's OnUnequip script before `CNWSItem::RemoveItemProperties`
(`CNWSCreature::UnequipItem`, 8193.37), so the module must not clear the local from inside
OnUnequip, or the removal would take off properties that were never applied.

The item itself is untouched, so anything reading its properties still sees them all. The module
decides what is dormant: see `pw_inc_loadout.nss`, which sets the local before the engine applies
anything and clears it only after the engine's unequip.

`NWNX_Risenholm_ApplyItemProperties(oCreature, oItem)` wakes an item that is already worn, once its
local has been cleared: the per-property loop of `CNWSItem::ApplyItemProperties`, over permanent
properties only (the temporary ones were never held back, so applying them again would stack them),
then `ComputeArmourClass` and `UpdateCombatInformation`, the steps `CNWSCreature::EquipItem` takes
around putting an item in its slot.

### Equipped weight

A hook on `CNWSCreature::UpdateEncumbranceState` first rebuilds `m_nEquippedWeight` from the
equipment slots (`ComputeTotalEquippedWeight`). The engine keeps that field as a running total,
added to by `EquipItem` and subtracted from by `UnequipItem`, and never recomputes it, so a worn
item whose weight changes leaves the total wrong by the difference. The module changes worn
items' weight routinely: Magic Vestment's weight reduction and the mirrored Base Item Weight
Reduction on an off-hand both go on from OnPlayerEquipItem, which the engine queues to run after
the weight was added, and come off from OnPlayerUnEquipItem, whose `RemoveItemProperty` is
queued to run after the weight was subtracted. Each swap leaked the difference, and a character's
weight crept up (8193.37, 2026-09-29). The engine calls `UpdateEncumbranceState` after every
equip, unequip, pack change, and weight-property change, and it is the only writer of the total
the client is sent, so rebuilding there keeps the figure right and heals a leak already carried.

### No ammunition

Bows, crossbows, and slings need no arrows, bolts, or bullets, and thrown weapons are never used up.
Each fires every attack of the round with nothing in the ammunition slot. No property is involved.

The engine's own way, the Unlimited Ammunition property, makes a new stack of ammunition every time
the launcher is equipped, the login included, so anything a script had put on the last stack was lost
with it. Until 2026-12-31 the module gave every launcher that property. `CNWSItemPropertyHandler`'s
`ApplyUnlimitedAmmo` and `RemoveUnlimitedAmmo` do nothing now, so an old launcher that still has it is
harmless, and the module takes it off as it finds it (`pw_mod_equ`).

Every function in the engine that reads the ammunition slots was gone through (8193.37). Those that
need something there are hooked:

- `CNWSCreature::GetAmmunitionAvailable` answers with the attacks asked for, for a launcher or one of the
  three thrown base items. The engine answers with the stack's size, 0 for an empty slot and 1 for a
  thrown weapon, which does not stack: one attack per attack action, three a round.
- `CNWSCreature::ResolveAmmunition` does nothing, so an NPC's arrows are not used up either.
- `CNWSCreature::ResolveSafeProjectile` sends no projectile at all with no ammunition. It is given the
  launcher itself to look at instead. It only reads damage properties, to choose the projectile.
- `CNWSCreature::EquipMostDamagingAmmunition` answers yes for a launcher, or
  `ActionEquipMostDamagingRanged` and the AI would never draw one.

Real ammunition in the slot still counts: an NPC with fire arrows shoots fire arrows, and deals their
damage. A Weapon Rune's element is not on any item, so the module names the projectile in the creature's
`PROJECTILE_TYPE` local (`SetRuneDamageType` in `pw_inc_elemental`), and a hook on
`CNWSObject::BroadcastSafeProjectile` sends that instead. It is a `DamageRangedProjectile` of
`ammunitiontypes.2da`: 1 to 5 are the base game's elements, 6 and 7 are the engine's own for spells, and
the module's own begin at 8. The engine sends a client older than 8193.36.4 the plain projectile for those.

**The module and the plugin must be deployed together.** A module that has stopped giving launchers the
property, on a server without these hooks, has bows that cannot fire.

### Item uses

A hook on `CNWSCreature::AIActionItemCastSpell` makes an item use cast once and keeps a charged
item from being used up. The engine casts, and consumes, on every call of that action that finds
the creature's `m_bLastSpellCast` clear once the conjure time is up, and checks the uses left only
before it. `NWNX_Creature_AddCastSpellActions` clears that flag for an instant cast added to the
front of the queue, and an instant cast that fails never sets it again, so an item use still in
its tail fired a second time: a free cast, a second consumption, and for a charged item left at 0
charges the item destroyed (`NWNX_TWEAKS_PRESERVE_DEPLETED_ITEMS` only covers a call entered with
1 to 5 charges). A ring was lost this way on production (8193.37, 2026-10-01). The hook remembers
a use that has cast and sets the flag again if that use comes round with it clear, and holds the
item plot for any call that uses a charges-per-use property. Read from the disassembly and
reproduced on the dev server with an NPC: an instant cast queued in front of a ring use, at a
target destroyed before it ran, cast the ring twice and destroyed it without the hook, and once,
ring kept, with it.

### Quickened item uses

An item whose `QUICKENED_USE` local is set when its use starts is used two to a six-second round, as
a Quickened spell is. The module sets or clears the local for each use from its
`NWNX_ON_USE_ITEM_BEFORE` handler, which every use goes through (the client's, `ActionUseItem*`,
and an NPC's talent all call `CNWSCreature::UseItem`). The plugin leaves it in place, since
several uses queued at once are all marked before the first starts.

`CNWSCreature::AIActionItemCastSpell` times a use by the item's base item alone (8193.37
disassembly): a potion casts at 0.75 s in a 3 s spell round (`FAST_SPELLCAST_ROUND`); a scroll
reads until 2.5 s and runs a 6 s round; anything else casts at 0.5 s in a 6 s round. Haste is
never read. The spell round is what paces uses, since the wait queued before the next use holds
through it. A marked use gets the 3 s round, and a scroll reads until 1 s instead, so that its
action is exactly a Quickened spell's (1 s plus the spell's `CastTime`). The read is cut by
starting the action's clock 1.5 s early, so every step of the use comes that much sooner and
nothing else in the use changes; the round is started at the fast length plus the cut and its
pause shortened by the cut, since the engine sizes both from the uncut action. A first call that
finds a round already running starts none, as the engine does. Hooks
`CNWSCreature::AIActionItemCastSpell` and `CNWSCombatRound::StartCombatRoundCast`.

A grenade (base item 81) otherwise has that wait swapped for a 0.25 s one as its use is queued, so
that grenades go one after another. A marked grenade keeps it, or the next use would start inside
the 3 s round: queued gadgets went 1.75 s apart, three to a round, on dev.

### CreateAfterimage

`NWNX_Risenholm_PrepareAfterimage(oCreature)` serialises a creature once for a batch of clones and `NWNX_Risenholm_ReleaseAfterimage()` drops that snapshot; `NWNX_Risenholm_CreateAfterimage(oCreature, lLocation, nFaction, fAnimationSpeed)` clones a creature natively for the afterimage attacks: the action queue, combat round, and equipment are copied; the backpack, local variables, and stealth mode are not; of the creature's effects and its items' properties only the ones that decide how it looks (visual effects and polymorph) are kept, and no area-of-effect effect ever is, since loading one whose aura is gone makes a new aura. The clone is drawn with the creature's own head, not one set by `SetDisplayedHead`, and has no `DISABLE_COMBAT_SHUFFLE` local: the caller sets both. It comes back plot, unusable, unlootable, non-PC, at full hit points, in engine faction `nFaction`, tagged with the `IS_SET_PIECE` and `IS_VFX` locals, with `VFX_DUR_INVISIBILITY`, a permanent 100% miss chance, a permanent cutscene ghost, and animation speed `fAnimationSpeed` already applied. Replaces the `ObjectToJson`/`JsonToObject` path, which serialised the whole inventory only to discard it.

### CreateAfterimageGhost

`NWNX_Risenholm_CreateAfterimageGhost(oCreature, lLocation, oTarget, nFaction, fAnimationSpeed, fLifetime, nSwingMs, nReaction, fSwingDelay)` shows an afterimage as a ghost: a creature built from the same snapshot as `CreateAfterimage`'s clone, with the head the creature is drawn with, but never added to an area and taken out of the AI's lists, so nothing perceives it and it has no AI or combat round. It is written straight to each player who is being shown `oCreature`, at the ready, and swings once at `oTarget` after `fSwingDelay` seconds: a hand-made attack that misses, sent as an update of the attack animation. It is taken off those clients `fLifetime` seconds after its swing and destroyed. A ghost does not walk, and none is made of a creature holding a ranged weapon (it returns `OBJECT_INVALID`). The engine introduces a new creature to a client in two updates, the material values, UI discovery mask, and animation swaps coming in the second, so both are written at once. `NWNX_Risenholm_GetAfterimageGhostsSupported()` returns 1, for a script to learn whether the build has ghosts.

### CreatureToCloneJson

`NWNX_Risenholm_CreatureToCloneJson(oCreature)` returns a creature as `ObjectToJson(oCreature, TRUE)` saves it, less its backpack, its local variables, and its own SQLite database, which are set aside for the save and put back after it. Every effect and every equipped item are kept. `ObjectToJson` saves every item a creature carries, so a copy made from it for Shadow Step's clone cost 150 ms and more for a character with a full pack, nearly all of it items the clone then dropped. `NWNX_Risenholm_GetCloneJsonSupported()` returns 1, for a script to learn whether the build has it.

### SetAlwaysWalk

`NWNX_Risenholm_SetAlwaysWalk(oCreature, bWalk)` replaces `NWNX_Player_SetAlwaysWalk`, which is
broken. Both write `CNWSCreature::m_bForcedWalk`, and so does the engine, from
`CNWSEffectListHandler::OnApplyLimitMovementSpeed` / `OnRemoveLimitMovementSpeed` on effect
true-type 59 -- the one effect it uses to express stealth mode, Slow and encumbrance alike. Turning
the override off therefore has to check whether one of those still holds the flag, and upstream's
check is a `std::bsearch` whose comparator dereferences the list's `CGameEffect*` slots as if they
were effects, so it has never matched. The symptom was a player toggling Force Walk off while
sneaking and being able to run while hidden.

Use this, not the Player version, and do not "fix" `Plugins/Player` instead -- that is upstream's
file and the next `canon` merge would take the fix with it.

State is per-session, matching the engine flag; the module keeps the player's preference in the PC
local `IS_FORCE_WALK_ON` and re-pushes it from `pw_mod_enter.nss` on login.

### PackEffect

`NWNX_Risenholm_PackEffect(e)` replaces `NWNX_Effect_PackEffect`, which leaks. Upstream's pops both
link effects off the argument stack and keeps each only when its `bLink*Valid` flag is set; one it
does not keep is never freed. An effect with no links comes out of `NWNX_Effect_UnpackEffect` with
two empty ones, so unpacking and repacking it to change a field lost two `CGameEffect`s, about 675
bytes, every time. On production that was a quarter of the heap the server grew until it ran out of
memory (2026-12-21). This version frees them, and is otherwise the same field for field.

Use this, not the Effect version, and do not fix `Plugins/Effect` instead, for the same reason as
SetAlwaysWalk above. `GetPackEffectSupported` returns 1; the script wrapper asks it once a load and
calls NWNX_Effect's version on a build that lacks it.

### RefreshPlayerListEntry

A client knows which creatures are players only by the object id in each player-list entry. A
creature on no entry is an NPC to it: Talk cursor, a conversation on a click, no Barter, and no
clickable reply portrait on its chat lines. The engine writes the creature the player is driving,
so any entry sent during a possession took the player's own character off the list, and everyone
could see that its player was away (reported for Scar Intruders 2026-12-27).

So while a player is driving something else, the plugin makes these name their own character:

- every player-list message to anybody else, whoever sends it. Their own client is always sent the
  creature they are driving, which it needs to follow them from one to another. After a broadcast
  that would tell it otherwise, a second message puts it right.
- every tell they send, name and all, so that the portrait on it can be clicked. A disguise
  (NWNX_Rename) shows as it would from the character. Not a DM's.

Barter with the body they left answers "busy". The engine says that itself while the driven creature
is the character's familiar, which NWNX_Player makes it; without that link it crashed the server.
Barter with a character holding a `/pose` (the local `POSE_POSED`, from `pw_inc_pose.nss`) answers
the same way, so that "busy" alone does not show that a player is away.

None of this needs a call. `NWNX_Risenholm_RefreshPlayerListEntry(oCreature)` re-sends the entry of
the player driving or owning `oCreature` to every client. `pw_inc_invader.nss` calls it straight
after possessing the Intruder, because NWNX_Rename will not rename a creature a player drives
(Impersonate) until an entry has been sent with them driving it, and `pw_mod_unpossesa.nss` after
every unpossession.

### RefreshBodyParts

`NWNX_Risenholm_RefreshBodyParts(oCreature)` reloads a creature's body parts on every client that
tracks it, without a visible swap, and the plugin calls the same thing itself whenever a
texture-replacing VFX (visualeffects.2da `ProgFX_Duration` pointing at a progfx.2da row of Type 1:
Stoneskin, Greater Stoneskin, Petrify, the jewel and bone skins, ShadowSkin, IceSkin) is removed
from a part-based creature.

The bug it covers is in the client. When such an effect ends, `CNWCAnimBaseParts::RestoreTexture`
re-tints every part with ONE stored set of ten palette colours, the set the last part loaded wrote,
so armour coloured per part (`ITEM_APPR_TYPE_ARMOR_COLOR` indices 6-119, the tailor's per-part
mode) comes back wearing one part's colours everywhere, usually the whole-piece defaults.
Whole-piece colours are the same on every part and survive. Re-sending the appearance does not
help: the client only reloads a part whose variation differs from the one it has, which is also
why a player's own re-equip (parts go naked, then come back) does. So the hook on
`CNWSMessage::WriteGameObjUpdate_UpdateObject` appends two extra appearance blocks to the first
update after the removal, the one already carrying the VFX delete: the chest item gone and every
part as 0, then the chest item back and the real values, which is what a real re-equip sends over
two ticks (the chest-delete branch wipes the client's per-part colours and the chest-add branch
re-reads them from the item; parts alone re-tint only some of them). The client processes a whole
message before it renders, so nothing flickers.

NWNX_Rename's name updates come through the same hook, written with `0xDEADBEEF` for the player's
cached state (`Rename::SendNameUpdate`: the engine writes no appearance block without a non-null
cache, and never reads it for a name). The hook treats that as no cache and leaves a pending refresh
for the next real update. Until 2026-12-12 it wrote the refresh into the name update instead, and
the engine segfaulted reading `0xDEADBEEF` (production 2026-12-12 04:40 UTC, an Intruder's
invasion ending; reproduced on dev with `RefreshBodyParts` then `NWNX_Rename_ClearPCNameOverride`
on one creature in one script).

### FlushObjectUpdates

`NWNX_Risenholm_FlushObjectUpdates(oPlayer)` sends that player's pending game object updates at
once, rather than on the server's next update cycle, by calling
`CServerExoAppInternal::UpdateClientGameObjectsForPlayer` with `bForce` set and no time, the
engine's own "send now" branch.

The server sends each player at most one object update every `game-obj-update-interval` (200 ms by
default), and times the next from when the last went out, not on a fixed beat. So a script's change
reaches the client anything up to 200 ms later, and the wait drifts from one send to the next.
Motion chained from one-second visual-transform lerps, the Dredgers' sea and rocks
(`pw_inc_dredgrock.nss`), shows that drift as a hitch: a leg that waits longer than the one before
lands after the last lerp has finished, and everything stands still until it does. Halving the
interval made the hitches smaller and more frequent, not gone (2026-10-06). The voyage tick calls
this for everyone aboard straight after each leg, so every leg leaves at once. It costs one extra
update message to each of those players per call, and restarts the player's own update cycle from
that moment.

### SetUpdateTrace

`NWNX_Risenholm_SetUpdateTrace(oObject, bOn)` logs, at INFO, an `UPDATETRACE` line for every game
object update the server writes for `oObject`, to any player, until it is turned off or the server
stops. A debug tool, for anything that looks wrong on screen while the server's state is right. Each
line gives the time to the microsecond (objects written into one message share it to the
millisecond), the player and object, the update flags, the bytes the object took and the message's
size against `m_nGameObjectUpdateMessageLimit`, the walk that player's cache held before the write
(path number, walk-to point, animation), and the object's animation, waypoint count, client path
number, and position now. It is a few lines in the `WriteGameObjUpdate_UpdateObject` hook, and
costs one empty-set test per update while nothing is traced.

It found why a `/ride` rider trailed its carrier on the carrier's screen alone (2026-11-26): both
walks went out in one message, to every player, at every click, so the carrier's own client was
walking it ahead of the server. It also showed that a walking creature's update carries only its
walk-to point, not a path: a client walks the creature there itself, and nothing more is sent until
the walk changes.

### GetAnimationReplace

`NWNX_Risenholm_GetAnimationReplace(oObject, sOld)` returns the name `oObject`'s animation `sOld`
is swapped for by `ReplaceObjectAnimation`, or `""` when it has no swap, read from the object's
`m_lAnimationReplaceInfo`. The engine keeps both names in 16 characters
(`CNWSObject::SetAnimationReplace` cuts them), so a longer `sOld` is cut to 16 to match. Nothing in
NWScript reads the list back otherwise. The module's combat styles played by swap
(`pw_inc_styleswap.nss`) use it: after an equip the client drops every swap and takes back only
changed ones, so each style swap is made to itself and retaken a moment later, and the retake must
leave alone any name another system (a sneak's walk, a wind's idle) has swapped in between.

### SetResourceOverride

`NWNX_Risenholm_SetResourceOverride(oPlayer, nResType, sOld, sNew)` has one player's client load
`sNew` wherever it would load `sOld`, for one resource type, or takes the override off with `sNew`
empty. `SetTextureOverride` is the same message (`CNWSMessage::SendServerToPlayerResmanOverride`)
with the type fixed at 2001, which the client spreads over every texture type (TGA, DDS, PLT,
BMP, MTR, TXI, and 2073). The client hands any other type straight to `CExoResMan::AddOverride`
(`CNWCMessage::HandleServerToPlayerResman`, read from nwmain-linux 2026-10-23), so 2002 aliases a
model. Nothing on the server keeps it: send it again to a client that reconnects.

Seen in game 2026-10-23: a creature at phenotype 151, which has no skeleton of its own, drew a
skeleton aliased to `pmh151` for that player; with the alias taken off, a second one spawned
beside it drew plainly while the first kept the model it had loaded. A changed alias reaches what
the client loads next (a new creature, or a body rebuilt by an equip), not what is on screen.

### SetPhenoType

`NWNX_Risenholm_SetPhenoType(oCreature, nPheno)` sets a phenotype anywhere in 0-255. The script
command refuses anything over 99, but that is one `if` in `ExecuteCommandSetPhenoType`: the
phenotype is a byte in the creature's stats and appearance, and the object update writes and the
client reads it in 8 bits, so 255 is the true ceiling (a save holding 300 loads as 44). This writes
the same two bytes the script command does. The client draws a phenotype with no `phenotype.2da`
row from phenotype 0's parts (seen at 151, 2026-10-23), but finds no cloak for it and drops the
cloak; the module's robe slots alias the cloak models for that reason (`pw_inc_robeslot.nss`).

### SetDisplayedHead / GetDisplayedHead

`NWNX_Risenholm_SetDisplayedHead(oCreature, nHead)` draws a creature with head `nHead` without
changing its head. A creature keeps its head twice: in its stats, which `GetCreatureBodyPart`
reads and the save keeps, and in its appearance, which object updates send. This sets only the
appearance's (`CNWSCreature::m_cAppearance.m_nHeadVariation`, 16 bits, as the update carries it),
and `nHead` 0 copies the stats head back. `GetDisplayedHead` reads it. Anything that copies the
stats head over the appearance's, `SetCreatureBodyPart` on the head among them, undoes it.

The module draws a worn helmet as a head this way (`pw_inc_helmslot.nss`): helmet n is head
1000 + n, a copy of the helmet under a head's name, as SWLOR does. Seen in game 2026-10-24: head
1044 went out and the client drew helmet 44 in the head's place.

### SetPerceptionRange / GetPerceptionRange

`NWNX_Risenholm_SetPerceptionRange(oCreature, nRange)` gives a creature already in the world the
perception range its blueprint's `PerceptionRange` field would have given it: a `ranges.2da` row
(8 short, 9 medium, 10 long), or 11 for the row its appearance's `PERCEPTIONDIST` names. Nothing
else changes a creature's range once it exists: no script command, base-game console command, or
other NWNX call touches it. `GetPerceptionRange` reads the field back (12 for a player character).

It writes the five fields the engine does at creation, read from the 8193.37 disassembly:
`CNWSCreatureStats::ReadStatsFromGff` stores the byte in `m_nPerceptionRange` and the row's
`PrimaryRange` and `SecondaryRange` as `m_fSpotCheckDistance` and `m_fListenCheckDistance`;
`CNWSCreature::PostProcess` sets `m_fMaxSpotCheckDistance` and `m_fMaxListenCheckDistance`, which
`GetSpotCheckDistance` and `GetListenCheckDistance` use instead while `m_bCombatState` is set. A
non-player creature takes those from row 10 if its spot distance is at least row 10's, else from
row 13 (`PercepRngMonster`), so a medium creature sees 20m out of combat and 28m in it. A player
character is refused, and keeps the player row.

Perception is checked within the larger of the two distances, measured eye to eye in 3D, so
height eats into it. Measured on the dev server 2026-11-18: a medium archer on the City Gates
wall, 13m up, saw nothing more than 14m out along the ground.

### Factions locked against attacks

`NWNX_Risenholm_SetFactionReputationLocked(nFactionId, bLocked)` locks an NPC faction (the id
`NWNX_Creature_GetFaction` gives) against attacks, and `GetFactionReputationLocked(nFactionId)`
reads it back. An attack, a harmful spell, or a kill aimed at a member of a locked faction, by
anyone the member does not already count an enemy (reputation over 10, personal reputation
included), then changes no reputation at all. Kept until the server stops.

It is a hook on `CServerAIMaster::AdjustTargetAndWitnessReputations`, which is everything the
engine does to reputation when one creature hurts another, called with a row of `repadjust.2da`
(0 Attack from `ResolveAttack` and a harmful spell cast at, 2 Kill from `OnApplyDeath`, 3 Help). Read
from the 8193.37 disassembly: the victim takes a personal dislike to the attacker for 180 s
(`PERSONALREP`, -100); so does every creature within the visible distance that sees both and is of
the victim's faction or likes it at 90 or more (`WITFRIB`, -100); and when the victim's faction is
global (`FactionGlobal` in `repute.fac`), the attacker's standing with that whole faction drops by
`FACTIONREP` (-5), and by `WITFRIA` (-100) more if such a witness saw it. For a player character
that is `CNWSCreature::AdjustReputation` on the player's own array, which nothing decays or resets;
for an NPC attacker it is `CFactionManager::SetNPCFactionReputation`, which
`NWNX_ON_SET_NPC_FACTION_REPUTATION_BEFORE` can veto. A locked victim that does not count its
attacker an enemy skips the function whole. An enemy's attack runs it as stock.

Scripts answering the attack are not covered: the stock `DetermineCombatRound(oAttacker)` fights
whoever it is handed, and the stock answer to the `NW_ATTACK_MY_TARGET` shout is
`AdjustReputation(attacker, listener, -100)` from script. Risenholm guards those in
`pw_inc_factlock.nss`. Seen on the dev server 2026-11-26 with a Merchant attacking a Commoner: locked,
the victim's and a watching Commoner's reputation of the attacker stayed at 50 and neither moved;
unlocked, both fell to 0, the victim fled, and the witness attacked.

### One personal dislike per enemy

`CServerAIMaster::AdjustTargetAndWitnessReputations` (above) runs on every swing, and
`CNWSCreature::AddToPersonalReputationList` appends an entry to the attacker's list for the victim
and for each witness without looking for one already there. Each lasts 180 s, and
`CalculatePersonalReputationAdjustment` walks the list on every enemy check made on that attacker.
On prod (2027-01-01, about 36 players in one fight) the walk was 8 to 11% of the main thread; on
dev, 20 attackers on 40 goblins, one `GetReputation` went from 0.1 to 1.0 us in 44 s.

With `NWNX_RISENHOLM_MERGE_PERSONAL_REPUTATION` on (the default), a new dislike replaces the same
one from before (same creature, amount, and duration), so the list holds one entry for each
creature fought instead of one for each swing. Only when that creature's faction counts the
attacker an enemy with personal feelings left out, and it holds no personal liking for them
(`SetIsTemporaryFriend`, charm): there the extra entries change no answer. Everywhere else they
add up and keep a creature hostile for longer, so they stack as stock.

### Combat state to the party

`CNWSCreature::BroadcastCombatStateToParty` runs for the attacker and the victim of every attack and
for both ends of a harmful spell. It puts the creature in combat and then, unless it is a plot object,
walks its faction's whole member list, asking of each member whether a player is driving it; each one
that is, in the same area and within 30 m, is put in combat and excited (`SetExcitedState`, which starts
its battle music). A party's list is short, but an NPC faction's is every creature of that faction in
the module (626 Hostiles on an idle dev server), walked on every swing at or by a monster: 3.4% of the
main thread on prod with about 36 players in one fight (2027-01-01).

With `NWNX_RISENHOLM_FAST_COMBAT_STATE_BROADCAST` on (the default) the hook looks through the players
instead and keeps those whose creature is of the same faction and on its member list, which are the
creatures the walk finds: a creature's faction and the list change together (`CNWSFaction::AddMember`).
`NWNX_RISENHOLM_FAST_COMBAT_STATE_BROADCAST_VERIFY` makes the walk as well and logs any difference.

### Per-player overrides

`NWNX_Risenholm_ApplyLoopingVisualEffectToObject`, `_SetObjectUiDiscoveryMaskOverride`,
`_SetObjectMouseCursorOverride`, and `_SetObjectHiliteColorOverride` do what the NWNX_Player functions
of the same names do, with the same arguments: one player is shown a looping visual effect (a toggle; a
negative id clears them all), a discovery mask, a mouse cursor, or a highlight colour on an object,
and a negative value takes it off. `NWNX_Risenholm_GetPlayerOverridesSupported` returns 1.

NWNX_Player's four each hook `CNWSMessage::ComputeGameObjectUpdateForObject`, which runs for every
player and every object in every update, build a text key from the player's id, and search the
object's storage for it, and `POS::Get` copies the map it searches. That was 2.6% of the main thread
in a crowd on prod and about a fifth of the client update path when quiet (2027-01-01). These share
one hook, which first asks a table of object ids whether the object holds any override. The values
are kept in the object's storage as NWNX_Player's are, so they are dropped with the object and carried
through a relog's TURD in the same way. NWNX_Player installs each of its hooks on the first call of
its function, so a module that calls only these never has them.

### Delayed calls, timed

`DelayCommand`, `AssignCommand`, and `ActionDoCommand` each set a piece of a script aside to run later,
and the engine runs all of them through `CVirtualMachine::RunScriptSituation`. NWNX_Profiler times
scripts, which go through `RunScript`, and none of these, so their time shows only as the self time of
the engine zone they ran in. On prod with about 36 players in one fight they were some 12% of the main
thread, and nothing said whose (2027-01-01).

With `NWNX_RISENHOLM_TIME_DELAYED_CALLS` on (the default) each one is timed, under the script's name and
the offset in it where the delayed code starts. Every ten seconds the figures are dropped, and logged
first if the server ran under `NWNX_RISENHOLM_DELAYED_CALLS_BELOW_TICKS` ticks a second in them or one
call took `NWNX_RISENHOLM_DELAYED_CALLS_SLOW_MS`:

```
DELAYED: 10 s at 14 ticks a second, 5812 delayed calls from 41 places took 1204 ms (920 ms their own): pw_mod_damage+6931 x1520 310.2 ms (300.1 own, slowest 4.1); ...
```

The eight places that took the longest are listed: how many calls, their time, how much of it was their
own (the rest went on scripts they ran, which the profiler has under those scripts' names), and the
slowest one. `python scripts/ncs_where.py pw_mod_damage+6931`, in the module's repository, names the
function at an offset.

### ExtendEffectsByTag

`NWNX_Risenholm_ExtendEffectsByTag(oObject, sTag, fDuration)` gives every temporary effect on `oObject`
tagged `sTag`, and any effect linked to one, `fDuration` seconds from now, where it is. Nothing is
removed or applied, so no effect event fires and nothing is sent to anyone. It returns how many effects
that was; with a duration of 0 or less it only counts them.

It is for an aura's bonus, which lasts a little longer than the aura's pulse so that an ally out of
reach loses it unaided. Each pulse used to take the bonus off and put the same one on again.

### GetHasEffectByCreatorAndSpellId

`NWNX_Risenholm_GetHasEffectByCreatorAndSpellId(oObject, oCreator, nSpellId)` is TRUE if `oObject` has an
effect made by `oCreator` with that spell id, among the effects a script's `GetFirstEffect` and
`GetNextEffect` would show it (exposed, and temporary or permanent). The module's loop over them was
most of what a Contagion cost with a crowd of carriers together.

`NWNX_Risenholm_GetEffectCallsSupported` returns 1 in a build that has this and `ExtendEffectsByTag`; a
later build with more such calls returns a higher number.

### SetObjectUpdateMessageLimit

`NWNX_Risenholm_SetObjectUpdateMessageLimit(nLimit)` sets the most bytes of game object updates the
server writes into one message to a player (`settings.tml`'s `server.tweaks.message-limit`,
`m_nGameObjectUpdateMessageLimit`, 400 by default) and returns the previous value. Once a message
reaches the limit, `CNWSMessage::ComputeGameObjectUpdateForCategory` stops, and everything else
that changed waits for that player's next update, a cycle later. 400 bytes does not hold one leg of
the Dredgers' sea, where every rock and sheet rewrites its transform each second, so parts of each
leg arrived a cycle late even when flushed: rocks and sea hitched every few seconds, and once a
handover's hide of the old sheet landed without its show of the new one, leaving the seabed bare
for a frame (2026-10-06). The limit caps one message only, so raising it sends nothing more in
total. `pw_mod_load.nss` sets it at module load, as it does the damage bonus limit; the loading
limit is left alone.

## Set2DACacheSize

`NWNX_Risenholm_Set2DACacheSize(nUser, nEngine)` sets how many 2DAs the server keeps parsed and
returns the previous limit for scripts. `CTwoDimArrays` keeps two most-recently-used lists: one
for `Get2DAString` (`m_nUser2daCacheSize`, 10) and one for the engine's own lookups
(`m_n2daCacheSize`, 11: item property builders, level-up, spell levels, item visual effects).
A 2DA dropped from its list is parsed from its file again the next time it is asked for. On dev
(2026-11-22) a script's eleventh distinct 2DA dropped the first: `visualeffects.2da` (33,502
rows) then took 30 to 48 ms to read where it had taken 1 to 6 microseconds, `progfx.2da` 30 ms,
and `spells.2da` 17 to 30 ms. GEARMOD reads the first two for every piece it draws.

`settings.tml`'s `server.tweaks.2da-user-cache-size` and `2da-engine-cache-size` do not help.
The constructor sets 10 and 11, and the settings' callbacks store only the low byte of the value
(`mov %dl`) and run only when a value changes, so dev, with both at 1000, still dropped at ten.
Both limits are one byte, so 1 to 255; 0 or less leaves one as it is. A smaller limit takes
effect a 2DA at a time, since `Update2DACache` drops one tail per insert. `pw_mod_load.nss` sets
both to 255 at module load.

### UseItemInstant

`NWNX_Risenholm_UseItemInstant(oCreature, oItem, oTarget)` uses a single-use Cast Spell property
at once, with no action, animation, or conjure time: the item counterpart of
`NWNX_Creature_AddCastSpellActions`' `bInstant`, which `AddItemCastSpellActions` has no equivalent
of. It performs the completion half of `CNWSCreature::AIActionItemCastSpell` (8193.37, 0x499f60)
directly: the same creature fields, then `SpellCastAndImpact` with the item id, so
`NWNX_ON_CAST_SPELL` sees `ITEM_OBJECT_ID` and the spell script sees `GetSpellCastItem` and the
item's `iprp_spells` `CasterLvl`. Consumption follows afterwards, as the engine's does: one off the
stack, or for the last one the property spent and the item destroyed 500ms after the projectile time
(kept if plot). A free use that refunds from inside the cast event therefore nets out.

Refuses while a spell or item cast is at the head of the action queue, since both keep their state
in the fields this writes. The impact is queued and reads the item caster level off the creature
when it lands, so several uses need spacing a tick apart -- the module's QuickUse Autocast
(`pw_inc_quickuse.nss`) chains them 0.1s apart.

### Disconnect crash guard

Not an export: a hook on `CServerExoAppInternal::RemovePCFromWorld`. The engine (8193.37) looks up
the master of the creature a leaving player is driving and uses the result without a null check
whenever any other client is on the character-select screen, so a player who disconnects while
possessing a creature whose master no longer exists takes the whole server down (production,
2026-09-22). The hook clears such a dangling `m_oidMaster` first, which is the fallback the engine
itself takes a few instructions later, and logs a warning naming the player and the creature.

### Character save guard

Not an export: a hook on `CNWSPlayer::SaveServerCharacter`. The engine (8193.37) saves whichever
creature the client is driving, swapping in the master only for a possessed familiar or a DM
possession, and never checks that the result is a player character. A player left driving a
creature that has stopped being their familiar therefore gets that NPC written over their `.bic`
(production, 2026-09-23: a dead Intruder replaced tyrese's character, and its missing
`LvlStatList` then crashed the server on every later save of it). The hook resolves the save target
the same way and refuses, with a warning naming the player and the creature, to write anything
that is not a player character. The player keeps their last good file.

### Hostile action clearing guard

Not an export: a hook on `CNWSCreature::ClearHostileActionsVersus`, which the engine runs when a
creature stops perceiving another, to drop its attacks and casts aimed at it. The engine (8193.37)
restarts its walk of the action groups at group 1 after every removal, and its removal frees only
what `ClearAction` agrees to clear. A cast that has been released (its conjure time run) cannot be
cleared, so one with any group ahead of it, such as a cast added to the front of the queue, was
found again forever and froze the server until the ThreadWatchdog killed it (production, every few
days from September; caught with perf on 2026-11-15). The hook hides each such action from the
walk for the call, by its action id, and puts it back afterwards; the cast carries on as it would
have. Each one is logged as a warning with the creature, its target, and its action queue. On
unless `NWNX_RISENHOLM_SAFE_CLEAR_HOSTILE=n`.

### A cast stops when its target hides

Not an export: hooks on `CNWSCreature::AIActionCastSpell` and `ClearAction`, and a step at the
start of the hostile action clearing guard above. The engine drops a cast at a creature that turns
invisible to its caster, or that the caster fails to spot as it hides in plain sight, but only while
the conjure runs. From the end of the conjure until the spell is let go, 500 ms later, the cast
cannot be cleared, and the spell still lands on a target that has vanished. A Shadow Step goes off
500 ms after it is pressed, so one pressed in answer to a spell's telegraph often fell in that gap.

With this, a cast at another creature stops at any point before the spell is let go if the caster
saw the target during the cast and now does not, because the target is in stealth mode, is
invisible to the caster, or the caster is blind. It stops as the engine's own line of sight failure
stops one, with the same feedback message (21). The slot is kept if the conjure had not run, and
spent if it had. A target that only walked out of perception range, or behind a wall, is left
alone, as are casts begun at a creature the caster could not see, instant casts, and item casts.

A hostile spell (spells.2da `HostileSetting`) at a creature whose `CAST_DECOY` local object is a
living creature in the caster's area goes to that decoy instead of stopping, in the conjure as
well. The plugin then runs `pw_cast_decoy` on the caster at the top of the next frame, with
`CAST_DECOY_FROM` and `CAST_DECOY_TARGET` set, so the module can move what it had tied to the old
target. Each stop and each move to a decoy is logged (`Cast lost sight:`).

Measured on dev (2026-11-26, a cheat Magic Missile with a 1,500 ms conjure at a commoner): made
invisible or hidden 0.6 s in, the cast was dropped before and after; 1.7 s in, the missiles landed
before and the cast stops now; 2.3 s in, after the release, they land as before. With a decoy, a
Magic Missile or a Fireball hidden from at 0.6 s or 1.7 s went to the decoy, and a Cure stopped.
A target moved 20 m away, out of perception range, was hit as before. On unless
`NWNX_RISENHOLM_CAST_LOSES_SIGHT=n`.

### Cast data

`NWNX_Risenholm_AddCastSpellActions` queues a cast as `NWNX_Creature_AddCastSpellActions` does,
with one more argument: a string (JSON by convention) that goes with that cast and no other.
`NWNX_Risenholm_GetCastData` reads it back wherever the cast is being dealt with: its
`NWNX_ON_INPUT_CAST_SPELL` event, the events run while it casts (`NWNX_ON_DECREMENT_SPELL_COUNT`,
`NWNX_ON_CAST_SPELL`), and the spell's own script, with anything that runs through `ExecuteScript`.
`NWNX_Risenholm_SetCastData` replaces it from any of those, for the stages after. From a cast's
input event that is the data it is queued with, so a player's own cast can be given some.

Nothing the engine keeps is a cast's own in all of those places. The spell's script runs on an
`AIMasterEvent::SpellImpact` posted for after the projectile's flight, and the engine puts back
the cast's spell, target, position, item, and feat on the caster for it, but not its metamagic,
class, or domain level: `GetMetaMagicFeat` and `GetLastSpellCastClass` read whatever the caster's
latest cast left (`CNWSCreature::EventHandler`, 8193.37 @ 0x4807a3). Seen on dev 2026-12-07: five
ground-targeted Acid Splashes 0.2 s apart, queued with metamagic 1, 2, 4, 0, and 0, all read 0 in
their scripts, while each read its own cast data.

The data follows the cast through four stages, each a hook: `AddCastSpellActions` (it wraps
NWNX_Events' input hook, so the input event sees the cast's data), `AIActionCastSpell` (every
frame of the action, its node's data current; a result other than 1, or `ClearAction`, ends it),
the outermost `SpellCastAndImpact` made inside the caster's own cast action, of its spell, with no
item (whose `SpellImpact` event `AddEventDeltaTime` files by the script data it carries), and
`CNWSCreature::EventHandler` for that event, which runs the script inline. Each stage pushes the
cast onto a stack and pops it after, so a script that queues another cast, or an event run
inside another's, reads its own. Every other `SpellCastAndImpact` (an item's, or one brought
about inside a cast's events) pushes an empty frame, so its cast events read `""`.
`NWNX_Creature_DoItemCastSpell` (Doublecast's) goes through none of these hooks: it posts an
`ItemOnHitSpellImpact`, whose script runs later outside any cast and reads `""`.

A cast queued inside another cast's input event, by the same creature and with no data of its
own, takes that cast's: it is a script putting another cast in its place, as a Polarized
re-queue does. Casts by placeables and doors, item casts, and the scripts of an area of effect
the spell leaves read `""`.

`NWNX_RISENHOLM_CAST_DATA=n` leaves every hook to the engine. `AddCastSpellActions` still queues
the cast, without its data, and `GetCastData` reads `""`.

### Stuck client guard

Not an export: a hook on `CNetLayer::UpdateStatusLoop`, after the engine's own netlayer upkeep. The
engine (8193.37) keeps every window's frames in one store of 16,384 frames, lets a client have any
number waiting to go to it, and times a client out only for sending nothing for 60 s, which any
frame it sends resets, acknowledged or not. A client that stopped acknowledging but kept sending
therefore had its frames pile up until the store was full, and from then on the server dropped
every frame any player sent: all input stopped, players timed out, and rejoins never got past
"Joined as Player", with nothing in either log (production, 2026-11-21: one client held 16,128
frames after two hours; read from the live process). Once a second, a client is disconnected,
exactly as the engine's timeout does it (`DisconnectPlayer` with strref 5838, so the player leaves
as from a timeout), when:

- frames are in flight to it and it has acknowledged none for `NWNX_RISENHOLM_NET_GUARD_STALL`
  seconds (default 120);
- it has `NWNX_RISENHOLM_NET_GUARD_QUEUE` frames or more waiting to go (default 4096);
- or, failing both, the store is `NWNX_RISENHOLM_NET_GUARD_STORE` percent full (default 75): the
  client with the most frames waiting, if that is 256 or more.

Each disconnect is a warning naming the player and why, and so is the store passing each quarter
of its size. For scale, production with 8 players over 5 minutes peaked at 77 frames waiting for
one client, a 2.8 s wait for an acknowledgement, and 458 frames in the store, and a client entering
the game on dev had 134 frames waiting, so keep the queue limit far above that. All three rules were
tested on dev through a UDP relay that holds the server's frames back while passing the client's,
and replays the client's last frame once it goes quiet, which also keeps the engine's timeout from
ever firing, as on production. On unless `NWNX_RISENHOLM_NET_GUARD=n`.

### Messages to nobody

Not an export: a hook on `CNetLayerInternal::SendMessageToPlayer`, found by its exported symbol. The
engine (8193.37) queues a message for `PLAYERID_INVALIDID` in every empty player slot, where it holds
frames of the shared store (see Stuck client guard) until somebody connects into that slot. Its
audio stream commands (`StartAudioStream`, `SetAudioStreamVolume`, and the rest) send such messages
when given an object no player is driving, which includes a player's own character while they drive
another creature, as `GetFirstPC` still returns it. On production on 2026-12-24 they held 12,284 of
the 16,384 frames, and the store was 90% full. These messages are now dropped, with one warning for
each script that sends them. On dev, one 30 s rain fade over a character whose player was driving
another creature took 1,016 frames without this and none with it. On unless
`NWNX_RISENHOLM_DROP_UNADDRESSED=n`.

### Send window doubling

Not an export: replaces `CNetLayerWindow::DoubleOutgoingBufferSize`. After three resend timeouts in a
row the engine halves a player's send window, and after 100 clean acknowledgements it doubles it
again, but without moving the frames in flight to their new places. Those frames are then never
released, and old frame ids, which may by now belong to another player's frames, are released in
their stead. That fills the shared store, can freeze the player's connection for good, and can send
one player another's frame. The frames in flight are now moved. The comment in `Risenholm.cpp` has
the detail and the tests. On unless `NWNX_RISENHOLM_NET_WINDOW_FIX=n`.

### UDP receive buffer

Not an export: done from the same `CNetLayer::UpdateStatusLoop` hook as the stuck client guard,
once the server's UDP socket exists, and again if it is ever made anew. The engine (8193.37) never
sizes that socket's receive buffer, so it gets the kernel's `net.core.rmem_default`, 212,992 bytes.
Every client's frames wait there for the main loop's next netlayer pass, so a long frame lets it
fill and the kernel drops what arrives after. With 70 players in one area, production dropped 550
datagrams in the 14 minutes after a restart, in bursts of 50 to 75 (2026-11-22; the `drops` column
of `/proc/<pid>/net/udp`). Each one is a player's input or acknowledgement, and the netlayer gets
it back only when the other side asks for it again or its 3.5 s resend timer runs out; three such
timeouts in a row also halve that player's window. The socket is given
`NWNX_RISENHOLM_UDP_RECEIVE_BUFFER` bytes (default 2097152, at most 256 MiB; 0 leaves the kernel's
default). The kernel caps it at `net.core.rmem_max`, which is 4 MiB inside production's container,
and reports back twice what it kept. The result is logged at startup; a warning means
`rmem_max` capped it. A bigger buffer is no cure by itself: the engine takes in only so many
datagrams a pass (see UDP drain), and under a steady overload any size fills, so a large one only
makes input wait longer before the same drops. With the drain emptying it each pass, it has only
to hold what arrives during one long frame.

### UDP drain

Not an export: a hook on `CExoNetInternal::StartIncomingMessageProcessing`, found by its exported
symbol. The engine (8193.37) takes in at most 16 datagrams per main-loop pass: its receive thread
reads into a pool of 16 buffers and waits for the main thread's netlayer pass to give them back,
and that pass takes at most 16 (`PumpUdpMessageQueue`, one bulk dequeue). Anything more waits in
the kernel's socket buffer and is dropped when that is full, so intake is 16 times the tick rate.
Production, 2026-11-22, with 70 players fighting at about 70 passes a second: 900-1,500
datagrams a second arrived, 100-430 a second were dropped, the receive thread was waiting for a
buffer in every sample, and the engine's own store had never held more than 16 frames. Every
dropped datagram is a player's input or acknowledgement (see UDP receive buffer).

Before the engine's own pass starts, the hook runs the pump again for as long as the socket has
datagrams waiting and the pass's budget lasts (`NWNX_RISENHOLM_UDP_DRAIN_BUDGET` microseconds,
default 2000, 100 to 20000), each time once the receive thread has refilled the pool. What it takes
in is stored as usual and read by the same pass, so nothing runs at a new point in the frame. A
summary is logged each minute the drain took anything in: frames stored (junk the engine discards
is pumped but not counted), extra pumps, passes, the most in one pass, and how often the budget ran
out with datagrams still waiting. On unless `NWNX_RISENHOLM_UDP_DRAIN=n`.

### The module's tag table, as a hash map

Not an export: hooks on `CNWSModule::AddObjectToLookupTable`, `RemoveObjectFromLookupTable`,
`FindObjectByTagOrdinal`, and `FindObjectByTagTypeOrdinal`, which replace them. The engine (8193.37)
keeps every tagged object in one array of 72-byte entries sorted by tag, and inserts and deletes
in place, so every object created or destroyed moves every entry after its place along: up to the
whole table, which held 74,000 entries on the dev module. Measured on dev, 2026-12-02: a waypoint
whose tag sorts first took 195 us to create and one whose tag sorts last 19 us. Copying an area
spent about 40% of its time in that move (gdb stack samples), and copying a Scar's areas as a party
enters was production's most frequent script hitch, 100-310 ms.

The hooks keep each tag's objects in a hash map instead, and the engine's array stays empty. They
keep what the engine did, read from its disassembly: a tag is cut to 64 characters and compared as
a C string; a new object goes in front of those already holding its tag, so `GetObjectByTag(sTag,
0)` is the newest; an empty tag finds nothing through `GetObjectByTag` but is still looked up by
type (`GetWaypointByTag("")`); and a removal takes the first of the tag's entries for that object.
Nothing else in the engine reads the array. On dev afterwards, either end of the order cost 17-24
us, and the same Scar copies took a third of the time (the Docks Scar's three areas 371 to 118 ms,
the Light Scar 100 to 50 ms).

`NWNX_RISENHOLM_FAST_TAG_LOOKUP=n` leaves the engine's table as it was. For testing,
`NWNX_RISENHOLM_FAST_TAG_LOOKUP_VERIFY=y` keeps both: every answer is the engine's, the map's is
compared with it, the whole table is compared every 20,000 changes, and any difference is logged as
`TAGLOOKUP`. That pays the engine's cost and more, so it is not for a live server. Run on dev
through module load, 18,000 objects made, retagged, and destroyed, and eight Scar area copies, it
logged no difference. On unless `NWNX_RISENHOLM_FAST_TAG_LOOKUP=n`.

### The AI event queue, without the walk

Not an export: hooks on `CServerAIMaster::AddEventAbsoluteTime`, which they replace, and on
`GetPendingEvent` and `ClearEventQueue`. The engine (8193.37) keeps every pending event in one
linked list sorted by world time: each `SignalEvent`, `AssignCommand`, and `DelayCommand`, an
OnConversation for every creature that hears a shout, what a destroyed creature sends each
creature that perceived it, and the rest. An event due now is put in front of the first event
later than it by walking from the head, so it walks past every event already queued for that
moment. A frame that queues thousands at once is quadratic. Caught in gdb on dev, 2026-12-07: 60
of 200 creatures hit by one spell, each shouting to the rest, froze the server for 3.7 s, and
destroying 200 creatures that had seen each other froze it for 12.6 s, nearly all of it in that
walk. On production a Temple Defense horde froze everyone for 1 to 5 s at a time.

The hook puts every event exactly where the engine would. When the last event it placed is still
queued and due at the same moment, and the next is later, the new one goes straight after it:
every event of a burst but the first. Otherwise it walks from both ends at once, which in a
sorted list finds the same place in the fewer steps. Events leave the queue only from its head,
through `GetPendingEvent` and `ClearEventQueue` (every engine call site that removes from a
linked list was checked), and the last event is forgotten before either takes it off, so its node
is never read once freed. On dev afterwards the same burst took 1.8 s (150 ms with the module's
own shout fix), and the same 200 destroyed no longer showed.

A summary is logged each minute in which the hook placed 10,000 events straight after the last or
walked 1,000 steps for one: events placed, how many went straight after the last, the longest walk,
and the longest the queue grew. `NWNX_RISENHOLM_FAST_EVENT_QUEUE=n` leaves the engine's walk as it
was. For testing, `NWNX_RISENHOLM_FAST_EVENT_QUEUE_VERIFY=y` places every event where the engine's
walk puts it and checks the hook's place against it, logging any difference as `EVENTQUEUE`. That
pays the engine's cost, so it is not for a live server. Run on dev through module load, two shout
bursts of 60 in 200, and two destroys of 200, it checked about 266,000 events and logged no
difference. On unless `NWNX_RISENHOLM_FAST_EVENT_QUEUE=n`.

### Unpossess refusal guard

Not an export: a hook on `CNWSCreature::UnpossessFamiliar`. The engine (8193.37) refuses to
unpossess, changing nothing, when the possessor or its familiar has no area, e.g. while the
possessed creature is mid-jump and its client loads the destination. `NWNX_Player`'s own hook on the
same function cuts the familiar link afterwards regardless, which left a player driving a creature
that was no longer their familiar and could never be unpossessed (production, 2026-09-27). The hook
applies the engine's own test first and, when it would refuse, returns before the engine and
`NWNX_Player` run, keeping the link so a later unpossess can succeed. It is here rather than in
`Plugins/Player` so that an upstream merge cannot lose it.

### Json exception guard

Not an export: a hook on `CNWSVirtualMachineCommands::ExecuteCommand`, through which the VM runs
every engine command. `JsonString` converts a script string from the game's codepage to UTF-8, but
`JsonObjectSet` takes its key as raw bytes, and `JsonDump` and `SqlBindJson` serialise strictly. A
key holding a colour code or an accented letter throws ("invalid UTF-8 byte at index N"), nothing in
the engine catches it, and the server aborts: production on 2026-12-11 (a Spice Rack save, from
`JsonDump`), dev on 2026-12-02 (from `SqlBindJson`). With the hook, an exception whose message
starts `[json.exception.` is logged as an error naming the script, OBJECT_SELF, and the command,
and that script ends with a VM error (`INVALID COMMAND`); the server, and any script that ran it
through `ExecuteScript` or `ExecuteScriptChunk`, carries on. Any other exception is thrown on as
before. Tested on dev 2026-12-11 with `JsonDump`, `SqlBindJson`, and a chunk. On unless
`NWNX_RISENHOLM_SAFE_JSON_COMMANDS=n`.

### Lost memory

Not exports: hooks that free what the engine and NWNX_Optimizations allocate and then lose track of.
Production ran out of memory every few days, and on 2026-12-22 a walk of its heap found 241 MB after
19 hours that nothing pointed to. Over half was NWNX_Effect's (see PackEffect); these are the rest.
Each changes nothing but the memory, and each is on unless its switch is `n`.

| Switch (`NWNX_RISENHOLM_...`) | What was lost |
|---|---|
| `FREE_REMOVED_ITEMPROPERTIES` | The engine's `RemoveItemProperty` never frees the copy of the property it is given. One a call, mostly weapon oils being refreshed. The command is replaced, not wrapped. |
| `FREE_DRIVE_PATHS` | Keyboard movement (`AIActionDrive`) gives the creature a new one-point path every step and drops the last. |
| `FREE_PARKED_SEARCHES` | A path search that runs out of time parks its lists in `CPathfindInformation` to carry on later. One given up after it had partly carried on lost the lists above the level it had reached. |
| `FREE_UPDATE_RECORDS` | `NWNX_OPTIMIZATIONS_LUO_LOOKUP` keeps each player's `CLastUpdateObject`s in its own table and does not free them when the player leaves, about 52 a logout. Logged as `Freed N last-update records`. |

Tested on dev 2026-12-22 against the same build with each fix bypassed. The last was tested with a
stand-in player made inside the server, not a real client.

### TURD crossover guard

Not an export: a hook on `CNWSPlayer::DropTURD`. The engine (8193.37) makes a TURD for a leaving
player only when the creature has an area, or a desired area that still exists, and a fresh login
has neither until the client asks for the module, which is after OnClientEnter. So a player booted
in OnClientEnter (a ban, say), or who drops in that window, leaves no TURD. NWNXLib's own
`POS.cpp` hook on the same function copies the leaver's NWNX_Object variables onto the head of the
TURD list regardless, which is then the TURD of whoever left last, and `EatTURD` hands them to that
character at their next login (production, 2026-09-28: a banned player's retries landed her
variables on two other characters, and the module's PC_UUID check locked one of them out until a
restart). The hook applies the engine's own test first and, when no TURD will be made, hides the
list head from the POS hook for the duration of the call, logging a warning naming the player. It
is here rather than in `NWNXLib/POS.cpp` so that an upstream merge cannot lose it.

### Read-only inventories of other creatures

Not a switch: hooks on `CNWSMessage::HandlePlayerToServerInventoryMessage`, `...InputMessage`,
`...GroupInputMessage`, and `...StoreMessage`. A player's other-inventory panel (the one
`NWNX_Player_OpenInventory` opens on another creature, and the one a henchman's pack shows in) is
trusted by the engine for any owner: it will equip onto the owner, move the owner's items into any
repository including the player's own, split and merge their stacks, and sell them to a store for
the player's gold, with no DM check and no check that the owner is the player's associate. The
client can also point the panel at any object id itself (GuiInventory minor 1 is unchecked).

While a non-DM's panel shows anyone other than their own body, the creature they drive, or an
associate of either, a message on those handlers that names the owner or one of the owner's items
(bags included) is consumed before the engine reads it, and for inventory messages the matching
cancel is sent so the item drops back. Input and group input only refuse the owner's items, never
the owner, so attacking, casting on, or healing them still works, and using a container (opening a
bag in the panel) is let through. Store messages are refused outright while such a panel is open.
Viewing is unaffected. The module relies on this for `/search`.

An earlier version faked the panel closed for the length of each handler instead. It did not work:
with the owner blanked, `Unequip` queues the move on the searcher's own creature with the target's
item, and nothing on that path checks whose the item is (found in game, 2026-09-23).

`NWNX_Risenholm_GetOtherInventoryOwner(oPlayer)` returns whose inventory that panel is showing, or
`OBJECT_INVALID` when it is closed.

### Items concealed from one viewer

A hook on `CNWSMessage::WriteRepositoryUpdate`, plus three exports. The module's `/hideitem` lets a
character hide items from a `/search`, and a searcher who loses the roll-off for one must not be
sent it. Everything in the other-inventory panel -- the backpack (update list 1) and any bag
opened inside it (list 0) -- reaches the client through that function, which walks the
repository's item list and diffs it against what that viewer's panel was last sent. For the length
of one call for a viewer with registrations, the concealed items' list nodes are unlinked, so the
diff never adds them (and deletes any an earlier update sent), then relinked in reverse order: the
same nodes, with their own links untouched, so the list comes back exactly as it was.

Only lists 0 and 1, and only a repository belonging to the registered owner or to a bag that owner
carries. Barter (list 2) is never filtered, so nothing can be slipped into a trade unseen.

| Export | |
| --- | --- |
| `NWNX_Risenholm_ConcealItemFromViewer(oViewer, oOwner, oItem)` | Hide `oItem` from `oViewer`'s view of `oOwner`. A different owner replaces the previous registration. |
| `NWNX_Risenholm_ClearConcealedItems(oViewer)` | Drop everything registered for `oViewer`. |
| `NWNX_Risenholm_GetIsItemConcealedFrom(oViewer, oItem)` | Whether that registration exists. The module probes one before opening a search, so a build without concealment refuses the search rather than showing hidden items. |

### An animation played for one player alone

Hooks on `CNWSMessage::ComputeUpdateRequired`, `WriteGameObjUpdate_UpdateObject`,
`StoreValuesInLastUpdateObject`, and `UpdateLastUpdateObject`, plus two exports. A pickpocket's steal
plays for the thief, for the victim only if they notice it, and for a bystander only if they do,
while the thief's body plays nothing. An object update carries a creature's animation as state: the
first diffs the object's `m_nAnimation` and `m_fAnimSpeed` against that player's `CLastUpdateObject`,
the second writes them, and the last two record them there. For a player with an override on a
creature, all four run with the creature's animation and speed swapped for the override's, put back
the moment each returns (the Rename plugin swaps a name around the same write), so it is sent and
recorded for that player alone. The recorders matter as much as the diff: with them left out, the
LUO took the real animation while the client had been sent the override, the two disagreed ever
after, and each later update replayed the first frames of an animation. Only the diff decides that
an override has run out, so all four agree within one update. A player who first sees the creature
during one is sent its real animation, as a new LUO is built without these calls.

| Export | |
| --- | --- |
| `NWNX_Risenholm_PlayAnimationForPlayer(oPlayer, oCreature, nAnimation, fSpeed, fDuration)` | Show `oPlayer` `oCreature` playing `nAnimation` (an `ANIMATION_*` constant; the wrapper translates it to the engine's number) at `fSpeed` for `fDuration` seconds. A second call for the pair replaces the first; a duration of 0 or less takes it off at once. |
| `NWNX_Risenholm_GetIsPlayingAnimationForPlayer(oPlayer, oCreature)` | Whether one is showing: FALSE on a build without them. |

### A visual effect hidden from one player

A hook on `CNWSMessage::ComputeGameObjectUpdateForObject`, plus one export. A pickpocket who has just
robbed someone must not see that victim's worn Coin Purse for a while, while everyone else does. A
creature's duration visual effects are one list (`m_lstLoopingVisualEffects`), sent alike to every
client. `NWNX_Player_ApplyLoopingVisualEffectToObject` adds rows to an object for the length of one
player's update of it; this takes rows OUT for the same length, so for that player alone the diff
finds them gone, sends a delete, and records them as gone in their `CLastUpdateObject`. The entries
are moved out and back with their transforms, at the indices they had. A hide runs out by itself,
checked as each update is computed, and the row is sent again in that player's next update. Keyed by
object ids, so it holds through a relog on either side; a restart forgets it.

| Export | |
| --- | --- |
| `NWNX_Risenholm_HideVisualEffectFromPlayer(oPlayer, oObject, nVisualEffect, fDuration)` | Hide `visualeffects.2da` row `nVisualEffect` on `oObject` from `oPlayer` for `fDuration` seconds. A second call for the row replaces the first; 0 or less shows it again at once. Returns TRUE, and FALSE on a build without it, so the module can tell. |

### Visual effects drawn with other rows

In the same hook. The client hangs a light (progfx type 4) on a creature's root and gives it no
transform, so on a left-handed character's mirrored body it shone up from under the floor. The module
has copies of the light rows for such a body; this sends those in place of the stock ones, for every
player, by changing the rows on the object for the length of each update and then putting them back.
The effects keep their own rows, so the engine and scripts find and remove them as ever, and turning
it on or off sends the delete and the add by itself. Keyed by object id: it holds through a relog,
and a restart forgets it.

| Export | |
| --- | --- |
| `NWNX_Risenholm_ShiftVisualEffects(oObject, nFirst, nLast, nShift)` | Draw `visualeffects.2da` rows `nFirst` to `nLast` on `oObject` as the rows `nShift` further on. One range an object; an `nShift` of 0 stops it. Returns TRUE, and FALSE on a build without it. |

### A creature facing another way for one player alone

A hook on `CNWSMessage::ComputeGameObjectUpdateForObject`, plus one export. A pickpocket must not turn
to face their victim where everyone could see it, but a steal played facing anywhere else looks wrong;
so the thief is shown facing the victim only to those shown the steal. A creature's facing goes out
as `m_vOrientation`, sent to a player when it has moved off what their `CLastUpdateObject` holds, for
their own character as for anyone's. It is swapped for the player's override for the length of that
player's update of the object, so the diff, the write, and the record all see it. An override runs out
by itself, checked as each update is computed, and the real facing goes out in the next update.

| Export | |
| --- | --- |
| `NWNX_Risenholm_SetFacingForPlayer(oPlayer, oObject, fFacing, fDuration)` | Show `oObject` to `oPlayer` facing `fFacing` (degrees, as `SetFacing`) for `fDuration` seconds. A second call replaces the first; 0 or less shows its real facing again at once. Returns TRUE, and FALSE on a build without it. |

### An object usable, or not, for one player alone

Hooks on `CNWSMessage::ComputeGameObjectUpdateForObject` and
`CNWSMessage::SendServerToPlayerObjectUpdate_Useable`, plus one export. It replaces
`NWNX_Player_SetPlaceableUsable`, which sends the client one message and keeps nothing: a player who
walks far enough from the placeable is told to delete it, and is sent it again on their return with its
real flag, so a treasure container they had looted lit up and took clicks again. Here the flag
(`CNWSObject::m_bUseable`) is swapped for the length of that player's update of the object, as for the
facing above, so the first sight, the diff, the write, and the record all see the player's own value.
`SetUseableFlag` tells every player in the area the new value directly, so the second hook records what
an overridden player was told, and their next update puts them right. Kept until cleared, keyed by
object ids, so it holds through a relog; a restart forgets it.

| Export | |
| --- | --- |
| `NWNX_Risenholm_SetUsableForPlayer(oPlayer, oObject, nUsable)` | Make `oObject` usable (TRUE) or not (FALSE) for `oPlayer` alone, whatever its own flag; -1 clears it. An object that is not usable neither highlights nor takes clicks. Returns TRUE, and FALSE on a build without it. |

### "[Hidden]" under a hidden item's name, for its holder only

Hooks on `CNWSMessage::AddActiveItemPropertiesToMessage` (every item as a panel lists it),
`SendServerToPlayerUpdateItemName` (SetName and `NWNX_Player_UpdateItemName`), and
`SendServerToPlayerExamineGui_ItemData`, the three places an item's name reaches a client. When the
viewer is the character carrying the item (bags included), the item's `SEARCH_HIDDEN_BY` local holds
that character's UUID, and it is not equipped, the name is sent with a second line reading
`[Hidden]`, the same shape as a Powered item's tooltip. The item's own name (`CNWSItem::m_sName`) is
swapped only for the length of the call, so everyone else -- a searcher, a barter partner -- gets the
real name. Unidentified items show their base name on the client whatever is sent, so they do not
show the line.

### SetDamageBonusLimit

`NWNX_Risenholm_SetDamageBonusLimit(nLimit)` sets the damage bonus limit for the running module past
the 255 that the NWScript `SetDamageBonusLimit` allows. The engine clamps the physical damage bonus
from effects, summed across all of them, to this limit in `CNWSCreatureStats::GetDamageRoll`
(`GetTotalEffectBonus` with `bElementalDamage` off returns `min(increases, limit) - min(decreases,
limit)`); elemental types go through `ResolveElementalDamage` and are never clamped. The script
command runs its value through the `DamageBonusLimit` server setting's 0-255 constraint; this calls
`CServerExoApp::SetDamageBonusLimit` with `isModuleOverride` directly, which writes the same override
without it. `GetDamageRoll` carries the total in a short, so keep it under 32767. `pw_mod_load.nss`
calls it, because the threat system's Elite Solo creatures carry physical bonuses near 300.

### Cleave when the blow lands: SetScriptedCleave and DoCleaveAttack

The engine decides on a Cleave when it resolves an attack (`ResolvePostMeleeDamage`), from the damage
as first rolled, before the attack and damage event scripts have changed it. A hit that custom damage
resistance left short of a kill still Cleaved, and one that script damage turned into a kill did not.
`NWNX_Risenholm_SetScriptedCleave(TRUE)` switches the engine's Cleave off: while
`ResolvePostMeleeDamage` runs, `HasFeat` answers FALSE for Cleave and Great Cleave, which gate the
whole of that branch, and the ranged Cleave in this plugin's `ResolvePostRangedDamage` is skipped.
The module then calls `NWNX_Risenholm_DoCleaveAttack(oCreature, oKilled)` from the damage event once
it knows the blow kills. That queues a Cleave exactly as the engine's branch does (fewer than 50
attacks in the round; Great Cleave without limit, else Cleave while the round's Cleave count lasts;
the new target from `GetNewCombatTarget`, leaving `oKilled` out) and returns TRUE if it queued one.
`pw_mod_load.nss` turns it on.

### Item bonus spell slots only for reachable spell levels

The engine gates ability bonus slots but not item ones. `GetSpellGainWithBonus` returns 0 for
any spell level whose column in the class's spell gain table is `****`, so a high WIS never opens
a level the class cannot cast yet. A Bonus Spell Slot item property instead bumps a per-class
counter that four consumers add flat on top of that gated value with no check
(`UpdateNumberMemorizedSpellSlots`, `ModifyNumberBonusSpells`, `AdjustSpellUsesPerDay`,
`ResetSpellsPerDayLeft`), so a level 3 cleric wearing a Cleric 4 slot item got a level 4 slot,
prepared a spell in it, and cast it (8193.37, 2026-09-30). Hooks on those four clamp the slot
count, and the spontaneous casters' per-day counts, to 0 for any level above 0 whose
`GetSpellGainWithBonus` is 0. That test is exact for this module because every spell gain table
it ships has a positive base count in every reachable column. The item counter is left alone, so
the slot appears on its own at the level-up that makes the level reachable. Spells prepared in a
slot that goes away are dropped with it. The client shows whatever count the server sends, so it
needs nothing.

### No budging

`CNWSArea::BudgeCreatures` runs on every door open and close (`CNWSDoor::SetOpenState`) and
whenever a placeable is added to an area (`CNWSPlaceable::AddToArea`). Any creature within 5m of
the object's bounding box whose own position fails `TestSafeLocationPoint` is moved with
`SetPosition` to a `ComputeSafeLocation` result up to 10m from the object. That is meant for a
creature caught in a closing doorway, but the test also fails for a creature that merely stands
close to another one, and the spot it finds need not connect to anything, so players were thrown
through walls and into sealed pockets.

A hook replaces `BudgeCreatures` with nothing: no creature is ever moved by it. A creature a door
closes on is left inside it and can open the door again. An earlier version budged only creatures
stuck in the world, only to somewhere connected, and skipped any with the `NO_BUDGE` local; it
still let doors carry players off (2026-10-16), and was dropped. The module still sets `NO_BUDGE`
on a Stocks prisoner (`pw_inc_stocks.nss`), which is now harmless.

### No bumping through fences and walls

A creature walking into an idle friend moves the friend out of its way
(`CNWSCreature::BumpFriends`), to the first of several spots that passes `TestSafeLocationPoint`.
That asks whether the spot is good to stand on, not whether the friend could get to it, and
nothing on the way there is looked at but doors (and, for the later spots, tile walls between them
and the walker's line). Two humans are put 1.1m apart and a placeable fence is 0.5m thick, so a
player standing near one was put down on the far side of it, out of bounds, by whoever walked up.

While a bump is being worked out, a hook on `TestSafeLocationPoint` also refuses a spot that has a
wall, a placeable, or a closed door on the straight line to it from where the friend stands, and
one that is still in the walker's way (the engine rounds some of them to 0.96m where 1m is needed,
which moved the friend and stopped the walker as well). The engine then tries its next spot: around
the first, the other side of the walker, and behind the walker. With none left nobody is moved, and
the friend is in the way as anyone who may not be bumped is.

Measured on a test server, 2026-12-26, runners coming up to bystanders beside Taking Stock's
fences: 306 bystanders of 370 went through the fence without this, none with it. A bump takes about
0.2ms (826 of them, 6ms at worst).

### No size limits on equipping

The engine refuses a weapon more than one size category above the creature ("You are too small to
equip that weapon") or more than two below it, and refuses a tower shield to a Tiny or Small
creature. Risenholm does not use size categories, so hooks on `CNWSCreature::CanEquipWeapon`,
`CanEquipShield`, and `CanUseItem` lift all three. The first and last move `m_nCreatureSize` for
the length of the call just far enough to pass, then put it back. `CanEquipShield` checks the
right-hand weapon against the creature's size after its tower shield test, so there the shield is
passed off as a large shield for the call and the size is left alone.

An oversized weapon is passed as two-handed, so it takes both hands. Outside the hooks the engine
sees the real size difference, which for a Small creature holding a Large weapon is 2: the off
hand stays blocked and gets no attacks, but the engine's 1.5x Strength damage, which tests for a
difference of exactly 1, does not apply. On the module side, `GetWieldsTwoHandedMeleeWeapon` in
`pw_inc_itemslot.nss` counts it as two-handed.

### Player characters are always Medium

`CNWSCreature::UpdateAppearanceDependantInfo` sets the creature's size from the `SIZECATEGORY`
of its appearance. It runs at every login, from `SetCreatureAppearanceType`, and from `Polymorph`
and `UnPolymorph`, so a PC given a Large appearance became a Large creature, a greatsword was
one-handed to them, and they could dual-wield a pair. A hook puts every player character
(`CNWSCreatureStats::m_bIsPC`) back to Medium after each call. This covers everything size
affects, not only weapons: the size modifiers to AC, attack, and Hide, the knockdown size checks,
unarmed damage, and `GetCreatureSize`. A creature a player only possesses keeps its own size.
`NWNX_Creature_SetSize` still works on a PC until its next appearance change.

### An attack of opportunity keeps the attacker's target

An attack of opportunity is queued as a swing at its own target, and when the engine makes that
swing at someone other than the creature's current target it sets the creature's attempted attack
target to the victim and never sets it back. The real target is kept and later swings go there,
but `GetAttemptedAttackTarget()` reports the victim until the creature next changes target. The
module's maneuvers and its NPC AI choose their target that way, so a Shield Fighting AoO sent the
next Knockdown to whoever had just hit the shield-bearer. A hook on
`CNWSCreature::AIActionAttackObject` puts the attempted target back after the swing. This covers
every such swing: `NWNX_Risenholm_AddAttackOfOpportunity`, the engine's own AoOs, Parry ripostes,
and Whirlwind Attack. `GetAttackTarget()` still names the victim for the length of the AoO, as it
names whatever is being swung at, and the next ordinary swing sets it back.

### A change of target keeps the combat round

A combat round is planned once, when it starts: its attacks are scheduled in up to three groups,
about 0, 2, and 4 seconds in. Changing target does not disturb that schedule, but clearing the
attack action does: `CNWSCreature::ClearAction` throws the scheduled attacks away and leaves the
round running with nothing in it, so the creature stands idle until the round runs out, up to six
seconds. A player's click on a new target clears the action queue, and so does any script calling
`ClearAllActions` mid-round, even one that attacks the same target again, which is how NPC AI
reacting to every hit kept its creature standing still.

With `NWNX_RISENHOLM_KEEP_ROUND_ON_RETARGET` the unfired ordinary attacks are kept as the action is
cleared, and handed back, aimed at the new target, when the creature next runs an attack action in
the same round. They fire when they were due, or on reaching the new target. Attacks of
opportunity, parries, cleaves, and Whirlwind Attack are dropped as before. The attacks are moved,
never copied, so a round still delivers at most the attacks it was planned with. Measured on dev
(2026-10-16, 3 attacks a round, switching between two targets 1.1 m away): stock went 3.7 s without
an attack and lost two of the round's three attacks on each switch; with the switch on the next
attack landed at the normal 1.8 s spacing and none were lost. Hooks `CNWSCreature::ClearAction`,
`AIActionAttackObject`, `CNWSCombatRound::StartCombatRound`, `StartCombatRoundCast`,
`EndCombatRound`, and the round's destructor.

### A spell cast or item use in an attack round starts at once

A spell is queued behind a wait that holds while a round is running, so a creature that casts part
way through an attack round stands still until that round runs out, up to six seconds, before it
starts. The cast then runs a spell round of its own, 6 seconds, or 3 for a Quickened spell
(`FAST_SPELLCAST_ROUND`), and the same wait makes the next spell wait for that round to end. An
item use (anything but a potion, which queues a plain one-second wait instead) is queued behind the
same wait and starts the same kind of round: 6 seconds, or 3 for a quickened use (see "Quickened
item uses").

With `NWNX_RISENHOLM_CAST_CUTS_ROUND` the wait ends an attack round at once for a player's
character (and possessed familiar), letting any swing already under way finish first. A spell
round still holds the wait, so it is still one spell per spell round. The round is ended through
the engine's own `EndCombatRound` without the creature's OnEndCombatRound script, which in this
module calls `ClearAllActions` and would cancel the cast.

If attacks were made in the round that is cut, its end is remembered. Should the cast then fail
or be cancelled, the next attack round waits for that moment, so cancelling a cast can never buy
a fresh attack round. What the spell round does with it is the switch's value:

- **1, forgiven.** The spell round is its normal length. Attacking for part of a round and then
  casting gives the first attacks of a round on top of a spell every spell round.
- **2, carried.** The rest of the cut round is added to the spell round: the creature stands after
  its spell instead of before it, and nothing but the spell comes any sooner.

Measured on dev (2026-10-16, a cast queued 0.3 s into an attack round): stock started the spell
2.85 s later and attacked again 8.86 s later; mode 2 started it 0.28 s later and attacked again
8.82 s later; mode 1 started it 0.5 s later (after the swing in progress) and attacked again 6.0 s
after the spell. Item uses have had the same since 2026-11-26; this section said until then that
they start no spell round, which was wrong. Hooks `CNWSCreature::AIActionWaitForEndOfRound`,
`AIActionCastSpell`, and `AIActionItemCastSpell`.

### A split stack keeps its local variables

When a player splits a stack, `CNWSItem::SplitItem` makes the new stack with
`CopyItem(this, FALSE)`, and that `FALSE` means no local variables are copied. The module keeps
item behaviour in locals, so a meal split off a stack lost `IS_MEAL` and `BEFORE_USE_SCRIPT` and
was eaten as a snack with no cooldown, and a split snack lost `FOOD_SCRIPT`. A hook copies the
original's locals onto the new stack before it reaches the inventory. The half left behind is the
original object and always kept them.

### A DM's saved character keeps its items' local variables

A DM's character lives in the DM's own vault, so saving it goes through
`CNWSPlayer::PackCreatureIntoMessage`, which saves every item without its local variables and
effects (`CNWSItem::SaveItem`'s last argument). The module keeps an item's scripted identity in
locals, so a Powered item a DM held over a save came back as a plain item (production,
2026-10-10). While a DM's character is being packed, a hook has every item saved the way a
servervault save does it, locals and effects included. Loading already reads them back. A player's
export is untouched.

### No damage message about a creature the reader cannot perceive

The engine sends the damage line ("X damages Y: 12 (12 Divine)") to every player near the target
or the damager in either one's faction, without asking whether that player can see the target. So
an AoE dropped on empty ground, such as Condemnation, named every stealthed or invisible creature it
hit in the caster's combat log, and in the party's. Players were using it to find hidden
characters. A hook on `CNWSMessage::SendServerToPlayerCCMessage` now drops the damage message
(minor 3) for any reader whose perception list neither sees nor hears the damaged creature. That
is the same test the engine uses to decide whether a client is told about a creature at all. DMs
always get it, as does the damaged creature itself, and damage to placeables and doors is
unaffected. Attack rolls, deaths, and saving throws are separate messages and are not changed.

### SetCombatLogScope / GetCombatLogScope

```c
int NWNX_Risenholm_SetCombatLogScope(object oPlayer, int nMessage, int nScope);
int NWNX_Risenholm_GetCombatLogScope(object oPlayer, int nMessage);
```

Keeps a player's combat log lines of one kind (`nMessage`, an `NWNX_FEEDBACK_COMBATLOG_*` type)
only when they are about that player or an ally. `NWNX_Feedback` can hide a kind of line for a
player outright, but it cannot tell whose line it is. Every combat log line carries the creatures
it names, and a line naming two puts the one acting first: the attacker, the damager, the killer,
or the caster. So the same hook as above drops a line by scope. `NWNX_RISENHOLM_COMBATLOG_SCOPE_ALL`
(0) keeps every line, as the engine sends them. Otherwise the scope is a sum of flags, and a line
is kept when it matches any of them:

- `NWNX_RISENHOLM_COMBATLOG_SCOPE_INCOMING` (1): aimed at the player, such as attacks on them.
- `NWNX_RISENHOLM_COMBATLOG_SCOPE_OUTGOING` (2): made by the player, such as their attacks.
- `NWNX_RISENHOLM_COMBATLOG_SCOPE_ALLY_INCOMING` (4): aimed at an ally.
- `NWNX_RISENHOLM_COMBATLOG_SCOPE_ALLY_OUTGOING` (8): made by an ally.

So 2 + 8 keeps the player's attacks and their summon's, and 8 alone only the summon's. A line
naming one creature (a saving throw, a skill check) counts that one as both the actor and the one
acted on, and a line naming none is kept. The player is their PC and whatever they control. An ally
is a creature whose master is the player, or whose master's master is, a few steps up: summons,
animal companions, familiars, henchmen, and henchmen's summons. `oPlayer` can be the PC or what
its player controls. The scopes are kept in memory until the server stops, so the module sets them
again at every login. `GetCombatLogScope` returns -1 for anything that is not a player; a build
without these functions answers 0, which is how the module tells the two apart.

### SetDamageLevelBase

The health text under a creature's name on mouse-over ("Unscathed") is a row of
`damagelevels.2da`, and the server chooses the row: `CNWSObject::GetDamageLevel` turns the HP
fraction into 0-4 (5 is dead), and the object update sends it as one byte for the client to look up.
`NWNX_Risenholm_SetDamageLevelBase(oObject, nBase)` shifts the five live HP levels of one object by
`nBase`, so it shows rows `nBase` to `nBase + 4` and still follows its HP. Dead, and any value
`NWNX_Creature_OverrideDamageLevel` sets (its hook sits inside this one), pass through. The update
already compares the byte last sent with a fresh `GetDamageLevel`, so observers get the change on
their next update. 0 removes it. It is held per object id and not saved. The module's moods
(`pw_inc_mood`) give each mood a block of rows with strrefs of its own, filled in per player with
`NWNX_Player_SetTlkOverride`.

### SetLevelKnownSpells

Each level a character has taken keeps a record (`CNWLevelStats`) of the spells picked at it and
the spells given up at it (a level-up's spell swap), `m_pAddedKnownSpellList` and
`m_pRemovedKnownSpellList` per spell level, which `NWNX_Risenholm_GetLevelHistory` returns as each
level's `known` and `unknown`. `CNWSCreatureStats::LevelDown` takes the picked spells out of the
spellbook and puts the given-up ones back, and `SaveClassInfo` writes both to the `.bic` as the
level's `KnownList`s and `KnownRemoveList`s. So a spellbook changed with
`NWNX_Creature_AddKnownSpell` and `RemoveKnownSpell` alone leaves a record that no longer adds up to
it, and a later delevel gives and takes the wrong spells. `NWNX_Risenholm_SetLevelKnownSpells(
oCreature, nLevel, jKnown, jUnknown)` replaces both of level `nLevel`'s lists (1 for the first), each
ten arrays of spell ids, and leaves the spellbook alone. Every list is checked before any is
written: anything malformed returns FALSE and changes nothing. The module's `/debug respell`
(`pw_inc_respell.nss`) uses it to record a re-pick on the class's latest level, as the engine
records a level-up's swap.

### Text bubble overrides per viewer

`SetObjectTextBubbleOverride` puts text into an object's mouse-over and TAB bubble (in place of it,
before it, or after the health line), one string per object, the same for everyone.
`NWNX_Risenholm_SetTextBubbleOverrideFor(oObject, oViewer, nMode, sText)` gives one viewer a text of
their own; `OBJECT_UI_TEXT_BUBBLE_OVERRIDE_NONE` takes it away, and a viewer with none sees the
object's ordinary override. `NWNX_Risenholm_ClearTextBubbleOverrides(oObject)` drops every text
on the object and every text the object sees as a viewer, for a logout.
`NWNX_Risenholm_GetTextBubbleOverrideFor` reads one back. The module's hover resources
(`pw_inc_hoverres`) use it to show a player's pools only to those who have read them.

The server keeps the override on the object (`m_nTextBubbleOverrideType`,
`m_sTextBubbleOverrideText`) and a copy of what each player was last sent in that player's
`CLastUpdateObject`. `ComputeUpdateRequired` compares the two (flag `0x400000`),
`WriteGameObjUpdate_UpdateObject` writes the pair, and `StoreValuesInLastUpdateObject` records it.
Each of the three runs for one player and one object, so the viewer's text is swapped into the
object around each call and back after it (pointer and length, no allocation). The player's record
then holds their own text, and a change to it goes out on their next update with nothing sent by
hand. The client adds the text to the bubble as it comes, with no TLK parsing, so colour codes and
newlines work, and redraws an open bubble when an update carries the flag (read from
`CNWCCreature::ShowFeedbackBubbleText` and the creature update handler, 8193.37).

A viewer is matched on the creature its player controls, then on the player's own character.
Entries are held by object id and not saved.

### SetStoreMarkUp

`NWNX_Risenholm_SetStoreMarkUp(oStore, nMarkUp)` replaces `NWNX_Store_SetMarkUp`, which refuses a
markup above 1000%: it throws, and the store keeps the markup it had. The limit is the Store
plugin's, not the engine's. `CNWSStore::m_nMarkUp` is an int32, `GetCustomerSellRate` reads it as a
short and adds the customer's signed-byte adjustment, and `SendServerToPlayerOpenStoreInventory`
sends that short to the client with `WriteSHORT` (read from the disassembly, 2026-10-14). This
export allows up to 30000, which leaves room for the adjustment. Found when the Millers'
Provisioner, at the 900% scarcity markup, took a 20% sales tax: the 1142 it asked for was refused,
and its Snacks sold at the blueprint's 100.

### RemoveAttackImmunityFeedback

`NWNX_Risenholm_RemoveAttackImmunityFeedback(oAttacker, nAttackNumber, nDamageTypes)` drops the
"Damage Immunity absorbs" messages the engine has queued on one attack, for the damage types in
`nDamageTypes` (`DAMAGE_TYPE_*` flags ORed together). `nAttackNumber` is the attack event's
1-based `iAttackNumber`, so it is meant to be called from the NWNX_Damage attack event.

A weapon hit's immunity is worked out in `GetDamageRoll`, before that event runs.
`CNWSObject::DoDamageImmunity` does not send the message then: it queues a `CNWCCMessageData`
(type 0; Integer 0 the feedback id 62, Integer 1 the amount absorbed, Integer 2 the damage type's
flag) on the attacker's current attack's `m_alstPendingFeedback`, and `SignalMeleeDamage` and
`SignalRangedDamage` post that list as feedback events. A ranged one waits for the projectile's
flight, plus each earlier shot of the flurry (read from the disassembly, 2026-10-20). The module's
Energy Affinity replaces a damage type's number in the attack event, so the queued message
reports an amount that was never taken. The module used to hide feedback 62 for everyone for
half a second instead, which a crossbow bolt's flight outlasted. This export removes only the
stale entries, from the one attack, and leaves its other messages alone.

### GetAttackAbsorbed

`NWNX_Risenholm_GetAttackAbsorbed(oAttacker, nAttackNumber)` gives how much the target's damage
immunity, resistance, and reduction took off one weapon hit, all three summed. `nAttackNumber` is
the attack event's 1-based `iAttackNumber`, so it is meant to be called from the NWNX_Damage
attack event, before `RemoveAttackImmunityFeedback` takes any messages out.

`GetDamageRoll` runs a hit through `CNWSObject::DoDamageImmunity`, `DoDamageResistance`, and
`DoDamageReduction` before that event, so a script sees only what they left. Each queues a
`CNWCCMessageData` on the attack's `m_alstPendingFeedback` with the feedback id in Integer 0 and
the amount taken off in Integer 1: 62 immunity, 63 resistance, 64 reduction (read from the 8193.37
disassembly, 2026-10-30). This sums those. Vulnerability queues nothing, so it is not counted.
The module uses it to measure an Intruder's damage before the defenders' mitigation.

### SetShelterAppearances

`NWNX_Risenholm_SetShelterAppearances(sRows)` names the `placeables.2da` rows that shelter from
the rain, comma separated, replacing any named before. From then on, a placeable whose appearance
is one of them sets the int local `SHELTER_LIVE_DIRTY` to 1 on its area whenever it is added to
the area (`CNWSPlaceable::AddToArea`: made, or loaded with the area) or taken out of it
(`CNWSPlaceable::RemoveFromArea`: destroyed or otherwise). Nothing is marked while an area or the
module is being torn down.

The module keeps each area's shelters from its placeables (`pw_inc_shslots.nss`, which names the
rows as it reads its table of them) and needs to know when one comes or goes. Nothing in the
engine or in NWNX_Events tells a script that, 70 of the module's scripts make placeables, and
looking over every placeable in the town, nearly seven hundred, was too dear to do on a timer
for fifty players. The local is set here directly, with no script run, since an area loads
hundreds of placeables at a time. Checked on dev (2026-10-22): an awning made by script set it at
once, a barrel did not, and the awning's `DestroyObject` set it again.

### Off-hand items that share a quickbar slot with a weapon

The client puts two items on one quickbar slot only if both pass `CNWCCreature::CanDualWield`: the
stock shields and the torch by row number, anything else by having a `WeaponType` in
`baseitems.2da`. A shield-slot item of the module's own therefore needs a `WeaponType` there. The
server reads the same column as a second weapon, with the two-weapon attack penalty and, unless
`WeaponWield` is 7, off-hand attacks. So a hook on `CNWBaseItemArray::Load` puts `WeaponType` back to
0, in the server's memory only, for every base item whose `EquipableSlots` is the off hand alone
(`0x00020`), and logs each one. `Get2DAString` still reads the 2da's own value.

The client pairs an item with a `RangedWeapon` with the stock shields and the torch alone. So that
slings and thrown weapons pair with our off-hand items too, their rows leave the column blank, and
the same hook fills it in on the server: with the row's own number for a thrown weapon (`WeaponWield`
11), and the bullets' (27) for a sling (`WeaponWield` 10). A row that still has a value keeps it.

**A `baseitems.2da` that relies on either half must not go live before a plugin with it.** Without
the first, users of those off-hand items take the two-weapon penalty. Without the second, slings and
thrown weapons are not ranged weapons to the server at all.

### RPC listener

A small HTTP listener inside the server process, so that something outside the game (Wellkeeper)
can ask it a question and get the answer back in the same request, instead of writing a row to
MySQL for a script to find on its next poll. Off unless `NWNX_RISENHOLM_RPC_PORT` is set.

    POST /rpc/<name>
    Authorization: Bearer <NWNX_RISENHOLM_RPC_SECRET>

The path names the script: `/rpc/teleport` runs `pw_rpc_teleport`. The module keeps one script for
each thing the outside world may ask of it, all named with `NWNX_RISENHOLM_RPC_SCRIPT_PREFIX`
(`pw_rpc_` by default), and the listener puts `<name>` after that prefix and runs nothing else. So
holding the secret is leave to call the scripts the module wrote to be called this way, not to run
any script it has. A name is lower-case letters, digits, and underscores, short enough for the
whole to be a 16-character resref.

The request's body is handed to that script on the main thread at the top
of the next server frame: the listener's worker thread queues it with `Tasks::QueueOnMainThread`,
which Core drains in its `MainLoop` hook, and blocks until the script has run. The script runs with
the module as `OBJECT_SELF`, reads the body with `NWNX_Risenholm_GetRpcRequest()`, and answers with
`NWNX_Risenholm_SetRpcResponse(sJson)`, which is sent back as `application/json`. Measured on the
dev server (2026-10-02), a round trip is 3 to 8 ms.

| Status | Meaning |
| :----: | ------- |
| 200 | The script's answer. |
| 401 | Wrong or missing secret. |
| 404 | No script of that name, or a name that could not be one. |
| 500 | The script ran and set no answer. |
| 503 | No module is loaded yet. |
| 504 | The main thread did not reach the request within 5 seconds. |

A request that times out is marked abandoned, and is not run when the main thread does reach it:
an action nobody is waiting for any more must not land late. The mark is checked as the request's
turn comes, so a script already running when the wait ends still finishes.

The worker threads never touch the engine; they parse HTTP, queue the request, and wait. There are
four of them, and keep-alive is off so that an idle connection cannot hold one.

#### Security

It is plain HTTP with a shared secret, meant for a loopback or a private container network on one
host. Nothing is encrypted, the secret included, so **never publish the port** and never run it
across a network you do not control. It binds `127.0.0.1` unless `NWNX_RISENHOLM_RPC_BIND` says
otherwise.

- The secret is compared in constant time, and checked in a pre-routing handler, which runs once the
  headers are in and **before any of the body is read**. A sender without it costs the server its
  headers and nothing more.
- A request is at most 100 header lines of 8 KiB and a 64 KiB body, chunked or not.
- A rejected request is logged with its sender's address, at most once every ten seconds, with a
  count of the ones in between.
- The secret is never logged.

These were found by attacking the first version on the dev server (2026-10-02). It checked the
secret in the route handler, after the library had read the body, and it used cpp-httplib 0.16.2,
which took a 64 MiB chunked body from an unauthenticated sender straight past the payload limit and
200,000 header lines likewise, the process growing to match. `External/httplib.h` is 0.57.1 for
that reason; do not swap it back for the 0.16.2 copies in `Plugins/HTTPClient` or `Plugins/WebHook`.
The same attack now changes the process's memory by nothing.

Two things it does not defend against, both by design:

- **Anything that can connect can deny the listener.** A connection that says nothing holds a worker
  until its two-second read timeout, and there are four. At most 32 connections wait behind them;
  more are closed at once. This costs the game nothing, since no worker reaches the main thread
  before its request has authenticated, but RPC callers time out while it lasts.
- **Anything with the secret can spend main-thread time**, since every request runs a script. Give
  the secret only to the service that needs it.

Send the body as ASCII, with anything else `\u`-escaped, and answer with `JsonDump`, which is
ASCII too. Checked on 8193.37 (2026-10-02): an escaped `ë` reaches the script as the one byte
0xEB and goes back out as `ë`, but the same character sent as raw UTF-8 is read a byte at a
time and arrives as two characters. Anything outside Latin-1, a curly quote included, reaches the
script as `?`.
