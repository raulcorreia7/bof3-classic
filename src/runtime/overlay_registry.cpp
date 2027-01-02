#include "runtime/overlay_registry.h"

#include "base/log.h"
#include "runtime/game.h"

#include <algorithm>
#include <cstddef>
#include <cstdint>
#include <cstdlib>
#include <format>
#include <optional>
#include <span>
#include <string>
#include <string_view>
#include <vector>

namespace machine
{
namespace
{
const OverlayRegistry* active_registry = nullptr;
}

OverlayRegistry::OverlayRegistry(std::span<const ProgramImage> images)
    : images_(images.begin(), images.end()), prev_active_(active_registry)
{
    active_registry = this;
    installed_.reserve(images_.size());
}

OverlayRegistry::~OverlayRegistry()
{
    if (active_registry == this)
    {
        active_registry = prev_active_;
    }
}

const OverlayRegistry* OverlayRegistry::Active() noexcept
{
    return active_registry;
}

std::string FormatUnboundCall(const OverlayRegistry* registry, std::uint32_t address,
                              const char* name)
{
    std::string loaded;
    if (registry != nullptr)
    {
        for (const ProgramImage* image : registry->Installed())
        {
            if (!loaded.empty())
            {
                loaded += ", ";
            }
            loaded += (image != nullptr && image->name != nullptr) ? image->name : "<unnamed>";
        }
    }
    if (loaded.empty())
    {
        loaded = "none";
    }
    const char* sym = (name != nullptr && name[0] != '\0') ? name : "<unknown>";
    return std::format("unbound overlay call to {} (0x{:08X}); loaded images: [{}]", sym, address,
                       loaded);
}

std::optional<std::uint32_t> OverlayRegistry::ImageIndex(const ProgramImage& image) const
{
    if (images_.empty())
    {
        return std::nullopt;
    }
    const ProgramImage* base = images_.data();
    const ProgramImage* target = &image;
    if (target < base || target >= base + images_.size())
    {
        return std::nullopt;
    }
    return static_cast<std::uint32_t>(target - base);
}

const ProgramImage* OverlayRegistry::Find(std::uint32_t destination, std::uint32_t first_word) const
{
    if (first_word == 0)
    {
        return nullptr;
    }
    return FindImage(
        [&](const ProgramImage& image)
        {
            return image.IsActivatable() && image.destination == destination &&
                   image.first_word == first_word;
        });
}

const ProgramImage* OverlayRegistry::Named(const char* name) const
{
    if (name == nullptr)
    {
        return nullptr;
    }
    return FindImage([&](const ProgramImage& image)
                     { return image.name != nullptr && std::string_view(image.name) == name; });
}

void OverlayRegistry::Activate(const ProgramImage& image, bool reset_mutable)
{
    if (std::ranges::find(installed_, &image) != installed_.end())
    {
        return;
    }
    if (const auto idx = ImageIndex(image); idx.has_value() && slot_hooks_.on_activate != nullptr)
    {
        slot_hooks_.on_activate(*idx, reset_mutable);
    }
    installed_.push_back(&image);
}

void OverlayRegistry::ForgetOverlapping(std::uint32_t begin, std::uint32_t end)
{
    for (std::size_t i = installed_.size(); i > 0U; --i)
    {
        const ProgramImage* const image = installed_[i - 1U];
        if (image->is_resident)
        {
            continue;
        }
        if (image->HasCodeRange() && begin < image->code_end && image->code_begin < end)
        {
            Forget(*image);
        }
    }
}

void OverlayRegistry::Forget(const ProgramImage& image)
{
    if (slot_hooks_.on_forget != nullptr)
    {
        if (const auto idx = ImageIndex(image); idx.has_value())
        {
            slot_hooks_.on_forget(*idx);
        }
    }
    std::erase(installed_, &image);
}

}

// NOLINTBEGIN(readability-identifier-naming)
extern "C" [[noreturn]] void bof3_unbound_call(std::uint32_t address, const char* name)
{
    core::Log::Error("game", "{}",
                     machine::FormatUnboundCall(machine::OverlayRegistry::Active(), address, name));
    core::Log::Flush();
    std::abort();
}

// NOLINTEND(readability-identifier-naming)
