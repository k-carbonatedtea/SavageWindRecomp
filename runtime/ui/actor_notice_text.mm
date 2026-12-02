#include "../actor_notice_text.h"
#include "../actor_catalog.h"
#include "game_text.h"
#include "i18n.h"

#include <cstdio>
#include <cstring>

static size_t write_line(uint16_t *out, size_t capacity, const std::string &message) {
    if (!out || !capacity) return 0;
    out[0] = 0;
    std::u16string text = ui_game_utf16(ui_visual_order(message.c_str()).c_str());
    if (text.size() >= capacity) {
        if (capacity == 1) return 0;
        size_t keep = capacity - 2;
        if (keep && text[keep - 1] >= 0xD800 && text[keep - 1] <= 0xDBFF)
            keep--;
        text.resize(keep);
        text += u'…';
    }
    memcpy(out, text.c_str(), (text.size() + 1) * sizeof(*out));
    return text.size();
}

size_t actor_notice_message_text(uint16_t *out, size_t capacity, const char *message) {
    return write_line(out, capacity, message ? message : "");
}

size_t actor_notice_group_title(uint16_t *out, size_t capacity) {
    return write_line(out, capacity, tr("Deck notifications"));
}

size_t actor_notice_strike_text(uint16_t *out, size_t capacity, const char *text, int matched, int hit, int killed) {
    std::string message;
    for (const char *p = text; p && *p;) {
        if (!strncmp(p, "{count}", 7)) { message += std::to_string(killed); p += 7; }
        else if (!strncmp(p, "{hit}", 5)) { message += std::to_string(hit); p += 5; }
        else if (!strncmp(p, "{matched}", 9)) { message += std::to_string(matched); p += 9; }
        else message += *p++;
    }
    return write_line(out, capacity, message);
}

size_t actor_notice_text(uint16_t *out, size_t capacity, const char *actor, int count) {
    return actor_notice_text_with(out, capacity, actor, count, nullptr);
}

size_t actor_notice_text_with(uint16_t *out, size_t capacity, const char *actor, int count,
                            const ActorSpawnNotice *notice) {
    if (!out || !capacity) return 0;
    out[0] = 0;
    if (!actor || !*actor || count < 1 || (notice && notice->muted)) return 0;

    char chinese_name[256];
    const char *name = notice && notice->display_name[0] ? notice->display_name : nullptr;
    if (!name) {
        actor_catalog_chinese_name(actor, chinese_name);
        name = chinese_name[0] ? chinese_name : actor;
    }
    std::string message;
    if (notice && notice->text[0]) {
        // Substitutions append data once: names containing braces or percent
        // signs never become another template or a printf format string.
        for (const char *p = notice->text; *p;) {
            if (!strncmp(p, "{name}", 6)) { message += name; p += 6; }
            else if (!strncmp(p, "{actor}", 7)) { message += actor; p += 7; }
            else if (!strncmp(p, "{count}", 7)) { message += std::to_string(count); p += 7; }
            else message += *p++;
        }
    } else {
        const char *format = tr("Summoning %s");
        char line[512];
        int n = snprintf(line, sizeof line, format, name);
        if (n < 0 || (size_t)n >= sizeof line) return 0;
        if (count > 1) {
            int added = snprintf(line + n, sizeof line - n, " ×%d", count);
            if (added < 0 || (size_t)added >= sizeof line - n) return 0;
        }
        message = line;
    }
    return write_line(out, capacity, message);
}
