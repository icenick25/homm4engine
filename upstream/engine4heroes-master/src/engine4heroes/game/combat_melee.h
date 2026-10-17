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

#include <algorithm>
#include <cstdint>
#include <string>
#include <tuple>
#include <utility>
#include <vector>

#include "combat_armies.h"
#include "combat_battlefield.h"
#include "combat_turns.h"

// Melee (COMBAT.md 12, COMBAT_PLAN.md C6): heroes4.exe lets a stack strike an enemy from any place its path
// search reaches near enough (FUN_0050C4E0), picked by the side the mouse is on, with one of sixteen sword
// cursors; the damage is the creatures' rolled damage times attack / defense (FUN_005EE690 / FUN_005EE380); the
// target strikes back at the same time unless it already did this round (FUN_0056EF40), and the losses are
// counted once both blows have landed (FUN_005EF290).
namespace CombatMelee
{
    // A creature stack's table.creatures numbers (the traits record, COMBAT.md 12b).
    struct Numbers
    {
        int32_t hitPoints{ 1 };
        int32_t damageLow{ 1 };
        int32_t damageHigh{ 1 };
        double attack{ 1 };
        double defense{ 1 };
        // C11a (COMBAT.md 19): a hero's ranged attack, its attack multipliers Y (vtable +0x28) and the defense multiplier's base Z.
        double rangedAttack{ 0 }; // 0: the same as `attack`
        double meleeMultiplier{ 1 };
        double rangedMultiplier{ 1 };
        double defenseMultiplier{ 1 };
        double rangedDefenseMultiplier{ 0 }; // I3: a hero's against shots (its worn ranged defense), 0: the same as `defenseMultiplier`
    };

    // C10a: whether the figure's creature has the ability (its table keyword: "first_strike", "long_weapon", ...).
    bool hasAbility( const CombatArmies::Figure & figure, const char * keyword );

    // FUN_005EFA30: the reach of its weapon - 6 with long_weapon, else 2 (COMBAT.md 18a).
    int32_t weaponReach( const CombatArmies::Figure & figure );

    // FUN_005F2160: how many times it strikes (melee) or shoots - 1, +1 with strikes_twice / shoots_twice; shots at most
    // what it has left (COMBAT.md 18c).
    int32_t attackCount( const CombatArmies::Figure & figure, bool ranged );

    // False for a hero or a creature the table does not know (🟡 heroes fight from C11).
    bool numbers( const CombatArmies::Figure & figure, Numbers & out );

    // Whether the figure takes part in melee (a living creature stack, C6).
    bool fights( const CombatArmies::Figure & figure );

    // FUN_005F57A0: count x hit points - the top creature's wounds.
    int32_t totalHitPoints( const CombatArmies::Figure & figure );

    // FUN_00650E30: attack / defense, clamped to [0.05, 20] (12c.4).
    double factor( const CombatArmies::Figure & attacker, const CombatArmies::Figure & target, bool ranged = false );

    // FUN_005EE380 (12c): charging after `moved` movement points, giant slayers, attack / defense, the alignment protections,
    // fire and cold resistance, at least 1 (C10a).
    int32_t modify( const CombatArmies::Figure & attacker, const CombatArmies::Figure & target, int32_t damage, bool ranged = false, int32_t moved = 0 );

    // FUN_005EE810 / FUN_005EE7D0: the least and most the attacker's blow can do.
    std::pair<int32_t, int32_t> estimate( const CombatArmies::Figure & attacker, const CombatArmies::Figure & target );

    // FUN_005EE690: the blow's damage.
    int32_t roll( const CombatArmies::Figure & attacker, const CombatArmies::Figure & target, Battlefield::BattleRandom & random, bool ranged = false,
                  int32_t moved = 0 );

    // FUN_0051ED60: the angle of a vector (rows, columns) in degrees, counter-clockwise on the screen from
    // north-east (0 NE, 90 NW, 180 SW, 270 SE).
    int32_t angleOf( int32_t rows, int32_t columns );

    // The sword cursor's direction for an attack angle ("north_northeast", ...; 12g).
    const char * cursorDirection( int32_t angle );

    // The facing (AdvActor::Facing) nearest an angle.
    int32_t facingOf( int32_t angle );

    // C16b (COMBAT.md 30h): a melee blow's damage on the castle gate (its centre at gateX16 / gateY16) - FUN_00575FE0 -> FUN_005EE690
    // with the gate as the target, whose defense and defense multiplier are 1.0. `moved`: the movement points spent walking up.
    int32_t gateDamage( const CombatArmies::Figure & attacker, int32_t gateX16, int32_t gateY16, Battlefield::BattleRandom & random, int32_t moved );

    // FUN_0050C4E0: a place to strike from.
    struct Place
    {
        int32_t angle{ 0 }; // of the blow, attacker to target
        int32_t row{ 0 };
        int32_t col{ 0 };
        int32_t distance{ 0 }; // centre to centre, 1/16 cell
        uint32_t cost{ 0 };
    };

    // Where the reach's figure can strike `target` from this turn.
    // `later`: also the places reached in later turns (FUN_0056F600 offers them, the cursor showing the turns, FUN_005714A0).
    std::vector<Place> places( const CombatArmies::Armies & armies, const CombatTurns::Reach & reach, size_t target, bool later = false );

    // FUN_0056F600: the place for a mouse at (x16, y16) of the grid - the one whose angle is nearest the mouse's
    // direction to the target's centre. Null when there is none.
    const Place * choose( const std::vector<Place> & places, const CombatArmies::Figure & target, int32_t x16, int32_t y16 );
    // The same towards a point (1/16 cell) - the castle gate's centre.
    const Place * chooseAt( const std::vector<Place> & places, int32_t targetX16, int32_t targetY16, int32_t x16, int32_t y16 );

    // C16b (COMBAT.md 30h): where the reach's figure can strike the castle gate from - within its weapon's reach of the gate's
    // rectangle (🟡 its nearest point).
    std::vector<Place> gatePlaces( const CombatArmies::Armies & armies, const CombatTurns::Reach & reach, const CombatObstacles::Obstacle & gate, bool later = false );

    // FUN_005F2810 (melee): whether the target strikes back.
    bool retaliates( const CombatArmies::Figure & attacker, const CombatArmies::Figure & target );

    // FUN_0050CE70 / FUN_005F6580: an enemy next to the stack - able to act, near enough to strike it without
    // moving and facing it (within 100 degrees) - keeps it from shooting (COMBAT.md 13a).
    bool engaged( const CombatArmies::Armies & armies, size_t figure );

    // FUN_005708E0: a shooter with shots left that no enemy engages.
    bool canShoot( const CombatArmies::Armies & armies, size_t figure );

    // FUN_00570960: what a shot's damage is divided by - 2 beyond 39 cells, x2 through obstacles (13b).
    // C16c (COMBAT.md 30i), FUN_0056FF60's wall part: the castle walls on the line from a stack's centre to a point (1/16 cell) - 0 clear,
    // 1 obstructed, 2 blocked. `target`: the stack aimed at (a friend there is not passed), -1 for a point.
    // `firstStack`: the first stack on the line that is not passed (FUN_0056FF60's return) - the first enemy, or the target - or -1.
    int32_t wallState( const CombatArmies::Armies & armies, size_t shooter, int32_t toX16, int32_t toY16, int32_t target, int32_t * firstStack = nullptr );

    int32_t shotDivisor( const CombatArmies::Armies & armies, const std::vector<CombatObstacles::Obstacle> & obstacles, size_t shooter, size_t target );

    // S4e (COMBAT.md 28k): the Smoke clouds' centre cells (row, col) - a shot whose line crosses one is halved.
    void setSmokeClouds( const std::vector<std::pair<int32_t, int32_t>> & centres );

    // C10b (COMBAT.md 18d): the stacks a blow hits besides its target - FUN_0056CDA0's arc for arc_breath_attack (11 cells, 135
    // degrees, friends too, not fire_resistance), 3_headed_attack (4 cells, 135 degrees) and hydra_strike (4 cells, all round),
    // enemies only; FUN_0056D620's line behind the target for breath_attack ((size + 22) / 2 cells, friends too - `resisted`
    // gets those with fire_resistance, which take nothing). The target is not in the list.
    std::vector<size_t> areaVictims( const CombatArmies::Armies & armies, size_t attacker, size_t target, std::vector<size_t> * resisted = nullptr );

    // FUN_005768D0: an area shot's radius in 1/16 cells - 80 for the cyclops and the gargantuan, 128 for the catapult, else 0.
    int32_t shotRadius( const CombatArmies::Figure & shooter );

    // FUN_005769B0: every living stack whose edge is within the shooter's radius of the point (1/16 cell), friend or foe -
    // the catapult's Greek fire spares fire_resistance unless the point is inside it.
    std::vector<size_t> blastVictims( const CombatArmies::Armies & armies, size_t shooter, int32_t x16, int32_t y16 );

    // FUN_005EF040: the least and most a shot can do.
    std::pair<int32_t, int32_t> shotEstimate( const CombatArmies::Armies & armies, const std::vector<CombatObstacles::Obstacle> & obstacles, size_t shooter,
                                              size_t target );

    // One exchange of blows (FUN_0056EF40 / FUN_0056E680 / FUN_005EF290): the attacker's melee and, when the
    // target retaliates, the target's at the same time; each blow's damage is rolled at the start, the victim
    // flinches (or dies) once the blow's key frame is reached and its own swing is over, and the losses are
    // counted when every animation has ended.
    class Exchange
    {
    public:
        Exchange() = default;
        // C10a: `moved` - the movement points the attacker spent walking up (battlefield +0x314): charging and first strike.
        Exchange( CombatArmies::Armies & armies, size_t attacker, size_t target, int32_t activeKey, Battlefield::BattleRandom & random, uint32_t startMs,
                  int32_t moved = 0 );
        // A shot (C7, FUN_005695B0): the shooter's ranged animation, its missile flying to the target at the key frame,
        // the target's reaction when it arrives; a target that can shoot back and has not retaliated does so after.
        Exchange( CombatArmies::Armies & armies, const std::vector<CombatObstacles::Obstacle> & obstacles, size_t shooter, size_t target, int32_t activeKey,
                  Battlefield::BattleRandom & random, uint32_t startMs );
        // C10c, FUN_00567EF0: a spell's damage at the start of the stack's turn (its poison) - the name with its picture, the damage
        // taken directly, the losses counted.
        Exchange( CombatArmies::Armies & armies, size_t figure, int32_t spell, int32_t damage, Battlefield::BattleRandom & random, uint32_t startMs );
        // C10d, FUN_005679F0 at the start of the stack's turn: it regenerates `healed` hit points of its wounds -
        // combat_action.regenerate_ability, the number shown.
        static Exchange regenerate( CombatArmies::Armies & armies, size_t figure, int32_t healed, Battlefield::BattleRandom & random, uint32_t startMs );
        // S5 (COMBAT.md 28i): a spell's heal from `caster` - Heal's `hitPoints` off the top creature's wounds, or with `raise` Resurrection's: the wounds,
        // then the dead back (a dead stack stands again). Its name, art and the "+n" number.
        static Exchange spellHeal( CombatArmies::Armies & armies, size_t caster, size_t figure, int32_t spell, int32_t hitPoints, bool raise,
                                   Battlefield::BattleRandom & random, uint32_t startMs );
        // The same for several stacks at once (Mass Healing, Divine Intervention): (figure, hit points, raise) each.
        static Exchange spellHeals( CombatArmies::Armies & armies, size_t caster, const std::vector<std::tuple<size_t, int32_t, bool>> & targets, int32_t spell,
                                    Battlefield::BattleRandom & random, uint32_t startMs );
        // C16b (COMBAT.md 30h): a blow on the castle gate - only the striker's swing (melee, or melee_up over the wall) facing it; the gate
        // takes its damage at the swing's key frame (swingKey), which the battle screen applies.
        static Exchange swing( CombatArmies::Armies & armies, size_t figure, const std::string & action, int32_t facing, Battlefield::BattleRandom & random,
                               uint32_t startMs );
        uint32_t swingKey() const
        {
            return _swingKey;
        }
        // S4: an army spell's damage (Holy Shout) - each stack's (figure, damage) a spell-damage phase of its own, one after the other; S4b `together`: all at
        // the same moment (a blast - Fireball, Armageddon).
        static Exchange spellDamages( CombatArmies::Armies & armies, const std::vector<std::pair<size_t, int32_t>> & targets, int32_t spell, Battlefield::BattleRandom & random,
                                      uint32_t startMs, bool together = false, const std::string & impactArt = {},
                                      const std::vector<std::pair<int32_t, int32_t>> & impacts = {} );

        // S6 (COMBAT.md 28h): a spell's damage brought by missiles - t_missile_spell's bolt from the caster (FUN_0061A750: Fire Bolt fire_bolt, Ice Bolt
        // ice_bolt, Magic Arrow magic_arrow, Magic Fist magic_fist), Chain Lightning's leaps (chain_lightning, each from the stack struck before),
        // Armageddon's fall (`fromSky`). Each target's damage lands when its missile arrives; `together`: all launched at once.
        static Exchange spellMissiles( CombatArmies::Armies & armies, const std::vector<std::pair<size_t, int32_t>> & targets, int32_t spell,
                                       Battlefield::BattleRandom & random, uint32_t startMs, const std::string & missile, int32_t source, bool chain,
                                       bool together = false, bool fromSky = false );

        // The missiles in flight at `timeMs`, and the impacts playing (C10b: the boulder puff, the catapult's fireball), as sprites.
        std::vector<CombatObstacles::Sprite> missiles( const Battlefield::Field & field, uint32_t timeMs ) const;

        bool active() const
        {
            return _attacker >= 0;
        }

        // Poses the figures; false once it is over (the losses counted).
        bool update( CombatArmies::Armies & armies, uint32_t timeMs );

        // The creature panel's action message at `timeMs` (C8, COMBAT.md 14b): the figure whose melee or ranged
        // animation plays then - each blow's message lasts its animation (FUN_005D5800) - and the strings.text
        // key ("combat_action.melee_attack", ".ranged_retaliation", ...). A blow that starts while another's
        // message shows is not shown (FUN_00631D80 keeps the first of equal priority). False when none.
        bool message( uint32_t timeMs, int32_t & figure, std::string & key ) const;

        // C8d: what each stack lost when the exchange ended (FUN_005EF290 hands it to FUN_005661F0, the floating numbers):
        // the figure, the damage it took and how many died.
        struct Loss
        {
            int32_t figure{ -1 };
            int32_t damage{ 0 };
            int32_t deaths{ 0 };
            int32_t luck{ 0 }; // C9: 1 good luck, 2 bad luck (the damage number's icon)
            int32_t healed{ 0 }; // C10f: the hit points a vampire got back (FUN_005F38F0's number)
            std::string icon; // C10f: the combat_messages icon of a proc's number (FUN_00566B60: heal 2, stoned 3), else damage / death
        };
        // C10g+: a spell effect's animation to play over a stack when its phase starts (FUN_00575960(stack, spell), animation.spell.*).
        struct SpellAnim
        {
            int32_t figure{ -1 };
            int32_t spell{ 0 };
            uint32_t start{ 0 };
        };
        const std::vector<SpellAnim> & spellAnims() const
        {
            return _spellAnims;
        }
        const std::vector<Loss> & losses() const
        {
            return _losses;
        }

        // C10f, FUN_0056EBC0: the stack that runs from the attacker's Fear (panic) once the blows are over, or -1 (the battle
        // screen checks it can, picks the place and walks it).
        int32_t fleeing() const
        {
            return _panicked;
        }

        // What happened, for the log.
        const std::vector<std::string> & log() const
        {
            return _log;
        }

    private:
        struct Animation
        {
            int32_t figure{ -1 };
            std::string action;
            int32_t facing{ 0 };
            uint32_t start{ 0 };
            int32_t frames{ 1 };
            int32_t frameMs{ 100 };
            int32_t keyFrame{ 0 };
            bool hold{ false }; // die: stays on its last frame
            bool sounded{ false }; // S6: its sound played (FUN_007DCC40 with the sound flag)

            uint32_t end() const
            {
                return start + static_cast<uint32_t>( frames * frameMs );
            }
            uint32_t key() const
            {
                return start + static_cast<uint32_t>( keyFrame * frameMs );
            }
        };

        // t_move_missile (FUN_007A37F0 / FUN_007A3B00): from the shooter's centre to the target's, a tick every 5000 / the combat speed % ms.
        struct Missile
        {
            std::string resource; // combat_actor.missile.<name>.h4d
            int32_t facing{ 0 };
            uint32_t start{ 0 };
            int32_t fromX{ 0 }, fromY{ 0 }, fromZ{ 0 }; // 1/16 cell, px above the ground
            int32_t toX{ 0 }, toY{ 0 }, toZ{ 0 };
            int32_t ticks{ 1 };
            int32_t tickMs{ 50 }; // FUN_007A37F0: 5000 / the combat speed %
            bool arc{ false };

            uint32_t end() const
            {
                return start + static_cast<uint32_t>( ticks * tickMs );
            }
        };

        // C10b: an impact played once where a missile lands (FUN_005D4230 / FUN_005D9AE0).
        struct Effect
        {
            std::string resource; // combat_actor.<...>.h4d
            uint32_t start{ 0 };
            int32_t x16{ 0 }, y16{ 0 }; // the point, 1/16 cell
            // The groups played one after the other (prewalk, walk, postwalk when it has them), in the facing that has art.
            struct Segment
            {
                std::string group;
                int32_t frames{ 1 };
                int32_t fps{ 10 };
                int32_t frameMs{ 100 }; // 100000 / (fps x the combat speed %), fixed when it starts
                uint32_t duration() const
                {
                    return static_cast<uint32_t>( frames * std::max( frameMs, 1 ) );
                }
            };
            std::vector<Segment> segments;
            int32_t facing{ 0 };
        };

        // C10b: a message the panel shows over a blow's (FUN_005D47C0 with priority 2): "combat_action.fire_resistance", or a
        // spell's name as "=<text>" (Fire Shield, Lightning).
        struct Note
        {
            int32_t figure{ -1 };
            std::string key;
            uint32_t start{ 0 };
            uint32_t end{ 0 };
        };

        static Animation animation( const CombatArmies::Figure & figure, const std::string & action, int32_t facing, uint32_t start );
        // C10d, FUN_005F62E0: a blocked stack's reaction - block (0) facing the striker, flinch when it has no block art.
        static Animation blockReaction( const CombatArmies::Figure & figure, int32_t facing, uint32_t start );
        // The shooter's animation and its missile to (toX, toY) - 1/16 cell, toZ px up; returns when the missile arrives.
        // S6: a missile (combat_actor.missile.<name>.h4d) from one point to another (1/16 cell, px up) leaving at `start`; returns when it arrives.
        uint32_t launch( const std::string & name, int32_t fromX, int32_t fromY, int32_t fromZ, int32_t toX, int32_t toY, int32_t toZ, uint32_t start );
        uint32_t shoot( const CombatArmies::Figure & shooter, int32_t shooterIndex, int32_t facing, int32_t toX, int32_t toY, int32_t toZ, uint32_t start );

        // C10a: the exchange as a queue of blows (FUN_0056EF40 / FUN_0056EBC0 / FUN_0056F290): each phase is rolled when it
        // starts, with the stacks as the earlier phases left them, and its losses are counted when it ends.
        // C10b / C10c: what follows a hit (FUN_00553440, queued by FUN_00575BB0): a spell's damage - the fire shield burning the
        // striker of an efreet, the thunderbird's lightning, a turn's poison - or a spell effect put on (Stun, Blind, Frozen).
        enum class Kind
        {
            BLOW,
            SPELL_DAMAGE,
            KILL, // C10f: `damage` creatures of the victim turned to stone (spell STONE_GAZE) or devoured (DEVOUR)
            EFFECT,
            RESISTED, // C10d: the victim's magic resistance stopped `spell` (combat_action.magic_resistance, FUN_00575DC0)
            REBIRTH, // C10d: a phoenix stack that died casts Rebirth on itself (FUN_005F53C0 -> FUN_00804020)
            HEAL, // C10d: the victim regenerates `damage` hit points (FUN_005679F0)
            RAISE, // S5: `damage` hit points of the victim healed and its dead raised (Resurrection, FUN_005F38F0)
            ANGEL, // COMBAT.md 17a: Guardian Angel brings back the `damage` creatures the victim has just lost (FUN_005F4F20 / FUN_005F5100)
            SWING, // C16b: the striker swings `action` facing `facing` at the castle gate (no stack is hit)
            ROBE // ARTIFACTS.md 8b: the Robe of the Guardian cancelled the victim's losses (FUN_005F3D20)
        };
        struct Phase
        {
            bool shot{ false };
            int32_t striker{ -1 }; // for a spell, its source (whose picture the panel shows)
            int32_t victim{ -1 };
            bool together{ false }; // the victim strikes back in the same phase (simultaneous melee)
            bool back{ false }; // a retaliation
            Kind kind{ Kind::BLOW };
            int32_t damage{ 0 }; // a spell's damage, fixed when the hit landed
            int32_t spell{ -1 };
            bool mark{ false }; // C10c: a retaliation spent only when it goes (the target could not act when the blow began)
            bool withPrevious{ false }; // S4b: starts at the same moment as the phase before it (a blast's victims all take their damage at once)
            std::string action; // C16b: SWING's animation and facing
            int32_t facing{ 0 };
            // S6: a SPELL_DAMAGE brought by a missile (combat_actor.missile.<name>) from that figure (-1: from the sky over the victim),
            // the damage landing when it arrives.
            std::string missile;
            int32_t missileFrom{ -1 };
        };
        // C10c: a hit, for FUN_00553440's effects once its damage is resolved.
        struct Hit
        {
            int32_t striker{ -1 };
            int32_t victim{ -1 };
            int32_t damage{ 0 };
            bool ranged{ false };
            int32_t count{ 0 }; // the striker's creatures when it hit (the record's +0x10)
        };
        // C10b / S4b: an impact's art (combat_actor.<...>) played once at the point from `arrives`; returns when it is over.
        uint32_t addImpact( const std::string & resource, int32_t x16, int32_t y16, uint32_t arrives );
        uint32_t startPhase( CombatArmies::Armies & armies, const Phase & phase, uint32_t start );
        // S5: the damage a stack takes after the absorbing effects (Heavenly Shield, Life Drain) - or its martyr takes it (Martyr); and Pain Mirror's.
        int32_t takeOrPass( CombatArmies::Armies & armies, CombatArmies::Figure & target, int32_t damage );
        void painMirror( const CombatArmies::Figure & hit, int32_t hitIndex, int32_t striker, int32_t dealt );
        std::vector<std::pair<int32_t, int32_t>> _martyrs; // (figure, damage) the martyrs took this exchange
        void endPhase( CombatArmies::Armies & armies );
        // One stack's blow at `victimIndex` and whoever else its area takes (C10b): each rolled on its own, the reactions at the
        // blow's key frame (after `ownSwing` for the main victim striking back at the same time). Fire shields and lightning go
        // to `_followUps`. Returns the damage the main victim took.
        int32_t meleeBlows( CombatArmies::Armies & armies, int32_t strikerIndex, int32_t victimIndex, const Animation & strike, const Animation * ownSwing,
                            bool back, uint32_t & end );
        void involve( int32_t figure );

        uint32_t _swingKey{ 0 }; // C16b
        int32_t _attacker{ -1 };
        int32_t _target{ -1 };
        std::vector<int32_t> _involved; // every stack the exchange touches, the attacker and target first
        std::vector<Phase> _followUps; // queued by the phase running, started right after it
        std::vector<Hit> _hits; // the phase's hits
        int32_t _activeKey{ 0 };
        int32_t _panicked{ -1 };
        std::vector<Effect> _effects;
        std::vector<Note> _notes;
        std::vector<SpellAnim> _spellAnims;
        std::vector<Phase> _phases;
        size_t _nextPhase{ 0 };
        uint32_t _phaseEnd{ 0 };
        Battlefield::BattleRandom * _random{ nullptr };
        const std::vector<CombatObstacles::Obstacle> * _obstacles{ nullptr };
        int32_t _moved{ 0 };
        std::vector<Animation> _animations;
        std::vector<Missile> _missiles;
        std::vector<std::string> _log;
        std::vector<Loss> _losses;
    };
}
