/// @addtogroup risenholm Risenholm
/// @brief Custom functions for the Scars of Risenholm PW server
/// @{
/// @file nwnx_risenholm.nss

#include "nwnx_consts"
#include "nwnx_effect"

const string NWNX_Risenholm = "NWNX_Risenholm"; ///< @private

/// @brief Signalled through the Events plugin after an item is moved within a
/// bag -- from one slot to another, or merged onto a stack there -- or carried
/// into one from its owner's inventory. Subscribe with NWNX_Events_SubscribeEvent.
/// A move within a bag fires no NWNX_ON_INVENTORY_* event, so this is the only
/// way to hear of it.
///
/// OBJECT_SELF is the bag. Event data ITEM is the item moved (StringToObject);
/// it is no longer valid if it was merged onto a stack.
const string NWNX_RISENHOLM_ON_REPOSITORY_MOVE_AFTER = "NWNX_RISENHOLM_ON_REPOSITORY_MOVE_AFTER";

/// @brief Signalled through the Events plugin when an item is dragged into a bag,
/// or from one slot of it to another, before the engine moves it. Same OBJECT_SELF
/// and ITEM as NWNX_RISENHOLM_ON_REPOSITORY_MOVE_AFTER. NWNX_Events_SkipEvent
/// refuses the move: the client is told it is cancelled and puts the item back
/// where it was dragged from, and nothing is lost. This is the safe way to keep
/// an item out of a bag; skipping NWNX_ON_INVENTORY_ADD_ITEM_BEFORE is not.
const string NWNX_RISENHOLM_ON_REPOSITORY_MOVE_BEFORE = "NWNX_RISENHOLM_ON_REPOSITORY_MOVE_BEFORE";

/// @brief Set a PC like/dislike status on the player list without changing their hostility.
/// @param oSourcePC The source PC.
/// @param oTargetPC The target PC.
/// @param bNewAttitude The new attitude, TRUE for like, FALSE for dislike.
/// @param bSetReciprocal True if the attitude change should be reciprocal
void NWNX_Risenholm_SetPCLikeStatus(object oSourcePC, object oTargetPC, int bNewAttitude, int bSetReciprocal=TRUE);

/// @brief Update Mage Armor Stats for a creature
/// @note Should be executed when setting/deleting the MAGE_ARMOR local int and when someone logs in.
/// @param oCreature The creature
void NWNX_Risenholm_ForceUpdateMageArmorStats(object oCreature);

/// @brief Force every connected client to be re-sent oCreature's full appearance.
/// @note Works around clients rendering a creature naked when its appearance id is swapped
/// back to a humanoid form (eg. leaving wildshape) if they entered the area while it was
/// transformed. Call it right after SetCreatureAppearanceType().
/// @note Safe to call in the same tick as SetCreatureTailType() or SetCreatureWingType(): every
/// field of each client's cached appearance is set to an impossible value, so nothing compares
/// equal and gets skipped. Older builds reset the cache to real values instead, which swallowed
/// a tail or wing cleared to NONE (0) in the same tick.
/// @param oCreature The creature whose appearance should be re-sent.
/// @param bFullObjectUpdate If TRUE, re-send the whole object rather than just the appearance
/// block. Heavier - only needed if an appearance-only update proves insufficient.
void NWNX_Risenholm_ForceAppearanceUpdate(object oCreature, int bFullObjectUpdate = FALSE);

/// @brief Reload oCreature's body parts on every client that sees it, with no visible swap.
/// @note Works around a client bug: when a texture-replacing VFX (Stoneskin, Petrify, the jewel
/// skins...) ends, the client re-tints every body part with ONE stored colour set, so armour with
/// per-part colours comes back wearing one part's colours everywhere. The plugin already does
/// this on its own whenever such an effect is removed; call it by hand only for a creature whose
/// parts got out of step some other way. A plain appearance re-send cannot fix it: the client
/// reloads only parts whose model changed, so this sends every part as empty and then as it is,
/// both in one message, which the client applies before it draws a frame.
/// @param oCreature The creature whose body parts should be reloaded.
void NWNX_Risenholm_RefreshBodyParts(object oCreature);

/// @brief Log every object update written for oObject, to any player, or stop.
/// @note A debug tool: one UPDATETRACE line in the server log per update per player,
/// with the time, the bytes the object took against the message limit, and its walk.
/// Kept until turned off or the server stops.
void NWNX_Risenholm_SetUpdateTrace(object oObject, int bOn);

/// @brief Send oPlayer's pending game object updates now, instead of on the server's next update cycle.
/// @note The server sends each player object updates at most every game-obj-update-interval
/// (200 ms by default), timed from the last send, so a script's change reaches the client a
/// varying fraction of a second later. Call this straight after setting a step of scripted
/// motion that chains one lerp onto the next, so every step leaves at once and no lerp runs out
/// before its successor arrives (the Dredgers' sea, pw_inc_dredgrock). One extra update message
/// to that player; it also restarts the player's own update cycle from this moment.
/// @param oPlayer The player character (or the creature the player controls).
void NWNX_Risenholm_FlushObjectUpdates(object oPlayer);

/// @brief Set the most bytes of game object updates the server puts in one message to a player.
/// @note settings.tml's server.tweaks.message-limit, 400 by default. What does not fit waits for
/// the player's next update, a cycle later, so scripted motion that changes many objects at once
/// arrives in pieces. It caps one message only; nothing more is sent in total.
/// @param nLimit The limit in bytes; 0 or less leaves it as it is.
/// @return The previous limit.
int NWNX_Risenholm_SetObjectUpdateMessageLimit(int nLimit);

/// @brief Set how many 2DAs the server keeps parsed, for scripts and for its own lookups.
/// @note 10 and 11 by default, whatever settings.tml's 2da-user-cache-size and
/// 2da-engine-cache-size say. A 2DA dropped from the cache is parsed from its file again when
/// next asked for: 30 to 48 ms for visualeffects.2da.
/// @param nUser The limit for Get2DAString, 1 to 255; 0 or less leaves it as it is.
/// @param nEngine The limit for the engine's own lookups, 1 to 255; 0 or less leaves it.
/// @return The previous limit for Get2DAString.
int NWNX_Risenholm_Set2DACacheSize(int nUser, int nEngine = 0);

/// @brief Executes an external command in a child process and returns STDOUT as a string.
/// @note Use only when necessary, keep user-alterable data to a minimum, or ideally zero.
/// @param sCmd The path of the command to execute
/// @param sArg1 An optional 1st argument
/// @param sArg2 An optional 2nd argument
/// @param sArg3 An optional 3rd argument
/// @param sArg4 An optional 4th argument
/// @param sArg5 An optional 5th argument
/// @param sArg6 An optional 6th argument
string NWNX_Risenholm_ExecuteCommand(string sCmd, string sArg1="", string sArg2="", string sArg3="", string sArg4="", string sArg5="", string sArg6="");

/// @brief Checks for a file that indicates a shutdown should take place.
/// @note Deletes the file afterward.
/// @return True if the shutdown file was found, false otherwise
int NWNX_Risenholm_CheckForShutdownFile();

/// @brief Remove idle static placeables, idle non-static placeables, idle doors and
/// triggers, and effect-free items from the engine's
/// AI update lists, so CServerAIMaster::UpdateState stops visiting them every
/// frame. The plugin already does this for objects as they are created; this
/// sweeps anything that arrived by another route (CopyArea instances, objects
/// created before the plugin's hooks). Call once from OnModuleLoad.
/// @note No-op unless at least one NWNX_RISENHOLM_TRIM_AI_* switch is set in the
/// plugin environment; each sweeps only what its switch covers (see the plugin README).
/// @return The number of objects removed.
int NWNX_Risenholm_TrimAILists();

/// @brief TRUE if oObject carries an effect whose tag (TagEffect) is exactly sTag.
/// Native replacement for the NWScript effect-list walk in pw_inc_effect.
int NWNX_Risenholm_GetHasEffectByTag(object oObject, string sTag);

/// @brief TRUE if oObject carries an effect whose string parameter nIndex (0-5) is
/// exactly sValue, e.g. the RunScript script name of a primed effect.
int NWNX_Risenholm_GetHasEffectWithStringParam(object oObject, int nIndex, string sValue);

/// @brief Remove every effect on oObject whose tag is exactly sTag.
/// @return The number of effects removed.
int NWNX_Risenholm_RemoveEffectsByTag(object oObject, string sTag);

/// @brief Give every temporary effect on oObject tagged exactly sTag, and any effect linked to one,
/// fDuration seconds from now, where it is: nothing is removed or applied, so no effect event fires and
/// nothing is sent to anyone. For an aura's bonus, which each pulse used to take off and put back.
/// Call it through pw_inc_effect's KeepEffectsByTag, which falls back on an older plugin.
/// @param fDuration The seconds they are to have left. 0 or less changes nothing, and only counts.
/// @return How many effects that is.
int NWNX_Risenholm_ExtendEffectsByTag(object oObject, string sTag, float fDuration);

/// @brief TRUE if oObject has an effect made by oCreator with spell id nSpellId, among the effects
/// GetFirstEffect and GetNextEffect show a script: as a loop over those would find, at a fraction of the
/// cost. Call it through pw_inc_effect's GetHasEffectByCreatorAndSpellId, which falls back on an older
/// plugin.
int NWNX_Risenholm_GetHasEffectByCreatorAndSpellId(object oObject, object oCreator, int nSpellId);

/// @brief Which of the calls on an object's effects this build of the plugin has: 1 for
/// NWNX_Risenholm_ExtendEffectsByTag and NWNX_Risenholm_GetHasEffectByCreatorAndSpellId. An older build
/// logs an error for the call and gives 0, so ask once a module load and keep the answer
/// (pw_inc_effect's GetEffectCallsLevel).
int NWNX_Risenholm_GetEffectCallsSupported();

/// @brief TRUE if oCreature is a DM avatar the players can see, ie. one who has
/// pressed Appear on the DM client. A DM logs in unmanifested and Disappear puts
/// him back that way; while he is, the engine leaves him out of other creatures'
/// perception and out of the pathing line-of-sight test, so nothing in the world
/// reacts to where he is standing.
/// @note This is CNWSCreatureStats::m_bDMManifested read raw, so it means nothing
/// on anything but a DM avatar -- NWNX_Player_ToggleDM leaves it set on a player it
/// has toggled back out of DM. Gate on GetIsDM() first.
/// @param oCreature The DM avatar.
int NWNX_Risenholm_GetIsDMManifested(object oCreature);

/// @brief The name oObject's animation sOld is swapped for by
/// ReplaceObjectAnimation, or "" if it has none. A name over 16 characters is
/// cut to 16, as the engine keeps it.
string NWNX_Risenholm_GetAnimationReplace(object oObject, string sOld);

/// @brief Set oCreature's phenotype to any of 0-255, past SetPhenoType's 99.
/// The phenotype is a byte in the engine and the network message, so 255 is
/// as far as it goes. Returns FALSE if nPheno is out of range.
int NWNX_Risenholm_SetPhenoType(object oCreature, int nPheno);

/// @brief Draw oCreature with head nHead without changing its head: object
/// updates send nHead, while GetCreatureBodyPart and the save keep the real
/// one. nHead 0 puts the real head back. SetCreatureBodyPart on the head undoes
/// it, so set it again after one. Returns FALSE for no creature.
int NWNX_Risenholm_SetDisplayedHead(object oCreature, int nHead);

/// @brief The head oCreature is drawn with (see SetDisplayedHead), or -1.
int NWNX_Risenholm_GetDisplayedHead(object oCreature);

/// Combat log scopes, for NWNX_Risenholm_SetCombatLogScope: ALL, or a sum of the four flags.
const int NWNX_RISENHOLM_COMBATLOG_SCOPE_ALL           = 0; ///< every line, as the engine sends them
const int NWNX_RISENHOLM_COMBATLOG_SCOPE_INCOMING      = 1; ///< lines aimed at the player
const int NWNX_RISENHOLM_COMBATLOG_SCOPE_OUTGOING      = 2; ///< lines made by the player
const int NWNX_RISENHOLM_COMBATLOG_SCOPE_ALLY_INCOMING = 4; ///< lines aimed at an ally
const int NWNX_RISENHOLM_COMBATLOG_SCOPE_ALLY_OUTGOING = 8; ///< lines made by an ally

/// @brief Keep oPlayer's combat log lines of one kind only when they are about them.
/// @note An ally is a creature with the player as its master, or its master's master: a summon,
/// an animal companion, a familiar, a henchman, a henchman's summon. In a line naming two creatures
/// the first is the one acting (the attacker, the caster), which the OUTGOING flags ask about, and
/// the second the one acted on, which the INCOMING flags ask about; a line naming one (a saving
/// throw, a skill check) counts that one as both. A line is kept when it matches any flag set.
/// @note Kept in memory until the server stops: set it again at login.
/// @param oPlayer A player's PC, or whatever the player controls.
/// @param nMessage A combat log message type, NWNX_FEEDBACK_COMBATLOG_* in nwnx_feedback.
/// @param nScope NWNX_RISENHOLM_COMBATLOG_SCOPE_ALL, or a sum of the other four.
/// @return TRUE, or FALSE for no player, or a type or scope out of range.
int NWNX_Risenholm_SetCombatLogScope(object oPlayer, int nMessage, int nScope);

/// @brief oPlayer's scope for combat log lines of type nMessage (see SetCombatLogScope).
/// @return NWNX_RISENHOLM_COMBATLOG_SCOPE_*, or -1 when oPlayer is no player.
int NWNX_Risenholm_GetCombatLogScope(object oPlayer, int nMessage);

/// Perception ranges, as a creature blueprint's PerceptionRange field holds them:
/// rows of ranges.2da, with the sight and hearing distances out of combat.
const int NWNX_RISENHOLM_PERCEPTION_RANGE_SHORT   = 8;  ///< 5m sight, 5m hearing
const int NWNX_RISENHOLM_PERCEPTION_RANGE_MEDIUM  = 9;  ///< 20m sight, 20m hearing
const int NWNX_RISENHOLM_PERCEPTION_RANGE_LONG    = 10; ///< 35m sight, 20m hearing
const int NWNX_RISENHOLM_PERCEPTION_RANGE_DEFAULT = 11; ///< the appearance's PERCEPTIONDIST row

/// @brief Give oCreature, already in the world, the perception range its
/// blueprint's PerceptionRange field would have given it (one of the
/// NWNX_RISENHOLM_PERCEPTION_RANGE_* constants), sight, hearing, and the
/// pair it uses in combat, as the engine sets them at creation. Its next
/// perception update uses them. Nothing else can change a creature's range
/// once it exists. The distance is eye to eye in 3D, so from a 13m wall a
/// medium range reaches only about 15m along the ground. Returns FALSE for a
/// player character, or nRange outside 8-11.
int NWNX_Risenholm_SetPerceptionRange(object oCreature, int nRange);

/// @brief oCreature's perception range (8-11, 12 for a player character), or -1.
int NWNX_Risenholm_GetPerceptionRange(object oCreature);

/// @brief Lock nFactionId (an NPC faction, as NWNX_Creature_GetFaction gives it)
/// against attacks, or unlock it. An attack, harmful spell, or kill aimed at a
/// member by anyone it does not already count an enemy then changes no
/// reputation at all: not the member's, not a witness's, and not the attacker's
/// standing with any faction. Kept until the server stops.
void NWNX_Risenholm_SetFactionReputationLocked(int nFactionId, int bLocked = TRUE);

/// @brief TRUE if NWNX_Risenholm_SetFactionReputationLocked locked nFactionId.
int NWNX_Risenholm_GetFactionReputationLocked(int nFactionId);

/// @brief Have oPlayer's client load sNew wherever it would load sOld, for one
/// resource type (2002 a model; 2001 every texture type, as SetTextureOverride
/// does), or take the override off with sNew "". Per client, kept until it
/// leaves. Returns FALSE if oPlayer is not a player.
int NWNX_Risenholm_SetResourceOverride(object oPlayer, int nResType, string sOld, string sNew = "");

/// @brief Fixes items that have become unuseable when their destruction is skipped in the NWNX_ON_ITEM_DESTROY_OBJECT_BEFORE event
/// @param oItem The item to fix
void NWNX_Risenholm_FixItemDestroySkipUseableState(object oItem);

/// @brief Use oItem's single-use Cast Spell property on oTarget at once: no
/// action, animation, or conjure time. The item counterpart of
/// NWNX_Creature_AddCastSpellActions' bInstant.
///
/// Otherwise indistinguishable from an ordinary use -- NWNX_ON_CAST_SPELL
/// fires with the item, GetSpellCastItem returns it, the caster level is its
/// iprp_spells CasterLvl, and one is consumed afterwards the way the engine
/// consumes it (so a free use that refunds from the cast event nets out).
///
/// The spell's impact is queued, and reads the ITEM caster level from
/// oCreature when it lands. Space several uses at least a tick apart (a
/// DelayCommand of 0.1 is plenty for a self-target) or they share the last
/// one's caster level.
/// @param oCreature The user; must carry oItem, loose or in a bag.
/// @param oItem The item. Charges and uses/day are not supported.
/// @param oTarget The target, in oCreature's area.
/// @return TRUE if the spell was cast. FALSE, with nothing changed, if the
/// item has no usable single-use Cast Spell property, oCreature cannot use
/// it, or oCreature is in the middle of casting a spell or using an item.
int NWNX_Risenholm_UseItemInstant(object oCreature, object oItem, object oTarget);

/// @brief Apply the properties of an item oCreature is already wearing, as equipping it would.
/// @note For waking a dormant item (pw_inc_loadout.nss): clear its LOADOUT_DORMANT local first.
/// While that local is set the plugin keeps every property of the item off its wearer, on
/// equip, at login, and when a property is added to it, and this refuses too.
/// @param oCreature The wearer.
/// @param oItem The item, equipped on oCreature.
/// @return TRUE if the properties were applied. FALSE if oItem is not worn by oCreature or is
/// still marked dormant.
int NWNX_Risenholm_ApplyItemProperties(object oCreature, object oItem);

/// @brief Perform a free attack on oTarget from oCreature
/// @param oCreature The source of the attack
/// @param oTarget The target of the attack
void NWNX_Risenholm_AddAttackOfOpportunity(object oCreature, object oTarget);

/// @brief Force the Examine window for oTarget on oPC
/// @param oPC The PC to show the Examine window to
/// @param oTarget The object for which to show the Examine window
void NWNX_Risenholm_ForceExamineWindow(object oPC, object oTarget);

/// @brief Opens the level up GUI for oPlayer.
/// @param oPlayer The player.
void NWNX_Risenholm_StartLevelUp(object oPlayer);

/// @brief Serialise oCreature once for a batch of afterimage clones. Call before a run of
/// NWNX_Risenholm_CreateAfterimage calls for the same creature, and NWNX_Risenholm_ReleaseAfterimage
/// after. One snapshot is held at a time; it is not kept across attacks, because the image must
/// reflect the creature's state at the moment of the attack.
/// @param oCreature The creature to snapshot.
/// @return The snapshot size in bytes, or 0 on failure.
int NWNX_Risenholm_PrepareAfterimage(object oCreature);

/// @brief Drop the snapshot taken by NWNX_Risenholm_PrepareAfterimage.
void NWNX_Risenholm_ReleaseAfterimage();

/// @brief Create an afterimage clone of oCreature at lLocation: a plot, unusable, non-PC, unlootable
/// copy that carries oCreature's action queue, combat round, and equipment but none of its backpack,
/// local variables, or stealth mode, and of its effects and its items' properties only the ones
/// that decide how it looks (visual effects and polymorph), with full hit points, the marker locals
/// IS_SET_PIECE and IS_VFX, faction nFaction, VFX_DUR_INVISIBILITY, a permanent 100% miss chance, a
/// permanent cutscene ghost, and animation speed fAnimationSpeed. Uses the snapshot from
/// NWNX_Risenholm_PrepareAfterimage when it is for this creature, and serialises on the spot
/// otherwise.
/// @note The clone is drawn with oCreature's own head, not one set by NWNX_Risenholm_SetDisplayedHead,
/// and does not have its DISABLE_COMBAT_SHUFFLE local: the caller sets both.
/// @note Native replacement for the ObjectToJson/JsonToObject afterimage path. The caller only
/// orders the attack and the DestroyObject.
/// @param oCreature The creature to copy.
/// @param lLocation Where the clone appears; its facing is used too.
/// @param nFaction The ENGINE faction id (STANDARD_FACTION_* + 1).
/// @param fAnimationSpeed OBJECT_VISUAL_TRANSFORM_ANIMATION_SPEED for the clone; 1.0 leaves it alone.
/// @return The clone, or OBJECT_INVALID.
object NWNX_Risenholm_CreateAfterimage(object oCreature, location lLocation, int nFaction, float fAnimationSpeed = 1.0);

/// @brief TRUE when this build of the plugin has NWNX_Risenholm_CreateAfterimageGhost. An older build
/// logs an error for the call and gives 0, so ask once a module load and keep the answer.
int NWNX_Risenholm_GetAfterimageGhostsSupported();

/// @brief oCreature as ObjectToJson(oCreature, TRUE) saves it, less its backpack, its locals, and its own
/// SQLite database, which are set aside for the save and put back: every effect and every equipped item
/// are kept. Far cheaper than ObjectToJson for a creature carrying a lot, since that saves every item it
/// carries. Made for Shadow Step's clone (pw_sp_shadowstep).
/// @param oCreature The creature to save.
/// @return Its JSON, or JsonNull() if oCreature is not a creature.
json NWNX_Risenholm_CreatureToCloneJson(object oCreature);

/// @brief TRUE when this build of the plugin has NWNX_Risenholm_CreatureToCloneJson. An older build
/// logs an error for the call and gives 0, so ask once a module load and keep the answer.
int NWNX_Risenholm_GetCloneJsonSupported();

/// @brief Show an afterimage of oCreature at lLocation swinging once at oTarget, as a ghost: built as
/// NWNX_Risenholm_CreateAfterimage builds its clone, and looking the same (it also takes the head
/// oCreature is drawn with), but in no area and in none of the AI's lists. Nothing perceives it,
/// no script that walks an area finds it, and it runs no script and no combat round of its own. It
/// is written straight to the players who are being shown oCreature, with one swing that misses,
/// and is taken away after fLifetime seconds. Uses the snapshot from
/// NWNX_Risenholm_PrepareAfterimage when it is for this creature.
/// @note A ghost does not walk: put it within reach of oTarget. None is made, and OBJECT_INVALID
/// returned, for a creature holding a ranged weapon.
/// @param oCreature The creature to show an image of.
/// @param lLocation Where the ghost stands. It faces oTarget, or the location's facing with none.
/// @param oTarget What it swings at.
/// @param nFaction The ENGINE faction id (STANDARD_FACTION_* + 1).
/// @param fAnimationSpeed OBJECT_VISUAL_TRANSFORM_ANIMATION_SPEED for the ghost; 1.0 leaves it alone.
/// @param fLifetime Seconds it stays after its swing starts, up to 10.
/// @param nSwingMs The swing's length in milliseconds, before fAnimationSpeed.
/// @param nReaction What oTarget is shown doing as the swing comes in: an engine animation number,
/// 1 (ready) for nothing, 11 for a dodge, 12 for a parry. Shown only: the target's round goes on.
/// @param fSwingDelay Seconds it stands at the ready before it swings, up to 5; 0 swings at once.
/// @return The ghost, which a script has no use for but to test, or OBJECT_INVALID.
object NWNX_Risenholm_CreateAfterimageGhost(object oCreature, location lLocation, object oTarget, int nFaction, float fAnimationSpeed = 1.0, float fLifetime = 1.0, int nSwingMs = 1000, int nReaction = 1, float fSwingDelay = 0.0);

/// @brief Stop or allow oCreature running, as NWNX_Player_SetAlwaysWalk does.
/// @note Use this and NOT NWNX_Player_SetAlwaysWalk. Both drive the same engine flag, but the
/// Player version clears it without noticing the movement-limit effect that stealth mode, Slow
/// and encumbrance all hold it with, so turning it off while sneaking let the character run
/// while hidden. See the Forced walk section of Risenholm.cpp for the whole story.
/// @note Per-session, like the engine flag it sets: a character who logs out and back in is no
/// longer walking. pw_mod_enter re-pushes it from the PC local IS_FORCE_WALK_ON.
/// @param oCreature The creature.
/// @param bWalk TRUE to force walking, FALSE to hand the flag back to whatever else wants it.
void NWNX_Risenholm_SetAlwaysWalk(object oCreature, int bWalk = TRUE);

/// @brief Convert an unpacked effect back into an effect, as NWNX_Effect_PackEffect does.
/// @note Use this and NOT NWNX_Effect_PackEffect, which loses two effects on every call for an
/// effect with no links: it drops whichever link the struct marks as not valid without freeing
/// it, and an unpacked effect with no links carries two of them. About 675 bytes a call, and on
/// prod a quarter of the heap the server grew until it ran out of memory (2026-12-21). See the
/// PackEffect section of Risenholm.cpp. The fields and their order are NWNX_Effect's own.
/// @note On a plugin built before 2026-12-22 this calls NWNX_Effect's version, leak and all:
/// a call to a function the build lacks would give back an empty effect.
/// @param e The unpacked effect, from NWNX_Effect_UnpackEffect.
/// @return The effect.
effect NWNX_Risenholm_PackEffect(struct NWNX_EffectUnpacked e);

/// @brief Re-send the player-list entry of the player driving or owning oCreature to every client.
/// @note The entry names the player's own character, whatever they are driving, so that others do
/// not see the body they left as an NPC (Talk cursor, no Barter); their own client alone is told
/// what they drive. The plugin sees to that for every list the server sends, and sends their tells
/// from their own character, so this changes nothing others see. Call it after a possession all the
/// same: NWNX_Rename will not rename what a player drives until an entry has been sent since they
/// took it.
/// @param oCreature The PC body, or the creature its player is driving.
void NWNX_Risenholm_RefreshPlayerListEntry(object oCreature);

/// @brief Show the player behind oCreature under a new name on the player list, keeping the old one.
/// @note For a disguise going on or off. sNewName joins every player's list at once, with the
/// client's join line, and sOldName stays, with sOldPortrait, until RemovePlayerListGhost takes it
/// off with the leave line, so the two names are not seen to swap. Tells to sNewName reach the
/// player, and tells to the listed sOldName reach no one. DMs see the true list throughout. Call after the name has changed.
/// @param oCreature The PC body, or the creature its player is driving.
/// @param sOldName The name the player went by.
/// @param sOldPortrait The portrait resref they had under it.
/// @param sNewName The name they go by now.
/// @param bToOwn TRUE if sNewName is their character's own (no disguise).
/// @return The old name's row, for RemovePlayerListGhost, or -1 if nothing changed.
int NWNX_Risenholm_SwapPlayerListIdentity(object oCreature, string sOldName, string sOldPortrait, string sNewName, int bToOwn);

/// @brief Take a name left by SwapPlayerListIdentity off the player list, with the leave line.
/// @note Nothing if it has gone already: the player went back to it, or left.
/// @param nListId What SwapPlayerListIdentity returned.
void NWNX_Risenholm_RemovePlayerListGhost(int nListId);

/// @brief Whose inventory oPlayer's other-inventory panel is showing.
/// @note The panel NWNX_Player_OpenInventory opens on another creature. For a non-DM it is
/// read-only unless the owner is their own body or one of their associates: the plugin stops the
/// engine acting on it, which it otherwise would for any owner at all (see the plugin README).
/// @param oPlayer The player.
/// @return The owner, or OBJECT_INVALID if the panel is closed.
object NWNX_Risenholm_GetOtherInventoryOwner(object oPlayer);

/// @brief Keep oItem, which oOwner is carrying, out of oViewer's view of oOwner's inventory.
/// @note Covers the other-inventory panel's backpack and any bag opened inside it, never barter.
/// Registering against a different owner drops what was registered for the previous one.
/// @param oViewer The player looking.
/// @param oOwner The creature whose inventory they are looking at.
/// @param oItem The item to leave out.
void NWNX_Risenholm_ConcealItemFromViewer(object oViewer, object oOwner, object oItem);

/// @brief Drop everything registered as concealed from oViewer.
/// @param oViewer The player looking.
void NWNX_Risenholm_ClearConcealedItems(object oViewer);

/// @brief Whether oItem is registered as concealed from oViewer.
/// @param oViewer The player looking.
/// @param oItem The item.
/// @return TRUE if registered, FALSE otherwise -- including on a plugin build without concealment.
int NWNX_Risenholm_GetIsItemConcealedFrom(object oViewer, object oItem);

/// @brief Show oPlayer oCreature playing nAnimation at fSpeed for fDuration seconds, whatever it is
/// really doing; everyone else sees what it really does (a pickpocket's steal, shown to the thief and
/// to a victim who notices it). A second call for the pair replaces the first.
/// @param oPlayer The player to show it to (the creature's own player sees their own character this way too).
/// @param oCreature The creature.
/// @param nAnimation An ANIMATION_* constant, as PlayAnimation takes.
/// @param fSpeed The animation's speed, 1.0 as made.
/// @param fDuration Seconds to show it for; 0 or less takes an override off at once.
void NWNX_Risenholm_PlayAnimationForPlayer(object oPlayer, object oCreature, int nAnimation, float fSpeed, float fDuration);

/// @brief Whether an animation played by NWNX_Risenholm_PlayAnimationForPlayer is showing to oPlayer.
/// @return TRUE if so, FALSE otherwise -- including on a plugin build without them.
int NWNX_Risenholm_GetIsPlayingAnimationForPlayer(object oPlayer, object oCreature);

/// @brief Hide a duration visual effect on oObject from oPlayer alone, for a while.
/// @note Everyone else goes on seeing it. Hides the row however many times it is on oObject, and
/// whatever its transform; the effect itself is untouched and comes back to oPlayer, as it is, in
/// their next object update once the hide runs out.
/// @param oPlayer The player not to see it.
/// @param oObject The object it is on.
/// @param nVisualEffect The visualeffects.2da row.
/// @param fDuration Seconds to hide it for; 0 or less shows it again at once.
/// @return TRUE, or FALSE on a plugin build without it.
int NWNX_Risenholm_HideVisualEffectFromPlayer(object oPlayer, object oObject, int nVisualEffect, float fDuration);

/// @brief Draw some duration visual effects on oObject with other rows, for every player.
/// @note Each visualeffects.2da row from nFirst to nLast on it is sent as the row nShift further
/// on. The effects keep their own rows, so scripts and the engine find and remove them as ever, and
/// one applied later is shifted too. Held by object id until changed, through a relog and not a
/// restart. One range an object: a second call replaces the first.
/// @param oObject The object.
/// @param nFirst The first row to shift.
/// @param nLast The last.
/// @param nShift How much to add to each; 0 draws them with their own rows again.
/// @return TRUE, or FALSE on a plugin build without it.
int NWNX_Risenholm_ShiftVisualEffects(object oObject, int nFirst, int nLast, int nShift);

/// @brief Show oObject to oPlayer alone facing another way, for a while.
/// @note Everyone else sees it facing as it really does, and so does oPlayer again, in their next
/// object update, once the override runs out. The client turns to a new facing as it does for
/// SetFacing.
/// @param oPlayer The player to see it.
/// @param oObject The object, usually a creature.
/// @param fFacing The facing to show, in degrees, as SetFacing takes it.
/// @param fDuration Seconds to show it for; 0 or less shows its real facing again at once.
/// @return TRUE, or FALSE on a plugin build without it.
int NWNX_Risenholm_SetFacingForPlayer(object oPlayer, object oObject, float fFacing, float fDuration);

/// @brief Make oObject usable, or not, for oPlayer alone, until cleared.
/// @note Replaces NWNX_Player_SetPlaceableUsable, which only sends the client one message: a player who
/// walked out of sight of the placeable and came back was sent its real flag again. This holds however
/// often they come and go, and through a relog, but not a server restart. An object that is not usable
/// neither highlights nor takes clicks. The client is told in the player's next object update.
/// @param oPlayer The player.
/// @param oObject The object, usually a placeable.
/// @param nUsable TRUE or FALSE, or -1 to go back to the object's own flag.
/// @return TRUE, or FALSE on a plugin build without it.
int NWNX_Risenholm_SetUsableForPlayer(object oPlayer, object oObject, int nUsable);

/// @brief Set the damage bonus limit for the running module, past the 255 SetDamageBonusLimit allows.
/// @note The engine clamps the PHYSICAL damage bonus from effects to this limit, summed across
/// every effect (CNWSCreatureStats::GetDamageRoll); elemental types are never clamped. The script
/// command only accepts 0-255, the range of the DamageBonusLimit server setting; this writes the same
/// module override the engine reads, without that range check. Lasts until the module unloads.
/// @param nLimit The new limit, 0 or more.
void NWNX_Risenholm_SetDamageBonusLimit(int nLimit);

/// @brief Switch the engine's own Cleave off, so the module queues each one with DoCleaveAttack.
/// @note The engine decides on a Cleave when it resolves an attack, from the damage as first
/// rolled, before the attack and damage scripts change it. Covers this plugin's ranged Cleave too.
/// Lasts until the module unloads.
/// @param bScripted TRUE to switch the engine's Cleave off, FALSE to give it back.
void NWNX_Risenholm_SetScriptedCleave(int bScripted);

/// @brief Queue a Cleave or Great Cleave for oCreature, as the engine does after a killing blow.
/// @note The engine's own rules: fewer than 50 attacks in the round, Great Cleave without limit,
/// plain Cleave once a round; the new target is the engine's GetNewCombatTarget, never oKilled.
/// @param oCreature The creature that struck the killing blow.
/// @param oKilled The creature it killed.
/// @return TRUE if a Cleave was queued.
int NWNX_Risenholm_DoCleaveAttack(object oCreature, object oKilled);

/// @brief Copy out every level oCreature has taken, as the engine stores them, for RestoreLevelHistory.
/// @note Take this BEFORE deleveling: LevelDown deletes each level's record, and the .bic only ever
/// holds the levels a character currently has. The result is
/// {"levels": [{class, hitdie, ability, epic, skillpoints, skills[], feats[], known[10][], unknown[10][]}, ...],
///  "classes": [{class, domain1, domain2, school}, ...]}, level 1 first.
/// @param oCreature The creature.
/// @return The history, with empty arrays for an invalid creature.
json NWNX_Risenholm_GetLevelHistory(object oCreature);

/// @brief Give oCreature back the levels in jHistory above its current one, with no level-up dialog.
/// @note Each level is re-applied exactly as stored, including everything OnPlayerLevelUp did to it,
/// and OnPlayerLevelUp does NOT fire again. XP is set to nXP without feedback, and levels are restored
/// only as far as nXP pays for (and the module's level cap allows), so the client is never offered a
/// level-up for them. Refuses, changing nothing, if the levels oCreature still has are not the
/// history's own class for class, or if the history is malformed.
/// @param oCreature The creature.
/// @param jHistory A result of NWNX_Risenholm_GetLevelHistory.
/// @param nXP The creature's XP afterwards.
/// @return The number of levels restored, or -1 if refused.
int NWNX_Risenholm_RestoreLevelHistory(object oCreature, json jHistory, int nXP);

/// @brief Replace the spells oCreature's level nLevel records as picked and as given up there.
/// @note Changes the level's record only, the "known" and "unknown" of GetLevelHistory: a
/// level-down takes the picked spells out of the spellbook and puts the given-up ones back, and
/// the .bic saves both with the level. The spellbook itself is changed with
/// NWNX_Creature_AddKnownSpell and RemoveKnownSpell. Refuses, changing nothing, if any list is
/// malformed.
/// @param oCreature The creature.
/// @param nLevel The character level, 1 for the first.
/// @param jKnown Ten arrays of spell ids picked, for spell levels 0 to 9.
/// @param jUnknown Ten arrays of spell ids given up, for spell levels 0 to 9.
/// @return TRUE if the record was replaced.
int NWNX_Risenholm_SetLevelKnownSpells(object oCreature, int nLevel, json jKnown, json jUnknown);

/// @brief The body of the request the RPC listener is running this script for.
/// @note The plugin's listener (NWNX_RISENHOLM_RPC_PORT) runs pw_rpc_<name> for
/// a request to /rpc/<name>, with the module as OBJECT_SELF, at the top of the
/// next server frame. See "RPC" in Risenholm.cpp and the plugin README.
/// @return The body as it was sent, or "" when no request is being handled.
string NWNX_Risenholm_GetRpcRequest();

/// @brief Set the answer to the request this script is running for. The
/// listener sends it back as the reply's body, as application/json.
/// @note A request whose script sets no answer is replied to with a 500. Does
/// nothing outside an RPC script.
/// @param sResponse The reply body. Pass JsonDump output: it is pure ASCII,
/// whatever the strings inside hold.
void NWNX_Risenholm_SetRpcResponse(string sResponse);

/// @brief Shift oObject's live health rows in damagelevels.2da by nBase.
/// @note The server picks the health line's row: 0-4 from the HP fraction, 5 when
/// dead. With a base set, rows 0-4 are sent as nBase + 0-4 instead, so the health
/// text still tracks HP from a block of rows the caller owns. Dead, and anything
/// NWNX_Creature_OverrideDamageLevel sets, pass through. Observers see the change
/// on their next object update. Not saved; set it again at login.
/// @param oObject The creature.
/// @param nBase The first row of a five-row block, at most 251; 0 or less removes it.
void NWNX_Risenholm_SetDamageLevelBase(object oObject, int nBase);

/// @brief Give oViewer alone a text bubble override on oObject, as SetObjectTextBubbleOverride
/// gives everyone one: the mouse-over and TAB bubble's text replaced, prefixed, or followed.
/// @note oViewer may be a player's own character or the creature they are controlling. A viewer
/// with no override of their own sees oObject's ordinary one. Reaches the viewer on their next
/// object update, and an open bubble redraws. Held by object id and not saved; an entry outlives
/// a logout until NWNX_Risenholm_ClearTextBubbleOverrides.
/// @param oObject The creature, item, or usable placeable.
/// @param oViewer The player who sees it.
/// @param nMode An OBJECT_UI_TEXT_BUBBLE_OVERRIDE_* constant; _NONE removes oViewer's override.
/// @param sText The text, taken as it is: colour codes and newlines work, TLK tokens do not.
void NWNX_Risenholm_SetTextBubbleOverrideFor(object oObject, object oViewer, int nMode, string sText);

/// @brief The text of oViewer's own text bubble override on oObject, "" for none.
/// @note An older plugin returns "" for everything, which is how pw_inc_hoverres tells.
string NWNX_Risenholm_GetTextBubbleOverrideFor(object oObject, object oViewer);

/// @brief Remove every per-viewer text bubble override on oObject, and every one oObject sees.
void NWNX_Risenholm_ClearTextBubbleOverrides(object oObject);

/// @brief Show oPlayer alone a looping visual effect on oTarget, as NWNX_Player_ApplyLoopingVisualEffectToObject
/// does: a toggle, so a second call with the same effect takes it off, and a negative nVisualEffect takes
/// them all off. Kept in oTarget's NWNX storage as that one keeps its own, but found without a search of
/// every object in every update (the plugin's README, "Per-player overrides"). Call these through
/// pw_inc_plrovr, which falls back to NWNX_Player's on an older plugin.
void NWNX_Risenholm_ApplyLoopingVisualEffectToObject(object oPlayer, object oTarget, int nVisualEffect);

/// @brief As NWNX_Player_SetObjectUiDiscoveryMaskOverride. A negative nMask takes the override off.
void NWNX_Risenholm_SetObjectUiDiscoveryMaskOverride(object oPlayer, object oObject, int nMask);

/// @brief As NWNX_Player_SetObjectMouseCursorOverride. A negative nCursor takes the override off.
void NWNX_Risenholm_SetObjectMouseCursorOverride(object oPlayer, object oObject, int nCursor);

/// @brief As NWNX_Player_SetObjectHiliteColorOverride: nColour is 0xRRGGBB, and a negative one takes the
/// override off.
void NWNX_Risenholm_SetObjectHiliteColorOverride(object oPlayer, object oObject, int nColour);

/// @brief TRUE when this build of the plugin has the four per-player overrides above. An older build logs
/// an error for the call and gives 0, so ask once a module load and keep the answer.
int NWNX_Risenholm_GetPlayerOverridesSupported();

/// @brief Set oStore's markup, as NWNX_Store_SetMarkUp does, but up to 30000.
/// @note Use this and NOT NWNX_Store_SetMarkUp, which refuses anything above 1000, throwing and
/// leaving the store at its old markup. The engine itself takes up to 32767 less the customer's
/// adjustment; see the plugin README.
/// @param oStore The store.
/// @param nMarkUp The markup in percent, 1 to 30000.
void NWNX_Risenholm_SetStoreMarkUp(object oStore, int nMarkUp);

/// @brief Drop the "Damage Immunity absorbs" messages the engine has queued on one of
/// oAttacker's attacks, for the damage types in nDamageTypes.
/// @note Call it from the NWNX_Damage attack event, for a damage type whose number the script
/// has replaced (Energy Affinity). The engine works out a weapon hit's immunity before the
/// event and queues the message on the attack, to go out when the blow lands or the bolt
/// arrives, so it would report an amount the script has since overridden. Other messages on
/// the attack, and immunity messages for other damage types, are kept.
/// @param oAttacker The attacker.
/// @param nAttackNumber The attack, as the attack event data gives it (iAttackNumber, 1-based).
/// @param nDamageTypes DAMAGE_TYPE_* flags, ORed together.
void NWNX_Risenholm_RemoveAttackImmunityFeedback(object oAttacker, int nAttackNumber, int nDamageTypes);

/// @brief Get how much damage the target's damage immunity, resistance, and reduction took off
/// one of oAttacker's weapon hits, all three together.
/// @note Call it from the NWNX_Damage attack event, and before
/// NWNX_Risenholm_RemoveAttackImmunityFeedback: the engine works these out before the event,
/// and the amounts are read from the "absorbs" messages it queues on the attack. Vulnerability
/// is not among them. 0 on a build without this function.
/// @param oAttacker The attacker.
/// @param nAttackNumber The attack, as the attack event data gives it (iAttackNumber, 1-based).
/// @return The damage taken off, summed over every damage type.
int NWNX_Risenholm_GetAttackAbsorbed(object oAttacker, int nAttackNumber);

/// @brief Name the placeable appearances that shelter from the rain, so that an area learns
/// when one is put in it or taken out.
/// @note From then on, whenever a placeable whose appearance is one of these is added to an
/// area or removed from one (made, destroyed, or loaded with the area), the area's int local
/// SHELTER_LIVE_DIRTY is set to 1. Nothing else tells a script that a placeable has come or
/// gone, and pw_inc_shslots keeps each area's placeable shelters until it is told.
/// @param sRows The placeables.2da rows, separated by commas. Replaces any given before.
void NWNX_Risenholm_SetShelterAppearances(string sRows);

/// @brief Queue a spell cast as NWNX_Creature_AddCastSpellActions does, with data that goes
/// with this cast and no other, for NWNX_Risenholm_GetCastData to read wherever the cast is
/// dealt with: its input event, the events run while it casts, and the spell's own script.
/// @note The engine keeps nothing that is a cast's own in all of those places. In the spell's
/// script even GetMetaMagicFeat, GetLastSpellCastClass, and the domain level may be a later
/// cast's: the script runs on an event after the projectile's flight, and only the spell,
/// target, item, and feat are put back for it. Creature casters only; item casts and the
/// scripts of an area of effect the spell leaves read "".
/// @param sCastData The data, JSON by convention. "" queues with none, except that a cast
/// queued inside another cast's input event, by the same creature, takes that cast's: it is
/// a script putting another cast in its place (the Polarized re-queue).
/// @return As NWNX_Creature_AddCastSpellActions: TRUE if the cast was queued.
int NWNX_Risenholm_AddCastSpellActions(object oCreature, object oTarget, vector vTargetLocation, int nSpellID, int nMultiClass, int nMetaMagic = METAMAGIC_NONE, int nDomainLevel = 0, int nProjectilePathType = PROJECTILE_PATH_TYPE_DEFAULT, int bInstant = FALSE, int bClearActions = FALSE, int bAddToFront = FALSE, string sCastData = "");

/// @brief Get the data the cast now being dealt with was queued with
/// (NWNX_Risenholm_AddCastSpellActions), or was given since (NWNX_Risenholm_SetCastData).
/// @note Answers in NWNX_ON_INPUT_CAST_SPELL_*, NWNX_ON_DECREMENT_SPELL_COUNT_*, and
/// NWNX_ON_CAST_SPELL_* for a creature's cast, and in the spell's script and whatever that
/// runs with ExecuteScript (the spellhook). "" anywhere else, after a DelayCommand, and on
/// a build without this function.
/// @return The data, or "" if the cast has none.
string NWNX_Risenholm_GetCastData();

/// @brief Replace the data of the cast now being dealt with, for every stage after this one.
/// @note From the same places as NWNX_Risenholm_GetCastData. From a cast's input event it is
/// the data the cast is queued with, so a player's own cast can be given some.
/// @param sCastData The data, JSON by convention.
void NWNX_Risenholm_SetCastData(string sCastData);

/// @}

void NWNX_Risenholm_SetPCLikeStatus(object oSourcePC, object oTargetPC, int bNewAttitude, int bSetReciprocal=TRUE)
{
    NWNXPushInt(bSetReciprocal);
    NWNXPushInt(bNewAttitude);
    NWNXPushObject(oTargetPC);
    NWNXPushObject(oSourcePC);

    NWNXCall(NWNX_Risenholm, "SetPCLikeStatus");
}

void NWNX_Risenholm_ForceUpdateMageArmorStats(object oCreature)
{
    NWNXPushObject(oCreature);
    NWNXCall(NWNX_Risenholm, "ForceUpdateMageArmorStats");
}

int NWNX_Risenholm_TrimAILists()
{
    NWNXCall(NWNX_Risenholm, "TrimAILists");
    return NWNXPopInt();
}

int NWNX_Risenholm_GetHasEffectByTag(object oObject, string sTag)
{
    NWNXPushString(sTag);
    NWNXPushObject(oObject);
    NWNXCall(NWNX_Risenholm, "GetHasEffectByTag");
    return NWNXPopInt();
}

int NWNX_Risenholm_GetHasEffectWithStringParam(object oObject, int nIndex, string sValue)
{
    NWNXPushString(sValue);
    NWNXPushInt(nIndex);
    NWNXPushObject(oObject);
    NWNXCall(NWNX_Risenholm, "GetHasEffectWithStringParam");
    return NWNXPopInt();
}

int NWNX_Risenholm_RemoveEffectsByTag(object oObject, string sTag)
{
    NWNXPushString(sTag);
    NWNXPushObject(oObject);
    NWNXCall(NWNX_Risenholm, "RemoveEffectsByTag");
    return NWNXPopInt();
}

int NWNX_Risenholm_GetIsDMManifested(object oCreature)
{
    NWNXPushObject(oCreature);
    NWNXCall(NWNX_Risenholm, "GetIsDMManifested");
    return NWNXPopInt();
}

int NWNX_Risenholm_SetResourceOverride(object oPlayer, int nResType, string sOld, string sNew = "")
{
    NWNXPushString(sNew);
    NWNXPushString(sOld);
    NWNXPushInt(nResType);
    NWNXPushObject(oPlayer);
    NWNXCall(NWNX_Risenholm, "SetResourceOverride");
    return NWNXPopInt();
}

int NWNX_Risenholm_SetPhenoType(object oCreature, int nPheno)
{
    NWNXPushInt(nPheno);
    NWNXPushObject(oCreature);
    NWNXCall(NWNX_Risenholm, "SetPhenoType");
    return NWNXPopInt();
}

int NWNX_Risenholm_SetDisplayedHead(object oCreature, int nHead)
{
    NWNXPushInt(nHead);
    NWNXPushObject(oCreature);
    NWNXCall(NWNX_Risenholm, "SetDisplayedHead");
    return NWNXPopInt();
}

int NWNX_Risenholm_GetDisplayedHead(object oCreature)
{
    NWNXPushObject(oCreature);
    NWNXCall(NWNX_Risenholm, "GetDisplayedHead");
    return NWNXPopInt();
}

int NWNX_Risenholm_SetCombatLogScope(object oPlayer, int nMessage, int nScope)
{
    NWNXPushInt(nScope);
    NWNXPushInt(nMessage);
    NWNXPushObject(oPlayer);
    NWNXCall(NWNX_Risenholm, "SetCombatLogScope");
    return NWNXPopInt();
}

int NWNX_Risenholm_GetCombatLogScope(object oPlayer, int nMessage)
{
    NWNXPushInt(nMessage);
    NWNXPushObject(oPlayer);
    NWNXCall(NWNX_Risenholm, "GetCombatLogScope");
    return NWNXPopInt();
}

int NWNX_Risenholm_SetPerceptionRange(object oCreature, int nRange)
{
    NWNXPushInt(nRange);
    NWNXPushObject(oCreature);
    NWNXCall(NWNX_Risenholm, "SetPerceptionRange");
    return NWNXPopInt();
}

int NWNX_Risenholm_GetPerceptionRange(object oCreature)
{
    NWNXPushObject(oCreature);
    NWNXCall(NWNX_Risenholm, "GetPerceptionRange");
    return NWNXPopInt();
}

void NWNX_Risenholm_SetFactionReputationLocked(int nFactionId, int bLocked = TRUE)
{
    NWNXPushInt(bLocked);
    NWNXPushInt(nFactionId);
    NWNXCall(NWNX_Risenholm, "SetFactionReputationLocked");
}

int NWNX_Risenholm_GetFactionReputationLocked(int nFactionId)
{
    NWNXPushInt(nFactionId);
    NWNXCall(NWNX_Risenholm, "GetFactionReputationLocked");
    return NWNXPopInt();
}

string NWNX_Risenholm_GetAnimationReplace(object oObject, string sOld)
{
    NWNXPushString(sOld);
    NWNXPushObject(oObject);
    NWNXCall(NWNX_Risenholm, "GetAnimationReplace");
    return NWNXPopString();
}

void NWNX_Risenholm_ForceAppearanceUpdate(object oCreature, int bFullObjectUpdate = FALSE)
{
    NWNXPushInt(bFullObjectUpdate);
    NWNXPushObject(oCreature);
    NWNXCall(NWNX_Risenholm, "ForceAppearanceUpdate");
}

void NWNX_Risenholm_RefreshBodyParts(object oCreature)
{
    NWNXPushObject(oCreature);
    NWNXCall(NWNX_Risenholm, "RefreshBodyParts");
}

void NWNX_Risenholm_SetUpdateTrace(object oObject, int bOn)
{
    NWNXPushInt(bOn);
    NWNXPushObject(oObject);
    NWNXCall(NWNX_Risenholm, "SetUpdateTrace");
}

void NWNX_Risenholm_FlushObjectUpdates(object oPlayer)
{
    NWNXPushObject(oPlayer);
    NWNXCall(NWNX_Risenholm, "FlushObjectUpdates");
}

int NWNX_Risenholm_SetObjectUpdateMessageLimit(int nLimit)
{
    NWNXPushInt(nLimit);
    NWNXCall(NWNX_Risenholm, "SetObjectUpdateMessageLimit");
    return NWNXPopInt();
}

int NWNX_Risenholm_Set2DACacheSize(int nUser, int nEngine = 0)
{
    NWNXPushInt(nEngine);
    NWNXPushInt(nUser);
    NWNXCall(NWNX_Risenholm, "Set2DACacheSize");
    return NWNXPopInt();
}

string NWNX_Risenholm_ExecuteCommand(string sCmd, string sArg1="", string sArg2="", string sArg3="", string sArg4="", string sArg5="", string sArg6="")
{
    NWNXPushString(sArg6);
    NWNXPushString(sArg5);
    NWNXPushString(sArg4);
    NWNXPushString(sArg3);
    NWNXPushString(sArg2);
    NWNXPushString(sArg1);
    NWNXPushString(sCmd);
    NWNXCall(NWNX_Risenholm, "ExecuteCommand");
    return NWNXPopString();
}

int NWNX_Risenholm_CheckForShutdownFile()
{
    NWNXCall(NWNX_Risenholm, "CheckForShutdownFile");
    return NWNXPopInt();
}

void NWNX_Risenholm_FixItemDestroySkipUseableState(object oItem)
{
    string sFunc = "FixItemDestroySkipUseableState";

    NWNXPushObject(oItem);
    NWNXCall(NWNX_Risenholm, sFunc);
}

int NWNX_Risenholm_UseItemInstant(object oCreature, object oItem, object oTarget)
{
    string sFunc = "UseItemInstant";

    NWNXPushObject(oTarget);
    NWNXPushObject(oItem);
    NWNXPushObject(oCreature);

    NWNXCall(NWNX_Risenholm, sFunc);
    return NWNXPopInt();
}

int NWNX_Risenholm_ApplyItemProperties(object oCreature, object oItem)
{
    NWNXPushObject(oItem);
    NWNXPushObject(oCreature);
    NWNXCall(NWNX_Risenholm, "ApplyItemProperties");
    return NWNXPopInt();
}

void NWNX_Risenholm_AddAttackOfOpportunity(object oCreature, object oTarget)
{
    string sFunc = "AddAttackOfOpportunity";

    NWNXPushObject(oTarget);
    NWNXPushObject(oCreature);

    NWNXCall(NWNX_Risenholm, sFunc);
}

void NWNX_Risenholm_ForceExamineWindow(object oPC, object oTarget)
{
    string sFunc = "ForceExamineWindow";

    NWNXPushObject(oTarget);
    NWNXPushObject(oPC);

    NWNXCall(NWNX_Risenholm, sFunc);
}

void NWNX_Risenholm_StartLevelUp(object oPlayer)
{
    NWNXPushObject(oPlayer);
    NWNXCall(NWNX_Risenholm, "StartLevelUp");
}

int NWNX_Risenholm_PrepareAfterimage(object oCreature)
{
    NWNXPushObject(oCreature);
    NWNXCall(NWNX_Risenholm, "PrepareAfterimage");
    return NWNXPopInt();
}

void NWNX_Risenholm_ReleaseAfterimage()
{
    NWNXCall(NWNX_Risenholm, "ReleaseAfterimage");
}

object NWNX_Risenholm_CreateAfterimage(object oCreature, location lLocation, int nFaction, float fAnimationSpeed = 1.0)
{
    vector vPosition = GetPositionFromLocation(lLocation);

    NWNXPushFloat(fAnimationSpeed);
    NWNXPushInt(nFaction);
    NWNXPushFloat(GetFacingFromLocation(lLocation));
    NWNXPushFloat(vPosition.z);
    NWNXPushFloat(vPosition.y);
    NWNXPushFloat(vPosition.x);
    NWNXPushObject(GetAreaFromLocation(lLocation));
    NWNXPushObject(oCreature);
    NWNXCall(NWNX_Risenholm, "CreateAfterimage");
    return NWNXPopObject();
}

int NWNX_Risenholm_GetAfterimageGhostsSupported()
{
    NWNXCall(NWNX_Risenholm, "GetAfterimageGhostsSupported");
    return NWNXPopInt();
}

json NWNX_Risenholm_CreatureToCloneJson(object oCreature)
{
    NWNXPushObject(oCreature);
    NWNXCall(NWNX_Risenholm, "CreatureToCloneJson");
    return NWNXPopJson();
}

int NWNX_Risenholm_GetCloneJsonSupported()
{
    NWNXCall(NWNX_Risenholm, "GetCloneJsonSupported");
    return NWNXPopInt();
}

object NWNX_Risenholm_CreateAfterimageGhost(object oCreature, location lLocation, object oTarget, int nFaction, float fAnimationSpeed = 1.0, float fLifetime = 1.0, int nSwingMs = 1000, int nReaction = 1, float fSwingDelay = 0.0)
{
    vector vPosition = GetPositionFromLocation(lLocation);

    NWNXPushFloat(fSwingDelay);
    NWNXPushInt(nReaction);
    NWNXPushInt(nSwingMs);
    NWNXPushFloat(fLifetime);
    NWNXPushFloat(fAnimationSpeed);
    NWNXPushInt(nFaction);
    NWNXPushObject(oTarget);
    NWNXPushFloat(GetFacingFromLocation(lLocation));
    NWNXPushFloat(vPosition.z);
    NWNXPushFloat(vPosition.y);
    NWNXPushFloat(vPosition.x);
    NWNXPushObject(GetAreaFromLocation(lLocation));
    NWNXPushObject(oCreature);
    NWNXCall(NWNX_Risenholm, "CreateAfterimageGhost");
    return NWNXPopObject();
}

void NWNX_Risenholm_SetAlwaysWalk(object oCreature, int bWalk = TRUE)
{
    NWNXPushInt(bWalk);
    NWNXPushObject(oCreature);
    NWNXCall(NWNX_Risenholm, "SetAlwaysWalk");
}

effect NWNX_Risenholm_PackEffect(struct NWNX_EffectUnpacked e)
{
    // 1 where the plugin has it, 2 where it is an older build. Asked before
    // anything is pushed, since the question is an NWNX call of its own.
    object oModule = GetModule();
    int nLive      = GetLocalInt(oModule, "NWNX_RISENHOLM_PACKEFFECT");

    if (nLive == 0)
    {
        NWNXCall(NWNX_Risenholm, "GetPackEffectSupported");
        nLive = NWNXPopInt() ? 1 : 2;

        SetLocalInt(oModule, "NWNX_RISENHOLM_PACKEFFECT", nLive);
        WriteTimestampedLogEntry("Effects packed without the leak: " + (nLive == 1 ? "on" : "off (older plugin)"));
    }

    __NWNX_Effect_ResolvePack(e);
    NWNXCall(nLive == 1 ? NWNX_Risenholm : NWNX_Effect, "PackEffect");
    return NWNXPopEffect();
}

void NWNX_Risenholm_RefreshPlayerListEntry(object oCreature)
{
    NWNXPushObject(oCreature);
    NWNXCall(NWNX_Risenholm, "RefreshPlayerListEntry");
}

int NWNX_Risenholm_SwapPlayerListIdentity(object oCreature, string sOldName, string sOldPortrait, string sNewName, int bToOwn)
{
    NWNXPushInt(bToOwn);
    NWNXPushString(sNewName);
    NWNXPushString(sOldPortrait);
    NWNXPushString(sOldName);
    NWNXPushObject(oCreature);
    NWNXCall(NWNX_Risenholm, "SwapPlayerListIdentity");
    return NWNXPopInt();
}

void NWNX_Risenholm_RemovePlayerListGhost(int nListId)
{
    NWNXPushInt(nListId);
    NWNXCall(NWNX_Risenholm, "RemovePlayerListGhost");
}

object NWNX_Risenholm_GetOtherInventoryOwner(object oPlayer)
{
    NWNXPushObject(oPlayer);
    NWNXCall(NWNX_Risenholm, "GetOtherInventoryOwner");
    return NWNXPopObject();
}

void NWNX_Risenholm_ConcealItemFromViewer(object oViewer, object oOwner, object oItem)
{
    NWNXPushObject(oItem);
    NWNXPushObject(oOwner);
    NWNXPushObject(oViewer);
    NWNXCall(NWNX_Risenholm, "ConcealItemFromViewer");
}

void NWNX_Risenholm_ClearConcealedItems(object oViewer)
{
    NWNXPushObject(oViewer);
    NWNXCall(NWNX_Risenholm, "ClearConcealedItems");
}

int NWNX_Risenholm_GetIsItemConcealedFrom(object oViewer, object oItem)
{
    NWNXPushObject(oItem);
    NWNXPushObject(oViewer);
    NWNXCall(NWNX_Risenholm, "GetIsItemConcealedFrom");
    return NWNXPopInt();
}

void NWNX_Risenholm_PlayAnimationForPlayer(object oPlayer, object oCreature, int nAnimation, float fSpeed, float fDuration)
{
    NWNXPushFloat(fDuration);
    NWNXPushFloat(fSpeed);
    NWNXPushInt(NWNX_Consts_TranslateNWScriptAnimation(nAnimation));
    NWNXPushObject(oCreature);
    NWNXPushObject(oPlayer);
    NWNXCall(NWNX_Risenholm, "PlayAnimationForPlayer");
}

int NWNX_Risenholm_GetIsPlayingAnimationForPlayer(object oPlayer, object oCreature)
{
    NWNXPushObject(oCreature);
    NWNXPushObject(oPlayer);
    NWNXCall(NWNX_Risenholm, "GetIsPlayingAnimationForPlayer");
    return NWNXPopInt();
}

int NWNX_Risenholm_HideVisualEffectFromPlayer(object oPlayer, object oObject, int nVisualEffect, float fDuration)
{
    NWNXPushFloat(fDuration);
    NWNXPushInt(nVisualEffect);
    NWNXPushObject(oObject);
    NWNXPushObject(oPlayer);
    NWNXCall(NWNX_Risenholm, "HideVisualEffectFromPlayer");
    return NWNXPopInt();
}

int NWNX_Risenholm_ShiftVisualEffects(object oObject, int nFirst, int nLast, int nShift)
{
    NWNXPushInt(nShift);
    NWNXPushInt(nLast);
    NWNXPushInt(nFirst);
    NWNXPushObject(oObject);
    NWNXCall(NWNX_Risenholm, "ShiftVisualEffects");
    return NWNXPopInt();
}

int NWNX_Risenholm_SetFacingForPlayer(object oPlayer, object oObject, float fFacing, float fDuration)
{
    NWNXPushFloat(fDuration);
    NWNXPushFloat(fFacing);
    NWNXPushObject(oObject);
    NWNXPushObject(oPlayer);
    NWNXCall(NWNX_Risenholm, "SetFacingForPlayer");
    return NWNXPopInt();
}

int NWNX_Risenholm_SetUsableForPlayer(object oPlayer, object oObject, int nUsable)
{
    NWNXPushInt(nUsable);
    NWNXPushObject(oObject);
    NWNXPushObject(oPlayer);
    NWNXCall(NWNX_Risenholm, "SetUsableForPlayer");
    return NWNXPopInt();
}

void NWNX_Risenholm_SetDamageBonusLimit(int nLimit)
{
    NWNXPushInt(nLimit);
    NWNXCall(NWNX_Risenholm, "SetDamageBonusLimit");
}

void NWNX_Risenholm_SetScriptedCleave(int bScripted)
{
    NWNXPushInt(bScripted);
    NWNXCall(NWNX_Risenholm, "SetScriptedCleave");
}

int NWNX_Risenholm_DoCleaveAttack(object oCreature, object oKilled)
{
    NWNXPushObject(oKilled);
    NWNXPushObject(oCreature);
    NWNXCall(NWNX_Risenholm, "DoCleaveAttack");
    return NWNXPopInt();
}

json NWNX_Risenholm_GetLevelHistory(object oCreature)
{
    NWNXPushObject(oCreature);
    NWNXCall(NWNX_Risenholm, "GetLevelHistory");
    return NWNXPopJson();
}

int NWNX_Risenholm_RestoreLevelHistory(object oCreature, json jHistory, int nXP)
{
    NWNXPushInt(nXP);
    NWNXPushJson(jHistory);
    NWNXPushObject(oCreature);
    NWNXCall(NWNX_Risenholm, "RestoreLevelHistory");
    return NWNXPopInt();
}

int NWNX_Risenholm_SetLevelKnownSpells(object oCreature, int nLevel, json jKnown, json jUnknown)
{
    NWNXPushJson(jUnknown);
    NWNXPushJson(jKnown);
    NWNXPushInt(nLevel);
    NWNXPushObject(oCreature);
    NWNXCall(NWNX_Risenholm, "SetLevelKnownSpells");
    return NWNXPopInt();
}

string NWNX_Risenholm_GetRpcRequest()
{
    NWNXCall(NWNX_Risenholm, "GetRpcRequest");
    return NWNXPopString();
}

void NWNX_Risenholm_SetRpcResponse(string sResponse)
{
    NWNXPushString(sResponse);
    NWNXCall(NWNX_Risenholm, "SetRpcResponse");
}

void NWNX_Risenholm_SetDamageLevelBase(object oObject, int nBase)
{
    NWNXPushInt(nBase);
    NWNXPushObject(oObject);
    NWNXCall(NWNX_Risenholm, "SetDamageLevelBase");
}

void NWNX_Risenholm_SetTextBubbleOverrideFor(object oObject, object oViewer, int nMode, string sText)
{
    NWNXPushString(sText);
    NWNXPushInt(nMode);
    NWNXPushObject(oViewer);
    NWNXPushObject(oObject);
    NWNXCall(NWNX_Risenholm, "SetTextBubbleOverrideFor");
}

string NWNX_Risenholm_GetTextBubbleOverrideFor(object oObject, object oViewer)
{
    NWNXPushObject(oViewer);
    NWNXPushObject(oObject);
    NWNXCall(NWNX_Risenholm, "GetTextBubbleOverrideFor");
    return NWNXPopString();
}

void NWNX_Risenholm_ClearTextBubbleOverrides(object oObject)
{
    NWNXPushObject(oObject);
    NWNXCall(NWNX_Risenholm, "ClearTextBubbleOverrides");
}

void NWNX_Risenholm_SetStoreMarkUp(object oStore, int nMarkUp)
{
    NWNXPushInt(nMarkUp);
    NWNXPushObject(oStore);
    NWNXCall(NWNX_Risenholm, "SetStoreMarkUp");
}

void NWNX_Risenholm_RemoveAttackImmunityFeedback(object oAttacker, int nAttackNumber, int nDamageTypes)
{
    NWNXPushInt(nDamageTypes);
    NWNXPushInt(nAttackNumber);
    NWNXPushObject(oAttacker);
    NWNXCall(NWNX_Risenholm, "RemoveAttackImmunityFeedback");
}

int NWNX_Risenholm_GetAttackAbsorbed(object oAttacker, int nAttackNumber)
{
    NWNXPushInt(nAttackNumber);
    NWNXPushObject(oAttacker);
    NWNXCall(NWNX_Risenholm, "GetAttackAbsorbed");
    return NWNXPopInt();
}

void NWNX_Risenholm_SetShelterAppearances(string sRows)
{
    NWNXPushString(sRows);
    NWNXCall(NWNX_Risenholm, "SetShelterAppearances");
}

int NWNX_Risenholm_AddCastSpellActions(object oCreature, object oTarget, vector vTargetLocation, int nSpellID, int nMultiClass, int nMetaMagic = METAMAGIC_NONE, int nDomainLevel = 0, int nProjectilePathType = PROJECTILE_PATH_TYPE_DEFAULT, int bInstant = FALSE, int bClearActions = FALSE, int bAddToFront = FALSE, string sCastData = "")
{
    NWNXPushString(sCastData);
    NWNXPushInt(bAddToFront);
    NWNXPushInt(bClearActions);
    NWNXPushInt(bInstant);
    NWNXPushInt(nProjectilePathType);
    NWNXPushInt(nDomainLevel);
    NWNXPushInt(nMetaMagic);
    NWNXPushInt(nMultiClass);
    NWNXPushInt(nSpellID);
    NWNXPushVector(vTargetLocation);
    NWNXPushObject(oTarget);
    NWNXPushObject(oCreature);
    NWNXCall(NWNX_Risenholm, "AddCastSpellActions");
    return NWNXPopInt();
}

string NWNX_Risenholm_GetCastData()
{
    NWNXCall(NWNX_Risenholm, "GetCastData");
    return NWNXPopString();
}

void NWNX_Risenholm_SetCastData(string sCastData)
{
    NWNXPushString(sCastData);
    NWNXCall(NWNX_Risenholm, "SetCastData");
}

void NWNX_Risenholm_ApplyLoopingVisualEffectToObject(object oPlayer, object oTarget, int nVisualEffect)
{
    NWNXPushInt(nVisualEffect);
    NWNXPushObject(oTarget);
    NWNXPushObject(oPlayer);
    NWNXCall(NWNX_Risenholm, "ApplyLoopingVisualEffectToObject");
}

void NWNX_Risenholm_SetObjectUiDiscoveryMaskOverride(object oPlayer, object oObject, int nMask)
{
    NWNXPushInt(nMask);
    NWNXPushObject(oObject);
    NWNXPushObject(oPlayer);
    NWNXCall(NWNX_Risenholm, "SetObjectUiDiscoveryMaskOverride");
}

void NWNX_Risenholm_SetObjectMouseCursorOverride(object oPlayer, object oObject, int nCursor)
{
    NWNXPushInt(nCursor);
    NWNXPushObject(oObject);
    NWNXPushObject(oPlayer);
    NWNXCall(NWNX_Risenholm, "SetObjectMouseCursorOverride");
}

void NWNX_Risenholm_SetObjectHiliteColorOverride(object oPlayer, object oObject, int nColour)
{
    NWNXPushInt(nColour);
    NWNXPushObject(oObject);
    NWNXPushObject(oPlayer);
    NWNXCall(NWNX_Risenholm, "SetObjectHiliteColorOverride");
}

int NWNX_Risenholm_GetPlayerOverridesSupported()
{
    NWNXCall(NWNX_Risenholm, "GetPlayerOverridesSupported");
    return NWNXPopInt();
}

int NWNX_Risenholm_ExtendEffectsByTag(object oObject, string sTag, float fDuration)
{
    NWNXPushFloat(fDuration);
    NWNXPushString(sTag);
    NWNXPushObject(oObject);
    NWNXCall(NWNX_Risenholm, "ExtendEffectsByTag");
    return NWNXPopInt();
}

int NWNX_Risenholm_GetHasEffectByCreatorAndSpellId(object oObject, object oCreator, int nSpellId)
{
    NWNXPushInt(nSpellId);
    NWNXPushObject(oCreator);
    NWNXPushObject(oObject);
    NWNXCall(NWNX_Risenholm, "GetHasEffectByCreatorAndSpellId");
    return NWNXPopInt();
}

int NWNX_Risenholm_GetEffectCallsSupported()
{
    NWNXCall(NWNX_Risenholm, "GetEffectCallsSupported");
    return NWNXPopInt();
}
