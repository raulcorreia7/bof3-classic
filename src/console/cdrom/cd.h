#pragma once

#include "console/cdrom/disc.h"

#include <array>
#include <cstddef>
#include <cstdint>

namespace psx
{
class XaDecoder;

struct CdLocation
{
    std::uint8_t minute = 2;
    std::uint8_t second = 0;
    std::uint8_t sector = 0;
    std::uint8_t track = 0;
};

struct CdAtvVolume
{
    std::uint8_t left_to_left = 128;
    std::uint8_t left_to_right = 0;
    std::uint8_t right_to_right = 128;
    std::uint8_t right_to_left = 0;
};

class CdDrive
{
public:
    static constexpr std::size_t result_bytes = 8U;

    using CallbackFn = void (*)(unsigned char intr, unsigned char* result);

    void SetXaDecoder(XaDecoder* xa) noexcept { xa_ = xa; }

    void Reset();
    void AttachDisc(DiscSource& source);

    [[nodiscard]] DiscSource* AttachedDisc() const noexcept { return source_; }

    void DetachDisc() noexcept { source_ = nullptr; }

    void SyncFromPsyqGlobals() noexcept;
    void SyncToPsyqGlobals() const noexcept;
    void InitInterrupts() noexcept;
    int DispatchCommand(std::uint8_t raw_command, const std::uint8_t* param, std::uint8_t* result);
    int ControlWrite(std::uint8_t command, const std::uint8_t* param, std::uint8_t* result,
                     bool async_ack = false);
    int Sync(std::uint8_t* result) const;
    int Ready(std::uint8_t* result) const;
    int GetSector(void* destination, int words);
    int ReadSectors(int sectors, std::uint32_t* buffer, int mode);
    int ReadSync(std::uint8_t* result) const;
    int SetVolume(const CdAtvVolume& volume) const;
    void DeliverSectors(bool is_pal = false);

    [[nodiscard]] std::uint32_t HeadLba() const noexcept { return head_lba_; }

    void SetHeadLba(std::uint32_t lba) noexcept { head_lba_ = lba; }

    [[nodiscard]] std::uint64_t PendingCommandCycles() const noexcept
    {
        return pending_cmd_cycles_;
    }

    void CompletePendingCommandNow();

    [[nodiscard]] static std::uint64_t SeekCycles(std::uint32_t from_lba,
                                                  std::uint32_t to_lba) noexcept;

    [[nodiscard]] static std::uint64_t CyclesPerVBlank(bool is_pal = false) noexcept;
    [[nodiscard]] static std::uint64_t SectorCycles(bool double_speed) noexcept;
    [[nodiscard]] static std::uint64_t ReadStartOverheadCycles() noexcept;
    [[nodiscard]] static std::uint64_t PauseCycles(bool double_speed) noexcept;

    [[nodiscard]] static std::uint32_t PosToLba(const CdLocation& pos) noexcept;

private:
    void CacheResult(const std::uint8_t* result, std::size_t size, int interrupt);
    void CopyLastResult(std::uint8_t* result, std::size_t size) const;
    void StatusResult(std::uint8_t* result, int interrupt);
    [[nodiscard]] std::uint64_t CurrentSectorCycles() const noexcept;
    [[nodiscard]] std::uint8_t BuildStatusByte() const noexcept;
    [[nodiscard]] bool IsAdpcm() const noexcept;
    [[nodiscard]] bool PassesFilter() const noexcept;
    void FlushAudioBuffers() const;
    void CancelPendingCommand() noexcept;
    void SchedulePendingCommand(std::uint8_t command, std::uint64_t delay_cycles,
                                const std::uint8_t* bytes, std::size_t result_size);
    void NotifySyncComplete();
    void CompletePendingCommand();
    [[nodiscard]] std::uint64_t ComputeReadStartupDelay(std::uint32_t target_lba,
                                                        bool is_2x) const noexcept;
    [[nodiscard]] bool DrainReadDelay(std::uint64_t& cycles, std::uint32_t target_lba) noexcept;
    void FinishOrSchedule(std::uint8_t raw_command, std::uint64_t delay_cycles,
                          std::uint8_t* result);
    int DispatchSeekCommand(std::uint8_t raw_command, std::uint8_t* result);
    int DispatchDelayedCommand(std::uint8_t raw_command, std::uint8_t* result);
    void StartReading();
    void StopReading();
    void SeekToPosition();
    void GetLocLResult(std::uint8_t* result);
    bool LoadSector();
    bool StepSector();
    void AdvanceAsyncRead(std::uint64_t cycles);
    int ApplyParamCommand(std::uint8_t raw_command, const std::uint8_t* param,
                          std::uint8_t* result);

    DiscSource* source_ = nullptr;
    XaDecoder* xa_ = nullptr;

    std::array<std::uint8_t, raw_sector_size> raw_{};
    std::array<std::uint8_t, result_bytes> last_result_{};
    std::array<std::uint8_t, result_bytes> pending_result_{};
    std::size_t last_result_size_ = 0;
    std::size_t pending_result_size_ = 0;
    int last_interrupt_ = 2;
    std::uint32_t lba_ = 0;
    std::uint32_t head_lba_ = 0;
    unsigned getsector_calls_ = 0;
    std::uint8_t filter_file_ = 0;
    std::uint8_t filter_channel_ = 0;
    std::uint64_t cycle_budget_ = 0;
    std::uint64_t pending_cmd_cycles_ = 0;
    std::uint64_t read_delay_cycles_ = 0;
    std::uint8_t pending_cmd_ = 0;
    bool pending_has_result_ = false;
    bool motor_ = true;
    bool last_speed_2x_ = true;
    bool reading_ = false;
    bool valid_ = false;
    bool has_header_ = false;
    bool consumed_ = false;

    std::uint8_t* read_buffer_ = nullptr;
    std::uint32_t read_lba_ = 0;
    int read_remaining_ = 0;
    std::size_t read_written_ = 0;
    std::size_t read_sector_size_ = 0;
    std::size_t read_sector_offset_ = 0;

    CdLocation pos_{};
    std::uint8_t mode_ = 0;
    std::uint8_t com_ = 0;
    int status_ = 0x02;
    CallbackFn cbsync_ = nullptr;
    CallbackFn cbready_ = nullptr;
};

bool AttachDisc(DiscSource& source);

void DetachDisc();

DiscSource* AttachedDisc();

void DeliverCdSectors();

}
