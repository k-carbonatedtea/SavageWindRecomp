#pragma once
#include <string>

// Text as consumed by the game's native caption panes.
inline std::u16string ui_game_utf16(const char *s) {
    std::u16string o;
    for (const unsigned char *p = (const unsigned char *)s; p && *p;) {
        unsigned c = *p++;
        int n = c >= 0xF0 ? 3 : c >= 0xE0 ? 2 : c >= 0xC0 ? 1 : 0;
        if (n) c &= 0x3F >> n;
        for (int i = 0; i < n && (*p & 0xC0) == 0x80; i++) c = c << 6 | (*p++ & 0x3F);
        if (c >= 0x10000) {
            c -= 0x10000;
            o.push_back((char16_t)(0xD800 + (c >> 10)));
            o.push_back((char16_t)(0xDC00 + (c & 0x3FF)));
        } else {
            // (Ё / ё become Е / е, as in the game's own Russian text: its Caption_00 font, the option names', has
            // no glyph for them and left a gap)
            o.push_back((char16_t)(c == 0x401 ? 0x415 : c == 0x451 ? 0x435 : c));
        }
    }
    return o;
}
