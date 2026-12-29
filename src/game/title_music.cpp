#include <algorithm>
#include <atomic>
#include <cmath>
#include <cstdio>
#include <cstring>
#include <fstream>
#include <span>
#include <vector>

#include "librecomp/game.hpp"
#include "librecomp/helpers.hpp"
#include "recomp.h"
#include "tml_game.h"
#include "tml_support.h"

// Title music: Zerovolt0v's file select theme (assets/music/title_theme.wav), mixed into the game's audio output. The
// title still starts the file select sequence, pointed at a silent one appended to the ROM (patches/frontend.c), so
// the music player keeps its fades, the music volume and the dialog freeze, and the recording follows that player
// (patches/sound.c reports it every frame).

namespace {
    // loops forever doing nothing: delay 127, jump to the start
    constexpr uint8_t silent_seq[16] = { 0xFD, 0x7F, 0xFB, 0x00, 0x00 };

    uint32_t silent_rom_addr = 0;
    uint32_t silent_size = 0;

    struct Recording {
        std::vector<int16_t> frames; // interleaved left and right
        uint32_t rate = 0;
        size_t loop_start = 0;
        size_t loop_end = 0; // one past the last frame of the loop
    } recording;

    // set by the game every frame, read by the audio thread
    std::atomic<bool> playing = false;
    std::atomic<bool> held = false;
    std::atomic<float> target_gain = 0.0f;

    constexpr float recording_level = 0.708f; // -3 dB

    // audio thread only
    double position = 0.0;
    float gain = 0.0f;
    bool was_playing = false;

    uint32_t read_u16le(const uint8_t* p) {
        return uint32_t(p[0]) | (uint32_t(p[1]) << 8);
    }

    uint32_t read_u32le(const uint8_t* p) {
        return read_u16le(p) | (read_u16le(p + 2) << 16);
    }

    // 16-bit stereo PCM, looped by its smpl chunk if it has one, or from the start
    bool load_recording(const std::filesystem::path& path) {
        std::ifstream file{ path, std::ios::binary };
        std::vector<uint8_t> wav{ std::istreambuf_iterator<char>(file), std::istreambuf_iterator<char>() };
        if (wav.size() < 12 || memcmp(wav.data(), "RIFF", 4) != 0 || memcmp(wav.data() + 8, "WAVE", 4) != 0) {
            return false;
        }

        const uint8_t* data = nullptr;
        size_t data_size = 0;
        bool stereo16 = false;
        bool looped = false;
        size_t loop_start = 0;
        size_t loop_last = 0;
        for (size_t at = 12; at + 8 <= wav.size();) {
            const uint8_t* chunk = wav.data() + at;
            size_t size = std::min<size_t>(read_u32le(chunk + 4), wav.size() - at - 8);
            const uint8_t* body = chunk + 8;
            if (memcmp(chunk, "fmt ", 4) == 0 && size >= 16) {
                stereo16 = read_u16le(body) == 1 && read_u16le(body + 2) == 2 && read_u16le(body + 14) == 16;
                recording.rate = read_u32le(body + 4);
            } else if (memcmp(chunk, "data", 4) == 0) {
                data = body;
                data_size = size;
            } else if (memcmp(chunk, "smpl", 4) == 0 && size >= 60 && read_u32le(body + 28) > 0) {
                looped = true;
                loop_start = read_u32le(body + 36 + 8);
                loop_last = read_u32le(body + 36 + 12);
            }
            at += 8 + size + (size & 1);
        }
        if (!stereo16 || data == nullptr || recording.rate == 0) {
            return false;
        }

        size_t count = data_size / 4;
        recording.frames.resize(count * 2);
        for (size_t i = 0; i < count * 2; i++) {
            recording.frames[i] = static_cast<int16_t>(read_u16le(data + i * 2));
        }
        recording.loop_start = 0;
        recording.loop_end = count;
        if (looped && loop_start < loop_last && loop_last < count) {
            recording.loop_start = loop_start;
            recording.loop_end = loop_last + 1;
        }
        return count > 0;
    }
} // namespace

void tml::add_title_music() {
    if (!load_recording(tml::get_asset_path("music/title_theme.wav"))) {
        fprintf(stderr, "title music: couldn't load music/title_theme.wav\n");
        return;
    }

    // the silent sequence, appended to the ROM, aligned for audio DMA
    std::span<const uint8_t> rom = recomp::get_rom();
    std::vector<uint8_t> grown(rom.begin(), rom.end());
    grown.resize((grown.size() + 0xF) & ~size_t{ 0xF }, 0);
    silent_rom_addr = static_cast<uint32_t>(grown.size());
    silent_size = sizeof(silent_seq);
    grown.insert(grown.end(), std::begin(silent_seq), std::end(silent_seq));
    recomp::set_rom_contents(std::move(grown));
}

void tml::mix_title_music(float* out, size_t frame_count, uint32_t output_rate) {
    bool play = playing.load() && !recording.frames.empty();
    if (play && !was_playing) {
        position = 0.0;
        gain = 0.0f;
    }
    was_playing = play;
    if (!play) {
        return;
    }

    // held by a dialog: fade out quickly, then wait where it is
    float target = held.load() ? 0.0f : target_gain.load();
    if (target == 0.0f && gain < 0.0005f) {
        gain = 0.0f;
        return;
    }
    // the game reports 20 times a second, so its fades come in steps; smooth them over about 20 ms
    float smoothing = 1.0f - std::exp(-1.0f / (0.02f * output_rate));
    double step = double(recording.rate) / output_rate;
    const int16_t* frames = recording.frames.data();
    double loop_length = double(recording.loop_end - recording.loop_start);

    for (size_t i = 0; i < frame_count; i++) {
        gain += (target - gain) * smoothing;

        size_t a = static_cast<size_t>(position);
        size_t b = a + 1 < recording.loop_end ? a + 1 : recording.loop_start;
        float t = static_cast<float>(position - a);
        float left = frames[a * 2] + (frames[b * 2] - frames[a * 2]) * t;
        float right = frames[a * 2 + 1] + (frames[b * 2 + 1] - frames[a * 2 + 1]) * t;
        out[i * 2] += left * (1.0f / 32768.0f) * gain;
        out[i * 2 + 1] += right * (1.0f / 32768.0f) * gain;

        position += step;
        if (position >= double(recording.loop_end)) {
            position -= loop_length;
        }
    }
}

// patches/frontend.c: the silent sequence's offset in the ROM and its size, 0 if the music didn't load
extern "C" void recomp_get_title_music(uint8_t* rdram, recomp_context* ctx) {
    gpr out = ctx->r4;
    MEM_W(0, out) = static_cast<int32_t>(silent_rom_addr);
    MEM_W(4, out) = static_cast<int32_t>(silent_size);
}

// patches/sound.c, every frame: whether the title sequence is on the music player, its volume, and whether a dialog
// holds it
extern "C" void recomp_set_title_music(uint8_t* rdram, recomp_context* ctx) {
    playing.store(_arg<0, uint32_t>(rdram, ctx) != 0);
    target_gain.store(_arg_float_a1(rdram, ctx) * recording_level);
    held.store(_arg<2, uint32_t>(rdram, ctx) != 0);
}
