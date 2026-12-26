// SPDX-License-Identifier: GPL-3.0-only
// Crossover extension: Double Dragon (Neo Geo 1995) 12-Fighter Data-Driven Roster
// injected into native C++ Cadillacs and Dinosaurs (cps2recomp).
// Supports all 12 fighters (+ Dragon Billy & Dragon Jimmy) with authentic 4-button Punch/Kick normals,
// authentic Neo Geo command moves & G/H Quick-Cast, authentic YM2610 ADPCM-A voices & announcer calls,
// custom 6-frame Sprint cycles, safe Grab/Knee/Shoulder-Toss, 3-Bar Stacked Charge Gauge, Item/Weapon
// adaptation, Stage 2 Swamp Water Submersion, and Neo Geo Double Dragon Character Select Screen.
// Strictly for local personal non-commercial play.
#include "jimmy.h"

#include "dd_pack_loader.h"
#include "dd_roster_generated.h"
#include "state.h"
#include "../sound/qsound.h"
#include "../../../recomp-common/text.h"
#include "../../../recomp-common/i18n.h"

#include <SDL3/SDL.h>

#include <algorithm>
#include <array>
#include <cmath>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <fstream>
#include <string>
#include <vector>

namespace cps2recomp::dino::jimmy {

namespace {

using namespace cps2recomp::dino::dd;

enum Action : uint8_t {
    kActIdle = 0,
    kActWalk,
    kActRun,
    kActJump,
    kActDinoPickup,
    kActDinoWeapon,
    kActGrabHold,
    kActGrabKnee,
    kActGrabThrow,
    kActRunPunch,
    kActRunKick,
    // 13 independent authentic Neo Geo Double Dragon 4-button normals (offset from kActLpFar == 0..12)
    kActLpFar,
    kActLpClose,
    kActLk,
    kActLkClose,
    kActHpFar,
    kActHpClose,
    kActHkFar,
    kActHkClose,
    kActLowSweep,
    kActAirLp,
    kActAirLk,
    kActAirHp,
    kActAirHk,
    // Up to 6 Base Specials/Supers (index 0..5 into FighterDef::baseSpecials)
    kActSpec0,
    kActSpec1,
    kActSpec2,
    kActSpec3,
    kActSpec4,
    kActSpec5,
    // Up to 4 Dragon Specials/Supers (index 0..3 into FighterDef::dragonSpecials)
    kActDSpec0,
    kActDSpec1,
    kActDSpec2,
    kActDSpec3,
    // Authentic Neo Geo Crouch stance & Crouch A/B/C normals (appended after kActDSpec3 to preserve all existing Action IDs)
    kActCrouch,
    kActCrouchLp,
    kActCrouchLk,
    kActCrouchHp,
};

constexpr int kDdPlayers = 3;
constexpr uint8_t kDefaultFighterForPlayer[kDdPlayers] = {1, 0, 2}; // 1P=Jimmy, 2P=Billy, 3P=Marian

// Shared read-only asset cache across all 3 players (supports distinct or duplicate fighters simultaneously with zero dangling pointers!)
FighterPack g_packCache[kRosterCount];
VoicePack g_voiceCache[kRosterCount];
FighterPack g_emptyPack;
VoicePack g_emptyVoices;
SelectPack g_selectPack;
uint32_t g_selectCanvas[384 * 224];
uint32_t g_failedPackMask = 0; // Prevent per-frame disk I/O & log spam on missing/corrupt packs (F03)

struct VoiceChannel {
    int fighterId = -1;
    int clipId = -1;
    double pos = 0.0;
    float pan = 0.5f;
    float gain = 0.90f;
};
VoiceChannel g_vch[kDdPlayers * 2]; // 2 dedicated stereo channels per player (0: voice, 1: announce)
int g_voicesPlayedCount = 0;

struct SelectUiTone {
    int kind = 0;
    int samplePos = 0;
    int totalSamples = 0;
};
SelectUiTone g_uiTone;

// Deterministic auxiliary state serialized alongside PlayerSlot[3] in State() so rollback,
// run-ahead, and early-frame re-runs never observe stale future globals across 1P/2P/3P (F06).
struct ObjSlotDepth {
    int16_t z = 0;
    int16_t slot = 0;
};
constexpr size_t kMaxObjDepths = 128;

struct SharedAuxState {
    uint8_t toggleOff = 0;
    uint8_t selActive = 0;
    uint8_t pad0[2] = {};
    int16_t selTick = 0;
    int16_t selAllConfirmTick = 0;
    uint16_t frameObjDepthCount = 0;
    uint16_t pad1 = 0;
    ObjSlotDepth frameObjDepths[kMaxObjDepths] = {};
};
SharedAuxState g_sharedAux;

struct SyncAuxState {
    uint8_t capturedP1Seen = 0;
    uint8_t origPortraitSaved = 0;
    uint8_t pendingRenderValid = 0;
    uint8_t inChainCombo = 0;
    int16_t capturedP1Split = 0;
    uint16_t thrownEnemyType = 0;
    uint8_t thrownEnemySettled = 0;
    uint8_t lastWalkValid = 0;
    uint8_t superInvulnOwned = 0;
    uint8_t superInvulnGrace = 0;
    int16_t lastWalkX = 0;
    uint8_t origNameSaved = 0;
    uint8_t tallyPortraitActive = 0;
    uint8_t continueChooseActive = 0;
    uint8_t pad0 = 0;
    uint16_t tallyPortraitX = 0;
    uint16_t tallyPortraitY = 0;
    int32_t lastAnimId = 0;
    int32_t lastAnimTick = 0;
    uint32_t scoreAddedDuringPickup = 0;
    float walkSpeedFrac = 0.0f;
    uint32_t savedOrigPortrait[9] = {};
    uint32_t savedOrigName[8] = {};
};
bool g_hudOwned = false;
std::vector<Video::CustomSprite> g_pendingSprites;
uint32_t g_tallyPortraits[kDdPlayers][72 * 72];
int g_tallyPortraitFids[kDdPlayers] = {-1, -1, -1};

int g_curP = 0;
inline uint32_t CurPlayerAddr() { return Player(g_curP); }

void PlaySelectTone(int kind) {
    if (RunningAhead()) return;
    g_uiTone.kind = kind;
    g_uiTone.samplePos = 0;
    g_uiTone.totalSamples = (kind == 1) ? (QSound::kSampleRate * 48 / 1000)
                          : (kind == 2) ? (QSound::kSampleRate * 160 / 1000)
                                        : (QSound::kSampleRate * 190 / 1000);
}

std::vector<std::string> AssetCandidates(const char *envKey, const std::string &relPath) {
    std::vector<std::string> out;
    if (envKey) {
        if (const char *e = std::getenv(envKey); e && *e) out.emplace_back(e);
    }
#ifdef __ANDROID__
    if (const char *home = std::getenv("DINO_PACK_HOME"); home && *home)
        out.emplace_back(std::string(home) + "/" + relPath);
#endif
    out.emplace_back(relPath);
    if (const char *base = SDL_GetBasePath()) {
        std::string b(base);
        out.emplace_back(b + relPath);
        out.emplace_back(b + "../../" + relPath);
    }
    return out;
}

void EnsureSelectPackLoaded() {
    if (g_selectPack.tried) return;
    g_selectPack.tried = true;
    std::string lastErr;
    for (const auto &path : AssetCandidates("CPS2RECOMP_DD_SELECT_PACK", "assets/dd_select.pack")) {
        std::ifstream f;
        uint64_t sz = 0;
        if (!OpenFileWithSize(path, f, sz)) continue;
        SelectPack tmp;
        if (ParseSelectPack(f, sz, tmp, lastErr)) {
            g_selectPack = std::move(tmp);
            fprintf(stderr, "[dd_roster] Loaded select pack %s (%zu images, %u fighters)\n",
                    path.c_str(), g_selectPack.imgs.size(), g_selectPack.rosterCount);
            return;
        }
        fprintf(stderr, "[dd_roster] Rejected invalid select pack %s: %s\n", path.c_str(), lastErr.c_str());
    }
}

// Atomic shared-cache fighter loader (F02/F03): validates sprite + voice packs into temporary objects before
// committing into g_packCache[fid]/g_voiceCache[fid], never evicting or breaking active players' sprites/voices!
bool LoadFighterIntoCache(int fighterId, bool forceRetry = false) {
    fighterId = std::clamp(fighterId, 0, kRosterCount - 1);
    if (!kRoster[fighterId].unlocked) {
        fighterId = 1;
        if (!kRoster[fighterId].unlocked) {
            for (int i = 0; i < kRosterCount; i++) {
                if (kRoster[i].unlocked) { fighterId = i; break; }
            }
        }
    }
    if (g_packCache[fighterId].loaded && g_packCache[fighterId].loadedId == fighterId) {
        return true;
    }
    if (!forceRetry && (g_failedPackMask & (1u << fighterId)) != 0u) {
        return false;
    }

    const FighterDef &def = kRoster[fighterId];
    FighterPack tmpPack;
    bool spriteOk = false;
    std::string lastErr;
    const std::string spRel = std::string("assets/fighters/") + def.id + ".pack";
    for (const auto &path : AssetCandidates(nullptr, spRel)) {
        std::ifstream f;
        uint64_t sz = 0;
        if (!OpenFileWithSize(path, f, sz)) continue;
        if (ParseFighterSpritePack(f, sz, fighterId, def.hasDragonForm, tmpPack, lastErr)) {
            spriteOk = true;
            break;
        }
        fprintf(stderr, "[dd_roster] Rejected invalid sprite pack %s: %s\n", path.c_str(), lastErr.c_str());
    }
    if (!spriteOk) {
        g_failedPackMask |= (1u << fighterId);
        fprintf(stderr, "[dd_roster] WARNING: Failed to load sprite pack for [%s]%s%s\n",
                def.id, lastErr.empty() ? "" : " - ", lastErr.c_str());
        return false;
    }

    VoicePack tmpVoices;
    bool voiceOk = false;
    std::string voiceErr;
    const std::string vpRel = std::string("assets/fighters/") + def.id + "_voice.pack";
    for (const auto &path : AssetCandidates(nullptr, vpRel)) {
        std::ifstream f;
        uint64_t sz = 0;
        if (!OpenFileWithSize(path, f, sz)) continue;
        if (ParseFighterVoicePack(f, sz, fighterId, tmpVoices, voiceErr)) {
            voiceOk = true;
            break;
        }
        fprintf(stderr, "[dd_roster] Rejected invalid voice pack %s: %s\n", path.c_str(), voiceErr.c_str());
    }

    g_packCache[fighterId] = std::move(tmpPack);
    if (voiceOk) {
        g_voiceCache[fighterId] = std::move(tmpVoices);
        fprintf(stderr, "[dd_roster] Loaded fighter sprite pack [%s] (%zu anims, %zu frames) + voice (%zu clips @ %u Hz)\n",
                def.id, g_packCache[fighterId].anims.size(), g_packCache[fighterId].frames.size(),
                g_voiceCache[fighterId].entries.size(), g_voiceCache[fighterId].rate);
    } else {
        g_voiceCache[fighterId].Clear();
        fprintf(stderr, "[dd_roster] Loaded fighter sprite pack [%s] (%zu anims, %zu frames); voice pack missing/invalid\n",
                def.id, g_packCache[fighterId].anims.size(), g_packCache[fighterId].frames.size());
    }
    g_failedPackMask &= ~(1u << fighterId);
    return true;
}

bool LoadPreviewPack(int fighterId) {
    fighterId = std::clamp(fighterId, 0, kRosterCount - 1);
    if (!kRoster[fighterId].unlocked) return false;
    return LoadFighterIntoCache(fighterId, false);
}

bool LoadFighterAtomic(int fighterId, Machine * /*machine*/ = nullptr, bool forceRetry = false) {
    return LoadFighterIntoCache(fighterId, forceRetry);
}

void PlayFighterVoiceFor(int playerIdx, int fighterId, int voiceId, int screenX = 192, int localCh = 0, float gain = 0.92f) {
    if (RunningAhead()) return;
    fighterId = std::clamp(fighterId, 0, kRosterCount - 1);
    const VoicePack &vp = g_voiceCache[fighterId];
    if (!vp.loaded) return;
    const VoiceEntry *e = vp.Get(voiceId);
    if (!e || e->sampleCount <= 8) return;
    playerIdx = std::clamp(playerIdx, 0, kDdPlayers - 1);
    localCh = std::clamp(localCh, 0, 1);
    const int ch = playerIdx * 2 + localCh;
    const float pan = std::clamp(static_cast<float>(screenX) / 384.0f, 0.1f, 0.9f);
    g_vch[ch] = {fighterId, voiceId, 0.0, pan, gain};
    g_voicesPlayedCount++;
}

void MixVoicesIntoAudio(std::vector<int16_t> &audio) {
    if (RunningAhead() || audio.empty()) return;
    const size_t stereoFrames = audio.size() / 2;

    for (int ch = 0; ch < kDdPlayers * 2; ch++) {
        VoiceChannel &vc = g_vch[ch];
        if (vc.clipId < 0 || vc.fighterId < 0 || vc.fighterId >= kRosterCount) continue;
        const VoicePack &vp = g_voiceCache[vc.fighterId];
        if (!vp.loaded) {
            vc.clipId = -1;
            continue;
        }
        const VoiceEntry *e = vp.Get(vc.clipId);
        if (!e || e->sampleCount < 2) {
            vc.clipId = -1;
            continue;
        }
        const double step = static_cast<double>(vp.rate) / static_cast<double>(QSound::kSampleRate);
        const int16_t *src = vp.samples.data() + e->sampleOffset;
        const double maxPos = static_cast<double>(e->sampleCount - 1);
        const float gainL = vc.gain * std::sqrt(1.0f - vc.pan);
        const float gainR = vc.gain * std::sqrt(vc.pan);
        for (size_t i = 0; i < stereoFrames; i++) {
            if (vc.pos >= maxPos) {
                vc.clipId = -1;
                break;
            }
            const size_t idx = static_cast<size_t>(vc.pos);
            const float frac = static_cast<float>(vc.pos - static_cast<double>(idx));
            const float sample = static_cast<float>(src[idx]) * (1.0f - frac) + static_cast<float>(src[idx + 1]) * frac;
            audio[i * 2] = static_cast<int16_t>(std::clamp(static_cast<int32_t>(audio[i * 2]) + static_cast<int32_t>(sample * gainL), -32768, 32767));
            audio[i * 2 + 1] = static_cast<int16_t>(std::clamp(static_cast<int32_t>(audio[i * 2 + 1]) + static_cast<int32_t>(sample * gainR), -32768, 32767));
            vc.pos += step;
        }
    }

    if (g_uiTone.kind != 0 && g_uiTone.samplePos < g_uiTone.totalSamples) {
        constexpr double kTwoPi = 6.283185307179586;
        const double sr = static_cast<double>(QSound::kSampleRate);
        for (size_t i = 0; i < stereoFrames && g_uiTone.samplePos < g_uiTone.totalSamples; i++, g_uiTone.samplePos++) {
            const double t = static_cast<double>(g_uiTone.samplePos) / sr;
            const double frac = static_cast<double>(g_uiTone.samplePos) / static_cast<double>(g_uiTone.totalSamples);
            double wave = 0.0;
            if (g_uiTone.kind == 1) {
                const double freq = (frac < 0.45) ? 880.0 : 1320.0;
                wave = (std::sin(kTwoPi * freq * t) >= 0.0 ? 1.0 : -1.0) * (1.0 - frac) * 3200.0;
            } else if (g_uiTone.kind == 2) {
                const bool pulse = (frac < 0.42) || (frac > 0.56);
                wave = (std::sin(kTwoPi * 145.0 * t) >= 0.0 ? 1.0 : -1.0) * (pulse ? (1.0 - frac * 0.45) : 0.0) * 4400.0;
            } else {
                const double freq = (frac < 0.25) ? 523.25 : (frac < 0.50) ? 659.25 : (frac < 0.75) ? 783.99 : 1046.50;
                wave = (std::sin(kTwoPi * freq * t) >= 0.0 ? 1.0 : -1.0) * (1.0 - frac * 0.65) * 4200.0;
            }
            const int32_t s = static_cast<int32_t>(wave);
            audio[i * 2] = static_cast<int16_t>(std::clamp(static_cast<int32_t>(audio[i * 2]) + s, -32768, 32767));
            audio[i * 2 + 1] = static_cast<int16_t>(std::clamp(static_cast<int32_t>(audio[i * 2 + 1]) + s, -32768, 32767));
        }
        if (g_uiTone.samplePos >= g_uiTone.totalSamples) g_uiTone.kind = 0;
    }
}

// --- Constants & Procedural Pixel Art Icons / Water Ripples ---
constexpr uint16_t kJimmyCycleSkill = static_cast<uint16_t>(1u << 13); // G key: cycle quick-cast skill
constexpr uint16_t kJimmyQuickCast  = static_cast<uint16_t>(1u << 14); // H key: one-button cast selected skill
constexpr uint16_t kJimmyCrouch     = static_cast<uint16_t>(1u << 15); // Ctrl key: crouch stance & crouch normals
constexpr uint16_t kJimmyExtBits    = static_cast<uint16_t>(kJimmyCycleSkill | kJimmyQuickCast | kJimmyCrouch);
constexpr int kRbCap = 24;
constexpr int kMaxWaves = 8;
constexpr int kMaxHitFx = 6;
constexpr int kSuperCost = 50;
constexpr int kChargePerBar = 100;
constexpr int kMaxCharge = 300;
constexpr int kDragonDurationFrames = 900;

constexpr uint32_t PackRgba(uint8_t r, uint8_t g, uint8_t b, uint8_t a = 255) {
    return (static_cast<uint32_t>(a) << 24) | (static_cast<uint32_t>(b) << 16) |
           (static_cast<uint32_t>(g) << 8) | static_cast<uint32_t>(r);
}

constexpr int kSkillIconCount = 10;
uint32_t g_skillIconsReady[kSkillIconCount][16 * 16];
uint32_t g_skillIconsDim[kSkillIconCount][16 * 16];
bool g_skillIconsBuilt = false;

constexpr int kRippleW = 36, kRippleH = 10, kRippleFrames = 4;
uint32_t g_waterRipples[kRippleFrames][kRippleW * kRippleH];
bool g_waterRipplesBuilt = false;

void BuildWaterRipples() {
    if (g_waterRipplesBuilt) return;
    g_waterRipplesBuilt = true;
    const uint32_t colFoam = PackRgba(236, 248, 238, 235);
    const uint32_t colMist = PackRgba(168, 206, 186, 205);
    const uint32_t colDark = PackRgba(42, 74, 62, 185);
    for (int f = 0; f < kRippleFrames; f++) {
        memset(g_waterRipples[f], 0, sizeof(g_waterRipples[f]));
        const float rxOuter = 13.5f + static_cast<float>(f) * 1.15f;
        const float ryOuter = 3.0f + static_cast<float>(f) * 0.35f;
        const float rxInner = 7.5f + static_cast<float>((f + 2) & 3) * 1.0f;
        const float ryInner = 1.8f + static_cast<float>((f + 2) & 3) * 0.22f;
        for (int y = 0; y < kRippleH; y++) {
            const float dy = static_cast<float>(y) - 4.5f;
            for (int x = 0; x < kRippleW; x++) {
                const float dx = static_cast<float>(x) - 17.5f;
                const float dOut = std::sqrt((dx * dx) / (rxOuter * rxOuter) + (dy * dy) / (ryOuter * ryOuter));
                const float dIn = std::sqrt((dx * dx) / (rxInner * rxInner) + (dy * dy) / (ryInner * ryInner));
                uint32_t px = 0;
                if (std::abs(dOut - 1.0f) < 0.16f) {
                    if (((x + f * 3) % 9) != 0) px = (dy >= 0.0f) ? colFoam : colMist;
                } else if (std::abs(dOut - 1.18f) < 0.13f && dy > 0.2f) {
                    px = colDark;
                } else if (std::abs(dIn - 1.0f) < 0.22f) {
                    px = (dy >= -0.2f) ? colMist : colDark;
                }
                g_waterRipples[f][y * kRippleW + x] = px;
            }
        }
    }
}

void BuildSkillIcons() {
    if (g_skillIconsBuilt) return;
    g_skillIconsBuilt = true;
    static const char *const kArt[kSkillIconCount][16] = {
        // 0: Projectile orb
        {"################","#..............#","#..............#","#........CCCC..#","#......CCWWWWC.#","#...BBBWWWWWWWC#","#.BBBBWWWWWWWWC#","#..CCCWWWWWWWWC#","#..CCCWWWWWWWWC#","#.BBBBWWWWWWWWC#","#...BBBWWWWWWWC#","#......CCWWWWC.#","#........CCCC..#","#..............#","#..............#","################"},
        // 1: Dash rush >>
        {"################","#..............#","#.......OOO....#","#..CCC...OOO...#","#...CCC...OOO..#","#....CCC...OOO.#","#.WWWWWWWWWYYYO#","#..WWWWWWWWWWYO#","#..WWWWWWWWWWYO#","#.WWWWWWWWWYYYO#","#....CCC...OOO.#","#...CCC...OOO..#","#..CCC...OOO...#","#.......OOO....#","#..............#","################"},
        // 2: Rising uppercut ^
        {"################","#..............#","#......WW......#","#.....WWWW.....#","#....CCWWCC....#","#...CCCWWCCC...#","#..CCCCWWCCCC..#","#.....CWWC.....#","#.....CWWC.....#","#....CCWWCC....#","#....BBWWBB....#","#.....BWWB.....#","#......BB......#","#......BBBB....#","#..............#","################"},
        // 3: Spin / Air kick
        {"################","#..............#","#....CCCCCC....#","#..CCWWWWWWCC..#","#..CW......WWC.#","#.CW...CC...WC.#","#..B..CWWC..WC.#","#.....CWWC..BB.#","#..BB.CWWC.....#","#.CW..CWWC..B..#","#.CW...CC...WC.#","#.CWW......WC..#","#..CCWWWWWWCC..#","#....CCCCCC....#","#..............#","################"},
        // 4: Golden Super burst / Slam
        {"################","#..............#","#.......Y......#","#...O..YOY..O..#","#....O.YYY.O...#","#.....OYYYO....#","#...OOYWWWYOO..#","#.YYYYWWWWYYYY.#","#.YYYYWWWWYYYY.#","#...OOYWWWYOO..#","#.....OYYYO....#","#....O.YYY.O...#","#...O..YOY..O..#","#.......Y......#","#..............#","################"},
        // 5: Dragon Awakening / Fire Super
        {"################","#..............#","#.......R......#","#......RRY.....#","#.....RYYYR....#","#...RRYYYYRR...#","#..RROWWWWORR..#","#..ROWWWWWWOR..#","#..ROWWYYWWOR..#","#...ROYYYYOR...#","#...RROYYORR...#","#....RROORR....#","#.....RRRR.....#","#....Y.RR.Y....#","#..............#","################"},
        // 6: Supercharged fireball / Command grab
        {"################","#..............#","#.......YYYY...#","#.....YYCCCCY..#","#..OOYYWWWWWWY.#","#.OOYWWWWWWWWWC#","#..YWWWWWWWWWWC#","#.YYWWWWWWWWWWC#","#.YYWWWWWWWWWWC#","#..YWWWWWWWWWWC#","#.OOYWWWWWWWWWC#","#..OOYYWWWWWWY.#","#.....YYCCCCY..#","#.......YYYY...#","#..............#","################"},
        // 7: Blazing pillar / Lightning / Volcano
        {"################","#..............#","#.......YY.....#","#......YWWY....#","#.....OYYYYO...#","#....ROWWWWOR..#","#...RROWWWWORR.#","#....ROWWWWOR..#","#....ROWWWWOR..#","#...RROWWWWORR.#","#...RROYYYYORR.#","#....R.OOOO.R..#","#......RRRR....#","#......R..R....#","#..............#","################"},
        // 8: Flame vortex / Teleport
        {"################","#..............#","#....RRRRRR....#","#..RROYYYYORR..#","#..RY......YYR.#","#.RY...OO...YR.#","#..R..OWWO..YR.#","#.....OWWO..RR.#","#..RR.OWWO.....#","#.RY..OWWO..R..#","#.RY...OO...YR.#","#.RYY......YR..#","#..RROYYYYORR..#","#....RRRRRR....#","#..............#","################"},
        // 9: Giant piercing beam / Rainbow wave
        {"################","#..............#","#..YYYYYYYYYY..#","#.YCCCCCCCCCCY.#","#..CWWWWWWWWWC.#","#..CWWWWWWWWWWC#","#..YYYYYYYYYYYC#","#..............#","#..YYYYYYYYYYYC#","#..CWWWWWWWWWWC#","#..CWWWWWWWWWC.#","#.YCCCCCCCCCCY.#","#..YYYYYYYYYY..#","#..............#","#..............#","################"},
    };
    const uint32_t bg = PackRgba(12, 16, 28, 235);
    const uint32_t borderDim = PackRgba(92, 96, 118, 240);
    for (int id = 0; id < kSkillIconCount; id++) {
        const uint32_t borderReady = (id >= 4) ? PackRgba(255, 212, 68, 255) : PackRgba(82, 224, 255, 255);
        for (int y = 0; y < 16; y++) {
            for (int x = 0; x < 16; x++) {
                const char ch = kArt[id][y][x];
                uint32_t px = bg;
                if (ch == '#') px = borderReady;
                else if (ch == 'W') px = PackRgba(255, 255, 255);
                else if (ch == 'C') px = PackRgba(75, 232, 255);
                else if (ch == 'B') px = PackRgba(36, 128, 255);
                else if (ch == 'Y') px = PackRgba(255, 225, 65);
                else if (ch == 'O') px = PackRgba(255, 132, 36);
                else if (ch == 'R') px = PackRgba(242, 48, 48);
                g_skillIconsReady[id][y * 16 + x] = px;
                if (ch == '#') g_skillIconsDim[id][y * 16 + x] = borderDim;
                else if (ch == '.') g_skillIconsDim[id][y * 16 + x] = PackRgba(18, 18, 26, 230);
                else g_skillIconsDim[id][y * 16 + x] = PackRgba(static_cast<uint8_t>((px & 0xFFu) / 2u),
                                                                static_cast<uint8_t>(((px >> 8) & 0xFFu) / 2u),
                                                                static_cast<uint8_t>(((px >> 16) & 0xFFu) / 2u), 245);
            }
        }
    }
}

struct DirSample {
    uint8_t dir9 = 5;
    int32_t tick = -10000;
};

struct WaveProj {
    uint8_t active = 0;
    uint8_t facing = 1;
    uint8_t hitId = 1;
    uint8_t animSlot = kAnimProjFly0;
    uint8_t piercing = 0;
    uint8_t stationary = 0; // 1 = planted pillar/explosion (Volcano, Lightning, Mushroom, Shockwave)
    uint8_t reaction = 0x04;
    uint8_t maxHitsPerEnemy = 1;
    uint8_t hitInterval = 6;
    uint8_t arcGrav = 0; // >0: parabolic gravity = arcGrav * 0.02f + fiery ground burst on impact
    uint16_t dmg = 16;
    int16_t maxAge = 95;
    int16_t delayTicks = 0; // >0: staggered activation delay (multi-bolt sky lightning)
    uint8_t fanKanji = 0;   // 1 = Amon 9 Kuji-in Kanji popping out one-by-one in an upward fan arc!
    int8_t vzTenth = 0;     // Lateral Z-lane spread velocity (vzTenth * 0.1f px/frame) for 3-trajectory fan blasts!
    float x = 0.0f;
    float h = 44.0f;
    float z = 296.0f;
    float vx = 5.0f;
    float vy = 0.0f;
    int32_t age = 0;
    uint8_t enemyHits[24] = {};
    uint8_t enemyCd[24] = {};
};

struct HitFx {
    uint8_t active = 0;
    uint8_t facing = 1;
    uint8_t animSlot = kAnimMeleeHitHeavy;
    uint8_t pad = 0;
    float x = 0.0f;
    float h = 44.0f;
    float z = 296.0f;
    int32_t age = 0;
};

struct JimmyState {
    uint8_t fighterId = 1; // Active Double Dragon fighter 0..11 (default 1 = Jimmy!)
    uint8_t toggleOff = 0;
    uint8_t action = kActIdle;
    uint8_t facing = 1;
    uint8_t preTurnFacing = 1;
    uint8_t strongMove = 0;
    uint8_t dragonForm = 0;
    uint8_t announced = 0;
    uint8_t wasInStage = 0;
    int32_t dragonTimer = 0;
    int32_t tick = 0;
    int32_t turnTick = -10000;
    int32_t actAge = 0;
    int32_t walkAge = 0;
    int32_t runAge = 0;
    int32_t idleAge = 0;
    int32_t hurtAge = 0;
    int32_t hitstop = 0;
    int32_t chargeMp = 50;
    int32_t prevHp = 100;
    uint16_t prevRaw = 0;
    uint8_t prevDir9 = 5;
    uint8_t actHitConnected = 0;
    uint8_t waveFired = 0;
    uint8_t hitSeq = 1;
    uint8_t activeHitPhase = 0;
    uint8_t dpLaunched = 0;
    uint8_t prevHurtState = 0;
    uint8_t teleported = 0;
    int32_t lastPressA = -10000;
    int32_t lastPressB = -10000;
    int32_t lastPressC = -10000;
    int32_t lastPressD = -10000;
    float posH = 0.0f;
    float velH = 0.0f;
    float gravH = 0.34f;
    float velX = 0.0f;
    float dragX = 1.0f;
    float fracX = 0.0f;
    int32_t moveStartX = 0;
    uint32_t grabTarget = 0;
    int32_t grabTimer = 0;
    int32_t grabCooldown = 0;
    uint8_t grabHits = 0;
    uint8_t grabThrowReleased = 0;
    uint8_t grabKneeDone = 0;
    uint8_t thrownDir = 1;
    uint32_t thrownEnemy = 0;
    int32_t thrownTimer = 0;
    uint8_t thrownHitId = 1;
    uint8_t pad2[3] = {};
    float thrownX = 0.0f;
    float thrownH = 0.0f;
    float thrownVx = 0.0f;
    float thrownVh = 0.0f;
    float thrownZ = 0.0f;
    int32_t lastCmdTtl = 0;
    char lastBanner[40] = {};
    uint8_t rbCount = 0;
    uint8_t rbHead = 0;
    uint8_t quickSkillIdx = 0;
    uint8_t quickCastWarnTtl = 0;
    uint8_t prevCutValid = 0;
    uint8_t winVoicePlayed = 0;
    uint8_t cutMoveHold = 0;
    uint8_t cutRunHold = 0;
    int16_t prevCutX = 0;
    int16_t prevCutZ = 0;
    int32_t cutsceneTick = 0;
    int32_t winTick = 0;
    int32_t totalQuickCasts = 0;
    uint32_t pendingPickupItem = 0;
    uint32_t pendingPickupOldScore = 0;
    uint16_t pendingPickupType = 0;
    uint16_t pendingPickupOldHp = 0;
    int16_t pickupChargePopupVal = 0;
    uint8_t pickupChargePopupTtl = 0;
    uint8_t pendingPickupHandled = 0;
    uint8_t treasureScoreLockTtl = 0;
    uint8_t stageEntered = 0;
    int32_t totalFoodPicked = 0;
    int32_t totalTreasuresPicked = 0;
    int32_t totalWeaponsPicked = 0;
    int32_t totalWeaponUses = 0;
    int32_t nonGrabbableSkipped = 0;
    DirSample rb[kRbCap] = {};
    WaveProj waves[kMaxWaves] = {};
    HitFx hitFx[kMaxHitFx] = {};
    int32_t totalHitsLanded = 0;
    int32_t totalWavesSpawned = 0;
    int32_t totalWaveHits = 0;
    int32_t totalBarrelsHit = 0;
    int32_t maxHeightReached = 0;
    int32_t mutedDinoVoices = 0;
    int32_t totalRuns = 0;
    int32_t totalGrabs = 0;
    int32_t totalThrows = 0;
    int32_t totalBowlingHits = 0;
    int32_t totalSpecialsCast = 0;
    // Character Select state
    uint8_t selActive = 0;
    uint8_t selCursor = 1;
    uint8_t selConfirmed = 0;
    uint8_t selMoveHold = 0;
    int16_t selTick = 0;
    int16_t selConfirmTick = 0;
    int16_t selRejectTick = 0;
    uint16_t selPrevRaw = 0;
    // Polish v2: instant wakeup invuln, real-time command grab sync, and intro scatter combo choreography
    uint8_t wakeupInvuln = 0;
    uint8_t cmdGrabStyle = 0;
    uint8_t cmdGrabReleased = 0;
    uint8_t grabThrowMidHitDone = 0;
    uint32_t cmdGrabTarget = 0;
    int32_t introComboTick = 0;
    int32_t totalCmdGrabs = 0;
    // Fluid Double Dragon Normal Chain Combo + 7-frame Arcade Input Buffer
    uint8_t chainJabCount = 0;
    uint8_t bufActionBtn = 0;    // 1=A, 2=B, 3=C, 4=D, 5=Down+D(Sweep), 6=Jump
    uint8_t bufActionTtl = 0;
    uint8_t bufQuickCastTtl = 0;
    int32_t totalChainCancels = 0;
};

struct PlayerSlot {
    JimmyState st;
    SyncAuxState aux;
};

std::array<PlayerSlot, kDdPlayers> g_pl = [] {
    std::array<PlayerSlot, kDdPlayers> arr{};
    for (int i = 0; i < kDdPlayers; i++) {
        arr[i].st.fighterId = kDefaultFighterForPlayer[i];
        arr[i].st.selCursor = kDefaultFighterForPlayer[i];
        arr[i].st.hitSeq = static_cast<uint8_t>(1 + i * 84);
    }
    return arr;
}();

inline void SelectActivePlayer(int p) {
    g_curP = std::clamp(p, 0, kDdPlayers - 1);
}

inline const FighterPack &CurPack() {
    const int fid = std::clamp<int>(g_pl[g_curP].st.fighterId, 0, kRosterCount - 1);
    return g_packCache[fid].loaded ? g_packCache[fid] : g_emptyPack;
}

inline const VoicePack &CurVoices() {
    const int fid = std::clamp<int>(g_pl[g_curP].st.fighterId, 0, kRosterCount - 1);
    return g_voiceCache[fid].loaded ? g_voiceCache[fid] : g_emptyVoices;
}

#define g_st     (g_pl[g_curP].st)
#define g_aux    (g_pl[g_curP].aux)
#define g_pack   (CurPack())
#define g_voices (CurVoices())

inline void PlayFighterVoice(int voiceId, int screenX = 192, int localCh = 0, float gain = 0.92f) {
    PlayFighterVoiceFor(g_curP, g_pl[g_curP].st.fighterId, voiceId, screenX, localCh, gain);
}

bool IsEnemyClaimedByOtherPlayer(uint32_t e) {
    if (e == 0) return false;
    for (int o = 0; o < kDdPlayers; o++) {
        if (o == g_curP) continue;
        const JimmyState &os = g_pl[o].st;
        if (os.grabTarget == e || os.cmdGrabTarget == e || os.thrownEnemy == e) return true;
    }
    return false;
}

int PlayerHudCol(int p) {
    if (Ram8(kVars + 0x4CF) != 0) return p == 0 ? 0 : (p == 1 ? 26 : 32);
    return p * 16;
}

int PlayerChooseCol(int p) {
    if (Ram8(kVars + 0x4CF) != 0) return p == 0 ? 0 : (p == 1 ? 24 : 32);
    return p * 16;
}

uint8_t PickDistinctNativeChar(int selfP) {
    const uint8_t preferred = static_cast<uint8_t>(selfP % 4);
    uint8_t used = 0;
    for (int o = 0; o < kDdPlayers; o++) {
        if (o == selfP) continue;
        const uint32_t op = Player(o);
        const uint8_t st = Ram8(op + 0xA2);
        if (st == 4 || st == 6) used |= static_cast<uint8_t>(1u << (Ram8(op + kCharacter) & 3u));
    }
    if ((used & (1u << preferred)) == 0) return preferred;
    for (uint8_t c = 0; c < 4; c++) {
        if ((used & (1u << c)) == 0) return c;
    }
    return preferred;
}


// Per-fighter iconic crowd-clearing special slot for the Stage 1 (and scripted) intro scatter combo (0..5)
constexpr int kIntroFinisherSlot[kRosterCount] = {
    2, // billy:    RYU-BI-SEN spinning kick
    2, // jimmy:    RYU-BI-SEN spinning kick
    2, // marian:   RAINBOW SPIN tornado kick
    0, // abobo:    HAMMER PUNCH giant blue smash
    4, // amon:     RAIKOUJIN sky lightning storm
    0, // eddie:    LEG SLASH sweeping green crescent
    4, // rebecca:  OUGI HICHOU MAI tonfa dance
    4, // dulton:   BURNING FIRE golden flame barrage
    3, // cheng_fu: SUIKO RANBU drunken flurry
    5, // burnov:   HEAVY CRASH blazing fireball rocket
    3, // duke:     MOUKO GOKUENHA roaring tiger rush
    4, // shuko:    GEKIRIN giant crescent slash
};

uint32_t RosterCompatHash() {
    if (!FeatureOn("jimmy_dd")) return 0u;
    uint32_t h = 2166136261u;
    auto mix = [&](uint32_t v) { h ^= v; h *= 16777619u; };
    mix(static_cast<uint32_t>(kRosterCount));
    mix(static_cast<uint32_t>(kAnimSlotCount));
    for (int i = 0; i < kRosterCount; i++) {
        const FighterDef &f = kRoster[i];
        mix(f.unlocked ? 1u : 0u);
        mix(f.hasDragonForm ? 1u : 0u);
        mix(f.dmgScalePct);
        mix(static_cast<uint32_t>(std::lround(f.walkSpeedMul * 100.0f)));
        mix(f.baseSpecialCount);
        mix(f.dragonSpecialCount);
        for (int n = 0; n < kNormalSlotCount; n++) {
            const NormalHitSpec &nh = f.normals[n];
            mix(nh.hitCount | (nh.hitStart[0] << 8) | (nh.hitEnd[0] << 16) | (nh.reaction << 24));
            mix(static_cast<uint32_t>(nh.dmg) | (static_cast<uint32_t>(nh.reachFwd & 0xFFFF) << 16));
        }
        for (int s = 0; s < f.baseSpecialCount; s++) {
            const FighterMoveSpec &m = f.baseSpecials[s];
            mix(m.tmpl | (m.motion << 8) | (m.costMp << 16) | (m.hitCount << 24));
            mix(static_cast<uint32_t>(m.baseDmg) | (static_cast<uint32_t>(m.reaction) << 16));
        }
        for (int s = 0; s < f.dragonSpecialCount; s++) {
            const FighterMoveSpec &m = f.dragonSpecials[s];
            mix(m.tmpl | (m.motion << 8) | (m.costMp << 16) | (m.hitCount << 24));
            mix(static_cast<uint32_t>(m.baseDmg) | (static_cast<uint32_t>(m.reaction) << 16));
        }
        if (f.unlocked) {
            const std::string spRel = std::string("assets/fighters/") + f.id + ".pack";
            for (const auto &path : AssetCandidates(nullptr, spRel)) {
                std::ifstream pf;
                uint64_t sz = 0;
                if (OpenFileWithSize(path, pf, sz) && HashFighterPackTiming(pf, sz, h)) break;
            }
        }
    }
    return h;
}

const FighterDef &CurFighter() {
    const int idx = std::clamp<int>(g_st.fighterId, 0, kRosterCount - 1);
    return kRoster[kRoster[idx].unlocked ? idx : 1];
}

const FighterMoveSpec *ActiveMoveSpec(uint8_t act) {
    const FighterDef &f = CurFighter();
    if (act >= kActSpec0 && act <= kActSpec5) {
        const int idx = act - kActSpec0;
        return idx < f.baseSpecialCount ? &f.baseSpecials[idx] : nullptr;
    }
    if (act >= kActDSpec0 && act <= kActDSpec3) {
        const int idx = act - kActDSpec0;
        return (f.hasDragonForm && idx < f.dragonSpecialCount) ? &f.dragonSpecials[idx] : nullptr;
    }
    return nullptr;
}

void SetBanner(const char *txt, int ttl = 75) {
    if (!txt || !*txt) return;
    snprintf(g_st.lastBanner, sizeof(g_st.lastBanner), "%s", txt);
    g_st.lastCmdTtl = ttl;
}

uint32_t TextMapBottomBase() {
    const uint32_t map = static_cast<uint32_t>(Ram16(kVars + 0x2A)) << 8;
    if (map >= 0x908000u && map <= 0x928000u) return map + 0x2000u;
    return 0x90A000u;
}

uint16_t AsciiToDinoTile(char ch) {
    if (ch >= 'a' && ch <= 'z') ch = static_cast<char>(ch - 'a' + 'A');
    if (ch == '-') ch = '.';
    if ((ch >= 'A' && ch <= 'Z') || (ch >= '0' && ch <= '9') || ch == '.' || ch == '/' || ch == ':' || ch == ' ') {
        return static_cast<uint16_t>(static_cast<uint8_t>(ch));
    }
    return 0x0020u;
}

void WriteDinoHudText(uint32_t rowAddrBase, int colStart, int maxCols, const char *str, uint16_t attr, uint16_t padAttr = 0x0006u) {
    const size_t len = str ? std::strlen(str) : 0;
    for (int i = 0; i < maxCols; i++) {
        const uint32_t addr = rowAddrBase + static_cast<uint32_t>(colStart + i) * 0x80u;
        if (static_cast<size_t>(i) < len && str[i] != ' ') {
            SetRam16(addr, AsciiToDinoTile(str[i]));
            SetRam16(addr + 2, attr);
        } else {
            SetRam16(addr, 0x0020u);
            SetRam16(addr + 2, padAttr);
        }
    }
}

void ClearOriginalP1Portrait() {
    const uint32_t base = TextMapBottomBase();
    const uint32_t colBase = static_cast<uint32_t>(PlayerHudCol(g_curP));
    for (uint32_t c = 0; c < 3; c++) {
        for (uint32_t r = 0; r < 3; r++) {
            const uint32_t addr = base + 0x08u + (colBase + c) * 0x80u + r * 4u;
            const uint32_t cell = Ram32(addr);
            if (!g_aux.origPortraitSaved && (cell >> 16) != 0x0020u && (cell >> 16) != 0x0000u) {
                g_aux.savedOrigPortrait[c * 3 + r] = cell;
            }
            SetRam16(addr, 0x0020u);
            SetRam16(addr + 2, 0x0000u);
        }
    }
    if (!g_aux.origPortraitSaved && g_aux.savedOrigPortrait[0] != 0) g_aux.origPortraitSaved = 1;
}

void UpdateTopLeftHudName() {
    const uint32_t row35 = TextMapBottomBase() + 0x0Cu;
    const int colBase = PlayerHudCol(g_curP);
    if (!g_aux.origNameSaved) {
        const uint16_t c0 = Ram16(row35 + static_cast<uint32_t>(colBase + 3) * 0x80u);
        if (c0 >= 'A' && c0 <= 'Z') {
            for (int i = 0; i < 8; i++) g_aux.savedOrigName[i] = Ram32(row35 + static_cast<uint32_t>(colBase + 3 + i) * 0x80u);
            g_aux.origNameSaved = 1;
        }
    }
    const FighterDef &f = CurFighter();
    const bool d = g_st.dragonForm != 0 && f.hasDragonForm;
    const char *tag = (d && f.dragonTag[0]) ? f.dragonTag : f.hudTag;
    WriteDinoHudText(row35, colBase + 3, 8, tag, 0x0180u, 0x0006u);
}

void RestoreOriginalP1Portrait() {
    const uint32_t base = TextMapBottomBase();
    const uint32_t colBase = static_cast<uint32_t>(PlayerHudCol(g_curP));
    if (g_aux.origPortraitSaved) {
        for (uint32_t c = 0; c < 3; c++) {
            for (uint32_t r = 0; r < 3; r++) {
                SetRam32(base + 0x08u + (colBase + c) * 0x80u + r * 4u, g_aux.savedOrigPortrait[c * 3 + r]);
            }
        }
    }
    if (g_aux.origNameSaved) {
        for (int i = 0; i < 8; i++) {
            SetRam32(base + 0x0Cu + (colBase + 3u + static_cast<uint32_t>(i)) * 0x80u, g_aux.savedOrigName[i]);
        }
    }
}

void EnsureTallyPortraitBuilt(int playerIdx, int fid) {
    playerIdx = std::clamp(playerIdx, 0, kDdPlayers - 1);
    fid = std::clamp(fid, 0, kRosterCount - 1);
    if (g_tallyPortraitFids[playerIdx] == fid) return;
    g_tallyPortraitFids[playerIdx] = fid;
    uint32_t *dst = g_tallyPortraits[playerIdx];
    const uint32_t bg = PackRgba(16, 22, 42, 255);
    const uint32_t bdOuter = (playerIdx == 0) ? PackRgba(255, 212, 72, 255)
                           : (playerIdx == 1) ? PackRgba(255, 118, 86, 255)
                                              : PackRgba(86, 240, 155, 255);
    const uint32_t bdInner = PackRgba(78, 210, 255, 255);
    for (int y = 0; y < 72; y++) {
        for (int x = 0; x < 72; x++) {
            uint32_t col = bg;
            if (x == 0 || y == 0 || x == 71 || y == 71) col = bdOuter;
            else if (x == 1 || y == 1 || x == 70 || y == 70) col = bdInner;
            dst[y * 72 + x] = col;
        }
    }
    const SelectImg *bust = g_selectPack.loaded ? g_selectPack.Get(3u + static_cast<size_t>(fid) * 7u + 2u) : nullptr;
    const uint32_t *src = bust ? g_selectPack.PixelsFor(*bust) : nullptr;
    if (bust && src && bust->width > 0 && bust->height > 0) {
        const int cropH = std::min<int>(bust->height, bust->width);
        for (int dy = 2; dy < 70; dy++) {
            const int sy = ((dy - 2) * cropH) / 68;
            for (int dx = 2; dx < 70; dx++) {
                const int sx = ((dx - 2) * bust->width) / 68;
                const uint32_t sp = src[sy * bust->width + sx];
                if ((sp >> 24) >= 128u) dst[dy * 72 + dx] = sp | 0xFF000000u;
            }
        }
    } else if (g_packCache[fid].loaded) {
        if (const PackFrame *pfr = g_packCache[fid].GetFrameByTick(kAnimPortraitBase, 0)) {
            if (const uint32_t *psrc = g_packCache[fid].PixelsFor(*pfr)) {
                for (int dy = 2; dy < 70; dy++) {
                    const int sy = ((dy - 2) * pfr->height) / 68;
                    for (int dx = 2; dx < 70; dx++) {
                        const int sx = ((dx - 2) * pfr->width) / 68;
                        const uint32_t sp = psrc[sy * pfr->width + sx];
                        if ((sp >> 24) >= 128u) dst[dy * 72 + dx] = sp | 0xFF000000u;
                    }
                }
            }
        }
    }
}

bool IsJimmyFeatureOn();

void UpdateStageClearTallyPortrait() {
    const uint32_t colRec = kVars + 0x737Eu + static_cast<uint32_t>(g_curP) * 0x20u;
    if (!IsJimmyFeatureOn() || Ram8(kStep) != 0x0C || Ram16(kVars + 0x602) != 0 ||
        Ram8(kVars + 0x4E2) == 0 || Ram8(kVars + 0x735E) != 2 || Ram8(colRec + 6u) == 0 ||
        Ram8(kVars + 0x735F) >= 0x0Eu) {
        g_aux.tallyPortraitActive = 0;
        return;
    }
    const uint32_t base = TextMapBottomBase();
    const uint32_t colAddr = Ram32(colRec);
    if (colAddr < base || colAddr >= base + 0x1E00u) {
        g_aux.tallyPortraitActive = 0;
        return;
    }
    const uint32_t portAddr = colAddr + 0x80u;
    if (!g_aux.tallyPortraitActive) {
        for (uint32_t c = 0; c < 9 && !g_aux.tallyPortraitActive; c++) {
            for (uint32_t r = 0; r < 9; r++) {
                const uint16_t code = Ram16(portAddr + c * 0x80u + r * 4u);
                if (code != 0x0020u && code != 0x0000u) {
                    g_aux.tallyPortraitActive = 1;
                    break;
                }
            }
        }
    }
    if (!g_aux.tallyPortraitActive) return;

    for (uint32_t c = 0; c < 9; c++) {
        for (uint32_t r = 0; r < 9; r++) {
            const uint32_t a = portAddr + c * 0x80u + r * 4u;
            SetRam16(a, 0x0020u);
            SetRam16(a + 2, 0x0000u);
        }
    }
    const uint32_t rel = portAddr - base;
    const int col = static_cast<int>((rel >> 7) & 0x3Fu);
    const int rowInBot = static_cast<int>((rel & 0x7Fu) >> 2);
    g_aux.tallyPortraitX = static_cast<uint16_t>(std::clamp(col * 8, 0, 384 - 72));
    g_aux.tallyPortraitY = static_cast<uint16_t>(std::clamp((rowInBot - 2) * 8, 0, 224 - 72));
    EnsureTallyPortraitBuilt(g_curP, g_st.fighterId);
}

bool IsContinueChooseActive() {
    return IsJimmyFeatureOn() && Ram8(kStep) == 0x0C && Ram16(kVars + 0x602) == 0 && Ram8(CurPlayerAddr() + 0xA2) == 4;
}

void AppendContinueChooseSpriteFor(int p) {
    const int cid = std::clamp<int>(g_pl[p].st.selCursor, 0, kRosterCount - 1);
    const int xPx = PlayerChooseCol(p) * 8;
    if (g_selectPack.loaded) {
        if (const SelectImg *ic = g_selectPack.Get(3u + static_cast<size_t>(cid) * 7u + 0u)) {
            if (const uint32_t *px = g_selectPack.PixelsFor(*ic)) {
                g_pendingSprites.push_back({px, ic->width, ic->height, xPx, 0, 0, false, true});
                return;
            }
        }
    }
    if (g_packCache[cid].loaded) {
        if (const PackFrame *pfr = g_packCache[cid].GetFrameByTick(kAnimPortraitBase, 0)) {
            if (const uint32_t *ppx = g_packCache[cid].PixelsFor(*pfr)) {
                g_pendingSprites.push_back({ppx, pfr->width, pfr->height, xPx + 4, 4, 0, false, true});
            }
        }
    }
}

void CommitContinueChooseIfConfirmed(Machine *machine) {
    if (!g_aux.continueChooseActive || IsContinueChooseActive()) return;
    g_aux.continueChooseActive = 0;
    const uint32_t p1 = CurPlayerAddr();
    if (Ram8(kStep) == 0x0C && Ram8(p1 + 0xA2) == 6) {
        SetRam8(p1 + kCharacter, PickDistinctNativeChar(g_curP));
        const uint8_t chosen = (g_st.selCursor < kRosterCount && kRoster[g_st.selCursor].unlocked)
                                   ? g_st.selCursor
                                   : g_st.fighterId;
        g_st.fighterId = chosen;
        g_st.dragonForm = 0;
        g_st.dragonTimer = 0;
        g_st.quickSkillIdx = 0;
        g_st.chargeMp = 50;
        g_st.action = kActIdle;
        g_st.posH = g_st.velH = g_st.velX = g_st.fracX = 0.0f;
        g_st.wasInStage = 0;
        g_st.stageEntered = 0;
        g_aux.origPortraitSaved = 0;
        g_aux.origNameSaved = 0;
        g_aux.pendingRenderValid = 0;
        if (LoadFighterAtomic(g_st.fighterId, machine, true)) {
            PlayFighterVoice(kVoiceAnnounce, 64 + g_curP * 128, 1, 0.92f);
            PlaySelectTone(3);
        }
    }
}

void RenderContinueChooseOverlay() {
    const uint32_t base = TextMapBottomBase();
    const int colBase = PlayerChooseCol(g_curP);
    // Clear native 4x4 portrait tiles so only the Double Dragon 32x32 icon shows!
    for (uint32_t c = 0; c < 4; c++) {
        for (uint32_t r = 0; r < 4; r++) {
            const uint32_t a = base + 0x08u + (static_cast<uint32_t>(colBase) + c) * 0x80u + r * 4u;
            SetRam16(a, 0x0020u);
            SetRam16(a + 2, 0x0000u);
        }
    }
    const int cid = std::clamp<int>(g_st.selCursor, 0, kRosterCount - 1);
    char hdr[16];
    snprintf(hdr, sizeof(hdr), "%dP SWITCH", g_curP + 1);
    // Keep cols (colBase + 14..15) at row 35 untouched so Cadillacs & Dinosaurs' native countdown timer ticks live!
    WriteDinoHudText(base + 0x08u, colBase + 4, 10, hdr, 0x0182u, 0x0000u);
    WriteDinoHudText(base + 0x0Cu, colBase + 4, 10, kRoster[cid].hudTag, 0x0180u, 0x0000u);
    for (int c = 4; c < 16; c++) {
        const uint32_t a = base + 0x10u + static_cast<uint32_t>(colBase + c) * 0x80u;
        SetRam16(a, 0x0020u);
        SetRam16(a + 2, 0x0000u);
    }
    WriteDinoHudText(base + 0x14u, colBase + 4, 12, g_curP == 0 ? "A/D:CHG J:OK" : "MOVE  ATK:OK", 0x0181u, 0x0000u);
}

bool IsDinoWeaponActionState(uint32_t state32) {
    const uint32_t sub = state32 & 0x00FFFFFFu;
    return sub == 0x000016u || sub == 0x00001Cu || sub == 0x00001Eu ||
           sub == 0x000020u || sub == 0x000022u || sub == 0x000202u;
}

bool IsDinoPickupState(uint32_t state32) {
    return (state32 & 0x00FFFFFFu) == 0x000014u;
}

bool IsFirearmWeapon(uint16_t wepType) {
    return wepType >= 0x204u && wepType <= 0x208u;
}

const char *WeaponShortName(uint16_t wepType, uint16_t wepSubA2 = 0) {
    switch (wepType) {
    case 0x201: return "KNIFE";
    case 0x202: return wepSubA2 == 0x0Cu ? "KNIFE" : "CLUB";
    case 0x203: return wepSubA2 == 0x24u ? "DYNAMITE" : (wepSubA2 == 0x2Cu ? "ROCK" : "GRENADE");
    case 0x204: return "SHOTGUN";
    case 0x205: return "PISTOL";
    case 0x206: return "UZI";
    case 0x207: return "M-16";
    case 0x208: return "BAZOOKA";
    case 0x209: return "TORCH";
    case 0x20A: return "CRATE";
    default: return "WEP";
    }
}

bool IsJimmyFeatureOn() {
    return FeatureOn("jimmy_dd") && g_sharedAux.toggleOff == 0;
}

bool IsStagePlayingFor(int p) {
    const uint32_t pa = Player(p);
    return Ram8(kStep) == 0x0C && Ram16(kVars + 0x602) == 0 && Ram8(pa + 0xA2) == 6 && Ram8(pa + kInPlay) != 0;
}

bool IsJimmyRenderedFor(int p) {
    if (!IsJimmyFeatureOn() || !IsStagePlayingFor(p)) return false;
    const int fid = std::clamp<int>(g_pl[p].st.fighterId, 0, kRosterCount - 1);
    if (!g_packCache[fid].loaded || g_packCache[fid].loadedId != fid) return false;
    if (Ram8(Player(p) + 0x11A) != 0) return false;
    return true;
}

bool IsJimmyRendered() {
    return IsJimmyRenderedFor(g_curP);
}

bool IsSelectScreenActive() {
    return IsJimmyFeatureOn() && g_selectPack.loaded && Ram8(kStep) == 4;
}

bool IsP1HurtOrLocked() {
    const uint32_t p1 = CurPlayerAddr();
    const uint8_t inPlay = Ram8(p1 + kInPlay);
    if ((inPlay != 1 && inPlay != 2) || Ram16(p1 + 0x6C) == 0) return true;
    if (Ram8(p1 + 0x04) != 2) return true;
    if (Ram8(kVars + 0x4DD) != 0) return true;
    if (!g_st.stageEntered && !g_aux.capturedP1Seen) return true;
    const uint32_t sub24 = Ram32(p1 + 0x04) & 0x00FFFFFFu;
    if (sub24 == 0x00042Eu || sub24 == 0x000432u || sub24 == 0x00041Cu) return true;
    const uint8_t s1 = Ram8(p1 + 0x05);
    const uint8_t grp = Ram8(p1 + 0x2E);
    return s1 == 2 || s1 == 6 || grp == 0x0E;
}

bool IsP1TrueHurtOrDead(uint32_t p1) {
    if (Ram16(p1 + 0x6C) == 0) return true;
    const uint8_t s1 = Ram8(p1 + 0x05);
    const uint8_t grp = Ram8(p1 + 0x2E);
    return s1 == 2 || s1 == 6 || grp == 0x0E;
}

bool IsP1VictoryState(uint32_t p1) {
    if (Ram16(p1 + 0x6C) == 0) return false;
    const uint8_t s1 = Ram8(p1 + 0x05);
    if (s1 == 2 || s1 == 6) return false;
    const uint32_t sub24 = Ram32(p1 + 0x04) & 0x00FFFFFFu;
    if (sub24 == 0x000018u || sub24 == 0x000418u || sub24 == 0x00041Au) return true;
    if (Ram8(kVars + 0x503) != 0 && Ram8(kVars + 0x4DD) != 0 && Ram8(p1 + 0x06) != 2 &&
        sub24 != 0x000002u && sub24 != 0x00002Au && sub24 != 0x00041Cu) {
        return true;
    }
    return false;
}

bool IsDinoPlayerVoiceEntry(uint16_t sfxId, uint32_t d1, uint32_t d2, int &outReplacementVoice, int &outPlayerIdx) {
    outReplacementVoice = -1;
    outPlayerIdx = -1;
    const uint16_t ch = static_cast<uint16_t>(d1 >> 16);
    const int panX = static_cast<int>(d1 & 0xFFu) * 384 / 32;
    const int camX = static_cast<int16_t>(Ram16(kVars + 0x744));

    auto pickBestPlayer = [&](int mode) -> int {
        // mode: 0 = death (hp==0), 1 = win, 2 = hurt, 3 = any playing
        int best = -1, bestScore = 1000000;
        for (int p = 0; p < kDdPlayers; p++) {
            if (!IsStagePlayingFor(p)) continue;
            const uint32_t pa = Player(p);
            const int sx = static_cast<int16_t>(Ram16(pa + kX)) - camX;
            int penalty = std::abs(sx - panX);
            if (mode == 0 && Ram16(pa + 0x6C) != 0) penalty += 10000;
            if (mode == 1 && g_pl[p].st.winVoicePlayed != 0) penalty += 5000;
            if (mode == 2 && !IsP1TrueHurtOrDead(pa) && g_pl[p].st.hurtAge > 4) penalty += 5000;
            if (penalty < bestScore) { bestScore = penalty; best = p; }
        }
        return best;
    };

    if (sfxId >= 0x40 && sfxId <= 0x43 && d2 == 0x00400000u) {
        // Match by native character (0x40=Jack..0x43=Mess) if possible, else closest death/win player!
        int deadP = -1;
        for (int p = 0; p < kDdPlayers; p++) {
            if (IsStagePlayingFor(p) && Ram16(Player(p) + 0x6C) == 0) { deadP = p; break; }
        }
        if (deadP >= 0) {
            outReplacementVoice = kVoiceDeath;
            outPlayerIdx = deadP;
        } else {
            outPlayerIdx = pickBestPlayer(1);
            outReplacementVoice = kVoiceWinQuote;
            if (outPlayerIdx >= 0) g_pl[outPlayerIdx].st.winVoicePlayed = 1;
        }
        return true;
    }
    if ((sfxId == 0x44 || sfxId == 0x45) && d2 == 0x02000000u) {
        outReplacementVoice = kVoiceHurtHeavy;
        outPlayerIdx = pickBestPlayer(2);
        return true;
    }
    if ((sfxId == 0x3C || sfxId == 0x3D) && d2 == 0x005608D0u) {
        outReplacementVoice = kVoiceHurtLight;
        outPlayerIdx = pickBestPlayer(2);
        return true;
    }
    if (ch == 7 && d2 == 0x0D000000u && ((sfxId >= 0x46 && sfxId <= 0x48) || (sfxId >= 0x4B && sfxId <= 0x4E))) {
        return true;
    }
    if (ch == 0 && d2 == 0 && (sfxId >= 0x4F && sfxId <= 0x56)) {
        return true;
    }
    return false;
}

void ScrubDinoAllVoices() {
    if (!IsJimmyFeatureOn()) return;
    uint16_t r = Ram16(kVars + 0x36) & 0x3F0u;
    const uint16_t w = Ram16(kVars + 0x34) & 0x3F0u;
    if (r == w) return;
    const int camX = static_cast<int16_t>(Ram16(kVars + 0x744));

    struct SndSlot { uint8_t bytes[16]; };
    std::vector<SndSlot> kept;
    kept.reserve(16);
    uint16_t cur = r;
    bool changed = false;
    while (cur != w) {
        const uint32_t addr = (kVars + 0x3Au) + cur;
        int replVoice = -1;
        int replPlayer = -1;
        if (IsDinoPlayerVoiceEntry(Ram16(addr + 0), Ram32(addr + 2), Ram32(addr + 6), replVoice, replPlayer)) {
            changed = true;
            const int targetP = (replPlayer >= 0) ? replPlayer : 0;
            g_pl[targetP].st.mutedDinoVoices++;
            if (replVoice >= 0 && replPlayer >= 0 && IsStagePlayingFor(replPlayer)) {
                const int sx = static_cast<int16_t>(Ram16(Player(replPlayer) + kX)) - camX;
                PlayFighterVoiceFor(replPlayer, g_pl[replPlayer].st.fighterId, replVoice, sx, 0, 0.95f);
            }
        } else {
            SndSlot s{};
            memcpy(s.bytes, Ram(addr), 16);
            kept.push_back(s);
        }
        cur = static_cast<uint16_t>((cur + 0x10u) & 0x3F0u);
    }
    if (changed) {
        uint16_t outIdx = r;
        for (const auto &s : kept) {
            memcpy(Ram((kVars + 0x3Au) + outIdx), s.bytes, 16);
            outIdx = static_cast<uint16_t>((outIdx + 0x10u) & 0x3F0u);
        }
        SetRam16(kVars + 0x34, outIdx);
    }
}

// --- 9-way Ring Buffer Motion Engine ---
uint8_t RawToDir9Abs(uint16_t raw) {
    const int dx = ((raw & kRight) ? 1 : 0) - ((raw & kLeft) ? 1 : 0);
    const int dy = ((raw & kUp) ? 1 : 0) - ((raw & kDown) ? 1 : 0);
    if (dy < 0) return static_cast<uint8_t>(dx < 0 ? 1 : (dx > 0 ? 3 : 2));
    if (dy > 0) return static_cast<uint8_t>(dx < 0 ? 7 : (dx > 0 ? 9 : 8));
    return static_cast<uint8_t>(dx < 0 ? 4 : (dx > 0 ? 6 : 5));
}

uint8_t RelDir9(uint8_t absDir9, uint8_t facing) {
    if (facing != 0) return absDir9;
    switch (absDir9) {
    case 1: return 3; case 3: return 1; case 4: return 6;
    case 6: return 4; case 7: return 9; case 9: return 7;
    default: return absDir9;
    }
}

void RbPush(uint8_t absDir9, int32_t tick) {
    g_st.rb[g_st.rbHead] = {absDir9, tick};
    g_st.rbHead = static_cast<uint8_t>((g_st.rbHead + 1) % kRbCap);
    if (g_st.rbCount < kRbCap) g_st.rbCount++;
}

void RbClear() { g_st.rbCount = 0; g_st.rbHead = 0; }

int32_t RbMatchSeq(uint8_t facing, const uint8_t *seq, int len, int32_t now, int32_t maxGap, int32_t maxAge,
                   bool allowLast3Or6 = false) {
    if (g_st.rbCount == 0 || len <= 0) return -1;
    int need = len - 1;
    int32_t prevT = -1;
    for (int back = 0; back < static_cast<int>(g_st.rbCount); back++) {
        const int idx = (static_cast<int>(g_st.rbHead) - 1 - back + kRbCap) % kRbCap;
        const DirSample &s = g_st.rb[idx];
        const uint8_t rd = RelDir9(s.dir9, facing);
        if (need == len - 1) {
            if (now - s.tick > maxAge) return -1;
            const bool ok = (rd == seq[need]) || (allowLast3Or6 && seq[need] == 3 && (rd == 3 || rd == 6));
            if (ok) { prevT = s.tick; if (--need < 0) return s.tick; }
        } else {
            if (prevT - s.tick > maxGap) return -1;
            if (rd == seq[need]) { prevT = s.tick; if (--need < 0) return s.tick; }
        }
    }
    return -1;
}

int32_t RbMatch3(uint8_t f, uint8_t a, uint8_t b, uint8_t c, int32_t now, int32_t gap, int32_t age, bool dpRelax = false) {
    const uint8_t s[3] = {a, b, c};
    return RbMatchSeq(f, s, 3, now, gap, age, dpRelax);
}

int32_t RbMatch4(uint8_t f, uint8_t a, uint8_t b, uint8_t c, uint8_t d, int32_t now, int32_t gap, int32_t age) {
    const uint8_t s[4] = {a, b, c, d};
    return RbMatchSeq(f, s, 4, now, gap, age, false);
}

int32_t RbMatch6(uint8_t f, uint8_t a, uint8_t b, uint8_t c, uint8_t d, uint8_t e, uint8_t g, int32_t now, int32_t gap, int32_t age) {
    const uint8_t s[6] = {a, b, c, d, e, g};
    return RbMatchSeq(f, s, 6, now, gap, age, false);
}

void EnqueueDinoHitSfx(uint16_t sfxId, int screenX) {
    if (RunningAhead()) return;
    const uint16_t w = Ram16(kVars + 0x34);
    const uint16_t next = static_cast<uint16_t>((w + 0x10u) & 0x3F0u);
    if (next == Ram16(kVars + 0x36)) return;
    const int pan = std::clamp(screenX * 32 / 384, 0, 32);
    const uint32_t slot = (kVars + 0x3Au) + w;
    SetRam16(slot + 0, sfxId);
    SetRam32(slot + 2, 0x00032000u | static_cast<uint32_t>(pan));
    SetRam32(slot + 6, 0x15000000u);
    SetRam16(kVars + 0x34, next);
}

uint64_t DecodeBcdScore(uint32_t bcd) {
    uint64_t val = 0;
    for (int sh = 28; sh >= 0; sh -= 4) val = val * 10 + ((bcd >> sh) & 0xFu);
    return val;
}

uint32_t EncodeBcdScore(uint64_t val) {
    val = std::min<uint64_t>(val, 99999999);
    uint32_t out = 0;
    uint64_t div = 10000000ull;
    for (int sh = 28; sh >= 0; sh -= 4) {
        out |= (static_cast<uint32_t>((val / div) % 10ull) << sh);
        div /= 10ull;
    }
    return out;
}

void AddBcdScore(uint32_t p1, uint32_t points) {
    const uint32_t out = EncodeBcdScore(DecodeBcdScore(Ram32(p1 + kScore)) + points);
    SetRam32(p1 + kScore, out);
    SetRam32(p1 + 0x110, out);
    if (g_st.action == kActDinoPickup && !g_st.pendingPickupHandled && (g_st.pendingPickupType >> 8) == 4) {
        g_aux.scoreAddedDuringPickup += points;
    }
}

void GrantCharge(int delta) {
    g_st.chargeMp = std::clamp(g_st.chargeMp + delta, 0, kMaxCharge);
}

int16_t RomS16(uint32_t addr) {
    const uint8_t *p = Program(addr);
    return static_cast<int16_t>((static_cast<uint16_t>(p[0]) << 8) | p[1]);
}

int16_t GetGroundH(uint32_t p1) {
    return static_cast<int16_t>(Ram16(p1 + 0x54));
}

int FindSplitForZ(int16_t z) {
    int split = 0;
    const uint16_t cnt = std::min<uint16_t>(g_sharedAux.frameObjDepthCount, static_cast<uint16_t>(kMaxObjDepths));
    for (uint16_t i = 0; i < cnt; i++) {
        if (g_sharedAux.frameObjDepths[i].z < z) split = std::max(split, static_cast<int>(g_sharedAux.frameObjDepths[i].slot) + 1);
    }
    return split;
}

void ForceDinoIdle(uint32_t p1) {
    SetRam32(p1 + 0x04, 0x02000000u);
    SetRam8(p1 + 0x06, 0);
    SetRam8(p1 + 0x07, 0);
    SetRam8(p1 + 0x51, 0);
    SetRam8(p1 + 0x49, 0);
    SetRam32(p1 + 0x18, 0);
    SetRam32(p1 + 0x1C, 0);
}

void MoveP1X(uint32_t p1, float dx) {
    g_st.fracX += dx;
    const int step = static_cast<int>(std::trunc(g_st.fracX));
    if (step == 0) return;
    g_st.fracX -= static_cast<float>(step);
    const int camX = static_cast<int16_t>(Ram16(kVars + 0x744));
    const int curX = static_cast<int16_t>(Ram16(p1 + kX));
    const int nx = std::clamp(curX + step, camX + 18, camX + 366);
    SetRam32(p1 + kX, static_cast<uint32_t>(static_cast<int32_t>(static_cast<int16_t>(nx)) << 16));
}

struct Box3D { int xMin, xMax, hMin, hMax, zMin, zMax; };

bool BoxesOverlap(const Box3D &a, const Box3D &b) {
    return a.xMin <= b.xMax && b.xMin <= a.xMax &&
           a.hMin <= b.hMax && b.hMin <= a.hMax &&
           a.zMin <= b.zMax && b.zMin <= a.zMax;
}

bool GetDinoEntityHurtbox(uint32_t ent, bool isBarrel, Box3D &out) {
    const int ex = static_cast<int16_t>(Ram16(ent + 0x08));
    const int eh = static_cast<int16_t>(Ram16(ent + 0x0C));
    const int ez = static_cast<int16_t>(Ram16(ent + 0x10));
    const uint8_t ef = Ram8(ent + 0x24);
    const uint32_t boxBase = Ram32(ent + 0x44) & 0x00FFFFFFu;
    const uint8_t boxIdx = Ram8(ent + 0x48);
    if (boxIdx != 0) {
        const uint32_t addr = boxBase + static_cast<uint32_t>(boxIdx) * 12u;
        if (InProgram(addr) && InProgram(addr + 10u)) {
            int zOff = RomS16(addr + 0), zLen = std::max<int>(RomS16(addr + 2), 14);
            int xOff = RomS16(addr + 4), xLen = std::max<int>(RomS16(addr + 6), 16);
            int hOff = RomS16(addr + 8), hLen = std::max<int>(RomS16(addr + 10), 24);
            if (ef != 0) xOff = -xOff - xLen;
            out = {ex + xOff, ex + xOff + xLen, eh + hOff, eh + hOff + hLen, ez + zOff, ez + zOff + zLen};
            return true;
        }
    }
    if (isBarrel) {
        out = {ex - 20, ex + 20, eh, eh + 48, ez - 14, ez + 14};
        return true;
    }
    return false;
}

bool HasCloseEnemyInFront(uint32_t p1) {
    const int px = static_cast<int16_t>(Ram16(p1 + kX));
    const int pz = static_cast<int16_t>(Ram16(p1 + kY));
    const int dir = g_st.facing != 0 ? 1 : -1;
    for (uint32_t i = 0; i < 24; i++) {
        const uint32_t e = 0xFFC8F4u + i * 0xE0u;
        if (Ram8(e) != 1 || Ram16(e + 0x6C) == 0) continue;
        const int dx = (static_cast<int16_t>(Ram16(e + 0x08)) - px) * dir;
        const int dz = std::abs(static_cast<int16_t>(Ram16(e + 0x10)) - pz);
        if (dx >= -8 && dx <= 54 && dz <= 22) return true;
    }
    return false;
}

uint8_t NextHitId() {
    const uint8_t base = static_cast<uint8_t>(1 + g_curP * 84);
    if (g_st.hitSeq < base || g_st.hitSeq >= static_cast<uint8_t>(base + 83)) g_st.hitSeq = base;
    else g_st.hitSeq++;
    return g_st.hitSeq;
}

uint16_t ScaleFighterDmg(uint16_t raw) {
    const FighterDef &f = CurFighter();
    uint16_t d = static_cast<uint16_t>((static_cast<uint32_t>(raw) * f.dmgScalePct + 50u) / 100u);
    if (g_st.dragonForm) d = static_cast<uint16_t>((d * 5u + 3u) / 4u);
    return d;
}

// Identifies ALL dinosaurs, bosses, and vehicles with custom 68k hurt tables (not using universal 0x02A606).
// Prevents out-of-bounds hurt-table jumps such as Stage 2 Triceratops MACK (e+0x20=0x0098 -> 0x0584C8)!
bool IsCustomReactionEnemy(uint32_t e) {
    const uint8_t eClass = Ram8(e + 0x63);
    const uint8_t e2e = Ram8(e + 0x2E);
    if (eClass != 0 || e2e == 0x04u || Ram8(e + 0x87) != 0) return true;
    switch (Ram16(e + 0x20)) {
    case 0x0010u:
    case 0x0054u: case 0x0058u: case 0x005Cu: case 0x0060u:
    case 0x0070u: case 0x0074u: case 0x0078u: case 0x007Cu:
    case 0x0094u: case 0x0098u:
    case 0x00A4u:
    case 0x00E0u: case 0x00E4u: case 0x00E8u: case 0x00ECu: case 0x00F0u:
    case 0x0140u: case 0x0144u: case 0x0148u:
    case 0x017Cu:
        return true;
    default:
        return false;
    }
}

void SpawnHitFx(float x, float h, float z, uint8_t facing, int animSlot = kAnimMeleeHitHeavy) {
    const uint8_t slot = static_cast<uint8_t>(animSlot);
    for (int i = 0; i < kMaxHitFx; i++) {
        if (!g_st.hitFx[i].active) { g_st.hitFx[i] = {1, facing, slot, 0, x, h, z, 0}; return; }
    }
    g_st.hitFx[0] = {1, facing, slot, 0, x, h, z, 0};
}

int ApplyAttackBox(const Box3D &atk, int attackerX, uint8_t hitId, uint16_t dmg, uint8_t stun,
                   uint8_t reaction, uint8_t hitstopEnemy, uint16_t sfxId, bool isProjectile, bool piercing = false,
                   uint32_t skipEnt = 0, WaveProj *proj = nullptr) {
    const uint32_t p1 = CurPlayerAddr();
    const int camX = static_cast<int16_t>(Ram16(kVars + 0x744));
    dmg = ScaleFighterDmg(dmg);
    int hits = 0;

    for (uint32_t i = 0; i < 24; i++) {
        const uint32_t e = 0xFFC8F4u + i * 0xE0u;
        if (e == skipEnt || Ram8(e + 0x00) != 1 || Ram8(e + 0x04) != 2) continue;
        const uint8_t e2e = Ram8(e + 0x2E);
        if (e2e == 0x08u || e2e == 0x0Au || e2e == 0x0Eu) continue; // untargetable/cutscene state (original 0x0109B2)
        const uint16_t oldHp = Ram16(e + 0x6C);
        if (oldHp == 0) continue;
        if (proj != nullptr) {
            if (proj->enemyHits[i] >= proj->maxHitsPerEnemy || proj->enemyCd[i] > 0) continue;
        } else if (Ram8(e + 0x5E) == hitId) {
            continue;
        }

        Box3D hurt{};
        if (!GetDinoEntityHurtbox(e, false, hurt) || !BoxesOverlap(atk, hurt)) continue;

        const int ex = static_cast<int16_t>(Ram16(e + 0x08));
        const int eh = static_cast<int16_t>(Ram16(e + 0x0C));
        const int ez = static_cast<int16_t>(Ram16(e + 0x10));
        const uint16_t newHp = oldHp > dmg ? static_cast<uint16_t>(oldHp - dmg) : 0;
        uint8_t baseReact = reaction;
        uint8_t appliedHitId = hitId;
        if (proj != nullptr) {
            if (proj->maxHitsPerEnemy > 1 && (proj->enemyHits[i] + 1u) < proj->maxHitsPerEnemy) {
                baseReact = 0x02; // Multi-hit Super beams & pillars shred in-place before the final launch hit
            }
            proj->enemyHits[i]++;
            proj->enemyCd[i] = proj->hitInterval;
            appliedHitId = NextHitId();
        }
        uint8_t useReaction = (newHp == 0 && baseReact < 0x04) ? 0x04 : baseReact;
        if (IsCustomReactionEnemy(e) && useReaction > 0x04) useReaction = 0x04;

        SetRam8(e + 0x5E, appliedHitId);
        SetRam8(e + 0x02, 0);
        SetRam16(e + 0x68, static_cast<uint16_t>(p1 & 0xFFFFu));
        SetRam8(e + 0x00, 2);
        SetRam32(e + 0x04, 0x02020000u | (static_cast<uint32_t>(useReaction) << 8));
        SetRam8(e + 0x7A, 0);
        SetRam8(e + 0x7B, useReaction);
        SetRam16(e + 0x6E, oldHp);
        SetRam16(e + 0x6C, newHp);
        const uint8_t oldPoise = Ram8(e + 0x78);
        uint8_t newPoise = oldPoise > stun ? static_cast<uint8_t>(oldPoise - stun) : 0;
        // Narrow poise floor (F11): keep enemies standing ONLY during active chain combos, multi-hit normal
        // lead-in hits, or multi-hit specials/beams so standalone light pokes still respect native poise!
        const int nIdx = (g_st.action >= kActLpFar && g_st.action <= kActAirHk)
                             ? static_cast<int>(g_st.action - kActLpFar)
                             : ((g_st.action >= kActCrouchLp && g_st.action <= kActCrouchHp)
                                    ? (13 + static_cast<int>(g_st.action - kActCrouchLp))
                                    : -1);
        const bool isMultiHitNormalLead = (nIdx >= 0 && CurFighter().normals[nIdx].hitCount > 1);
        const bool isSpecialAct = (g_st.action >= kActSpec0 && g_st.action <= kActDSpec3);
        const bool keepStanding = (g_aux.inChainCombo != 0) || isSpecialAct ||
                                  (proj != nullptr && proj->maxHitsPerEnemy > 1) || isMultiHitNormalLead;
        if (useReaction < 0x04 && newHp > 0 && newPoise == 0 && keepStanding) newPoise = 1;
        SetRam8(e + 0x78, newPoise);
        SetRam8(e + 0x59, hitstopEnemy);
        SetRam8(e + 0x24, attackerX > ex ? 1 : 0);
        SetRam8(e + 0x9A, 0);

        EnqueueDinoHitSfx(sfxId, ex - camX);
        AddBcdScore(p1, newHp == 0 ? 500 : 100);
        const int fxSlot = isProjectile ? kAnimProjHit
                                        : ((baseReact == 0x00 && stun <= 8) ? kAnimMeleeHitLight : kAnimMeleeHitHeavy);
        SpawnHitFx(static_cast<float>(ex), static_cast<float>(eh + 42), static_cast<float>(ez - 1),
                   attackerX <= ex ? 1 : 0, fxSlot);
        GrantCharge(isProjectile ? 12 : 10);
        g_st.totalHitsLanded++;
        if (isProjectile) g_st.totalWaveHits++;
        hits++;
        if (isProjectile && !piercing) break;
    }

    // Pool 1 (0xFF8874): ONLY breakable containers (0x20 == 0x0014) in intact ground state (NEVER dropped Food/Treasure/Weapon/Ammo!)
    // Pool 3 (0xFFB6F4): Breakable stage doors, fences, walls & obstacles matching ALL 5 ROM $4BFA (0x671C/0x6724) handlers:
    //   0x0000 (074FA2 walls/glass), 0x0004 (075238 props), 0x0030 (078B52/078FC0 Stage 4 Garage chain-link iron gate),
    //   0x00A0 (0836A4 stage barriers), 0x00B4 (083E0C boss-room destructible props).
    if (!isProjectile || hits == 0 || piercing) {
        auto hitDestructible = [&](uint32_t b, bool fallbackBox, bool alwaysEnterHitState, bool grantScore) -> bool {
            const uint16_t oldHp = Ram16(b + 0x6C);
            if (oldHp == 0 || Ram8(b + 0x5E) == hitId) return false;

            Box3D hurt{};
            if (!GetDinoEntityHurtbox(b, fallbackBox, hurt) || !BoxesOverlap(atk, hurt)) return false;
            const int bx = static_cast<int16_t>(Ram16(b + 0x08));
            const int bh = static_cast<int16_t>(Ram16(b + 0x0C));
            const int bz = static_cast<int16_t>(Ram16(b + 0x10));
            const uint16_t bdmg = std::max<uint16_t>(2, dmg / 2);
            const uint16_t newHp = oldHp > bdmg ? static_cast<uint16_t>(oldHp - bdmg) : 0;

            SetRam8(b + 0x5E, hitId);
            SetRam8(b + 0x02, 0);
            SetRam16(b + 0x68, static_cast<uint16_t>(p1 & 0xFFFFu));
            // 68k 010D5E ALWAYS writes 0x04000000 on hit for Pool 3 stage doors/gates (e.g. Stage 4 iron gate 07900E)!
            if (alwaysEnterHitState || newHp == 0) SetRam32(b + 0x04, 0x04000000u);
            SetRam8(b + 0x7A, 0);
            SetRam16(b + 0x6E, oldHp);
            SetRam16(b + 0x6C, newHp);
            SetRam8(b + 0x59, 6);
            EnqueueDinoHitSfx(0x3Au, bx - camX);
            if (grantScore) AddBcdScore(p1, 50);
            SpawnHitFx(static_cast<float>(bx), static_cast<float>(std::max<int>(bh + 28, GetGroundH(p1) + 32)),
                       static_cast<float>(bz - 1), attackerX <= bx ? 1 : 0,
                       isProjectile ? kAnimProjHit : kAnimMeleeHitHeavy);
            g_st.totalBarrelsHit++;
            hits++;
            return true;
        };

        for (uint32_t i = 0; i < 24; i++) {
            const uint32_t b = 0xFF8874u + i * 0xC0u;
            if (Ram8(b + 0x00) != 1 || Ram16(b + 0x20) != 0x0014u) continue;
            if (Ram8(b + 0x04) != 2 || Ram8(b + 0x05) != 0) continue;
            if (hitDestructible(b, true, false, true) && isProjectile && !piercing) break;
        }

        if (!isProjectile || hits == 0 || piercing) {
            for (uint32_t i = 0; i < 24; i++) {
                const uint32_t b = 0xFFB6F4u + i * 0xC0u;
                const uint8_t st0 = Ram8(b + 0x00);
                if ((st0 & 1u) == 0u || (st0 & 2u) != 0u) continue;
                const uint16_t t20 = Ram16(b + 0x20);
                if (t20 != 0x0000u && t20 != 0x0004u && t20 != 0x0030u && t20 != 0x00A0u && t20 != 0x00B4u) continue;
                if (Ram8(b + 0x04) != 2) continue;
                // Stage 4 Garage chain-link iron gate (t20 == 0x0030, 078FC0..079008): only breakable after wave-clear sets b+0x05 == 2!
                if (t20 == 0x0030u && Ram8(b + 0x05) != 2) continue;
                if (Ram8(b + 0x48) == 0 || (Ram32(b + 0x44) & 0x00FFFFFFu) == 0u) continue;
                if (hitDestructible(b, false, true, false) && isProjectile && !piercing) break;
            }
        }
    }
    return hits;
}

int ActionToAnim(uint8_t act) {
    const bool d = g_st.dragonForm != 0 && CurFighter().hasDragonForm;
    if (const FighterMoveSpec *sp = ActiveMoveSpec(act)) return sp->animSlot;
    switch (act) {
    case kActIdle:       return d ? kAnimDIdle : kAnimIdle;
    case kActWalk:       return d ? kAnimDWalk : kAnimWalk;
    case kActRun:        return d ? kAnimDRun : kAnimRun;
    case kActJump:       return d ? kAnimDJump : kAnimJump;
    case kActDinoPickup: return d ? kAnimDJump : kAnimJump;
    case kActDinoWeapon: return d ? kAnimDHp : kAnimHpFar;
    case kActGrabHold:   return d ? kAnimDGrabHold : kAnimGrabHold;
    case kActGrabKnee:   return d ? kAnimDGrabKnee : kAnimGrabKnee;
    case kActGrabThrow:  return d ? kAnimDGrabThrow : kAnimGrabThrow;
    case kActRunPunch:   return d ? kAnimDHp : kAnimHpFar;
    case kActRunKick:    return d ? kAnimDAirHk : kAnimAirHk;
    case kActLpFar:      return d ? kAnimDLp : kAnimLpFar;
    case kActLpClose:    return d ? kAnimDLp : kAnimLpClose;
    case kActLk:         return d ? kAnimDLk : kAnimLk;
    case kActLkClose:    return d ? kAnimDLkClose : kAnimLkClose;
    case kActHpFar:      return d ? kAnimDHp : kAnimHpFar;
    case kActHpClose:    return d ? kAnimDHp : kAnimHpClose;
    case kActHkFar:      return d ? kAnimDHk : kAnimHkFar;
    case kActHkClose:    return d ? kAnimDHkClose : kAnimHkClose;
    case kActLowSweep:   return d ? kAnimDLowSweep : kAnimLowSweep;
    case kActCrouch:     return d ? kAnimDCrouch : kAnimCrouch;
    case kActCrouchLp:   return d ? kAnimDCrouchLp : kAnimCrouchLp;
    case kActCrouchLk:   return d ? kAnimDCrouchLk : kAnimCrouchLk;
    case kActCrouchHp:   return d ? kAnimDCrouchHp : kAnimCrouchHp;
    case kActAirLp:      return d ? kAnimDAirLp : kAnimAirLp;
    case kActAirLk:      return d ? kAnimDAirLk : kAnimAirLk;
    case kActAirHp:      return d ? kAnimDAirHp : kAnimAirHp;
    case kActAirHk:      return d ? kAnimDAirHk : kAnimAirHk;
    default:             return d ? kAnimDIdle : kAnimIdle;
    }
}

int NormalSpecIndex(uint8_t act) {
    if (act >= kActLpFar && act <= kActAirHk) return static_cast<int>(act - kActLpFar);
    if (act >= kActCrouchLp && act <= kActCrouchHp) return 13 + static_cast<int>(act - kActCrouchLp);
    return -1;
}

bool IsLocomotion(uint8_t act)     { return act == kActIdle || act == kActWalk || act == kActRun || act == kActCrouch; }
bool IsNativeDinoAction(uint8_t a) { return a == kActDinoPickup || a == kActDinoWeapon; }
bool IsGrabAction(uint8_t act)     { return act == kActGrabHold || act == kActGrabKnee || act == kActGrabThrow; }
bool IsGroundNormal(uint8_t act)   { return (act >= kActLpFar && act <= kActLowSweep) || (act >= kActCrouchLp && act <= kActCrouchHp); }
bool IsAirNormal(uint8_t act)      { return act >= kActAirLp && act <= kActAirHk; }
bool IsCommittedAttack(uint8_t a)  { return (a >= kActRunPunch && a <= kActDSpec3) || (a >= kActCrouchLp && a <= kActCrouchHp); }

int NormalTier(uint8_t act) {
    if (act == kActLpFar || act == kActLpClose || act == kActCrouchLp) return 1;
    if (act == kActLk || act == kActLkClose || act == kActCrouchLk) return 2;
    if (act == kActHpFar || act == kActHpClose || act == kActCrouchHp) return 3;
    if (act == kActHkFar || act == kActHkClose || act == kActLowSweep) return 4;
    return 0;
}

int VoiceForAction(uint8_t act) {
    if (const FighterMoveSpec *sp = ActiveMoveSpec(act)) {
        const VoiceEntry *ve = g_voices.Get(sp->voiceSlot);
        return (ve && ve->sampleCount > 8) ? static_cast<int>(sp->voiceSlot) : static_cast<int>(kVoiceAtkHeavy);
    }
    switch (act) {
    case kActGrabKnee: return (g_st.grabHits & 1) ? kVoiceAtkLK : kVoiceAtkLP;
    case kActGrabThrow:
    case kActRunKick:  return kVoiceAtkThrow;
    case kActRunPunch:
    case kActHpFar:
    case kActHpClose:
    case kActHkFar:
    case kActHkClose:
    case kActCrouchHp:
    case kActLowSweep:
    case kActAirHp:
    case kActAirHk:    return kVoiceAtkHeavy;
    case kActLpFar:
    case kActLpClose:
    case kActCrouchLp:
    case kActAirLp:    return kVoiceAtkLP;
    case kActLk:
    case kActLkClose:
    case kActCrouchLk:
    case kActAirLk:    return kVoiceAtkLK;
    default:           return -1;
    }
}

// --- Safe Grab & Thrown-Enemy Bowling System (Protects Dinosaurs & Bosses from 000584C8 crash!) ---
bool IsEnemyGrabbable(uint32_t e) {
    if (IsEnemyClaimedByOtherPlayer(e)) return false;
    if (Ram8(e + 0x00) != 1 || Ram8(e + 0x04) != 2 || Ram16(e + 0x6C) == 0) return false;
    if (Ram8(e + 0x51) != 0 || Ram8(e + 0x05) != 0 || Ram8(e + 0x48) == 0) return false;
    if (IsCustomReactionEnemy(e) || Ram8(e + 0x2E) != 0 || Ram16(e + 0x20) == 0x00D0u) return false;
    return true;
}

void SyncGrabbedEnemy(uint32_t p1) {
    const uint32_t e = g_st.grabTarget;
    if (e == 0 || Ram8(e + 0x00) == 0) return;
    const int px = static_cast<int16_t>(Ram16(p1 + kX));
    const int pz = static_cast<int16_t>(Ram16(p1 + kY));
    const int dir = g_st.facing != 0 ? 1 : -1;
    SetRam32(e + 0x08, static_cast<uint32_t>(static_cast<int32_t>(static_cast<int16_t>(px + dir * 24)) << 16));
    SetRam16(e + 0x0C, static_cast<uint16_t>(GetGroundH(p1)));
    SetRam32(e + 0x10, static_cast<uint32_t>(static_cast<int32_t>(static_cast<int16_t>(pz - 1)) << 16));
    SetRam8(e + 0x24, g_st.facing ? 0 : 1);
    SetRam8(e + 0x2E, 0);
    SetRam8(e + 0x59, 6);
}

void ReleaseGrabTarget(bool knockedDown) {
    const uint32_t e = g_st.grabTarget;
    if (e != 0 && Ram8(e + 0x00) != 0) {
        SetRam8(e + 0x2E, 0);
        SetRam8(e + 0x51, 0);
        if (knockedDown) {
            SetRam32(e + 0x04, 0x02020400u);
            SetRam8(e + 0x7B, 0x04);
            SetRam8(e + 0x59, 6);
        } else {
            SetRam8(e + 0x00, 1);
            SetRam32(e + 0x04, 0x02000000u);
            SetRam8(e + 0x59, 0);
        }
    }
    g_st.grabTarget = 0;
    g_st.grabCooldown = 26;
}

void LaunchThrownEnemy(uint32_t p1, uint32_t e, uint8_t throwDir) {
    const int px = static_cast<int16_t>(Ram16(p1 + kX));
    const int pz = static_cast<int16_t>(Ram16(p1 + kY));
    g_st.thrownEnemy = e;
    g_aux.thrownEnemyType = Ram16(e + 0x20);
    g_aux.thrownEnemySettled = 0;
    g_st.thrownDir = throwDir;
    g_st.thrownTimer = 0;
    g_st.thrownHitId = NextHitId();
    g_st.thrownX = static_cast<float>(px + (throwDir ? 14 : -14));
    g_st.thrownH = 38.0f;
    g_st.thrownVx = throwDir ? 7.8f : -7.8f;
    g_st.thrownVh = 3.2f;
    g_st.thrownZ = static_cast<float>(pz);
    g_st.totalThrows++;
    SetRam8(e + 0x00, 2);
    SetRam16(e + 0x68, static_cast<uint16_t>(p1 & 0xFFFFu));
    SetRam16(e + 0x6E, Ram16(e + 0x6C));
    SetRam32(e + 0x04, 0x02020600u);
    SetRam8(e + 0x2E, 0);
    SetRam8(e + 0x51, 1);
    SetRam8(e + 0x59, 4);
}

// Safely unwind an in-flight thrown enemy when interrupted (F8 toggle, stage exit, death, or slot reuse: F07)
void AbortThrownEnemy(uint32_t p1) {
    const uint32_t e = g_st.thrownEnemy;
    g_st.thrownEnemy = 0;
    if (e == 0 || g_aux.thrownEnemySettled) {
        g_aux.thrownEnemyType = 0;
        g_aux.thrownEnemySettled = 0;
        return;
    }
    const bool stillOwned = (Ram8(e + 0x00) != 0) &&
                            (Ram16(e + 0x20) == g_aux.thrownEnemyType) &&
                            (Ram16(e + 0x68) == static_cast<uint16_t>(p1 & 0xFFFFu)) &&
                            (Ram8(e + 0x51) != 0);
    if (stillOwned) {
        const int16_t groundH = GetGroundH(p1);
        const uint16_t hp = Ram16(e + 0x6C);
        SetRam16(e + 0x0C, static_cast<uint16_t>(groundH));
        SetRam32(e + 0x18, 0);
        SetRam32(e + 0x1C, 0);
        SetRam8(e + 0x2E, 0);
        SetRam8(e + 0x51, 0);
        if (hp == 0) {
            SetRam8(e + 0x00, 2);
            SetRam32(e + 0x04, 0x02020600u);
            SetRam8(e + 0x7A, 0);
            SetRam8(e + 0x7B, 0x06);
            SetRam8(e + 0x59, 6);
        } else {
            SetRam8(e + 0x00, 1);
            SetRam32(e + 0x04, 0x02000000u);
            SetRam8(e + 0x7A, 0);
            SetRam8(e + 0x7B, 0);
            SetRam8(e + 0x59, 0);
        }
    }
    g_aux.thrownEnemyType = 0;
    g_aux.thrownEnemySettled = 1;
}

void ReleaseCmdGrabTarget(bool knockedDown) {
    const uint32_t e = g_st.cmdGrabTarget;
    if (e != 0 && Ram8(e + 0x00) != 0) {
        const int16_t groundH = GetGroundH(CurPlayerAddr());
        SetRam16(e + 0x0C, static_cast<uint16_t>(groundH));
        SetRam32(e + 0x18, 0);
        SetRam32(e + 0x1C, 0);
        SetRam8(e + 0x2E, 0);
        SetRam8(e + 0x51, 0);
        if (knockedDown || Ram16(e + 0x6C) == 0) {
            SetRam8(e + 0x00, 2);
            SetRam32(e + 0x04, 0x02020600u);
            SetRam8(e + 0x7A, 0);
            SetRam8(e + 0x7B, 0x06);
            SetRam8(e + 0x59, 6);
        } else {
            SetRam8(e + 0x00, 1);
            SetRam32(e + 0x04, 0x02000000u);
            SetRam8(e + 0x7A, 0);
            SetRam8(e + 0x7B, 0);
            SetRam8(e + 0x59, 0);
        }
    }
    g_st.cmdGrabTarget = 0;
    g_st.cmdGrabStyle = 0;
}

void SyncCmdGrabbedEnemy(uint32_t p1, int frameIdx, int totalFrames) {
    const uint32_t e = g_st.cmdGrabTarget;
    if (e == 0 || Ram8(e + 0x00) == 0) { g_st.cmdGrabTarget = 0; return; }
    const int camX = static_cast<int16_t>(Ram16(kVars + 0x744));
    const int px = static_cast<int16_t>(Ram16(p1 + kX));
    const int pz = static_cast<int16_t>(Ram16(p1 + kY));
    const int16_t groundH = GetGroundH(p1);
    const int pH = static_cast<int>(std::round(g_st.posH));
    const int dir = g_st.facing != 0 ? 1 : -1;

    int ex = px + dir * 24;
    int eh = groundH + pH + 34;
    int ez = pz - 1;
    uint8_t eFace = g_st.facing ? 0 : 1;

    if (g_st.cmdGrabStyle == 1) {
        // Giant Swing 360-degree high-speed horizontal spin around the grappler!
        const float angle = static_cast<float>(frameIdx) * 1.05f;
        const float cx = std::cos(angle);
        const float sx = std::sin(angle);
        ex = px + static_cast<int>(std::round(cx * 44.0f)) * dir;
        eh = groundH + 34 + static_cast<int>(std::round(sx * 7.0f));
        ez = pz + (sx >= 0.0f ? -2 : 2);
        eFace = (cx >= 0.0f) ? (g_st.facing ? 0 : 1) : g_st.facing;
        if ((g_st.actAge % 9) == 0) {
            EnqueueDinoHitSfx(0x39u, ex - camX);
            SpawnHitFx(static_cast<float>(ex), static_cast<float>(eh + 10), static_cast<float>(ez - 1), g_st.facing);
        }
    } else if (g_st.cmdGrabStyle == 2) {
        // Overhead Bearhug / Powerbomb Lift & Slam (Abobo Hyper Bomb, Burnov Hell Dive)
        const float prog = static_cast<float>(frameIdx) / static_cast<float>(std::max(1, totalFrames - 2));
        if (prog < 0.72f) {
            ex = px + dir * 10;
            eh = groundH + pH + 54 + static_cast<int>(std::round(prog * 22.0f));
        } else {
            ex = px + dir * 26;
            eh = groundH + std::max(0, static_cast<int>(std::round((1.0f - prog) * 90.0f)));
        }
        ez = pz - 1;
    } else if (g_st.cmdGrabStyle == 4) {
        // Lock-On Flurry Rush (Cheng-Fu Suiko Ranbu / Shuko Kirin): pin enemy right in front while advancing & pummeling!
        const int jitter = ((g_st.actAge & 2) != 0) ? 2 : -1;
        ex = px + dir * (28 + jitter);
        eh = groundH;
        ez = pz - 1;
        eFace = g_st.facing ? 0 : 1;
    } else if (g_st.cmdGrabStyle == 5) {
        // Shuko Byakko: Stage 1 (f < 14) pinned directly under Shuko's stomping boots; Stage 2 (f >= 14) grabbed from behind!
        const FighterMoveSpec *sp = ActiveMoveSpec(g_st.action);
        const int dropF = (sp && sp->launchFrame > 0) ? sp->launchFrame : 14;
        if (frameIdx < dropF) {
            ex = px;
            eh = groundH;
            ez = pz + 1;
            eFace = g_st.facing ? 0 : 1;
        } else {
            ex = px + dir * 24;
            eh = groundH;
            ez = pz - 1;
            eFace = g_st.facing; // Facing AWAY from Shuko — grabbed from behind for point-blank fireball!
        }
    } else {
        // Somersault Acrobatic Slam (Marian Meteor Strike)
        const float prog = static_cast<float>(frameIdx) / static_cast<float>(std::max(1, totalFrames - 2));
        ex = px + dir * static_cast<int>(std::round(24.0f - prog * 30.0f));
        eh = groundH + pH + static_cast<int>(std::round(36.0f * std::sin(std::clamp(prog, 0.0f, 1.0f) * 3.14159f)));
        ez = pz - 1;
        eFace = (prog > 0.5f) ? g_st.facing : (g_st.facing ? 0 : 1);
    }

    ex = std::clamp(ex, camX + 14, camX + 370);
    SetRam32(e + 0x08, static_cast<uint32_t>(static_cast<int32_t>(static_cast<int16_t>(ex)) << 16));
    SetRam16(e + 0x0C, static_cast<uint16_t>(static_cast<int16_t>(std::max<int>(groundH, eh))));
    SetRam32(e + 0x10, static_cast<uint32_t>(static_cast<int32_t>(static_cast<int16_t>(ez)) << 16));
    SetRam8(e + 0x00, 2);
    SetRam32(e + 0x04, (g_st.cmdGrabStyle == 4 || g_st.cmdGrabStyle == 5) ? 0x02020000u : 0x02020600u);
    SetRam8(e + 0x24, eFace);
    SetRam8(e + 0x2E, 0);
    SetRam8(e + 0x51, 1);
    SetRam8(e + 0x59, 6);
}

void FinishCmdGrabSlam(uint32_t p1, const FighterMoveSpec *sp) {
    const uint32_t e = g_st.cmdGrabTarget;
    const uint8_t style = g_st.cmdGrabStyle;
    g_st.cmdGrabTarget = 0;
    g_st.cmdGrabStyle = 0;
    g_st.cmdGrabReleased = 1;
    if (e == 0 || Ram8(e + 0x00) == 0) return;

    const int camX = static_cast<int16_t>(Ram16(kVars + 0x744));
    const int px = static_cast<int16_t>(Ram16(p1 + kX));
    const int pz = static_cast<int16_t>(Ram16(p1 + kY));
    const int16_t groundH = GetGroundH(p1);
    const int dir = g_st.facing != 0 ? 1 : -1;

    if (style == 1 || style == 4 || style == 5) {
        // Giant Swing (1) / Lock-On Flurry Finisher (4) / Byakko Back-Grab Fireball Blast (5): heavy blow + launch!
        const uint16_t oldHp = Ram16(e + 0x6C);
        const uint16_t finDmg = ScaleFighterDmg(style == 5 ? static_cast<uint16_t>((sp ? sp->baseDmg : 10) * 2 + 6)
                                                           : (style == 4 ? static_cast<uint16_t>((sp ? sp->baseDmg : 14) * 2) : 16));
        const uint16_t newHp = oldHp > finDmg ? static_cast<uint16_t>(oldHp - finDmg) : 0;
        SetRam16(e + 0x6E, oldHp);
        SetRam16(e + 0x6C, newHp);
        LaunchThrownEnemy(p1, e, g_st.facing);
        g_st.thrownVx = dir * (style == 1 ? 9.8f : 8.6f);
        g_st.thrownVh = style == 1 ? 4.2f : 3.8f;
        EnqueueDinoHitSfx(0x3Bu, px - camX);
        AddBcdScore(p1, newHp == 0 ? 1000 : 400);
        SpawnHitFx(static_cast<float>(px + dir * 30), static_cast<float>(groundH + 42), static_cast<float>(pz - 2),
                   g_st.facing, style == 5 ? kAnimProjHit : kAnimMeleeHitHeavy);
        GrantCharge(14);
        g_st.totalHitsLanded++;
    } else {
        // Powerbomb / Meteor Mat Slam: scaled slam damage + 360-degree floor shockwave splash + bounce launch!
        const int sx = std::clamp(px + dir * 26, camX + 16, camX + 368);
        const uint16_t oldHp = Ram16(e + 0x6C);
        const uint16_t slamDmg = ScaleFighterDmg(sp ? sp->baseDmg : 38);
        const uint16_t newHp = oldHp > slamDmg ? static_cast<uint16_t>(oldHp - slamDmg) : 0;
        SetRam32(e + 0x08, static_cast<uint32_t>(static_cast<int32_t>(static_cast<int16_t>(sx)) << 16));
        SetRam16(e + 0x0C, static_cast<uint16_t>(groundH));
        SetRam32(e + 0x10, static_cast<uint32_t>(static_cast<int32_t>(static_cast<int16_t>(pz)) << 16));
        SetRam16(e + 0x6E, oldHp);
        SetRam16(e + 0x6C, newHp);
        SetRam8(e + 0x5E, NextHitId());
        SetRam8(e + 0x00, 2);
        SetRam32(e + 0x04, 0x02020600u);
        SetRam8(e + 0x7A, 0);
        SetRam8(e + 0x7B, 0x06);
        SetRam8(e + 0x59, 8);
        SetRam8(e + 0x2E, 0);
        SetRam8(e + 0x51, 0);
        EnqueueDinoHitSfx(0x3Bu, sx - camX);
        AddBcdScore(p1, newHp == 0 ? 1000 : 400);
        SpawnHitFx(static_cast<float>(sx), static_cast<float>(groundH + 18), static_cast<float>(pz - 2), g_st.facing);
        SpawnHitFx(static_cast<float>(sx - 20), static_cast<float>(groundH + 12), static_cast<float>(pz - 2), g_st.facing);
        SpawnHitFx(static_cast<float>(sx + 20), static_cast<float>(groundH + 12), static_cast<float>(pz - 2), g_st.facing);
        // 360-degree mat-slam shockwave knocks down nearby enemies (stronger for 50-MP Super Powerbombs)!
        const uint16_t splashBase = (sp && sp->costMp >= kSuperCost) ? 28 : 16;
        const Box3D splash{sx - 72, sx + 72, groundH - 8, groundH + 84, pz - 34, pz + 34};
        ApplyAttackBox(splash, sx, NextHitId(), splashBase, 22, 0x06, 8, 0x3Bu, false, true, e);
        GrantCharge(16);
        g_st.totalHitsLanded++;
        g_st.totalThrows++;
    }
}

int TreasureChargeGain(uint16_t itemType) {
    const uint8_t sub = static_cast<uint8_t>(itemType & 0xFFu);
    return (sub <= 4) ? 30 : (sub <= 9 ? 45 : 65);
}

uint32_t FindPickableItem(uint32_t p1, uint16_t raw, uint16_t &outItemType) {
    outItemType = 0;
    if (Ram8(kVars + 0x506) != 0 || Ram8(p1 + 0x51) != 0 || Ram16(p1 + 0xB6) == 0x020Au) return 0;
    const uint16_t count = Ram16(kVars + 0x69EE);
    if (count == 0 || count > 64) return 0;
    const uint32_t listAddr = 0xFF0000u | Ram16(kVars + 0x69F0);
    const int px = static_cast<int16_t>(Ram16(p1 + kX));
    const int ph = static_cast<int16_t>(Ram16(p1 + 0x0C));
    const int pz = static_cast<int16_t>(Ram16(p1 + kY));

    uint32_t bestItem = 0;
    uint16_t bestType = 0x8000u;
    for (uint16_t i = 0; i < count; i++) {
        const uint16_t ptr16 = Ram16(listAddr + static_cast<uint32_t>(i) * 2u);
        if (ptr16 == 0) continue;
        const uint32_t it = 0xFF0000u | ptr16;
        if (Ram8(it + 0x00) != 1 || Ram8(it + 0x04) != 2 || Ram8(it + 0x05) != 0) continue;
        const uint16_t itype = Ram16(it + 0xA0);
        if (itype == 0 || (Ram8(p1 + 0xF8) != 0 && ((itype >> 8) == 2))) continue;
        const int ix = static_cast<int16_t>(Ram16(it + 0x08));
        const int ih = static_cast<int16_t>(Ram16(it + 0x0C));
        const int iz = static_cast<int16_t>(Ram16(it + 0x10));
        if (std::abs(ih - ph) > 16) continue;

        bool hitBox = false;
        const uint32_t boxBase = Ram32(it + 0x44) & 0x00FFFFFFu;
        const uint32_t addr = boxBase + static_cast<uint32_t>(Ram8(it + 0x49)) * 12u;
        if (InProgram(addr) && InProgram(addr + 10u)) {
            const int zOff = RomS16(addr + 0), zLen = RomS16(addr + 2);
            int xOff = RomS16(addr + 4);
            const int xLen = RomS16(addr + 6);
            if (Ram8(it + 0x24) != 0) xOff = -xOff - xLen;
            if (pz >= iz + zOff && pz <= iz + zOff + zLen && px >= ix + xOff && px <= ix + xOff + xLen) hitBox = true;
        }
        if (!hitBox) continue;
        if (itype == 0x020Au) {
            const uint16_t sub = Ram16(it + 0x26);
            if (sub != 6 && sub != 8) {
                const uint16_t dirs = raw & 0x0Fu;
                if (dirs == 0) continue;
                const bool pushX = (px < ix) ? ((dirs & kRight) != 0) : ((dirs & kLeft) != 0);
                const bool pushZ = (pz < iz) ? ((dirs & kUp) != 0) : ((dirs & kDown) != 0);
                if (!pushX && !pushZ) continue;
            }
        }
        if (itype <= bestType) { bestType = itype; bestItem = it; }
    }
    if (bestItem != 0) outItemType = bestType;
    return bestItem;
}

bool TryTriggerGrab(uint32_t p1, uint16_t raw) {
    if (g_st.grabCooldown > 0 || g_st.grabTarget != 0 || g_st.posH > 0.5f || Ram16(p1 + 0xB6) == 0x020Au) return false;
    const bool pushingFwd = (g_st.facing != 0 && (raw & kRight) != 0 && (raw & kLeft) == 0) ||
                            (g_st.facing == 0 && (raw & kLeft) != 0 && (raw & kRight) == 0);
    if (!pushingFwd) return false;

    const int px = static_cast<int16_t>(Ram16(p1 + kX));
    const int pz = static_cast<int16_t>(Ram16(p1 + kY));
    const int16_t groundH = GetGroundH(p1);
    const int dir = g_st.facing != 0 ? 1 : -1;

    uint32_t best = 0;
    int bestDist = 9999;
    for (uint32_t i = 0; i < 24; i++) {
        const uint32_t e = 0xFFC8F4u + i * 0xE0u;
        if (e == g_st.thrownEnemy || Ram8(e + 0x00) != 1 || Ram16(e + 0x6C) == 0) continue;
        if (std::abs(static_cast<int16_t>(Ram16(e + 0x0C)) - groundH) > 10) continue;
        const int dx = (static_cast<int16_t>(Ram16(e + 0x08)) - px) * dir;
        const int dz = std::abs(static_cast<int16_t>(Ram16(e + 0x10)) - pz);
        if (dx >= 0 && dx <= 30 && dz <= 14) {
            if (!IsEnemyGrabbable(e)) { g_st.nonGrabbableSkipped++; continue; }
            if (dx + dz < bestDist) { bestDist = dx + dz; best = e; }
        }
    }
    if (best == 0) return false;

    ForceDinoIdle(p1);
    g_st.bufActionBtn = 0;
    g_st.bufActionTtl = 0;
    g_st.bufQuickCastTtl = 0;
    g_aux.inChainCombo = 0;
    g_aux.lastWalkValid = 0;
    g_st.grabTarget = best;
    g_st.grabTimer = 110;
    g_st.grabHits = 0;
    g_st.grabThrowReleased = 0;
    g_st.grabKneeDone = 0;
    g_st.action = kActGrabHold;
    g_st.actAge = 0;
    g_st.velX = 0.0f;
    g_st.velH = 0.0f;
    g_st.totalGrabs++;
    SetBanner("GRAB! ANY ATK:TOSS", 65);

    SetRam8(best + 0x00, 2);
    SetRam16(best + 0x68, static_cast<uint16_t>(p1 & 0xFFFFu));
    SetRam16(best + 0x6E, Ram16(best + 0x6C));
    SetRam32(best + 0x04, 0x02020000u);
    SetRam8(best + 0x7A, 0);
    SetRam8(best + 0x7B, 0x00);
    SetRam8(best + 0x2E, 0);
    SetRam8(best + 0x59, 6);
    SyncGrabbedEnemy(p1);
    EnqueueDinoHitSfx(0x39u, px - static_cast<int16_t>(Ram16(kVars + 0x744)));
    return true;
}

void StepThrownEnemy(uint32_t p1) {
    const uint32_t e = g_st.thrownEnemy;
    if (e == 0) return;
    if (Ram8(e + 0x00) == 0 || Ram16(e + 0x20) != g_aux.thrownEnemyType) {
        g_st.thrownEnemy = 0;
        g_aux.thrownEnemyType = 0;
        return;
    }

    const int camX = static_cast<int16_t>(Ram16(kVars + 0x744));
    const int16_t groundH = GetGroundH(p1);
    g_st.thrownX = std::clamp(g_st.thrownX + g_st.thrownVx, static_cast<float>(camX + 12), static_cast<float>(camX + 372));
    g_st.thrownH += g_st.thrownVh;
    g_st.thrownVh -= 0.42f;
    g_st.thrownTimer++;

    const int tx = static_cast<int>(std::round(g_st.thrownX));
    const int th = std::max(0, static_cast<int>(std::round(g_st.thrownH)));
    const int tz = static_cast<int>(std::round(g_st.thrownZ));
    const Box3D bowlBox{tx - 26, tx + 26, groundH + th - 10, groundH + th + 54, tz - 20, tz + 20};
    g_st.totalBowlingHits += ApplyAttackBox(bowlBox, tx, g_st.thrownHitId, 22, 24, 0x06, 9, 0x3Bu, false, true, e);

    if (g_st.thrownH > 0.0f && g_st.thrownTimer < 18) {
        SetRam32(e + 0x08, static_cast<uint32_t>(static_cast<int32_t>(static_cast<int16_t>(tx)) << 16));
        SetRam16(e + 0x0C, static_cast<uint16_t>(static_cast<int16_t>(groundH + th)));
        SetRam32(e + 0x10, static_cast<uint32_t>(static_cast<int32_t>(static_cast<int16_t>(tz)) << 16));
        SetRam32(e + 0x04, 0x02020600u);
        SetRam8(e + 0x2E, 0);
        SetRam8(e + 0x51, 1);
        SetRam8(e + 0x59, 4);
        SetRam8(e + 0x24, g_st.thrownDir ? 0 : 1);
    } else {
        const uint16_t oldHp = Ram16(e + 0x6C);
        const uint16_t slamDmg = ScaleFighterDmg(26);
        const uint16_t newHp = oldHp > slamDmg ? static_cast<uint16_t>(oldHp - slamDmg) : 0;
        SetRam32(e + 0x08, static_cast<uint32_t>(static_cast<int32_t>(static_cast<int16_t>(tx)) << 16));
        SetRam16(e + 0x0C, static_cast<uint16_t>(groundH));
        SetRam32(e + 0x10, static_cast<uint32_t>(static_cast<int32_t>(static_cast<int16_t>(tz)) << 16));
        SetRam8(e + 0x5E, g_st.thrownHitId);
        SetRam8(e + 0x02, 0);
        SetRam16(e + 0x68, static_cast<uint16_t>(p1 & 0xFFFFu));
        SetRam8(e + 0x00, 2);
        SetRam32(e + 0x04, 0x02020600u);
        SetRam8(e + 0x7A, 0);
        SetRam8(e + 0x7B, 0x06);
        SetRam16(e + 0x6E, oldHp);
        SetRam16(e + 0x6C, newHp);
        SetRam8(e + 0x78, 0);
        SetRam8(e + 0x59, 6);
        SetRam8(e + 0x2E, 0);
        SetRam8(e + 0x51, 0);
        SetRam8(e + 0x24, g_st.thrownDir ? 0 : 1);
        EnqueueDinoHitSfx(0x3Bu, tx - camX);
        AddBcdScore(p1, newHp == 0 ? 800 : 300);
        SpawnHitFx(static_cast<float>(tx), static_cast<float>(groundH + 22), static_cast<float>(tz - 1), g_st.thrownDir);
        g_st.totalHitsLanded++;
        g_aux.thrownEnemySettled = 1;
        g_aux.thrownEnemyType = 0;
        g_st.thrownEnemy = 0;
    }
}

void StartAction(uint8_t act, uint8_t facing, uint8_t strong = 0, const char *bannerText = nullptr) {
    const uint32_t p1 = CurPlayerAddr();
    if (!IsLocomotion(act)) ForceDinoIdle(p1);

    g_st.action = act;
    g_st.facing = facing;
    g_st.strongMove = strong;
    g_st.actAge = 0;
    g_st.actHitConnected = 0;
    g_st.waveFired = 0;
    g_st.dpLaunched = 0;
    g_st.teleported = 0;
    g_st.activeHitPhase = 0;
    g_st.hitstop = 0;
    g_st.bufActionBtn = 0;
    g_st.bufActionTtl = 0;
    g_st.bufQuickCastTtl = 0;
    g_aux.inChainCombo = 0;
    g_aux.lastWalkValid = 0;
    g_st.grabKneeDone = 0;
    g_st.grabThrowReleased = 0;
    g_st.grabThrowMidHitDone = 0;
    if (g_st.cmdGrabTarget != 0) ReleaseCmdGrabTarget(false);
    g_st.cmdGrabReleased = 0;
    g_st.cmdGrabStyle = 0;
    g_st.fracX = 0.0f;
    g_st.gravH = 0.34f;
    g_st.dragX = 1.0f;
    g_st.moveStartX = static_cast<int16_t>(Ram16(p1 + kX));
    if (act != kActJump && !IsAirNormal(act)) g_st.velX = 0.0f;

    const float dirF = facing != 0 ? 1.0f : -1.0f;
    SetRam8(p1 + 0x24, facing);
    if (bannerText && *bannerText) SetBanner(bannerText, 75);

    const int sx = static_cast<int16_t>(Ram16(p1 + kX)) - static_cast<int16_t>(Ram16(kVars + 0x744));
    const int vid = VoiceForAction(act);
    const bool isSpecVoice = (act >= kActSpec0 && act <= kActDSpec3);
    if (vid >= 0) PlayFighterVoice(vid, sx, 0, isSpecVoice ? 0.96f : 0.80f);

    if (const FighterMoveSpec *sp = ActiveMoveSpec(act)) {
        g_st.totalSpecialsCast++;
        if (sp->costMp >= kSuperCost) {
            // All Supers / Finishers grant TRUE engine-native invulnerability (kInPlay bit 1 = 2) + 8f landing grace!
            g_aux.superInvulnGrace = 8;
            if (Ram8(p1 + kInPlay) == 1) {
                SetRam8(p1 + kInPlay, 2);
                g_aux.superInvulnOwned = 1;
            }
            SetRam8(p1 + 0x51, 1);
            SetRam8(p1 + 0x48, 0);
        }
        if (sp->tmpl == kTmplSpinKick && sp->velH < -0.05f) {
            // Diagonal downward dive-kick (Duke Hisou/Chizan, Cheng-Fu Hishou):
            // Mid-air -> dive immediately; Ground -> crisp quick vault hop up, then dive down at launchFrame!
            if (g_st.posH > 10.0f) {
                g_st.velX = dirF * sp->velX * (strong ? 1.08f : 0.94f);
                g_st.dragX = sp->dragX;
                g_st.velH = sp->velH;
                g_st.gravH = sp->gravH;
                g_st.dpLaunched = 1;
            } else {
                g_st.velX = dirF * 2.0f;
                g_st.dragX = 0.98f;
                g_st.velH = 5.4f;
                g_st.gravH = 0.40f;
                g_st.posH = 2.0f;
                g_st.dpLaunched = 0;
            }
            return;
        }
        if (sp->launchFrame == 0 && sp->tmpl != kTmplTeleportStrike) {
            const float boost = strong ? 1.12f : 0.92f;
            g_st.velX = dirF * sp->velX * boost;
            g_st.dragX = sp->dragX;
            if (sp->velH > 0.05f) {
                g_st.velH = (g_st.posH > 2.0f && sp->tmpl == kTmplSpinKick)
                                ? std::max(g_st.velH, sp->velH * 0.65f)
                                : sp->velH * (strong ? 1.05f : 0.92f);
                g_st.gravH = sp->gravH;
                g_st.posH = std::max(g_st.posH, sp->tmpl == kTmplSpinKick ? 4.0f : 2.0f);
                g_st.dpLaunched = 1;
            }
        } else if (sp->launchFrame > 0 && sp->tmpl != kTmplTeleportStrike) {
            const float initScale = (sp->velH > 0.05f) ? 0.72f : 0.14f;
            g_st.velX = dirF * sp->velX * initScale;
            g_st.dragX = sp->dragX;
        }
        return;
    }

    switch (act) {
    case kActJump:
        g_st.velH = (std::abs(g_st.velX) > 3.0f) ? 5.8f : 5.4f;
        g_st.gravH = 0.34f;
        g_st.posH = std::max(g_st.posH, 1.0f);
        break;
    case kActRunKick:
        g_st.velX = dirF * 5.6f;
        g_st.dragX = 0.975f;
        g_st.velH = 3.4f;
        g_st.gravH = 0.26f;
        g_st.posH = std::max(g_st.posH, 2.0f);
        break;
    case kActRunPunch:
        g_st.velX = dirF * 5.2f;
        g_st.dragX = 0.91f;
        break;
    default: break;
    }
}

struct CmdMatch {
    uint8_t action = kActIdle;
    uint8_t facing = 1;
    uint8_t strong = 0;
    const char *banner = nullptr;
    int costMp = 0;
};

bool MatchesMotion(uint8_t motion, uint8_t facing, int32_t tick, bool newA, bool newB, bool newC, bool newD,
                   bool canPre, uint8_t &outFacing, uint8_t &outStrong) {
    const bool newP = newA || newC, newK = newB || newD, newAny = newP || newK;
    const bool chordAC = (tick - g_st.lastPressA <= 4) && (tick - g_st.lastPressC <= 4);
    const bool chordBD = (tick - g_st.lastPressB <= 4) && (tick - g_st.lastPressD <= 4);
    const bool chordABCD = (tick - g_st.lastPressA <= 5) && (tick - g_st.lastPressB <= 5) &&
                           (tick - g_st.lastPressC <= 5) && (tick - g_st.lastPressD <= 5);
    outFacing = facing;
    outStrong = (newC || newD) ? 1 : 0;

    switch (motion) {
    case kMotABCD:
        if (!newAny) return false;
        if (chordABCD) { outStrong = 1; return true; }
        if (canPre && RbMatch6(g_st.preTurnFacing, 2, 1, 4, 2, 1, 4, tick, 13, 10) >= 0) {
            outFacing = g_st.preTurnFacing; outStrong = 1; return true;
        }
        if (RbMatch6(facing, 2, 1, 4, 2, 1, 4, tick, 13, 10) >= 0) { outStrong = 1; return true; }
        return false;
    case kMot236PP: {
        if (!newP) return false;
        outStrong = 1;
        const int32_t t6 = RbMatch6(facing, 2, 3, 6, 2, 3, 6, tick, 13, 10);
        if (t6 >= 0 && (!canPre || t6 >= g_st.turnTick)) return true;
        const int32_t t3 = chordAC ? RbMatch3(facing, 2, 3, 6, tick, 11, 9) : -1;
        return t3 >= 0 && (!canPre || t3 >= g_st.turnTick);
    }
    case kMot214PP:
        if (!newP) return false;
        outStrong = 1;
        if (canPre && RbMatch6(g_st.preTurnFacing, 2, 1, 4, 2, 1, 4, tick, 13, 10) >= 0) { outFacing = g_st.preTurnFacing; return true; }
        if (canPre && chordAC && RbMatch3(g_st.preTurnFacing, 2, 1, 4, tick, 11, 9) >= 0) { outFacing = g_st.preTurnFacing; return true; }
        return RbMatch6(facing, 2, 1, 4, 2, 1, 4, tick, 13, 10) >= 0 ||
               (chordAC && RbMatch3(facing, 2, 1, 4, tick, 11, 9) >= 0);
    case kMot236KK: {
        if (!newK) return false;
        outStrong = 1;
        const int32_t t6 = RbMatch6(facing, 2, 3, 6, 2, 3, 6, tick, 13, 10);
        if (t6 >= 0 && (!canPre || t6 >= g_st.turnTick)) return true;
        const int32_t t3 = chordBD ? RbMatch3(facing, 2, 3, 6, tick, 11, 9) : -1;
        return t3 >= 0 && (!canPre || t3 >= g_st.turnTick);
    }
    case kMot214KK:
        if (!newK) return false;
        outStrong = 1;
        if (canPre && RbMatch6(g_st.preTurnFacing, 2, 1, 4, 2, 1, 4, tick, 13, 10) >= 0) { outFacing = g_st.preTurnFacing; return true; }
        if (canPre && chordBD && RbMatch3(g_st.preTurnFacing, 2, 1, 4, tick, 11, 9) >= 0) { outFacing = g_st.preTurnFacing; return true; }
        return RbMatch6(facing, 2, 1, 4, 2, 1, 4, tick, 13, 10) >= 0 ||
               (chordBD && RbMatch3(facing, 2, 1, 4, tick, 11, 9) >= 0);
    case kMot623KK:
        if (!newK) return false;
        outStrong = 1;
        return (chordBD && RbMatch3(facing, 6, 2, 3, tick, 9, 8, true) >= 0) ||
               RbMatch6(facing, 2, 3, 6, 2, 3, 6, tick, 13, 10) >= 0;
    case kMot623PP:
        if (!newP) return false;
        outStrong = 1;
        return (chordAC && RbMatch3(facing, 6, 2, 3, tick, 9, 8, true) >= 0) ||
               RbMatch6(facing, 2, 3, 6, 2, 3, 6, tick, 13, 10) >= 0;
    case kMot623P: {
        if (!newP) return false;
        const int32_t t3 = RbMatch3(facing, 6, 2, 3, tick, 8, 7, true);
        if (t3 >= 0 && t3 > g_st.turnTick) return true;
        const int32_t t4 = RbMatch4(facing, 6, 2, 3, 6, tick, 7, 7);
        return t4 >= 0 && t4 > g_st.turnTick;
    }
    case kMot623K: {
        if (!newK) return false;
        const int32_t t3 = RbMatch3(facing, 6, 2, 3, tick, 8, 7, true);
        if (t3 >= 0 && t3 > g_st.turnTick) return true;
        const int32_t t4 = RbMatch4(facing, 6, 2, 3, 6, tick, 7, 7);
        return t4 >= 0 && t4 > g_st.turnTick;
    }
    case kMot236P: {
        if (!newP) return false;
        const int32_t t3 = RbMatch3(facing, 2, 3, 6, tick, 11, 8);
        return t3 >= 0 && (!canPre || t3 >= g_st.turnTick);
    }
    case kMot236K: {
        if (!newK) return false;
        const int32_t t3 = RbMatch3(facing, 2, 3, 6, tick, 11, 8);
        return t3 >= 0 && (!canPre || t3 >= g_st.turnTick);
    }
    case kMot214P:
        if (!newP) return false;
        if (canPre && RbMatch3(g_st.preTurnFacing, 2, 1, 4, tick, 11, 8) >= 0) { outFacing = g_st.preTurnFacing; return true; }
        return RbMatch3(facing, 2, 1, 4, tick, 11, 8) >= 0;
    case kMot214K:
        if (!newK) return false;
        if (canPre && RbMatch3(g_st.preTurnFacing, 2, 1, 4, tick, 11, 8) >= 0) { outFacing = g_st.preTurnFacing; return true; }
        return RbMatch3(facing, 2, 1, 4, tick, 11, 8) >= 0;
    case kMot63214P:
        if (!newP) return false;
        if (RbMatch4(facing, 6, 2, 1, 4, tick, 11, 9) >= 0) return true;
        // F05: require full 4-step half-circle back (6,2,1,4) on pre-turn facing too so 214+P never hijacks 63214+P!
        if (canPre && RbMatch4(g_st.preTurnFacing, 6, 2, 1, 4, tick, 11, 9) >= 0) { outFacing = g_st.preTurnFacing; return true; }
        return false;
    case kMot22P:
        return newP && RbMatch3(facing, 2, 5, 2, tick, 11, 8) >= 0;
    default: return false;
    }
}

CmdMatch ResolveCommand(uint8_t facing, int32_t tick, bool newA, bool newB, bool newC, bool newD, int mp, bool inAir) {
    const FighterDef &f = CurFighter();
    const bool dragon = g_st.dragonForm != 0 && f.hasDragonForm;
    const FighterMoveSpec *list = dragon ? f.dragonSpecials : f.baseSpecials;
    const int count = dragon ? f.dragonSpecialCount : f.baseSpecialCount;
    const uint8_t actBase = dragon ? kActDSpec0 : kActSpec0;
    const int32_t turnAge = tick - g_st.turnTick;
    const bool canPre = !inAir && turnAge >= 0 && turnAge <= 20 && g_st.preTurnFacing != facing;

    // Pass 1: Supers / Transform (costMp >= 50) first so 236236+P / ABCD wins over 236+P!
    // Pass 2: DP (623) before QCF (236) so 623+P wins cleanly over 236+P!
    // Pass 3: All remaining specials!
    for (int pass = 0; pass < 3; pass++) {
        for (int i = 0; i < count; i++) {
            const FighterMoveSpec &sp = list[i];
            if (inAir && !sp.airOk) continue;
            if (mp < sp.costMp) continue;
            const bool isSuper = sp.costMp >= kSuperCost;
            const bool isDp = (sp.motion == kMot623P || sp.motion == kMot623K || sp.motion == kMot63214P);
            if ((pass == 0 && !isSuper) || (pass == 1 && (isSuper || !isDp)) || (pass == 2 && (isSuper || isDp))) continue;

            uint8_t mf = facing, ms = 0;
            if (MatchesMotion(sp.motion, facing, tick, newA, newB, newC, newD, canPre, mf, ms)) {
                return {static_cast<uint8_t>(actBase + i), mf, ms, sp.banner, sp.costMp};
            }
        }
    }
    return {};
}

void PushWave(const WaveProj &wp) {
    for (int i = 0; i < kMaxWaves; i++) {
        if (!g_st.waves[i].active) { g_st.waves[i] = wp; g_st.totalWavesSpawned++; return; }
    }
    g_st.waves[0] = wp;
    g_st.totalWavesSpawned++;
}

uint8_t ResolveProjAnimSlot(uint8_t projSlot) {
    switch (projSlot) {
    case 1: case 2: return kAnimProjFly1;
    case 4: case 5: return kAnimProjFly2;
    case 6:         return kAnimProjFly3;
    default:        return kAnimProjFly0;
    }
}

void SpawnMoveProjectile(uint32_t p1, const FighterMoveSpec &sp, bool strong) {
    const int px = static_cast<int16_t>(Ram16(p1 + kX));
    const int ph = static_cast<int>(GetGroundH(p1)) + static_cast<int>(std::round(g_st.posH));
    const int pz = static_cast<int16_t>(Ram16(p1 + kY));
    const int dir = g_st.facing != 0 ? 1 : -1;
    const uint8_t animSlot = ResolveProjAnimSlot(sp.projSlot);

    // Dual-Side Ground Pillars (projStyle == 4: Amon Rekka Bakuen Heki erupts giant fire pillars on BOTH sides!)
    if (sp.projStyle == 4) {
        const int pillarTicks = std::max(22, g_pack.AnimTotalTicks(animSlot));
        for (int side = -1; side <= 1; side += 2) {
            WaveProj wp{};
            wp.active = 1;
            wp.facing = (side > 0) ? g_st.facing : static_cast<uint8_t>(g_st.facing ? 0 : 1);
            wp.hitId = NextHitId();
            wp.animSlot = animSlot;
            wp.piercing = 1;
            wp.stationary = 1;
            wp.reaction = sp.reaction;
            wp.dmg = sp.baseDmg;
            wp.x = static_cast<float>(px + side * sp.projSpawnX);
            wp.h = static_cast<float>(GetGroundH(p1) + sp.projSpawnH);
            wp.z = static_cast<float>(pz);
            wp.vx = 0.0f;
            wp.vy = 0.0f;
            wp.maxAge = static_cast<int16_t>(pillarTicks);
            wp.maxHitsPerEnemy = 3;
            wp.hitInterval = 6;
            PushWave(wp);
        }
        return;
    }

    // 3-Way Downward Fan Spread (projStyle == 5: Amon Yousou Ken hurls 3 flaming shurikens in a fan!)
    if (sp.projStyle == 5) {
        const float mul = strong ? 1.10f : 0.94f;
        const float vxs[3] = {4.2f * mul, 5.8f * mul, 7.4f * mul};
        const float vys[3] = {3.6f, 2.5f, 1.4f};
        for (int k = 0; k < 3; k++) {
            WaveProj wp{};
            wp.active = 1;
            wp.facing = g_st.facing;
            wp.hitId = NextHitId();
            wp.animSlot = animSlot;
            wp.piercing = 0;
            wp.stationary = 0;
            wp.reaction = sp.reaction;
            wp.dmg = sp.baseDmg;
            wp.x = static_cast<float>(px + dir * sp.projSpawnX);
            wp.h = static_cast<float>(ph + sp.projSpawnH);
            wp.z = static_cast<float>(pz);
            wp.vx = vxs[k];
            wp.vy = vys[k];
            wp.maxAge = 95;
            wp.maxHitsPerEnemy = 1;
            wp.hitInterval = 0;
            PushWave(wp);
        }
        return;
    }

    // 3-Trajectory Charged Fan Blast (projStyle == 6: Dulton Otoko Kiaidan charges green aura, then fires 3 lanes!)
    if (sp.projStyle == 6) {
        const float mul = strong ? 1.12f : 0.96f;
        const int xOffs[3] = {0, 8, 0};
        const int zOffs[3] = {5, 0, -5};
        const int8_t vzs[3] = {10, 0, -10};
        const float vxScales[3] = {0.96f, 1.04f, 0.96f};
        for (int k = 0; k < 3; k++) {
            WaveProj wp{};
            wp.active = 1;
            wp.facing = g_st.facing;
            wp.hitId = NextHitId();
            wp.animSlot = animSlot;
            wp.piercing = 0;
            wp.stationary = 0;
            wp.reaction = sp.reaction;
            wp.dmg = sp.baseDmg;
            wp.x = static_cast<float>(px + dir * (sp.projSpawnX + xOffs[k]));
            wp.h = static_cast<float>(ph + sp.projSpawnH);
            wp.z = static_cast<float>(pz + zOffs[k]);
            wp.vx = sp.projSpeed * mul * vxScales[k];
            wp.vy = 0.0f;
            wp.vzTenth = vzs[k];
            wp.maxAge = 95;
            wp.maxHitsPerEnemy = 1;
            wp.hitInterval = 0;
            PushWave(wp);
        }
        EnqueueDinoHitSfx(0x39u, px - static_cast<int16_t>(Ram16(kVars + 0x744)));
        return;
    }

    // Multi-Bolt Sky Lightning (projStyle == 2: Amon Raikoujin 4 bolts around caster, Shuko Souryuu 2 bolts in front)
    if (sp.projStyle == 2) {
        const bool isSuper = (sp.costMp >= kSuperCost);
        const int offsetsSuper[4] = {-62, -24, 28, 68};
        const int offsetsNorm[2] = {48, 94};
        const int cnt = isSuper ? 4 : 2;
        const int boltTicks = std::max(22, g_pack.AnimTotalTicks(animSlot));
        for (int b = 0; b < cnt; b++) {
            WaveProj wp{};
            wp.active = 1;
            wp.facing = g_st.facing;
            wp.hitId = NextHitId();
            wp.animSlot = animSlot;
            wp.piercing = 1;
            wp.stationary = 1;
            wp.reaction = sp.reaction;
            wp.dmg = isSuper ? static_cast<uint16_t>(std::max<int>(14, sp.baseDmg)) : sp.baseDmg;
            wp.x = static_cast<float>(px + dir * (isSuper ? offsetsSuper[b] : offsetsNorm[b]));
            wp.h = static_cast<float>(GetGroundH(p1));
            wp.z = static_cast<float>(pz);
            wp.vx = 0.0f;
            wp.vy = 0.0f;
            wp.maxAge = static_cast<int16_t>(boltTicks);
            wp.delayTicks = static_cast<int16_t>(b * (isSuper ? 4 : 5));
            wp.maxHitsPerEnemy = 2;
            wp.hitInterval = 7;
            PushWave(wp);
        }
        return;
    }

    WaveProj wp{};
    wp.active = 1;
    wp.facing = g_st.facing;
    wp.hitId = NextHitId();
    wp.animSlot = animSlot;
    wp.piercing = (sp.projSlot == 2 || sp.projSlot == 3 || sp.projSlot == 5 || sp.projSlot == 6 || sp.projSpeed <= 0.01f) ? 1 : 0;
    wp.stationary = (sp.projSpeed <= 0.01f) ? 1 : 0;
    wp.reaction = sp.reaction;
    wp.dmg = (sp.tmpl == kTmplGroundSlam)
                 ? std::max<uint16_t>(8, static_cast<uint16_t>((static_cast<uint32_t>(sp.baseDmg) * 2u) / 3u))
                 : sp.baseDmg;
    wp.x = static_cast<float>(px + dir * sp.projSpawnX);
    wp.h = wp.stationary ? static_cast<float>(GetGroundH(p1) + sp.projSpawnH) : static_cast<float>(ph + sp.projSpawnH);
    wp.z = static_cast<float>(pz);
    wp.vx = wp.stationary ? 0.0f : (sp.projSpeed * (strong ? 1.15f : 0.92f));
    if (sp.projStyle == 1) {
        // Parabolic Arc Projectile (Burnov Nitro Slime): arcs up then plunges down & explodes on ground!
        wp.vy = -3.2f;
        wp.arcGrav = 18;
    } else {
        wp.vy = static_cast<float>(sp.projDiagVy) * 0.1f;
    }
    wp.maxAge = wp.stationary ? static_cast<int16_t>(std::max(18, g_pack.AnimTotalTicks(wp.animSlot))) : 95;
    wp.age = 0;

    if (sp.tmpl == kTmplGroundSlam) {
        wp.maxHitsPerEnemy = 2;
        wp.hitInterval = 8;
    } else if (wp.stationary) {
        // Stationary pillars/explosions (Eddie Volcano 32t -> 4 hits, Amon Bakuen / Shuko Genbu -> 3 hits)
        wp.maxHitsPerEnemy = (wp.maxAge >= 28) ? 4 : 3;
        wp.hitInterval = (wp.maxAge >= 28) ? 7 : 6;
    } else if (wp.piercing) {
        // Piercing 50-MP Super beams (Souryuu, Nitro Splash, Nuke, Kochou, Gekirin): crisp 3-hit shred per enemy!
        wp.maxHitsPerEnemy = 3;
        wp.hitInterval = 4;
        wp.vx = std::min(wp.vx, 5.6f);
    } else {
        wp.maxHitsPerEnemy = 1;
        wp.hitInterval = 0;
    }

    PushWave(wp);
}

void StepProjectilesAndFx() {
    const int camX = static_cast<int16_t>(Ram16(kVars + 0x744));
    const int16_t gH = GetGroundH(CurPlayerAddr());
    for (int i = 0; i < kMaxWaves; i++) {
        WaveProj &w = g_st.waves[i];
        if (!w.active) continue;
        if (w.delayTicks > 0) {
            w.delayTicks--;
            continue;
        }
        if (w.fanKanji != 0 && (w.age % 4) == 0 && w.age < 36) {
            EnqueueDinoHitSfx(0x39u, static_cast<int>(w.x) - camX);
        }
        for (int k = 0; k < 24; k++) {
            if (w.enemyCd[k] > 0) w.enemyCd[k]--;
        }
        if (!w.stationary) {
            w.x += (w.facing != 0 ? w.vx : -w.vx);
            if (w.arcGrav > 0) w.vy += static_cast<float>(w.arcGrav) * 0.02f;
            w.h -= w.vy;
            if (w.vzTenth != 0) w.z += static_cast<float>(w.vzTenth) * 0.1f;
        }
        w.age++;
        const int sx = static_cast<int>(w.x) - camX;
        if (w.arcGrav > 0 && !w.stationary && w.h <= static_cast<float>(gH) + 4.0f) {
            // Parabolic Nitro Slime hits the ground -> fiery ground burst + splash hitbox!
            const int bx = static_cast<int>(w.x);
            const int bz = static_cast<int>(w.z);
            SpawnHitFx(w.x, static_cast<float>(gH + 20), w.z - 1.0f, w.facing, kAnimProjHit);
            if (g_pack.GetFrameByTick(kAnimProjFly2, 0) != nullptr) {
                WaveProj burst{};
                burst.active = 1;
                burst.facing = w.facing;
                burst.hitId = NextHitId();
                burst.animSlot = kAnimProjFly2;
                burst.piercing = 1;
                burst.stationary = 1;
                burst.reaction = 0x06;
                burst.dmg = std::max<uint16_t>(12, static_cast<uint16_t>((static_cast<uint32_t>(w.dmg) * 2u) / 3u));
                burst.x = w.x;
                burst.h = static_cast<float>(gH);
                burst.z = w.z;
                burst.maxAge = static_cast<int16_t>(std::max(18, g_pack.AnimTotalTicks(kAnimProjFly2)));
                burst.maxHitsPerEnemy = 2;
                burst.hitInterval = 7;
                w = burst;
                continue;
            }
            const Box3D splash{bx - 38, bx + 38, gH - 6, gH + 72, bz - 24, bz + 24};
            ApplyAttackBox(splash, bx, NextHitId(), w.dmg, 16, 0x06, 8, 0x3Bu, true, true);
            w.active = 0;
            continue;
        }
        if (w.age >= w.maxAge || (!w.stationary && (sx < -64 || sx > 448 || w.h < gH - 8))) {
            w.active = 0;
            continue;
        }

        const PackFrame *fr = g_pack.GetFrameByTick(w.animSlot, w.age);
        const int halfW = fr ? std::clamp(fr->width / 2, 20, 68) : 26;
        const int halfH = fr ? std::clamp(fr->height / 2, 22, 100) : 28;
        const int wx = static_cast<int>(w.x);
        const int wh = static_cast<int>(w.h);
        const int wz = static_cast<int>(w.z);
        int bx0 = wx - halfW, bx1 = wx + halfW;
        if (w.age == 1 && !w.stationary) {
            // Cover point-blank enemies right in front of the caster without extending behind their back!
            const int pxNow = static_cast<int16_t>(Ram16(CurPlayerAddr() + kX));
            if (w.facing != 0) bx0 = std::min(bx0, pxNow + 2);
            else               bx1 = std::max(bx1, pxNow - 2);
        }
        const int belowH = fr ? std::max(10, fr->height - fr->anchorY) : halfH;
        const int aboveH = fr ? std::clamp(fr->anchorY, 22, 130) : halfH;
        const int h0 = w.stationary ? (gH - 4) : (wh - belowH);
        const int h1 = w.stationary ? (gH + std::max(120, fr ? fr->height : halfH * 2)) : (wh + aboveH);
        const int zHalf = (w.piercing || w.stationary) ? 28 : 18;

        const Box3D box{bx0, bx1, h0, h1, wz - zHalf, wz + zHalf};
        if (ApplyAttackBox(box, wx, w.hitId, w.dmg, w.piercing ? 20 : 14, w.reaction,
                           w.maxHitsPerEnemy > 1 ? 6 : 7, 0x3Bu, true, w.piercing != 0, 0, &w) > 0) {
            if (!w.piercing && !w.stationary) w.active = 0;
        }
    }
    for (int i = 0; i < kMaxHitFx; i++) {
        if (!g_st.hitFx[i].active) continue;
        g_st.hitFx[i].age++;
        if (g_st.hitFx[i].age >= g_pack.AnimTotalTicks(g_st.hitFx[i].animSlot)) g_st.hitFx[i].active = 0;
    }
}

bool IsMoveProtected(const FighterMoveSpec *sp, int32_t actAge) {
    if (!sp) return false;
    // All Supers / Finishers (costMp >= 50) & explicit superArmor moves have FULL-DURATION armor (never interrupted!)
    if (sp->costMp >= kSuperCost || sp->superArmor != 0) return true;
    // Active Command Grabs holding an enemy stay protected until the throw/slam finishes
    if (sp->tmpl == kTmplCommandGrab && g_st.cmdGrabTarget != 0) return true;
    // DPs & Teleports are protected during their invulnFrames window
    return sp->invulnFrames > 0 && actAge <= sp->invulnFrames;
}

void StepActiveMoveLogic(uint32_t p1, int frameIdx) {
    const int px = static_cast<int16_t>(Ram16(p1 + kX));
    const int ph = static_cast<int>(GetGroundH(p1)) + static_cast<int>(std::round(g_st.posH));
    const int pz = static_cast<int16_t>(Ram16(p1 + kY));
    const int dir = g_st.facing != 0 ? 1 : -1;
    const bool strong = g_st.strongMove != 0;

    auto makeBox = [&](int fwdMin, int fwdMax, int hMin, int hMax, int zHalf) -> Box3D {
        const int x0 = dir > 0 ? px + fwdMin : px - fwdMax;
        const int x1 = dir > 0 ? px + fwdMax : px - fwdMin;
        return {x0, x1, ph + hMin, ph + hMax, pz - zHalf, pz + zHalf};
    };

    auto triggerPhase = [&](uint8_t phase, const Box3D &box, uint16_t dmg, uint8_t stun,
                            uint8_t reaction, uint8_t enemyHs, uint16_t sfxId, int selfHs) {
        if (g_st.activeHitPhase != phase) { g_st.activeHitPhase = phase; NextHitId(); }
        if (ApplyAttackBox(box, px, g_st.hitSeq, dmg, stun, reaction, enemyHs, sfxId, false) > 0) {
            g_st.actHitConnected = 1;
            if (selfHs > 0 && g_st.hitstop == 0) g_st.hitstop = selfHs;
        }
    };

    // 1. Running attacks
    if (g_st.action == kActRunKick) {
        if (g_st.actAge >= 2 && g_st.actAge <= 22) triggerPhase(1, makeBox(-4, 72, 2, 76, 24), 20, 24, 0x06, 10, 0x3Bu, 4);
        return;
    }
    if (g_st.action == kActRunPunch) {
        if (g_st.actAge >= 3 && g_st.actAge <= 14) triggerPhase(1, makeBox(4, 66, 22, 86, 20), 18, 20, 0x04, 9, 0x3Bu, 3);
        return;
    }

    // 2. ROM-calibrated 16 Normals (supports authentic 1..3-hit standing, crouching & air Double Dragon normals!)
    const int nSpecIdx = NormalSpecIndex(g_st.action);
    if (nSpecIdx >= 0) {
        const NormalHitSpec &nh = CurFighter().normals[nSpecIdx];
        const int cnt = std::clamp<int>(nh.hitCount, 1, 3);
        for (int p = 0; p < cnt; p++) {
            if (frameIdx >= nh.hitStart[p] && frameIdx <= nh.hitEnd[p]) {
                const bool isLast = (p + 1 == cnt);
                const uint16_t perDmg = static_cast<uint16_t>(std::max(1, static_cast<int>(nh.dmg) / cnt));
                const uint16_t phaseDmg = isLast ? static_cast<uint16_t>(nh.dmg - perDmg * (cnt - 1)) : perDmg;
                const uint8_t phaseReact = isLast ? nh.reaction : (p == 0 ? 0x00 : 0x02);
                const uint8_t phaseStun = isLast ? nh.stun : 2u;
                const uint8_t eHs = isLast ? nh.enemyHs : static_cast<uint8_t>(std::max<int>(5, nh.enemyHs - 2));
                const int sHs = isLast ? nh.selfHs : std::max<int>(2, nh.selfHs - 1);
                const uint16_t sfx = isLast ? nh.sfxId : 0x3Au;
                triggerPhase(static_cast<uint8_t>(p + 1), makeBox(2, nh.reachFwd, nh.hMin, nh.hMax, 18),
                             phaseDmg, phaseStun, phaseReact, eHs, sfx, sHs);
                break;
            }
        }
        return;
    }

    // 3. Data-driven Special & Super Templates
    const FighterMoveSpec *sp = ActiveMoveSpec(g_st.action);
    if (!sp) return;

    if (IsMoveProtected(sp, g_st.actAge)) {
        SetRam8(p1 + 0x51, 1);
        SetRam8(p1 + 0x48, 0);
    }
    if (sp->tmpl == kTmplSpinKick && sp->velH < -0.05f) {
        if (!g_st.dpLaunched && (frameIdx >= std::max<int>(2, sp->launchFrame) || g_st.velH <= 0.6f)) {
            g_st.dpLaunched = 1;
            g_st.velX = dir * sp->velX * (strong ? 1.08f : 0.94f);
            g_st.dragX = sp->dragX;
            g_st.velH = sp->velH;
            g_st.gravH = sp->gravH;
        } else if (g_st.dpLaunched && g_st.posH <= 0.5f) {
            g_st.velX *= 0.55f;
        }
    } else if (sp->launchFrame > 0 && frameIdx >= sp->launchFrame && !g_st.dpLaunched &&
               sp->tmpl != kTmplTeleportStrike && sp->projStyle != 8 && sp->projStyle != 9) {
        g_st.dpLaunched = 1;
        g_st.velX = dir * sp->velX * (strong ? 1.08f : 0.94f);
        g_st.dragX = sp->dragX;
        if (sp->velH > 0.05f) {
            g_st.velH = sp->velH;
            g_st.gravH = sp->gravH;
            g_st.posH = std::max(g_st.posH, 2.0f);
        }
        if (sp->launchVoiceSlot < kVoiceSlotCount) {
            PlayFighterVoice(sp->launchVoiceSlot, px - static_cast<int16_t>(Ram16(kVars + 0x744)), 0, 0.96f);
        }
    }

    // Template-specific behaviors
    if (sp->tmpl == kTmplProjectile) {
        if (frameIdx >= sp->projFireFrame && !g_st.waveFired) {
            g_st.waveFired = 1;
            SpawnMoveProjectile(p1, *sp, strong);
        }
        return;
    }

    if (sp->tmpl == kTmplTeleportStrike) {
        if (frameIdx >= 2 && !g_st.teleported) {
            g_st.teleported = 1;
            const int camX = static_cast<int16_t>(Ram16(kVars + 0x744));
            const bool isKujiAmbush = (sp->projStyle == 3 && sp->projSlot == 6);
            int targetX = px + dir * (isKujiAmbush ? 88 : 110);
            int bestD = 9999;
            for (uint32_t i = 0; i < 24; i++) {
                const uint32_t e = 0xFFC8F4u + i * 0xE0u;
                if (Ram8(e) != 1 || Ram16(e + 0x6C) == 0) continue;
                const int ex = static_cast<int16_t>(Ram16(e + 0x08));
                const int d = (ex - px) * dir;
                if (d > 12 && d < 240 && d < bestD) {
                    bestD = d;
                    targetX = isKujiAmbush ? ex : (ex + dir * 32);
                }
            }
            const int nx = std::clamp(targetX, camX + 22, camX + 362);
            SetRam32(p1 + kX, static_cast<uint32_t>(static_cast<int32_t>(static_cast<int16_t>(nx)) << 16));
            if (sp->projStyle == 3 && sp->projSlot == 3 && g_pack.GetFrameByTick(kAnimProjFly0, 0) != nullptr) {
                // Duke Chougeki/Haigeki Hashou: towering cyan Wind Aura Pillar (E110) at BOTH departure & arrival!
                const int pillarTicks = std::max(16, g_pack.AnimTotalTicks(kAnimProjFly0));
                for (int k = 0; k < 2; k++) {
                    WaveProj wp{};
                    wp.active = 1;
                    wp.facing = g_st.facing;
                    wp.hitId = NextHitId();
                    wp.animSlot = kAnimProjFly0;
                    wp.piercing = 1;
                    wp.stationary = 1;
                    wp.reaction = sp->reaction;
                    wp.dmg = (k == 0) ? 10 : sp->baseDmg;
                    wp.x = static_cast<float>(k == 0 ? px : nx);
                    wp.h = static_cast<float>(GetGroundH(p1));
                    wp.z = static_cast<float>(pz);
                    wp.maxAge = static_cast<int16_t>(pillarTicks);
                    wp.maxHitsPerEnemy = 1;
                    wp.hitInterval = 8;
                    PushWave(wp);
                }
            } else if (isKujiAmbush) {
                // Amon Onmyou Bakuen Satsu: leap onto target & pop the 9 Flaming Kuji-in Kanji (E63..E71)
                // one by one outward in a dramatic upward semicircular fan arc!
                g_st.posH = std::max(g_st.posH, 28.0f);
                g_st.velH = 0.0f;
                g_st.gravH = 0.0f;
                if (g_pack.GetFrameByTick(kAnimProjFly3, 0) != nullptr) {
                    WaveProj kanji{};
                    kanji.active = 1;
                    kanji.facing = g_st.facing;
                    kanji.hitId = NextHitId();
                    kanji.animSlot = kAnimProjFly3;
                    kanji.piercing = 1;
                    kanji.stationary = 1;
                    kanji.fanKanji = 1;
                    kanji.reaction = 0x02;
                    kanji.dmg = 10;
                    kanji.x = static_cast<float>(nx);
                    kanji.h = static_cast<float>(GetGroundH(p1) + 42);
                    kanji.z = static_cast<float>(pz - 2);
                    kanji.maxAge = 54;
                    kanji.maxHitsPerEnemy = 3;
                    kanji.hitInterval = 12;
                    PushWave(kanji);
                }
            } else {
                SpawnHitFx(static_cast<float>(px), static_cast<float>(ph + 44), static_cast<float>(pz - 1), g_st.facing);
                SpawnHitFx(static_cast<float>(nx), static_cast<float>(ph + 44), static_cast<float>(pz - 1), g_st.facing);
            }
            if (!isKujiAmbush && bestD < 240) {
                g_st.facing = g_st.facing ? 0 : 1;
                SetRam8(p1 + 0x24, g_st.facing);
            }
        }
        if (sp->projStyle == 3 && sp->projSlot == 6) {
            // Amon Onmyou climax: release hover with ninja hop back & detonate giant Mushroom Cloud (E45)!
            if (g_st.teleported && frameIdx >= sp->projFireFrame && !g_st.waveFired) {
                g_st.waveFired = 1;
                g_st.gravH = 0.38f;
                g_st.velH = 1.6f;
                g_st.velX = -dir * 2.2f;
                g_st.dragX = 0.94f;
                if (g_pack.GetFrameByTick(kAnimProjFly1, 0) != nullptr) {
                    WaveProj boom{};
                    boom.active = 1;
                    boom.facing = g_st.facing;
                    boom.hitId = NextHitId();
                    boom.animSlot = kAnimProjFly1;
                    boom.piercing = 1;
                    boom.stationary = 1;
                    boom.reaction = 0x06;
                    boom.dmg = sp->baseDmg;
                    boom.x = static_cast<float>(px);
                    boom.h = static_cast<float>(GetGroundH(p1));
                    boom.z = static_cast<float>(pz);
                    boom.maxAge = static_cast<int16_t>(std::max(22, g_pack.AnimTotalTicks(kAnimProjFly1)));
                    boom.maxHitsPerEnemy = 3;
                    boom.hitInterval = 6;
                    PushWave(boom);
                }
                triggerPhase(1, makeBox(-56, 56, 0, 130, 36), sp->baseDmg, 24, 0x06, 10, 0x3Bu, 4);
            }
            return;
        }
        if (g_st.teleported && frameIdx >= 4) {
            triggerPhase(1, makeBox(-28, 66, 8, 92, 24), sp->baseDmg, sp->stun, sp->reaction, 8, 0x3Bu, 3);
        }
        return;
    }

    if (sp->tmpl == kTmplCommandGrab) {
        const int camX = static_cast<int16_t>(Ram16(kVars + 0x744));
        const int16_t groundH = GetGroundH(p1);
        const int totalF = g_pack.AnimFrameCount(sp->animSlot);

        // Style 8: Shuko Byakko — Homing Leap onto Enemy's Head -> Multi-Stomp (A103) -> Drop Behind, Back-Grab & Fireball!
        if (sp->projStyle == 8) {
            const int dropF = (sp->launchFrame > 0) ? sp->launchFrame : 14;
            if (!g_st.teleported) {
                g_st.teleported = 1;
                uint32_t bestAny = 0, bestGrab = 0;
                int bestAnyD = 9999, bestGrabD = 9999;
                for (uint32_t i = 0; i < 24; i++) {
                    const uint32_t e = 0xFFC8F4u + i * 0xE0u;
                    if (e == g_st.thrownEnemy || Ram8(e) != 1 || Ram16(e + 0x6C) == 0) continue;
                    const int dx = (static_cast<int16_t>(Ram16(e + 0x08)) - px) * dir;
                    const int dz = std::abs(static_cast<int16_t>(Ram16(e + 0x10)) - pz);
                    if (dx >= -36 && dx <= 220 && dz <= 72) {
                        const int d = std::abs(dx) + dz;
                        if (d < bestAnyD) { bestAnyD = d; bestAny = e; }
                        if (IsEnemyGrabbable(e)) {
                            if (d < bestGrabD) { bestGrabD = d; bestGrab = e; }
                        } else {
                            g_st.nonGrabbableSkipped++;
                        }
                    }
                }
                const uint32_t target = bestGrab ? bestGrab : bestAny;
                int tx = std::clamp(px + dir * 72, camX + 28, camX + 356);
                int tz = pz;
                if (target != 0) {
                    tx = std::clamp<int>(static_cast<int16_t>(Ram16(target + 0x08)), camX + 28, camX + 356);
                    tz = static_cast<int16_t>(Ram16(target + 0x10));
                    SetRam32(p1 + kY, static_cast<uint32_t>(static_cast<int32_t>(static_cast<int16_t>(tz)) << 16));
                }
                SetRam32(p1 + kX, static_cast<uint32_t>(static_cast<int32_t>(static_cast<int16_t>(tx)) << 16));
                g_st.posH = 54.0f;
                g_st.velH = 0.0f;
                g_st.gravH = 0.0f;
                g_st.velX = 0.0f;
                if (bestGrab != 0) {
                    g_st.cmdGrabTarget = bestGrab;
                    g_st.cmdGrabStyle = 5;
                    g_st.actHitConnected = 1;
                    g_st.totalCmdGrabs++;
                    if (std::getenv("CPS2RECOMP_TEST_CMDGRAB")) {
                        fprintf(stderr, "[cmdgrab_test] CATCH id=%s move=%s target=0x%06X style=5 hp=%u\n",
                                CurFighter().id, sp->shortName, bestGrab, Ram16(bestGrab + 0x6C));
                    }
                    SetRam8(bestGrab + 0x00, 2);
                    SetRam16(bestGrab + 0x68, static_cast<uint16_t>(p1 & 0xFFFFu));
                    SetRam16(bestGrab + 0x6E, Ram16(bestGrab + 0x6C));
                    SetRam32(bestGrab + 0x04, 0x02020000u);
                    SetRam8(bestGrab + 0x2E, 0);
                    SetRam8(bestGrab + 0x51, 1);
                    SetRam8(bestGrab + 0x59, 6);
                    SyncCmdGrabbedEnemy(p1, frameIdx, totalF);
                }
                SpawnHitFx(static_cast<float>(tx), static_cast<float>(groundH + 54), static_cast<float>(tz - 2), g_st.facing, kAnimMeleeHitLight);
            }
            if (frameIdx < dropF) {
                // Hover & bounce slightly atop enemy's head while feet stomp continuously (A103)!
                g_st.posH = 52.0f + ((frameIdx & 1) ? 4.0f : 0.0f);
                g_st.velH = 0.0f;
                g_st.gravH = 0.0f;
                g_st.velX = 0.0f;
                for (int p = 0; p < sp->hitCount && p < 4; p++) {
                    if (frameIdx == sp->hitFrames[p] && g_st.activeHitPhase != static_cast<uint8_t>(p + 1)) {
                        g_st.activeHitPhase = static_cast<uint8_t>(p + 1);
                        if (g_st.cmdGrabTarget != 0) {
                            const uint32_t e = g_st.cmdGrabTarget;
                            const uint16_t oldHp = Ram16(e + 0x6C);
                            const uint16_t beatDmg = ScaleFighterDmg(sp->baseDmg);
                            const uint16_t newHp = (oldHp > beatDmg + 1) ? static_cast<uint16_t>(oldHp - beatDmg) : 1u;
                            SetRam16(e + 0x6E, oldHp);
                            SetRam16(e + 0x6C, newHp);
                            SetRam8(e + 0x59, 6);
                            EnqueueDinoHitSfx(0x3Au, px - camX);
                            AddBcdScore(p1, 100);
                            SpawnHitFx(static_cast<float>(px), static_cast<float>(groundH + 54), static_cast<float>(pz - 2), g_st.facing, kAnimMeleeHitHeavy);
                            GrantCharge(6);
                            g_st.totalHitsLanded++;
                        } else {
                            triggerPhase(static_cast<uint8_t>(p + 1), makeBox(-38, 38, -56, 20, 26),
                                         sp->baseDmg, 10, 0x02, 6, 0x3Au, 2);
                        }
                        break;
                    }
                }
                if (g_st.cmdGrabTarget != 0) SyncCmdGrabbedEnemy(p1, frameIdx, totalF);
            } else {
                // Drop behind the enemy, flip facing into their back, grab them & point-blank fireball blast!
                if (!g_st.dpLaunched) {
                    g_st.dpLaunched = 1;
                    g_st.posH = 0.0f;
                    g_st.velH = 0.0f;
                    g_st.gravH = 0.34f;
                    const int ex = g_st.cmdGrabTarget != 0 ? static_cast<int16_t>(Ram16(g_st.cmdGrabTarget + 0x08)) : px;
                    const int behindX = std::clamp(ex + dir * 26, camX + 20, camX + 364);
                    SetRam32(p1 + kX, static_cast<uint32_t>(static_cast<int32_t>(static_cast<int16_t>(behindX)) << 16));
                    g_st.facing = g_st.facing ? 0 : 1;
                    SetRam8(p1 + 0x24, g_st.facing);
                    if (sp->launchVoiceSlot < kVoiceSlotCount) {
                        PlayFighterVoice(sp->launchVoiceSlot, behindX - camX, 0, 0.96f);
                    }
                }
                if (frameIdx >= sp->projFireFrame && !g_st.waveFired) {
                    g_st.waveFired = 1;
                    if (g_st.cmdGrabTarget != 0) {
                        if (std::getenv("CPS2RECOMP_TEST_CMDGRAB")) {
                            fprintf(stderr, "[cmdgrab_test] RELEASE id=%s move=%s target=0x%06X style=5 hpBefore=%u\n",
                                    CurFighter().id, sp->shortName, g_st.cmdGrabTarget, Ram16(g_st.cmdGrabTarget + 0x6C));
                        }
                        FinishCmdGrabSlam(p1, sp);
                    }
                    SpawnMoveProjectile(p1, *sp, true);
                } else if (g_st.cmdGrabTarget != 0) {
                    SyncCmdGrabbedEnemy(p1, frameIdx, totalF);
                }
            }
            return;
        }

        // Style 9: Shuko Kirin — Blue Aura Burst (f0..f5) -> Sink Underground & Burrow to Enemy (f6..f13) -> Emerge & Lock-On Flurry (f14..f44)!
        const bool isKirinBurrow = (sp->projStyle == 9);
        if (isKirinBurrow) {
            const int emergeF = (sp->launchFrame > 0) ? sp->launchFrame : 14;
            if (frameIdx < emergeF) {
                g_st.velX = 0.0f;
                if (frameIdx == 6 && g_st.activeHitPhase == 0) {
                    // Start sinking underground: subtle burst FX at Shuko's feet!
                    g_st.activeHitPhase = 9;
                    EnqueueDinoHitSfx(0x39u, px - camX);
                    SpawnHitFx(static_cast<float>(px), static_cast<float>(groundH + 14), static_cast<float>(pz - 2), g_st.facing, kAnimMeleeHitLight);
                }
                if (frameIdx >= 9 && !g_st.teleported) {
                    // Underground burrow straight to the nearest live enemy!
                    g_st.teleported = 1;
                    int targetX = std::clamp(px + dir * 104, camX + 26, camX + 358);
                    int targetZ = pz;
                    int bestD = 9999;
                    for (uint32_t i = 0; i < 24; i++) {
                        const uint32_t e = 0xFFC8F4u + i * 0xE0u;
                        if (e == g_st.thrownEnemy || Ram8(e) != 1 || Ram16(e + 0x6C) == 0) continue;
                        const int dx = (static_cast<int16_t>(Ram16(e + 0x08)) - px) * dir;
                        const int dz = std::abs(static_cast<int16_t>(Ram16(e + 0x10)) - pz);
                        if (dx >= -24 && dx <= 250 && dz <= 80 && (std::abs(dx) + dz) < bestD) {
                            bestD = std::abs(dx) + dz;
                            targetX = std::clamp<int>(static_cast<int16_t>(Ram16(e + 0x08)) - dir * 28, camX + 26, camX + 358);
                            targetZ = static_cast<int16_t>(Ram16(e + 0x10));
                        }
                    }
                    SetRam32(p1 + kX, static_cast<uint32_t>(static_cast<int32_t>(static_cast<int16_t>(targetX)) << 16));
                    SetRam32(p1 + kY, static_cast<uint32_t>(static_cast<int32_t>(static_cast<int16_t>(targetZ)) << 16));
                    SpawnHitFx(static_cast<float>(targetX), static_cast<float>(groundH + 14), static_cast<float>(targetZ - 2), g_st.facing, kAnimMeleeHitHeavy);
                }
                return;
            }
            if (!g_st.dpLaunched) {
                g_st.dpLaunched = 1;
                g_st.activeHitPhase = 0;
                g_st.velX = dir * sp->velX;
                g_st.dragX = sp->dragX;
                if (sp->launchVoiceSlot < kVoiceSlotCount) {
                    PlayFighterVoice(sp->launchVoiceSlot, px - camX, 0, 0.96f);
                }
            }
        }

        const bool isLockFlurry = (sp->projStyle == 7 || isKirinBurrow);
        const int releaseF = (totalF >= 14) ? (totalF - 3) : std::max(2, totalF - 2);
        const int maxCatchF = isLockFlurry ? std::max(12, totalF - 8) : std::max(2, totalF / 2);
        if (g_st.cmdGrabTarget == 0 && !g_st.cmdGrabReleased && frameIdx <= maxCatchF) {
            // Try catching a grabbable humanoid enemy cleanly (generous 2.5D beat-'em-up catch envelope)!
            uint32_t caught = 0;
            int bestD = 9999;
            for (uint32_t i = 0; i < 24; i++) {
                const uint32_t e = 0xFFC8F4u + i * 0xE0u;
                if (e == g_st.thrownEnemy || Ram8(e) != 1 || Ram16(e + 0x6C) == 0) continue;
                const int dx = (static_cast<int16_t>(Ram16(e + 0x08)) - px) * dir;
                const int dz = std::abs(static_cast<int16_t>(Ram16(e + 0x10)) - pz);
                if (dx >= -14 && dx <= (isLockFlurry ? 68 : 64) && dz <= (isLockFlurry ? 28 : 26)) {
                    if (IsEnemyGrabbable(e)) {
                        const int d = std::abs(dx) + dz;
                        if (d < bestD) { bestD = d; caught = e; }
                    } else {
                        g_st.nonGrabbableSkipped++;
                    }
                }
            }
            if (caught != 0) {
                g_st.cmdGrabTarget = caught;
                if (isLockFlurry) {
                    g_st.cmdGrabStyle = 4;
                    g_st.velX = dir * 1.75f;
                    g_st.dragX = 0.996f;
                } else {
                    const bool isGiantSwing = (sp->motion == kMot63214P && totalF >= 18 && CurFighter().dmgScalePct >= 110);
                    const bool isPowerSlam = (CurFighter().dmgScalePct >= 104 || sp->costMp >= kSuperCost);
                    g_st.cmdGrabStyle = isGiantSwing ? 1 : (isPowerSlam ? 2 : 3);
                }
                g_st.actHitConnected = 1;
                g_st.totalCmdGrabs++;
                if (std::getenv("CPS2RECOMP_TEST_CMDGRAB")) {
                    fprintf(stderr, "[cmdgrab_test] CATCH id=%s move=%s target=0x%06X style=%u hp=%u\n",
                            CurFighter().id, sp->shortName, caught, g_st.cmdGrabStyle, Ram16(caught + 0x6C));
                }
                SetRam8(caught + 0x00, 2);
                SetRam16(caught + 0x68, static_cast<uint16_t>(p1 & 0xFFFFu));
                SetRam16(caught + 0x6E, Ram16(caught + 0x6C));
                SetRam32(caught + 0x04, isLockFlurry ? 0x02020000u : 0x02020600u);
                SetRam8(caught + 0x2E, 0);
                SetRam8(caught + 0x51, 1);
                SetRam8(caught + 0x59, 6);
                EnqueueDinoHitSfx(0x3Au, px - static_cast<int16_t>(Ram16(kVars + 0x744)));
                SpawnHitFx(static_cast<float>(px + dir * 26), static_cast<float>(ph + 42), static_cast<float>(pz - 2), g_st.facing);
                SyncCmdGrabbedEnemy(p1, frameIdx, totalF);
            }
        }
        if (g_st.cmdGrabTarget != 0) {
            if (frameIdx >= releaseF) {
                if (std::getenv("CPS2RECOMP_TEST_CMDGRAB")) {
                    fprintf(stderr, "[cmdgrab_test] RELEASE id=%s move=%s target=0x%06X style=%u hpBefore=%u\n",
                            CurFighter().id, sp->shortName, g_st.cmdGrabTarget, g_st.cmdGrabStyle, Ram16(g_st.cmdGrabTarget + 0x6C));
                }
                FinishCmdGrabSlam(p1, sp);
            } else {
                if (isLockFlurry) {
                    // Maintain gentle slow forward advance while battering the grabbed enemy on each hit beat!
                    g_st.velX = dir * 1.75f;
                    g_st.dragX = 0.996f;
                    for (int p = 0; p < sp->hitCount && p < 5; p++) {
                        if (frameIdx == sp->hitFrames[p] && g_st.activeHitPhase != static_cast<uint8_t>(p + 1)) {
                            g_st.activeHitPhase = static_cast<uint8_t>(p + 1);
                            const uint32_t e = g_st.cmdGrabTarget;
                            const uint16_t oldHp = Ram16(e + 0x6C);
                            const uint16_t beatDmg = ScaleFighterDmg(sp->baseDmg);
                            // Keep enemy alive (>= 1 HP) until the final finisher kick at releaseF so the flurry completes!
                            const uint16_t newHp = (oldHp > beatDmg + 1) ? static_cast<uint16_t>(oldHp - beatDmg) : 1u;
                            SetRam16(e + 0x6E, oldHp);
                            SetRam16(e + 0x6C, newHp);
                            SetRam8(e + 0x59, 6);
                            const int ex = static_cast<int16_t>(Ram16(e + 0x08));
                            EnqueueDinoHitSfx(0x3Au, ex - static_cast<int16_t>(Ram16(kVars + 0x744)));
                            AddBcdScore(p1, 100);
                            SpawnHitFx(static_cast<float>(ex), static_cast<float>(ph + 34 + ((p & 1) ? 14 : 0)),
                                       static_cast<float>(pz - 2), g_st.facing, kAnimMeleeHitHeavy);
                            GrantCharge(6);
                            g_st.totalHitsLanded++;
                            // Clip any other overlapping bystanders without touching the locked target!
                            ApplyAttackBox(makeBox(-8, sp->reachFwd, sp->hMin, sp->hMax, sp->zHalf),
                                           px, NextHitId(), static_cast<uint16_t>(sp->baseDmg / 2 + 4),
                                           8, 0x02, 5, 0x3Au, false, true, e);
                            break;
                        }
                    }
                }
                SyncCmdGrabbedEnemy(p1, frameIdx, totalF);
            }
        } else if (isLockFlurry && !g_st.cmdGrabReleased) {
            // Safe multi-hit flurry fallback vs non-grabbable dinosaurs / Triceratops / giant bosses (zero 1111 EXCEPTION!)
            if (frameIdx >= 4) { g_st.velX = dir * 2.2f; g_st.dragX = 0.99f; }
            for (int p = 0; p < sp->hitCount && p < 5; p++) {
                if (frameIdx == sp->hitFrames[p]) {
                    const bool isLast = (p + 1 == sp->hitCount);
                    triggerPhase(static_cast<uint8_t>(p + 1), makeBox(-8, sp->reachFwd, sp->hMin, sp->hMax, sp->zHalf),
                                 isLast ? static_cast<uint16_t>(sp->baseDmg + 8) : sp->baseDmg,
                                 isLast ? 24 : 8, isLast ? 0x06 : 0x02, isLast ? 10 : 6, isLast ? 0x3Bu : 0x3Au, isLast ? 4 : 2);
                    break;
                }
            }
        } else if (!g_st.cmdGrabReleased && !g_st.actHitConnected && frameIdx >= sp->hitFrames[0]) {
            // Safe strike fallback vs non-grabbable dinosaurs / Triceratops / giant bosses (zero 1111 EXCEPTION!)
            const int prevHits = g_st.totalHitsLanded;
            triggerPhase(1, makeBox(-8, sp->reachFwd, sp->hMin, sp->hMax, sp->zHalf),
                         sp->baseDmg, 24, 0x06, 10, 0x3Bu, 4);
            if (std::getenv("CPS2RECOMP_TEST_CMDGRAB") && g_st.totalHitsLanded > prevHits) {
                fprintf(stderr, "[cmdgrab_test] FALLBACK_HIT id=%s move=%s hits=%d\n",
                        CurFighter().id, sp->shortName, g_st.totalHitsLanded - prevHits);
            }
        }
        return;
    }

    if (sp->tmpl == kTmplGroundSlam && sp->projSlot > 0 && frameIdx >= sp->projFireFrame && !g_st.waveFired) {
        g_st.waveFired = 1;
        SpawnMoveProjectile(p1, *sp, strong);
    }

    if (sp->tmpl == kTmplTransform && CurFighter().hasDragonForm && frameIdx >= sp->transformFrame && !g_st.dragonForm) {
        g_st.dragonForm = 1;
        g_st.dragonTimer = kDragonDurationFrames;
        g_st.quickSkillIdx = 0;
    }

    // Multi-hit active phases (DashRush, RisingUpper, SpinKick, GroundSlam, Transform)
    for (int p = 0; p < sp->hitCount && p < 5; p++) {
        if (frameIdx == sp->hitFrames[p]) {
            const bool isLast = (p + 1 == sp->hitCount);
            const uint8_t react = isLast ? sp->reaction : (p == 0 ? 0x00 : 0x02);
            const uint16_t dmg = isLast ? static_cast<uint16_t>(sp->baseDmg + 4) : sp->baseDmg;
            triggerPhase(static_cast<uint8_t>(p + 1), makeBox(sp->reachBack, sp->reachFwd, sp->hMin, sp->hMax, sp->zHalf),
                         dmg, isLast ? sp->stun : 8, react, isLast ? 10 : 6, isLast ? 0x3Bu : 0x3Au, isLast ? 4 : 2);
            break;
        }
    }
}

void StepMoveDisplacement(uint32_t p1) {
    if (g_st.hitstop != 0) return;
    bool applyDisp = false;
    int hoverH = 0;
    if (g_st.action == kActRunKick) {
        applyDisp = (g_st.posH > 0.5f || g_st.actAge <= 22);
    } else if (g_st.action == kActRunPunch) {
        applyDisp = (g_st.actAge <= 16);
    } else if (const FighterMoveSpec *sp = ActiveMoveSpec(g_st.action)) {
        applyDisp = (g_st.actAge <= sp->dispEndAge);
        hoverH = sp->hoverMinH;
    }
    if (hoverH > 0 && g_st.actAge >= 2 && g_st.actAge <= 24 && g_st.posH < static_cast<float>(hoverH)) {
        g_st.posH = static_cast<float>(hoverH);
        if (g_st.velH < 0.0f) g_st.velH = 0.0f;
    }
    if (applyDisp && std::abs(g_st.velX) > 0.05f) {
        MoveP1X(p1, g_st.velX);
        g_st.velX *= g_st.dragX;
    }
}

void StepGrabStateMachine(uint32_t p1, uint16_t raw, bool newA, bool newB, bool newC, bool newD, bool newJump) {
    const uint32_t e = g_st.grabTarget;
    if (!g_st.grabThrowReleased && (e == 0 || Ram8(e + 0x00) == 0)) {
        ReleaseGrabTarget(true); g_st.action = kActIdle; g_st.actAge = 0; return;
    }

    const int camX = static_cast<int16_t>(Ram16(kVars + 0x744));
    const int px = static_cast<int16_t>(Ram16(p1 + kX));
    const int pz = static_cast<int16_t>(Ram16(p1 + kY));
    const int16_t groundH = GetGroundH(p1);
    const bool rawLeft = (raw & kLeft) != 0, rawRight = (raw & kRight) != 0;

    if (g_st.action == kActGrabHold) {
        g_st.grabTimer--;
        SyncGrabbedEnemy(p1);
        if (newJump) {
            ReleaseGrabTarget(false);
            g_st.velX = (rawRight && !rawLeft) ? 2.4f : ((rawLeft && !rawRight) ? -2.4f : 0.0f);
            StartAction(kActJump, g_st.facing, 0);
            return;
        }
        if (g_st.grabTimer <= 0 || Ram16(e + 0x6C) == 0) {
            ReleaseGrabTarget(false); g_st.action = kActIdle; g_st.actAge = 0; return;
        }
        if (newA || newB || newC || newD) {
            uint8_t throwDir = g_st.facing;
            if (rawLeft && !rawRight) throwDir = 0;
            else if (rawRight && !rawLeft) throwDir = 1;
            g_st.thrownDir = throwDir;
            StartAction(kActGrabThrow, throwDir, 1, "SHOULDER TOSS!");
        }
    } else if (g_st.action == kActGrabKnee) {
        SyncGrabbedEnemy(p1);
        g_st.actAge++;
        int fIdx = 0;
        g_pack.GetFrameByTick(ActionToAnim(kActGrabKnee), g_st.actAge, &fIdx);
        if (!g_st.grabKneeDone && fIdx >= 1) {
            g_st.grabKneeDone = 1;
            g_st.grabHits++;
            const uint16_t oldHp = Ram16(e + 0x6C);
            const uint16_t kneeDmg = g_st.dragonForm ? 16 : 12;
            const uint16_t newHp = oldHp > kneeDmg ? static_cast<uint16_t>(oldHp - kneeDmg) : 0;
            SetRam16(e + 0x6E, oldHp);
            SetRam16(e + 0x6C, newHp);
            SetRam8(e + 0x59, 8);
            EnqueueDinoHitSfx(0x3Au, px - camX);
            AddBcdScore(p1, newHp == 0 ? 500 : 100);
            SpawnHitFx(static_cast<float>(px + (g_st.facing ? 22 : -22)), static_cast<float>(groundH + 38),
                       static_cast<float>(pz - 2), g_st.facing, kAnimMeleeHitLight);
            GrantCharge(10);
            g_st.totalHitsLanded++;
        }
        if (g_st.actAge >= g_pack.AnimTotalTicks(ActionToAnim(kActGrabKnee))) {
            if (Ram16(e + 0x6C) == 0 || g_st.grabHits >= 3) {
                g_st.thrownDir = g_st.facing;
                StartAction(kActGrabThrow, g_st.facing, 1, "SHOULDER TOSS!");
            } else {
                g_st.action = kActGrabHold;
                g_st.actAge = 0;
            }
        }
    } else if (g_st.action == kActGrabThrow) {
        g_st.actAge++;
        int fIdx = 0;
        const int thrAnim = ActionToAnim(kActGrabThrow);
        const int totalF = g_pack.AnimFrameCount(thrAnim);
        const int releaseF = std::max(2, (totalF * 2) / 3);
        g_pack.GetFrameByTick(thrAnim, g_st.actAge, &fIdx);
        if (!g_st.grabThrowReleased) {
            if (totalF >= 8 && !g_st.grabThrowMidHitDone && fIdx >= totalF / 3) {
                // Multi-frame cinematic throws (Marian knee-lift, Eddie elbow barrage, Dulton driving punch,
                // Cheng-Fu sake spit, Duke blast fist, Shuko force push) deliver a crisp mid-throw strike!
                g_st.grabThrowMidHitDone = 1;
                const uint16_t oldHp = Ram16(e + 0x6C);
                const uint16_t midDmg = 10;
                const uint16_t newHp = oldHp > midDmg ? static_cast<uint16_t>(oldHp - midDmg) : 0;
                SetRam16(e + 0x6E, oldHp);
                SetRam16(e + 0x6C, newHp);
                EnqueueDinoHitSfx(0x3Au, px - camX);
                SpawnHitFx(static_cast<float>(px + (g_st.facing ? 24 : -24)), static_cast<float>(groundH + 40),
                           static_cast<float>(pz - 2), g_st.facing);
                GrantCharge(8);
                g_st.totalHitsLanded++;
            }
            if (fIdx < releaseF) {
                SyncGrabbedEnemy(p1);
            } else {
                g_st.grabThrowReleased = 1;
                g_st.grabTarget = 0;
                g_st.grabCooldown = 28;
                LaunchThrownEnemy(p1, e, g_st.thrownDir);
            }
        }
        if (g_st.actAge >= g_pack.AnimTotalTicks(thrAnim)) {
            g_st.action = kActIdle;
            g_st.actAge = 0;
        }
    }
}

// --- Double Dragon Character Select Screen (`kStep == 4`) ---
inline void SelBlendPixel(uint32_t &dst, uint32_t src) {
    const uint32_t a = src >> 24;
    if (a == 0) return;
    if (a == 255) { dst = src; return; }
    const uint32_t inv = 255u - a;
    const uint32_t r = ((src & 0xFFu) * a + (dst & 0xFFu) * inv) / 255u;
    const uint32_t g = (((src >> 8) & 0xFFu) * a + ((dst >> 8) & 0xFFu) * inv) / 255u;
    const uint32_t b = (((src >> 16) & 0xFFu) * a + ((dst >> 16) & 0xFFu) * inv) / 255u;
    dst = 0xFF000000u | (b << 16) | (g << 8) | r;
}

void SelFillRect(int x, int y, int w, int h, uint32_t col) {
    const int x0 = std::max(0, x), y0 = std::max(0, y), x1 = std::min(384, x + w), y1 = std::min(224, y + h);
    for (int py = y0; py < y1; py++) {
        uint32_t *row = g_selectCanvas + py * 384;
        for (int px = x0; px < x1; px++) SelBlendPixel(row[px], col);
    }
}

void SelDrawBorder(int x, int y, int w, int h, int t, uint32_t col) {
    SelFillRect(x, y, w, t, col);
    SelFillRect(x, y + h - t, w, t, col);
    SelFillRect(x, y + t, t, h - 2 * t, col);
    SelFillRect(x + w - t, y + t, t, h - 2 * t, col);
}

void SelBlit(const uint32_t *src, int sw, int sh, int dx, int dy, bool flipX = false) {
    if (!src || sw <= 0 || sh <= 0) return;
    const int x0 = std::max(0, dx), y0 = std::max(0, dy), x1 = std::min(384, dx + sw), y1 = std::min(224, dy + sh);
    for (int py = y0; py < y1; py++) {
        const uint32_t *srow = src + (py - dy) * sw;
        uint32_t *drow = g_selectCanvas + py * 384;
        for (int px = x0; px < x1; px++) {
            SelBlendPixel(drow[px], srow[flipX ? (sw - 1 - (px - dx)) : (px - dx)]);
        }
    }
}

void SelBlitImg(size_t idx, int dx, int dy, bool flipX = false) {
    if (const SelectImg *im = g_selectPack.Get(idx)) SelBlit(g_selectPack.PixelsFor(*im), im->width, im->height, dx, dy, flipX);
}

void SelDrawText(int x, int y, const char *s, uint8_t r, uint8_t g, uint8_t b, bool centered = false, bool shadow = true) {
    if (!s || !*s) return;
    s = recomp::Tr(s);
    const float size = static_cast<unsigned char>(s[0]) >= 128 ? 2.f : 1.f;
    if (size > 1.f) y = std::clamp(y - 3, 0, 209);
    const int w = static_cast<int>(recomp::text::TextWidth(s, size));
    const int tx = centered ? (x - w / 2) : x;
    const recomp::text::Canvas cv{g_selectCanvas, 384, 224};
    if (shadow) cv.Chars(static_cast<float>(tx + 1), static_cast<float>(y + 1), size, s, strlen(s), {6, 8, 16, 235});
    cv.Chars(static_cast<float>(tx), static_cast<float>(y), size, s, strlen(s), {r, g, b, 255});
}

void SelDrawPadlock(int cx, int cy, uint32_t metal, uint32_t body, uint32_t dark) {
    static const char *const kLock[16] = {
        "....######....","...#MMMMMM#...","..#MM####MM#..","..#M#....#M#..","..#M#....#M#..","..#M#....#M#..",
        ".############.",".#BBBBBBBBBB#.",".#BMMMMMMMMB#.",".#BBB####BBB#.",".#BB##DD##BB#.",".#BBB#DD#BBB#.",
        ".#BBB#DD#BBB#.",".#BBBBBBBBBB#.",".#DDDDDDDDDD#.","..##########..",
    };
    const int ox = cx - 7, oy = cy - 8;
    for (int y = 0; y < 16; y++) {
        for (int x = 0; x < 14; x++) {
            const char ch = kLock[y][x];
            if (ch == '.') continue;
            uint32_t c = (ch == 'M') ? metal : (ch == 'B' ? body : (ch == '#' ? PackRgba(12, 10, 18, 245) : dark));
            const int px = ox + x, py = oy + y;
            if (px >= 0 && px < 384 && py >= 0 && py < 224) SelBlendPixel(g_selectCanvas[py * 384 + px], c);
        }
    }
}

void RenderSelectScreen() {
    const int t = g_sharedAux.selTick;
    const uint8_t joinedMask = Ram8(kVars + 0x4CD) & 0x07u;
    const bool multiJoined = (joinedMask & 0x06u) != 0u;

    for (int y = 0; y < 224; y++) {
        const float fy = static_cast<float>(y) / 223.0f;
        const int baseR = static_cast<int>(10 + 18 * std::sin(fy * 3.14159f) + (y > 144 ? 6 : 0));
        const int baseG = static_cast<int>(13 + 10 * (1.0f - fy));
        const int baseB = static_cast<int>(36 + 24 * std::sin(fy * 3.14159f));
        uint32_t *row = g_selectCanvas + y * 384;
        for (int x = 0; x < 384; x++) {
            const int diag = (x + y * 2 - t) & 63;
            const int stripe = (diag < 6) ? (6 - diag) * 2 : 0;
            const int scan = (y & 1) ? -3 : 0;
            row[x] = PackRgba(static_cast<uint8_t>(std::clamp(baseR + stripe + scan, 0, 255)),
                              static_cast<uint8_t>(std::clamp(baseG + stripe / 2 + scan, 0, 255)),
                              static_cast<uint8_t>(std::clamp(baseB + stripe + scan, 0, 255)), 255);
        }
    }
    SelFillRect(0, 0, 384, 2, PackRgba(218, 162, 48, 255));
    SelFillRect(0, 29, 384, 1, PackRgba(92, 132, 214, 180));
    SelFillRect(0, 144, 384, 1, PackRgba(92, 132, 214, 175));
    SelFillRect(0, 214, 384, 10, PackRgba(8, 10, 22, 240));
    SelFillRect(0, 214, 384, 1, PackRgba(218, 162, 48, 220));
    SelBlitImg(0, (384 - 254) / 2, 4);

    int unlockedCount = 0;
    for (int i = 0; i < kRosterCount; i++) if (kRoster[i].unlocked) unlockedCount++;

    constexpr uint32_t kPCol[kDdPlayers] = {
        PackRgba(255, 212, 72, 255),  // 1P Gold/Blue
        PackRgba(255, 96, 72, 255),   // 2P Crimson/Orange
        PackRgba(76, 242, 150, 255),  // 3P Emerald/Cyan
    };
    constexpr uint8_t kPR[kDdPlayers] = {255, 255, 96};
    constexpr uint8_t kPG[kDdPlayers] = {225, 130, 248};
    constexpr uint8_t kPB[kDdPlayers] = {96,  96,  165};

    if (!multiJoined) {
        // Solo 1P Classic Showcase (exact original 3-column Bust + Info + Live Pedestal layout!)
        const JimmyState &s0 = g_pl[0].st;
        const int cur = std::clamp<int>(s0.selCursor, 0, kRosterCount - 1);
        const FighterDef &curDef = kRoster[cur];
        const bool curUnlocked = curDef.unlocked;

        const int shakeX = (s0.selRejectTick > 0) ? (((s0.selRejectTick & 2) != 0) ? 3 : -3) : 0;
        const int bustBoxX = 20 + shakeX, bustBoxY = 31;
        SelFillRect(bustBoxX, bustBoxY, 100, 112, curUnlocked ? PackRgba(14, 24, 52, 235) : PackRgba(12, 12, 20, 245));
        const uint32_t bustFrame = s0.selConfirmed ? (((s0.selConfirmTick & 4) != 0) ? PackRgba(255, 255, 220, 255) : PackRgba(255, 210, 60, 255))
                                 : curUnlocked     ? PackRgba(255, 205, 65, 255)
                                 : (s0.selRejectTick > 0 ? PackRgba(240, 62, 58, 255) : PackRgba(72, 78, 102, 255));
        SelDrawBorder(bustBoxX, bustBoxY, 100, 112, 2, bustFrame);
        const size_t curBase = 3u + static_cast<size_t>(cur) * 7u;
        SelBlitImg(curUnlocked ? (curBase + 2u) : (curBase + 3u), bustBoxX + 2, bustBoxY);
        if (!curUnlocked) {
            SelDrawPadlock(bustBoxX + 50, bustBoxY + 52, PackRgba(215, 220, 236, 255),
                           s0.selRejectTick > 0 ? PackRgba(235, 68, 58, 255) : PackRgba(180, 56, 52, 255), PackRgba(82, 24, 26, 255));
            SelFillRect(bustBoxX + 6, bustBoxY + 72, 88, 15, s0.selRejectTick > 0 ? PackRgba(185, 26, 26, 235) : PackRgba(40, 18, 24, 225));
            SelDrawBorder(bustBoxX + 6, bustBoxY + 72, 88, 15, 1, s0.selRejectTick > 0 ? PackRgba(255, 130, 110, 255) : PackRgba(165, 62, 62, 255));
            SelDrawText(bustBoxX + 50, bustBoxY + 76, "LOCKED", 255, s0.selRejectTick > 0 ? 225 : 135, s0.selRejectTick > 0 ? 185 : 130, true);
        }

        SelFillRect(126, 35, 132, 104, PackRgba(10, 14, 30, 215));
        SelDrawBorder(126, 35, 132, 104, 1, curUnlocked ? PackRgba(95, 175, 255, 220) : PackRgba(62, 68, 92, 210));
        if (const SelectImg *nm = g_selectPack.Get(curUnlocked ? (curBase + 4u) : (curBase + 5u))) {
            SelBlit(g_selectPack.PixelsFor(*nm), nm->width, nm->height, 192 - nm->width / 2, 43);
        }
        SelDrawText(192, 68, curDef.styleTag, curUnlocked ? 168 : 118, curUnlocked ? 224 : 124, curUnlocked ? 255 : 146, true);
        if (s0.selConfirmed) {
            const bool flash = (s0.selConfirmTick & 4) == 0;
            SelFillRect(136, 84, 112, 20, flash ? PackRgba(210, 145, 20, 240) : PackRgba(145, 80, 15, 235));
            SelDrawBorder(136, 84, 112, 20, 1, PackRgba(255, 240, 140, 255));
            SelDrawText(192, 90, "READY! FIGHT!", 255, 255, flash ? 255 : 175, true);
        } else if (curUnlocked) {
            SelFillRect(136, 84, 112, 20, PackRgba(18, 72, 118, 235));
            SelDrawBorder(136, 84, 112, 20, 1, PackRgba(96, 225, 255, 255));
            SelDrawText(192, 90, "1P SELECTABLE", 120, 255, 175, true);
            if ((t / 16) % 2 == 0) SelDrawText(192, 110, "PRESS J / ENTER", 255, 230, 95, true);
        } else {
            const bool rej = s0.selRejectTick > 0;
            SelFillRect(136 + shakeX / 2, 84, 112, 20, rej ? PackRgba(170, 28, 28, 240) : PackRgba(44, 24, 34, 230));
            SelDrawBorder(136 + shakeX / 2, 84, 112, 20, 1, rej ? PackRgba(255, 115, 100, 255) : PackRgba(130, 62, 72, 220));
            SelDrawText(192 + shakeX / 2, 90, rej ? "CANNOT SELECT!" : "NOT AVAILABLE", 255, rej ? 215 : 135, rej ? 195 : 135, true);
            SelDrawText(192, 110, "LOCKED FIGHTER", 136, 142, 166, true);
        }
        char rosterBuf[32];
        snprintf(rosterBuf, sizeof(rosterBuf), recomp::Tr("UNLOCKED: %d / %d"), unlockedCount, kRosterCount);
        SelDrawText(192, 126, rosterBuf, 155, 176, 215, true);

        SelFillRect(264, 31, 102, 112, PackRgba(10, 14, 28, 195));
        SelDrawBorder(264, 31, 102, 112, 1, curUnlocked ? PackRgba(255, 200, 65, 225) : PackRgba(56, 62, 86, 200));
        const int footX = 315, footY = 137;
        for (int dy = -7; dy <= 7; dy++) {
            const float ny = static_cast<float>(dy) / 7.5f;
            const int rx = static_cast<int>(36.0f * std::sqrt(std::max(0.0f, 1.0f - ny * ny)));
            const uint8_t a = static_cast<uint8_t>((1.0f - std::abs(ny)) * (curUnlocked ? 135.0f : 70.0f));
            SelFillRect(footX - rx, footY - 3 + dy, rx * 2, 1, curUnlocked ? PackRgba(95, 195, 255, a) : PackRgba(45, 52, 82, a));
        }
        const FighterPack *pedestalPack = (g_packCache[cur].loaded && g_packCache[cur].loadedId == cur) ? &g_packCache[cur] : nullptr;
        if (curUnlocked && pedestalPack != nullptr) {
            const int animId = s0.selConfirmed ? kAnimWin : kAnimIdle;
            const int animTick = s0.selConfirmed ? s0.selConfirmTick : t;
            if (const PackFrame *fr = pedestalPack->GetFrameByTick(animId, animTick)) {
                const int ax = fr->width - fr->anchorX;
                const int drawY = std::max(32, footY - fr->anchorY);
                if (const uint32_t *px = pedestalPack->PixelsFor(*fr)) {
                    SelBlit(px, fr->width, fr->height, footX - ax, drawY, true);
                }
            }
            if (s0.selConfirmed) {
                for (int k = 0; k < 6; k++) {
                    const int spX = footX - 28 + ((k * 19 + s0.selConfirmTick * 3) % 56);
                    const int spY = footY - ((s0.selConfirmTick * 3 + k * 17) % 88);
                    SelFillRect(spX, spY, 2, 2, PackRgba(255, 238, 120, 235));
                }
            }
        } else if (const SelectImg *sil = g_selectPack.Get(curBase + 6u)) {
            SelBlit(g_selectPack.PixelsFor(*sil), sil->width, sil->height, footX - sil->anchorX, std::max(32, footY - sil->anchorY), false);
            SelDrawText(footX, 56, "?", 115, 126, 158, true);
        }
    } else {
        // 2P / 3P Co-Op Showcase: 3 side-by-side live fighter pedestals (`1P` | `2P` | `3P`)!
        for (int p = 0; p < kDdPlayers; p++) {
            const int cardX = 2 + p * 128, cardY = 31, cardW = 124, cardH = 112;
            const bool joined = (joinedMask & (1u << p)) != 0u;
            const JimmyState &sp = g_pl[p].st;
            const int cur = std::clamp<int>(sp.selCursor, 0, kRosterCount - 1);
            const FighterDef &def = kRoster[cur];
            SelFillRect(cardX, cardY, cardW, cardH, joined ? PackRgba(12, 18, 38, 228) : PackRgba(10, 12, 22, 190));
            const uint32_t bd = !joined ? PackRgba(52, 58, 78, 200)
                                        : (sp.selConfirmed && ((sp.selConfirmTick & 4) != 0) ? PackRgba(255, 255, 225, 255) : kPCol[p]);
            SelDrawBorder(cardX, cardY, cardW, cardH, joined ? 2 : 1, bd);
            SelFillRect(cardX + 2, cardY + 2, cardW - 4, 13, joined ? PackRgba(18, 28, 56, 235) : PackRgba(16, 18, 30, 210));
            char hdr[24];
            if (!joined) {
                snprintf(hdr, sizeof(hdr), recomp::Tr("%dP OPEN"), p + 1);
                SelDrawText(cardX + cardW / 2, cardY + 5, hdr, 138, 148, 174, true);
                if (((t / 20) & 1) == 0) {
                    SelDrawText(cardX + cardW / 2, cardY + 62, "PRESS START", kPR[p], kPG[p], kPB[p], true);
                }
                SelDrawText(cardX + cardW / 2, cardY + 78, "TO JOIN CO-OP", 150, 165, 198, true);
                continue;
            }
            snprintf(hdr, sizeof(hdr), "%dP %s", p + 1, def.hudTag);
            SelDrawText(cardX + cardW / 2, cardY + 5, hdr, kPR[p], kPG[p], kPB[p], true);
            const size_t base = 3u + static_cast<size_t>(cur) * 7u;
            SelBlitImg(base + 0u, cardX + 4, cardY + 18);
            SelDrawBorder(cardX + 4, cardY + 18, 32, 32, 1, kPCol[p]);

            const int footX = cardX + 78, footY = cardY + 95;
            for (int dy = -5; dy <= 5; dy++) {
                const float ny = static_cast<float>(dy) / 5.5f;
                const int rx = static_cast<int>(28.0f * std::sqrt(std::max(0.0f, 1.0f - ny * ny)));
                const uint8_t a = static_cast<uint8_t>((1.0f - std::abs(ny)) * 120.0f);
                SelFillRect(footX - rx, footY - 2 + dy, rx * 2, 1, PackRgba(kPR[p], kPG[p], kPB[p], a));
            }
            if (g_packCache[cur].loaded) {
                const int animId = sp.selConfirmed ? kAnimWin : kAnimIdle;
                const int animTick = sp.selConfirmed ? sp.selConfirmTick : t;
                if (const PackFrame *fr = g_packCache[cur].GetFrameByTick(animId, animTick)) {
                    const bool flip = (p == 2);
                    const int maxSpriteH = 79;
                    const float sc = (fr->height > maxSpriteH) ? (static_cast<float>(maxSpriteH) / static_cast<float>(fr->height)) : 1.0f;
                    const int dw = std::max(1, static_cast<int>(std::lround(fr->width * sc)));
                    const int dh = std::max(1, static_cast<int>(std::lround(fr->height * sc)));
                    const int ax = static_cast<int>(std::lround((flip ? (fr->width - fr->anchorX) : fr->anchorX) * sc));
                    const int ay = static_cast<int>(std::lround(fr->anchorY * sc));
                    const int dx0 = footX - ax;
                    const int dy0 = std::clamp(footY - ay, cardY + 16, cardY + 96 - dh);
                    if (const uint32_t *px = g_packCache[cur].PixelsFor(*fr)) {
                        const int cx0 = std::max(cardX + 2, dx0), cx1 = std::min(cardX + cardW - 2, dx0 + dw);
                        const int cy0 = std::max(cardY + 15, dy0), cy1 = std::min(cardY + 96, dy0 + dh);
                        for (int py = cy0; py < cy1; py++) {
                            const int sy = std::clamp(((py - dy0) * fr->height) / dh, 0, fr->height - 1);
                            const uint32_t *srow = px + sy * fr->width;
                            uint32_t *drow = g_selectCanvas + py * 384;
                            for (int pxX = cx0; pxX < cx1; pxX++) {
                                const int sx0 = std::clamp(((pxX - dx0) * fr->width) / dw, 0, fr->width - 1);
                                const int sx = flip ? (fr->width - 1 - sx0) : sx0;
                                SelBlendPixel(drow[pxX], srow[sx]);
                            }
                        }
                    }
                }
            }
            if (sp.selConfirmed) {
                const bool fl = (sp.selConfirmTick & 4) == 0;
                SelFillRect(cardX + 6, cardY + 97, cardW - 12, 12, fl ? PackRgba(185, 120, 18, 235) : PackRgba(110, 62, 14, 225));
                SelDrawText(cardX + cardW / 2, cardY + 99, "READY!", 255, 255, fl ? 255 : 170, true);
            } else {
                SelFillRect(cardX + 6, cardY + 97, cardW - 12, 12, PackRgba(16, 44, 78, 225));
                SelDrawText(cardX + cardW / 2, cardY + 99, "SELECTING...", 175, 232, 255, true);
            }
        }
    }

    // Lower 6x2 Double Dragon Portrait Grid
    constexpr int kGridX = 86, kGridY = 147, kCellW = 32, kCellH = 32, kGapX = 4, kGapY = 2;
    for (int i = 0; i < kRosterCount; i++) {
        const int cx = kGridX + (i % 6) * (kCellW + kGapX);
        const int cy = kGridY + (i / 6) * (kCellH + kGapY);
        const bool unlocked = kRoster[i].unlocked;
        const size_t base = 3u + static_cast<size_t>(i) * 7u;
        SelFillRect(cx - 1, cy - 1, kCellW + 2, kCellH + 2, unlocked ? PackRgba(255, 208, 72, 255) : PackRgba(44, 48, 66, 255));
        SelFillRect(cx, cy, kCellW, kCellH, PackRgba(10, 12, 22, 255));
        SelBlitImg(unlocked ? (base + 0u) : (base + 1u), cx, cy);
        if (!unlocked) {
            SelFillRect(cx + 24, cy + 24, 7, 7, PackRgba(28, 16, 22, 230));
            SelDrawBorder(cx + 24, cy + 24, 7, 7, 1, PackRgba(120, 48, 54, 220));
            SelFillRect(cx + 26, cy + 26, 3, 3, PackRgba(185, 68, 68, 230));
        }
    }

    if (!multiJoined) {
        const JimmyState &s0 = g_pl[0].st;
        const int cur = std::clamp<int>(s0.selCursor, 0, kRosterCount - 1);
        const int curCol = cur % 6, curRow = cur / 6;
        const int curX = kGridX + curCol * (kCellW + kGapX);
        const int curY = kGridY + curRow * (kCellH + kGapY);
        if (curCol < 3) SelBlitImg(1u, curX - 16, curY);
        else            SelBlitImg(2u, curX, curY);
        if (!kRoster[cur].unlocked) {
            SelDrawBorder(curX, curY, kCellW, kCellH, 2, s0.selRejectTick > 0 ? PackRgba(255, 62, 54, 255) : PackRgba(195, 58, 58, 225));
        } else if (((t / 8) & 1) != 0) {
            SelDrawBorder(curX, curY, kCellW, kCellH, 1, PackRgba(255, 240, 120, 235));
        }
    } else {
        for (int p = 0; p < kDdPlayers; p++) {
            if ((joinedMask & (1u << p)) == 0u) continue;
            const int cur = std::clamp<int>(g_pl[p].st.selCursor, 0, kRosterCount - 1);
            const int cx = kGridX + (cur % 6) * (kCellW + kGapX);
            const int cy = kGridY + (cur / 6) * (kCellH + kGapY);
            const int inset = p;
            SelDrawBorder(cx + inset, cy + inset, kCellW - inset * 2, kCellH - inset * 2, 2, kPCol[p]);
            const int bx = (p == 1) ? (cx + kCellW - 14) : (cx + 1);
            const int by = (p == 2) ? (cy + kCellH - 10) : (cy + 1);
            SelFillRect(bx, by, 13, 9, PackRgba(8, 10, 20, 235));
            SelDrawBorder(bx, by, 13, 9, 1, kPCol[p]);
            char tag[4];
            snprintf(tag, sizeof(tag), "%dP", p + 1);
            SelDrawText(bx + 2, by + 1, tag, kPR[p], kPG[p], kPB[p], false, false);
        }
    }

    char footerBuf[80];
    if (!multiJoined) {
        const JimmyState &s0 = g_pl[0].st;
        const FighterDef &curDef = kRoster[std::clamp<int>(s0.selCursor, 0, kRosterCount - 1)];
        if (s0.selRejectTick > 0) {
            SelDrawText(192, 216, "LOCKED CHARACTER - SELECT AN UNLOCKED FIGHTER!", 255, 118, 108, true, false);
        } else if (s0.selConfirmed) {
            snprintf(footerBuf, sizeof(footerBuf), recomp::Tr("ENTERING STAGE 1 AS %s..."), curDef.displayName);
            SelDrawText(192, 216, footerBuf, 255, 235, 115, true, false);
        } else {
            SelDrawText(192, 216, "WASD: MOVE   J/K/L/I: SELECT   2/3: JOIN   ESC: MENU", 198, 214, 242, true, false);
        }
    } else if (g_sharedAux.selAllConfirmTick > 0) {
        SelDrawText(192, 216, "ALL FIGHTERS READY! ENTERING STAGE 1...", 255, 235, 115, true, false);
    } else {
        SelDrawText(192, 216, "1P/2P/3P: MOVE & PRESS ATK TO LOCK FIGHTER", 198, 214, 242, true, false);
    }

    if (g_sharedAux.selAllConfirmTick > 0 && g_sharedAux.selAllConfirmTick < 8) {
        SelFillRect(0, 0, 384, 224, PackRgba(255, 252, 235, static_cast<uint8_t>((8 - g_sharedAux.selAllConfirmTick) * 26)));
    } else if (g_sharedAux.selAllConfirmTick > 82) {
        SelFillRect(0, 0, 384, 224, PackRgba(0, 0, 0, static_cast<uint8_t>(std::min(235, (g_sharedAux.selAllConfirmTick - 82) * 10))));
    }
}

void StepSelectScreenAll(Machine &machine) {
    if (!g_sharedAux.selActive) {
        g_sharedAux.selActive = 1;
        g_sharedAux.selTick = 0;
        g_sharedAux.selAllConfirmTick = 0;
        for (int p = 0; p < kDdPlayers; p++) {
            g_pl[p].st.selActive = 0;
            g_pl[p].st.selConfirmed = 0;
            g_pl[p].st.selConfirmTick = 0;
            g_pl[p].st.selRejectTick = 0;
            g_pl[p].st.selMoveHold = 0;
            g_pl[p].st.selPrevRaw = machine.players[p];
        }
    }
    g_sharedAux.selTick++;

    const uint8_t joinedMask = Ram8(kVars + 0x4CD) & 0x07u;
    bool allJoinedConfirmed = (joinedMask != 0u);

    for (int p = 0; p < kDdPlayers; p++) {
        SelectActivePlayer(p);
        const uint16_t raw = machine.players[p];
        const bool joined = (joinedMask & (1u << p)) != 0u;

        // Pin each player's 68k native hero slot distinctly (0=Jack, 1=Mustapha, 2=Hannah) so 68k never blocks co-op!
        if (joined) {
            SetRam8(kVars + 0x62C + 0x0C * static_cast<uint32_t>(p + 1) + 0x02u, static_cast<uint8_t>(p));
        }

        if (!joined) {
            g_st.selActive = 0;
            g_st.selConfirmed = 0;
            g_st.selPrevRaw = raw;
            // Allow 2P/3P to join directly during the opening character select screen via Start/Coin!
            machine.players[p] = static_cast<uint16_t>(raw & (kStart | kCoin));
            continue;
        }

        if (!g_st.selActive) {
            g_st.selActive = 1;
            const uint8_t defFid = kDefaultFighterForPlayer[p];
            g_st.selCursor = (g_st.fighterId < kRosterCount && kRoster[g_st.fighterId].unlocked) ? g_st.fighterId : defFid;
            g_st.selConfirmed = 0;
            g_st.selTick = 0;
            g_st.selConfirmTick = 0;
            g_st.selRejectTick = 0;
            g_st.selMoveHold = 0;
            g_st.selPrevRaw = raw;
            g_st.announced = 0;
            if (kRoster[g_st.selCursor].unlocked) LoadPreviewPack(g_st.selCursor);
        }

        g_st.selTick++;
        if (g_st.selRejectTick > 0) g_st.selRejectTick--;

        if (!g_st.selConfirmed) {
            allJoinedConfirmed = false;
            const uint16_t dirs = raw & (kLeft | kRight | kUp | kDown);
            const uint16_t prevDirs = g_st.selPrevRaw & (kLeft | kRight | kUp | kDown);
            uint16_t navEdge = dirs & static_cast<uint16_t>(~prevDirs);
            if (dirs != 0 && dirs == prevDirs) {
                if (g_st.selMoveHold < 255) g_st.selMoveHold++;
                if (g_st.selMoveHold >= 18 && ((g_st.selMoveHold - 18) % 8) == 0) navEdge = dirs;
            } else {
                g_st.selMoveHold = 0;
            }

            int col = g_st.selCursor % 6, row = g_st.selCursor / 6;
            const int oldCursor = g_st.selCursor;
            if (navEdge & kLeft)  col = (col + 5) % 6;
            if (navEdge & kRight) col = (col + 1) % 6;
            if (navEdge & kUp)    row = (row + 1) % 2;
            if (navEdge & kDown)  row = (row + 1) % 2;
            g_st.selCursor = static_cast<uint8_t>(row * 6 + col);
            if (g_st.selCursor != oldCursor) {
                g_st.selRejectTick = 0;
                g_failedPackMask &= ~(1u << g_st.selCursor);
                PlaySelectTone(1);
            }

            if (kRoster[g_st.selCursor].unlocked) {
                LoadPreviewPack(g_st.selCursor);
            }

            const uint16_t confirmMask = kPunch1 | kPunch2 | kPunch3 | kKick1 | kKick2 | kStart;
            const bool confirmPressed = ((raw & confirmMask) != 0) && ((g_st.selPrevRaw & confirmMask) == 0);
            if (confirmPressed) {
                if (kRoster[g_st.selCursor].unlocked && LoadFighterAtomic(g_st.selCursor, &machine, true)) {
                    g_st.fighterId = g_st.selCursor;
                    g_st.dragonForm = 0;
                    g_st.quickSkillIdx = 0;
                    g_st.selConfirmed = 1;
                    g_st.selConfirmTick = 0;
                    g_st.announced = 1;
                    PlaySelectTone(3);
                    PlayFighterVoice(kVoiceAnnounce, 64 + p * 128, 1, 0.96f);
                    fprintf(stderr, "[dd_roster] SELECT_CONFIRMED id=%u (%s) frame=%llu p=%d\n",
                            g_st.fighterId, kRoster[g_st.fighterId].displayName,
                            static_cast<unsigned long long>(machine.frame), p + 1);
                } else {
                    g_st.selRejectTick = 32;
                    PlaySelectTone(2);
                    fprintf(stderr, "[dd_roster] SELECT_LOCKED_REJECT p=%d cursor=%u (%s)\n",
                            p + 1, g_st.selCursor, kRoster[g_st.selCursor].displayName);
                }
            }
            machine.players[p] = 0;
        } else {
            LoadFighterAtomic(g_st.fighterId, &machine);
            g_st.selConfirmTick++;
            machine.players[p] = 0;
        }
        g_st.selPrevRaw = raw;
    }

    if (!allJoinedConfirmed) {
        SetRam8(kVars + 0x62C + 0x09, 9);
        SetRam8(kVars + 0x62C + 0x0A, 0x3C);
        g_sharedAux.selAllConfirmTick = 0;
    } else {
        g_sharedAux.selAllConfirmTick++;
        for (int p = 0; p < kDdPlayers; p++) {
            if ((joinedMask & (1u << p)) == 0u) continue;
            if (g_sharedAux.selAllConfirmTick >= 2 && ((g_sharedAux.selAllConfirmTick & 3) < 2)) {
                machine.players[p] = kPunch1;
            } else {
                machine.players[p] = 0;
            }
        }
    }

    SelectActivePlayer(0);
    RenderSelectScreen();
    g_pendingSprites.clear();
    g_pendingSprites.push_back({g_selectCanvas, 384, 224, 0, 0, 0, false, true, 256, 255});
    machine.video.customSprites = g_pendingSprites;
}

// --- Universal Automated Roster Test Suite (`CPS2RECOMP_ROSTER_TEST=<fighter_id>`) ---
struct RosterSlotTracker {
    bool active = false;
    const char *fighterId = "";
    const char *kind = "";
    int slot = -1;
    const char *name = "";
    uint8_t expectedAct = 0;
    int32_t mpBefore = 0;
    int32_t mpAfter = 0;
    int32_t hitsBefore = 0;
    int32_t wavesBefore = 0;
    int32_t cmdGrabsBefore = 0;
    int32_t startX = 0;
    int32_t maxAge = 0;
    int32_t animTicks = 0;
    uint8_t entered = 0;
};
RosterSlotTracker g_slotTrack;

int FindFighterIndexByName(const char *name) {
    if (!name || !*name) return -1;
    for (int i = 0; i < kRosterCount; i++) {
        if (strcmp(kRoster[i].id, name) == 0) return i;
    }
    return -1;
}

void ApplyAutoTestInputs(uint16_t &raw, const Machine &machine) {
    const char *rosterTarget = std::getenv("CPS2RECOMP_ROSTER_TEST");
    const char *legacyMode = std::getenv("CPS2RECOMP_JIMMY_TEST");
    const char *cutFast = std::getenv("CPS2RECOMP_TEST_CUTFAST");
    if (cutFast && Ram8(kStep) == 0x0C && (Ram8(kVars + 0x4D8) & 1) != 0) {
        raw |= kKick1; // Hold L (kKick1) during cutscenes to verify ANY button accelerates 09E38C!
    }
    const char *chainG = std::getenv("CPS2RECOMP_TEST_CHAIN_G");
    if (chainG && IsJimmyRendered() && IsP1HurtOrLocked()) {
        // Test pressing G during locked cutscene/intro frames (every 10 ticks -> must advance quickSkillIdx!)
        if (g_st.tick == 12 || g_st.tick == 22 || g_st.tick == 32) {
            raw |= kJimmyCycleSkill;
            fprintf(stderr, "[test_chain_g] PRESS_G_LOCKED tick=%d beforeIdx=%u\n", g_st.tick, g_st.quickSkillIdx);
        } else if (g_st.tick == 13 || g_st.tick == 23 || g_st.tick == 33) {
            fprintf(stderr, "[test_chain_g] AFTER_G_LOCKED tick=%d afterIdx=%u\n", g_st.tick, g_st.quickSkillIdx);
        }
    }
    if (!rosterTarget && !legacyMode) return;

    const uint8_t step = Ram8(kStep);
    const uint32_t p1 = Player(0);
    if (step == 0 || Ram16(kVars + 0x602) != 0) {
        if (machine.frame > 180 && (machine.frame % 20) < 4) raw |= kStart;
        return;
    }

    if (rosterTarget) {
        const int wantId = FindFighterIndexByName(rosterTarget);
        if (wantId < 0) {
            static bool sLoggedInvalid = false;
            if (!sLoggedInvalid) {
                sLoggedInvalid = true;
                fprintf(stderr, "[roster_test] ERROR invalid fighter id=%s\n", rosterTarget);
            }
            return;
        }
        if (step == 4) {
            if (!g_st.selConfirmed && g_st.selTick >= 6 && (g_st.selTick % 6) == 0) {
                const int curCol = g_st.selCursor % 6, curRow = g_st.selCursor / 6;
                const int wantCol = wantId % 6, wantRow = wantId / 6;
                if (curRow != wantRow) raw |= kDown;
                else if (curCol < wantCol) raw |= kRight;
                else if (curCol > wantCol) raw |= kLeft;
                else raw |= kPunch1;
            }
            return;
        }
        static int32_t sStartTick = -1;
        if (step != 0x0C || Ram8(p1 + kInPlay) == 0 || (!g_st.stageEntered && !g_aux.capturedP1Seen)) return;
        if (sStartTick < 0) {
            if (Ram8(p1 + kInPlay) != 1 || Ram8(kVars + 0x4DD) != 0 || Ram32(p1 + 0x04) != 0x02000000u) return;
            sStartTick = g_st.tick;
            fprintf(stderr, "[roster_test] STAGE_START id=%s frame=%llu tick=%d\n",
                    CurFighter().id, static_cast<unsigned long long>(machine.frame), sStartTick);
        }
        const int32_t t = g_st.tick - sStartTick;
        const FighterDef &f = CurFighter();

        // Phase 1 (t=4..38): Double-tap Sprint + Running Kick
        if (t >= 4 && t <= 7) raw |= kRight;
        else if (t >= 11 && t <= 33) raw |= kRight;
        else if (t == 34) raw |= (kRight | kKick2);
        // Phase 2 (t=64..130): Ground Normals + Chain Combo (A->A->B->C->D when chainG set, or spaced normals!)
        else if (chainG && t >= 64 && t <= 120) {
            // Pull closest enemy right in front of P1 (after Running Kick has landed!) so A->A->B->C->D connects cleanly!
            if (t == 64) {
                const int px = static_cast<int16_t>(Ram16(p1 + kX));
                const int pz = static_cast<int16_t>(Ram16(p1 + kY));
                for (uint32_t i = 0; i < 24; i++) {
                    const uint32_t e = 0xFFC8F4u + i * 0xE0u;
                    if (Ram8(e) == 1 && Ram16(e + 0x6C) > 0) {
                        SetRam32(e + 0x08, static_cast<uint32_t>(static_cast<int32_t>(static_cast<int16_t>(px + 34)) << 16));
                        SetRam32(e + 0x10, static_cast<uint32_t>(static_cast<int32_t>(static_cast<int16_t>(pz)) << 16));
                        SetRam16(e + 0x6C, 120);
                        break;
                    }
                }
                g_st.facing = 1; SetRam8(p1 + 0x24, 1);
            }
            if (t == 66) raw |= kPunch1;      // A #1
            else if (t == 72) raw |= kPunch1; // A #2 (buffered during A#1 hitstop -> rapid A->A chain!)
            else if (t == 79) raw |= kPunch3; // B    (chain A->B!)
            else if (t == 89) raw |= kKick1;  // C    (chain B->C!)
            else if (t == 101) raw |= kKick2; // D    (chain C->D multi-hit!)
        } else if (t == 64) raw |= kPunch1;
        else if (t == 78) raw |= kPunch3;
        else if (t == 94) raw |= kKick1;
        else if (t == 112) raw |= kKick2;
        else if (t == 132) raw |= (kDown | kKick2);
        else if (t == 154) raw |= kPunch2;
        else if (t == 162) raw |= kKick2;
        // Phase 3 & 4: State-driven cast of EVERY base special (0..baseSpecialCount-1) AND every Dragon special (if hasDragonForm)!
        // Uses real H quick-cast once idle so 100% of all 76 specials across all 12 fighters execute & get verified cleanly!
        static int sCastPhase = 0; // 0=base, 1=dragon, 2=done
        static int sNextSlot = 0;
        static int sIdleWait = 0;
        static int32_t sDoneTick = -1;
        if (t == 186) {
            sCastPhase = 0; sNextSlot = 0; sIdleWait = 0; sDoneTick = -1;
            g_slotTrack = {};
            g_st.chargeMp = 300;
            const int camX = static_cast<int16_t>(Ram16(kVars + 0x744));
            SetRam32(p1 + kX, static_cast<uint32_t>(static_cast<int32_t>(static_cast<int16_t>(camX + 110)) << 16));
            g_st.facing = 1; SetRam8(p1 + 0x24, 1);
        } else if (t >= 190 && sCastPhase < 2) {
            SetRam8(p1 + 0x51, 1);
            SetRam8(p1 + 0x48, 0); // Clean silent test invuln (no 0xEC sparkle spam, no enemy hit interrupt)
            const bool ready = IsLocomotion(g_st.action) && g_st.posH <= 0.5f && !IsP1HurtOrLocked();
            if (ready) sIdleWait++; else sIdleWait = 0;
            if (sIdleWait == 6) {
                const int camX = static_cast<int16_t>(Ram16(kVars + 0x744));
                SetRam32(p1 + kX, static_cast<uint32_t>(static_cast<int32_t>(static_cast<int16_t>(camX + 72)) << 16));
                g_st.facing = 1; SetRam8(p1 + 0x24, 1);
                g_st.chargeMp = 250;
                if (sCastPhase == 0) {
                    if (sNextSlot < f.baseSpecialCount) {
                        g_st.dragonForm = 0;
                        g_st.quickSkillIdx = static_cast<uint8_t>(sNextSlot);
                        raw |= kJimmyQuickCast;
                        g_slotTrack = {true, f.id, "base", sNextSlot, f.baseSpecials[sNextSlot].shortName,
                                       static_cast<uint8_t>(kActSpec0 + sNextSlot), g_st.chargeMp, g_st.chargeMp,
                                       g_st.totalHitsLanded, g_st.totalWavesSpawned, g_st.totalCmdGrabs,
                                       static_cast<int16_t>(Ram16(p1 + kX)), 0, 0, 0};
                        fprintf(stderr, "[roster_test] CAST id=%s kind=base slot=%d name=%s frame=%llu\n",
                                f.id, sNextSlot, f.baseSpecials[sNextSlot].shortName,
                                static_cast<unsigned long long>(machine.frame));
                        sNextSlot++;
                    } else if (f.hasDragonForm && f.dragonSpecialCount > 0) {
                        sCastPhase = 1; sNextSlot = 0; sIdleWait = 0;
                        g_st.dragonForm = 1; g_st.dragonTimer = kDragonDurationFrames;
                    } else {
                        sCastPhase = 2; sDoneTick = t;
                    }
                } else if (sCastPhase == 1) {
                    if (sNextSlot < f.dragonSpecialCount) {
                        g_st.dragonForm = 1; g_st.dragonTimer = kDragonDurationFrames;
                        g_st.quickSkillIdx = static_cast<uint8_t>(sNextSlot);
                        raw |= kJimmyQuickCast;
                        g_slotTrack = {true, f.id, "dragon", sNextSlot, f.dragonSpecials[sNextSlot].shortName,
                                       static_cast<uint8_t>(kActDSpec0 + sNextSlot), g_st.chargeMp, g_st.chargeMp,
                                       g_st.totalHitsLanded, g_st.totalWavesSpawned, g_st.totalCmdGrabs,
                                       static_cast<int16_t>(Ram16(p1 + kX)), 0, 0, 0};
                        fprintf(stderr, "[roster_test] CAST id=%s kind=dragon slot=%d name=%s frame=%llu\n",
                                f.id, sNextSlot, f.dragonSpecials[sNextSlot].shortName,
                                static_cast<unsigned long long>(machine.frame));
                        sNextSlot++;
                    } else {
                        sCastPhase = 2; sDoneTick = t;
                    }
                }
            }
        } else if (sCastPhase == 2 && sDoneTick > 0) {
            const int dt = t - sDoneTick;
            SetRam8(p1 + 0x51, 1);
            SetRam8(p1 + 0x48, 0);
            if (dt == 2) {
                const int camX = static_cast<int16_t>(Ram16(kVars + 0x744));
                SetRam32(p1 + kX, static_cast<uint32_t>(static_cast<int32_t>(static_cast<int16_t>(camX + 150)) << 16));
                g_st.facing = 1; SetRam8(p1 + 0x24, 1);
                g_st.action = kActIdle; g_st.actAge = 0; g_st.posH = 0; g_st.velH = 0;
            } else if (dt >= 12 && dt <= 36) {
                SetRam8(kVars + 0x4DD, 1);
                SetRam8(kVars + 0x503, 1);
                SetRam32(p1 + 0x04, 0x02000018u);
                if (dt == 12) {
                    fprintf(stderr, "[roster_test] WIN_START id=%s frame=%llu\n",
                            f.id, static_cast<unsigned long long>(machine.frame));
                }
            } else if (dt == 38) {
                fprintf(stderr, "[roster_test] PASS id=%s hits=%d chains=%d waves=%d specials=%d runs=%d voices=%d drg=%u cmdGrabs=%d origPort=0x%04X\n",
                        f.id, g_st.totalHitsLanded, g_st.totalChainCancels, g_st.totalWavesSpawned, g_st.totalSpecialsCast,
                        g_st.totalRuns, g_voicesPlayedCount, g_st.dragonForm, g_st.totalCmdGrabs, Ram16(0x90A008u));
            }
        }
        return;
    }

    // Legacy TEST=6 (Select Screen check)
    if (step == 4) {
        if (legacyMode[0] == '6') {
            if (g_st.selTick == 20) raw |= kRight;        // Jimmy(1) -> Marian(2)
            else if (g_st.selTick == 32) raw |= kPunch1;  // Confirm or reject depending on unlocked
            else if (g_st.selTick == 48) raw |= kLeft;    // Back to Jimmy(1)
            else if (g_st.selTick == 56) raw |= kLeft;    // Billy(0)
            else if (g_st.selTick == 66) raw |= kPunch1;  // Confirm Billy!
        } else if ((machine.frame % 16) < 4) {
            raw |= kPunch1;
        }
    }
}

} // namespace

void Register() {
    Game &game = TheGame();
    game.compatHash = RosterCompatHash;
    game.features.push_back(
        {"jimmy_dd", "Game", "Double Dragon Roster (1P-3P)",
#ifdef __ANDROID__
         "Import Dino-DD.zip first. A/B/C/D attack, JUMP jumps, DUCK crouches. NEXT selects a skill and CAST uses it. Enable on all devices before joining.",
#else
         "All 12 Neo Geo 1995 Double Dragon fighters for 1P-3P co-op & netplay (1P WASD + J/K/L/I + Space Jump + Ctrl Crouch, G/H quick-cast, original voices, Billy & Jimmy Dragon Transform). Press F8 to toggle.",
#endif
         0});
}

void OnObjListBegin() {
    g_sharedAux.frameObjDepthCount = 0;
    for (int p = 0; p < kDdPlayers; p++) {
        g_pl[p].aux.capturedP1Seen = 0;
        g_pl[p].aux.capturedP1Split = 0;
    }
}

bool OnObjDrawBefore(M68K &c) {
    if (!IsJimmyFeatureOn()) return false;
    bool anyRendered = false;
    for (int p = 0; p < kDdPlayers; p++) {
        if (IsJimmyRenderedFor(p)) { anyRendered = true; break; }
    }
    if (!anyRendered) return false;

    const uint32_t objListBase = Ram16(kVars + 0x69B4) != 0 ? 0x900000u : 0x904000u;
    const uint32_t curPtr = c.a[4] & 0xFFFFFFu;
    const int slot = curPtr >= objListBase ? static_cast<int>((curPtr - objListBase) / 8u) : 0;
    const uint32_t ent = 0xFF0000u | (c.a[0] & 0xFFFFu);
    if (g_sharedAux.frameObjDepthCount < kMaxObjDepths) {
        g_sharedAux.frameObjDepths[g_sharedAux.frameObjDepthCount++] = {
            static_cast<int16_t>(Ram16(ent + 0x10)), static_cast<int16_t>(slot)};
    }

    for (int p = 0; p < kDdPlayers; p++) {
        if (!IsJimmyRenderedFor(p)) continue;
        const uint32_t pa = Player(p);
        if (ent == pa) {
            g_pl[p].aux.capturedP1Split = static_cast<int16_t>(std::max<int>(g_pl[p].aux.capturedP1Split, slot));
            g_pl[p].aux.capturedP1Seen = 1;
            if (Ram8(ent + 0x53) != 0 && static_cast<int16_t>(Ram16(ent + 0x0C)) < 24) {
                SetRam8(ent + 0x53, static_cast<uint8_t>(Ram8(ent + 0x53) | 0x80u));
            }
            c.pc = At(0x01405E);
            c.cycles += 200;
            return true;
        }
        if (Ram16(pa + 0xB6) != 0 && Ram16(pa + 0xB4) != 0 && ent == (0xFF0000u | Ram16(pa + 0xB4))) {
            g_pl[p].aux.capturedP1Split = static_cast<int16_t>(std::max<int>(g_pl[p].aux.capturedP1Split, slot + 1));
        }
    }
    return false;
}

void RebuildAllStagePendingSprites(bool updateHud);

void BeforeFramePlayer(Machine &machine, int playerIdx) {
    SelectActivePlayer(playerIdx);
    const uint32_t p1 = CurPlayerAddr();
    const uint16_t raw = machine.players[playerIdx];

    if (IsJimmyFeatureOn()) {
        if (Ram8(p1 + 0xA2) == 6 || Ram8(p1 + 0xA2) == 4 || g_st.wasInStage != 0 || playerIdx == 0) {
            LoadFighterAtomic(g_st.fighterId, &machine);
        }
    }

    // Native Cadillacs & Dinosaurs Mid-Stage Join-In / Continue Character Switch (`p + 0xA2 == 4`)!
    // Works for 1P, 2P, and 3P independently: cycle all 12 Double Dragon fighters directly inside
    // each player's own top HUD panel while other active players keep fighting!
    if (IsContinueChooseActive()) {
        if (g_st.grabTarget != 0) ReleaseGrabTarget(false);
        if (g_st.cmdGrabTarget != 0) ReleaseCmdGrabTarget(false);
        if (g_st.thrownEnemy != 0) AbortThrownEnemy(p1);
        if (g_aux.superInvulnOwned) {
            g_aux.superInvulnOwned = 0;
            g_aux.superInvulnGrace = 0;
        }
        if (!g_aux.continueChooseActive) {
            g_aux.continueChooseActive = 1;
            g_st.selCursor = (g_st.fighterId < kRosterCount && kRoster[g_st.fighterId].unlocked)
                                 ? g_st.fighterId
                                 : kDefaultFighterForPlayer[playerIdx];
            g_st.selPrevRaw = raw;
            g_st.selMoveHold = 0;
            g_aux.tallyPortraitActive = 0;
            LoadPreviewPack(g_st.selCursor);
        }
        const uint16_t newly = static_cast<uint16_t>(raw & ~g_st.selPrevRaw);
        const bool heldDir = (raw & (kLeft | kRight | kUp | kDown)) != 0;
        bool stepMove = (newly & (kLeft | kRight | kUp | kDown)) != 0;
        if (heldDir && !stepMove) {
            if (++g_st.selMoveHold >= 14 && (g_st.selMoveHold % 5) == 0) stepMove = true;
        } else if (!heldDir) {
            g_st.selMoveHold = 0;
        }
        if (stepMove) {
            int delta = 0;
            if ((raw & kLeft) != 0 || (raw & kUp) != 0) delta = -1;
            else if ((raw & kRight) != 0 || (raw & kDown) != 0) delta = 1;
            if (delta != 0) {
                int next = static_cast<int>(g_st.selCursor);
                for (int tries = 0; tries < kRosterCount; tries++) {
                    next = (next + delta + kRosterCount) % kRosterCount;
                    if (kRoster[next].unlocked) break;
                }
                if (next != static_cast<int>(g_st.selCursor)) {
                    g_st.selCursor = static_cast<uint8_t>(next);
                    LoadPreviewPack(g_st.selCursor);
                    PlaySelectTone(1);
                }
            }
        }
        SetRam8(p1 + kCharacter, PickDistinctNativeChar(playerIdx));
        // Strip directional inputs from 68k so native box doesn't churn Jack/Mustapha/Hannah/Mess;
        // map any of J/K/L/I to kPunch1 so any attack key (plus Start) confirms!
        uint16_t passRaw = static_cast<uint16_t>(raw & ~static_cast<uint16_t>(kLeft | kRight | kUp | kDown | kJimmyExtBits));
        if ((newly & (kPunch1 | kPunch3 | kKick1 | kKick2)) != 0) passRaw |= kPunch1;
        machine.players[playerIdx] = passRaw;
        g_st.selPrevRaw = raw;
        g_st.prevRaw = raw;
        return;
    }
    if (g_aux.continueChooseActive) {
        CommitContinueChooseIfConfirmed(&machine);
    }

    if (!IsJimmyRendered()) {
        if (g_st.grabTarget != 0) ReleaseGrabTarget(false);
        if (g_st.cmdGrabTarget != 0) ReleaseCmdGrabTarget(false);
        if (g_st.thrownEnemy != 0) AbortThrownEnemy(p1);
        // Allow ANY of J/K/L/I/Space to accelerate pre-stage / inter-stage cutscenes (`09E38C` checks bits 0x30)
        if (IsJimmyFeatureOn() && Ram8(kStep) == 0x0C && (Ram8(kVars + 0x4D8) & 1) != 0) {
            if ((raw & (kPunch1 | kPunch2 | kPunch3 | kKick1 | kKick2)) != 0) {
                machine.players[playerIdx] = static_cast<uint16_t>(raw | kPunch1 | kPunch2);
            }
        }
        g_st.prevRaw = raw;
        g_st.wasInStage = 0;
        g_st.stageEntered = 0;
        g_aux.pendingRenderValid = 0;
        g_aux.capturedP1Seen = 0;
        g_aux.lastWalkValid = 0;
        return;
    }
    if (g_aux.capturedP1Seen) g_st.stageEntered = 1;

    if (!g_st.wasInStage) {
        g_st.wasInStage = 1;
        g_st.action = kActIdle;
        g_st.posH = g_st.velH = g_st.velX = g_st.fracX = 0.0f;
        g_st.gravH = 0.34f;
        g_st.dragX = 1.0f;
        g_st.grabTarget = 0;
        g_st.cmdGrabTarget = 0;
        g_st.cmdGrabStyle = 0;
        g_st.cmdGrabReleased = 0;
        g_st.wakeupInvuln = 0;
        g_aux.superInvulnOwned = 0;
        g_aux.superInvulnGrace = 0;
        g_st.introComboTick = 0;
        g_st.chainJabCount = 0;
        g_st.bufActionBtn = 0;
        g_st.bufActionTtl = 0;
        g_st.bufQuickCastTtl = 0;
        g_st.grabTimer = g_st.grabCooldown = g_st.grabHits = 0;
        g_st.thrownEnemy = 0;
        g_aux.thrownEnemyType = 0;
        g_aux.thrownEnemySettled = 0;
        g_aux.inChainCombo = 0;
        g_aux.scoreAddedDuringPickup = 0;
        g_aux.lastWalkValid = 0;
        g_aux.walkSpeedFrac = 0.0f;
        g_st.prevHp = static_cast<int32_t>(Ram16(p1 + 0x6C));
        g_st.facing = Ram8(p1 + 0x24);
        g_st.preTurnFacing = g_st.facing;
        RbClear();
        for (auto &w : g_st.waves) w.active = 0;
        for (auto &fx : g_st.hitFx) fx.active = 0;
    }

    g_st.tick++;
    // G key: cycle Quick-Cast skill ANYTIME in-stage (works even while hurt, knocked down, in cutscenes, grabbing, or picking up items!)
    const bool newCycleSkill = ((raw & kJimmyCycleSkill) != 0) && ((g_st.prevRaw & kJimmyCycleSkill) == 0);
    if (newCycleSkill) {
        const FighterDef &cf = CurFighter();
        const bool isDrg = g_st.dragonForm != 0 && cf.hasDragonForm;
        const int qCnt = std::max(1, static_cast<int>(isDrg ? cf.dragonSpecialCount : cf.baseSpecialCount));
        g_st.quickSkillIdx = static_cast<uint8_t>((g_st.quickSkillIdx + 1) % qCnt);
        g_st.quickCastWarnTtl = 0;
    }
    if (g_st.wakeupInvuln > 0) g_st.wakeupInvuln--;
    if (g_st.lastCmdTtl > 0) g_st.lastCmdTtl--;
    if (g_st.quickCastWarnTtl > 0) g_st.quickCastWarnTtl--;
    if (g_st.pickupChargePopupTtl > 0) g_st.pickupChargePopupTtl--;
    if (g_st.grabCooldown > 0) g_st.grabCooldown--;
    // F04: separate Dragon timer decrement from exit check so expiry mid-jump/mid-attack cleanly exits on first idle grounded frame!
    if (g_st.dragonForm) {
        if (g_st.dragonTimer > 0) g_st.dragonTimer--;
        if (g_st.dragonTimer == 0 && IsLocomotion(g_st.action) && g_st.posH <= 0.5f && !IsP1HurtOrLocked()) {
            g_st.dragonForm = 0;
            g_st.quickSkillIdx = 0;
        }
    }

    if (!g_st.announced && g_aux.capturedP1Seen && Ram8(kVars + 0x4DD) == 0) {
        g_st.announced = 1;
        PlayFighterVoice(kVoiceAnnounce, 64 + playerIdx * 128, 1, 0.88f);
    }

    const uint32_t curDinoState = Ram32(p1 + 0x04);
    if (!IsNativeDinoAction(g_st.action) && !IsDinoWeaponActionState(curDinoState)) SetRam8(p1 + 0x49, 0);
    SetRam8(p1 + 0xF0, 4);
    for (uint32_t i = 0; i < 24; i++) {
        const uint32_t e = 0xFFC8F4u + i * 0xE0u;
        if (Ram8(e + 0x2E) == 0x0E && Ram16(e + 0x70) == static_cast<uint16_t>(p1 & 0xFFFFu)) {
            SetRam8(e + 0x2E, 0);
            SetRam16(e + 0x70, 0);
        }
    }

    const FighterMoveSpec *preSp = ActiveMoveSpec(g_st.action);
    const bool superInvulnPre = (preSp && preSp->costMp >= kSuperCost) || (g_aux.superInvulnGrace > 0);
    int32_t curHp = static_cast<int32_t>(Ram16(p1 + 0x6C));
    if (superInvulnPre && g_st.prevHp > 0 && curHp < g_st.prevHp) {
        // Defense-in-depth: never allow HP loss during true Super/Finisher invulnerability!
        SetRam16(p1 + 0x6C, static_cast<uint16_t>(g_st.prevHp));
        curHp = g_st.prevHp;
    }
    if (curHp < g_st.prevHp && curHp >= 0) GrantCharge(15);
    g_st.prevHp = curHp;

    StepThrownEnemy(p1);
    StepProjectilesAndFx();

    g_st.prevCutX = static_cast<int16_t>(Ram16(p1 + kX));
    g_st.prevCutZ = static_cast<int16_t>(Ram16(p1 + kY));
    g_st.prevCutValid = 1;

    // Instant Wakeup Control: as soon as knockdown finishes landing & enters getup (0x02021E00 / 20 / 22)
    // with HP > 0, unlock P1 immediately with brief 32-frame wakeup invuln so standing up has ZERO freeze!
    if (Ram16(p1 + 0x6C) > 0 && Ram8(kVars + 0x4DD) == 0 && Ram8(p1 + 0x04) == 2) {
        const uint8_t s1 = Ram8(p1 + 0x05), s2 = Ram8(p1 + 0x06);
        if (s1 == 2 && (s2 == 0x1E || s2 == 0x20 || s2 == 0x22)) {
            if (std::getenv("CPS2RECOMP_TEST_WAKEUP")) {
                fprintf(stderr, "[wakeup] INSTANT_UNLOCK f=%llu prevSt=0x%08X hp=%u\n",
                        static_cast<unsigned long long>(machine.frame), Ram32(p1 + 0x04), Ram16(p1 + 0x6C));
            }
            ForceDinoIdle(p1);
            SetRam8(p1 + kInPlay, 1);
            SetRam8(p1 + 0x59, 0);
            SetRam8(p1 + 0x2E, 0);
            SetRam16(p1 + 0x0C, static_cast<uint16_t>(GetGroundH(p1)));
            g_st.wakeupInvuln = 32;
            g_st.hurtAge = 0;
            g_st.action = kActIdle;
            g_st.actAge = 0;
            g_st.posH = g_st.velH = g_st.velX = g_st.fracX = 0.0f;
        }
    }

    // Hurt / Knockdown / Cutscene / Victory lock handling
    if (IsP1HurtOrLocked()) {
        if (Ram8(p1 + 0x05) == 2 && Ram8(p1 + 0x59) > 10) SetRam8(p1 + 0x59, 10);
        if (g_st.grabTarget != 0) ReleaseGrabTarget(false);
        if (g_st.cmdGrabTarget != 0) ReleaseCmdGrabTarget(false);
        if (Ram16(p1 + 0x6C) == 0 && g_st.thrownEnemy != 0) AbortThrownEnemy(p1);
        // F09: clear pending attack buffers on hurt/cutscene lock so stale inputs never fire after recovery!
        g_st.bufActionBtn = 0;
        g_st.bufActionTtl = 0;
        g_st.bufQuickCastTtl = 0;
        g_aux.inChainCombo = 0;
        g_aux.lastWalkValid = 0;
        g_st.action = kActIdle;
        g_st.actAge = 0;
        g_st.posH = g_st.velH = g_st.velX = g_st.fracX = 0.0f;
        g_st.cutsceneTick++;
        const uint32_t sub24 = Ram32(p1 + 0x04) & 0x00FFFFFFu;
        const bool isTrueHurt = IsP1TrueHurtOrDead(p1);
        if (isTrueHurt) {
            g_st.hurtAge++; g_st.winTick = 0; g_st.winVoicePlayed = 0; g_st.introComboTick = 0;
        } else if (sub24 == 0x00000Eu) {
            // Stage 1 (and scripted) opening scatter desperation move (`0x0200000E`):
            // Choreograph each fighter's authentic 2-step opening combo + battle shout + surrounding hit sparks!
            g_st.hurtAge = 0; g_st.winTick = 0; g_st.winVoicePlayed = 0;
            g_st.introComboTick++;
            const int px = static_cast<int16_t>(Ram16(p1 + kX));
            const int pz = static_cast<int16_t>(Ram16(p1 + kY));
            const int ph = static_cast<int16_t>(Ram16(p1 + 0x0C));
            const int camX = static_cast<int16_t>(Ram16(kVars + 0x744));
            if (g_st.introComboTick == 1) {
                PlayFighterVoice(kVoiceAtkHeavy, px - camX, 0, 0.90f);
                SpawnHitFx(static_cast<float>(px + 22), static_cast<float>(ph + 38), static_cast<float>(pz - 2), 1);
            } else if (g_st.introComboTick == 9) {
                const FighterDef &cf = CurFighter();
                const int finSlot = std::clamp(kIntroFinisherSlot[cf.idIndex], 0, std::max(0, static_cast<int>(cf.baseSpecialCount) - 1));
                const int vSlot = (cf.baseSpecialCount > 0) ? static_cast<int>(cf.baseSpecials[finSlot].voiceSlot) : static_cast<int>(kVoiceAtkHeavy);
                PlayFighterVoice(vSlot, px - camX, 0, 0.96f);
                EnqueueDinoHitSfx(0x3Bu, px - camX);
                SpawnHitFx(static_cast<float>(px - 26), static_cast<float>(ph + 38), static_cast<float>(pz - 2), 0);
                SpawnHitFx(static_cast<float>(px + 26), static_cast<float>(ph + 38), static_cast<float>(pz - 2), 1);
            } else if (g_st.introComboTick == 19) {
                SpawnHitFx(static_cast<float>(px - 38), static_cast<float>(ph + 42), static_cast<float>(pz - 2), 0);
                SpawnHitFx(static_cast<float>(px + 38), static_cast<float>(ph + 42), static_cast<float>(pz - 2), 1);
            }
        } else if (IsP1VictoryState(p1)) {
            g_st.hurtAge = 0; g_st.introComboTick = 0;
            g_st.winTick++;
            if (!g_st.winVoicePlayed && g_st.winTick == 2) {
                g_st.winVoicePlayed = 1;
                PlayFighterVoice(kVoiceWinQuote, static_cast<int16_t>(Ram16(p1 + kX)) - static_cast<int16_t>(Ram16(kVars + 0x744)), 0, 0.96f);
            }
        } else {
            g_st.hurtAge = 0; g_st.winTick = 0; g_st.winVoicePlayed = 0; g_st.introComboTick = 0;
        }
        g_st.prevRaw = raw;
        if (!isTrueHurt) {
            // Cutscene / Intro / Victory: restore original arcade button fast-forward (`09E38C` checks 0x30 = kPunch1|kPunch2)!
            const bool anyBtn = (raw & (kPunch1 | kPunch2 | kPunch3 | kKick1 | kKick2)) != 0;
            machine.players[playerIdx] = anyBtn
                                             ? static_cast<uint16_t>((raw & (0x0Fu | kStart)) | kPunch1 | kPunch2)
                                             : static_cast<uint16_t>(raw & (0x0Fu | kStart));
        } else {
            machine.players[playerIdx] = static_cast<uint16_t>(raw & ~static_cast<uint16_t>(kPunch1 | kPunch2 | kPunch3 | kKick1 | kKick2 | kJimmyExtBits));
        }
        return;
    }
    g_st.hurtAge = 0;
    g_st.winTick = 0;
    g_st.winVoicePlayed = 0;
    g_st.cutsceneTick = 0;
    g_st.introComboTick = 0;

    // Native Pickup / Weapon action step
    if (IsNativeDinoAction(g_st.action)) {
        g_st.actAge++;
        g_st.bufActionBtn = 0;
        g_st.bufActionTtl = 0;
        g_st.bufQuickCastTtl = 0;
        g_aux.lastWalkValid = 0;
        if (g_st.action == kActDinoPickup && !g_st.pendingPickupHandled && g_st.pendingPickupItem != 0) {
            const uint8_t cls = static_cast<uint8_t>(g_st.pendingPickupType >> 8);
            if (cls == 4) {
                const uint32_t it = g_st.pendingPickupItem;
                // F08: only settle when the treasure entity itself was collected (never from an unrelated enemy kill!)
                // and preserve any concurrent projectile/combat score earned during the pickup!
                if (Ram8(it + 0x00) != 1 || Ram8(it + 0x02) == 0xFFu) {
                    const int gain = TreasureChargeGain(g_st.pendingPickupType);
                    GrantCharge(gain);
                    SetRam8(it + 0x02, 0xFFu);
                    const uint32_t preserved = EncodeBcdScore(DecodeBcdScore(g_st.pendingPickupOldScore) + g_aux.scoreAddedDuringPickup);
                    SetRam32(p1 + kScore, preserved);
                    SetRam32(p1 + 0x110, preserved);
                    g_st.pickupChargePopupVal = static_cast<int16_t>(gain);
                    g_st.pickupChargePopupTtl = 56;
                    g_st.totalTreasuresPicked++;
                    g_st.pendingPickupHandled = 1;
                }
            } else if (cls == 1 && Ram16(p1 + 0x6C) > g_st.pendingPickupOldHp) {
                g_st.totalFoodPicked++;
                SetBanner("FOOD +HP!", 55);
                g_st.pendingPickupHandled = 1;
            } else if (cls == 2 && Ram16(p1 + 0xB6) != 0) {
                g_st.totalWeaponsPicked++;
                SetBanner("WEAPON EQUIPPED!", 55);
                g_st.pendingPickupHandled = 1;
            } else if (cls == 3 && Ram8(g_st.pendingPickupItem + 0x00) != 1) {
                SetBanner("AMMO RELOADED!", 55);
                g_st.pendingPickupHandled = 1;
            }
        }
        const uint32_t st32 = Ram32(p1 + 0x04);
        const bool stillActive = (g_st.action == kActDinoPickup) ? (IsDinoPickupState(st32) || g_st.actAge < 4)
                                                                 : (IsDinoWeaponActionState(st32) || g_st.actAge < 4);
        if (!stillActive || g_st.actAge > 36) {
            g_st.action = kActIdle;
            g_st.actAge = 0;
            g_st.pendingPickupItem = 0;
        } else {
            g_st.facing = Ram8(p1 + 0x24);
            g_st.prevRaw = raw;
            machine.players[playerIdx] = static_cast<uint16_t>(raw & ~kJimmyExtBits);
            return;
        }
    }

    // Read inputs
    const bool newA = ((raw & kPunch1) != 0) && ((g_st.prevRaw & kPunch1) == 0);
    const bool newB = ((raw & kPunch3) != 0) && ((g_st.prevRaw & kPunch3) == 0);
    const bool newC = ((raw & kKick1) != 0) && ((g_st.prevRaw & kKick1) == 0);
    const bool newD = ((raw & kKick2) != 0) && ((g_st.prevRaw & kKick2) == 0);
    const bool newJump = ((raw & kPunch2) != 0) && ((g_st.prevRaw & kPunch2) == 0);
    const bool newQuickCast  = ((raw & kJimmyQuickCast) != 0)  && ((g_st.prevRaw & kJimmyQuickCast) == 0);

    if (newA) g_st.lastPressA = g_st.tick;
    if (newB) g_st.lastPressB = g_st.tick;
    if (newC) g_st.lastPressC = g_st.tick;
    if (newD) g_st.lastPressD = g_st.tick;

    const FighterDef &f = CurFighter();
    const bool dragon = g_st.dragonForm != 0 && f.hasDragonForm;

    const uint8_t dir9 = RawToDir9Abs(raw);
    if (dir9 != g_st.prevDir9) { RbPush(dir9, g_st.tick); g_st.prevDir9 = dir9; }

    const bool rawLeft = (raw & kLeft) != 0, rawRight = (raw & kRight) != 0, rawDown = (raw & kDown) != 0;
    const bool rawCrouch = (raw & kJimmyCrouch) != 0;

    // F09: Consistent 7-simulation-frame arcade input buffer (decays every active combat frame,
    // including during hitstop & recovery, so 1..7 frames early fires cleanly and >=8 expires).
    if (g_st.bufActionTtl > 0) {
        g_st.bufActionTtl--;
        if (g_st.bufActionTtl == 0) g_st.bufActionBtn = 0;
    }
    if (g_st.bufQuickCastTtl > 0) g_st.bufQuickCastTtl--;

    if (newQuickCast) g_st.bufQuickCastTtl = 8;
    if (newD)         { g_st.bufActionBtn = (rawDown || rawCrouch) ? 5 : 4; g_st.bufActionTtl = 8; }
    else if (newC)    { g_st.bufActionBtn = rawCrouch ? 9 : 3; g_st.bufActionTtl = 8; }
    else if (newB)    { g_st.bufActionBtn = rawCrouch ? 8 : 2; g_st.bufActionTtl = 8; }
    else if (newA)    { g_st.bufActionBtn = rawCrouch ? 7 : 1; g_st.bufActionTtl = 8; }
    else if (newJump) { g_st.bufActionBtn = 6; g_st.bufActionTtl = 8; }

    if (IsLocomotion(g_st.action)) {
        const uint8_t oldF = g_st.facing;
        if (rawRight && !rawLeft) g_st.facing = 1;
        else if (rawLeft && !rawRight) g_st.facing = 0;
        if (g_st.facing != oldF) { g_st.preTurnFacing = oldF; g_st.turnTick = g_st.tick; }
    }

    // Active Grab state machine
    if (IsGrabAction(g_st.action)) {
        g_st.bufActionBtn = 0;
        g_st.bufActionTtl = 0;
        g_st.bufQuickCastTtl = 0;
        g_aux.lastWalkValid = 0;
        StepGrabStateMachine(p1, raw, newA, newB, newC, newD, newJump);
        ForceDinoIdle(p1);
        if (g_st.action == kActGrabThrow) {
            SetRam8(p1 + 0x51, 1);
            SetRam8(p1 + 0x48, 0);
        }
        SetRam8(p1 + 0x24, g_st.facing);
        machine.players[playerIdx] = static_cast<uint16_t>(raw & ~static_cast<uint16_t>(0x7Fu | kJimmyExtBits));
        g_st.prevRaw = raw;
        return;
    }

    // Jump / Aerial gravity
    if (g_st.posH > 0.0f || g_st.velH > 0.0f || g_st.action == kActJump || IsAirNormal(g_st.action) || g_st.action == kActRunKick) {
        if (g_st.hitstop == 0) {
            g_st.posH += g_st.velH;
            g_st.velH -= g_st.gravH;
            if (g_st.posH > static_cast<float>(g_st.maxHeightReached)) g_st.maxHeightReached = static_cast<int32_t>(std::round(g_st.posH));
            if (g_st.posH <= 0.0f) {
                g_st.posH = g_st.velH = 0.0f;
                if (g_st.action == kActJump || IsAirNormal(g_st.action) || g_st.action == kActRunKick) {
                    g_st.action = kActIdle; g_st.actAge = 0; g_st.velX = 0.0f;
                }
            }
            if (g_st.action == kActJump || IsAirNormal(g_st.action)) {
                if (rawRight && !rawLeft) g_st.velX = std::max(g_st.velX, 2.4f);
                else if (rawLeft && !rawRight) g_st.velX = std::min(g_st.velX, -2.4f);
                else g_st.velX *= 0.94f;
                MoveP1X(p1, g_st.velX);
            }
        }
    }

    if (IsCommittedAttack(g_st.action)) StepMoveDisplacement(p1);

    if (g_st.hitstop > 0) {
        g_st.hitstop--;
    } else if (!IsLocomotion(g_st.action)) {
        g_st.actAge++;
        const int total = g_pack.AnimTotalTicks(ActionToAnim(g_st.action));
        if (g_st.action == kActRunKick) {
            if (g_st.posH <= 0.5f || g_st.actAge >= 26) {
                g_st.action = kActIdle; g_st.actAge = 0; g_st.posH = g_st.velH = g_st.velX = 0.0f;
            }
        } else if (g_st.action != kActJump) {
            if (g_st.actAge >= total && g_st.posH > 0.5f && g_st.gravH < 0.1f) g_st.gravH = 0.34f;
            if (g_st.actAge >= total && (g_st.posH <= 0.5f || IsAirNormal(g_st.action))) {
                if (g_st.cmdGrabTarget != 0) FinishCmdGrabSlam(p1, ActiveMoveSpec(g_st.action));
                if (IsAirNormal(g_st.action) && g_st.posH > 0.5f) { g_st.action = kActJump; g_st.actAge = 16; }
                else if (rawCrouch) {
                    // Stay smoothly in full low crouch hold when Ctrl is still held after a crouching attack finishes!
                    g_st.action = kActCrouch;
                    g_st.actAge = g_pack.AnimTotalTicks(ActionToAnim(kActCrouch));
                    g_st.posH = g_st.velH = g_st.velX = 0.0f;
                } else {
                    g_st.action = kActIdle; g_st.actAge = 0; g_st.posH = g_st.velH = g_st.velX = 0.0f;
                }
            }
        }
    }

    // Special / Super cancel rules + Double Dragon Chain Combo (A->A, A->B->C->D) + 7-frame Input Buffer
    const bool nowInAir = g_st.posH > 0.5f;
    const bool canCancelNormal = (IsGroundNormal(g_st.action) &&
                                  (g_st.actHitConnected != 0 ||
                                   ((g_st.action == kActLpFar || g_st.action == kActLpClose || g_st.action == kActCrouchLp) && g_st.actAge >= 3)));
    const bool canStartSpecial = (g_st.hitstop == 0) && (IsLocomotion(g_st.action) || g_st.action == kActJump || canCancelNormal);

    const bool effQuickCast = (g_st.hitstop == 0) && (newQuickCast || g_st.bufQuickCastTtl > 0);
    const bool effA     = (g_st.hitstop == 0) && (newA || (g_st.bufActionTtl > 0 && (g_st.bufActionBtn == 1 || g_st.bufActionBtn == 7)));
    const bool effB     = (g_st.hitstop == 0) && (newB || (g_st.bufActionTtl > 0 && (g_st.bufActionBtn == 2 || g_st.bufActionBtn == 8)));
    const bool effC     = (g_st.hitstop == 0) && (newC || (g_st.bufActionTtl > 0 && (g_st.bufActionBtn == 3 || g_st.bufActionBtn == 9)));
    const bool effD     = (g_st.hitstop == 0) && (newD || (g_st.bufActionTtl > 0 && (g_st.bufActionBtn == 4 || g_st.bufActionBtn == 5)));
    const bool effCrA   = (g_st.hitstop == 0) && ((newA && rawCrouch) || (g_st.bufActionTtl > 0 && g_st.bufActionBtn == 7));
    const bool effCrB   = (g_st.hitstop == 0) && ((newB && rawCrouch) || (g_st.bufActionTtl > 0 && g_st.bufActionBtn == 8));
    const bool effCrC   = (g_st.hitstop == 0) && ((newC && rawCrouch) || (g_st.bufActionTtl > 0 && g_st.bufActionBtn == 9));
    const bool effSweep = (g_st.hitstop == 0) && ((newD && (rawDown || rawCrouch)) || (g_st.bufActionTtl > 0 && g_st.bufActionBtn == 5));
    const bool effJump  = (g_st.hitstop == 0) && (newJump || (g_st.bufActionTtl > 0 && g_st.bufActionBtn == 6));

    bool actionStarted = false;
    if (canStartSpecial && effQuickCast) {
        const FighterMoveSpec *list = dragon ? f.dragonSpecials : f.baseSpecials;
        const int cnt = dragon ? f.dragonSpecialCount : f.baseSpecialCount;
        if (cnt > 0) {
            const int qIdx = static_cast<int>(g_st.quickSkillIdx) % cnt;
            const FighterMoveSpec &q = list[qIdx];
            if (!nowInAir || q.airOk != 0) {
                if (g_st.chargeMp < q.costMp) {
                    g_st.quickCastWarnTtl = 48;
                    g_st.bufQuickCastTtl = 0;
                } else {
                    if (g_slotTrack.active && !g_slotTrack.entered) {
                        g_slotTrack.mpBefore = g_st.chargeMp;
                    }
                    if (q.costMp > 0) GrantCharge(-q.costMp);
                    if (g_slotTrack.active && !g_slotTrack.entered) {
                        g_slotTrack.mpAfter = g_st.chargeMp;
                    }
                    RbClear();
                    g_st.chainJabCount = 0;
                    StartAction(static_cast<uint8_t>((dragon ? kActDSpec0 : kActSpec0) + qIdx), g_st.facing, 1, q.banner);
                    g_st.totalQuickCasts++;
                    actionStarted = true;
                }
            }
        }
    }

    if (!actionStarted && canStartSpecial && (effA || effB || effC || effD)) {
        const CmdMatch cm = ResolveCommand(g_st.facing, g_st.tick, effA, effB, effC, effD, g_st.chargeMp, nowInAir);
        if (cm.action != kActIdle) {
            if (cm.costMp > 0) GrantCharge(-cm.costMp);
            RbClear();
            g_st.chainJabCount = 0;
            StartAction(cm.action, cm.facing, cm.strong, cm.banner);
            actionStarted = true;
        }
    }

    bool passNativeJToDino = false;
    if (!actionStarted && g_st.hitstop == 0) {
        // Authentic Neo Geo Double Dragon Normal-to-Normal Chain Combo (A->A rapid jab + A->B->C->D ascending chain!)
        // On hit: cancels immediately once hitstop ends. On whiff: cancels dead trailing recovery frames past last active frame!
        if (IsGroundNormal(g_st.action)) {
            const int curTier = NormalTier(g_st.action);
            const int curNIdx = NormalSpecIndex(g_st.action);
            const NormalHitSpec &curNh = CurFighter().normals[std::clamp(curNIdx, 0, kNormalSlotCount - 1)];
            int curFrameIdx = 0;
            g_pack.GetFrameByTick(ActionToAnim(g_st.action), g_st.actAge, &curFrameIdx);
            const int lastAtkF = curNh.hitEnd[std::clamp<int>(curNh.hitCount, 1, 3) - 1];
            const bool inLateRecovery = (curFrameIdx > lastAtkF);
            const bool canChainNow = (g_st.actHitConnected != 0) || inLateRecovery;

            if (curTier == 1 && effA && g_st.chainJabCount < 2 && (g_st.actHitConnected != 0 || inLateRecovery)) {
                if (!g_st.actHitConnected) {
                    if (rawRight && !rawLeft) g_st.facing = 1;
                    else if (rawLeft && !rawRight) g_st.facing = 0;
                }
                g_st.chainJabCount++;
                g_st.totalChainCancels++;
                StartAction(effCrA ? kActCrouchLp : (HasCloseEnemyInFront(p1) ? kActLpClose : kActLpFar), g_st.facing, 0);
                g_aux.inChainCombo = 1;
                actionStarted = true;
            } else if (curTier >= 1 && curTier <= 3 && canChainNow) {
                if (!g_st.actHitConnected) {
                    if (rawRight && !rawLeft) g_st.facing = 1;
                    else if (rawLeft && !rawRight) g_st.facing = 0;
                }
                if (effB && curTier < 2) {
                    g_st.chainJabCount = 0; g_st.totalChainCancels++;
                    StartAction(effCrB ? kActCrouchLk : (HasCloseEnemyInFront(p1) ? kActLkClose : kActLk), g_st.facing, 0);
                    g_aux.inChainCombo = 1;
                    actionStarted = true;
                } else if (effC && curTier < 3) {
                    g_st.chainJabCount = 0; g_st.totalChainCancels++;
                    StartAction(effCrC ? kActCrouchHp : (HasCloseEnemyInFront(p1) ? kActHpClose : kActHpFar), g_st.facing, 1);
                    g_aux.inChainCombo = 1;
                    actionStarted = true;
                } else if (effD && curTier < 4) {
                    g_st.chainJabCount = 0; g_st.totalChainCancels++;
                    StartAction(effSweep ? kActLowSweep : (HasCloseEnemyInFront(p1) ? kActHkClose : kActHkFar), g_st.facing, 1);
                    g_aux.inChainCombo = 1;
                    actionStarted = true;
                }
            }
        } else if (g_st.action == kActJump) {
            if (effA) StartAction(kActAirLp, g_st.facing, 0);
            else if (effB) StartAction(kActAirLk, g_st.facing, 0);
            else if (effC) StartAction(kActAirHp, g_st.facing, 1);
            else if (effD) StartAction(kActAirHk, g_st.facing, 1);
        } else if (IsLocomotion(g_st.action)) {
            g_st.chainJabCount = 0;
            g_aux.inChainCombo = 0;
            // F13: Apply fighter walkSpeedMul (e.g. Amon 1.12, Abobo 0.88) ONLY when P1 actually moved horizontally
            // during native kActWalk so walls, camera locks, and other fighters (1.00) are never disturbed!
            if (g_st.action == kActWalk && g_aux.lastWalkValid != 0 && std::abs(f.walkSpeedMul - 1.0f) > 0.001f) {
                const int curX = static_cast<int16_t>(Ram16(p1 + kX));
                const int dx = curX - g_aux.lastWalkX;
                if (dx != 0 && std::abs(dx) <= 6) {
                    g_aux.walkSpeedFrac += static_cast<float>(dx) * (f.walkSpeedMul - 1.0f);
                    const int extra = static_cast<int>(std::trunc(g_aux.walkSpeedFrac));
                    if (extra != 0) {
                        g_aux.walkSpeedFrac -= static_cast<float>(extra);
                        const int camX = static_cast<int16_t>(Ram16(kVars + 0x744));
                        const int nx = std::clamp(curX + extra, camX + 18, camX + 366);
                        SetRam32(p1 + kX, static_cast<uint32_t>(static_cast<int32_t>(static_cast<int16_t>(nx)) << 16));
                    }
                }
            }
            // Refresh facing immediately if player just returned from recovery while pressing opposite direction + attack
            if (rawRight && !rawLeft) g_st.facing = 1;
            else if (rawLeft && !rawRight) g_st.facing = 0;

            if (Ram8(p1 + 0x06) == 2) {
                if (g_st.action != kActRun) { g_st.totalRuns++; g_st.runAge = 0; }
                g_st.action = kActRun;
                g_st.facing = Ram8(p1 + 0x24);
            } else if (g_st.action == kActRun) {
                g_st.action = kActIdle;
            }

            uint16_t pickType = 0;
            const uint32_t pickItem = effA ? FindPickableItem(p1, raw, pickType) : 0;
            const uint16_t heldWep = Ram16(p1 + 0xB6);

            if (effJump) {
                g_st.velX = (g_st.action == kActRun) ? (g_st.facing ? 3.8f : -3.8f)
                                                     : ((rawRight && !rawLeft) ? 2.4f : ((rawLeft && !rawRight) ? -2.4f : 0.0f));
                StartAction(kActJump, g_st.facing, 0);
            } else if (effA && pickItem != 0) {
                g_st.action = kActDinoPickup; g_st.actAge = 0;
                g_st.bufActionBtn = 0; g_st.bufActionTtl = 0;
                g_st.pendingPickupItem = pickItem; g_st.pendingPickupType = pickType;
                g_st.pendingPickupOldScore = Ram32(p1 + kScore); g_st.pendingPickupOldHp = Ram16(p1 + 0x6C);
                g_st.pendingPickupHandled = 0;
                g_aux.scoreAddedDuringPickup = 0;
                passNativeJToDino = true;
            } else if (effA && heldWep != 0) {
                g_st.action = kActDinoWeapon; g_st.actAge = 0; g_st.totalWeaponUses++;
                g_st.bufActionBtn = 0; g_st.bufActionTtl = 0;
                passNativeJToDino = true;
            } else if (g_st.action == kActRun) {
                if (effB || effD) StartAction(kActRunKick, g_st.facing, 1, "FLYING DASH KICK!");
                else if (effA || effC) StartAction(kActRunPunch, g_st.facing, 1, "DASH HAYMAKER!");
                else if (rawCrouch) { g_st.action = kActCrouch; g_st.actAge = 0; }
                else if (!TryTriggerGrab(p1, raw)) g_st.runAge++;
            } else if (effA) { StartAction(effCrA ? kActCrouchLp : (HasCloseEnemyInFront(p1) ? kActLpClose : kActLpFar), g_st.facing, 0); }
            else if (effB)   { StartAction(effCrB ? kActCrouchLk : (HasCloseEnemyInFront(p1) ? kActLkClose : kActLk), g_st.facing, 0); }
            else if (effC)   { StartAction(effCrC ? kActCrouchHp : (HasCloseEnemyInFront(p1) ? kActHpClose : kActHpFar), g_st.facing, 1); }
            else if (effD)   { StartAction(effSweep ? kActLowSweep : (HasCloseEnemyInFront(p1) ? kActHkClose : kActHkFar), g_st.facing, 1); }
            else if (rawCrouch) {
                if (g_st.action != kActCrouch) { g_st.action = kActCrouch; g_st.actAge = 0; }
                else g_st.actAge++;
            } else if (!TryTriggerGrab(p1, raw)) {
                const bool moving = (raw & (kLeft | kRight | kUp | kDown)) != 0;
                g_st.action = moving ? kActWalk : kActIdle;
                if (moving) g_st.walkAge++; else g_st.idleAge++;
            }
        }
    }

    if (g_st.action == kActWalk) {
        g_aux.lastWalkX = static_cast<int16_t>(Ram16(p1 + kX));
        g_aux.lastWalkValid = 1;
    } else {
        g_aux.lastWalkValid = 0;
        g_aux.walkSpeedFrac = 0.0f;
    }

    if (IsCommittedAttack(g_st.action) && g_st.hitstop == 0) {
        int frameIdx = 0;
        g_pack.GetFrameByTick(ActionToAnim(g_st.action), g_st.actAge, &frameIdx);
        StepActiveMoveLogic(p1, frameIdx);
    }

    const int16_t groundH = GetGroundH(p1);
    SetRam16(p1 + 0x0C, static_cast<uint16_t>(static_cast<int16_t>(groundH + static_cast<int>(std::round(g_st.posH)))));
    const FighterMoveSpec *curSp = ActiveMoveSpec(g_st.action);
    const bool inSuperAct = (curSp && curSp->costMp >= kSuperCost);
    if (!inSuperAct && g_aux.superInvulnGrace > 0) g_aux.superInvulnGrace--;
    const bool superInvulnNow = inSuperAct || (g_aux.superInvulnGrace > 0);
    if (superInvulnNow) {
        if (Ram8(p1 + kInPlay) == 1) {
            SetRam8(p1 + kInPlay, 2);
            g_aux.superInvulnOwned = 1;
        }
    } else if (g_aux.superInvulnOwned) {
        if (Ram16(p1 + 0xEC) == 0 && Ram8(p1 + 0xF9) == 0 && Ram8(p1 + kInPlay) == 2) {
            SetRam8(p1 + kInPlay, 1);
        }
        g_aux.superInvulnOwned = 0;
    }
    const bool moveInvuln = superInvulnNow || IsMoveProtected(curSp, g_st.actAge) || (g_st.wakeupInvuln > 0) ||
                            (std::getenv("CPS2RECOMP_ROSTER_TEST") != nullptr && g_st.tick > 180 && Ram8(p1 + 0x51) != 0);
    SetRam8(p1 + 0x51, moveInvuln ? 1 : 0);
    if (moveInvuln) SetRam8(p1 + 0x48, 0);
    SetRam8(p1 + 0x24, g_st.facing);

    if (passNativeJToDino) {
        machine.players[playerIdx] = static_cast<uint16_t>((raw & 0x0Fu) | kPunch1);
    } else if (IsLocomotion(g_st.action) && g_st.action != kActCrouch) {
        machine.players[playerIdx] = static_cast<uint16_t>(raw & ~static_cast<uint16_t>(kPunch1 | kPunch2 | kPunch3 | kJimmyExtBits));
    } else {
        ForceDinoIdle(p1);
        SetRam16(p1 + 0x0C, static_cast<uint16_t>(static_cast<int16_t>(groundH + static_cast<int>(std::round(g_st.posH)))));
        SetRam8(p1 + 0x24, g_st.facing);
        machine.players[playerIdx] = static_cast<uint16_t>(raw & ~static_cast<uint16_t>(0x7Fu | kJimmyExtBits));
    }
    if (superInvulnNow && Ram8(p1 + kInPlay) == 1) {
        SetRam8(p1 + kInPlay, 2);
        g_aux.superInvulnOwned = 1;
    }
    SetRam8(p1 + 0x51, moveInvuln ? 1 : 0);
    if (moveInvuln) SetRam8(p1 + 0x48, 0);
    g_st.prevRaw = raw;
}

void BeforeFrame(Machine &machine) {
    if (IsJimmyFeatureOn()) {
        EnsureSelectPackLoaded();
    }
    BuildSkillIcons();
    BuildWaterRipples();

    SelectActivePlayer(0);
    uint16_t raw0 = machine.players[0];
    ApplyAutoTestInputs(raw0, machine);
    if (std::getenv("CPS2RECOMP_ROSTER_TEST") || std::getenv("CPS2RECOMP_JIMMY_TEST")) {
        machine.players[0] = raw0;
    }

    // Global runtime toggle via F8 (kKick3 rising edge on 1P): cleanly unwinds all 3 players!
    const bool newToggle = ((raw0 & kKick3) != 0) && ((g_pl[0].st.prevRaw & kKick3) == 0);
    if (FeatureOn("jimmy_dd") && newToggle) {
        for (int p = 0; p < kDdPlayers; p++) {
            SelectActivePlayer(p);
            const uint32_t pa = CurPlayerAddr();
            ReleaseGrabTarget(false);
            ReleaseCmdGrabTarget(false);
            AbortThrownEnemy(pa);
            if (g_aux.superInvulnOwned) {
                if (Ram16(pa + 0xEC) == 0 && Ram8(pa + 0xF9) == 0 && Ram8(pa + kInPlay) == 2) SetRam8(pa + kInPlay, 1);
                g_aux.superInvulnOwned = 0;
                g_aux.superInvulnGrace = 0;
            }
            g_st.action = kActIdle;
            g_st.posH = g_st.velH = g_st.velX = g_st.fracX = 0.0f;
            g_st.bufActionBtn = 0;
            g_st.bufActionTtl = 0;
            g_st.bufQuickCastTtl = 0;
            g_aux.inChainCombo = 0;
            g_aux.lastWalkValid = 0;
            g_aux.walkSpeedFrac = 0.0f;
            RbClear();
        }
        g_sharedAux.toggleOff = g_sharedAux.toggleOff ? 0 : 1;
        if (!g_sharedAux.toggleOff) {
            for (int p = 0; p < kDdPlayers; p++) {
                SelectActivePlayer(p);
                if (IsStagePlayingFor(p) || p == 0) {
                    if (LoadFighterAtomic(g_st.fighterId, &machine, true) && p == 0) {
                        PlayFighterVoice(kVoiceAnnounce, 192, 1, 0.90f);
                    }
                }
            }
        } else {
            g_pendingSprites.clear();
            machine.video.customSprites.clear();
            for (int p = 0; p < kDdPlayers; p++) {
                SelectActivePlayer(p);
                g_aux.pendingRenderValid = 0;
                g_aux.continueChooseActive = 0;
                g_aux.tallyPortraitActive = 0;
                RestoreOriginalP1Portrait();
            }
        }
        SelectActivePlayer(0);
    }

    if (IsSelectScreenActive()) {
        StepSelectScreenAll(machine);
        return;
    }
    if (g_sharedAux.selActive) {
        g_sharedAux.selActive = 0;
        g_sharedAux.selAllConfirmTick = 0;
        g_pendingSprites.clear();
        machine.video.customSprites.clear();
        for (int p = 0; p < kDdPlayers; p++) {
            g_pl[p].st.selActive = 0;
            g_pl[p].aux.pendingRenderValid = 0;
        }
    }

    bool anyVisualPending = false;
    for (int p = 0; p < kDdPlayers; p++) {
        if ((IsJimmyRenderedFor(p) && g_pl[p].aux.pendingRenderValid) ||
            g_pl[p].aux.continueChooseActive || g_pl[p].aux.tallyPortraitActive) {
            anyVisualPending = true;
            break;
        }
    }
    if (anyVisualPending && !g_pendingSprites.empty()) {
        machine.video.customSprites = g_pendingSprites;
    } else {
        machine.video.customSprites.clear();
        g_pendingSprites.clear();
    }

    for (int p = 0; p < kDdPlayers; p++) {
        BeforeFramePlayer(machine, p);
    }

    bool anyChoosingNow = false;
    for (int p = 0; p < kDdPlayers; p++) {
        if (g_pl[p].aux.continueChooseActive) { anyChoosingNow = true; break; }
    }
    if (anyChoosingNow) {
        RebuildAllStagePendingSprites(false);
        machine.video.customSprites = g_pendingSprites;
    }
    SelectActivePlayer(0);
}

// Pure read-only unified sprite/HUD builder across all 3 players, reconstructed identically in Frame() AND right after State() restore (F06).
void RebuildAllStagePendingSprites(bool updateHud) {
    g_pendingSprites.clear();
    if (!IsJimmyFeatureOn()) {
        if (updateHud && g_hudOwned && !FeatureOn("hello_hook")) {
            SetHud({});
            SetBoxes({});
            g_hudOwned = false;
        }
        return;
    }

    const int16_t camX = static_cast<int16_t>(Ram16(kVars + 0x744));
    const int16_t camY = static_cast<int16_t>(Ram16(kVars + 0x748));

    struct PendingItem { int16_t z; Video::CustomSprite sp; };
    std::vector<PendingItem> items;

    int renderedCount = 0;
    uint8_t renderedMask = 0;

    for (int p = 0; p < kDdPlayers; p++) {
        if (!IsJimmyRenderedFor(p) || !g_pl[p].aux.pendingRenderValid) continue;
        SelectActivePlayer(p);
        renderedCount++;
        renderedMask |= static_cast<uint8_t>(1u << p);

        const uint32_t p1 = CurPlayerAddr();
        const int16_t p1X = static_cast<int16_t>(Ram16(p1 + kX));
        const int16_t p1H = static_cast<int16_t>(Ram16(p1 + 0x0C));
        const int16_t p1Z = static_cast<int16_t>(Ram16(p1 + kY));

        if (const PackFrame *fr = g_pack.GetFrameByTick(g_aux.lastAnimId, g_aux.lastAnimTick)) {
            if (const uint32_t *px = g_pack.PixelsFor(*fr)) {
                const bool flipX = (g_st.facing == 0);
                const int footX = p1X - camX;
                const int footY = 239 - (p1Z + p1H - camY);
                const int ax = flipX ? (fr->width - fr->anchorX) : fr->anchorX;
                const int split = g_aux.capturedP1Seen ? g_aux.capturedP1Split : FindSplitForZ(p1Z);
                const bool inWater = (Ram8(p1 + 0x53) != 0) && (p1H < 24);
                const int waterClipY = inWater ? (239 - (p1Z + 22 - camY)) : 256;
                const bool invulnBlink = (g_st.wakeupInvuln > 0 || Ram16(p1 + 0xEC) > 2 || Ram8(p1 + 0xF9) > 0) && !IsCommittedAttack(g_st.action);
                const uint8_t bodyAlpha = (invulnBlink && ((g_st.tick & 2) != 0)) ? 115 : 255;

                // Shuko Kirin (projStyle == 9): sink smoothly underground on f6..f8, vanish underground f9..f11, burst up f12..f13!
                int burrowSinkPx = 0;
                bool burrowHidden = false;
                int spriteClipY = waterClipY;
                if (const FighterMoveSpec *ksp = ActiveMoveSpec(g_st.action); ksp && ksp->projStyle == 9) {
                    int kf = 0;
                    g_pack.GetFrameByTick(g_aux.lastAnimId, g_aux.lastAnimTick, &kf);
                    if (kf >= 6 && kf <= 8) {
                        burrowSinkPx = (kf - 5) * 30;
                        spriteClipY = std::min(spriteClipY, footY);
                    } else if (kf >= 9 && kf <= 11) {
                        burrowHidden = true;
                    } else if (kf >= 12 && kf <= 13) {
                        burrowSinkPx = (14 - kf) * 32;
                        spriteClipY = std::min(spriteClipY, footY);
                    }
                }

                if (!burrowHidden) {
                    items.push_back({p1Z, {px, fr->width, fr->height, footX - ax, footY - fr->anchorY + burrowSinkPx, split, flipX, false, spriteClipY, bodyAlpha}});
                }
                if (inWater && waterClipY >= 0 && waterClipY < 224) {
                    items.push_back({static_cast<int16_t>(p1Z - 1),
                                     {g_waterRipples[(g_st.tick / 6) & 3], kRippleW, kRippleH, footX - kRippleW / 2, waterClipY - 4, split, false, false, 256, 255}});
                }
            }
        }

        for (int i = 0; i < kMaxWaves; i++) {
            const WaveProj &w = g_st.waves[i];
            if (!w.active || w.delayTicks > 0) continue;
            if (w.fanKanji != 0 && static_cast<size_t>(w.animSlot) < g_pack.anims.size()) {
                const PackAnim &anim = g_pack.anims[static_cast<size_t>(w.animSlot)];
                const uint32_t totalK = std::min<uint32_t>(9u, anim.frameCount);
                const uint32_t shown = std::min<uint32_t>(totalK, static_cast<uint32_t>(1 + w.age / 4));
                const int16_t wz = static_cast<int16_t>(std::round(w.z)) - 3;
                const int split = FindSplitForZ(wz);
                for (uint32_t k = 0; k < shown; k++) {
                    if (anim.firstFrame + k >= g_pack.frames.size()) break;
                    const PackFrame &fr = g_pack.frames[anim.firstFrame + k];
                    const uint32_t *px = g_pack.PixelsFor(fr);
                    if (!px) continue;
                    const int ageK = std::max(0, w.age - static_cast<int>(k) * 4);
                    const float pop = std::min(1.0f, static_cast<float>(ageK + 1) / 4.0f);
                    const float deg = 168.0f - (totalK > 1 ? (static_cast<float>(k) * 156.0f / static_cast<float>(totalK - 1)) : 78.0f);
                    const float rad = deg * 0.0174532925f;
                    const float rx = 20.0f + 56.0f * pop;
                    const float ry = 18.0f + 44.0f * pop;
                    const int kx = static_cast<int>(std::round(w.x + std::cos(rad) * rx)) - camX;
                    const int kh = static_cast<int>(std::round(w.h + std::sin(rad) * ry));
                    const int ky = 239 - (static_cast<int>(std::round(w.z)) + kh - camY);
                    items.push_back({wz, {px, fr.width, fr.height, kx - fr.anchorX, ky - fr.anchorY, split, false, false}});
                }
                continue;
            }
            if (const PackFrame *fr = g_pack.GetFrameByTick(w.animSlot, w.age)) {
                if (const uint32_t *px = g_pack.PixelsFor(*fr)) {
                    const bool flipX = (w.facing == 0);
                    const int sx = static_cast<int>(std::round(w.x)) - camX;
                    const int sy = 239 - (static_cast<int>(std::round(w.z + w.h)) - camY);
                    const int ax = flipX ? (fr->width - fr->anchorX) : fr->anchorX;
                    const int16_t wz = static_cast<int16_t>(std::round(w.z));
                    items.push_back({wz, {px, fr->width, fr->height, sx - ax, sy - fr->anchorY, FindSplitForZ(wz), flipX, false}});
                }
            }
        }
        for (int i = 0; i < kMaxHitFx; i++) {
            const HitFx &fx = g_st.hitFx[i];
            if (!fx.active) continue;
            if (const PackFrame *fr = g_pack.GetFrameByTick(fx.animSlot, fx.age)) {
                if (const uint32_t *px = g_pack.PixelsFor(*fr)) {
                    const bool flipX = (fx.facing == 0);
                    const int sx = static_cast<int>(std::round(fx.x)) - camX;
                    const int sy = 239 - (static_cast<int>(std::round(fx.z + fx.h)) - camY);
                    const int ax = flipX ? (fr->width - fr->anchorX) : fr->anchorX;
                    const int16_t fz = static_cast<int16_t>(std::round(fx.z));
                    items.push_back({fz, {px, fr->width, fr->height, sx - ax, sy - fr->anchorY, FindSplitForZ(fz), flipX, false}});
                }
            }
        }
    }

    std::sort(items.begin(), items.end(), [](const PendingItem &a, const PendingItem &b) { return a.z > b.z; });
    for (const auto &it : items) g_pendingSprites.push_back(it.sp);

    // Top HUD Portraits (24x24), Mid-Stage Join/Continue Switch Icons (32x32), and Stage Clear Tally Portraits (72x72)
    for (int p = 0; p < kDdPlayers; p++) {
        SelectActivePlayer(p);
        if (g_aux.continueChooseActive) {
            AppendContinueChooseSpriteFor(p);
        } else if (IsJimmyRenderedFor(p) && g_aux.pendingRenderValid) {
            const FighterDef &f = CurFighter();
            const bool d = g_st.dragonForm != 0 && f.hasDragonForm;
            if (const PackFrame *pfr = g_pack.GetFrameByTick(d ? kAnimPortraitAlt : kAnimPortraitBase, 0)) {
                if (const uint32_t *ppx = g_pack.PixelsFor(*pfr)) {
                    g_pendingSprites.push_back({ppx, pfr->width, pfr->height, PlayerHudCol(p) * 8, 0, 0, false, true});
                }
            }
        }
        if (g_aux.tallyPortraitActive) {
            EnsureTallyPortraitBuilt(p, g_st.fighterId);
            g_pendingSprites.push_back({g_tallyPortraits[p], 72, 72, g_aux.tallyPortraitX, g_aux.tallyPortraitY, 0, false, true});
        }
    }

    // Bottom Quick-Cast Skill Bar + 3-Bar Stacked Energy Gauge (0..300) for all active players!
    if (!FeatureOn("hello_hook")) {
        if (renderedCount == 0) {
            if (updateHud && g_hudOwned) {
                SetHud({});
                SetBoxes({});
                g_hudOwned = false;
            }
            SelectActivePlayer(0);
            return;
        }

        const bool soloP1 = (renderedCount == 1 && renderedMask == 1u);
        std::vector<HudLine> hudLines;
        std::vector<HudBox> boxes;

        for (int p = 0; p < kDdPlayers; p++) {
            if ((renderedMask & (1u << p)) == 0u) continue;
            SelectActivePlayer(p);
            const uint32_t p1 = CurPlayerAddr();
            const FighterDef &f = CurFighter();
            const bool d = g_st.dragonForm != 0 && f.hasDragonForm;
            const FighterMoveSpec *qList = d ? f.dragonSpecials : f.baseSpecials;
            const int qCnt = std::max(1, static_cast<int>(d ? f.dragonSpecialCount : f.baseSpecialCount));
            const int qIdx = static_cast<int>(g_st.quickSkillIdx) % qCnt;
            const FighterMoveSpec &q = qList[qIdx];
            const bool skillCanCast = (g_st.chargeMp >= q.costMp);
            const int iconId = std::clamp<int>(q.iconId, 0, kSkillIconCount - 1);
            const uint32_t *iconPx = skillCanCast ? g_skillIconsReady[iconId] : g_skillIconsDim[iconId];

            const int mp = g_st.chargeMp, stocks = mp / kChargePerBar;
            const uint16_t heldWep = Ram16(p1 + 0xB6);
            const uint32_t wepEnt = (heldWep != 0 && Ram16(p1 + 0xB4) != 0) ? (0xFF0000u | Ram16(p1 + 0xB4)) : 0;
            const int yShift = (heldWep != 0) ? -18 : 0;
            const float yShiftNorm = static_cast<float>(yShift) / 224.0f;

            const int panelX = soloP1 ? 0 : (PlayerHudCol(p) * 8);
            const int iconX = soloP1 ? 6 : (panelX + 4);
            const int barX = soloP1 ? 6 : (panelX + 4);
            const int barW = soloP1 ? 100 : 96;
            const int barY = 217 + yShift;
            g_pendingSprites.push_back({iconPx, 16, 16, iconX, 197 + yShift, 0, false, true});

            if (updateHud) {
                const char *tag = (d && f.dragonTag[0]) ? f.dragonTag : f.hudTag;
                char statusLine[64];
                char quickLine[64];
                if (soloP1) {
                    if (g_st.quickCastWarnTtl > 0) snprintf(statusLine, sizeof(statusLine), "%s %d/300 NEED 50 MP!", tag, mp);
                    else if (g_st.pickupChargePopupTtl > 0) snprintf(statusLine, sizeof(statusLine), "%s +%d CHG! [%d/300]", tag, g_st.pickupChargePopupVal, mp);
                    else if (g_st.lastCmdTtl > 0 && g_st.lastBanner[0]) snprintf(statusLine, sizeof(statusLine), "%s %d %s", tag, mp, g_st.lastBanner);
                    else if (heldWep != 0) {
                        const uint16_t subA2 = wepEnt ? Ram16(wepEnt + 0xA2) : 0;
                        if (IsFirearmWeapon(heldWep)) snprintf(statusLine, sizeof(statusLine), "%s %d/300 %s[%u] J:FIRE", tag, mp, WeaponShortName(heldWep, subA2), wepEnt ? Ram16(wepEnt + 0x6C) : 0);
                        else snprintf(statusLine, sizeof(statusLine), "%s %d/300 %s J:USE", tag, mp, WeaponShortName(heldWep, subA2));
                    } else if (d) {
                        snprintf(statusLine, sizeof(statusLine), "%s %ds LV%d %d/300", tag, (g_st.dragonTimer + 59) / 60, stocks, mp);
                    } else {
                        snprintf(statusLine, sizeof(statusLine), "%s LV%d %d/300%s", tag, stocks, mp, mp >= kMaxCharge ? " MAX" : "");
                    }
                    if (q.costMp > 0) snprintf(quickLine, sizeof(quickLine), "G:%d/%d %s*%u H:CAST", qIdx + 1, qCnt, q.shortName, q.costMp);
                    else snprintf(quickLine, sizeof(quickLine), "G:%d/%d %s H:CAST", qIdx + 1, qCnt, q.shortName);
                } else {
                    if (g_st.quickCastWarnTtl > 0) snprintf(statusLine, sizeof(statusLine), "%dP NEED 50 MP!", p + 1);
                    else if (g_st.pickupChargePopupTtl > 0) snprintf(statusLine, sizeof(statusLine), "%dP +%d CHG!", p + 1, g_st.pickupChargePopupVal);
                    else if (heldWep != 0) {
                        const uint16_t subA2 = wepEnt ? Ram16(wepEnt + 0xA2) : 0;
                        if (IsFirearmWeapon(heldWep)) snprintf(statusLine, sizeof(statusLine), "%dP %s[%u]", p + 1, WeaponShortName(heldWep, subA2), wepEnt ? Ram16(wepEnt + 0x6C) : 0);
                        else snprintf(statusLine, sizeof(statusLine), "%dP %s", p + 1, WeaponShortName(heldWep, subA2));
                    } else if (d) {
                        snprintf(statusLine, sizeof(statusLine), "%dP %s %ds", p + 1, tag, (g_st.dragonTimer + 59) / 60);
                    } else {
                        snprintf(statusLine, sizeof(statusLine), "%dP %s %d", p + 1, tag, mp);
                    }
                    if (q.costMp > 0) snprintf(quickLine, sizeof(quickLine), "%d/%d %s*%u", qIdx + 1, qCnt, q.shortName, q.costMp);
                    else snprintf(quickLine, sizeof(quickLine), "%d/%d %s", qIdx + 1, qCnt, q.shortName);
                }

                const uint8_t cr = mp > 200 ? 255 : (mp > 100 || d ? 255 : 85);
                const uint8_t cg = mp > 200 ? 105 : (mp > 100 || d ? 225 : 230);
                const uint8_t cb = mp > 200 ? 55  : (mp > 100 || d ? 60  : 255);
                const uint8_t qr = !skillCanCast ? 230 : (q.costMp > 0 ? 255 : (d ? 255 : 130));
                const uint8_t qg = !skillCanCast ? 115 : (q.costMp > 0 ? 230 : (d ? 190 : 240));
                const uint8_t qb = !skillCanCast ? 115 : (q.costMp > 0 ? 90  : (d ? 85  : 255));

                const float statusX = soloP1 ? 0.0156f : (static_cast<float>(panelX + 4) / 384.0f);
                const float quickX = soloP1 ? 0.0650f : (static_cast<float>(panelX + 22) / 384.0f);
                hudLines.push_back({statusX, 0.804f + yShiftNorm, -1, statusLine,
                                    g_st.quickCastWarnTtl > 0 ? uint8_t(255) : cr,
                                    g_st.quickCastWarnTtl > 0 ? uint8_t(110) : cg,
                                    g_st.quickCastWarnTtl > 0 ? uint8_t(110) : cb});
                hudLines.push_back({quickX, 0.884f + yShiftNorm, -1, quickLine, qr, qg, qb});

                boxes.push_back({barX, barY, barW, 4, 44, 52, 72, 195, false, kHudDrawn, false, 0});
                auto fillW = [&](int segMp) -> int { return std::clamp((segMp * barW + 50) / 100, 0, barW); };
                if (mp > 200) {
                    boxes.push_back({barX, barY, barW, 4, 255, 220, 55, 235, false, kHudDrawn, false, 0});
                    boxes.push_back({barX, barY, fillW(mp - 200), 4, 255, 88, 42, 245, false, kHudDrawn, false, 0});
                } else if (mp > 100) {
                    boxes.push_back({barX, barY, barW, 4, 75, 225, 255, 235, false, kHudDrawn, false, 0});
                    boxes.push_back({barX, barY, fillW(mp - 100), 4, 255, 220, 55, 245, false, kHudDrawn, false, 0});
                } else if (mp > 0) {
                    boxes.push_back({barX, barY, fillW(mp), 4, 75, 225, 255, 240, false, kHudDrawn, false, 0});
                }
                const int pip0 = barX + barW + 3;
                boxes.push_back({pip0,      barY, 4, 4, mp >= 100 ? uint8_t(80) : uint8_t(52), mp >= 100 ? uint8_t(230) : uint8_t(60), mp >= 100 ? uint8_t(255) : uint8_t(80), mp >= 100 ? uint8_t(245) : uint8_t(170), false, kHudDrawn, false, 0});
                boxes.push_back({pip0 + 6,  barY, 4, 4, mp >= 200 ? uint8_t(255) : uint8_t(52), mp >= 200 ? uint8_t(225) : uint8_t(60), mp >= 200 ? uint8_t(60) : uint8_t(80), mp >= 200 ? uint8_t(245) : uint8_t(170), false, kHudDrawn, false, 0});
                boxes.push_back({pip0 + 12, barY, 4, 4, mp >= 300 ? uint8_t(255) : uint8_t(52), mp >= 300 ? uint8_t(95) : uint8_t(60), mp >= 300 ? uint8_t(45) : uint8_t(80), mp >= 300 ? uint8_t(245) : uint8_t(170), false, kHudDrawn, false, 0});
            }
        }
        if (updateHud) {
            g_hudOwned = true;
            SetHud(std::move(hudLines));
            SetBoxes(std::move(boxes));
        }
    }
    SelectActivePlayer(0);
}

void FramePlayer(Machine &machine, int playerIdx) {
    SelectActivePlayer(playerIdx);
    const uint32_t p1 = CurPlayerAddr();
    const int16_t p1X = static_cast<int16_t>(Ram16(p1 + kX));

    if (IsContinueChooseActive()) {
        g_aux.pendingRenderValid = 0;
        g_aux.tallyPortraitActive = 0;
        RenderContinueChooseOverlay();
        return;
    }
    if (g_aux.continueChooseActive) {
        CommitContinueChooseIfConfirmed(&machine);
    }
    if (!IsJimmyRendered() || (!g_st.stageEntered && !g_aux.capturedP1Seen)) {
        g_aux.pendingRenderValid = 0;
        UpdateStageClearTallyPortrait();
        return;
    }
    g_st.stageEntered = 1;
    ClearOriginalP1Portrait();
    UpdateTopLeftHudName();
    UpdateStageClearTallyPortrait();

    if (playerIdx == 0 && g_slotTrack.active && std::getenv("CPS2RECOMP_ROSTER_TEST") != nullptr) {
        if (!g_slotTrack.entered && g_st.action == g_slotTrack.expectedAct) {
            g_slotTrack.entered = 1;
            g_slotTrack.animTicks = g_pack.AnimTotalTicks(ActionToAnim(g_st.action));
            fprintf(stderr, "[roster_test] SLOT_ENTER id=%s kind=%s slot=%d name=%s act=%u mp=%d->%d animTicks=%d frame=%llu\n",
                    g_slotTrack.fighterId, g_slotTrack.kind, g_slotTrack.slot, g_slotTrack.name,
                    g_st.action, g_slotTrack.mpBefore, g_slotTrack.mpAfter, g_slotTrack.animTicks,
                    static_cast<unsigned long long>(machine.frame));
        }
        if (g_slotTrack.entered) {
            if (g_st.action == g_slotTrack.expectedAct) {
                g_slotTrack.maxAge = std::max(g_slotTrack.maxAge, g_st.actAge + 1);
            } else {
                const int dx = static_cast<int16_t>(Ram16(p1 + kX)) - g_slotTrack.startX;
                fprintf(stderr, "[roster_test] SLOT_EXIT id=%s kind=%s slot=%d name=%s act=%u endAct=%u age=%d animTicks=%d mpCost=%d hits=%d waves=%d cmdGrabs=%d drg=%u dx=%d frame=%llu\n",
                        g_slotTrack.fighterId, g_slotTrack.kind, g_slotTrack.slot, g_slotTrack.name,
                        g_slotTrack.expectedAct, g_st.action, g_slotTrack.maxAge, g_slotTrack.animTicks,
                        g_slotTrack.mpBefore - g_slotTrack.mpAfter,
                        g_st.totalHitsLanded - g_slotTrack.hitsBefore,
                        g_st.totalWavesSpawned - g_slotTrack.wavesBefore,
                        g_st.totalCmdGrabs - g_slotTrack.cmdGrabsBefore,
                        g_st.dragonForm, dx, static_cast<unsigned long long>(machine.frame));
                g_slotTrack.active = false;
            }
        }
    }

    if (!IsP1HurtOrLocked()) {
        if (!IsNativeDinoAction(g_st.action)) {
            SetRam8(p1 + 0x24, g_st.facing);
            const FighterMoveSpec *fsp = ActiveMoveSpec(g_st.action);
            const bool fSuperInv = (fsp && fsp->costMp >= kSuperCost) || (g_aux.superInvulnGrace > 0);
            if (!IsLocomotion(g_st.action)) {
                SetRam16(p1 + 0x0C, static_cast<uint16_t>(static_cast<int16_t>(GetGroundH(p1) + static_cast<int>(std::round(g_st.posH)))));
                const bool inv = fSuperInv || IsMoveProtected(fsp, g_st.actAge) || (g_st.wakeupInvuln > 0) || (g_st.action == kActGrabThrow);
                if (!inv && !std::getenv("CPS2RECOMP_ROSTER_TEST")) SetRam8(p1 + 0x51, 0);
            } else if (fSuperInv || g_st.wakeupInvuln > 0) {
                SetRam8(p1 + 0x51, 1);
                SetRam8(p1 + 0x48, 0);
            }
            if (fSuperInv && Ram8(p1 + kInPlay) == 1) {
                SetRam8(p1 + kInPlay, 2);
                g_aux.superInvulnOwned = 1;
            }
        } else {
            g_st.facing = Ram8(p1 + 0x24);
        }
        if (g_st.grabTarget != 0) SyncGrabbedEnemy(p1);
        if (g_st.cmdGrabTarget != 0) {
            const FighterMoveSpec *csp = ActiveMoveSpec(g_st.action);
            if (csp && csp->tmpl == kTmplCommandGrab) {
                int fi = 0;
                g_pack.GetFrameByTick(csp->animSlot, g_st.actAge, &fi);
                SyncCmdGrabbedEnemy(p1, fi, g_pack.AnimFrameCount(csp->animSlot));
            }
        }
    }

    const int16_t p1H = static_cast<int16_t>(Ram16(p1 + 0x0C));
    const int16_t p1Z = static_cast<int16_t>(Ram16(p1 + kY));
    const FighterDef &f = CurFighter();
    const bool d = g_st.dragonForm != 0 && f.hasDragonForm;

    int animId = ActionToAnim(g_st.action);
    int animTick = g_st.actAge;
    if (g_st.action == kActIdle) animTick = g_st.idleAge;
    else if (g_st.action == kActWalk) animTick = g_st.walkAge;
    else if (g_st.action == kActRun) animTick = g_st.runAge;
    else if (g_st.action == kActDinoPickup) { animId = d ? kAnimDJump : kAnimJump; animTick = 0; }
    else if (g_st.action == kActDinoWeapon) {
        const uint32_t sub = Ram32(p1 + 0x04) & 0x00FFFFFFu;
        if (sub == 0x00001Eu) { animId = d ? kAnimDWalk : kAnimWalk; animTick = g_st.walkAge; }
        else if (sub == 0x00001Cu || IsFirearmWeapon(Ram16(p1 + 0xB6))) { animId = d ? kAnimDIdle : kAnimIdle; animTick = (g_st.actAge & 4) ? 0 : 8; }
        else { animId = d ? kAnimDHp : kAnimHpFar; animTick = g_st.actAge; }
    }

    if (IsP1HurtOrLocked()) {
        const uint16_t hp = Ram16(p1 + 0x6C);
        const uint8_t s1 = Ram8(p1 + 0x05), s2 = Ram8(p1 + 0x06);
        const uint32_t sub24 = Ram32(p1 + 0x04) & 0x00FFFFFFu;
        const int16_t relH = static_cast<int16_t>(p1H - GetGroundH(p1));
        const int dx = g_st.prevCutValid ? (p1X - g_st.prevCutX) : 0;
        const int dz = g_st.prevCutValid ? (p1Z - g_st.prevCutZ) : 0;
        g_st.facing = Ram8(p1 + 0x24);

        if (hp == 0) { animId = d ? kAnimDDeath : kAnimDeath; animTick = 0; }
        else if (IsP1TrueHurtOrDead(p1)) {
            const bool knockedDown = (s1 == 6 || relH > 4 || (s1 == 2 && (s2 == 0x1C || s2 == 0x1A || s2 == 0x18 || s2 == 0x06)));
            animId = knockedDown ? (d ? kAnimDFall : kAnimFall) : (d ? kAnimDPain : kAnimPain);
            animTick = g_st.hurtAge;
        } else if (sub24 == 0x00000Eu && g_st.introComboTick > 0) {
            if (g_st.introComboTick <= 8) {
                animId = d ? kAnimDHp : kAnimHpClose;
                animTick = g_st.introComboTick - 1;
            } else {
                const int finSlot = std::clamp(kIntroFinisherSlot[f.idIndex], 0, std::max(0, static_cast<int>(f.baseSpecialCount) - 1));
                animId = kAnimSpec0 + finSlot;
                animTick = g_st.introComboTick - 9;
            }
        } else if (IsP1VictoryState(p1)) {
            animId = d ? kAnimDWin : kAnimWin; animTick = g_st.winTick;
        } else if (relH > 4 || sub24 == 0x00041Cu || sub24 == 0x000432u) {
            animId = d ? kAnimDJump : kAnimJump; animTick = 8 + (g_st.cutsceneTick % 20);
        } else {
            const bool runningNow = (s2 == 2) || (std::abs(dx) >= 3);
            const bool movingNow = runningNow || (sub24 == 0x000002u) || (sub24 == 0x00002Au) || dx != 0 || dz != 0;
            if (runningNow) g_st.cutRunHold = 4; else if (g_st.cutRunHold > 0) g_st.cutRunHold--;
            if (movingNow) g_st.cutMoveHold = 4; else if (g_st.cutMoveHold > 0) g_st.cutMoveHold--;
            if (g_st.cutRunHold > 0)      { g_st.runAge++;  animId = d ? kAnimDRun  : kAnimRun;  animTick = g_st.runAge; }
            else if (g_st.cutMoveHold > 0){ g_st.walkAge++; animId = d ? kAnimDWalk : kAnimWalk; animTick = g_st.walkAge; }
            else                          { g_st.idleAge++; animId = d ? kAnimDIdle : kAnimIdle; animTick = g_st.idleAge; }
        }
    }

    g_aux.lastAnimId = animId;
    g_aux.lastAnimTick = animTick;
    g_aux.pendingRenderValid = 1;
}

void Frame(Machine &machine) {
    ScrubDinoAllVoices();
    MixVoicesIntoAudio(machine.audio);

    if (IsSelectScreenActive()) {
        for (int p = 0; p < kDdPlayers; p++) {
            g_pl[p].aux.pendingRenderValid = 0;
            g_pl[p].aux.tallyPortraitActive = 0;
        }
        if (g_hudOwned && !FeatureOn("hello_hook")) { SetHud({}); SetBoxes({}); g_hudOwned = false; }
        return;
    }

    for (int p = 0; p < kDdPlayers; p++) {
        FramePlayer(machine, p);
    }
    RebuildAllStagePendingSprites(true);
    SelectActivePlayer(0);
}

void State(Archive &ar) {
    // "JIME" (v6: full 3-player deterministic state + shared aux + 6 voice channels + sprite reconstruction; F06/F14)
    constexpr uint32_t kMark = 0x454D494Au;
    if (ar.Saving()) {
        uint32_t m = kMark;
        ar.Bytes(&m, sizeof(m));
        ar.Bytes(g_pl.data(), sizeof(PlayerSlot) * g_pl.size());
        ar.Bytes(&g_sharedAux, sizeof(g_sharedAux));
        ar.Bytes(g_vch, sizeof(g_vch));
        ar.Bytes(&g_uiTone, sizeof(g_uiTone));
        ar.Bytes(&g_voicesPlayedCount, sizeof(g_voicesPlayedCount));
    } else if (ar.NextMark(kMark)) {
        uint32_t m = 0;
        ar.Bytes(&m, sizeof(m));
        ar.Bytes(g_pl.data(), sizeof(PlayerSlot) * g_pl.size());
        ar.Bytes(&g_sharedAux, sizeof(g_sharedAux));
        VoiceChannel restoredVch[kDdPlayers * 2]{};
        ar.Bytes(restoredVch, sizeof(restoredVch));
        ar.Bytes(&g_uiTone, sizeof(g_uiTone));
        ar.Bytes(&g_voicesPlayedCount, sizeof(g_voicesPlayedCount));

        g_pendingSprites.clear();
        SelectActivePlayer(0);
        if (IsJimmyFeatureOn()) {
            EnsureSelectPackLoaded();
            for (int p = 0; p < kDdPlayers; p++) {
                const uint8_t fid = g_pl[p].st.fighterId;
                const bool needPack = (p == 0) || g_pl[p].st.wasInStage || g_pl[p].aux.pendingRenderValid ||
                                      g_pl[p].aux.continueChooseActive || g_pl[p].st.selActive || g_sharedAux.selActive;
                if (needPack && fid < kRosterCount && kRoster[fid].unlocked) {
                    LoadFighterIntoCache(fid, true);
                }
                if ((g_sharedAux.selActive || g_pl[p].aux.continueChooseActive) &&
                    g_pl[p].st.selCursor < kRosterCount && kRoster[g_pl[p].st.selCursor].unlocked) {
                    LoadPreviewPack(g_pl[p].st.selCursor);
                }
            }
            if (g_sharedAux.selActive && g_selectPack.loaded) {
                RenderSelectScreen();
                g_pendingSprites.push_back({g_selectCanvas, 384, 224, 0, 0, 0, false, true, 256, 255});
            } else {
                RebuildAllStagePendingSprites(!RunningAhead());
            }
            for (int i = 0; i < kDdPlayers * 2; i++) {
                const int vfid = restoredVch[i].fighterId;
                if (vfid >= 0 && vfid < kRosterCount && g_voiceCache[vfid].loaded &&
                    restoredVch[i].clipId >= 0 && g_voiceCache[vfid].Get(restoredVch[i].clipId) != nullptr) {
                    g_vch[i] = restoredVch[i];
                } else {
                    g_vch[i].clipId = -1;
                    g_vch[i].fighterId = -1;
                }
            }
        } else {
            for (int i = 0; i < kDdPlayers * 2; i++) { g_vch[i].clipId = -1; g_vch[i].fighterId = -1; }
            if (!RunningAhead() && g_hudOwned && !FeatureOn("hello_hook")) {
                SetHud({});
                SetBoxes({});
                g_hudOwned = false;
            }
        }
    }
    // Note (F14): if an older JIMA/JIMB/JIMC/JIMD savestate is loaded, leave its bytes unread so Port::LoadState()
    // sees !ar.AtEnd(), rolls back to the previous live state, and returns a non-zero exit code in headless mode.
}

} // namespace cps2recomp::dino::jimmy
