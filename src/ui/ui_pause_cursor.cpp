#include "ui_pause_view.h"

namespace pause_view {
    // follows the slot across sizes, fades out while the page turns
    void update_cursor(Rml::Element* target, bool visible, bool settled, float dp, float delta,
                       std::chrono::steady_clock::time_point now) {
        bool want = target != nullptr && visible && settled;
        easing::approach(ui.cursor_alpha, (want ? 1.0f : 0.0f), 0.04f, delta);
        if (!want && ui.cursor_alpha < 0.01f) {
            ui.cursor_alpha = 0.0f;
            ui.cursor_placed = false;
        }
        if (ui.cursor_alpha <= 0.0f || (target == nullptr && !ui.cursor_placed)) {
            ui.cursor->SetProperty("visibility", "hidden");
            return;
        }
        // its own opacity replaces the menu's, so the menu fade goes in too
        set_property(ui.cursor, "opacity", ui.cursor_opacity_value, std::to_string(ui.cursor_alpha * ui.fade_value));
        ui.cursor->SetProperty("visibility", "visible");

        // Relative to the cursor's window, not a page, since hidden pages are moved off to the side. While a page slides in
        // the cursor stays put and fades, then starts again on the new page's slot.
        if (target != nullptr && settled) {
            Rml::Vector2f offset = target->GetAbsoluteOffset(Rml::BoxArea::Border) -
                                   ui.cursor->GetParentNode()->GetAbsoluteOffset(Rml::BoxArea::Border);
            Rml::Vector2f slot_size = target->GetBox().GetSize(Rml::BoxArea::Border);
            if (!ui.cursor_placed || ui.fade_value < 0.05f) {
                ui.cursor_x = offset.x;
                ui.cursor_y = offset.y;
                ui.cursor_width = slot_size.x;
                ui.cursor_height = slot_size.y;
                ui.cursor_placed = true;
            } else {
                // a slot of a different size grows or shrinks on the way
                float follow = easing::follow(0.035f, delta);
                ui.cursor_x += (offset.x - ui.cursor_x) * follow;
                ui.cursor_y += (offset.y - ui.cursor_y) * follow;
                ui.cursor_width += (slot_size.x - ui.cursor_width) * follow;
                ui.cursor_height += (slot_size.y - ui.cursor_height) * follow;
            }
        }

        // the corners pulse together around the target, by transform so the page isn't laid out again
        double seconds = std::chrono::duration<double>(now.time_since_epoch()).count();
        float gap = (8.0f + 1.6f * static_cast<float>(std::sin(seconds * 4.0))) * dp;
        float side = 124.0f * dp;
        char transform[128];
        snprintf(transform, sizeof(transform), "translate(%.2fpx, %.2fpx) scale(%.4f, %.4f)",
                 ui.cursor_x + (ui.cursor_width - side) * 0.5f, ui.cursor_y + (ui.cursor_height - side) * 0.5f,
                 (ui.cursor_width + 2.0f * gap) / side, (ui.cursor_height + 2.0f * gap) / side);
        set_property(ui.cursor, "transform", ui.cursor_transform_value, transform);
    }
} // namespace pause_view
