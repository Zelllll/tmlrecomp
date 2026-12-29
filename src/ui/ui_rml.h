#pragma once

#include <cstdio>
#include <string>

// small RML pieces built in code
namespace recompui {
    inline std::string rml_escape(const std::string& text) {
        std::string out;
        for (char c : text) {
            out += c == '&' ? "&amp;" : c == '<' ? "&lt;" : c == '>' ? "&gt;" : std::string(1, c);
        }
        return out;
    }

    // same but keeping spaces, RmlUi drops text that's only whitespace
    inline std::string rml_text(const std::string& text) {
        std::string out;
        for (char c : text) {
            out += c == ' ' ? "&#160;" : rml_escape(std::string(1, c));
        }
        return out;
    }

    inline std::string to_dp(float value) {
        char buf[32];
        snprintf(buf, sizeof(buf), "%.2fdp", value);
        return buf;
    }

    inline std::string prompt_rml(const std::string& glyph, const std::string& label) {
        return "<span class=\"prompt-glyph\">" + rml_escape(glyph) + "</span> " + label;
    }
} // namespace recompui
