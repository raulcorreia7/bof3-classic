#include "runtime/overlay_registry.h"

#include "base/log.h"

#include "runtime/images.h"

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
const OverlayRegistry* s_active_registry = nullptr;
}

OverlayRegistry::OverlayRegistry(std::span<const ProgramImage> images)
    : m_images(images.begin(), images.end()), m_prev_active(s_active_registry)
{
    s_active_registry = this;
    m_installed.reserve(m_images.size());
}

OverlayRegistry::~OverlayRegistry()
{
    if (s_active_registry == this)
    {
        s_active_registry = m_prev_active;
    }
}

const OverlayRegistry* OverlayRegistry::Active() noexcept
{
    return s_active_registry;
}

std::string OverlayRegistry::FormatUnboundCall(std::uint32_t address, const char* name) const
{
    std::string loaded;
    for (const ProgramImage* image : m_installed)
    {
        if (!loaded.empty())
        {
            loaded += ", ";
        }
        loaded += (image != nullptr && image->name != nullptr) ? image->name : "<unnamed>";
    }
    if (loaded.empty())
    {
        loaded = "none";
    }
    const char* sym = (name != nullptr && name[0] != '\0') ? name : "<unknown>";
    return std::format("unbound overlay call to {} (0x{:08X}); loaded images: [{}]", sym, address,
                       loaded);
}

std::string FormatUnboundCall(const OverlayRegistry* registry, std::uint32_t address,
                              const char* name)
{
    if (registry != nullptr)
    {
        return registry->FormatUnboundCall(address, name);
    }
    const char* sym = (name != nullptr && name[0] != '\0') ? name : "<unknown>";
    return std::format("unbound overlay call to {} (0x{:08X}); loaded images: [none]", sym,
                       address);
}

std::optional<std::uint32_t> OverlayRegistry::ImageIndex(const ProgramImage& image) const
{
    if (m_images.empty())
    {
        return std::nullopt;
    }
    const ProgramImage* base = m_images.data();
    const ProgramImage* target = &image;
    if (target < base || target >= base + m_images.size())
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

const ProgramImage* OverlayRegistry::FindByEmi(std::int32_t emi_slot, std::int32_t emi_entry) const
{
    if (emi_slot < 0 || emi_entry < 0)
    {
        return nullptr;
    }
    return FindImage(
        [&](const ProgramImage& image)
        {
            return image.IsActivatable() && image.emi_slot == emi_slot &&
                   image.emi_entry == emi_entry;
        });
}

const ProgramImage* OverlayRegistry::Named(const char* name) const
{
    return FindImage([&](const ProgramImage& image)
                     { return std::string_view(image.name) == name; });
}

void OverlayRegistry::Activate(const ProgramImage& image, bool reset_mutable)
{
    if (IsInstalled(image))
    {
        return;
    }
    if (const auto idx = ImageIndex(image); idx.has_value() && m_slot_hooks.on_activate != nullptr)
    {
        m_slot_hooks.on_activate(*idx, reset_mutable);
    }
    m_installed.push_back(&image);
}

void OverlayRegistry::ForgetOverlapping(std::uint32_t begin, std::uint32_t end)
{
    for (std::size_t i = m_installed.size(); i > 0U; --i)
    {
        const ProgramImage* const image = m_installed[i - 1U];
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

void OverlayRegistry::ForgetAll()
{
    while (!m_installed.empty())
    {
        Forget(*m_installed.back());
    }
    if (m_slot_hooks.on_forget_all != nullptr)
    {
        m_slot_hooks.on_forget_all();
    }
}

bool OverlayRegistry::IsInstalled(const ProgramImage& image) const
{
    return std::ranges::find(m_installed, &image) != m_installed.end();
}

void OverlayRegistry::Forget(const ProgramImage& image)
{
    if (m_slot_hooks.on_forget != nullptr)
    {
        if (const auto idx = ImageIndex(image); idx.has_value())
        {
            m_slot_hooks.on_forget(*idx);
        }
    }
    std::erase(m_installed, &image);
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
