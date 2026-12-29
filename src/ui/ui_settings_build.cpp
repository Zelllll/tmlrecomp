#include "ui_settings_view.h"

// Building the settings page.

namespace settings_view {

    // div with those settings_page.rcss classes, positioned by the style
    Rml::Element* make(Rml::ElementDocument* doc, Rml::Element* parent, const char* classes, const std::string& style,
                       const std::string& text) {
        Rml::ElementPtr el = doc->CreateElement("div");
        if (classes[0] != '\0') {
            el->SetClassNames(classes);
        }
        if (!style.empty()) {
            el->SetAttribute("style", style);
        }
        if (!text.empty()) {
            el->SetInnerRML(text);
        }
        return parent->AppendChild(std::move(el));
    }

    std::string abs_style(float left, float top, float width, float height) {
        return "position: absolute; left: " + to_dp(left) + "; top: " + to_dp(top) + "; width: " + to_dp(width) +
               "; height: " + to_dp(height) + ";";
    }

    Listener listener;

    View* find_view(int id) {
        for (auto& v : views) {
            if (v->id == id) {
                return v.get();
            }
        }
        return nullptr;
    }

    // tags an element so the listener knows its owner and what a click means
    void tag(Rml::Element* el, const View& view, const char* kind, int cat, int row, const std::string& act) {
        el->SetAttribute("sview", view.id);
        el->SetAttribute("skind", kind);
        el->SetAttribute("scat", cat);
        el->SetAttribute("srow", row);
        if (!act.empty()) {
            el->SetAttribute("act", act);
        }
    }

    // button with an arrow drawn in the middle, wide enough to hit easily
    Rml::Element* make_arrow(View& view, Rml::Element* parent, int cat, int row, float left, bool right,
                             Rml::Element*& triangle) {
        Rml::Element* hit = make(view.doc, parent, "", abs_style(left, 0, arrow_w_dp, row_dp));
        tag(hit, view, "row", cat, row, right ? "next" : "prev");
        hit->AddEventListener("click", &listener);
        hit->AddEventListener("mousemove", &listener);
        triangle = make(view.doc, hit, right ? "sv-arrow right" : "sv-arrow left", "");
        return hit;
    }

    void build_row(View& view, Category& cat, int cat_index, int row_index, Row& row) {
        Rml::ElementDocument* doc = view.doc;
        float right = view.width - side_dp;
        row.root = make(doc, cat.content, "", abs_style(0, 0, view.width, row_dp) + " pointer-events: auto;");
        tag(row.root, view, "row", cat_index, row_index);
        row.root->AddEventListener("mousemove", &listener);
        row.root->AddEventListener("click", &listener);
        row.root->AddEventListener("mousescroll", &listener);

        if (row.kind == Kind::Header) {
            row.label_el =
                make(doc, row.root, "sv-text sv-header", abs_style(side_dp, 0, 600.0f, row_dp), rml_escape(row.label));
            return;
        }
        row.label_el = make(doc, row.root, "sv-text sv-label", abs_style(side_dp + 6.0f, 0, 560.0f, row_dp),
                            rml_escape(row.label));

        if (row.kind == Kind::Choice && row.pills) {
            for (size_t i = 0; i < row.options.size(); i++) {
                float left = right - (row.options.size() - i) * pill_w_dp - (row.options.size() - i - 1) * 10.0f;
                row.pill_els[i] =
                    make(doc, row.root, "sv-text sv-pill", abs_style(left, 5.0f, pill_w_dp - 4.0f, 30.0f));
                tag(row.pill_els[i], view, "row", cat_index, row_index, "opt" + std::to_string(i));
                row.pill_els[i]->AddEventListener("click", &listener);
                row.pill_els[i]->AddEventListener("mousemove", &listener);
            }
        } else if (row.kind == Kind::Choice) {
            float value_left = right - arrow_w_dp - choice_w_dp;
            row.value = make(doc, row.root, "sv-text sv-value", abs_style(value_left, 0, choice_w_dp, row_dp));
            row.arrow_left =
                make_arrow(view, row.root, cat_index, row_index, value_left - arrow_w_dp, false, row.tri_left);
            row.arrow_right = make_arrow(view, row.root, cat_index, row_index, right - arrow_w_dp, true, row.tri_right);
        } else if (row.kind == Kind::Slider) {
            float value_left = right - value_w_dp;
            float bar_left = value_left - arrow_w_dp - bar_w_dp;
            row.bar = make(doc, row.root, "sv-bar", abs_style(bar_left, 15.0f, bar_w_dp - 6.0f, 8.0f));
            tag(row.bar, view, "row", cat_index, row_index, "bar");
            row.bar->AddEventListener("mousedown", &listener);
            row.bar->AddEventListener("mousescroll", &listener);
            row.fill = make(doc, row.bar, "sv-fill", "");
            row.value = make(doc, row.root, "sv-text sv-value number", abs_style(value_left, 0, value_w_dp, row_dp));
            row.arrow_left =
                make_arrow(view, row.root, cat_index, row_index, bar_left - arrow_w_dp, false, row.tri_left);
            row.arrow_right =
                make_arrow(view, row.root, cat_index, row_index, value_left - arrow_w_dp, true, row.tri_right);
        } else {
            float clear_left = right - clear_w_dp;
            float chip2_left = clear_left - 10.0f - chip_w_dp;
            float chip1_left = chip2_left - 10.0f - chip_w_dp;
            float lefts[slots_per_binding] = { chip1_left, chip2_left, clear_left };
            float widths[slots_per_binding] = { chip_w_dp, chip_w_dp, clear_w_dp };
            for (int i = 0; i < slots_per_binding; i++) {
                // the clear box only exists on the selected row
                row.slots[i] = make(doc, row.root, "sv-text sv-chip",
                                    abs_style(lefts[i], 5.0f, widths[i] - 4.0f, 30.0f) +
                                        (i == slots_per_binding - 1 ? " opacity: 0;" : ""));
                tag(row.slots[i], view, "row", cat_index, row_index, "slot" + std::to_string(i));
                row.slots[i]->AddEventListener("click", &listener);
                row.slots[i]->AddEventListener("mousemove", &listener);
            }
        }
    }

    void build_view(View& view, Rml::Element* parent, float width, float height) {
        Rml::ElementDocument* doc = parent->GetOwnerDocument();
        view.doc = doc;
        view.width = width;
        view.height = height;
        view.root = make(doc, parent, "", abs_style(0, 0, width, height) + " overflow: hidden;");
        tag(view.root, view, "root");
        view.root->AddEventListener("mousemove", &listener);

        add_game_rows(view.cats.emplace_back());
        add_control_rows(view.cats.emplace_back());
        add_sound_rows(view.cats.emplace_back());

        // category names, one button each
        float tabs_left = (width - static_cast<float>(view.cats.size()) * tab_w_dp) * 0.5f;
        view.tabs_left = tabs_left;
        for (size_t i = 0; i < view.cats.size(); i++) {
            Rml::Element* tab =
                make(doc, view.root, "sv-text sv-tab", abs_style(tabs_left + i * tab_w_dp, 0, tab_w_dp, tabs_dp),
                     rml_escape(view.cats[i].name));
            tag(tab, view, "tab", static_cast<int>(i));
            tab->AddEventListener("click", &listener);
            view.cats[i].tab = tab;
        }
        make(doc, view.root, "sv-rule", abs_style(side_dp, tabs_dp - 1.0f, width - 2.0f * side_dp, 0));
        view.underline = make(doc, view.root, "sv-underline", abs_style(0, tabs_dp - 4.0f, 120.0f, 0));

        Rml::Element* viewport = make(
            doc, view.root, "", abs_style(0, rows_top_dp, width, rows_dp) + " overflow: hidden; pointer-events: none;");
        viewport->AddEventListener("mousescroll", &listener);
        tag(viewport, view, "viewport");
        for (size_t c = 0; c < view.cats.size(); c++) {
            Category& cat = view.cats[c];
            cat.page = make(doc, viewport, "",
                            abs_style(0, 0, width, rows_dp) + " opacity: 0; display: none; pointer-events: none;");
            cat.content = make(doc, cat.page, "", abs_style(0, 0, width, rows_dp) + " pointer-events: none;");
            for (size_t r = 0; r < cat.rows.size(); r++) {
                build_row(view, cat, static_cast<int>(c), static_cast<int>(r), cat.rows[r]);
            }
        }

        // the highlight is a child of the rows so it scrolls with them
        view.cursor = make(doc, view.cats[0].content, "", abs_style(0, 0, width, row_dp) + " opacity: 0;");
        make(doc, view.cursor, "sv-cursor-box", abs_style(14.0f, 2.0f, width - 28.0f - 4.0f, row_dp - 8.0f));
        view.slot_cursor = make(doc, view.cursor, "sv-slot-cursor", "");

        // behind the row text
        Rml::Element* first_content = view.cats[0].content;
        first_content->InsertBefore(first_content->RemoveChild(view.cursor), first_content->GetFirstChild());

        view.scroll_bar =
            make(doc, view.root, "sv-scroll",
                 "position: absolute; left: " + to_dp(width - 11.0f) + "; top: " + to_dp(rows_top_dp + 6.0f) + ";");

        view.info = make(
            doc, view.root, "sv-text sv-info",
            abs_style(side_dp + 6.0f, foot_top_dp + 8.0f, width - 2.0f * side_dp - 2.0f * pill_w_dp - 40.0f, 30.0f));
        float pill_top = foot_top_dp + 6.0f;
        view.pill_a = make(doc, view.root, "sv-text sv-foot-pill",
                           abs_style(width - side_dp - 2.0f * pill_w_dp - 10.0f, pill_top, pill_w_dp - 4.0f, 30.0f) +
                               " display: none;");
        view.pill_b = make(doc, view.root, "sv-text sv-foot-pill",
                           abs_style(width - side_dp - pill_w_dp, pill_top, pill_w_dp - 4.0f, 30.0f));
        tag(view.pill_a, view, "pill", -1, -1, "confirm");
        tag(view.pill_b, view, "pill", -1, -1, "reset");
        for (Rml::Element* pill : { view.pill_a, view.pill_b }) {
            pill->AddEventListener("click", &listener);
        }
    }
} // namespace settings_view
