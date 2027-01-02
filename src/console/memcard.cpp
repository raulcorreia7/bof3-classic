#include "console/memcard.h"

#include "base/endian.h"
#include "base/fs.h"
#include "base/log.h"
#include "base/os.h"
#include "console/bus/console.h"
#include "console/kernel/kernel.h"
#include "console/psyq/_abi.h"
#include "console/psyq/_backend.h"
#include "console/psyq/kernel.h"

#include <algorithm>
#include <array>
#include <cstddef>
#include <cstdint>
#include <cstdio>
#include <cstring>
#include <filesystem>
#include <optional>
#include <span>
#include <string>
#include <string_view>
#include <system_error>
#include <type_traits>
#include <utility>
#include <vector>

// NOLINTBEGIN(readability-identifier-naming)
extern "C"
{
    void PsxBackend_KernelRaise(unsigned int desc, unsigned int spec);
}
// NOLINTEND(readability-identifier-naming)

namespace psx
{
namespace
{
constexpr int card_fd_base = 0x1000;
constexpr std::uint32_t block_state_in_use_first = 0x51U;
constexpr std::uint32_t block_state_in_use_mid = 0x52U;
constexpr std::uint32_t block_state_in_use_last = 0x53U;
constexpr std::uint32_t block_state_free = 0xA0U;
constexpr std::uint32_t block_state_mask = 0xF0U;
constexpr std::uint16_t next_block_end = 0xFFFFU;
constexpr std::size_t dir_size_offset = 4;
constexpr std::size_t dir_next_offset = 8;
constexpr std::size_t dir_name_offset = 0x0A;
constexpr std::size_t dir_name_capacity = 20;
constexpr std::int32_t chan_card_mask = 0x0F;
constexpr unsigned chan_port_shift = 4U;

struct ParsedPath
{
    int port = 0;
    std::string_view name;
};

constexpr bool ValidPort(int port) noexcept
{
    return port >= 0 && port < mem_card_port_count;
}

template <typename Byte> Byte* FramePtr(std::span<Byte> data, std::size_t frame) noexcept
{
    return data.data() + (frame * mem_card_frame_size);
}

std::uint8_t FrameChecksum(const std::uint8_t* frame) noexcept
{
    std::uint8_t sum = 0U;
    for (std::size_t i = 0; i < mem_card_frame_size - 1U; ++i)
    {
        sum ^= frame[i];
    }
    return sum;
}

void WriteDirFrame(std::uint8_t* frame, std::uint32_t state, std::uint32_t size, std::uint16_t next,
                   std::string_view name = {})
{
    std::memset(frame, 0, mem_card_frame_size);
    core::WriteLe32(frame, state);
    core::WriteLe32(frame + dir_size_offset, size);
    core::WriteLe16(frame + dir_next_offset, next);
    if (const std::size_t len = std::min(name.size(), dir_name_capacity); len > 0U)
    {
        std::memcpy(frame + dir_name_offset, name.data(), len);
    }
    frame[mem_card_frame_size - 1] = FrameChecksum(frame);
}

bool VerifyHeader(std::span<const std::uint8_t> data)
{
    const std::uint8_t* header = FramePtr(data, 0);
    return header[0] == 'M' && header[1] == 'C' &&
           header[mem_card_frame_size - 1] == FrameChecksum(header);
}

void FormatCardData(std::span<std::uint8_t, mem_card_size> data)
{
    std::ranges::fill(data, std::uint8_t{0});
    const std::span<std::uint8_t> span(data);
    std::uint8_t* header = FramePtr(span, 0);
    header[0] = 'M';
    header[1] = 'C';
    header[mem_card_frame_size - 1] = FrameChecksum(header);
    for (std::size_t slot = 0; slot < mem_card_slot_count; ++slot)
    {
        WriteDirFrame(FramePtr(span, slot + 1), block_state_free, 0U, next_block_end);
    }
    for (std::size_t frame = 16; frame < 36; ++frame)
    {
        WriteDirFrame(FramePtr(span, frame), 0xFFFFFFFFU, 0U, next_block_end);
    }
    std::memcpy(FramePtr(span, 63), header, mem_card_frame_size);
}

std::optional<ParsedPath> ParseBuPath(std::string_view path, bool allow_no_colon)
{
    if (allow_no_colon && (path == "bu00" || path == "bu10"))
    {
        return ParsedPath{path[2] == '1' ? 1 : 0, {}};
    }
    if (!path.starts_with("bu00:") && !path.starts_with("bu10:"))
    {
        return std::nullopt;
    }
    std::string_view name = path.substr(5);
    while (!name.empty() && (name.front() == '/' || name.front() == '\\'))
    {
        name.remove_prefix(1);
    }
    return ParsedPath{path[2] == '1' ? 1 : 0, name};
}

bool WildcardMatch(std::string_view pattern, std::string_view text)
{
    if (pattern.empty())
    {
        return true;
    }
    std::size_t p = 0;
    std::size_t t = 0;
    std::size_t star = std::string_view::npos;
    std::size_t match = 0;
    while (t < text.size())
    {
        if (p < pattern.size() && (pattern[p] == '?' || pattern[p] == text[t]))
        {
            ++p;
            ++t;
        }
        else if (p < pattern.size() && pattern[p] == '*')
        {
            star = p++;
            match = t;
        }
        else if (star != std::string_view::npos)
        {
            p = star + 1;
            t = ++match;
        }
        else
        {
            return false;
        }
    }
    while (p < pattern.size() && pattern[p] == '*')
    {
        ++p;
    }
    return p == pattern.size();
}

std::string_view SlotName(const std::uint8_t* entry)
{
    const auto* raw = reinterpret_cast<const char*>(entry + dir_name_offset);
    const void* nul = std::memchr(raw, '\0', dir_name_capacity);
    return {raw, nul != nullptr ? static_cast<std::size_t>(static_cast<const char*>(nul) - raw)
                                : dir_name_capacity};
}

std::size_t CountFreeSlots(std::span<const std::uint8_t> data) noexcept
{
    std::size_t free_count = 0U;
    for (std::size_t s = 0; s < mem_card_slot_count; ++s)
    {
        if ((core::ReadLe32(FramePtr(data, s + 1)) & block_state_mask) == block_state_free)
        {
            ++free_count;
        }
    }
    return free_count;
}

int FindFileSlot(std::span<const std::uint8_t> data, std::string_view name)
{
    for (std::size_t slot = 0; slot < mem_card_slot_count; ++slot)
    {
        const std::uint8_t* entry = FramePtr(data, slot + 1);
        if (core::ReadLe32(entry) == block_state_in_use_first && SlotName(entry) == name)
        {
            return static_cast<int>(slot);
        }
    }
    return -1;
}

std::size_t CollectBlockChain(std::span<const std::uint8_t> data, int first_slot,
                              std::array<int, mem_card_slot_count>& out)
{
    std::size_t count = 0;
    std::uint32_t visited = 0;
    for (int slot = first_slot; slot >= 0 && std::cmp_less(slot, mem_card_slot_count);)
    {
        const std::uint8_t* entry = FramePtr(data, static_cast<std::size_t>(slot) + 1);
        const std::uint32_t state = core::ReadLe32(entry);
        const bool valid_state =
            count == 0 ? (state == block_state_in_use_first)
                       : (state == block_state_in_use_mid || state == block_state_in_use_last);
        const std::uint32_t bit = 1U << static_cast<unsigned>(slot);
        if (!valid_state || (visited & bit) != 0 || count >= mem_card_slot_count)
        {
            break;
        }
        visited |= bit;
        out[count++] = slot;
        const std::uint16_t next = core::ReadLe16(entry + dir_next_offset);
        if (next == next_block_end || state == block_state_in_use_last)
        {
            break;
        }
        slot = static_cast<int>(next);
    }
    return count;
}

std::size_t FileMaxBytes(std::span<const std::uint8_t> data, int first_slot, std::uint32_t size,
                         std::array<int, mem_card_slot_count>& chain)
{
    return std::min<std::size_t>(size,
                                 CollectBlockChain(data, first_slot, chain) * mem_card_block_size);
}

std::uint32_t BlockStateForIndex(std::size_t index, std::size_t blocks)
{
    if (index == 0)
    {
        return block_state_in_use_first;
    }
    if (index + 1 == blocks)
    {
        return block_state_in_use_last;
    }
    return block_state_in_use_mid;
}

int AllocateFile(std::span<std::uint8_t> data, bool& dirty, std::string_view name,
                 std::size_t blocks)
{
    if (name.empty() || blocks == 0 || blocks > mem_card_slot_count)
    {
        return -1;
    }
    std::array<int, mem_card_slot_count> free_slots{};
    std::size_t found = 0;
    for (std::size_t slot = 0; slot < mem_card_slot_count && found < blocks; ++slot)
    {
        if ((core::ReadLe32(FramePtr(data, slot + 1)) & block_state_mask) == block_state_free)
        {
            free_slots[found] = static_cast<int>(slot);
            ++found;
        }
    }
    if (found < blocks)
    {
        return -1;
    }
    for (std::size_t i = 0; i < blocks; ++i)
    {
        const auto slot = static_cast<std::size_t>(free_slots[i]);
        std::memset(data.data() + ((slot + 1) * mem_card_block_size), 0, mem_card_block_size);
        const std::uint32_t state = BlockStateForIndex(i, blocks);
        const std::uint16_t next =
            i + 1 == blocks ? next_block_end : static_cast<std::uint16_t>(free_slots[i + 1]);
        const std::uint32_t file_size =
            i == 0 ? static_cast<std::uint32_t>(blocks * mem_card_block_size) : 0U;
        const std::string_view entry_name =
            i == 0 ? name.substr(0, std::min(name.size(), dir_name_capacity)) : std::string_view{};
        WriteDirFrame(FramePtr(data, slot + 1), state, file_size, next, entry_name);
    }
    dirty = true;
    return free_slots[0];
}

std::size_t EraseFile(std::span<std::uint8_t> data, bool& dirty, int first_slot)
{
    std::array<int, mem_card_slot_count> chain{};
    const std::size_t count = CollectBlockChain(data, first_slot, chain);
    for (std::size_t i = 0; i < count; ++i)
    {
        WriteDirFrame(FramePtr(data, static_cast<std::size_t>(chain[i]) + 1), block_state_free, 0U,
                      next_block_end);
    }
    dirty = true;
    return count;
}

bool ValidateChan(std::int32_t chan)
{
    return static_cast<std::uint32_t>(chan & chan_card_mask) < 4U &&
           static_cast<std::uint32_t>(chan >> chan_port_shift) <
               static_cast<std::uint32_t>(MemoryCards::port_count);
}

struct DIRENTRY* FillDirEntry(bool found, const MemCardDirEntry& src, struct DIRENTRY* dst)
{
    if (!found || dst == nullptr)
    {
        return nullptr;
    }
    std::memset(dst, 0, sizeof(*dst));
    std::memcpy(dst->name, src.name.data(), std::min(sizeof(dst->name), src.name.size()));
    dst->attr = src.attr;
    dst->size = src.size;
    return dst;
}

void CloseMatchingFiles(auto& files, int port_filter, int slot_filter = -1) noexcept
{
    for (auto& file : files)
    {
        if (port_filter < 0 || (file.in_use && file.port == port_filter &&
                                (slot_filter < 0 || file.first_slot == slot_filter)))
        {
            file = {};
        }
    }
}

void ClearPortHandles(auto& files, auto& search, int port) noexcept
{
    CloseMatchingFiles(files, port);
    if (port < 0 || (search.active && search.port == port))
    {
        search = {};
    }
}

void ResetCardState(auto& card, bool unconfirmed) noexcept
{
    card.loaded = false;
    card.dirty = false;
    card.unconfirmed = unconfirmed;
}

}

void DiskCardStore::SetCardPath(int port, std::filesystem::path path)
{
    if (ValidPort(port))
    {
        card_paths_[static_cast<std::size_t>(port)] = std::move(path);
    }
}

std::filesystem::path DiskCardStore::CardPath(int port) const
{
    const auto idx = static_cast<std::size_t>(port == 0 ? 0 : 1);
    if (!card_paths_[idx].empty())
    {
        return card_paths_[idx].is_absolute() || save_dir_.empty() ? card_paths_[idx]
                                                                   : save_dir_ / card_paths_[idx];
    }
    return save_dir_ / (port == 0 ? "card1.mcr" : "card2.mcr");
}

void DiskCardStore::EnsureReady()
{
    std::error_code ec;
    const auto mkdir = [&](const std::filesystem::path& dir)
    {
        if (!dir.empty() && (std::filesystem::create_directories(dir, ec), ec))
        {
            core::Log::Warn("memcard", R"(cannot create save directory "{}": {})", dir.string(),
                            ec.message());
        }
    };
    mkdir(save_dir_);
    for (int port = 0; port < mem_card_port_count; ++port)
    {
        if (!card_paths_[static_cast<std::size_t>(port)].empty())
        {
            mkdir(CardPath(port).parent_path());
        }
    }
}

CardReadStatus DiskCardStore::Read(int port, std::vector<std::uint8_t>& out)
{
    const std::filesystem::path target = CardPath(port);
    std::error_code ec;
    if (target.empty() || !std::filesystem::exists(target, ec))
    {
        return CardReadStatus::Missing;
    }
    const auto bytes = core::ReadFileBytes(target);
    if (!bytes)
    {
        core::Log::Warn("memcard", R"(cannot read "{}"; using a blank card)", target.string());
        return CardReadStatus::Error;
    }
    out = *bytes;
    return CardReadStatus::Ok;
}

bool DiskCardStore::Write(int port, std::span<const std::uint8_t> data)
{
    const std::filesystem::path target = CardPath(port);
    if (target.empty())
    {
        return true;
    }
    if (const auto written = core::WriteFileAtomic(target, data); !written)
    {
        core::Log::Warn("memcard", "{}", written.error());
        return false;
    }
    return true;
}

bool MemoryCards::PersistCard(int port)
{
    CardImage& card = cards_[static_cast<std::size_t>(port)];
    if (disk_store_.Active() && !disk_store_.Write(port, card.data))
    {
        return false;
    }
    card.dirty = false;
    return true;
}

void MemoryCards::EnsureCardLoaded(int port)
{
    CardImage& card = cards_[static_cast<std::size_t>(port)];
    if (card.loaded)
    {
        return;
    }
    std::vector<std::uint8_t> bytes;
    const CardReadStatus status =
        disk_store_.Active() ? disk_store_.Read(port, bytes) : CardReadStatus::Missing;
    if (status == CardReadStatus::Ok)
    {
        if (bytes.size() != card.data.size())
        {
            core::Log::Warn("memcard",
                            "card {} has unexpected size {} (expected {}); using a blank card",
                            port + 1, bytes.size(), card.data.size());
        }
        else
        {
            std::memcpy(card.data.data(), bytes.data(), card.data.size());
            if (VerifyHeader(card.data))
            {
                card.loaded = true;
                card.dirty = false;
                return;
            }
            core::Log::Warn("memcard", "card {} has an invalid header; using a blank card",
                            port + 1);
        }
    }
    FormatCardData(card.data);
    card.loaded = true;
    card.dirty = false;
    if (disk_store_.Active() && status == CardReadStatus::Missing)
    {
        (void)PersistCard(port);
    }
}

MemoryCards::OpenFile* MemoryCards::LookupFd(int fd)
{
    const int index = fd - card_fd_base;
    if (index < 0 || index >= max_open_files)
    {
        return nullptr;
    }
    OpenFile& file = files_[static_cast<std::size_t>(index)];
    return file.in_use ? &file : nullptr;
}

void MemoryCards::RaiseEvent(std::uint32_t desc, std::uint32_t spec) const
{
    PsxBackend_KernelRaise(desc, spec);
}

void MemoryCards::PaceVBlanks(int vblanks)
{
    if (vblanks <= 0 || !IsInGameFiber())
    {
        return;
    }
    for (int i = 0; i < vblanks; ++i)
    {
        YieldOneVBlank();
    }
}

std::int32_t MemoryCards::RaiseCardOp(std::uint32_t sw_desc, std::int32_t chan, int vblanks)
{
    if (!ValidateChan(chan))
    {
        return 0;
    }
    PaceVBlanks(vblanks);
    std::uint32_t spec = (chan & chan_card_mask) != 0 ? EvSpTIMOUT : EvSpIOE;
    if ((chan & chan_card_mask) == 0)
    {
        CardImage& card = cards_[static_cast<std::size_t>(chan >> chan_port_shift)];
        if (suppress_new_)
        {
            suppress_new_ = false;
            card.unconfirmed = false;
        }
        else if (card.unconfirmed)
        {
            spec = EvSpNEW;
            if (sw_desc == 0U)
            {
                card.unconfirmed = false;
            }
        }
    }
    if (sw_desc != 0)
    {
        RaiseEvent(sw_desc, spec);
    }
    RaiseEvent(HwCARD, spec);
    return 1;
}

std::int32_t MemoryCards::TransferCardSector(std::int32_t chan, std::int32_t block,
                                             std::uint8_t* buf, bool is_write)
{
    if (!ValidateChan(chan) || block < 0 || std::cmp_greater_equal(block, mem_card_frame_count))
    {
        return 0;
    }
    if ((chan & chan_card_mask) == 0 && buf != nullptr)
    {
        const int port = static_cast<int>(chan >> chan_port_shift);
        EnsureCardLoaded(port);
        CardImage& card = cards_[static_cast<std::size_t>(port)];
        std::uint8_t* frame =
            FramePtr(std::span<std::uint8_t>(card.data), static_cast<std::size_t>(block));
        if (is_write)
        {
            std::memcpy(frame, buf, mem_card_frame_size);
            card.dirty = true;
            PersistCard(port);
        }
        else
        {
            std::memcpy(buf, frame, mem_card_frame_size);
        }
    }
    return RaiseCardOp(0, chan,
                       is_write ? mem_card_write_frame_v_blanks : mem_card_read_frame_v_blanks);
}

bool MemoryCards::AdvanceSearch(MemCardDirEntry& out_entry)
{
    if (!search_.active)
    {
        return false;
    }
    EnsureCardLoaded(search_.port);
    const auto data =
        std::span<const std::uint8_t>(cards_[static_cast<std::size_t>(search_.port)].data);
    while (std::cmp_less(search_.next_slot, mem_card_slot_count))
    {
        const int slot = search_.next_slot++;
        const std::uint8_t* entry = FramePtr(data, static_cast<std::size_t>(slot) + 1);
        if (core::ReadLe32(entry) != block_state_in_use_first)
        {
            continue;
        }
        const std::string_view name = SlotName(entry);
        if (!WildcardMatch(search_.pattern, name))
        {
            continue;
        }
        out_entry = MemCardDirEntry{};
        std::memcpy(out_entry.name.data(), name.data(), std::min(name.size(), dir_name_capacity));
        out_entry.attr = static_cast<std::int32_t>(block_state_in_use_first);
        out_entry.size = static_cast<std::int32_t>(core::ReadLe32(entry + dir_size_offset));
        return true;
    }
    search_.active = false;
    return false;
}

int MemoryCards::CreateCardFile(CardImage& card, int port, int existing_slot, std::string_view name,
                                int flag)
{
    const auto requested = static_cast<std::size_t>((static_cast<unsigned>(flag) >> 16U) & 0xFFFFU);
    const std::size_t blocks = requested == 0 ? 1U : requested;
    if (blocks > mem_card_slot_count)
    {
        return -1;
    }
    const std::size_t available = CountFreeSlots(card.data);
    std::size_t dir_writes = 0;
    if (existing_slot >= 0)
    {
        if ((flag & 0x0400) == 0)
        {
            return -1;
        }
        std::array<int, mem_card_slot_count> chain{};
        if (available + CollectBlockChain(card.data, existing_slot, chain) < blocks)
        {
            return -1;
        }
        dir_writes += EraseFile(card.data, card.dirty, existing_slot);
    }
    else if (available < blocks)
    {
        return -1;
    }
    const int slot = AllocateFile(card.data, card.dirty, name, blocks);
    if (slot >= 0)
    {
        dir_writes += blocks;
        PersistCard(port);
    }
    PaceVBlanks(static_cast<int>(dir_writes) * mem_card_write_frame_v_blanks);
    return slot;
}

std::int32_t MemoryCards::TransferCardFd(int fd, void* buf, std::size_t count, bool is_write)
{
    OpenFile* file = LookupFd(fd);
    if (file == nullptr || buf == nullptr)
    {
        return -1;
    }
    EnsureCardLoaded(file->port);
    CardImage& card = cards_[static_cast<std::size_t>(file->port)];
    std::array<int, mem_card_slot_count> chain{};
    const std::size_t max_bytes = FileMaxBytes(card.data, file->first_slot, file->size, chain);
    const std::uint32_t start = file->offset;
    const std::size_t length = std::min(count, max_bytes - std::min<std::size_t>(start, max_bytes));
    const bool is_async = (file->flags & 0x8000) != 0;
    const auto fail = [&]
    {
        if (is_async)
        {
            RaiseEvent(SwCARD, EvSpERROR);
        }
        return -1;
    };
    if (is_write && length < count)
    {
        return fail();
    }
    const auto copy = [&](std::uint8_t* host_buf, bool to_card)
    {
        for (std::size_t done = 0; done < length;)
        {
            const std::size_t offset = start + done;
            const std::size_t in_block = offset % mem_card_block_size;
            const std::size_t chunk = std::min(length - done, mem_card_block_size - in_block);
            std::uint8_t* card_ptr =
                card.data.data() +
                ((static_cast<std::size_t>(chain[offset / mem_card_block_size]) + 1U) *
                 mem_card_block_size) +
                in_block;
            std::memcpy(to_card ? card_ptr : host_buf + done, to_card ? host_buf + done : card_ptr,
                        chunk);
            done += chunk;
        }
    };
    auto* bytes_buf = static_cast<std::uint8_t*>(buf);
    bool persisted = true;
    if (is_write && length > 0)
    {
        std::vector<std::uint8_t> previous(length);
        const bool was_dirty = card.dirty;
        copy(previous.data(), false);
        copy(bytes_buf, true);
        card.dirty = true;
        persisted = PersistCard(file->port);
        if (!persisted)
        {
            copy(previous.data(), true);
            card.dirty = was_dirty;
        }
    }
    else if (!is_write)
    {
        copy(bytes_buf, false);
    }
    if (persisted)
    {
        file->offset = start + static_cast<std::uint32_t>(length);
    }
    const std::size_t frames = (length + mem_card_frame_size - 1U) / mem_card_frame_size;
    PaceVBlanks(static_cast<int>(frames) *
                (is_write ? mem_card_write_frame_v_blanks : mem_card_read_frame_v_blanks));
    if (!persisted)
    {
        return fail();
    }
    if (is_async)
    {
        RaiseEvent(SwCARD, EvSpIOE);
    }
    return static_cast<std::int32_t>(length);
}

void MemoryCards::Configure(const std::filesystem::path& save_dir)
{
    disk_store_.SetSaveDir(save_dir);
    if (disk_store_.Active())
    {
        disk_store_.EnsureReady();
    }
    Reset();
}

void MemoryCards::SetCardPath(int port, const std::filesystem::path& path)
{
    if (!ValidPort(port))
    {
        return;
    }
    disk_store_.SetCardPath(port, path);
    if (disk_store_.Active())
    {
        disk_store_.EnsureReady();
    }
    CardImage& card = cards_[static_cast<std::size_t>(port)];
    if (card.loaded && card.dirty)
    {
        (void)PersistCard(port);
    }
    ClearPortHandles(files_, search_, port);
    ResetCardState(card, true);
    EnsureCardLoaded(port);
}

void MemoryCards::FlushDirty()
{
    for (int port = 0; port < port_count; ++port)
    {
        if (const CardImage& card = cards_[static_cast<std::size_t>(port)];
            card.loaded && card.dirty)
        {
            (void)PersistCard(port);
        }
    }
}

void MemoryCards::Reset()
{
    FlushDirty();
    ClearPortHandles(files_, search_, -1);
    suppress_new_ = false;
    for (int port = 0; port < port_count; ++port)
    {
        ResetCardState(cards_[static_cast<std::size_t>(port)], false);
        EnsureCardLoaded(port);
    }
}

void MemoryCards::NewCard() noexcept
{
    suppress_new_ = true;
}

void MemoryCards::BuInit()
{
    for (int port = 0; port < port_count; ++port)
    {
        EnsureCardLoaded(port);
    }
}

std::span<const std::uint8_t> MemoryCards::Data(int port)
{
    if (!ValidPort(port))
    {
        return {};
    }
    EnsureCardLoaded(port);
    return cards_[static_cast<std::size_t>(port)].data;
}

std::int32_t MemoryCards::CardInfo(std::int32_t chan)
{
    return RaiseCardOp(SwCARD, chan, mem_card_info_v_blanks);
}

std::int32_t MemoryCards::CardLoad(std::int32_t chan)
{
    const int vblanks = (chan & chan_card_mask) == 0
                            ? (mem_card_load_frames * mem_card_read_frame_v_blanks)
                            : mem_card_info_v_blanks;
    return RaiseCardOp(SwCARD, chan, vblanks);
}

std::int32_t MemoryCards::ReadSector(std::int32_t chan, std::int32_t block, std::uint8_t* buf)
{
    return TransferCardSector(chan, block, buf, false);
}

std::int32_t MemoryCards::WriteSector(std::int32_t chan, std::int32_t block,
                                      const std::uint8_t* buf)
{
    return TransferCardSector(chan, block, const_cast<std::uint8_t*>(buf), true);
}

bool MemoryCards::FirstFile(const char* dir_path, MemCardDirEntry& out_entry)
{
    const auto parsed =
        dir_path != nullptr ? ParseBuPath(dir_path, true) : std::optional<ParsedPath>{};
    if (!parsed)
    {
        return false;
    }
    search_ = SearchState{true, parsed->port, 0, std::string(parsed->name)};
    return AdvanceSearch(out_entry);
}

bool MemoryCards::NextFile(MemCardDirEntry& out_entry)
{
    return AdvanceSearch(out_entry);
}

std::int32_t MemoryCards::Erase(const char* path)
{
    const auto parsed = path != nullptr ? ParseBuPath(path, false) : std::optional<ParsedPath>{};
    if (!parsed || parsed->name.empty())
    {
        return 0;
    }
    EnsureCardLoaded(parsed->port);
    CardImage& card = cards_[static_cast<std::size_t>(parsed->port)];
    const int slot = FindFileSlot(
        card.data, parsed->name.substr(0, std::min(parsed->name.size(), dir_name_capacity)));
    if (slot < 0)
    {
        return 0;
    }
    CloseMatchingFiles(files_, parsed->port, slot);
    const std::size_t freed = EraseFile(card.data, card.dirty, slot);
    PersistCard(parsed->port);
    PaceVBlanks(static_cast<int>(freed) * mem_card_write_frame_v_blanks);
    return 1;
}

std::int32_t MemoryCards::Format(const char* fs)
{
    const auto parsed = fs != nullptr ? ParseBuPath(fs, true) : std::optional<ParsedPath>{};
    if (!parsed || !parsed->name.empty())
    {
        return 0;
    }
    ClearPortHandles(files_, search_, parsed->port);
    CardImage& card = cards_[static_cast<std::size_t>(parsed->port)];
    FormatCardData(card.data);
    card.loaded = true;
    card.dirty = true;
    card.unconfirmed = false;
    PersistCard(parsed->port);
    PaceVBlanks(mem_card_format_frames * mem_card_write_frame_v_blanks);
    return 1;
}

int MemoryCards::Open(const char* devname, int flag)
{
    const auto parsed =
        devname != nullptr ? ParseBuPath(devname, false) : std::optional<ParsedPath>{};
    if (!parsed || parsed->name.empty())
    {
        return -1;
    }
    EnsureCardLoaded(parsed->port);
    CardImage& card = cards_[static_cast<std::size_t>(parsed->port)];
    const std::string_view name =
        parsed->name.substr(0, std::min(parsed->name.size(), dir_name_capacity));
    int slot = FindFileSlot(card.data, name);
    if ((flag & 0x0200) != 0)
    {
        slot = CreateCardFile(card, parsed->port, slot, name, flag);
    }
    if (slot < 0)
    {
        return -1;
    }
    const std::uint32_t size = core::ReadLe32(
        FramePtr(std::span<const std::uint8_t>(card.data), static_cast<std::size_t>(slot) + 1) +
        dir_size_offset);
    for (int i = 0; i < max_open_files; ++i)
    {
        if (!files_[static_cast<std::size_t>(i)].in_use)
        {
            files_[static_cast<std::size_t>(i)] = {true, parsed->port, slot, size, 0, flag};
            return card_fd_base + i;
        }
    }
    return -1;
}

std::int32_t MemoryCards::Read(int fd, void* buf, std::size_t count)
{
    return TransferCardFd(fd, buf, count, false);
}

std::int32_t MemoryCards::Write(int fd, const void* buf, std::size_t count)
{
    return TransferCardFd(fd, const_cast<void*>(buf), count, true);
}

int MemoryCards::Close(int fd)
{
    OpenFile* file = LookupFd(fd);
    if (file == nullptr)
    {
        return -1;
    }
    if (cards_[static_cast<std::size_t>(file->port)].dirty)
    {
        PersistCard(file->port);
    }
    *file = OpenFile{};
    return 0;
}

std::uint32_t MemoryCards::Lseek(int fd, std::uint32_t offset, int flag)
{
    constexpr std::uint32_t seek_error = ~std::uint32_t{0U};
    OpenFile* file = LookupFd(fd);
    if (file == nullptr)
    {
        return seek_error;
    }
    EnsureCardLoaded(file->port);
    std::array<int, mem_card_slot_count> chain{};
    const std::size_t max_bytes = FileMaxBytes(cards_[static_cast<std::size_t>(file->port)].data,
                                               file->first_slot, file->size, chain);
    const auto signed_offset = static_cast<std::int32_t>(offset);
    const std::int64_t target =
        flag == SEEK_SET
            ? static_cast<std::int64_t>(offset)
            : (flag == SEEK_CUR
                   ? (static_cast<std::int64_t>(file->offset) + signed_offset)
                   : (flag == SEEK_END ? (static_cast<std::int64_t>(max_bytes) + signed_offset)
                                       : -1));
    if (target < 0 || std::cmp_greater(target, max_bytes))
    {
        return seek_error;
    }
    file->offset = static_cast<std::uint32_t>(target);
    return file->offset;
}

std::filesystem::path ResolveSaveDir(const std::filesystem::path& settings_dir)
{
    if (const char* env_dir = core::GetEnv("BOF3_SAVE_DIR");
        env_dir != nullptr && env_dir[0] != '\0')
    {
        return {env_dir};
    }
    return settings_dir.empty() ? std::filesystem::path{} : (settings_dir / "saves");
}

void ConfigureMemCards(const std::filesystem::path& save_dir)
{
    ActiveConsole()->memcards.Configure(save_dir);
}

void SetMemCardPath(int port, const std::filesystem::path& path)
{
    ActiveConsole()->memcards.SetCardPath(port, path);
}

}

// NOLINTBEGIN(bugprone-reserved-identifier,readability-identifier-naming)
extern "C"
{
    void _bu_init(void)
    {
        psx::ActiveConsole()->memcards.BuInit();
    }

    std::int32_t _card_info(std::int32_t chan)
    {
        return psx::ActiveConsole()->memcards.CardInfo(chan);
    }

    std::int32_t _card_load(std::int32_t chan)
    {
        return psx::ActiveConsole()->memcards.CardLoad(chan);
    }

    void _new_card(void)
    {
        psx::ActiveConsole()->memcards.NewCard();
    }

    void InitCARD2([[maybe_unused]] psx_long_t val) {}

    std::int32_t StartCARD2(void)
    {
        return 1;
    }

    std::int32_t StopCARD2(void)
    {
        return 1;
    }

    void _ExitCard(void) {}

    std::int32_t _card_write(std::int32_t chan, std::int32_t block, unsigned char* buf)
    {
        return psx::ActiveConsole()->memcards.WriteSector(chan, block, buf);
    }

    std::int32_t _card_read(std::int32_t chan, std::int32_t block, unsigned char* buf)
    {
        return psx::ActiveConsole()->memcards.ReadSector(chan, block, buf);
    }

    struct DIRENTRY* my_firstfile(const char* dir_path, struct DIRENTRY* first_entry)
    {
        psx::MemCardDirEntry entry{};
        return psx::FillDirEntry(first_entry != nullptr &&
                                     psx::ActiveConsole()->memcards.FirstFile(dir_path, entry),
                                 entry, first_entry);
    }

    struct DIRENTRY* my_nextfile(struct DIRENTRY* out_entry)
    {
        psx::MemCardDirEntry entry{};
        return psx::FillDirEntry(out_entry != nullptr &&
                                     psx::ActiveConsole()->memcards.NextFile(entry),
                                 entry, out_entry);
    }

    psx_long_t my_erase(char* path)
    {
        return psx::ActiveConsole()->memcards.Erase(path);
    }

    psx_long_t my_format(char* fs)
    {
        return psx::ActiveConsole()->memcards.Format(fs);
    }

    int PsxBackend_Open(const char* devname, int flag PSYQ_OPEN_EXTRA_ARGS)
    {
        return psx::ActiveConsole()->memcards.Open(devname, flag);
    }

    psx_io_read_ret_t PsxBackend_Read(psx_io_read_fd_t fd, void* buf, psx_io_read_count_t n)
    {
        if constexpr (std::is_signed_v<psx_io_read_count_t>)
        {
            // cmp_less keeps MinGW GCC from warning that an unsigned n is never below zero.
            if (std::cmp_less(n, 0))
            {
                return -1;
            }
        }
        return static_cast<psx_io_read_ret_t>(psx::ActiveConsole()->memcards.Read(
            static_cast<int>(fd), buf, static_cast<std::size_t>(n)));
    }

    int PsxBackend_Write(int fd, psx_io_write_buf_t buf, psx_io_write_count_t n)
    {
        if constexpr (std::is_signed_v<psx_io_write_count_t>)
        {
            // cmp_less keeps MinGW GCC from warning that an unsigned n is never below zero.
            if (std::cmp_less(n, 0))
            {
                return -1;
            }
        }
        return static_cast<int>(
            psx::ActiveConsole()->memcards.Write(fd, buf, static_cast<std::size_t>(n)));
    }

    int PsxBackend_Close(int fd)
    {
        return psx::ActiveConsole()->memcards.Close(fd);
    }

    unsigned long PsxBackend_Lseek(int fd, unsigned int offset, int flag)
    {
        return psx::ActiveConsole()->memcards.Lseek(fd, offset, flag);
    }

    long PsxBackend_Ioctl([[maybe_unused]] int fd, [[maybe_unused]] int com,
                          [[maybe_unused]] int arg)
    {
        return -1;
    }
}
// NOLINTEND(bugprone-reserved-identifier,readability-identifier-naming)
