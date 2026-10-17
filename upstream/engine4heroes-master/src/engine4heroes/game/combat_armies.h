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

#include <array>
#include <cstdint>
#include <string>
#include <vector>

#include "combat_battlefield.h"
#include "combat_obstacles.h"
#include "game_combat.h"

namespace AdvObject
{
    struct Model;
}

namespace engine4heroes
{
    class Image;
}

// The armies on the battlefield (COMBAT.md 10, COMBAT_PLAN.md C4): heroes4.exe arranges a computer's or
// a neutral army first (FUN_0062DA90 - shooters behind, big stacks split against more enemy stacks),
// then stands each army slot - creature or hero - on its formation's place (FUN_0062DF10; tight and
// square formations close ranks), facing the enemy and looping its wait animation, with its label
// (the stack's count, a hero's health and mana) floating above its head.
namespace CombatArmies
{
    struct Figure
    {
        int32_t side{ 0 }; // 0 the attacker (bottom left), 1 the defender (top right)
        int32_t slot{ 0 }; // the army slot
        Game::CombatArmy::Stack stack;
        int32_t size{ 2 }; // the footprint disk on the combat grid
        int32_t height{ 0 }; // px, where the label floats
        int32_t row{ 0 }; // the footprint's anchor cell
        int32_t col{ 0 };
        int32_t facing{ 0 }; // AdvActor::Facing
        const AdvObject::Model * model{ nullptr }; // its wait animation in that facing
        uint32_t phase{ 0 };
        uint8_t colour{ 6 }; // the label's: the side's player, 6 gray
        // Its pose (C5): the action played, the position in 1/16 cell while it moves (-1: on its anchor), a
        // frame to show instead of the clock's, and whether it is the stack acting now.
        std::string action{ "wait" };
        int32_t x16{ -1 };
        int32_t y16{ -1 };
        int32_t frame{ -1 };
        bool active{ false };
        bool acted{ false };
        bool waited{ false };
        // Melee (C6, COMBAT.md 12): the stack's id (+0xA30, for the damage rolls), the top creature's wounds
        // (+0xA0), damage taken but not yet resolved (+0x9C0), and its retaliation - spent (+0xA9) until the
        // turn order passes `retaliationMark` (+0xB70).
        int32_t id{ 0 };
        int32_t wounds{ 0 };
        int32_t pending{ 0 };
        bool retaliated{ false };
        int32_t retaliationMark{ 0 };
        // K9: a sea_bonus creature (pirates) in a sea battle - its attack and defense x 1.5 (FUN_005EE170 / FUN_005F1ED0).
        bool seaBonus{ false };
        // Shooting (C7, COMBAT.md 13): the shots left (+0xBC).
        int32_t shots{ 0 };
        // C8d: the action the player prefers for it (+0xB6C, the mode menu, COMBAT.md 16c): 0 ranged, 1 strike and return,
        // 2 melee, 3 spell, 4 move.
        int32_t mode{ 0 };
        // C8: it chose Defend (+0xA38) - its defense multiplier x 1.25 until its next turn (COMBAT.md 14c).
        bool defending{ false };
        // C9 (COMBAT.md 17): the round's morale roll 0..9 (+0xAF0), whether its morale was checked (+0xAF4), froze in bad
        // morale (+0xA49) or got good morale (+0xA4B), and how luck turned the last blow it took (+0xA4A good, +0xA48 bad).
        int32_t moraleRoll{ 9 };
        bool moraleChecked{ false };
        bool froze{ false };
        bool goodMorale{ false };
        int32_t luckResult{ 0 }; // 0 none, 1 good luck (2/3 damage), 2 bad luck (x 1.5)
        // C10c (COMBAT.md 18f): the spell effects on it (FUN_005F0220's slots, in the order put on): the spell (table.spells row),
        // the stack's turns it lasts (0: the battle) and its power; the poison it takes each turn (+0x60C), the poison its hits
        // have brought this exchange (+0xB00) and whether it took its poison this round (+0xB69).
        struct SpellEffect
        {
            int32_t spell{ 0 };
            int32_t turns{ 0 };
            int32_t power{ 0 };
        };
        std::vector<SpellEffect> effects;
        int32_t poison{ 0 };
        int32_t pendingPoison{ 0 };
        bool poisonedThisRound{ false };
        // C10f (COMBAT.md 18h): its count at the start (the stack object +0xA4's) and the creatures turned to stone or devoured
        // (+0xB8, never resurrected); the stack a mantis binds and the mantis binding it (-1: none); its side flipped while Charm
        // or Hypnotize is on it (FUN_005F3FC0).
        int32_t startCount{ 0 };
        int32_t lostForGood{ 0 };
        // S5 (COMBAT.md 28i): creatures Animate Dead raised back into the stack - they vanish when the battle ends.
        int32_t vanishing{ 0 };
        // COMBAT.md 17a: what the battle did to Guardian Angel on the army member - 0 nothing, 1 an Immortality cast put it on (FUN_00619D10),
        // -1 it raised the whole stack from the dead and the member loses it (FUN_005F5100); the last of them counts.
        int32_t angelOnMember{ 0 };
        int32_t binding{ -1 };
        int32_t boundBy{ -1 };
        bool sideFlipped{ false };
        // C10d (COMBAT.md 18j): its block chance (+0xA28: 30 with block) and the exchange's block roll (+0xA24); whether it
        // regenerated this round (+0xA4D); its spell points (the stack's vtable +0x60, table.creatures Spell Points).
        int32_t blockChance{ 0 };
        bool blocked{ false };
        bool regenerated{ false };
        int32_t spellPoints{ 0 };
        // The mouse (COMBAT.md 10h): a target of the action the mouse points at, with target_shadow under it (+0xB75, FUN_00576BD0), and
        // when a one-shot action - the fidget played when the mouse comes onto the stack (FUN_00571A50) - began (0: none).
        bool targeted{ false };
        // C16d (COMBAT.md 30j): standing on an archer tower (+0x9BC, FUN_005F6AC0) and how high (the tower's height, px).
        bool raised{ false };
        int32_t raise{ 0 };
        uint32_t oneShotStart{ 0 };

        bool hasEffect( const int32_t spell ) const
        {
            for ( const SpellEffect & effect : effects )
                if ( effect.spell == spell )
                    return true;
            return false;
        }

        int32_t positionX() const
        {
            return x16 >= 0 ? x16 : row * 16;
        }
        int32_t positionY() const
        {
            return y16 >= 0 ? y16 : col * 16;
        }
    };

    struct Armies
    {
        std::array<Game::CombatArmy, 2> sides; // as arranged
        std::vector<Figure> figures;
    };

    // FUN_0062D930 for a normal battle: arranges the computer's sides, then places both armies on the
    // field with its obstacles (`seed` picks the figures' first frames).
    Armies place( const Game::CombatSetup & setup, const std::vector<CombatObstacles::Obstacle> & obstacles, uint32_t seed );

    // The model of a figure's current action and facing (the nearest facing with art; else its wait).
    const AdvObject::Model * poseModel( const Figure & figure );

    // The figures as sprites for CombatObstacles::drawSprites.
    std::vector<CombatObstacles::Sprite> sprites( const Battlefield::Field & field, const Armies & armies );

    // The labels on the screen image the field was drawn into at (left, top) with the given scale.
    void drawLabels( engine4heroes::Image & output, const Battlefield::Field & field, const Armies & armies, int32_t left, int32_t top, double scaleX,
                     double scaleY, uint32_t timeMs );
}
