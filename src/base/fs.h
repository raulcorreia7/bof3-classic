#pragma once

#include <cstdint>
#include <cstdio>
#include <filesystem>
#include <memory>
#include <optional>
#include <span>
#include <string>
#include <vector>

namespace core
{

struct FileCloser
{
    void operator()(std::FILE* file) const noexcept
    {
        if (file != nullptr)
        {
            (void)std::fclose(file);
        }
    }
};

using UniqueFile = std::unique_ptr<std::FILE, FileCloser>;

[[nodiscard]] UniqueFile OpenFile(const std::filesystem::path& file_path, const char* mode);
[[nodiscard]] bool SeekFile(std::FILE* file, std::int64_t offset);

[[nodiscard]] std::optional<std::vector<std::uint8_t>>
ReadFileBytes(const std::filesystem::path& file_path, std::string* error_out = nullptr);
[[nodiscard]] bool WriteFileAtomic(const std::filesystem::path& file_path,
                                   std::span<const std::uint8_t> data,
                                   std::string* error_out = nullptr);

}
