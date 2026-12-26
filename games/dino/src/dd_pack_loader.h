// SPDX-License-Identifier: GPL-3.0-only
// Strict bounds-checked binary loaders for Double Dragon fighter sprite packs (DDF2),
// fighter voice packs (JVX1), and character select packs (DDS1).
// Prevents integer overflow, misaligned reads, truncated/OOB offsets, and partial commits.
#pragma once

#include "dd_roster_types.h"

#include <algorithm>
#include <cstdint>
#include <cstring>
#include <fstream>
#include <istream>
#include <new>
#include <string>
#include <vector>

namespace cps2recomp::dino::dd {

struct PackAnim {
    uint32_t animId = 0;
    uint32_t firstFrame = 0;
    uint32_t frameCount = 0;
    uint32_t loop = 0;
};
static_assert(sizeof(PackAnim) == 16, "PackAnim must match DDF2 <IIII");

struct PackFrame {
    int32_t width = 0;
    int32_t height = 0;
    int32_t anchorX = 0;
    int32_t anchorY = 0;
    uint32_t durationTicks = 0;
    uint32_t pixelOffset = 0;
    uint32_t reserved = 0;
};
static_assert(sizeof(PackFrame) == 28, "PackFrame must match DDF2 <iiiiIII");

struct FighterPack {
    bool loaded = false;
    int loadedId = -1;
    std::vector<PackAnim> anims;
    std::vector<PackFrame> frames;
    std::vector<uint32_t> pixels;

    void Clear() {
        loaded = false;
        loadedId = -1;
        anims.clear();
        frames.clear();
        pixels.clear();
    }

    const PackFrame *GetFrameByTick(int animId, int tick, int *outIdx = nullptr) const {
        if (!loaded || animId < 0 || static_cast<size_t>(animId) >= anims.size()) return nullptr;
        const PackAnim &a = anims[static_cast<size_t>(animId)];
        if (a.frameCount == 0) return nullptr;
        if (static_cast<uint64_t>(a.firstFrame) + static_cast<uint64_t>(a.frameCount) > frames.size()) return nullptr;
        uint64_t total = 0;
        for (uint32_t i = 0; i < a.frameCount; i++) {
            total += std::max<uint32_t>(1u, frames[a.firstFrame + i].durationTicks);
        }
        if (total == 0) return &frames[a.firstFrame];
        uint64_t t = tick < 0 ? 0ull : static_cast<uint64_t>(tick);
        if (a.loop) {
            t %= total;
        } else if (t >= total) {
            if (outIdx) *outIdx = static_cast<int>(a.frameCount - 1);
            return &frames[a.firstFrame + a.frameCount - 1];
        }
        uint64_t acc = 0;
        for (uint32_t i = 0; i < a.frameCount; i++) {
            acc += std::max<uint32_t>(1u, frames[a.firstFrame + i].durationTicks);
            if (t < acc) {
                if (outIdx) *outIdx = static_cast<int>(i);
                return &frames[a.firstFrame + i];
            }
        }
        if (outIdx) *outIdx = static_cast<int>(a.frameCount - 1);
        return &frames[a.firstFrame + a.frameCount - 1];
    }

    int AnimTotalTicks(int animId) const {
        if (!loaded || animId < 0 || static_cast<size_t>(animId) >= anims.size()) return 12;
        const PackAnim &a = anims[static_cast<size_t>(animId)];
        if (a.frameCount == 0 || static_cast<uint64_t>(a.firstFrame) + a.frameCount > frames.size()) return 12;
        uint64_t total = 0;
        for (uint32_t i = 0; i < a.frameCount; i++) {
            total += std::max<uint32_t>(1u, frames[a.firstFrame + i].durationTicks);
        }
        return static_cast<int>(std::clamp<uint64_t>(total, 1ull, 60000ull));
    }

    int AnimFrameCount(int animId) const {
        if (!loaded || animId < 0 || static_cast<size_t>(animId) >= anims.size()) return 1;
        return std::max<int>(1, static_cast<int>(anims[static_cast<size_t>(animId)].frameCount));
    }

    const uint32_t *PixelsFor(const PackFrame &f) const {
        if (!loaded || f.width <= 0 || f.height <= 0 || (f.pixelOffset % sizeof(uint32_t)) != 0) return nullptr;
        const uint64_t idx = static_cast<uint64_t>(f.pixelOffset) / sizeof(uint32_t);
        const uint64_t count = static_cast<uint64_t>(f.width) * static_cast<uint64_t>(f.height);
        if (idx > pixels.size() || count > pixels.size() - idx) return nullptr;
        return pixels.data() + idx;
    }
};

struct VoiceEntry {
    uint32_t voiceId = 0;
    uint32_t sampleOffset = 0;
    uint32_t sampleCount = 0;
    uint32_t sampleRate = 18518;
};
static_assert(sizeof(VoiceEntry) == 16, "VoiceEntry must match JVX1 <IIII");

struct VoicePack {
    bool loaded = false;
    int loadedId = -1;
    uint32_t rate = 18518;
    std::vector<VoiceEntry> entries;
    std::vector<int16_t> samples;

    void Clear() {
        loaded = false;
        loadedId = -1;
        rate = 18518;
        entries.clear();
        samples.clear();
    }

    const VoiceEntry *Get(int id) const {
        if (!loaded || id < 0 || static_cast<size_t>(id) >= entries.size()) return nullptr;
        const VoiceEntry &e = entries[static_cast<size_t>(id)];
        if (static_cast<uint64_t>(e.sampleOffset) + static_cast<uint64_t>(e.sampleCount) > samples.size()) return nullptr;
        return &e;
    }
};

struct SelectImg {
    uint16_t width = 0;
    uint16_t height = 0;
    int16_t anchorX = 0;
    int16_t anchorY = 0;
    uint32_t pixOffset = 0;
};
static_assert(sizeof(SelectImg) == 12, "SelectImg must match pack_dd_select.py <HHhhI");

struct SelectPack {
    bool tried = false;
    bool loaded = false;
    uint32_t rosterCount = 0;
    std::vector<SelectImg> imgs;
    std::vector<uint32_t> pixels;

    void Clear() {
        loaded = false;
        rosterCount = 0;
        imgs.clear();
        pixels.clear();
    }

    const SelectImg *Get(size_t idx) const {
        return (loaded && idx < imgs.size()) ? &imgs[idx] : nullptr;
    }

    const uint32_t *PixelsFor(const SelectImg &im) const {
        if (!loaded || im.width == 0 || im.height == 0 || (im.pixOffset % sizeof(uint32_t)) != 0) return nullptr;
        const uint64_t idx = static_cast<uint64_t>(im.pixOffset) / sizeof(uint32_t);
        const uint64_t count = static_cast<uint64_t>(im.width) * static_cast<uint64_t>(im.height);
        if (idx > pixels.size() || count > pixels.size() - idx) return nullptr;
        return pixels.data() + idx;
    }
};

inline bool ReadExact(std::istream &in, void *dst, size_t bytes) {
    if (bytes == 0) return true;
    in.read(static_cast<char *>(dst), static_cast<std::streamsize>(bytes));
    return static_cast<bool>(in) && static_cast<size_t>(in.gcount()) == bytes;
}

inline bool IsRequiredBaseAnimSlot(uint32_t slotId, bool requireDragon) {
    // Base locomotion, hurt, 12 base normals, run, grab, win, portraits, projectiles, taunt (0..29),
    // universal melee sparks (61..62), base Close B (63), and base Crouch + Crouch A/B/C (65..68) must never be empty!
    if (slotId <= 29u || slotId == 61u || slotId == 62u || slotId == 63u || (slotId >= 65u && slotId <= 68u)) return true;
    if (requireDragon && ((slotId >= 36u && slotId <= 56u) || slotId == 64u || (slotId >= 69u && slotId <= 73u))) return true;
    return false;
}

inline bool ParseFighterSpritePack(std::istream &in, uint64_t fileSize, int fighterId, bool requireDragon,
                                   FighterPack &out, std::string &err) {
    constexpr uint32_t kMaxAnims = 256u;
    constexpr uint32_t kMaxFrames = 8192u;
    constexpr uint64_t kMaxPixBytes = 64ull * 1024ull * 1024ull;
    constexpr int32_t kMaxDim = 1024;
    constexpr uint32_t kMaxFrameTicks = 600u;
    constexpr uint64_t kMaxAnimTicks = 60000ull;

    struct Hdr { char magic[4]; uint32_t ver, animCount, frameCount, pixBytes; } h{};
    if (fileSize < sizeof(h) || !ReadExact(in, &h, sizeof(h))) {
        err = "DDF2 header truncated";
        return false;
    }
    if (std::memcmp(h.magic, "DDF2", 4) != 0 || h.ver != 2u) {
        err = "DDF2 magic/version mismatch";
        return false;
    }
    if (h.animCount < static_cast<uint32_t>(kAnimSlotCount) || h.animCount > kMaxAnims) {
        err = "DDF2 animCount out of range";
        return false;
    }
    if (h.frameCount == 0u || h.frameCount > kMaxFrames) {
        err = "DDF2 frameCount out of range";
        return false;
    }
    if (h.pixBytes == 0u || (h.pixBytes % sizeof(uint32_t)) != 0u || static_cast<uint64_t>(h.pixBytes) > kMaxPixBytes) {
        err = "DDF2 pixBytes invalid or misaligned";
        return false;
    }
    const uint64_t animBytes = static_cast<uint64_t>(h.animCount) * sizeof(PackAnim);
    const uint64_t frameBytes = static_cast<uint64_t>(h.frameCount) * sizeof(PackFrame);
    const uint64_t expectedSize = sizeof(h) + animBytes + frameBytes + static_cast<uint64_t>(h.pixBytes);
    if (expectedSize != fileSize) {
        err = "DDF2 file size mismatch (truncated or trailing bytes)";
        return false;
    }

    try {
        FighterPack tmp;
        tmp.anims.resize(h.animCount);
        tmp.frames.resize(h.frameCount);
        tmp.pixels.resize(static_cast<size_t>(h.pixBytes / sizeof(uint32_t)));
        if (!ReadExact(in, tmp.anims.data(), static_cast<size_t>(animBytes)) ||
            !ReadExact(in, tmp.frames.data(), static_cast<size_t>(frameBytes)) ||
            !ReadExact(in, tmp.pixels.data(), static_cast<size_t>(h.pixBytes))) {
            err = "DDF2 short read";
            return false;
        }

        for (uint32_t i = 0; i < h.frameCount; i++) {
            const PackFrame &fr = tmp.frames[i];
            if (fr.width <= 0 || fr.height <= 0 || fr.width > kMaxDim || fr.height > kMaxDim) {
                err = "DDF2 frame dimensions out of range";
                return false;
            }
            if (fr.durationTicks == 0u || fr.durationTicks > kMaxFrameTicks) {
                err = "DDF2 frame durationTicks out of range";
                return false;
            }
            if ((fr.pixelOffset % sizeof(uint32_t)) != 0u) {
                err = "DDF2 frame pixelOffset misaligned";
                return false;
            }
            const uint64_t byteSize = static_cast<uint64_t>(fr.width) * static_cast<uint64_t>(fr.height) * sizeof(uint32_t);
            const uint64_t off = static_cast<uint64_t>(fr.pixelOffset);
            if (off > static_cast<uint64_t>(h.pixBytes) || byteSize > static_cast<uint64_t>(h.pixBytes) - off) {
                err = "DDF2 frame pixel range out of bounds";
                return false;
            }
        }

        for (uint32_t i = 0; i < h.animCount; i++) {
            const PackAnim &a = tmp.anims[i];
            if (a.animId != i) {
                err = "DDF2 animId mismatch";
                return false;
            }
            const uint64_t first = static_cast<uint64_t>(a.firstFrame);
            const uint64_t count = static_cast<uint64_t>(a.frameCount);
            if (first > static_cast<uint64_t>(h.frameCount) || count > static_cast<uint64_t>(h.frameCount) - first) {
                err = "DDF2 anim frame range out of bounds";
                return false;
            }
            if (a.frameCount == 0u) {
                if (IsRequiredBaseAnimSlot(i, requireDragon)) {
                    err = "DDF2 required animation slot is empty";
                    return false;
                }
                continue;
            }
            uint64_t totalTicks = 0;
            for (uint32_t k = 0; k < a.frameCount; k++) {
                totalTicks += tmp.frames[a.firstFrame + k].durationTicks;
            }
            if (totalTicks == 0ull || totalTicks > kMaxAnimTicks) {
                err = "DDF2 anim total ticks out of range";
                return false;
            }
        }

        tmp.loaded = true;
        tmp.loadedId = fighterId;
        out = std::move(tmp);
        return true;
    } catch (const std::bad_alloc &) {
        err = "DDF2 allocation failed";
        return false;
    }
}

inline bool ParseFighterVoicePack(std::istream &in, uint64_t fileSize, int fighterId, VoicePack &out, std::string &err) {
    constexpr uint32_t kMaxVoices = 256u;
    constexpr uint64_t kMaxPcmBytes = 32ull * 1024ull * 1024ull;

    struct Hdr { char magic[4]; uint32_t ver, count, rate, pcmBytes; } h{};
    if (fileSize < sizeof(h) || !ReadExact(in, &h, sizeof(h))) {
        err = "JVX1 header truncated";
        return false;
    }
    if (std::memcmp(h.magic, "JVX1", 4) != 0 || h.ver != 1u) {
        err = "JVX1 magic/version mismatch";
        return false;
    }
    if (h.count == 0u || h.count > kMaxVoices) {
        err = "JVX1 count out of range";
        return false;
    }
    if (h.rate < 4000u || h.rate > 96000u) {
        err = "JVX1 sample rate out of range";
        return false;
    }
    if (h.pcmBytes == 0u || (h.pcmBytes % sizeof(int16_t)) != 0u || static_cast<uint64_t>(h.pcmBytes) > kMaxPcmBytes) {
        err = "JVX1 pcmBytes invalid or misaligned";
        return false;
    }
    const uint64_t entryBytes = static_cast<uint64_t>(h.count) * sizeof(VoiceEntry);
    const uint64_t expectedSize = sizeof(h) + entryBytes + static_cast<uint64_t>(h.pcmBytes);
    if (expectedSize != fileSize) {
        err = "JVX1 file size mismatch (truncated or trailing bytes)";
        return false;
    }

    try {
        VoicePack tmp;
        tmp.entries.resize(h.count);
        const size_t totalSamples = static_cast<size_t>(h.pcmBytes / sizeof(int16_t));
        tmp.samples.resize(totalSamples);
        if (!ReadExact(in, tmp.entries.data(), static_cast<size_t>(entryBytes)) ||
            !ReadExact(in, tmp.samples.data(), static_cast<size_t>(h.pcmBytes))) {
            err = "JVX1 short read";
            return false;
        }
        for (uint32_t i = 0; i < h.count; i++) {
            const VoiceEntry &e = tmp.entries[i];
            if (e.voiceId != i) {
                err = "JVX1 voiceId mismatch";
                return false;
            }
            if (e.sampleRate < 4000u || e.sampleRate > 96000u) {
                err = "JVX1 entry sampleRate out of range";
                return false;
            }
            const uint64_t off = static_cast<uint64_t>(e.sampleOffset);
            const uint64_t cnt = static_cast<uint64_t>(e.sampleCount);
            if (off > totalSamples || cnt > totalSamples - off) {
                err = "JVX1 entry sample range out of bounds";
                return false;
            }
        }
        tmp.rate = h.rate;
        tmp.loaded = true;
        tmp.loadedId = fighterId;
        out = std::move(tmp);
        return true;
    } catch (const std::bad_alloc &) {
        err = "JVX1 allocation failed";
        return false;
    }
}

inline bool ParseSelectPack(std::istream &in, uint64_t fileSize, SelectPack &out, std::string &err) {
    constexpr uint32_t kMaxImgs = 1024u;
    constexpr uint64_t kMaxPixBytes = 32ull * 1024ull * 1024ull;
    constexpr uint16_t kMaxDim = 1024u;

    struct Hdr { char magic[4]; uint32_t ver, imgCount, rosterCount, pixBytes; } h{};
    if (fileSize < sizeof(h) || !ReadExact(in, &h, sizeof(h))) {
        err = "DDS1 header truncated";
        return false;
    }
    if (std::memcmp(h.magic, "DDS1", 4) != 0 || h.ver != 1u) {
        err = "DDS1 magic/version mismatch";
        return false;
    }
    if (h.rosterCount < static_cast<uint32_t>(kRosterCount) || h.rosterCount > 64u) {
        err = "DDS1 rosterCount out of range";
        return false;
    }
    const uint64_t minImgs = 3ull + static_cast<uint64_t>(h.rosterCount) * 7ull;
    if (h.imgCount < minImgs || h.imgCount > kMaxImgs) {
        err = "DDS1 imgCount out of range";
        return false;
    }
    if (h.pixBytes == 0u || (h.pixBytes % sizeof(uint32_t)) != 0u || static_cast<uint64_t>(h.pixBytes) > kMaxPixBytes) {
        err = "DDS1 pixBytes invalid or misaligned";
        return false;
    }
    const uint64_t imgBytes = static_cast<uint64_t>(h.imgCount) * sizeof(SelectImg);
    const uint64_t expectedSize = sizeof(h) + imgBytes + static_cast<uint64_t>(h.pixBytes);
    if (expectedSize != fileSize) {
        err = "DDS1 file size mismatch (truncated or trailing bytes)";
        return false;
    }

    try {
        SelectPack tmp;
        tmp.imgs.resize(h.imgCount);
        tmp.pixels.resize(static_cast<size_t>(h.pixBytes / sizeof(uint32_t)));
        if (!ReadExact(in, tmp.imgs.data(), static_cast<size_t>(imgBytes)) ||
            !ReadExact(in, tmp.pixels.data(), static_cast<size_t>(h.pixBytes))) {
            err = "DDS1 short read";
            return false;
        }
        for (uint32_t i = 0; i < h.imgCount; i++) {
            const SelectImg &im = tmp.imgs[i];
            if (im.width == 0u || im.height == 0u || im.width > kMaxDim || im.height > kMaxDim) {
                err = "DDS1 image dimensions out of range";
                return false;
            }
            if ((im.pixOffset % sizeof(uint32_t)) != 0u) {
                err = "DDS1 pixOffset misaligned";
                return false;
            }
            const uint64_t byteSize = static_cast<uint64_t>(im.width) * static_cast<uint64_t>(im.height) * sizeof(uint32_t);
            const uint64_t off = static_cast<uint64_t>(im.pixOffset);
            if (off > static_cast<uint64_t>(h.pixBytes) || byteSize > static_cast<uint64_t>(h.pixBytes) - off) {
                err = "DDS1 image pixel range out of bounds";
                return false;
            }
        }
        tmp.tried = true;
        tmp.loaded = true;
        tmp.rosterCount = h.rosterCount;
        out = std::move(tmp);
        return true;
    } catch (const std::bad_alloc &) {
        err = "DDS1 allocation failed";
        return false;
    }
}

inline bool OpenFileWithSize(const std::string &path, std::ifstream &f, uint64_t &fileSize) {
    f.open(path, std::ios::binary | std::ios::ate);
    if (!f) return false;
    const std::streampos endPos = f.tellg();
    if (endPos < 0) return false;
    fileSize = static_cast<uint64_t>(endPos);
    f.seekg(0, std::ios::beg);
    return static_cast<bool>(f);
}

// Lightweight timing-only hash of a DDF2 sprite pack (reads header + anims + frame durations, skips pixel payload)
// so netplay compatibility hash detects animation duration/frame-count mismatches without loading megabytes of RGBA.
inline bool HashFighterPackTiming(std::istream &in, uint64_t fileSize, uint32_t &ioHash) {
    constexpr uint32_t kMaxAnims = 256u;
    constexpr uint32_t kMaxFrames = 8192u;
    struct Hdr { char magic[4]; uint32_t ver, animCount, frameCount, pixBytes; } h{};
    if (fileSize < sizeof(h) || !ReadExact(in, &h, sizeof(h))) return false;
    if (std::memcmp(h.magic, "DDF2", 4) != 0 || h.ver != 2u) return false;
    if (h.animCount == 0u || h.animCount > kMaxAnims || h.frameCount == 0u || h.frameCount > kMaxFrames) return false;
    const uint64_t animBytes = static_cast<uint64_t>(h.animCount) * sizeof(PackAnim);
    const uint64_t frameBytes = static_cast<uint64_t>(h.frameCount) * sizeof(PackFrame);
    if (sizeof(h) + animBytes + frameBytes + static_cast<uint64_t>(h.pixBytes) != fileSize) return false;

    std::vector<PackAnim> anims(h.animCount);
    std::vector<PackFrame> frames(h.frameCount);
    if (!ReadExact(in, anims.data(), static_cast<size_t>(animBytes)) ||
        !ReadExact(in, frames.data(), static_cast<size_t>(frameBytes))) {
        return false;
    }
    auto mix = [&](uint32_t v) { ioHash ^= v; ioHash *= 16777619u; };
    mix(h.animCount);
    mix(h.frameCount);
    for (const PackAnim &a : anims) {
        mix(a.animId);
        mix(a.firstFrame);
        mix(a.frameCount);
    }
    for (const PackFrame &fr : frames) {
        mix(fr.durationTicks);
    }
    return true;
}

} // namespace cps2recomp::dino::dd
