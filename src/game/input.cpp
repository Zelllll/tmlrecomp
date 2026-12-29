#include <array>
#include <atomic>
#include <bitset>
#include <cstdlib>
#include <mutex>

#ifdef _WIN32
#ifndef NOMINMAX
#define NOMINMAX
#endif
#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#include <windows.h>
#include <tlhelp32.h>
#endif

#include "ultramodern/ultramodern.hpp"
#include "recomp.h"
#include "recomp_input.h"
#include "tml_config.h"
#include "recomp_ui.h"
#include "SDL.h"
#include "promptfont.h"

constexpr float axis_threshold = 0.5f;

static struct {
    const Uint8* keys = nullptr;
    SDL_Keymod keymod = SDL_Keymod::KMOD_NONE;
    int numkeys = 0;
    std::atomic_int32_t mouse_wheel_pos = 0;
    // both guarded by cur_controllers_mutex: devices come and go on the event thread, the game polls them on its own
    std::mutex cur_controllers_mutex;
    std::vector<SDL_GameController*> cur_controllers{};
    std::unordered_map<SDL_JoystickID, SDL_GameController*> open_controllers;
} InputState;

std::atomic<recomp::InputDevice> scanning_device = recomp::InputDevice::COUNT;
std::atomic<recomp::InputField> scanned_input;

enum class InputType {
    None = 0, // zero, so default initialized InputFields are unbound
    Keyboard,
    Mouse,
    ControllerDigital,
    ControllerAnalog // Axis input_id values are the SDL value + 1
};

void set_scanned_input(recomp::InputField value) {
    scanning_device.store(recomp::InputDevice::COUNT);
    scanned_input.store(value);
}

recomp::InputField recomp::get_scanned_input() {
    recomp::InputField ret = scanned_input.load();
    scanned_input.store({});
    return ret;
}

void recomp::start_scanning_input(recomp::InputDevice device) {
    scanned_input.store({});
    scanning_device.store(device);
}

void recomp::stop_scanning_input() {
    scanning_device.store(recomp::InputDevice::COUNT);
}

void queue_if_enabled(SDL_Event* event) {
    if (!recomp::all_input_disabled()) {
        recompui::queue_event(*event);
    }
}

static std::atomic_bool cursor_enabled = true;

void recompui::set_cursor_visible(bool visible) {
    cursor_enabled.store(visible);
}

bool should_override_keystate(SDL_Scancode key, SDL_Keymod mod) {
    // Override Enter when Alt is held.
    if (key == SDL_Scancode::SDL_SCANCODE_RETURN) {
        if (mod & SDL_Keymod::KMOD_ALT) {
            return true;
        }
    }

    return false;
}

// The game only reads the controller once a frame, so a button tapped and released in between would be missed.
// Keep every press until the game has seen it.
static std::array<std::atomic_bool, SDL_NUM_SCANCODES> pressed_keys{};
static std::array<std::atomic_bool, SDL_CONTROLLER_BUTTON_MAX> pressed_buttons{};

// With background input off, pads do nothing while another window has the keyboard. SDL drops their presses then too,
// but only the ones it gets as events, so the game's reads check this as well.
static std::atomic_bool window_focused = true;

static bool pads_ignored() {
    return !window_focused && recomp::get_background_input_mode() == recomp::BackgroundInputMode::Off;
}

// last used device, so the HUD can show matching button prompts
static std::atomic<recomp::InputDevice> last_input_device{ recomp::InputDevice::Keyboard };

recomp::InputDevice recomp::get_last_input_device() {
    return last_input_device;
}

// Tools like BetterJoy and Steam Input show a virtual pad next to the real one, so every press comes in twice. Menus see
// one controller: a button counts as down while any pad holds it, an axis reads the pad pushing it furthest.
static std::unordered_map<SDL_JoystickID, std::bitset<SDL_CONTROLLER_BUTTON_MAX>> pad_buttons;
static std::unordered_map<SDL_JoystickID, std::array<Sint16, SDL_CONTROLLER_AXIS_MAX>> pad_axes;
static std::array<Sint16, SDL_CONTROLLER_AXIS_MAX> merged_axes{};

static bool other_pad_holds(SDL_JoystickID which, int button) {
    for (const auto& [id, held] : pad_buttons) {
        if (id != which && held[button]) {
            return true;
        }
    }
    return false;
}

// false when the event repeats what another pad already said, otherwise rewrites axis values to the merged one
static bool merge_pads(SDL_Event* event) {
    switch (event->type) {
        case SDL_CONTROLLERBUTTONDOWN:
        case SDL_CONTROLLERBUTTONUP: {
            int button = event->cbutton.button;
            if (button < 0 || button >= SDL_CONTROLLER_BUTTON_MAX) {
                return true;
            }
            pad_buttons[event->cbutton.which][button] = event->type == SDL_CONTROLLERBUTTONDOWN;
            return !other_pad_holds(event->cbutton.which, button);
        }
        case SDL_CONTROLLERAXISMOTION: {
            int axis = event->caxis.axis;
            if (axis < 0 || axis >= SDL_CONTROLLER_AXIS_MAX) {
                return true;
            }
            auto [it, added] = pad_axes.try_emplace(event->caxis.which);
            if (added) {
                it->second.fill(0);
            }
            it->second[axis] = event->caxis.value;
            Sint16 merged = 0;
            for (const auto& [id, values] : pad_axes) {
                if (std::abs(values[axis]) > std::abs(merged)) {
                    merged = values[axis];
                }
            }
            if (merged == merged_axes[axis]) {
                return false;
            }
            merged_axes[axis] = merged;
            event->caxis.value = merged;
            return true;
        }
        case SDL_CONTROLLERDEVICEREMOVED:
            pad_buttons.erase(event->cdevice.which);
            pad_axes.erase(event->cdevice.which);
            return true;
        default: return true;
    }
}

bool sdl_event_filter(void* userdata, SDL_Event* event) {
    if (!merge_pads(event)) {
        return false;
    }
    switch (event->type) {
        case SDL_EventType::SDL_KEYDOWN: {
            SDL_KeyboardEvent* keyevent = &event->key;

            // Skip repeated events when not in the menu
            if (!recompui::is_capturing_input() && event->key.repeat) {
                break;
            }

            if ((keyevent->keysym.scancode == SDL_Scancode::SDL_SCANCODE_RETURN &&
                 (keyevent->keysym.mod & SDL_Keymod::KMOD_ALT)) ||
                keyevent->keysym.scancode == SDL_Scancode::SDL_SCANCODE_F11) {
                recompui::toggle_fullscreen();
            }
            if (scanning_device != recomp::InputDevice::COUNT) {
                if (keyevent->keysym.scancode == SDL_Scancode::SDL_SCANCODE_ESCAPE) {
                    recomp::cancel_scanning_input();
                } else if (scanning_device == recomp::InputDevice::Keyboard) {
                    set_scanned_input({ (uint32_t)InputType::Keyboard, keyevent->keysym.scancode });
                }
            } else {
                if (!should_override_keystate(keyevent->keysym.scancode,
                                              static_cast<SDL_Keymod>(keyevent->keysym.mod))) {
                    if (!event->key.repeat && keyevent->keysym.scancode < SDL_NUM_SCANCODES) {
                        pressed_keys[keyevent->keysym.scancode] = true;
                        last_input_device = recomp::InputDevice::Keyboard;
                    }
                    queue_if_enabled(event);
                }
            }
        } break;
        case SDL_EventType::SDL_CONTROLLERDEVICEADDED: {
            SDL_ControllerDeviceEvent* controller_event = &event->cdevice;
            SDL_GameController* controller = SDL_GameControllerOpen(controller_event->which);
            printf("Controller added: %d\n", controller_event->which);
            if (controller != nullptr) {
                SDL_JoystickID instance_id = SDL_JoystickInstanceID(SDL_GameControllerGetJoystick(controller));
                printf("  Instance ID: %d\n", instance_id);
                std::lock_guard lock{ InputState.cur_controllers_mutex };
                InputState.open_controllers[instance_id] = controller;
            }
        } break;
        case SDL_EventType::SDL_CONTROLLERDEVICEREMOVED: {
            SDL_ControllerDeviceEvent* controller_event = &event->cdevice;
            printf("Controller removed: %d\n", controller_event->which);
            std::lock_guard lock{ InputState.cur_controllers_mutex };
            InputState.open_controllers.erase(controller_event->which);
        } break;
        case SDL_EventType::SDL_QUIT: {
            if (!ultramodern::is_game_started()) {
                ultramodern::quit();
                return true;
            }

            tml::open_quit_game_prompt();
            recompui::activate_mouse();
            break;
        }
        case SDL_EventType::SDL_MOUSEWHEEL: {
            SDL_MouseWheelEvent* wheel_event = &event->wheel;
            InputState.mouse_wheel_pos.fetch_add(wheel_event->y *
                                                 (wheel_event->direction == SDL_MOUSEWHEEL_FLIPPED ? -1 : 1));
        }
            queue_if_enabled(event);
            break;
        case SDL_EventType::SDL_CONTROLLERBUTTONDOWN:
            if (scanning_device != recomp::InputDevice::COUNT) {
                // Toggle Menu's button cancels binding a key. While binding the controller it's rejected as already used like any
                // other taken button, which also ends the binding and shows why.
                if (scanning_device == recomp::InputDevice::Keyboard) {
                    const recomp::InputField pressed{ (uint32_t)InputType::ControllerDigital, event->cbutton.button };
                    for (size_t i = 0; i < recomp::bindings_per_input; i++) {
                        if (recomp::get_input_binding(recomp::GameInput::TOGGLE_MENU, i,
                                                      recomp::InputDevice::Controller) == pressed) {
                            recomp::cancel_scanning_input();
                        }
                    }
                } else {
                    SDL_ControllerButtonEvent* button_event = &event->cbutton;
                    auto scanned_input_index = recomp::get_scanned_input_index();
                    if ((scanned_input_index == static_cast<int>(recomp::GameInput::TOGGLE_MENU) ||
                         scanned_input_index == static_cast<int>(recomp::GameInput::ACCEPT_MENU) ||
                         scanned_input_index == static_cast<int>(recomp::GameInput::APPLY_MENU)) &&
                        (button_event->button == SDL_GameControllerButton::SDL_CONTROLLER_BUTTON_DPAD_UP ||
                         button_event->button == SDL_GameControllerButton::SDL_CONTROLLER_BUTTON_DPAD_DOWN ||
                         button_event->button == SDL_GameControllerButton::SDL_CONTROLLER_BUTTON_DPAD_LEFT ||
                         button_event->button == SDL_GameControllerButton::SDL_CONTROLLER_BUTTON_DPAD_RIGHT)) {
                        break;
                    }

                    set_scanned_input({ (uint32_t)InputType::ControllerDigital, button_event->button });
                }
            } else {
                if (event->cbutton.button < SDL_CONTROLLER_BUTTON_MAX && !pads_ignored()) {
                    pressed_buttons[event->cbutton.button] = true;
                    last_input_device = recomp::InputDevice::Controller;
                }
                queue_if_enabled(event);
            }
            break;
        case SDL_EventType::SDL_CONTROLLERAXISMOTION:
            if (std::abs(event->caxis.value) > 16384) {
                last_input_device = recomp::InputDevice::Controller;
            }
            if (scanning_device == recomp::InputDevice::Controller) {
                auto scanned_input_index = recomp::get_scanned_input_index();
                if (scanned_input_index == static_cast<int>(recomp::GameInput::TOGGLE_MENU) ||
                    scanned_input_index == static_cast<int>(recomp::GameInput::ACCEPT_MENU) ||
                    scanned_input_index == static_cast<int>(recomp::GameInput::APPLY_MENU)) {
                    break;
                }

                SDL_ControllerAxisEvent* axis_event = &event->caxis;
                float axis_value = axis_event->value * (1 / 32768.0f);
                if (axis_value > axis_threshold) {
                    set_scanned_input({ (uint32_t)InputType::ControllerAnalog, axis_event->axis + 1 });
                } else if (axis_value < -axis_threshold) {
                    set_scanned_input({ (uint32_t)InputType::ControllerAnalog, -axis_event->axis - 1 });
                }
            } else {
                queue_if_enabled(event);
            }
            break;
        case SDL_EventType::SDL_CONTROLLERBUTTONUP:
            // Always queue button up events to avoid missing them during binding.
            recompui::queue_event(*event);
            break;
        case SDL_EventType::SDL_WINDOWEVENT:
            if (event->window.event == SDL_WINDOWEVENT_FOCUS_GAINED) {
                window_focused = true;
            } else if (event->window.event == SDL_WINDOWEVENT_FOCUS_LOST) {
                window_focused = false;
            }
            queue_if_enabled(event);
            break;
        default: queue_if_enabled(event); break;
    }
    return false;
}

#ifdef _WIN32
// BetterJoy turns Switch controllers into a virtual Xbox pad, and it can't set a controller up while SDL has it open.
// While BetterJoy runs SDL leaves Switch controllers to it. Checked every few seconds, since it may start after the game.
static void leave_switch_pads_to_betterjoy() {
    static Uint32 last_check = 0;
    static bool running = false;
    Uint32 now = SDL_GetTicks();
    if (last_check != 0 && now - last_check < 3000) {
        return;
    }
    last_check = now == 0 ? 1 : now;

    bool found = false;
    HANDLE snapshot = CreateToolhelp32Snapshot(TH32CS_SNAPPROCESS, 0);
    if (snapshot != INVALID_HANDLE_VALUE) {
        PROCESSENTRY32W entry{};
        entry.dwSize = sizeof(entry);
        for (BOOL ok = Process32FirstW(snapshot, &entry); ok && !found; ok = Process32NextW(snapshot, &entry)) {
            found = _wcsnicmp(entry.szExeFile, L"BetterJoy", 9) == 0;
        }
        CloseHandle(snapshot);
    }
    if (found != running) {
        running = found;
        SDL_SetHint(SDL_HINT_JOYSTICK_HIDAPI_SWITCH, found ? "0" : "1");
        SDL_SetHint(SDL_HINT_JOYSTICK_HIDAPI_JOY_CONS, found ? "0" : "1");
    }
}
#endif

void recomp::handle_events() {
    SDL_Event cur_event;
    static bool exited = false;

#ifdef _WIN32
    leave_switch_pads_to_betterjoy();
#endif

    // SDL starts with text input on, and with it on macOS shows the accent picker for a held letter key
    bool typing = recompui::frontend_typing();
    if (typing != (SDL_IsTextInputActive() == SDL_TRUE)) {
        if (typing) {
            SDL_StartTextInput();
        } else {
            SDL_StopTextInput();
        }
    }

    while (SDL_PollEvent(&cur_event) && !exited) {
        exited = sdl_event_filter(nullptr, &cur_event);
        SDL_ShowCursor(cursor_enabled ? SDL_ENABLE : SDL_DISABLE);
    }
}

constexpr SDL_GameControllerButton SDL_CONTROLLER_BUTTON_SOUTH = SDL_CONTROLLER_BUTTON_A;
constexpr SDL_GameControllerButton SDL_CONTROLLER_BUTTON_EAST = SDL_CONTROLLER_BUTTON_B;
constexpr SDL_GameControllerButton SDL_CONTROLLER_BUTTON_WEST = SDL_CONTROLLER_BUTTON_X;
constexpr SDL_GameControllerButton SDL_CONTROLLER_BUTTON_NORTH = SDL_CONTROLLER_BUTTON_Y;

const recomp::DefaultN64Mappings recomp::default_n64_keyboard_mappings = {
    .a = { { .input_type = (uint32_t)InputType::Keyboard, .input_id = SDL_SCANCODE_X } },
    .b = { { .input_type = (uint32_t)InputType::Keyboard, .input_id = SDL_SCANCODE_C } },
    .l = { { .input_type = (uint32_t)InputType::Keyboard, .input_id = SDL_SCANCODE_Q } },
    .r = { { .input_type = (uint32_t)InputType::Keyboard, .input_id = SDL_SCANCODE_E } },
    .z = { { .input_type = (uint32_t)InputType::Keyboard, .input_id = SDL_SCANCODE_SPACE } },
    .start = { { .input_type = (uint32_t)InputType::Keyboard, .input_id = SDL_SCANCODE_RETURN } },
    .c_left = { { .input_type = (uint32_t)InputType::Keyboard, .input_id = SDL_SCANCODE_A } },
    .c_right = { { .input_type = (uint32_t)InputType::Keyboard, .input_id = SDL_SCANCODE_D } },
    .c_up = { { .input_type = (uint32_t)InputType::Keyboard, .input_id = SDL_SCANCODE_W } },
    .c_down = { { .input_type = (uint32_t)InputType::Keyboard, .input_id = SDL_SCANCODE_S } },
    .analog_left = { { .input_type = (uint32_t)InputType::Keyboard, .input_id = SDL_SCANCODE_LEFT } },
    .analog_right = { { .input_type = (uint32_t)InputType::Keyboard, .input_id = SDL_SCANCODE_RIGHT } },
    .analog_up = { { .input_type = (uint32_t)InputType::Keyboard, .input_id = SDL_SCANCODE_UP } },
    .analog_down = { { .input_type = (uint32_t)InputType::Keyboard, .input_id = SDL_SCANCODE_DOWN } },
    .camera_up = { { .input_type = (uint32_t)InputType::Keyboard, .input_id = SDL_SCANCODE_I } },
    .camera_down = { { .input_type = (uint32_t)InputType::Keyboard, .input_id = SDL_SCANCODE_K } },
    .camera_left = { { .input_type = (uint32_t)InputType::Keyboard, .input_id = SDL_SCANCODE_J } },
    .camera_right = { { .input_type = (uint32_t)InputType::Keyboard, .input_id = SDL_SCANCODE_L } },
    .toggle_menu = { { .input_type = (uint32_t)InputType::Keyboard, .input_id = SDL_SCANCODE_ESCAPE } },
    .accept_menu = { { .input_type = (uint32_t)InputType::Keyboard, .input_id = SDL_SCANCODE_RETURN } },
    .apply_menu = { { .input_type = (uint32_t)InputType::Keyboard, .input_id = SDL_SCANCODE_F } }
};

const recomp::DefaultN64Mappings recomp::default_n64_controller_mappings = {
    .a = {
        {.input_type = (uint32_t)InputType::ControllerDigital, .input_id = SDL_CONTROLLER_BUTTON_SOUTH},
    },
    .b = {
        {.input_type = (uint32_t)InputType::ControllerDigital, .input_id = SDL_CONTROLLER_BUTTON_WEST},
    },
    .l = {
        {.input_type = (uint32_t)InputType::ControllerDigital, .input_id = SDL_CONTROLLER_BUTTON_LEFTSHOULDER},
    },
    .r = {
        {.input_type = (uint32_t)InputType::ControllerAnalog, .input_id = SDL_CONTROLLER_AXIS_TRIGGERRIGHT + 1},
    },
    .z = {
        {.input_type = (uint32_t)InputType::ControllerAnalog, .input_id = SDL_CONTROLLER_AXIS_TRIGGERLEFT + 1},
    },
    .start = {
        {.input_type = (uint32_t)InputType::ControllerDigital, .input_id = SDL_CONTROLLER_BUTTON_START},
    },
    .c_left = {
        {.input_type = (uint32_t)InputType::ControllerDigital, .input_id = SDL_CONTROLLER_BUTTON_DPAD_LEFT},
    },
    .c_right = {
        {.input_type = (uint32_t)InputType::ControllerDigital, .input_id = SDL_CONTROLLER_BUTTON_DPAD_RIGHT},
    },
    .c_up = {
        {.input_type = (uint32_t)InputType::ControllerDigital, .input_id = SDL_CONTROLLER_BUTTON_DPAD_UP},
    },
    .c_down = {
        {.input_type = (uint32_t)InputType::ControllerDigital, .input_id = SDL_CONTROLLER_BUTTON_DPAD_DOWN},
    },
    .analog_left = {
        {.input_type = (uint32_t)InputType::ControllerAnalog, .input_id = -(SDL_CONTROLLER_AXIS_LEFTX + 1)},
    },
    .analog_right = {
        {.input_type = (uint32_t)InputType::ControllerAnalog, .input_id = SDL_CONTROLLER_AXIS_LEFTX + 1},
    },
    .analog_up = {
        {.input_type = (uint32_t)InputType::ControllerAnalog, .input_id = -(SDL_CONTROLLER_AXIS_LEFTY + 1)},
    },
    .analog_down = {
        {.input_type = (uint32_t)InputType::ControllerAnalog, .input_id = SDL_CONTROLLER_AXIS_LEFTY + 1},
    },
    .camera_up = {
        {.input_type = (uint32_t)InputType::ControllerAnalog, .input_id = -(SDL_CONTROLLER_AXIS_RIGHTY + 1)},
    },
    .camera_down = {
        {.input_type = (uint32_t)InputType::ControllerAnalog, .input_id = SDL_CONTROLLER_AXIS_RIGHTY + 1},
    },
    .camera_left = {
        {.input_type = (uint32_t)InputType::ControllerAnalog, .input_id = -(SDL_CONTROLLER_AXIS_RIGHTX + 1)},
    },
    .camera_right = {
        {.input_type = (uint32_t)InputType::ControllerAnalog, .input_id = SDL_CONTROLLER_AXIS_RIGHTX + 1},
    },
    .toggle_menu = {
        {.input_type = (uint32_t)InputType::ControllerDigital, .input_id = SDL_CONTROLLER_BUTTON_BACK},
    },
    .accept_menu = {
        {.input_type = (uint32_t)InputType::ControllerDigital, .input_id = SDL_CONTROLLER_BUTTON_SOUTH},
    },
    .apply_menu = {
        {.input_type = (uint32_t)InputType::ControllerDigital, .input_id = SDL_CONTROLLER_BUTTON_NORTH},
    }
};

void recomp::poll_inputs() {
    InputState.keys = SDL_GetKeyboardState(&InputState.numkeys);
    InputState.keymod = SDL_GetModState();

    {
        std::lock_guard lock{ InputState.cur_controllers_mutex };
        InputState.cur_controllers.clear();

        if (!pads_ignored()) {
            for (const auto& [id, controller] : InputState.open_controllers) {
                InputState.cur_controllers.push_back(controller);
            }
        }
    }
}

ultramodern::input::connected_device_info_t recomp::get_connected_device_info(int controller_num) {
    switch (controller_num) {
        case 0:
            return ultramodern::input::connected_device_info_t{
                .connected_device = ultramodern::input::Device::Controller,
                .connected_pak = ultramodern::input::Pak::RumblePak,
            };
    }

    return ultramodern::input::connected_device_info_t{
        .connected_device = ultramodern::input::Device::None,
        .connected_pak = ultramodern::input::Pak::None,
    };
}

bool controller_button_state(int32_t input_id) {
    if (input_id >= 0 && input_id < SDL_GameControllerButton::SDL_CONTROLLER_BUTTON_MAX) {
        SDL_GameControllerButton button = (SDL_GameControllerButton)input_id;
        bool ret = false;
        {
            std::lock_guard lock{ InputState.cur_controllers_mutex };
            for (const auto& controller : InputState.cur_controllers) {
                ret |= SDL_GameControllerGetButton(controller, button);
            }
        }

        return ret;
    }
    return false;
}

float controller_axis_state(int32_t input_id) {
    if (abs(input_id) - 1 < SDL_GameControllerAxis::SDL_CONTROLLER_AXIS_MAX) {
        SDL_GameControllerAxis axis = (SDL_GameControllerAxis)(abs(input_id) - 1);
        bool negative_range = input_id < 0;
        float ret = 0.0f;

        {
            std::lock_guard lock{ InputState.cur_controllers_mutex };
            for (const auto& controller : InputState.cur_controllers) {
                float cur_val = SDL_GameControllerGetAxis(controller, axis) * (1 / 32768.0f);
                if (negative_range) {
                    cur_val = -cur_val;
                }

                // the strongest pad, a virtual copy of the same pad mustn't double the tilt
                ret = std::max(ret, std::clamp(cur_val, 0.0f, 1.0f));
            }
        }

        return ret;
    }
    return false;
}

float recomp::get_input_analog(const recomp::InputField& field) {
    switch ((InputType)field.input_type) {
        case InputType::Keyboard:
            if (InputState.keys && field.input_id >= 0 && field.input_id < InputState.numkeys) {
                if (should_override_keystate(static_cast<SDL_Scancode>(field.input_id), InputState.keymod)) {
                    return 0.0f;
                }
                return InputState.keys[field.input_id] ? 1.0f : 0.0f;
            }
            return 0.0f;
        case InputType::ControllerDigital: return controller_button_state(field.input_id) ? 1.0f : 0.0f;
        case InputType::ControllerAnalog: return controller_axis_state(field.input_id);
        case InputType::Mouse:
            // TODO mouse support
            return 0.0f;
        case InputType::None: return false;
    }
}

float recomp::get_input_analog(const std::span<const recomp::InputField> fields) {
    float ret = 0.0f;
    for (const auto& field : fields) {
        ret += get_input_analog(field);
    }
    return std::clamp(ret, 0.0f, 1.0f);
}

bool recomp::get_input_digital(const recomp::InputField& field) {
    switch ((InputType)field.input_type) {
        case InputType::Keyboard:
            if (InputState.keys && field.input_id >= 0 && field.input_id < InputState.numkeys) {
                if (should_override_keystate(static_cast<SDL_Scancode>(field.input_id), InputState.keymod)) {
                    return false;
                }
                return InputState.keys[field.input_id] != 0;
            }
            return false;
        case InputType::ControllerDigital: return controller_button_state(field.input_id);
        case InputType::ControllerAnalog:
            // TODO adjustable threshold
            return controller_axis_state(field.input_id) >= axis_threshold;
        case InputType::Mouse:
            // TODO mouse support
            return false;
        case InputType::None: return false;
    }
}

// whether any of these was pressed since the last check
bool recomp::get_input_pressed(const std::span<const recomp::InputField> fields) {
    bool ret = false;
    for (const auto& field : fields) {
        switch ((InputType)field.input_type) {
            case InputType::Keyboard:
                if (field.input_id >= 0 && field.input_id < SDL_NUM_SCANCODES) {
                    ret |= pressed_keys[field.input_id].exchange(false);
                }
                break;
            case InputType::ControllerDigital:
                if (field.input_id >= 0 && field.input_id < SDL_CONTROLLER_BUTTON_MAX) {
                    ret |= pressed_buttons[field.input_id].exchange(false);
                }
                break;
            default: break;
        }
    }
    return ret;
}

void recomp::clear_input_pressed() {
    for (auto& pressed : pressed_keys) {
        pressed = false;
    }
    for (auto& pressed : pressed_buttons) {
        pressed = false;
    }
}

bool recomp::get_input_digital(const std::span<const recomp::InputField> fields) {
    bool ret = 0;
    for (const auto& field : fields) {
        ret |= get_input_digital(field);
    }
    return ret;
}

void recomp::apply_joystick_deadzone(float x_in, float y_in, float* x_out, float* y_out) {
    float joystick_deadzone = (float)recomp::get_joystick_deadzone() / 100.0f;

    if (fabsf(x_in) < joystick_deadzone) {
        x_in = 0.0f;
    } else {
        if (x_in > 0.0f) {
            x_in -= joystick_deadzone;
        } else {
            x_in += joystick_deadzone;
        }

        x_in /= (1.0f - joystick_deadzone);
    }

    if (fabsf(y_in) < joystick_deadzone) {
        y_in = 0.0f;
    } else {
        if (y_in > 0.0f) {
            y_in -= joystick_deadzone;
        } else {
            y_in += joystick_deadzone;
        }

        y_in /= (1.0f - joystick_deadzone);
    }

    *x_out = x_in;
    *y_out = y_in;
}

bool recomp::game_input_disabled() {
    // Disable input if any menu that blocks input is open.
    return recompui::is_capturing_input();
}

bool recomp::all_input_disabled() {
    // Disable all input if an input is being polled.
    return scanning_device != recomp::InputDevice::COUNT;
}

std::string controller_button_to_string(SDL_GameControllerButton button) {
    switch (button) {
        case SDL_GameControllerButton::SDL_CONTROLLER_BUTTON_A: return PF_GAMEPAD_A;
        case SDL_GameControllerButton::SDL_CONTROLLER_BUTTON_B: return PF_GAMEPAD_B;
        case SDL_GameControllerButton::SDL_CONTROLLER_BUTTON_X: return PF_GAMEPAD_X;
        case SDL_GameControllerButton::SDL_CONTROLLER_BUTTON_Y: return PF_GAMEPAD_Y;
        case SDL_GameControllerButton::SDL_CONTROLLER_BUTTON_BACK: return PF_XBOX_VIEW;
        case SDL_GameControllerButton::SDL_CONTROLLER_BUTTON_GUIDE: return PF_GAMEPAD_HOME;
        case SDL_GameControllerButton::SDL_CONTROLLER_BUTTON_START: return PF_XBOX_MENU;
        case SDL_GameControllerButton::SDL_CONTROLLER_BUTTON_LEFTSTICK: return PF_ANALOG_L_CLICK;
        case SDL_GameControllerButton::SDL_CONTROLLER_BUTTON_RIGHTSTICK: return PF_ANALOG_R_CLICK;
        case SDL_GameControllerButton::SDL_CONTROLLER_BUTTON_LEFTSHOULDER: return PF_XBOX_LEFT_SHOULDER;
        case SDL_GameControllerButton::SDL_CONTROLLER_BUTTON_RIGHTSHOULDER: return PF_XBOX_RIGHT_SHOULDER;
        case SDL_GameControllerButton::SDL_CONTROLLER_BUTTON_DPAD_UP: return PF_DPAD_UP;
        case SDL_GameControllerButton::SDL_CONTROLLER_BUTTON_DPAD_DOWN: return PF_DPAD_DOWN;
        case SDL_GameControllerButton::SDL_CONTROLLER_BUTTON_DPAD_LEFT: return PF_DPAD_LEFT;
        case SDL_GameControllerButton::SDL_CONTROLLER_BUTTON_DPAD_RIGHT: return PF_DPAD_RIGHT;
        case SDL_GameControllerButton::SDL_CONTROLLER_BUTTON_TOUCHPAD: return PF_SONY_TOUCHPAD;
        default: return "Button " + std::to_string(button);
    }
}

std::unordered_map<SDL_Scancode, std::string> scancode_codepoints{
    { SDL_SCANCODE_LEFT, PF_KEYBOARD_LEFT },
    // promptfont has UP and RIGHT swapped
    { SDL_SCANCODE_UP, PF_KEYBOARD_RIGHT },
    { SDL_SCANCODE_RIGHT, PF_KEYBOARD_UP },
    { SDL_SCANCODE_DOWN, PF_KEYBOARD_DOWN },
    { SDL_SCANCODE_A, PF_KEYBOARD_A },
    { SDL_SCANCODE_B, PF_KEYBOARD_B },
    { SDL_SCANCODE_C, PF_KEYBOARD_C },
    { SDL_SCANCODE_D, PF_KEYBOARD_D },
    { SDL_SCANCODE_E, PF_KEYBOARD_E },
    { SDL_SCANCODE_F, PF_KEYBOARD_F },
    { SDL_SCANCODE_G, PF_KEYBOARD_G },
    { SDL_SCANCODE_H, PF_KEYBOARD_H },
    { SDL_SCANCODE_I, PF_KEYBOARD_I },
    { SDL_SCANCODE_J, PF_KEYBOARD_J },
    { SDL_SCANCODE_K, PF_KEYBOARD_K },
    { SDL_SCANCODE_L, PF_KEYBOARD_L },
    { SDL_SCANCODE_M, PF_KEYBOARD_M },
    { SDL_SCANCODE_N, PF_KEYBOARD_N },
    { SDL_SCANCODE_O, PF_KEYBOARD_O },
    { SDL_SCANCODE_P, PF_KEYBOARD_P },
    { SDL_SCANCODE_Q, PF_KEYBOARD_Q },
    { SDL_SCANCODE_R, PF_KEYBOARD_R },
    { SDL_SCANCODE_S, PF_KEYBOARD_S },
    { SDL_SCANCODE_T, PF_KEYBOARD_T },
    { SDL_SCANCODE_U, PF_KEYBOARD_U },
    { SDL_SCANCODE_V, PF_KEYBOARD_V },
    { SDL_SCANCODE_W, PF_KEYBOARD_W },
    { SDL_SCANCODE_X, PF_KEYBOARD_X },
    { SDL_SCANCODE_Y, PF_KEYBOARD_Y },
    { SDL_SCANCODE_Z, PF_KEYBOARD_Z },
    { SDL_SCANCODE_0, PF_KEYBOARD_0 },
    { SDL_SCANCODE_1, PF_KEYBOARD_1 },
    { SDL_SCANCODE_2, PF_KEYBOARD_2 },
    { SDL_SCANCODE_3, PF_KEYBOARD_3 },
    { SDL_SCANCODE_4, PF_KEYBOARD_4 },
    { SDL_SCANCODE_5, PF_KEYBOARD_5 },
    { SDL_SCANCODE_6, PF_KEYBOARD_6 },
    { SDL_SCANCODE_7, PF_KEYBOARD_7 },
    { SDL_SCANCODE_8, PF_KEYBOARD_8 },
    { SDL_SCANCODE_9, PF_KEYBOARD_9 },
    { SDL_SCANCODE_ESCAPE, PF_KEYBOARD_ESCAPE },
    { SDL_SCANCODE_F1, PF_KEYBOARD_F1 },
    { SDL_SCANCODE_F2, PF_KEYBOARD_F2 },
    { SDL_SCANCODE_F3, PF_KEYBOARD_F3 },
    { SDL_SCANCODE_F4, PF_KEYBOARD_F4 },
    { SDL_SCANCODE_F5, PF_KEYBOARD_F5 },
    { SDL_SCANCODE_F6, PF_KEYBOARD_F6 },
    { SDL_SCANCODE_F7, PF_KEYBOARD_F7 },
    { SDL_SCANCODE_F8, PF_KEYBOARD_F8 },
    { SDL_SCANCODE_F9, PF_KEYBOARD_F9 },
    { SDL_SCANCODE_F10, PF_KEYBOARD_F10 },
    { SDL_SCANCODE_F11, PF_KEYBOARD_F11 },
    { SDL_SCANCODE_F12, PF_KEYBOARD_F12 },
    { SDL_SCANCODE_PRINTSCREEN, PF_KEYBOARD_PRINT_SCREEN },
    { SDL_SCANCODE_SCROLLLOCK, PF_KEYBOARD_SCROLL_LOCK },
    { SDL_SCANCODE_PAUSE, PF_KEYBOARD_PAUSE },
    { SDL_SCANCODE_INSERT, PF_KEYBOARD_INSERT },
    { SDL_SCANCODE_HOME, PF_KEYBOARD_HOME },
    { SDL_SCANCODE_PAGEUP, PF_KEYBOARD_PAGE_UP },
    { SDL_SCANCODE_DELETE, PF_KEYBOARD_DELETE },
    { SDL_SCANCODE_END, PF_KEYBOARD_END },
    { SDL_SCANCODE_PAGEDOWN, PF_KEYBOARD_PAGE_DOWN },
    { SDL_SCANCODE_SPACE, PF_KEYBOARD_SPACE },
    { SDL_SCANCODE_BACKSPACE, PF_KEYBOARD_BACKSPACE },
    { SDL_SCANCODE_TAB, PF_KEYBOARD_TAB },
    { SDL_SCANCODE_RETURN, PF_KEYBOARD_ENTER },
    { SDL_SCANCODE_CAPSLOCK, PF_KEYBOARD_CAPS },
    { SDL_SCANCODE_NUMLOCKCLEAR, PF_KEYBOARD_NUM_LOCK },
    { SDL_SCANCODE_LSHIFT, "L" PF_KEYBOARD_SHIFT },
    { SDL_SCANCODE_RSHIFT, "R" PF_KEYBOARD_SHIFT },
};

std::string keyboard_input_to_string(SDL_Scancode key) {
    if (scancode_codepoints.find(key) != scancode_codepoints.end()) {
        return scancode_codepoints[key];
    }
    return std::to_string(key);
}

std::string controller_axis_to_string(int axis) {
    bool positive = axis > 0;
    SDL_GameControllerAxis actual_axis = SDL_GameControllerAxis(abs(axis) - 1);
    switch (actual_axis) {
        case SDL_GameControllerAxis::SDL_CONTROLLER_AXIS_LEFTX: return positive ? "\u21C0" : "\u21BC";
        case SDL_GameControllerAxis::SDL_CONTROLLER_AXIS_LEFTY: return positive ? "\u21C2" : "\u21BE";
        case SDL_GameControllerAxis::SDL_CONTROLLER_AXIS_RIGHTX: return positive ? "\u21C1" : "\u21BD";
        case SDL_GameControllerAxis::SDL_CONTROLLER_AXIS_RIGHTY: return positive ? "\u21C3" : "\u21BF";
        case SDL_GameControllerAxis::SDL_CONTROLLER_AXIS_TRIGGERLEFT: return positive ? "\u2196" : "\u21DC";
        case SDL_GameControllerAxis::SDL_CONTROLLER_AXIS_TRIGGERRIGHT: return positive ? "\u2197" : "\u21DD";
        default: return "Axis " + std::to_string(actual_axis) + (positive ? '+' : '-');
    }
}

std::string recomp::InputField::to_string() const {
    switch ((InputType)input_type) {
        case InputType::None: return "";
        case InputType::ControllerDigital: return controller_button_to_string((SDL_GameControllerButton)input_id);
        case InputType::ControllerAnalog: return controller_axis_to_string(input_id);
        case InputType::Keyboard: return keyboard_input_to_string((SDL_Scancode)input_id);
        default: return std::to_string(input_type) + "," + std::to_string(input_id);
    }
}
