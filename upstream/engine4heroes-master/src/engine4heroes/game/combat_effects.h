/***************************************************************************
 *   engine4heroes: https://github.com/ihhub/engine4heroes                 *
 *   Copyright (C) 2026                                                    *
 *                                                                         *
 *   This program is free software; you can redistribute it and/or modify  *
 *   it under the terms of the GNU General Public License as published by  *
 *   the Free Software Foundation; either version 2 of the License, or     *
 *   (at your option) any later version.                                   *
 *                                                                         *
 *   This program is distributed in the hope that it will be useful,       *
 *   but WITHOUT ANY WARRANTY; without even the implied warranty of        *
 *   MERCHANTABILITY or FITNESS FOR A PARTICULAR PURPOSE.  See the         *
 *   GNU General Public License for more details.                          *
 *                                                                         *
 *   You should have received a copy of the GNU General Public License     *
 *   along with this program; if not, write to the                         *
 *   Free Software Foundation, Inc.,                                       *
 *   59 Temple Place - Suite 330, Boston, MA  02111-1307, USA.             *
 ***************************************************************************/

#pragma once

#include <cstdint>

#include "combat_armies.h"
#include "combat_battlefield.h"

// Spell effects on a stack (COMBAT.md 18f, COMBAT_PLAN.md C10c): heroes4.exe keeps one slot per spell on each combat
// creature (FUN_005F0220) with a duration counted in the stack's own turns, makes it lose turns under Blind, Stun, Terror,
// Confusion, Wasp Swarm and Frozen (FUN_00567EF0 / FUN_005EF1A0), and tests who a spell can touch (FUN_005B3330) and whether
// it is resisted (FUN_00575DC0).
namespace CombatEffects
{
    // Spell ids (table.spells.h4d rows).
    constexpr int32_t ACID = 0;
    constexpr int32_t AGING = 1;
    constexpr int32_t BERSERK = 6;
    constexpr int32_t BIND_FLYER = 7;
    constexpr int32_t BIND = 9;
    constexpr int32_t BLESS = 0xA;
    constexpr int32_t BLIND = 0xB;
    constexpr int32_t BLOODLUST = 0xD;
    constexpr int32_t CANCELLATION = 0xF;
    constexpr int32_t DISPEL = 0x1B; // S5
    constexpr int32_t MANA = 0x4C; // S5
    constexpr int32_t CONFUSION = 0x15;
    constexpr int32_t COWARDICE = 0x16;
    constexpr int32_t CURSE = 0x17;
    constexpr int32_t DESPAIR = 0x19;
    constexpr int32_t DEFENDER = 0x1F;
    constexpr int32_t UNHOLY_SONG = 0x22;
    constexpr int32_t FORGETFULNESS = 0x2F;
    constexpr int32_t FORTUNE = 0x30;
    constexpr int32_t CHOKING_GAS = 0x32;
    constexpr int32_t HASTE = 0x37;
    constexpr int32_t SPIRITUAL_ARMOR = 0x3A;
    constexpr int32_t MISFORTUNE = 0x66;
    constexpr int32_t MORALE = 0x67;
    constexpr int32_t SPEED = 0x68;
    constexpr int32_t SLOW = 0x69;
    constexpr int32_t BLUR = 0x6D;
    constexpr int32_t PRAYER = 0x72;
    constexpr int32_t PRECISION = 0x73;
    constexpr int32_t DISRUPTING_RAY = 0x80;
    constexpr int32_t FATIGUE = 0x8D;
    constexpr int32_t SONG_OF_PEACE = 0x90;
    constexpr int32_t SORROW = 0x91;
    constexpr int32_t MIRTH = 0x94;
    constexpr int32_t STONE_SKIN = 0x97;
    // The "until the next battle" boosts a member brings (COMBAT.md 17a, "The boosts in battle") and their kin.
    constexpr int32_t PHANTOM_IMAGE = 0x12;
    constexpr int32_t DRAGON_STRENGTH = 0x21;
    constexpr int32_t FREEZING_ATTACK = 0x31;
    constexpr int32_t GIANT_STRENGTH = 0x33;
    constexpr int32_t GUARDIAN_ANGEL = 0x35;
    constexpr int32_t HEALTH_BOOST = 0x39;
    constexpr int32_t SPEED_POTION = 0x92;
    constexpr int32_t STRENGTH = 0x99;
    constexpr int32_t HYPNOTIZE = 0x3E;
    constexpr int32_t PANIC = 0x6B;
    constexpr int32_t CHARM = 0x8A;
    constexpr int32_t STONE_GAZE = 0x98;
    constexpr int32_t DEVOUR = 0xBE;
    constexpr int32_t REBIRTH = 0x81; // C10d: the phoenix's (t_rebirth_spell)
    constexpr int32_t REGENERATION = 0x83;
    // S4 (COMBAT.md 28d): the army spells with rules of their own in FUN_005B4A00.
    constexpr int32_t HOLY_SHOUT = 0x20;
    constexpr int32_t HOLY_WORD = 0x3D;
    constexpr int32_t PLAGUE = 0x6E;
    constexpr int32_t CHAOS_WARD = 0x75;
    constexpr int32_t DEATH_WARD = 0x76;
    // S4c (COMBAT.md 28f): the field spells.
    constexpr int32_t SANCTUARY = 0x89;
    constexpr int32_t ANTI_MAGIC = 0x03;
    constexpr int32_t MANA_FLARE = 0x4D;
    constexpr int32_t MAGIC_LEECH = 0x49;
    constexpr int32_t POWER_DRAIN = 0x71;
    constexpr int32_t NECROMANCY_WARD = 0x87;
    constexpr int32_t LIFE_DRAIN = 0x44;

    // The stack's alignment as the spells see it (its vtable +4: 0 life, 1 order, 2 death, 3 chaos, 4 nature, 5 might), -1 for a hero
    // (🟡 a hero's own alignment is not kept on the battlefield yet).
    int32_t alignment( const CombatArmies::Figure & figure );

    // C10f: a mantis binds `target` (FUN_005F4A60) - its earlier binding released, the Bind effect on the target; `release`
    // (FUN_005F49A0): the binder's link goes and its target loses Bind (when the binder moves, binds another or dies).
    void bind( CombatArmies::Armies & armies, size_t binder, size_t target );
    void release( CombatArmies::Armies & armies, size_t binder );
    constexpr int32_t POISON = 0x6F;
    constexpr int32_t STUN = 0x9A;
    constexpr int32_t WASP_SWARM = 0xAE;
    constexpr int32_t TERROR = 0xB4;
    constexpr int32_t WEAKNESS = 0xB9;
    constexpr int32_t FROZEN = 0xBA;

    // FUN_005F0220: put `spell` on the figure - for its set number of the stack's turns (+1 when it is the stack acting, so the
    // turn under way does not count), or the whole battle; again on a stack that has it, the duration starts over. C10e: its
    // opposite goes instead (Bless / Curse, Fortune / Misfortune, Sorrow / Mirth, Haste and Speed / Fatigue and Slow, ...);
    // Cancellation is not kept - it removes the stack's dispellable blessings.
    void add( CombatArmies::Figure & figure, int32_t spell, bool acting, int32_t power = 0 );

    // C10e (COMBAT.md 18g): what the effects make of the stack's numbers - FUN_005EE170's attack factors (Weakness, Aging x 0.75,
    // Bloodlust / Precision, Prayer x 1.25, Bind x 0.5, Unholy Song x 0.8, Choking Gas x 0.85), FUN_005F1ED0's defense factors
    // (Aging, Acid, Unholy Song, Disrupting Ray x 0.8, Choking Gas x 0.85, Blur against shots, Defender x 1.5, Spiritual Armor,
    // Stone Skin x 1.25), speed and movement (FUN_005EDA70 / FUN_005EFBA0: Haste and Speed + 3 / + 900, halved by Aging and again
    // by Fatigue, Slow or Bind Flyer), and the luck / morale the spells fix (Fortune 10, Misfortune -10; Sorrow -10, Mirth 10:
    // `fixed` false when none).
    double attackFactor( const CombatArmies::Figure & figure, bool ranged );
    double defenseFactor( const CombatArmies::Figure & figure, bool ranged );
    int32_t speed( const CombatArmies::Figure & figure );
    int32_t movement( const CombatArmies::Figure & figure );
    int32_t luck( const CombatArmies::Figure & figure, bool & fixed );
    int32_t morale( const CombatArmies::Figure & figure, bool & fixed );

    // COMBAT.md 17a, "The boosts in battle": FUN_005EFEA0 (combat creature +0x98 vtable +0x30), the hit points of one creature from
    // `base` - + 25% ((hp + 2) >> 2) each for Giant Strength, Health Boost and Prayer, then x 2 for Dragon Strength; FUN_005EE020, a
    // damage end from `base` - x 2 for Dragon Strength, then + 25% each for Strength and Giant Strength, rounded down for the low end
    // and up for the high (`high`).
    int32_t hitPoints( const CombatArmies::Figure & figure, int32_t base );
    int32_t damage( const CombatArmies::Figure & figure, int32_t base, bool high );

    // FUN_005EB4A0 -> FUN_0040CCD0 -> FUN_0063DD90: the power Guardian Angel gets on the battle creature - the creatures it can bring
    // back (slot +0x354) - FUN_00865200(0x35, 0, 100 + the owner's school bonus); 🟡 a hero's own (its vtable +0x5C) and the grail's
    // bonus are taken as level and 100.
    int32_t guardianAngelPower( const CombatArmies::Figure & figure );

    // FUN_005F4F20: Guardian Angel brings back the stack's creatures `killed` has just cost it - at most its power and the dead that
    // can come back (the start count - those lost for good - the count); the power goes down by them and the effect goes at 0.
    // Returns how many came back.
    int32_t guardianAngel( CombatArmies::Figure & figure, int32_t killed );

    // FUN_005F5740: under Cowardice the stack cannot attack (strike or shoot) a stack with at least its own total hit points.
    bool cowardBlocks( const CombatArmies::Figure & attacker, const CombatArmies::Figure & target );

    // S4c: Cowardice's block or a target under Sanctuary - which no one may strike or shoot (the reach search FUN_0060CC00, the shot
    // FUN_0056FF60, the area shot FUN_005769B0 test 0x89 beside FUN_005F5740).
    bool attackBlocked( const CombatArmies::Figure & attacker, const CombatArmies::Figure & target );

    // FUN_005F23D0.
    void remove( CombatArmies::Figure & figure, int32_t spell );

    // FUN_005F2730, when the stack's turn ends: every timed effect loses a turn; those at 0 go.
    void countDown( CombatArmies::Figure & figure );

    // FUN_005560F0: alive and neither Blind, Frozen nor Stun.
    bool canAct( const CombatArmies::Figure & figure );

    // FUN_00567EF0's table 0x00A58C68: the first of Blind, Stun, Terror, Confusion, Wasp Swarm on the figure - its turn is lost
    // with that spell's name - or -1.
    int32_t lostTurn( const CombatArmies::Figure & figure );

    // FUN_005EF1A0: those or Frozen - it does not act this turn.
    bool skipsTurn( const CombatArmies::Figure & figure );

    // FUN_005B3330 (the creature-ability side): whether `spell` can take hold on `target` - magic_immunity, mechanical / undead /
    // elemental unless the spell's columns allow, fire and cold resistance against such spells, Blind's `blind`, Frozen's fire
    // elementals and phoenixes, S4: Holy Word / Holy Shout on Death, Unholy Song / Prayer on Life, Plague not on Death (🟡 Sanctuary,
    // Anti-Magic, berserk and the heroes' cases wait for C15 / C11).
    bool canAffect( const CombatArmies::Figure & target, int32_t spell );

    // FUN_00575DC0: the resist roll draw(target, caster, 1) % 100 against 100 - the target's magic resistance, for a "Resisted"
    // spell (or "Resisted if Enemy" against an enemy). True when it takes hold; `resisted` (when given) is set when the roll
    // failed - combat_action.magic_resistance with the target's picture.
    bool takesHold( const CombatArmies::Figure & caster, const CombatArmies::Figure & target, int32_t spell, Battlefield::BattleRandom & random,
                    bool * resisted = nullptr );

    // C10d (COMBAT.md 18j): the stack's magic resistance % against `spell` (-1: none in particular) - FUN_0040CAC0 / FUN_005F2330 for a
    // creature: its base (FUN_0063E700: 100 with magic_immunity, 75 the gold golem, 50 dwarves, earth elementals, goblin knights,
    // mega dragons), the part not resisted halved by the Magic Resistance spell and again by the ward of the spell's school (life,
    // death, chaos protection; the Order / Nature Ward spells); spell_vulnerability: 0. 🟡 The heroes' and artifacts' terms (C11).
    int32_t magicResistance( const CombatArmies::Figure & figure, int32_t spell );

    // FUN_0040D000: a damage spell's damage on the stack - less its magic resistance % (rounded up; none at 100), none of it against a
    // caster with ignore_magic_resistance, without the ward against one with ignore_wards; + 25% under spell effect 0x22.
    int32_t spellDamage( const CombatArmies::Figure & target, const CombatArmies::Figure * caster, int32_t damage, int32_t spell );

    // C10d, FUN_005EB4A0 when the stack is made: block's 30% chance (+0xA28), stone_skin's Stone Skin effect for the battle, the
    // stack's spell points.
    void prepare( CombatArmies::Figure & figure );

    // FUN_005F3F20 (attackable vtable +0x14): the block roll, draw(stack, 0, 0x11) % 100 below its chance - none while Frozen or
    // Stunned. A blocked stack takes nothing from the blows and shots of the exchange (FUN_00575FE0).
    void rollBlock( CombatArmies::Figure & figure, Battlefield::BattleRandom & random );
}
