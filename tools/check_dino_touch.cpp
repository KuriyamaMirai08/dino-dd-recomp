// SPDX-License-Identifier: GPL-3.0-only
// Host-side test. Link port/touch.cpp and SDL3 with work/dino/gen on the include path.
#include "../port/touch.h"
#include "../port/i18n.h"
#include "../recomp-common/text.h"
#include "../port/zoom.h"
#include "../machine/machine.h"
#include "../recomp-common/menu.h"
#include <cassert>
#include <cstdio>

bool port::Zoom::Possible() { return false; }

int main() {
    using namespace cps2recomp;
    port::AddTranslations();
    recomp::i18n::SetLanguage("zh-CN");
    for (const char *key : {"Resume", "MENU", "COIN", "START", "Weak attack", "Medium attack",
                            "Strong attack", "Heavy attack", "NEXT", "CAST", "DUCK", "JUMP",
                            "Match code {}", "Waiting for 2 more players", "PRESS START", "SELECTING..."}) {
        const std::string label = recomp::Tr(key);
        assert(label != key);
        for (size_t pos = 0, bytes = 0; pos < label.size(); pos += bytes) {
            auto cp = recomp::text::Decode(label.data() + pos, label.size() - pos, bytes);
            assert(cp < 128 || recomp::text::FindCjkGlyph(cp));
        }
    }
    for (int width : {1440, 1920, 2400, 2520}) {
        port::TouchControls touch;
        const int height = 1080;
        const float margin = std::max(0.f, (width - height * 4.f / 3.f) / 2);
        SDL_FRect picture{margin, 0.f, width - margin * 2, float(height)};
        const float side = std::max(margin, width * .2f);
        const float gap = std::min(side * .14f, height * .085f) * 2.35f;
        const float x = width - side * .5f;
        auto finger = [&](Uint32 type, int id, float px, float py) {
            SDL_Event ev{};
            ev.type = type;
            ev.tfinger.fingerID = id;
            ev.tfinger.x = px / width;
            ev.tfinger.y = py / height;
            assert(touch.Event(ev));
        };
        touch.Layout(width, height, picture, true);
        struct Key { float col; int row; uint16_t bits; };
        for (auto key : {Key{-.5f,-1,8192}, Key{.5f,-1,16384}, Key{-1,0,kKick1}, Key{0,0,kKick2},
                         Key{1,0,32768}, Key{-1,1,kPunch1}, Key{0,1,kPunch3}, Key{1,1,kPunch2}}) {
            finger(SDL_EVENT_FINGER_DOWN, 1, x + gap * key.col, height * .62f + gap * key.row);
            assert(touch.Read(false) == key.bits);
            finger(SDL_EVENT_FINGER_CANCELED, 1, 0, 0);
            assert(touch.Read(false) == 0);
        }
        finger(SDL_EVENT_FINGER_DOWN, 2, side * .75f, height * .66f);
        finger(SDL_EVENT_FINGER_DOWN, 3, x + gap, height * .62f);
        finger(SDL_EVENT_FINGER_DOWN, 4, x - gap, height * .62f + gap);
        assert(touch.Read(false) == (kRight | 32768 | kPunch1));
        finger(SDL_EVENT_FINGER_UP, 4, 0, 0);
        touch.Layout(width, height, picture, false);
        assert(touch.Read(true) == 0);
        finger(SDL_EVENT_FINGER_DOWN, 5, x - gap * .5f, height * .66f);
        assert(touch.Read(true) == kPunch1 && touch.Menu() == recomp::kMenuConfirm);
        finger(SDL_EVENT_FINGER_CANCELED, 5, 0, 0);
        finger(SDL_EVENT_FINGER_DOWN, 6, x + gap * .5f, height * .66f);
        assert(touch.Read(true) == kPunch2 && touch.Menu() == recomp::kMenuBack);
        touch.Chat(true);
        touch.Layout(width, height, picture, true);
        assert(touch.Read(false) == 0);
        std::vector<uint32_t> pixels;
        int w = 0, h = 0;
        assert(touch.TakePicture(pixels, w, h) && w == width / 2 && h == height / 2);
        std::printf("%dx%d touch controls OK\n", width, height);
    }
}
