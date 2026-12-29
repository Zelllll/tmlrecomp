#include "ui_launcher_view.h"

// Selection movement on the front end screens.

namespace launcher_view {

    bool state_changed(const recompui::FrontendState& a, const recompui::FrontendState& b) {
        if (a.ready != b.ready || a.loading != b.loading) {
            return true;
        }
        for (int i = 0; i < 3; i++) {
            const recompui::FrontendFile& x = a.files[i];
            const recompui::FrontendFile& y = b.files[i];
            if (x.occupied != y.occupied || !std::equal(std::begin(x.name), std::end(x.name), std::begin(y.name)) ||
                x.health_capacity != y.health_capacity || x.health != y.health || x.deaths != y.deaths ||
                x.rupees != y.rupees || x.scene != y.scene) {
                return true;
            }
        }
        return false;
    }

    // element position inside the content, which the cursor is also in
    Rect rect_of(Rml::Element* element) {
        Rml::Vector2f origin = fe.content->GetAbsoluteOffset(Rml::BoxArea::Border);
        Rml::Vector2f at = element->GetAbsoluteOffset(Rml::BoxArea::Border) - origin;
        Rml::Vector2f size = element->GetBox().GetSize(Rml::BoxArea::Border);
        return { at.x, at.y, size.x, size.y };
    }

    // nearest item in the pushed direction, by screen position. Wraps around past the end of a column or row.
    int neighbor(Move move) {
        // File commands are horizontal. Preserve wheel and vertical stick navigation there.
        if (fe.screen == Screen::FileMenu || fe.screen == Screen::EraseConfirm) {
            if (move == Move::Up)
                move = Move::Left;
            if (move == Move::Down)
                move = Move::Right;
        }
        Rect from = rect_of(fe.sel_els[fe.sel]);
        float cx = from.x + from.w * 0.5f;
        float cy = from.y + from.h * 0.5f;
        bool vertical = move == Move::Up || move == Move::Down;
        int best = -1;
        int wrap = -1;
        float best_score = 0.0f;
        float wrap_score = 0.0f;
        for (int i = 0; i < static_cast<int>(fe.sel_els.size()); i++) {
            if (i == fe.sel || !fe.sels[i].enabled) {
                continue;
            }
            Rect r = rect_of(fe.sel_els[i]);
            float dx = r.x + r.w * 0.5f - cx;
            float dy = r.y + r.h * 0.5f - cy;
            float along = move == Move::Up ? -dy : move == Move::Down ? dy : move == Move::Left ? -dx : dx;
            float across = vertical ? std::abs(dx) : std::abs(dy);
            // left and right stay in the row
            if (!vertical && across > from.h * 0.5f) {
                continue;
            }
            if (along > 1.0f) {
                float score = along + across * 2.0f;
                if (best < 0 || score < best_score) {
                    best = i;
                    best_score = score;
                }
            } else if (along < -1.0f) {
                // the far end of the same column or row
                float score = across * 4.0f + along;
                if (wrap < 0 || score < wrap_score) {
                    wrap = i;
                    wrap_score = score;
                }
            }
        }
        return best >= 0 ? best : wrap;
    }

    // disabled items can't be selected
    void fix_selection() {
        int count = static_cast<int>(fe.sels.size());
        fe.sel = std::clamp(fe.sel, 0, std::max(0, count - 1));
        if (count > 0 && !fe.sels[fe.sel].enabled) {
            for (int i = 0; i < count; i++) {
                if (fe.sels[i].enabled) {
                    fe.sel = i;
                    break;
                }
            }
        }
    }

    // Each corner is the quarter of the image at that corner, as much of it as fits before the opposite one
    void fit_corners(float width, float height) {
        if (std::abs(width - fe.cursor_fit[0]) < 0.05f && std::abs(height - fe.cursor_fit[1]) < 0.05f) {
            return;
        }
        fe.cursor_fit[0] = width;
        fe.cursor_fit[1] = height;
        float scale = fe.cursor_small ? 0.5f : 1.0f;
        float dp = fe.doc->GetContext()->GetDensityIndependentPixelRatio() * scale;
        float outset = focus_outset_dp * dp;
        float w = width * 0.5f + outset;
        float h = height * 0.5f + outset;
        float px_w = std::min(w / dp * focus_px_per_dp, focus_px_w * 0.5f);
        float px_h = std::min(h / dp * focus_px_per_dp, focus_px_h * 0.5f);
        for (int i = 0; i < 4; i++) {
            bool right = i % 2 == 1;
            bool bottom = i >= 2;
            Rml::Element* corner = fe.corners[i];
            char rect[64];
            snprintf(rect, sizeof(rect), "%.2f %.2f %.2f %.2f", right ? focus_px_w - px_w : 0.0f,
                     bottom ? focus_px_h - px_h : 0.0f, px_w, px_h);
            corner->SetAttribute("rect", rect);
            corner->SetProperty(right ? "right" : "left", std::to_string(-outset) + "px");
            corner->SetProperty(bottom ? "bottom" : "top", std::to_string(-outset) + "px");
            corner->SetProperty("width", std::to_string(w) + "px");
            corner->SetProperty("height", std::to_string(h) + "px");
        }
    }

    // context is open. Moves come from keys and stick, the cursor glides to the selection
    void update_selection(float dt) {
        if (fe.layout_dirty || !fe.moves.empty()) {
            fe.doc->UpdateDocument();
            fe.layout_dirty = false;
        }
        bool any = !fe.sel_els.empty() && fe.sel_els.size() == fe.sels.size();
        while (!fe.moves.empty()) {
            Move move = fe.moves.front();
            fe.moves.pop_front();
            if (!any) {
                continue;
            }
            int next = neighbor(move);
            if (next >= 0 && next != fe.sel) {
                fe.sel = next;
                recompui::play_ui_sound(recompui::UiSound::Move);
            }
        }
        if (!any) {
            fe.cursor->SetClass("shown", false);
            fe.cursor_snap = true;
            return;
        }
        fix_selection();
        for (int i = 0; i < static_cast<int>(fe.sel_els.size()); i++) {
            bool on = i == fe.sel;
            if (fe.sel_els[i]->IsClassSet("on") != on) {
                fe.sel_els[i]->SetClass("on", on);
            }
        }

        // everything on the file screens gets the corners, the title's choices only light up
        Rml::Element* picked = fe.sel_els[fe.sel];
        bool card = picked->IsClassSet("card");
        bool corners = card || picked->IsClassSet("command") || picked->IsClassSet("key");
        fe.cursor->SetClass("shown", corners);
        if (!corners) {
            fe.cursor_snap = true;
            return;
        }
        if (fe.cursor_small == card) {
            fe.cursor_small = !card;
            fe.cursor_fit[0] = 0.0f;
            fe.cursor_snap = true;
        }
        Rect target = rect_of(picked);
        float rect[4] = { target.x, target.y, target.w, target.h };
        float k = fe.cursor_snap ? 1.0f : easing::follow(cursor_tau, dt);
        bool moved = fe.cursor_snap;
        for (int i = 0; i < 4; i++) {
            float next = fe.cursor_rect[i] + (rect[i] - fe.cursor_rect[i]) * k;
            moved = moved || std::abs(next - fe.cursor_rect[i]) > 0.05f;
            fe.cursor_rect[i] = next;
        }
        fe.cursor_snap = false;
        if (moved) {
            char transform[64];
            snprintf(transform, sizeof(transform), "translate(%.2fpx, %.2fpx)", fe.cursor_rect[0], fe.cursor_rect[1]);
            fe.cursor->SetProperty("transform", transform);
            fe.cursor->SetProperty("width", std::to_string(fe.cursor_rect[2]) + "px");
            fe.cursor->SetProperty("height", std::to_string(fe.cursor_rect[3]) + "px");
            fit_corners(fe.cursor_rect[2], fe.cursor_rect[3]);
        }
    }
} // namespace launcher_view
