#pragma once

#include <cstdint>
#include <memory>
#include <string_view>

namespace psx
{
class DiscSource;

inline constexpr std::uint32_t default_logo_last_frame = 0xDCU;
inline constexpr std::uint8_t default_logo_audio_file = 1U;
inline constexpr std::uint8_t default_logo_audio_channel = 1U;

struct LogoMovieSpec
{
    std::string_view exe_path{};
    std::string_view path;
    std::uint32_t sectors = 0;
    bool is_pal = false;
    std::uint32_t last_frame = default_logo_last_frame;
    std::uint8_t audio_file = default_logo_audio_file;
    std::uint8_t audio_channel = default_logo_audio_channel;
};

bool PlayLogoMovie(DiscSource& disc, const LogoMovieSpec& spec);

class LogoMovie
{
public:
    LogoMovie();
    ~LogoMovie();

    void Reset() noexcept;

private:
    friend bool PlayLogoMovie(DiscSource& disc, const LogoMovieSpec& spec);
    struct Playback;
    std::unique_ptr<Playback> playback_;
};

}
