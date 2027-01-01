#include "palette.hpp"

#include <algorithm>
#include <cmath>

namespace ui::framework::wx::theme
{
    const Palette& paletteOf(Mode mode)
    {
        static const Palette dark{
            .window     = {0x17, 0x1c, 0x23},
            .bar        = {0x12, 0x16, 0x1c},
            .card       = {0x1b, 0x21, 0x2a},
            .field      = {0x0d, 0x16, 0x1f},
            .raised     = {0x25, 0x2c, 0x37},
            .hovered    = {0x2e, 0x36, 0x43},
            .border     = {0x33, 0x3a, 0x46},
            .text       = {0xe8, 0xe9, 0xf3},
            .muted      = {0xb4, 0xb4, 0xb4},
            .accent     = {0xf9, 0xa3, 0x39},
            .accentText = {0xf9, 0xa3, 0x39},
            .accentSoft = {0x40, 0x34, 0x27},
            .onAccent   = {0x17, 0x1c, 0x23},
            .error      = {0xff, 0x8a, 0x80},
            .skyTop     = {0x2b, 0x33, 0x40},
            .skyBottom  = {0x0f, 0x14, 0x1a},
        };
        static const Palette light{
            .window     = {0xf2, 0xf3, 0xf7},
            .bar        = {0xff, 0xff, 0xff},
            .card       = {0xff, 0xff, 0xff},
            .field      = {0xff, 0xff, 0xff},
            .raised     = {0xff, 0xff, 0xff},
            .hovered    = {0xea, 0xeb, 0xf0},
            .border     = {0xd3, 0xd4, 0xdc},
            .text       = {0x2c, 0x31, 0x42},
            .muted      = {0x5e, 0x57, 0x68},
            .accent     = {0xf9, 0xa3, 0x39},
            .accentText = {0x94, 0x56, 0x00},
            .accentSoft = {0xfd, 0xec, 0xd5},
            .onAccent   = {0x17, 0x1c, 0x23},
            .error      = {0xb3, 0x26, 0x1e},
            .skyTop     = {0xfb, 0xfb, 0xfd},
            .skyBottom  = {0xd5, 0xd9, 0xe4},
        };
        return mode == Mode::Dark ? dark : light;
    }

    wxColour blend(const wxColour& from, const wxColour& to, double share)
    {
        const double part  = std::clamp(share, 0.0, 1.0);
        const auto   mixed = [part](unsigned char a, unsigned char b) {
            return static_cast<unsigned char>(std::lround(a + (static_cast<double>(b) - a) * part));
        };
        return {mixed(from.Red(), to.Red()), mixed(from.Green(), to.Green()), mixed(from.Blue(), to.Blue())};
    }
} // namespace ui::framework::wx::theme
