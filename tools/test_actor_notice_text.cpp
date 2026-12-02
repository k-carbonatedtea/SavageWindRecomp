// Synthetic localization and names exercise the actual HUD formatter.
#include <cassert>
#include <cstring>
#include "../runtime/ui/actor_notice_text.mm"

static bool chinese;
const char *tr(const char *text) {
    if (!chinese) return text;
    if (!strcmp(text, "Summoning %s")) return "正在召唤 %s";
    if (!strcmp(text, "Treasure Chest")) return "宝箱";
    assert(false);
    return text;
}
std::string ui_visual_order(const char *text) { return text; }
void actor_catalog_chinese_name(const char *actor, char name[256]) {
    strcpy(name, !strcmp(actor, "Synthetic_Actor") ? "中文名称" : !strcmp(actor, "ASCII_CNzh") ? "ASCII label" : "");
}

static void expect(const char *actor, int count, const ActorSpawnNotice *notice, const char *expected) {
    uint16_t out[512];
    size_t length = actor_notice_text_with(out, 512, actor, count, notice);
    std::u16string text = ui_game_utf16(expected);
    assert(length == text.size());
    assert(!memcmp(out, text.c_str(), (text.size() + 1) * sizeof *out));
}

int main() {
    expect("Synthetic_Actor", 1, nullptr, "Summoning 中文名称");
    expect("Synthetic_Actor", 3, nullptr, "Summoning 中文名称 ×3");
    expect("ASCII_CNzh", 1, nullptr, "Summoning ASCII label");
    expect("Unknown_Actor", 1, nullptr, "Summoning Unknown_Actor");
    chinese = true;
    expect("Synthetic_Actor", 1, nullptr, "正在召唤 中文名称");
    expect("TBox_Synthetic", 2, nullptr, "正在召唤 TBox_Synthetic ×2");
    ActorSpawnNotice notice = {};
    strcpy(notice.display_name, "外部名称 {count} %n");
    expect("Synthetic_Actor", 3, &notice, "正在召唤 外部名称 {count} %n ×3");
    strcpy(notice.text, "{name} / {actor} / {count} / {count} / {unknown} %s %n 100%");
    expect("Synthetic_Actor", 3, &notice,
           "外部名称 {count} %n / Synthetic_Actor / 3 / 3 / {unknown} %s %n 100%");
    strcpy(notice.text, "字面消息 %n 100% {unknown}");
    expect("Synthetic_Actor", 1, &notice, "字面消息 %n 100% {unknown}");
    notice.display_name[0] = 0;
    strcpy(notice.text, "{name}");
    expect("Synthetic_Actor", 1, &notice, "中文名称");
    expect("Unknown_Actor", 1, &notice, "Unknown_Actor");
    expect("Japanese_Actor", 1, &notice, "Japanese_Actor");
    notice.muted = true;
    expect("Synthetic_Actor", 1, &notice, "");
    notice.muted = false;
    uint16_t counts[64];
    assert(actor_notice_strike_text(counts, 64, "{hit}/{matched} defeated={count} %", 3, 2, 1) == 16);
    assert(!memcmp(counts, u"2/3 defeated=1 %", sizeof(u"2/3 defeated=1 %")));
    assert(actor_notice_message_text(counts, 64, "天气：雨 %n {count}") == 15);
    assert(!memcmp(counts, u"天气：雨 %n {count}", sizeof(u"天气：雨 %n {count}")));
    uint16_t short_out[3] = {1, 1, 1};
    assert(actor_notice_text_with(short_out, 3, "Synthetic_Actor", 1, &notice) == 2);
    assert(short_out[0] == u'中' && short_out[1] == u'…' && !short_out[2]);
    strcpy(notice.display_name, "🌿🌿");
    assert(actor_notice_text_with(short_out, 3, "Synthetic_Actor", 1, &notice) == 1);
    assert(short_out[0] == u'…' && !short_out[1]);
    puts("actor notice text: native fallback, external names, literals, templates, counts, UTF-16, mute and percent safety passed");
}
