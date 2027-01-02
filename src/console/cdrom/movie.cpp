#include "console/cdrom/movie.h"

#include "base/endian.h"
#include "base/log.h"
#include "console/bus/console.h"
#include "console/cdrom/bcd.h"
#include "console/cdrom/cd.h"
#include "console/cdrom/disc.h"
#include "console/psyq/_abi.h"
#include "console/psyq/libcd.h"
#include "console/psyq/libetc.h"
#include "console/psyq/libgpu.h"
#include "console/psyq/libpress.h"

#include "xa_decoder.h"

#include <algorithm>
#include <array>
#include <cstddef>
#include <cstdint>
#include <cstring>
#include <memory>
#include <span>
#include <string_view>
#include <vector>

namespace psx::movie
{
constexpr std::size_t index_offset = 4;
constexpr std::size_t count_offset = 6;
constexpr std::size_t number_offset = 8;
constexpr std::uint8_t submode_video = 0x02;
constexpr std::uint16_t stream_magic = 0x160;
constexpr std::size_t str_header_bytes = 32;
constexpr std::size_t payload_bytes = psx::sector_size - str_header_bytes;
constexpr std::size_t max_frame_bytes = 32768U;
constexpr std::size_t frame_pad_bytes = 4U;
constexpr std::size_t run_level_words = 0x8000U / sizeof(std::uint32_t);
constexpr int screen_width = 320;
constexpr int screen_height = 240;
constexpr int slice_width = 24;
constexpr int rgb24_width = screen_width * 3 / 2;
constexpr std::size_t slice_words = static_cast<std::size_t>(slice_width * screen_height / 2);
constexpr int mdec_rgb24 = 1;
constexpr int clear_width = 960;
constexpr int clear_height = 480;
constexpr int v_syncs_per_frame = 2;
constexpr std::uint8_t full_volume = 128;
constexpr int exe_read_mode = 0x80;
constexpr std::size_t sector_words = psx::sector_size / sizeof(std::uint32_t);

struct FrameBuffer
{
    std::uint32_t number = 0;
    std::size_t size = 0;
    std::array<std::uint8_t, max_frame_bytes + frame_pad_bytes> bytes{};
};

static bool AppendVideoSector(const std::uint8_t* raw, FrameBuffer& frame)
{
    const std::uint8_t* user = raw + psx::xa_user_offset;
    const std::uint16_t magic = core::ReadLe16(user);
    const std::uint16_t index = core::ReadLe16(user + index_offset);
    const std::uint16_t count = core::ReadLe16(user + count_offset);
    const std::uint32_t number = core::ReadLe32(user + number_offset);
    if (magic != stream_magic)
    {
        return false;
    }
    if (index == 0U)
    {
        frame.size = 0U;
        frame.number = number;
    }
    const std::size_t space = max_frame_bytes - frame.size;
    const std::size_t copy_bytes = std::min(payload_bytes, space);
    if (copy_bytes > 0U)
    {
        std::memcpy(frame.bytes.data() + frame.size, user + str_header_bytes, copy_bytes);
        frame.size += copy_bytes;
    }
    return index + 1U == count;
}

class Stream
{
public:
    static constexpr std::size_t queue_frames = 2U;

    Stream(psx::DiscSource& disc, psx::DiscFile file, const psx::LogoMovieSpec& spec)
        : disc_(disc), start_(file.lba), next_(file.lba), end_(file.lba + spec.sectors),
          audio_file_(spec.audio_file), audio_channel_(spec.audio_channel)
    {
    }

    void Prebuffer()
    {
        while (count_ < queue_frames)
        {
            const std::size_t slot = (head_ + count_) % queue_frames;
            if (!queue_[slot])
            {
                queue_[slot] = std::make_unique<FrameBuffer>();
            }
            if (!ReadOneFrame(*queue_[slot]))
            {
                break;
            }
            ++count_;
        }
    }

    bool Next(std::unique_ptr<FrameBuffer>& frame)
    {
        Prebuffer();
        if (count_ == 0U)
        {
            return false;
        }
        std::swap(frame, queue_[head_]);
        head_ = (head_ + 1U) % queue_frames;
        --count_;
        Prebuffer();
        return true;
    }

    [[nodiscard]] std::uint32_t CurrentLba() const noexcept { return next_; }

    [[nodiscard]] std::uint32_t SectorsConsumed() const noexcept { return next_ - start_; }

    bool ReadInitialFrame(FrameBuffer& frame) { return ReadOneFrame(frame); }

private:
    bool ReadOneFrame(FrameBuffer& frame)
    {
        while (next_ < end_)
        {
            const std::uint32_t lba = next_++;
            const std::span<const std::uint8_t> raw = disc_.SectorView(lba, raw_scratch_);
            if (raw.empty())
            {
                return false;
            }
            const std::uint8_t submode = raw[psx::xa_submode_offset];
            if ((submode & psx::xa_submode_audio) != 0U)
            {
                if (raw[psx::xa_file_offset] == audio_file_ &&
                    raw[psx::xa_channel_offset] == audio_channel_)
                {
                    psx::XaPlay(raw.data());
                }
                continue;
            }
            if ((submode & submode_video) != 0U && AppendVideoSector(raw.data(), frame))
            {
                return true;
            }
        }
        return false;
    }

    psx::DiscSource& disc_;
    std::uint32_t start_;
    std::uint32_t next_;
    std::uint32_t end_;
    std::uint8_t audio_file_;
    std::uint8_t audio_channel_;
    std::array<std::unique_ptr<FrameBuffer>, queue_frames> queue_{};
    std::array<std::uint8_t, psx::raw_sector_size> raw_scratch_{};
    std::size_t head_ = 0U;
    std::size_t count_ = 0U;
};

static void WaitCyclesAsVSyncs(std::uint64_t cycles, bool is_pal)
{
    const std::uint64_t per_vblank = psx::CdDrive::CyclesPerVBlank(is_pal);
    const std::uint64_t vblanks = (cycles + per_vblank - 1U) / per_vblank;
    for (std::uint64_t v = 0; v < vblanks; ++v)
    {
        VSync(0);
    }
}

static void PaceLogoExeLoad(psx::DiscSource& disc, std::string_view exe_path,
                            std::vector<std::uint32_t>& scratch)
{
    if (exe_path.empty())
    {
        return;
    }
    const auto exe = disc.Find(exe_path);
    if (!exe || exe->size == 0U)
    {
        return;
    }
    const auto total_sectors =
        static_cast<int>((exe->size + psx::sector_size - 1U) / psx::sector_size);
    const int body_sectors = std::max(total_sectors - 1, 0);
    scratch.resize(static_cast<std::size_t>(std::max(body_sectors, 1)) * sector_words);

    CdlLOC loc{};
    CdIntToPos(static_cast<int>(exe->lba), &loc);
    CdControl(CdlSetloc, reinterpret_cast<std::uint8_t*>(&loc), nullptr);
    CdRead(1, scratch.data(), exe_read_mode);
    while (CdReadSync(1, nullptr) > 0)
    {
        VSync(0);
    }
    if (body_sectors > 0)
    {
        CdIntToPos(static_cast<int>(exe->lba + 1U), &loc);
        CdControlB(CdlSetloc, reinterpret_cast<std::uint8_t*>(&loc), nullptr);
        CdRead(body_sectors, scratch.data(), exe_read_mode);
        while (CdReadSync(1, nullptr) > 0)
        {
            VSync(0);
        }
    }
    CdInit();
}

static void InitMovieDisplay(std::array<DISPENV, 2>& env, bool is_pal)
{
    PadInit(0);
    ResetGraph(0);
    SetDispMask(0);
    SetVideoMode(is_pal ? MODE_PAL : MODE_NTSC);
    SetDefDispEnv(env.data(), 0, 0, screen_width, screen_height);
    SetDefDispEnv(&env[1], 0, screen_height, screen_width, screen_height);
    env[0].isrgb24 = 1;
    env[1].isrgb24 = 1;
    RECT clear{0, 0, clear_width, clear_height};
    ClearImage(&clear, 0, 0, 0);
    DrawSync(0);
    VSync(0);
    PutDispEnv(&env[1]);
    SetDispMask(1);
}

struct Decoder
{
    std::array<DISPENV, 2> env{};
    std::array<std::array<std::uint32_t, run_level_words>, 2> runlevel{};
    std::array<std::uint32_t, slice_words> slice{};
    std::size_t slot = 0;
    std::size_t page = 0;

    void Init(bool is_pal)
    {
        InitMovieDisplay(env, is_pal);
        DecDCTReset(0);
        DECDCTENV tables{};
        DecDCTPutEnv(DecDCTGetEnv(&tables));
    }

    void DecodeCurrentSlot(int y)
    {
        DecDCTReset(1);
        DecDCTin(reinterpret_cast<psyq_ulong_t*>(runlevel[slot].data()), mdec_rgb24);
        for (int x = 0; x < rgb24_width; x += slice_width)
        {
            DecDCTout(reinterpret_cast<psyq_ulong_t*>(slice.data()), static_cast<int>(slice_words));
            DecDCToutSync(0);
            RECT rect{static_cast<std::int16_t>(x), static_cast<std::int16_t>(y), slice_width,
                      screen_height};
            LoadImage(&rect, slice.data());
        }
        DrawSync(0);
    }

    bool DecodeAndPresent(FrameBuffer& frame, std::uint32_t last_frame)
    {
        std::memset(frame.bytes.data() + frame.size, 0, frame_pad_bytes);
        DecDCTvlc(reinterpret_cast<psyq_ulong_t*>(frame.bytes.data()),
                  reinterpret_cast<psyq_ulong_t*>(runlevel[slot].data()));
        DecodeCurrentSlot(page == 0U ? 0 : screen_height);
        VSync(v_syncs_per_frame);
        PutDispEnv(&env[page]);
        page ^= 1U;
        slot ^= 1U;
        return frame.number < last_frame;
    }
};

static void PaceStreamStart(const Stream& stream, std::uint32_t file_lba, bool is_pal)
{
    const std::uint32_t head = psx::ActiveConsole()->cd.HeadLba();
    const std::uint64_t seek_cycles =
        head != file_lba ? psx::CdDrive::SeekCycles(head, file_lba) : 0ULL;
    const std::uint64_t prebuffer_cycles =
        seek_cycles + psx::CdDrive::ReadStartOverheadCycles() +
        (static_cast<std::uint64_t>(stream.SectorsConsumed()) * psx::CdDrive::SectorCycles(true));
    WaitCyclesAsVSyncs(prebuffer_cycles, is_pal);
    psx::ActiveConsole()->cd.SetHeadLba(stream.CurrentLba());
}

}

namespace psx
{
// Every VSync can suspend the guest fiber until shutdown. The console owns
// playback storage because destroying that fiber never unwinds its stack.
struct LogoMovie::Playback
{
    Playback(DiscSource& disc, DiscFile file, const LogoMovieSpec& spec) : stream(disc, file, spec)
    {
    }

    std::vector<std::uint32_t> scratch;
    movie::Decoder decoder;
    movie::Stream stream;
    std::unique_ptr<movie::FrameBuffer> frame = std::make_unique<movie::FrameBuffer>();
};

LogoMovie::LogoMovie() = default;
LogoMovie::~LogoMovie() = default;

void LogoMovie::Reset() noexcept
{
    playback_.reset();
}

bool PlayLogoMovie(DiscSource& disc, const LogoMovieSpec& spec)
{
    const auto file = disc.Find(spec.path);
    if (!file)
    {
        core::Log::Error("disc", "\"{}\" is not on the disc", spec.path);
        return false;
    }

    auto& logo = ActiveConsole()->logo;
    logo.playback_ = std::make_unique<LogoMovie::Playback>(disc, *file, spec);
    auto& [scratch, decoder, stream, frame] = *logo.playback_;
    movie::PaceLogoExeLoad(disc, spec.exe_path, scratch);
    decoder.Init(spec.is_pal);
    XaReset();
    XaSetVolume({0, 0, 0, 0});

    constexpr std::uint32_t skip_buttons = PADstart | PADRdown;
    bool have_frame = stream.ReadInitialFrame(*frame);
    if (have_frame)
    {
        movie::PaceStreamStart(stream, file->lba, spec.is_pal);
    }
    XaSetVolume({movie::full_volume, 0, movie::full_volume, 0});

    while (have_frame && (PadRead(0) & skip_buttons) == 0U)
    {
        const bool keep_going = decoder.DecodeAndPresent(*frame, spec.last_frame);
        ActiveConsole()->cd.SetHeadLba(stream.CurrentLba());
        have_frame = keep_going && stream.Next(frame);
    }
    XaSetVolume({0, 0, 0, 0});
    XaReset();
    movie::WaitCyclesAsVSyncs(CdDrive::PauseCycles(true), spec.is_pal);
    SetDispMask(0);
    decoder.env[0].isrgb24 = 0;
    PutDispEnv(decoder.env.data());
    logo.Reset();
    return true;
}

}
