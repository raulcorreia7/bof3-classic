#include "console/cdrom/cd.h"

#include "base/log.h"
#include "console/bus/console.h"
#include "console/bus/event_sink.h"
#include "console/cdrom/bcd.h"
#include "console/cdrom/disc.h"
#include "console/cdrom/xa_decoder.h"
#include "console/kernel/kernel.h"
#include "console/kernel/vsync.h"
#include "console/psyq/_backend.h"
#include "console/psyq/kernel.h"
#include "console/psyq/libcd.h"

#include <algorithm>
#include <array>
#include <cstddef>
#include <cstdint>
#include <cstring>
#include <optional>
#include <span>
#include <string_view>

// NOLINTBEGIN(readability-identifier-naming)
extern "C"
{
    void PsxBackend_KernelRaise(unsigned int desc, unsigned int spec);
    void PsxBackend_SpuWrite(unsigned int reg_offset, unsigned short value);
    unsigned short PsxBackend_SpuRead(unsigned int reg_offset);

    CdlCB CD_cbsync;
    CdlCB CD_cbready;
    int CD_debug;
    std::uint8_t CD_status;
    CdlLOC CD_pos = {2, 0, 0, 0};
    std::uint8_t CD_mode;
    std::uint8_t CD_com;
    char* CD_comstr[32];
    char* CD_intstr[8];
}
// NOLINTEND(readability-identifier-naming)

namespace psx
{
namespace
{
constexpr std::uint8_t kCdlReset = 0x0AU;
constexpr std::size_t kAddressOffset = 12U;
constexpr std::uint64_t kCpuHz = 33'868'800ULL;

constexpr std::uint64_t RoundedCyclesPerVBlank(std::uint64_t rate_num, std::uint64_t rate_den)
{
    return ((kCpuHz * rate_den) + (rate_num / 2ULL)) / rate_num;
}

constexpr std::uint64_t kCyclesPerVBlankNtsc = RoundedCyclesPerVBlank(kNtscRateNum, kNtscRateDen);
constexpr std::uint64_t kCyclesPerVBlankPal = RoundedCyclesPerVBlank(kPalRateNum, kPalRateDen);
constexpr std::uint64_t kSectorCycles1x = kCpuHz / 75ULL;
constexpr std::uint64_t kSectorCycles2x = kCpuHz / 150ULL;
constexpr std::uint64_t kMaxBudgetSectors = 16ULL;
constexpr std::uint64_t kFirstResponseCycles = 0xC4E1ULL;
constexpr std::uint64_t kSpinUpCycles = kCpuHz;
constexpr std::uint64_t kSpeedSwitchCycles = 5'080'320ULL;
constexpr std::uint64_t kPauseCycles1x = 0x21181CULL;
constexpr std::uint64_t kPauseCycles2x = 0x10BD93ULL;
constexpr std::uint64_t kPauseIdleCycles = 0x1DF2ULL;
constexpr std::uint64_t kReadStartCycles = 0x30000ULL;
constexpr std::uint64_t kSeekBaseCycles = 677'376ULL;
constexpr std::uint64_t kSeekSpanCycles = 15'240'960ULL;
constexpr std::uint64_t kStopSpinningCycles = 13'863'626ULL;
constexpr unsigned int kSpuMainVolL = 0x180U;
constexpr unsigned int kSpuMainVolR = 0x182U;
constexpr unsigned int kSpuControl = 0x1AAU;
constexpr unsigned int kSpuCdVolL = 0x1B0U;
constexpr unsigned int kSpuCdVolR = 0x1B2U;
constexpr unsigned int kSpuMainVolCurL = 0x1B8U;
constexpr unsigned int kSpuMainVolCurR = 0x1BAU;
constexpr unsigned short kSpuMaxVol = 0x3FFFU;
constexpr unsigned short kSpuCdAudioEnable = 0xC001U;

class CKernelCdEventSink final : public IEventSink
{
public:
    void Raise(std::uint32_t desc, std::uint32_t spec) override
    {
        PsxBackend_KernelRaise(desc, spec);
    }
};

CKernelCdEventSink s_cd_kernel_events;

CdDrive& ActiveCd()
{
    Console* console = ActiveConsole();
    console->cd.SetXaDecoder(&console->xa);
    return console->cd;
}

}

std::uint32_t CdDrive::PosToLba(const CdLocation& pos) noexcept
{
    const std::uint32_t frames =
        (((FromBcd(pos.minute) * kSecondsPerMinute) + FromBcd(pos.second)) * kFramesPerSecond) +
        FromBcd(pos.sector);
    return frames >= kLeadInFrames ? (frames - kLeadInFrames) : 0U;
}

void CdDrive::Reset()
{
    IDiscSource* saved_source = m_source;
    XaDecoder* saved_xa = m_xa;
    IEventSink* const saved_sink = m_event_sink;
    *this = CdDrive{};
    m_source = saved_source;
    m_xa = saved_xa;
    m_event_sink = saved_sink;
    CD_debug = 0;
    SyncToPsyqGlobals();
}

std::uint64_t CdDrive::SeekCycles(std::uint32_t from_lba, std::uint32_t to_lba) noexcept
{
    const std::uint64_t delta = from_lba > to_lba ? static_cast<std::uint64_t>(from_lba - to_lba)
                                                  : static_cast<std::uint64_t>(to_lba - from_lba);
    if (delta == 0U)
    {
        return 0x10000ULL;
    }
    constexpr std::uint64_t kDiscSectors = 333'000ULL;
    return kSeekBaseCycles + ((std::min(delta, kDiscSectors) * kSeekSpanCycles) / kDiscSectors);
}

std::uint64_t CdDrive::CyclesPerVBlank(bool is_pal) noexcept
{
    return is_pal ? kCyclesPerVBlankPal : kCyclesPerVBlankNtsc;
}

std::uint64_t CdDrive::SectorCycles(bool double_speed) noexcept
{
    return double_speed ? kSectorCycles2x : kSectorCycles1x;
}

std::uint64_t CdDrive::ReadStartOverheadCycles() noexcept
{
    return kFirstResponseCycles + kReadStartCycles;
}

std::uint64_t CdDrive::PauseCycles(bool double_speed) noexcept
{
    return kFirstResponseCycles + (double_speed ? kPauseCycles2x : kPauseCycles1x);
}

void CdDrive::CompletePendingCommandNow()
{
    if (m_pending_cmd_cycles > 0U)
    {
        CompletePendingCommand();
    }
}

std::uint64_t CdDrive::CurrentSectorCycles() const noexcept
{
    return (m_mode & CdlModeSpeed) != 0U ? kSectorCycles2x : kSectorCycles1x;
}

std::uint8_t CdDrive::BuildStatusByte() const noexcept
{
    int stat = m_motor ? CdlStatStandby : 0;
    if (m_reading || m_read_remaining > 0)
    {
        stat |= CdlStatRead;
    }
    if (m_pending_cmd_cycles > 0U && (m_pending_cmd == CdlSeekL || m_pending_cmd == CdlSeekP))
    {
        stat |= CdlStatSeek;
    }
    return static_cast<std::uint8_t>(stat | (m_status & CdlStatError));
}

void CdDrive::AttachDisc(IDiscSource& source)
{
    Reset();
    m_source = &source;
    m_motor = true;
    m_last_speed_2x = true;
    m_status = CdlStatStandby;
    SyncToPsyqGlobals();
}

void CdDrive::SyncFromPsyqGlobals() noexcept
{
    m_cbsync = CD_cbsync;
    m_cbready = CD_cbready;
    m_status = CD_status;
    m_pos = {CD_pos.minute, CD_pos.second, CD_pos.sector, CD_pos.track};
    m_mode = CD_mode;
}

void CdDrive::SyncToPsyqGlobals() const noexcept
{
    CD_cbsync = m_cbsync;
    CD_cbready = m_cbready;
    CD_status = static_cast<std::uint8_t>(m_status);
    CD_pos = CdlLOC{m_pos.minute, m_pos.second, m_pos.sector, m_pos.track};
    CD_mode = m_mode;
    CD_com = m_com;
}

void CdDrive::InitInterrupts() noexcept
{
    m_cbready = nullptr;
    m_cbsync = nullptr;
    m_status = 0;
}

void CdDrive::CacheResult(const std::uint8_t* result, std::size_t size, int interrupt)
{
    m_last_result.fill(0);
    size = std::min(size, m_last_result.size());
    std::memcpy(m_last_result.data(), result, size);
    m_last_result_size = size;
    m_last_interrupt = interrupt;
}

void CdDrive::CopyLastResult(std::uint8_t* result, std::size_t size) const
{
    if (result != nullptr)
    {
        std::memcpy(result, m_last_result.data(), std::min(size, m_last_result.size()));
    }
}

void CdDrive::StatusResult(std::uint8_t* result, int interrupt)
{
    std::array<std::uint8_t, 4> status{static_cast<std::uint8_t>(m_status), 0, 0, 0};
    CacheResult(status.data(), status.size(), interrupt);
    if (result != nullptr)
    {
        std::memcpy(result, status.data(), status.size());
    }
}

bool CdDrive::IsAdpcm() const noexcept
{
    const std::uint8_t submode = m_raw[kXaSubmodeOffset];
    return (m_mode & CdlModeRT) != 0 && (submode & kXaSubmodeAudio) != 0 && (submode & 0x40U) != 0;
}

bool CdDrive::PassesFilter() const noexcept
{
    return (m_mode & CdlModeSF) == 0 ||
           (m_raw[kXaFileOffset] == m_filter_file && m_raw[kXaChannelOffset] == m_filter_channel);
}

void CdDrive::FlushAudioBuffers() const
{
    if (m_xa != nullptr)
    {
        m_xa->FlushStream();
    }
}

void CdDrive::CancelPendingCommand() noexcept
{
    m_pending_cmd_cycles = 0;
    m_pending_cmd = 0;
    m_pending_has_result = false;
    m_pending_result_size = 0;
    m_status &= ~CdlStatSeek;
}

void CdDrive::SchedulePendingCommand(std::uint8_t command, std::uint64_t delay_cycles,
                                     const std::uint8_t* result_bytes, std::size_t result_size)
{
    m_pending_cmd = command;
    m_pending_cmd_cycles = delay_cycles;
    m_pending_result.fill(0);
    m_pending_has_result = result_bytes != nullptr && result_size > 0U;
    m_pending_result_size =
        m_pending_has_result ? std::min(result_size, m_pending_result.size()) : 0U;
    if (m_pending_has_result)
    {
        std::memcpy(m_pending_result.data(), result_bytes, m_pending_result_size);
    }
    m_last_interrupt = CdlNoIntr;
}

void CdDrive::NotifySyncComplete()
{
    if (m_cbsync != nullptr)
    {
        m_cbsync(static_cast<unsigned char>(m_last_interrupt), m_last_result.data());
    }
    if (m_event_sink != nullptr)
    {
        m_event_sink->Raise(HwCdRom, EvSpTRAP);
    }
}

void CdDrive::CompletePendingCommand()
{
    const std::uint8_t cmd = m_pending_cmd;
    const bool has_result = m_pending_has_result;
    const std::size_t saved_size = m_pending_result_size;
    CancelPendingCommand();
    if (cmd == CdlSeekL || cmd == CdlSeekP)
    {
        m_head_lba = m_lba;
    }
    m_status = BuildStatusByte();
    if (has_result)
    {
        CacheResult(m_pending_result.data(), saved_size, CdlComplete);
    }
    else
    {
        StatusResult(nullptr, CdlComplete);
    }
    NotifySyncComplete();
}

std::uint64_t CdDrive::ComputeReadStartupDelay(std::uint32_t target_lba, bool is_2x) const noexcept
{
    std::uint64_t delay = kFirstResponseCycles + kReadStartCycles;
    if (!m_motor)
    {
        delay += kSpinUpCycles;
    }
    if (target_lba != m_head_lba)
    {
        delay += SeekCycles(m_head_lba, target_lba);
    }
    if (is_2x != m_last_speed_2x)
    {
        delay += kSpeedSwitchCycles;
    }
    return delay;
}

bool CdDrive::DrainReadDelay(std::uint64_t& cycles, std::uint32_t target_lba) noexcept
{
    if (m_read_delay_cycles == 0U)
    {
        return true;
    }
    if (cycles < m_read_delay_cycles)
    {
        m_read_delay_cycles -= cycles;
        return false;
    }
    cycles -= m_read_delay_cycles;
    m_read_delay_cycles = 0;
    m_head_lba = target_lba;
    return true;
}

void CdDrive::FinishOrSchedule(std::uint8_t raw_command, std::uint64_t delay_cycles,
                               std::uint8_t* result)
{
    SchedulePendingCommand(raw_command, delay_cycles, nullptr, 0U);
    m_status = BuildStatusByte();
    StatusResult(result, CdlNoIntr);
}

void CdDrive::StartReading()
{
    CancelPendingCommand();
    m_read_remaining = 0;
    const std::uint32_t target_lba = PosToLba(m_pos);
    const bool is_2x = (m_mode & CdlModeSpeed) != 0U;
    m_read_delay_cycles = ComputeReadStartupDelay(target_lba, is_2x);
    m_motor = true;
    m_last_speed_2x = is_2x;
    m_lba = target_lba;
    m_cycle_budget = 0;
    m_valid = false;
    m_consumed = false;
    m_getsector_calls = 0;
    m_reading = true;
    m_status = BuildStatusByte();
    if ((m_mode & CdlModeRT) != 0)
    {
        FlushAudioBuffers();
    }
}

void CdDrive::StopReading()
{
    m_reading = false;
    m_read_remaining = 0;
    m_valid = false;
    m_consumed = false;
    m_cycle_budget = 0;
    m_read_delay_cycles = 0;
    m_status = BuildStatusByte();
    FlushAudioBuffers();
}

void CdDrive::SeekToPosition()
{
    m_reading = false;
    m_read_remaining = 0;
    m_valid = false;
    m_consumed = false;
    m_getsector_calls = 0;
    m_cycle_budget = 0;
    m_read_delay_cycles = 0;
    m_lba = PosToLba(m_pos);
    m_has_header = m_source != nullptr && m_source->ReadSector(m_lba, m_raw.data());
}

void CdDrive::GetLocLResult(std::uint8_t* result)
{
    std::array<std::uint8_t, kResultBytes> loc{};
    if (m_has_header)
    {
        std::memcpy(loc.data(), m_raw.data() + kAddressOffset, kResultBytes);
    }
    else
    {
        WriteMsf(m_lba, loc.data());
        loc[3] = kMode2;
        loc[4] = m_filter_file;
        loc[5] = m_filter_channel;
    }
    CacheResult(loc.data(), kResultBytes, CdlComplete);
    if (result != nullptr)
    {
        std::memcpy(result, loc.data(), kResultBytes);
    }
}

bool CdDrive::LoadSector()
{
    if (m_source == nullptr || !m_source->ReadSector(m_lba, m_raw.data()))
    {
        return false;
    }
    m_valid = true;
    m_has_header = true;
    m_consumed = false;
    m_getsector_calls = 0;
    return true;
}

bool CdDrive::StepSector()
{
    if (!m_valid && !LoadSector())
    {
        m_status |= CdlStatError;
        m_cycle_budget = 0;
        return false;
    }
    m_cycle_budget -= CurrentSectorCycles();
    if (IsAdpcm())
    {
        if (PassesFilter() && m_xa != nullptr)
        {
            m_xa->DecodeSector(m_raw.data());
        }
        m_valid = false;
        m_head_lba = ++m_lba;
        return true;
    }
    const bool rt_stream = (m_mode & CdlModeRT) != 0U;
    if (m_cbready != nullptr)
    {
        std::array<std::uint8_t, kResultBytes> result{};
        result[0] = BuildStatusByte();
        m_cbready(static_cast<unsigned char>(CdlDataReady), result.data());
        if (!m_consumed && m_getsector_calls == 0U && !rt_stream)
        {
            return false;
        }
    }
    else if (!rt_stream)
    {
        m_cycle_budget = 0;
        return false;
    }
    m_valid = false;
    m_consumed = false;
    m_getsector_calls = 0;
    m_head_lba = ++m_lba;
    return true;
}

int CdDrive::ApplyParamCommand(std::uint8_t raw_command, const std::uint8_t* param,
                               std::uint8_t* result)
{
    if (param == nullptr)
    {
        return -2;
    }
    CancelPendingCommand();
    if (raw_command == CdlSetloc)
    {
        std::memcpy(&m_pos, param, sizeof(m_pos));
    }
    else if (raw_command == CdlSetfilter)
    {
        m_filter_file = param[0];
        m_filter_channel = param[1];
    }
    else if (raw_command == CdlSetmode)
    {
        m_mode = *param;
    }
    m_status = BuildStatusByte();
    StatusResult(result, CdlComplete);
    return 0;
}

int CdDrive::ExecuteSeekCommand(std::uint8_t raw_command, std::uint8_t* result)
{
    const bool is_2x = (m_mode & CdlModeSpeed) != 0U;
    const bool was_motor = m_motor;
    CancelPendingCommand();
    SeekToPosition();
    m_motor = true;
    std::uint64_t delay =
        kFirstResponseCycles + SeekCycles(m_head_lba, m_lba) + (was_motor ? 0ULL : kSpinUpCycles);
    if (is_2x != m_last_speed_2x)
    {
        delay += kSpeedSwitchCycles;
        m_last_speed_2x = is_2x;
    }
    FinishOrSchedule(raw_command, delay, result);
    return 0;
}

int CdDrive::ExecuteDelayedCommand(std::uint8_t raw_command, std::uint8_t* result)
{
    const bool is_2x = (m_mode & CdlModeSpeed) != 0U;
    const bool was_motor = m_motor;
    const bool was_reading = m_reading || m_read_remaining > 0;
    CancelPendingCommand();
    std::uint64_t delay = kFirstResponseCycles;
    switch (raw_command)
    {
    case CdlStop:
        StopReading();
        m_motor = false;
        m_last_speed_2x = false;
        delay += was_motor ? kStopSpinningCycles : 0x18A6ULL;
        break;
    case CdlPause:
        StopReading();
        delay += was_reading ? (is_2x ? kPauseCycles2x : kPauseCycles1x) : kPauseIdleCycles;
        break;
    case kCdlReset:
        StopReading();
        m_mode = CdlModeSize1;
        m_motor = true;
        delay += 0x40000ULL + (was_motor ? 0ULL : kSpinUpCycles);
        break;
    case CdlStandby:
        m_motor = true;
        delay += was_motor ? kPauseIdleCycles : kSpinUpCycles;
        break;
    default:
        break;
    }
    FinishOrSchedule(raw_command, delay, result);
    return 0;
}

int CdDrive::ExecuteCommand(std::uint8_t raw_command, const std::uint8_t* param,
                            std::uint8_t* result)
{
    m_com = raw_command;
    switch (raw_command)
    {
    case CdlSetloc:
    case CdlSetfilter:
    case CdlSetmode:
        return ApplyParamCommand(raw_command, param, result);
    case CdlReadN:
    case CdlReadS:
        StartReading();
        StatusResult(result, CdlComplete);
        return 0;
    case CdlStop:
    case CdlPause:
    case kCdlReset:
    case CdlStandby:
        return ExecuteDelayedCommand(raw_command, result);
    case CdlSeekL:
    case CdlSeekP:
        return ExecuteSeekCommand(raw_command, result);
    case CdlGetlocL:
        CancelPendingCommand();
        GetLocLResult(result);
        return 0;
    case CdlMute:
    case CdlDemute:
        if (m_xa != nullptr)
        {
            m_xa->SetMute(raw_command == CdlMute);
        }
        break;
    case CdlNop:
        break;
    default:
        core::Log::Warn("cdrom", "CD command 0x{:02X} is not served", raw_command);
        break;
    }
    CancelPendingCommand();
    m_status = BuildStatusByte();
    StatusResult(result, CdlComplete);
    return 0;
}

int CdDrive::ControlWrite(std::uint8_t command, const std::uint8_t* param, std::uint8_t* result,
                          bool async_ack)
{
    const int status = ExecuteCommand(command, param, result);
    if (status != 0 || m_pending_cmd_cycles > 0U)
    {
        return status;
    }
    if (async_ack)
    {
        SchedulePendingCommand(command, kFirstResponseCycles, m_last_result.data(),
                               m_last_result_size);
        return 0;
    }
    NotifySyncComplete();
    return 0;
}

int CdDrive::Sync(std::uint8_t* result) const
{
    CopyLastResult(result, m_last_result_size);
    return m_last_interrupt;
}

int CdDrive::Ready(std::uint8_t* result) const
{
    if (!m_reading || !m_valid)
    {
        return CdlNoIntr;
    }
    if (result != nullptr)
    {
        result[0] = static_cast<std::uint8_t>(m_status);
    }
    return CdlDataReady;
}

int CdDrive::GetSector(void* destination, int words)
{
    if (!m_valid || destination == nullptr || words < 0)
    {
        return -1;
    }
    const std::size_t bytes = static_cast<std::size_t>(words) * 4U;
    const std::size_t offset = m_getsector_calls == 0 ? kAddressOffset : kXaUserOffset;
    if (offset + bytes > m_raw.size())
    {
        return -1;
    }
    std::memcpy(destination, m_raw.data() + offset, bytes);
    ++m_getsector_calls;
    if (offset == kXaUserOffset)
    {
        m_consumed = true;
    }
    return 0;
}

int CdDrive::ReadSectors(int sectors, std::uint32_t* buffer, int mode)
{
    if (sectors <= 0 || buffer == nullptr || m_source == nullptr)
    {
        return 0;
    }
    const auto bits = static_cast<std::uint8_t>(mode & (CdlModeSize0 | CdlModeSize1));
    const std::size_t size = bits == CdlModeSize1 ? 2340U : (bits != 0 ? 2328U : kSectorSize);
    const std::size_t offset = bits == CdlModeSize1 ? kAddressOffset : kXaUserOffset;
    CancelPendingCommand();
    m_reading = false;
    m_mode = static_cast<std::uint8_t>(mode);
    const std::uint32_t lba = PosToLba(m_pos);
    const bool is_2x = (m_mode & CdlModeSpeed) != 0U;
    m_read_delay_cycles = ComputeReadStartupDelay(lba, is_2x);
    m_motor = true;
    m_last_speed_2x = is_2x;
    m_read_buffer = reinterpret_cast<std::uint8_t*>(buffer);
    m_read_lba = lba;
    m_read_remaining = sectors;
    m_read_written = 0;
    m_read_sector_size = size;
    m_read_sector_offset = offset;
    m_cycle_budget = 0;
    m_status = BuildStatusByte();
    return 1;
}

int CdDrive::ReadSync(std::uint8_t* result) const
{
    CopyLastResult(result, m_last_result.size());
    return m_read_remaining;
}

int CdDrive::SetVolume(const CdAtvVolume& volume) const
{
    if (m_xa != nullptr)
    {
        m_xa->SetVolume({.left_to_left = volume.left_to_left,
                         .left_to_right = volume.left_to_right,
                         .right_to_right = volume.right_to_right,
                         .right_to_left = volume.right_to_left});
    }
    return 0;
}

void CdDrive::AdvanceAsyncRead(std::uint64_t cycles)
{
    if (m_read_remaining <= 0 || m_source == nullptr || m_read_buffer == nullptr)
    {
        m_read_remaining = 0;
        return;
    }
    if (!DrainReadDelay(cycles, m_read_lba))
    {
        return;
    }
    const std::uint64_t sector_cycles = CurrentSectorCycles();
    m_cycle_budget = std::min(m_cycle_budget + cycles, kMaxBudgetSectors * sector_cycles);
    std::array<std::uint8_t, kRawSectorSize> scratch{};
    while (m_read_remaining > 0 && m_cycle_budget >= sector_cycles)
    {
        m_cycle_budget -= sector_cycles;
        const std::span<const std::uint8_t> view = m_source->SectorView(m_read_lba, scratch);
        if (view.empty())
        {
            m_read_remaining = 0;
            m_status |= CdlStatError;
            break;
        }
        std::memcpy(m_read_buffer + (m_read_written * m_read_sector_size),
                    view.data() + m_read_sector_offset, m_read_sector_size);
        m_head_lba = ++m_read_lba;
        ++m_read_written;
        --m_read_remaining;
    }
    if (m_read_remaining == 0)
    {
        m_cycle_budget = 0;
        m_read_buffer = nullptr;
        m_status = BuildStatusByte();
        StatusResult(nullptr, CdlComplete);
    }
}

void CdDrive::DeliverSectors(bool is_pal)
{
    std::uint64_t cycles = CyclesPerVBlank(is_pal);
    if (m_pending_cmd_cycles > 0U)
    {
        if (cycles < m_pending_cmd_cycles)
        {
            m_pending_cmd_cycles -= cycles;
            return;
        }
        cycles -= m_pending_cmd_cycles;
        CompletePendingCommand();
    }
    if (m_read_remaining > 0)
    {
        AdvanceAsyncRead(cycles);
        return;
    }
    if (m_reading && DrainReadDelay(cycles, m_lba))
    {
        const std::uint64_t sector_cycles = CurrentSectorCycles();
        m_cycle_budget = std::min(m_cycle_budget + cycles, kMaxBudgetSectors * sector_cycles);
        while (m_cycle_budget >= sector_cycles && m_reading && StepSector())
        {
        }
    }
    if (!m_reading)
    {
        m_cycle_budget = 0;
        m_read_delay_cycles = 0;
    }
}

bool AttachDisc(IDiscSource& source)
{
    CdDrive& drive = ActiveCd();
    drive.SetEventSink(&s_cd_kernel_events);
    drive.AttachDisc(source);
    return true;
}

void DetachDisc()
{
    ActiveCd().DetachDisc();
}

IDiscSource* AttachedDisc()
{
    return ActiveCd().AttachedDisc();
}

void DeliverCdSectors()
{
    CdDrive& drive = ActiveCd();
    drive.SyncFromPsyqGlobals();
    drive.DeliverSectors(ActiveConsole()->events.IsPal());
    drive.SyncToPsyqGlobals();
}

}

// NOLINTBEGIN(readability-identifier-naming)
extern "C"
{
    int CdGetSector(void* madr, int size)
    {
        return psx::ActiveCd().GetSector(madr, size) == 0 ? 1 : 0;
    }

    CdlFILE* CdSearchFile(CdlFILE* fp, char* name)
    {
        if (fp == nullptr || name == nullptr)
        {
            return nullptr;
        }
        psx::IDiscSource* source = psx::AttachedDisc();
        const auto file = source != nullptr ? source->Find(name) : std::nullopt;
        if (!file)
        {
            return nullptr;
        }
        std::array<std::uint8_t, 3> msf{};
        psx::WriteMsf(file->lba, msf.data());
        fp->pos = {msf[0], msf[1], msf[2], 0};
        fp->size = file->size;
        const std::string_view src_name(name);
        const std::size_t copy_len = std::min(src_name.size(), sizeof(fp->name) - 1U);
        std::ranges::copy_n(src_name.data(), static_cast<std::ptrdiff_t>(copy_len), fp->name);
        fp->name[copy_len] = '\0';
        return fp;
    }

    int CD_sync(int mode, std::uint8_t* result)
    {
        psx::CdDrive& drive = psx::ActiveCd();
        if (mode == 0)
        {
            while (drive.Sync(result) == CdlNoIntr && drive.PendingCommandCycles() != 0U)
            {
                if (psx::IsInGameFiber() &&
                    drive.PendingCommandCycles() >=
                        psx::CdDrive::CyclesPerVBlank(psx::ActiveConsole()->events.IsPal()))
                {
                    psx::YieldOneVBlank();
                }
                else
                {
                    drive.SyncFromPsyqGlobals();
                    drive.CompletePendingCommandNow();
                    drive.SyncToPsyqGlobals();
                }
            }
        }
        return drive.Sync(result);
    }

    int CD_ready(int mode, std::uint8_t* result)
    {
        (void)mode;
        psx::CdDrive& drive = psx::ActiveCd();
        drive.SyncFromPsyqGlobals();
        return drive.Ready(result);
    }

    int CD_cw(std::uint8_t command, std::uint8_t* param, std::uint8_t* result, std::int32_t timeout)
    {
        psx::CdDrive& drive = psx::ActiveCd();
        drive.SetEventSink(&psx::s_cd_kernel_events);
        drive.SyncFromPsyqGlobals();
        const int status = drive.ControlWrite(command, param, result, timeout != 0);
        drive.SyncToPsyqGlobals();
        return status;
    }

    int CD_getsector(void* destination, int words)
    {
        return psx::ActiveCd().GetSector(destination, words);
    }

    int CD_getsector2(void* destination, int words)
    {
        (void)destination;
        (void)words;
        return 0;
    }

    int CD_datasync(int mode)
    {
        (void)mode;
        return 0;
    }

    void CD_flush(void) {}

    void CD_initintr(void)
    {
        psx::CdDrive& drive = psx::ActiveCd();
        drive.InitInterrupts();
        drive.SyncToPsyqGlobals();
    }

    int CD_vol(CdlATV* volume)
    {
        if (volume == nullptr)
        {
            return -1;
        }
        return psx::ActiveCd().SetVolume({.left_to_left = volume->val0,
                                          .left_to_right = volume->val1,
                                          .right_to_right = volume->val2,
                                          .right_to_left = volume->val3});
    }

    int CD_initvol(void)
    {
        CdlATV volume = {128, 0, 128, 0};
        if (PsxBackend_SpuRead(psx::kSpuMainVolCurL) == 0 &&
            PsxBackend_SpuRead(psx::kSpuMainVolCurR) == 0)
        {
            PsxBackend_SpuWrite(psx::kSpuMainVolL, psx::kSpuMaxVol);
            PsxBackend_SpuWrite(psx::kSpuMainVolR, psx::kSpuMaxVol);
        }
        PsxBackend_SpuWrite(psx::kSpuCdVolL, psx::kSpuMaxVol);
        PsxBackend_SpuWrite(psx::kSpuCdVolR, psx::kSpuMaxVol);
        PsxBackend_SpuWrite(psx::kSpuControl, psx::kSpuCdAudioEnable);
        return CD_vol(&volume);
    }

    int CD_init(void)
    {
        CD_com = 0;
        CD_mode = 0;
        CD_initintr();
        psx::ActiveConsole()->events.ResetCallback();
        CD_cw(CdlNop, nullptr, nullptr, 0);
        for (const std::uint8_t cmd : {psx::kCdlReset, static_cast<std::uint8_t>(CdlDemute)})
        {
            if (CD_cw(cmd, nullptr, nullptr, 0) != 0 || CD_sync(0, nullptr) != CdlComplete)
            {
                return -1;
            }
        }
        return 0;
    }

    int CdInit(void)
    {
        return CD_init() == 0 && CD_initvol() == 0 ? 1 : 0;
    }

    int CdRead(int sectors, std::uint32_t* buffer, int mode)
    {
        psx::CdDrive& drive = psx::ActiveCd();
        drive.SyncFromPsyqGlobals();
        const int status = drive.ReadSectors(sectors, buffer, mode);
        drive.SyncToPsyqGlobals();
        return status;
    }

    int CdReadSync(int mode, std::uint8_t* result)
    {
        psx::CdDrive& drive = psx::ActiveCd();
        if (mode == 0)
        {
            while (drive.ReadSync(result) > 0)
            {
                if (psx::IsInGameFiber())
                {
                    psx::YieldOneVBlank();
                }
                else
                {
                    psx::DeliverCdSectors();
                }
            }
        }
        return drive.ReadSync(result);
    }
}
// NOLINTEND(readability-identifier-naming)
