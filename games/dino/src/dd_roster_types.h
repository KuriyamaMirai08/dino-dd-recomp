// SPDX-License-Identifier: GPL-3.0-only
// Data-driven multi-fighter definitions for Double Dragon (Neo Geo 1995) 12-character roster
// injected into Cadillacs and Dinosaurs (cps2recomp). Strictly for local personal non-commercial play.
#pragma once

#include <cstdint>

namespace cps2recomp::dino::dd {

constexpr int kRosterCount = 12;
constexpr int kAnimSlotCount = 76;
constexpr int kVoiceSlotCount = 19;
constexpr int kMaxBaseSpecials = 6;
constexpr int kMaxDragonSpecials = 4;
constexpr int kNormalSlotCount = 16;

// Canonical animation slot indices inside every per-fighter DDF2 pack (`assets/fighters/<id>.pack`)
enum AnimSlot : int {
    // Base form (0..35)
    kAnimIdle = 0,
    kAnimWalk = 1,
    kAnimJump = 2,
    kAnimPain = 3,
    kAnimFall = 4,
    kAnimRise = 5,
    kAnimDeath = 6,
    kAnimLpFar = 7,
    kAnimLpClose = 8,
    kAnimLk = 9,
    kAnimHpFar = 10,
    kAnimHpClose = 11,
    kAnimHkFar = 12,
    kAnimHkClose = 13,
    kAnimLowSweep = 14,
    kAnimAirLp = 15,
    kAnimAirLk = 16,
    kAnimAirHp = 17,
    kAnimAirHk = 18,
    kAnimRun = 19,
    kAnimGrabHold = 20,
    kAnimGrabKnee = 21,
    kAnimGrabThrow = 22,
    kAnimWin = 23,
    kAnimPortraitBase = 24,
    kAnimPortraitAlt = 25,
    kAnimProjFly0 = 26,
    kAnimProjFly1 = 27,
    kAnimProjHit = 28,
    kAnimTaunt = 29,
    kAnimSpec0 = 30,
    kAnimSpec1 = 31,
    kAnimSpec2 = 32,
    kAnimSpec3 = 33,
    kAnimSpec4 = 34,
    kAnimSpec5 = 35,
    // Optional Dragon form (36..60) - populated ONLY for Billy & Jimmy
    kAnimDIdle = 36,
    kAnimDWalk = 37,
    kAnimDJump = 38,
    kAnimDPain = 39,
    kAnimDFall = 40,
    kAnimDRise = 41,
    kAnimDDeath = 42,
    kAnimDLp = 43,
    kAnimDLk = 44,
    kAnimDHp = 45,
    kAnimDHk = 46,
    kAnimDHkClose = 47,
    kAnimDAirLp = 48,
    kAnimDAirLk = 49,
    kAnimDAirHp = 50,
    kAnimDAirHk = 51,
    kAnimDRun = 52,
    kAnimDGrabHold = 53,
    kAnimDGrabKnee = 54,
    kAnimDGrabThrow = 55,
    kAnimDWin = 56,
    kAnimDSpec0 = 57,
    kAnimDSpec1 = 58,
    kAnimDSpec2 = 59,
    kAnimDSpec3 = 60,
    // Universal melee hit sparks (61..62) - decoupled from per-fighter projectile impact VFX (slot 28)
    kAnimMeleeHitLight = 61,
    kAnimMeleeHitHeavy = 62,
    // Authentic Neo Geo Close B (action 17) normal slots (63..64) so ALL 4 buttons (A/B/C/D) have Close + Far!
    kAnimLkClose = 63,
    kAnimDLkClose = 64,
    // Authentic Neo Geo Crouch stance (A13) + Crouch A/B/C normals (A23/A24/A25) + Dragon Crouch & Sweep (A26) (65..73)
    kAnimCrouch = 65,
    kAnimCrouchLp = 66,
    kAnimCrouchLk = 67,
    kAnimCrouchHp = 68,
    kAnimDCrouch = 69,
    kAnimDCrouchLp = 70,
    kAnimDCrouchLk = 71,
    kAnimDCrouchHp = 72,
    kAnimDLowSweep = 73,
    // Extra optional per-fighter VFX slots (74..75): diagonal projectiles, sky lightning, ground domes, Kuji-in kanji
    kAnimProjFly2 = 74,
    kAnimProjFly3 = 75,
};

// Canonical voice slot indices inside every per-fighter JVX1 pack (`assets/fighters/<id>_voice.pack`)
enum VoiceSlot : int {
    kVoiceHurtLight = 0,
    kVoiceHurtHeavy = 1,
    kVoiceWinQuote = 2,
    kVoiceAtkLP = 3,
    kVoiceAtkLK = 4,
    kVoiceAtkHeavy = 5,
    kVoiceAtkThrow = 6,
    kVoiceDeath = 7,
    kVoiceAnnounce = 8,
    kVoiceSpec0 = 9,
    kVoiceSpec1 = 10,
    kVoiceSpec2 = 11,
    kVoiceSpec3 = 12,
    kVoiceSpec4 = 13,
    kVoiceSpec5 = 14,
    kVoiceDSpec0 = 15,
    kVoiceDSpec1 = 16,
    kVoiceDSpec2 = 17,
    kVoiceDSpec3 = 18,
};

enum MoveTemplate : uint8_t {
    kTmplProjectile = 0,     // Spawns flying orb/shuriken/beam OR stationary pillar/explosion (projSpeed == 0)
    kTmplDashRush = 1,       // Horizontal rushing strike / multi-hit combo flurry
    kTmplRisingUpper = 2,    // Rising anti-air DP / somersault / flaming uppercut
    kTmplSpinKick = 3,       // Airborne spinning kick / diving kick / rolling cannonball
    kTmplGroundSlam = 4,     // Wide/radial shockwave slam (optional ground burst VFX)
    kTmplTransform = 5,      // Authentic Dragon Transformation (Billy & Jimmy only)
    kTmplCommandGrab = 6,    // Close lunging command throw (safe fallback strike vs non-grabbable dinos/bosses)
    kTmplTeleportStrike = 7, // Ninja/Master blink teleport forward + ambush strike
};

enum MotionKind : uint8_t {
    kMotNone = 0,
    kMot236P,
    kMot214P,
    kMot623P,
    kMot236K,
    kMot214K,
    kMot623K,
    kMot63214P,
    kMot22P,
    kMot236PP,
    kMot214PP,
    kMot236KK,
    kMot214KK,
    kMot623KK,
    kMotABCD,
    kMot623PP,
};

// ROM-calibrated multi-phase hitbox spec for each of the 13 normals (LpFar, LpClose, LkFar, LkClose, HpFar, HpClose, HkFar, HkClose, LowSweep, AirLp..AirHk)
struct NormalHitSpec {
    uint8_t hitCount;      // 1..3 authentic Neo Geo ROM hit phases (e.g. Billy/Jimmy/Marian/Eddie/Amon/Duke multi-hit D!)
    uint8_t hitStart[3];
    uint8_t hitEnd[3];
    int16_t reachFwd;
    int16_t hMin;
    int16_t hMax;
    uint16_t dmg;          // Total damage across all hit phases
    uint8_t stun;
    uint8_t reaction;
    uint8_t enemyHs;
    uint8_t selfHs;
    uint16_t sfxId;
};

struct FighterMoveSpec {
    const char *shortName;   // Bottom-left Quick-Cast HUD label (<= 8 chars)
    const char *banner;      // Full move callout banner
    uint8_t animSlot;        // AnimSlot (kAnimSpec0..5 or kAnimDSpec0..3)
    uint8_t voiceSlot;       // VoiceSlot (kVoiceSpec0..5 / kVoiceDSpec0..3)
    uint8_t iconId;          // 0..9 pixel-art 16x16 HUD skill icon
    uint8_t tmpl;            // MoveTemplate
    uint8_t motion;          // MotionKind
    uint8_t costMp;          // 0 or 50
    uint8_t airOk;           // 1 if usable in mid-air
    uint8_t superArmor;      // 1 = grants brief armored poise during rush/slam
    uint8_t invulnFrames;    // Startup invincibility ticks
    uint8_t projSlot;        // 0=Fly0, 1=Fly1, 2=Fly1(pierce), 3=Fly0(pierce), 4=Fly2, 5=Fly2(pierce), 6=Fly3(pierce)
    uint8_t projStyle;       // 0=std, 1=parabolic, 2=lightning, 3=wind/kuji, 4=dual pillars, 5=3-fan, 6=3-lane blast, 7=lock-flurry, 8=byakko head-stomp+back-fireball, 9=kirin aura-burrow+lock-flurry
    uint8_t projFireFrame;   // Frame index on which projectile/VFX spawns
    float projSpeed;         // Horizontal speed px/f (0.0f = stationary pillar/explosion in front!)
    int16_t projSpawnX;      // Forward spawn offset from player foot X
    int16_t projSpawnH;      // Altitude offset from ground H
    uint8_t projDiagVy;      // 0 = horizontal, >0 = downward diagonal speed * 10 (e.g. 25 = -2.5 px/f)
    uint8_t hitCount;        // 1..5 hit phases
    uint8_t hitFrames[5];    // Frame indices triggering each hit phase
    uint16_t baseDmg;        // Damage per hit phase
    uint8_t stun;
    uint8_t reaction;        // Final hit reaction (0x00/0x02/0x04/0x06)
    int16_t reachBack;       // Relative behind/front min X
    int16_t reachFwd;        // Relative front max X
    int16_t hMin;
    int16_t hMax;
    int16_t zHalf;
    float velX;
    float dragX;
    float velH;
    float gravH;
    uint8_t dispEndAge;
    uint8_t hoverMinH;
    uint8_t launchFrame;     // Frame index to apply velH/velX if delayed (0 = immediate)
    uint8_t launchVoiceSlot; // Optional VoiceSlot played when launchFrame triggers (0xFF = none)
    uint8_t transformFrame;  // For kTmplTransform: frame index to flip dragonForm=1
};

struct FighterDef {
    uint8_t idIndex;         // 0..11 matching select grid order
    const char *id;          // "billy", "jimmy", ...
    const char *displayName; // "BILLY", "JIMMY", ...
    const char *hudTag;      // "BILLY", "JIMMY", ...
    const char *dragonTag;   // "D-BILLY", "DRAGON", ""
    const char *styleTag;    // "SOUSETSUKEN", ...
    bool unlocked;
    bool hasDragonForm;
    float walkSpeedMul;
    uint16_t dmgScalePct;
    NormalHitSpec normals[kNormalSlotCount];
    uint8_t baseSpecialCount;
    FighterMoveSpec baseSpecials[kMaxBaseSpecials];
    uint8_t dragonSpecialCount;
    FighterMoveSpec dragonSpecials[kMaxDragonSpecials];
};

} // namespace cps2recomp::dino::dd
