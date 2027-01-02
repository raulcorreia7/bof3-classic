#pragma once

#include <cstdint>
#include <memory>
#include <string_view>

namespace psx
{
class IDiscSource;

inline constexpr std::uint32_t kDefaultLogoLastFrame = 0xDCU;
inline constexpr std::uint8_t kDefaultLogoAudioFile = 1U;
inline constexpr std::uint8_t kDefaultLogoAudioChannel = 1U;

struct LogoMovieSpec
{
    std::string_view exe_path{};
    std::string_view path;
    std::uint32_t sectors = 0;
    bool is_pal = false;
    std::uint32_t last_frame = kDefaultLogoLastFrame;
    std::uint8_t audio_file = kDefaultLogoAudioFile;
    std::uint8_t audio_channel = kDefaultLogoAudioChannel;
};

bool PlayLogoMovie(IDiscSource& disc, const LogoMovieSpec& spec);

class LogoMovie
{
public:
    LogoMovie();
    ~LogoMovie();

    void Reset() noexcept;

private:
    friend bool PlayLogoMovie(IDiscSource& disc, const LogoMovieSpec& spec);
    struct Playback;
    std::unique_ptr<Playback> m_playback;
};

}
