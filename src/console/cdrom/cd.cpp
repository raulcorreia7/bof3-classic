#include "console/cdrom/cd.h"

#include "base/log.h"
#include "console/bus/console.h"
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
constexpr std::uint8_t cdl_reset = 0x0AU;
constexpr std::size_t address_offset = 12U;
constexpr std::uint64_t cpu_hz = 33'868'800ULL;

constexpr std::uint64_t RoundedCyclesPerVBlank(std::uint64_t rate_num, std::uint64_t rate_den)
{
    return ((cpu_hz * rate_den) + (rate_num / 2ULL)) / rate_num;
}

constexpr std::uint64_t cycles_per_v_blank_ntsc =
    RoundedCyclesPerVBlank(ntsc_rate_num, ntsc_rate_den);
constexpr std::uint64_t cycles_per_v_blank_pal = RoundedCyclesPerVBlank(pal_rate_num, pal_rate_den);
constexpr std::uint64_t sector_cycles1x = cpu_hz / 75ULL;
constexpr std::uint64_t sector_cycles2x = cpu_hz / 150ULL;
constexpr std::uint64_t max_budget_sectors = 16ULL;
constexpr std::uint64_t first_response_cycles = 0xC4E1ULL;
constexpr std::uint64_t spin_up_cycles = cpu_hz;
constexpr std::uint64_t speed_switch_cycles = 5'080'320ULL;
constexpr std::uint64_t pause_cycles1x = 0x21181CULL;
constexpr std::uint64_t pause_cycles2x = 0x10BD93ULL;
constexpr std::uint64_t pause_idle_cycles = 0x1DF2ULL;
constexpr std::uint64_t read_start_cycles = 0x30000ULL;
constexpr std::uint64_t seek_base_cycles = 677'376ULL;
constexpr std::uint64_t seek_span_cycles = 15'240'960ULL;
constexpr std::uint64_t stop_spinning_cycles = 13'863'626ULL;
constexpr unsigned int spu_main_vol_l = 0x180U;
constexpr unsigned int spu_main_vol_r = 0x182U;
constexpr unsigned int spu_control = 0x1AAU;
constexpr unsigned int spu_cd_vol_l = 0x1B0U;
constexpr unsigned int spu_cd_vol_r = 0x1B2U;
constexpr unsigned int spu_main_vol_cur_l = 0x1B8U;
constexpr unsigned int spu_main_vol_cur_r = 0x1BAU;
constexpr unsigned short spu_max_vol = 0x3FFFU;
constexpr unsigned short spu_cd_audio_enable = 0xC001U;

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
        (((FromBcd(pos.minute) * seconds_per_minute) + FromBcd(pos.second)) * frames_per_second) +
        FromBcd(pos.sector);
    return frames >= lead_in_frames ? (frames - lead_in_frames) : 0U;
}

void CdDrive::Reset()
{
    DiscSource* saved_source = source_;
    XaDecoder* saved_xa = xa_;
    *this = CdDrive{};
    source_ = saved_source;
    xa_ = saved_xa;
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
    constexpr std::uint64_t disc_sectors = 333'000ULL;
    return seek_base_cycles + ((std::min(delta, disc_sectors) * seek_span_cycles) / disc_sectors);
}

std::uint64_t CdDrive::CyclesPerVBlank(bool is_pal) noexcept
{
    return is_pal ? cycles_per_v_blank_pal : cycles_per_v_blank_ntsc;
}

std::uint64_t CdDrive::SectorCycles(bool double_speed) noexcept
{
    return double_speed ? sector_cycles2x : sector_cycles1x;
}

std::uint64_t CdDrive::ReadStartOverheadCycles() noexcept
{
    return first_response_cycles + read_start_cycles;
}

std::uint64_t CdDrive::PauseCycles(bool double_speed) noexcept
{
    return first_response_cycles + (double_speed ? pause_cycles2x : pause_cycles1x);
}

void CdDrive::CompletePendingCommandNow()
{
    if (pending_cmd_cycles_ > 0U)
    {
        CompletePendingCommand();
    }
}

std::uint64_t CdDrive::CurrentSectorCycles() const noexcept
{
    return (mode_ & CdlModeSpeed) != 0U ? sector_cycles2x : sector_cycles1x;
}

std::uint8_t CdDrive::BuildStatusByte() const noexcept
{
    int stat = motor_ ? CdlStatStandby : 0;
    if (reading_ || read_remaining_ > 0)
    {
        stat |= CdlStatRead;
    }
    if (pending_cmd_cycles_ > 0U && (pending_cmd_ == CdlSeekL || pending_cmd_ == CdlSeekP))
    {
        stat |= CdlStatSeek;
    }
    return static_cast<std::uint8_t>(stat | (status_ & CdlStatError));
}

void CdDrive::AttachDisc(DiscSource& source)
{
    Reset();
    source_ = &source;
    motor_ = true;
    last_speed_2x_ = true;
    status_ = CdlStatStandby;
    SyncToPsyqGlobals();
}

void CdDrive::SyncFromPsyqGlobals() noexcept
{
    cbsync_ = CD_cbsync;
    cbready_ = CD_cbready;
    status_ = CD_status;
    pos_ = {CD_pos.minute, CD_pos.second, CD_pos.sector, CD_pos.track};
    mode_ = CD_mode;
}

void CdDrive::SyncToPsyqGlobals() const noexcept
{
    CD_cbsync = cbsync_;
    CD_cbready = cbready_;
    CD_status = static_cast<std::uint8_t>(status_);
    CD_pos = CdlLOC{pos_.minute, pos_.second, pos_.sector, pos_.track};
    CD_mode = mode_;
    CD_com = com_;
}

void CdDrive::InitInterrupts() noexcept
{
    cbready_ = nullptr;
    cbsync_ = nullptr;
    status_ = 0;
}

void CdDrive::CacheResult(const std::uint8_t* result, std::size_t size, int interrupt)
{
    last_result_.fill(0);
    size = std::min(size, last_result_.size());
    std::memcpy(last_result_.data(), result, size);
    last_result_size_ = size;
    last_interrupt_ = interrupt;
}

void CdDrive::CopyLastResult(std::uint8_t* result, std::size_t size) const
{
    if (result != nullptr)
    {
        std::memcpy(result, last_result_.data(), std::min(size, last_result_.size()));
    }
}

void CdDrive::StatusResult(std::uint8_t* result, int interrupt)
{
    std::array<std::uint8_t, 4> status{static_cast<std::uint8_t>(status_), 0, 0, 0};
    CacheResult(status.data(), status.size(), interrupt);
    if (result != nullptr)
    {
        std::memcpy(result, status.data(), status.size());
    }
}

bool CdDrive::IsAdpcm() const noexcept
{
    const std::uint8_t submode = raw_[xa_submode_offset];
    return (mode_ & CdlModeRT) != 0 && (submode & xa_submode_audio) != 0 && (submode & 0x40U) != 0;
}

bool CdDrive::PassesFilter() const noexcept
{
    return (mode_ & CdlModeSF) == 0 ||
           (raw_[xa_file_offset] == filter_file_ && raw_[xa_channel_offset] == filter_channel_);
}

void CdDrive::FlushAudioBuffers() const
{
    if (xa_ != nullptr)
    {
        xa_->FlushStream();
    }
}

void CdDrive::CancelPendingCommand() noexcept
{
    pending_cmd_cycles_ = 0;
    pending_cmd_ = 0;
    pending_has_result_ = false;
    pending_result_size_ = 0;
    status_ &= ~CdlStatSeek;
}

void CdDrive::SchedulePendingCommand(std::uint8_t command, std::uint64_t delay_cycles,
                                     const std::uint8_t* bytes, std::size_t result_size)
{
    pending_cmd_ = command;
    pending_cmd_cycles_ = delay_cycles;
    pending_result_.fill(0);
    pending_has_result_ = bytes != nullptr && result_size > 0U;
    pending_result_size_ = pending_has_result_ ? std::min(result_size, pending_result_.size()) : 0U;
    if (pending_has_result_)
    {
        std::memcpy(pending_result_.data(), bytes, pending_result_size_);
    }
    last_interrupt_ = CdlNoIntr;
}

void CdDrive::NotifySyncComplete()
{
    if (cbsync_ != nullptr)
    {
        cbsync_(static_cast<unsigned char>(last_interrupt_), last_result_.data());
    }
    PsxBackend_KernelRaise(HwCdRom, EvSpTRAP);
}

void CdDrive::CompletePendingCommand()
{
    const std::uint8_t cmd = pending_cmd_;
    const bool has_result = pending_has_result_;
    const std::size_t saved_size = pending_result_size_;
    CancelPendingCommand();
    if (cmd == CdlSeekL || cmd == CdlSeekP)
    {
        head_lba_ = lba_;
    }
    status_ = BuildStatusByte();
    if (has_result)
    {
        CacheResult(pending_result_.data(), saved_size, CdlComplete);
    }
    else
    {
        StatusResult(nullptr, CdlComplete);
    }
    NotifySyncComplete();
}

std::uint64_t CdDrive::ComputeReadStartupDelay(std::uint32_t target_lba, bool is_2x) const noexcept
{
    std::uint64_t delay = first_response_cycles + read_start_cycles;
    if (!motor_)
    {
        delay += spin_up_cycles;
    }
    if (target_lba != head_lba_)
    {
        delay += SeekCycles(head_lba_, target_lba);
    }
    if (is_2x != last_speed_2x_)
    {
        delay += speed_switch_cycles;
    }
    return delay;
}

bool CdDrive::DrainReadDelay(std::uint64_t& cycles, std::uint32_t target_lba) noexcept
{
    if (read_delay_cycles_ == 0U)
    {
        return true;
    }
    if (cycles < read_delay_cycles_)
    {
        read_delay_cycles_ -= cycles;
        return false;
    }
    cycles -= read_delay_cycles_;
    read_delay_cycles_ = 0;
    head_lba_ = target_lba;
    return true;
}

void CdDrive::FinishOrSchedule(std::uint8_t raw_command, std::uint64_t delay_cycles,
                               std::uint8_t* result)
{
    SchedulePendingCommand(raw_command, delay_cycles, nullptr, 0U);
    status_ = BuildStatusByte();
    StatusResult(result, CdlNoIntr);
}

void CdDrive::StartReading()
{
    CancelPendingCommand();
    read_remaining_ = 0;
    const std::uint32_t target_lba = PosToLba(pos_);
    const bool is_2x = (mode_ & CdlModeSpeed) != 0U;
    read_delay_cycles_ = ComputeReadStartupDelay(target_lba, is_2x);
    motor_ = true;
    last_speed_2x_ = is_2x;
    lba_ = target_lba;
    cycle_budget_ = 0;
    valid_ = false;
    consumed_ = false;
    getsector_calls_ = 0;
    reading_ = true;
    status_ = BuildStatusByte();
    if ((mode_ & CdlModeRT) != 0)
    {
        FlushAudioBuffers();
    }
}

void CdDrive::StopReading()
{
    reading_ = false;
    read_remaining_ = 0;
    valid_ = false;
    consumed_ = false;
    cycle_budget_ = 0;
    read_delay_cycles_ = 0;
    status_ = BuildStatusByte();
    FlushAudioBuffers();
}

void CdDrive::SeekToPosition()
{
    reading_ = false;
    read_remaining_ = 0;
    valid_ = false;
    consumed_ = false;
    getsector_calls_ = 0;
    cycle_budget_ = 0;
    read_delay_cycles_ = 0;
    lba_ = PosToLba(pos_);
    has_header_ = source_ != nullptr && source_->ReadSector(lba_, raw_.data());
}

void CdDrive::GetLocLResult(std::uint8_t* result)
{
    std::array<std::uint8_t, result_bytes> loc{};
    if (has_header_)
    {
        std::memcpy(loc.data(), raw_.data() + address_offset, result_bytes);
    }
    else
    {
        WriteMsf(lba_, loc.data());
        loc[3] = mode2;
        loc[4] = filter_file_;
        loc[5] = filter_channel_;
    }
    CacheResult(loc.data(), result_bytes, CdlComplete);
    if (result != nullptr)
    {
        std::memcpy(result, loc.data(), result_bytes);
    }
}

bool CdDrive::LoadSector()
{
    if (source_ == nullptr || !source_->ReadSector(lba_, raw_.data()))
    {
        return false;
    }
    valid_ = true;
    has_header_ = true;
    consumed_ = false;
    getsector_calls_ = 0;
    return true;
}

bool CdDrive::StepSector()
{
    if (!valid_ && !LoadSector())
    {
        status_ |= CdlStatError;
        cycle_budget_ = 0;
        return false;
    }
    cycle_budget_ -= CurrentSectorCycles();
    if (IsAdpcm())
    {
        if (PassesFilter() && xa_ != nullptr)
        {
            xa_->DecodeSector(raw_.data());
        }
        valid_ = false;
        head_lba_ = ++lba_;
        return true;
    }
    const bool rt_stream = (mode_ & CdlModeRT) != 0U;
    if (cbready_ != nullptr)
    {
        std::array<std::uint8_t, result_bytes> result{};
        result[0] = BuildStatusByte();
        cbready_(static_cast<unsigned char>(CdlDataReady), result.data());
        if (!consumed_ && getsector_calls_ == 0U && !rt_stream)
        {
            return false;
        }
    }
    else if (!rt_stream)
    {
        cycle_budget_ = 0;
        return false;
    }
    valid_ = false;
    consumed_ = false;
    getsector_calls_ = 0;
    head_lba_ = ++lba_;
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
        std::memcpy(&pos_, param, sizeof(pos_));
    }
    else if (raw_command == CdlSetfilter)
    {
        filter_file_ = param[0];
        filter_channel_ = param[1];
    }
    else if (raw_command == CdlSetmode)
    {
        mode_ = *param;
    }
    status_ = BuildStatusByte();
    StatusResult(result, CdlComplete);
    return 0;
}

int CdDrive::DispatchSeekCommand(std::uint8_t raw_command, std::uint8_t* result)
{
    const bool is_2x = (mode_ & CdlModeSpeed) != 0U;
    const bool was_motor = motor_;
    CancelPendingCommand();
    SeekToPosition();
    motor_ = true;
    std::uint64_t delay =
        first_response_cycles + SeekCycles(head_lba_, lba_) + (was_motor ? 0ULL : spin_up_cycles);
    if (is_2x != last_speed_2x_)
    {
        delay += speed_switch_cycles;
        last_speed_2x_ = is_2x;
    }
    FinishOrSchedule(raw_command, delay, result);
    return 0;
}

int CdDrive::DispatchDelayedCommand(std::uint8_t raw_command, std::uint8_t* result)
{
    const bool is_2x = (mode_ & CdlModeSpeed) != 0U;
    const bool was_motor = motor_;
    const bool was_reading = reading_ || read_remaining_ > 0;
    CancelPendingCommand();
    std::uint64_t delay = first_response_cycles;
    switch (raw_command)
    {
    case CdlStop:
        StopReading();
        motor_ = false;
        last_speed_2x_ = false;
        delay += was_motor ? stop_spinning_cycles : 0x18A6ULL;
        break;
    case CdlPause:
        StopReading();
        delay += was_reading ? (is_2x ? pause_cycles2x : pause_cycles1x) : pause_idle_cycles;
        break;
    case cdl_reset:
        StopReading();
        mode_ = CdlModeSize1;
        motor_ = true;
        delay += 0x40000ULL + (was_motor ? 0ULL : spin_up_cycles);
        break;
    case CdlStandby:
        motor_ = true;
        delay += was_motor ? pause_idle_cycles : spin_up_cycles;
        break;
    default:
        break;
    }
    FinishOrSchedule(raw_command, delay, result);
    return 0;
}

int CdDrive::DispatchCommand(std::uint8_t raw_command, const std::uint8_t* param,
                             std::uint8_t* result)
{
    com_ = raw_command;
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
    case cdl_reset:
    case CdlStandby:
        return DispatchDelayedCommand(raw_command, result);
    case CdlSeekL:
    case CdlSeekP:
        return DispatchSeekCommand(raw_command, result);
    case CdlGetlocL:
        CancelPendingCommand();
        GetLocLResult(result);
        return 0;
    case CdlMute:
    case CdlDemute:
        if (xa_ != nullptr)
        {
            xa_->SetMute(raw_command == CdlMute);
        }
        break;
    case CdlNop:
        break;
    default:
        core::Log::Warn("cdrom", "CD command 0x{:02X} is not served", raw_command);
        break;
    }
    CancelPendingCommand();
    status_ = BuildStatusByte();
    StatusResult(result, CdlComplete);
    return 0;
}

int CdDrive::ControlWrite(std::uint8_t command, const std::uint8_t* param, std::uint8_t* result,
                          bool async_ack)
{
    const int status = DispatchCommand(command, param, result);
    if (status != 0 || pending_cmd_cycles_ > 0U)
    {
        return status;
    }
    if (async_ack)
    {
        SchedulePendingCommand(command, first_response_cycles, last_result_.data(),
                               last_result_size_);
        return 0;
    }
    NotifySyncComplete();
    return 0;
}

int CdDrive::Sync(std::uint8_t* result) const
{
    CopyLastResult(result, last_result_size_);
    return last_interrupt_;
}

int CdDrive::Ready(std::uint8_t* result) const
{
    if (!reading_ || !valid_)
    {
        return CdlNoIntr;
    }
    if (result != nullptr)
    {
        result[0] = static_cast<std::uint8_t>(status_);
    }
    return CdlDataReady;
}

int CdDrive::GetSector(void* destination, int words)
{
    if (!valid_ || destination == nullptr || words < 0)
    {
        return -1;
    }
    const std::size_t bytes = static_cast<std::size_t>(words) * 4U;
    const std::size_t offset = getsector_calls_ == 0 ? address_offset : xa_user_offset;
    if (offset + bytes > raw_.size())
    {
        return -1;
    }
    std::memcpy(destination, raw_.data() + offset, bytes);
    ++getsector_calls_;
    if (offset == xa_user_offset)
    {
        consumed_ = true;
    }
    return 0;
}

int CdDrive::ReadSectors(int sectors, std::uint32_t* buffer, int mode)
{
    if (sectors <= 0 || buffer == nullptr || source_ == nullptr)
    {
        return 0;
    }
    const auto bits = static_cast<std::uint8_t>(mode & (CdlModeSize0 | CdlModeSize1));
    const std::size_t size = bits == CdlModeSize1 ? 2340U : (bits != 0 ? 2328U : sector_size);
    const std::size_t offset = bits == CdlModeSize1 ? address_offset : xa_user_offset;
    CancelPendingCommand();
    reading_ = false;
    mode_ = static_cast<std::uint8_t>(mode);
    const std::uint32_t lba = PosToLba(pos_);
    const bool is_2x = (mode_ & CdlModeSpeed) != 0U;
    read_delay_cycles_ = ComputeReadStartupDelay(lba, is_2x);
    motor_ = true;
    last_speed_2x_ = is_2x;
    read_buffer_ = reinterpret_cast<std::uint8_t*>(buffer);
    read_lba_ = lba;
    read_remaining_ = sectors;
    read_written_ = 0;
    read_sector_size_ = size;
    read_sector_offset_ = offset;
    cycle_budget_ = 0;
    status_ = BuildStatusByte();
    return 1;
}

int CdDrive::ReadSync(std::uint8_t* result) const
{
    CopyLastResult(result, last_result_.size());
    return read_remaining_;
}

int CdDrive::SetVolume(const CdAtvVolume& volume) const
{
    if (xa_ != nullptr)
    {
        xa_->SetVolume({.left_to_left = volume.left_to_left,
                        .left_to_right = volume.left_to_right,
                        .right_to_right = volume.right_to_right,
                        .right_to_left = volume.right_to_left});
    }
    return 0;
}

void CdDrive::AdvanceAsyncRead(std::uint64_t cycles)
{
    if (read_remaining_ <= 0 || source_ == nullptr || read_buffer_ == nullptr)
    {
        read_remaining_ = 0;
        return;
    }
    if (!DrainReadDelay(cycles, read_lba_))
    {
        return;
    }
    const std::uint64_t sector_cycles = CurrentSectorCycles();
    cycle_budget_ = std::min(cycle_budget_ + cycles, max_budget_sectors * sector_cycles);
    std::array<std::uint8_t, raw_sector_size> scratch{};
    while (read_remaining_ > 0 && cycle_budget_ >= sector_cycles)
    {
        cycle_budget_ -= sector_cycles;
        const std::span<const std::uint8_t> view = source_->SectorView(read_lba_, scratch);
        if (view.empty())
        {
            read_remaining_ = 0;
            status_ |= CdlStatError;
            break;
        }
        std::memcpy(read_buffer_ + (read_written_ * read_sector_size_),
                    view.data() + read_sector_offset_, read_sector_size_);
        head_lba_ = ++read_lba_;
        ++read_written_;
        --read_remaining_;
    }
    if (read_remaining_ == 0)
    {
        cycle_budget_ = 0;
        read_buffer_ = nullptr;
        status_ = BuildStatusByte();
        StatusResult(nullptr, CdlComplete);
    }
}

void CdDrive::DeliverSectors(bool is_pal)
{
    std::uint64_t cycles = CyclesPerVBlank(is_pal);
    if (pending_cmd_cycles_ > 0U)
    {
        if (cycles < pending_cmd_cycles_)
        {
            pending_cmd_cycles_ -= cycles;
            return;
        }
        cycles -= pending_cmd_cycles_;
        CompletePendingCommand();
    }
    if (read_remaining_ > 0)
    {
        AdvanceAsyncRead(cycles);
        return;
    }
    if (reading_ && DrainReadDelay(cycles, lba_))
    {
        const std::uint64_t sector_cycles = CurrentSectorCycles();
        cycle_budget_ = std::min(cycle_budget_ + cycles, max_budget_sectors * sector_cycles);
        while (cycle_budget_ >= sector_cycles && reading_ && StepSector())
        {
        }
    }
    if (!reading_)
    {
        cycle_budget_ = 0;
        read_delay_cycles_ = 0;
    }
}

bool AttachDisc(DiscSource& source)
{
    ActiveCd().AttachDisc(source);
    return true;
}

void DetachDisc()
{
    ActiveCd().DetachDisc();
}

DiscSource* AttachedDisc()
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
        psx::DiscSource* source = psx::AttachedDisc();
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
        if (PsxBackend_SpuRead(psx::spu_main_vol_cur_l) == 0 &&
            PsxBackend_SpuRead(psx::spu_main_vol_cur_r) == 0)
        {
            PsxBackend_SpuWrite(psx::spu_main_vol_l, psx::spu_max_vol);
            PsxBackend_SpuWrite(psx::spu_main_vol_r, psx::spu_max_vol);
        }
        PsxBackend_SpuWrite(psx::spu_cd_vol_l, psx::spu_max_vol);
        PsxBackend_SpuWrite(psx::spu_cd_vol_r, psx::spu_max_vol);
        PsxBackend_SpuWrite(psx::spu_control, psx::spu_cd_audio_enable);
        return CD_vol(&volume);
    }

    int CD_init(void)
    {
        CD_com = 0;
        CD_mode = 0;
        CD_initintr();
        psx::ActiveConsole()->events.ResetCallback();
        CD_cw(CdlNop, nullptr, nullptr, 0);
        for (const std::uint8_t cmd : {psx::cdl_reset, static_cast<std::uint8_t>(CdlDemute)})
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
