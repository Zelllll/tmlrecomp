#pragma once

#include <optional>
#include <string>

#include "SDL.h"

namespace Rml {
    class Element;
}

namespace recomp {
    enum class GameInput;
}

// Settings screen. One component, drawn inside the pause menu's third page and as an overlay over the title screen
// and the game (Escape). It has its own cursor and navigation so it looks and works the same in both places, the
// host only forwards input.
namespace recompui {
    enum class SettingsAction {
        Up,
        Down,
        Left,
        Right,
        Accept,
        Back,
        PrevTab,
        NextTab,
        Reset,
    };

    enum class MenuKey;
    // what a key does on a settings page, same in the pause menu and the overlay
    std::optional<SettingsAction> settings_action(MenuKey key);

    enum class UiSound {
        Move,
        Accept,
        Back,
        Page,
        Error,
        ScrollLeft,
        ScrollRight,
    };

    // builds the settings page into parent, an element of the open context, at a fixed size in dp
    void settings_build(Rml::Element* parent, float width_dp, float height_dp);
    // page was just opened, goes back to the first category and refreshes every value
    void settings_enter();
    // every frame while visible, with its context open, and the opacity the host has faded it to
    void settings_update(float dt_seconds, float alpha);
    // returns whether the action was used. An unused Back means the host closes the page
    bool settings_handle(SettingsAction action);
    // page is being left, deferred changes (graphics) apply now
    void settings_leave();
    // waiting for a key to bind, hosts must not use any input themselves meanwhile
    bool settings_recording_input();

    // Prompts for a settings page, in the pause menu or the overlay. Bindings can put something else ahead of an action
    // on its usual button, so these are the ones that really do it.
    std::string settings_glyph(SettingsAction action, bool pause_menu);

    // overlay over the title screen and the game
    void open_settings();
    void close_settings();
    bool settings_open();
    // called by the UI loop: feeds the overlay keyboard and controller input, returns whether it took it
    bool settings_overlay_event(const SDL_Event& event);
    void init_settings();
    void update_settings_overlay();

    // UI sound, played by the game on its next frame (patches/ui_sound.c)
    void play_ui_sound(UiSound sound);
} // namespace recompui
