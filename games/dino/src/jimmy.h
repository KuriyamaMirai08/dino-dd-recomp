// SPDX-License-Identifier: GPL-3.0-only
// Crossover extension: Double Dragon (Neo Geo 1995) 12-fighter roster injected into
// native C++ Cadillacs and Dinosaurs (cps2recomp). Requires user-supplied ROM sets.
#pragma once

#include "dino.h"

namespace cps2recomp::dino::jimmy {

void Register();
void BeforeFrame(Machine &machine);
void Frame(Machine &machine);
void State(Archive &ar);

// Called from existing 0x013FB0 / 0x01405A hooks in four_label.cpp (zero new hook PCs needed!)
void OnObjListBegin();
bool OnObjDrawBefore(M68K &c);

} // namespace cps2recomp::dino::jimmy
