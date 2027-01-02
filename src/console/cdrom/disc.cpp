#include "console/cdrom/disc.h"

#include "base/strings.h"
#include "console/cdrom/bcd.h"

#include <algorithm>
#include <array>
#include <cctype>
#include <cstddef>
#include <cstdint>
#include <filesystem>
#include <format>
#include <limits>
#include <memory>
#include <optional>
#include <span>
#include <string>
#include <string_view>
#include <system_error>
#include <vector>

namespace psx
{
namespace
{

std::optional<std::filesystem::path> SingleCueIn(const std::filesystem::path& folder)
{
    std::optional<std::filesystem::path> cue;
    std::error_code ec;
    for (const auto& entry : std::filesystem::directory_iterator(folder, ec))
    {
        if (!core::EqualsIgnoreCaseAscii(entry.path().extension().string(), ".cue"))
        {
            continue;
        }
        if (cue)
        {
            return std::nullopt;
        }
        cue = entry.path();
    }
    return cue;
}

std::unique_ptr<DiscSource> OpenCandidate(const std::filesystem::path& candidate,
                                          std::string_view boot_exe)
{
    std::error_code ec;
    if (std::filesystem::is_regular_file(candidate, ec))
    {
        const auto ext = candidate.extension().string();
        for (const std::string_view bin_ext : {".bin", ".iso", ".img", ".bfs"})
        {
            if (core::EqualsIgnoreCaseAscii(ext, bin_ext))
            {
                return OpenBinImage(candidate);
            }
        }
        return core::EqualsIgnoreCaseAscii(ext, ".cue") ? OpenCueImage(candidate) : nullptr;
    }
    if (!std::filesystem::is_directory(candidate, ec))
    {
        return nullptr;
    }
    if (HoldsExtractedDisc(candidate, boot_exe))
    {
        return OpenExtractedTree(candidate, boot_exe);
    }
    const auto cue = SingleCueIn(candidate);
    return cue ? OpenCueImage(*cue) : nullptr;
}

}

std::optional<std::vector<std::uint8_t>> DiscSource::ReadFile(std::string_view path)
{
    const auto file = Find(path);
    if (!file)
    {
        return std::nullopt;
    }
    const std::uint32_t last_sector = file->size == 0U ? 0U : (file->size - 1U) / sector_size;
    if (last_sector > std::numeric_limits<std::uint32_t>::max() - file->lba)
    {
        return std::nullopt;
    }
    std::vector<std::uint8_t> data;
    std::array<std::uint8_t, raw_sector_size> scratch{};
    for (std::uint32_t offset = 0U; offset < file->size;)
    {
        const std::uint32_t count = std::min(sector_size, file->size - offset);
        const std::span<const std::uint8_t> view =
            SectorView(file->lba + (offset / sector_size), scratch);
        if (view.size() < xa_user_offset + count)
        {
            return std::nullopt;
        }
        const auto payload = view.subspan(xa_user_offset, count);
        data.insert(data.end(), payload.begin(), payload.end());
        offset += count;
    }
    return data;
}

std::unique_ptr<DiscSource> LocateDisc(std::span<const std::filesystem::path> candidates,
                                       std::string_view boot_exe)
{
    for (const std::filesystem::path& candidate : candidates)
    {
        if (!candidate.empty())
        {
            if (auto source = OpenCandidate(candidate, boot_exe))
            {
                return source;
            }
        }
    }
    return nullptr;
}

std::string NormalizeDiscPath(std::string_view path)
{
    std::string out(path.size(), '\0');
    out.resize(NormalizeDiscPathInto(path, out.data(), out.size()));
    return out;
}

std::optional<std::string> SerialInSystemCnf(std::string_view text)
{
    constexpr std::string_view shape = "AAAA_000.00";
    for (std::size_t at = 0U; at + shape.size() <= text.size(); ++at)
    {
        bool ok = true;
        for (std::size_t i = 0U; i < shape.size() && ok; ++i)
        {
            const char ch = text[at + i];
            const auto uc = static_cast<unsigned char>(ch);
            const char pat = shape[i];
            ok = pat == 'A' ? (std::isalpha(uc) != 0)
                            : (pat == '0' ? (std::isdigit(uc) != 0) : (ch == pat));
        }
        if (ok)
        {
            return std::format("{}-{}{}", text.substr(at, 4U), text.substr(at + 5U, 3U),
                               text.substr(at + 9U, 2U));
        }
    }
    return std::nullopt;
}

DiscVerifyResult VerifyDisc(DiscSource& disc, std::string_view expected_serial,
                            std::string_view boot_exe)
{
    const auto system = disc.ReadFile("SYSTEM.CNF");
    if (!system)
    {
        return {.ok = false, .found_serial = std::nullopt, .reason = "SYSTEM.CNF is missing"};
    }
    const auto found =
        SerialInSystemCnf({reinterpret_cast<const char*>(system->data()), system->size()});
    if (found != expected_serial)
    {
        return {.ok = false,
                .found_serial = found,
                .reason = std::format("SYSTEM.CNF does not boot {}", expected_serial)};
    }
    if (!disc.Find(boot_exe))
    {
        return {
            .ok = false, .found_serial = found, .reason = std::format("{} is missing", boot_exe)};
    }
    return {.ok = true, .found_serial = found, .reason = {}};
}

}
