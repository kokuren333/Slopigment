// SPDX-License-Identifier: Apache-2.0
#include "canvas.hpp"
#include <iostream>
#include <stdexcept>
using slopigment::Canvas;
int main() {
    try { Canvas invalid(0,1); return 1; }
    catch (const std::invalid_argument&) {}
    Canvas c(129, 127);
    c.dab({64,64,65535,false}, 3);
    c.dab({64,64,0,true}, 3);
    c.dab({-1,0,65535,true}, 2);
    if (c.tile_count() || c.alpha(64,64)) return 2;
    c.dab({64,64,32768,true}, 3);
    if (c.tile_count()!=4 || c.alpha(63,63)!=32768 || c.alpha(68,64)) return 3;
    c.dab({64,64,32768,true}, 3);
    if (c.alpha(64,64)!=49152) return 4;
    c.dab({128,126,65535,true}, 4);
    if (c.alpha(128,126)!=65535 || c.alpha(129,126) || c.alpha(128,127)) return 5;
    std::cout << "PASS contact, pressure, sparse allocation, tile seams, clipping\n";
}
