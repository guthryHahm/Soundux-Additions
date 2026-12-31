// Synthetic inputs only. Does not need Polkit or access to a keyboard.
#include "../src/core/hotkeys/linux/shortcut_protocol.hpp"
#include <cassert>

using namespace Soundux::Shortcuts;

int main()
{
    Matcher matcher;
    Update update{};
    std::set<int> allowed;
    assert(!matcher.configure(update, allowed));
    update.generation = 1;
    update.count = maxBindings + 1;
    assert(!matcher.configure(update, allowed));
    update.count = 1;
    update.chords[0] = {BTN_LEFT};
    assert(!matcher.configure(update, allowed));

    constexpr int codes[] = {KEY_LEFTBRACE, KEY_RIGHTBRACE, KEY_F1, KEY_1, KEY_KP1,
                             KEY_UP, KEY_DOWN, KEY_LEFT, KEY_RIGHT, KEY_KP7, KEY_HOME};
    update.count = 0;
    for (int code : codes)
        update.chords[update.count++] = {static_cast<uint16_t>(code)};
    update.chords[update.count++] = {KEY_LEFTALT, KEY_KP1};
    update.chords[update.count++] = {KEY_RIGHTALT, KEY_KP1};
    assert(matcher.configure(update, allowed));
    assert(!allowed.count(KEY_A));
    auto key = [&](int code, int value) {
        input_event event{};
        event.type = EV_KEY;
        event.code = code;
        event.value = value;
        return matcher.match(event);
    };
    unsigned action = 0;
    for (int code : codes)
    {
        assert(allowed.count(code));
        assert(key(code, 1) == ++action);
        assert(!key(code, 2));
        assert(!key(code, 1));
        assert(!key(code, 0));
    }
    assert(!key(KEY_A, 1));
    for (auto alt : {KEY_LEFTALT, KEY_RIGHTALT})
    {
        assert(!key(alt, 1));
        assert(key(KEY_KP1, 1) == ++action);
        assert(!key(KEY_KP1, 0));
        assert(!key(alt, 0));
    }
    ++update.generation;
    update.count = 1;
    update.chords[0] = {KEY_F12};
    allowed.clear();
    assert(matcher.configure(update, allowed));
    assert(allowed == std::set<int>{KEY_F12});
    assert(!key(KEY_F1, 1));
    assert(key(KEY_F12, 1) == 1);
}
