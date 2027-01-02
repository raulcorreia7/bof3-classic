#pragma once

#include <cstdint>
#include <cstdio>
#include <expected>
#include <filesystem>
#include <memory>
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

[[nodiscard]] std::expected<std::vector<std::uint8_t>, std::string>
ReadFileBytes(const std::filesystem::path& file_path);
[[nodiscard]] std::expected<void, std::string>
WriteFileAtomic(const std::filesystem::path& file_path, std::span<const std::uint8_t> data);

}
