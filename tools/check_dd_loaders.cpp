// SPDX-License-Identifier: GPL-3.0-only
// Standalone unit test for Double Dragon DDF2 / JVX1 / DDS1 pack loaders (F02).
// Verifies all 25 real on-disk packs + 16 synthetic malformed/OOB/overflow/truncated cases.
#include "../games/dino/src/dd_pack_loader.h"
#include "../games/dino/src/dd_roster_generated.h"

#include <cassert>
#include <cstdio>
#include <cstring>
#include <sstream>
#include <string>
#include <vector>

using namespace cps2recomp::dino::dd;

namespace {

int g_pass = 0;
int g_fail = 0;

void Expect(bool cond, const char *label, const std::string &detail = {}) {
    if (cond) {
        g_pass++;
    } else {
        g_fail++;
        fprintf(stderr, "[FAIL] %s%s%s\n", label, detail.empty() ? "" : ": ", detail.c_str());
    }
}

std::string MakeValidDdf2(bool withDragon) {
    std::vector<PackAnim> anims(kAnimSlotCount);
    std::vector<PackFrame> frames;
    std::vector<uint32_t> pixels;
    for (int i = 0; i < kAnimSlotCount; i++) {
        anims[i].animId = static_cast<uint32_t>(i);
        const bool empty = (!withDragon && ((i >= 36 && i <= 60) || i == 64 || (i >= 69 && i <= 73))) || (i == 35) || (i >= 74);
        if (empty) {
            anims[i].firstFrame = static_cast<uint32_t>(frames.size());
            anims[i].frameCount = 0;
        } else {
            anims[i].firstFrame = static_cast<uint32_t>(frames.size());
            anims[i].frameCount = 1;
            PackFrame fr{};
            fr.width = 4;
            fr.height = 4;
            fr.anchorX = 2;
            fr.anchorY = 4;
            fr.durationTicks = 4;
            fr.pixelOffset = static_cast<uint32_t>(pixels.size() * sizeof(uint32_t));
            frames.push_back(fr);
            for (int p = 0; p < 16; p++) pixels.push_back(0xFF112233u);
        }
    }
    struct Hdr { char magic[4]; uint32_t ver, na, nf, pb; } h = {
        {'D', 'D', 'F', '2'}, 2u, static_cast<uint32_t>(anims.size()),
        static_cast<uint32_t>(frames.size()), static_cast<uint32_t>(pixels.size() * sizeof(uint32_t))
    };
    std::string buf;
    buf.append(reinterpret_cast<const char *>(&h), sizeof(h));
    buf.append(reinterpret_cast<const char *>(anims.data()), anims.size() * sizeof(PackAnim));
    buf.append(reinterpret_cast<const char *>(frames.data()), frames.size() * sizeof(PackFrame));
    buf.append(reinterpret_cast<const char *>(pixels.data()), pixels.size() * sizeof(uint32_t));
    return buf;
}

std::string MakeValidJvx1() {
    std::vector<VoiceEntry> entries(kVoiceSlotCount);
    std::vector<int16_t> samples(kVoiceSlotCount * 16, 1234);
    for (int i = 0; i < kVoiceSlotCount; i++) {
        entries[i] = {static_cast<uint32_t>(i), static_cast<uint32_t>(i * 16), 16u, 18518u};
    }
    struct Hdr { char magic[4]; uint32_t ver, cnt, rate, pcmBytes; } h = {
        {'J', 'V', 'X', '1'}, 1u, static_cast<uint32_t>(entries.size()), 18518u,
        static_cast<uint32_t>(samples.size() * sizeof(int16_t))
    };
    std::string buf;
    buf.append(reinterpret_cast<const char *>(&h), sizeof(h));
    buf.append(reinterpret_cast<const char *>(entries.data()), entries.size() * sizeof(VoiceEntry));
    buf.append(reinterpret_cast<const char *>(samples.data()), samples.size() * sizeof(int16_t));
    return buf;
}

std::string MakeValidDds1() {
    const uint32_t imgCount = 3u + 12u * 7u;
    std::vector<SelectImg> imgs(imgCount);
    std::vector<uint32_t> pixels;
    for (uint32_t i = 0; i < imgCount; i++) {
        imgs[i] = {2, 2, 1, 2, static_cast<uint32_t>(pixels.size() * sizeof(uint32_t))};
        for (int p = 0; p < 4; p++) pixels.push_back(0xFF445566u);
    }
    struct Hdr { char magic[4]; uint32_t ver, ic, rc, pb; } h = {
        {'D', 'D', 'S', '1'}, 1u, imgCount, 12u, static_cast<uint32_t>(pixels.size() * sizeof(uint32_t))
    };
    std::string buf;
    buf.append(reinterpret_cast<const char *>(&h), sizeof(h));
    buf.append(reinterpret_cast<const char *>(imgs.data()), imgs.size() * sizeof(SelectImg));
    buf.append(reinterpret_cast<const char *>(pixels.data()), pixels.size() * sizeof(uint32_t));
    return buf;
}

} // namespace

int main() {
    // 1. Validate ALL 25 real packs on disk!
    {
        std::ifstream f;
        uint64_t sz = 0;
        SelectPack sp;
        std::string err;
        const bool opened = OpenFileWithSize("assets/dd_select.pack", f, sz);
        Expect(opened, "open real assets/dd_select.pack");
        if (opened) {
            const bool ok = ParseSelectPack(f, sz, sp, err);
            Expect(ok && sp.loaded && sp.imgs.size() == 87, "parse real assets/dd_select.pack", err);
            Expect(sp.PixelsFor(sp.imgs[0]) != nullptr, "real DDS1 PixelsFor(0)");
        }
    }
    for (int i = 0; i < kRosterCount; i++) {
        const FighterDef &def = kRoster[i];
        std::string spPath = std::string("assets/fighters/") + def.id + ".pack";
        std::string vpPath = std::string("assets/fighters/") + def.id + "_voice.pack";
        std::ifstream sf, vf;
        uint64_t ssz = 0, vsz = 0;
        FighterPack fp;
        VoicePack vp;
        std::string err;
        Expect(OpenFileWithSize(spPath, sf, ssz) && ParseFighterSpritePack(sf, ssz, i, def.hasDragonForm, fp, err),
               ("real DDF2 " + std::string(def.id)).c_str(), err);
        Expect(OpenFileWithSize(vpPath, vf, vsz) && ParseFighterVoicePack(vf, vsz, i, vp, err),
               ("real JVX1 " + std::string(def.id)).c_str(), err);
    }

    // 2. Synthetic valid & malformed DDF2 tests
    const std::string validDdf = MakeValidDdf2(false);
    {
        std::istringstream ss(validDdf);
        FighterPack fp; std::string err;
        Expect(ParseFighterSpritePack(ss, validDdf.size(), 2, false, fp, err), "synthetic valid DDF2 (empty optional slots)", err);
        Expect(fp.GetFrameByTick(0, 0) != nullptr && fp.GetFrameByTick(36, 0) == nullptr, "valid core vs empty optional slot");
    }
    {
        // Truncated DDF2
        std::string bad = validDdf.substr(0, validDdf.size() - 8);
        std::istringstream ss(bad);
        FighterPack fp; std::string err;
        Expect(!ParseFighterSpritePack(ss, bad.size(), 2, false, fp, err) && !fp.loaded, "reject truncated DDF2");
    }
    {
        // Misaligned pixBytes (exact F02 bug: pixBytes=non-multiple of 4!)
        std::string bad = validDdf;
        uint32_t pb = 0;
        std::memcpy(&pb, bad.data() + 16, 4);
        pb -= 2;
        std::memcpy(bad.data() + 16, &pb, 4);
        bad.resize(bad.size() - 2);
        std::istringstream ss(bad);
        FighterPack fp; std::string err;
        Expect(!ParseFighterSpritePack(ss, bad.size(), 2, false, fp, err) && !fp.loaded, "reject misaligned DDF2 pixBytes");
    }
    {
        // Empty required base slot 0
        std::string bad = validDdf;
        uint32_t zero = 0;
        std::memcpy(bad.data() + 20 + 8, &zero, 4); // anim[0].frameCount = 0
        std::istringstream ss(bad);
        FighterPack fp; std::string err;
        Expect(!ParseFighterSpritePack(ss, bad.size(), 2, false, fp, err), "reject empty required base slot 0");
    }
    {
        // Integer wraparound in anim firstFrame + frameCount
        std::string bad = validDdf;
        uint32_t bigFirst = 0xFFFFFFFEu, bigCnt = 4u;
        std::memcpy(bad.data() + 20 + 4, &bigFirst, 4);
        std::memcpy(bad.data() + 20 + 8, &bigCnt, 4);
        std::istringstream ss(bad);
        FighterPack fp; std::string err;
        Expect(!ParseFighterSpritePack(ss, bad.size(), 2, false, fp, err), "reject DDF2 anim range wraparound");
    }
    {
        // Frame pixelOffset OOB
        std::string bad = validDdf;
        const size_t frame0 = 20 + kAnimSlotCount * sizeof(PackAnim);
        uint32_t badOff = 0x00FFFFFFu;
        std::memcpy(bad.data() + frame0 + 20, &badOff, 4);
        std::istringstream ss(bad);
        FighterPack fp; std::string err;
        Expect(!ParseFighterSpritePack(ss, bad.size(), 2, false, fp, err), "reject DDF2 pixelOffset OOB");
    }
    {
        // Frame width * height * 4 overflow / huge dim
        std::string bad = validDdf;
        const size_t frame0 = 20 + kAnimSlotCount * sizeof(PackAnim);
        int32_t huge = 0x40000001;
        std::memcpy(bad.data() + frame0, &huge, 4);
        std::istringstream ss(bad);
        FighterPack fp; std::string err;
        Expect(!ParseFighterSpritePack(ss, bad.size(), 2, false, fp, err), "reject DDF2 huge frame width overflow");
    }
    {
        // Frame durationTicks == 0
        std::string bad = validDdf;
        const size_t frame0 = 20 + kAnimSlotCount * sizeof(PackAnim);
        uint32_t zero = 0;
        std::memcpy(bad.data() + frame0 + 16, &zero, 4);
        std::istringstream ss(bad);
        FighterPack fp; std::string err;
        Expect(!ParseFighterSpritePack(ss, bad.size(), 2, false, fp, err), "reject DDF2 durationTicks == 0");
    }
    {
        // RequireDragon = true on non-dragon pack must fail!
        std::istringstream ss(validDdf);
        FighterPack fp; std::string err;
        Expect(!ParseFighterSpritePack(ss, validDdf.size(), 0, true, fp, err), "reject missing required dragon slots");
    }

    // 3. Synthetic JVX1 tests
    const std::string validJvx = MakeValidJvx1();
    {
        std::istringstream ss(validJvx);
        VoicePack vp; std::string err;
        Expect(ParseFighterVoicePack(ss, validJvx.size(), 1, vp, err), "synthetic valid JVX1", err);
    }
    {
        // Odd pcmBytes (exact F02 bug!)
        std::string bad = validJvx;
        uint32_t pb = 0;
        std::memcpy(&pb, bad.data() + 16, 4);
        pb -= 1;
        std::memcpy(bad.data() + 16, &pb, 4);
        bad.resize(bad.size() - 1);
        std::istringstream ss(bad);
        VoicePack vp; std::string err;
        Expect(!ParseFighterVoicePack(ss, bad.size(), 1, vp, err), "reject misaligned JVX1 pcmBytes");
    }
    {
        // VoiceEntry sampleOffset + sampleCount OOB
        std::string bad = validJvx;
        uint32_t badCnt = 999999u;
        std::memcpy(bad.data() + 20 + 8, &badCnt, 4);
        std::istringstream ss(bad);
        VoicePack vp; std::string err;
        Expect(!ParseFighterVoicePack(ss, bad.size(), 1, vp, err), "reject JVX1 sampleCount OOB");
    }

    // 4. Synthetic DDS1 tests
    const std::string validDds = MakeValidDds1();
    {
        std::istringstream ss(validDds);
        SelectPack sp; std::string err;
        Expect(ParseSelectPack(ss, validDds.size(), sp, err), "synthetic valid DDS1", err);
    }
    {
        // DDS1 image pixel offset OOB
        std::string bad = validDds;
        uint32_t badOff = 0x00100000u;
        std::memcpy(bad.data() + 20 + 8, &badOff, 4);
        std::istringstream ss(bad);
        SelectPack sp; std::string err;
        Expect(!ParseSelectPack(ss, bad.size(), sp, err), "reject DDS1 pixOffset OOB");
    }
    {
        // DDS1 truncated file
        std::string bad = validDds.substr(0, validDds.size() - 4);
        std::istringstream ss(bad);
        SelectPack sp; std::string err;
        Expect(!ParseSelectPack(ss, bad.size(), sp, err), "reject truncated DDS1");
    }
    {
        // F06: HashFighterPackTiming must detect a single frame durationTicks difference!
        uint32_t h1 = 2166136261u, h2 = 2166136261u;
        std::istringstream ss1(validDdf);
        Expect(HashFighterPackTiming(ss1, validDdf.size(), h1), "HashFighterPackTiming valid DDF2");
        std::string mod = validDdf;
        const size_t frame0 = 20 + kAnimSlotCount * sizeof(PackAnim);
        uint32_t dur = 0;
        std::memcpy(&dur, mod.data() + frame0 + 16, 4);
        dur += 1;
        std::memcpy(mod.data() + frame0 + 16, &dur, 4);
        std::istringstream ss2(mod);
        Expect(HashFighterPackTiming(ss2, mod.size(), h2) && h1 != h2, "HashFighterPackTiming detects 1-tick duration diff");
    }

    printf("[check_dd_loaders] PASS=%d FAIL=%d\n", g_pass, g_fail);
    return g_fail == 0 ? 0 : 1;
}
