#pragma once

// Classifies a newly played FMOD channel so that only explicit 3D world sounds
// get SPP gain/pitch. 2D sounds and menu/UI sounds are excluded, so they never
// receive SPP processing.
//
// The FMOD mode bits are FMOD's documented values (FMOD_2D = 0x08, FMOD_3D = 0x10).
// They match the bits SPZR's audio tap uses for the same Bedrock/FMOD build. The
// earlier values in FmodTap (0x1 / 0x2) are FMOD's loop flags, which is why 3D
// sounds were dropped before.
//
// Everything here is pure (no FMOD or game calls) so it can be tested on the host.

#include <cctype>
#include <cstddef>
#include <cstdint>
#include <string_view>

namespace spp_bedrock::classify {

inline constexpr std::uint32_t kFmodMode2D = 0x00000008u;
inline constexpr std::uint32_t kFmodMode3D = 0x00000010u;

enum class Kind {
    World3D,  // explicit 3D world source: SPP may process it
    Excluded, // 2D, menu/UI, or unclassified: SPP must never touch it
};

// True when any dot-separated segment of the sound id is a UI/menu word.
// Whole-segment matching: "block.wooden_button.click_on" is not UI.
inline bool isMenuOrUiSoundId(std::string_view id) noexcept {
    const auto equalsInsensitive = [](std::string_view a, std::string_view b) noexcept {
        if (a.size() != b.size())
            return false;
        for (std::size_t i = 0; i < a.size(); ++i) {
            if (std::tolower(static_cast<unsigned char>(a[i])) != std::tolower(static_cast<unsigned char>(b[i])))
                return false;
        }
        return true;
    };
    static constexpr std::string_view kUiWords[] = {
        "ui",      "menu",   "gui",    "screen",  "title",  "loading", "popup",
        "dialog",  "toast",  "achievement", "button", "select", "click",
    };
    std::size_t begin = 0;
    while (begin <= id.size()) {
        const auto end = id.find('.', begin);
        const auto segment =
            id.substr(begin, end == std::string_view::npos ? std::string_view::npos : end - begin);
        for (const auto word : kUiWords) {
            if (equalsInsensitive(segment, word))
                return true;
        }
        if (end == std::string_view::npos)
            break;
        begin = end + 1;
    }
    return false;
}

// `modeKnown`: getMode succeeded. `mode`: FMOD channel mode bits.
// `nameKnown`/`soundName`: Sound::getName succeeded.
inline Kind classify(bool modeKnown, std::uint32_t mode, bool nameKnown, std::string_view soundName) noexcept {
    if (!modeKnown)
        return Kind::Excluded; // fail closed: unknown mode is never processed
    if ((mode & kFmodMode2D) != 0)
        return Kind::Excluded;
    if ((mode & kFmodMode3D) == 0)
        return Kind::Excluded;
    if (nameKnown && isMenuOrUiSoundId(soundName))
        return Kind::Excluded;
    return Kind::World3D;
}

} // namespace spp_bedrock::classify
