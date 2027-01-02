#pragma once

#include <array>
#include <cstddef>
#include <cstdint>
#include <filesystem>
#include <span>
#include <string>
#include <string_view>
#include <vector>

namespace psx
{

inline constexpr std::size_t mem_card_size = 128U * 1024U;
inline constexpr std::size_t mem_card_frame_size = 128U;
inline constexpr std::size_t mem_card_block_size = 8192U;
inline constexpr std::size_t mem_card_block_count = 16U;
inline constexpr std::size_t mem_card_slot_count = 15U;
inline constexpr std::size_t mem_card_frame_count = mem_card_size / mem_card_frame_size;
inline constexpr int mem_card_port_count = 2;
inline constexpr int mem_card_read_frame_v_blanks = 1;
inline constexpr int mem_card_write_frame_v_blanks = 2;
inline constexpr int mem_card_info_v_blanks = 2;
inline constexpr int mem_card_load_frames = 16;
inline constexpr int mem_card_format_frames = 37;

enum class CardReadStatus : std::uint8_t
{
    Ok,
    Missing,
    Error,
};

class DiskCardStore
{
public:
    DiskCardStore() = default;

    explicit DiskCardStore(std::filesystem::path save_dir) : save_dir_(std::move(save_dir)) {}

    void SetSaveDir(std::filesystem::path save_dir) { save_dir_ = std::move(save_dir); }

    void SetCardPath(int port, std::filesystem::path path);

    [[nodiscard]] bool Active() const noexcept
    {
        return !save_dir_.empty() || !card_paths_[0].empty() || !card_paths_[1].empty();
    }

    [[nodiscard]] std::filesystem::path CardPath(int port) const;

    void EnsureReady();
    [[nodiscard]] CardReadStatus Read(int port, std::vector<std::uint8_t>& out);
    bool Write(int port, std::span<const std::uint8_t> data);

private:
    std::filesystem::path save_dir_;
    std::array<std::filesystem::path, mem_card_port_count> card_paths_{};
};

struct MemCardDirEntry
{
    std::array<char, 20> name{};
    std::int32_t attr = 0;
    std::int32_t size = 0;
};

class MemoryCards
{
public:
    static constexpr int port_count = 2;
    static constexpr int max_open_files = 16;

    void Configure(const std::filesystem::path& save_dir);
    void SetCardPath(int port, const std::filesystem::path& path);

    void Reset();
    void FlushDirty();
    void BuInit();
    void NewCard() noexcept;

    [[nodiscard]] std::span<const std::uint8_t> Data(int port);

    std::int32_t CardInfo(std::int32_t chan);
    std::int32_t CardLoad(std::int32_t chan);

    std::int32_t ReadSector(std::int32_t chan, std::int32_t block, std::uint8_t* buf);
    std::int32_t WriteSector(std::int32_t chan, std::int32_t block, const std::uint8_t* buf);

    bool FirstFile(const char* dir_path, MemCardDirEntry& out_entry);
    bool NextFile(MemCardDirEntry& out_entry);
    std::int32_t Erase(const char* path);
    std::int32_t Format(const char* fs);

    int Open(const char* devname, int flag);
    std::int32_t Read(int fd, void* buf, std::size_t count);
    std::int32_t Write(int fd, const void* buf, std::size_t count);
    int Close(int fd);
    std::uint32_t Lseek(int fd, std::uint32_t offset, int flag);

private:
    struct CardImage
    {
        std::array<std::uint8_t, mem_card_size> data{};
        bool loaded = false;
        bool dirty = false;
        bool unconfirmed = false;
    };

    struct OpenFile
    {
        bool in_use = false;
        int port = 0;
        int first_slot = 0;
        std::uint32_t size = 0;
        std::uint32_t offset = 0;
        int flags = 0;
    };

    struct SearchState
    {
        bool active = false;
        int port = 0;
        int next_slot = 0;
        std::string pattern;
    };

    bool PersistCard(int port);
    void EnsureCardLoaded(int port);
    OpenFile* LookupFd(int fd);
    void RaiseEvent(std::uint32_t desc, std::uint32_t spec) const;
    void PaceVBlanks(int vblanks);
    std::int32_t RaiseCardOp(std::uint32_t sw_desc, std::int32_t chan, int vblanks);
    std::int32_t TransferCardSector(std::int32_t chan, std::int32_t block, std::uint8_t* buf,
                                    bool is_write);
    bool AdvanceSearch(MemCardDirEntry& out_entry);
    int CreateCardFile(CardImage& card, int port, int existing_slot, std::string_view name,
                       int flag);
    std::int32_t TransferCardFd(int fd, void* buf, std::size_t count, bool is_write);

    DiskCardStore disk_store_;
    std::array<CardImage, port_count> cards_{};
    std::array<OpenFile, max_open_files> files_{};
    SearchState search_{};
    bool suppress_new_ = false;
};

[[nodiscard]] std::filesystem::path ResolveSaveDir(const std::filesystem::path& settings_dir);

void ConfigureMemCards(const std::filesystem::path& save_dir);
void SetMemCardPath(int port, const std::filesystem::path& path);

}
