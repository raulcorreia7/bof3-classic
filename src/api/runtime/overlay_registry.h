#pragma once

#include "runtime/images.h"

#include <cstdint>
#include <optional>
#include <span>
#include <string>
#include <vector>

namespace machine
{
class OverlayRegistry
{
public:
    struct SlotHooks
    {
        void (*on_activate)(std::uint32_t image_index, bool reset_mutable) = nullptr;
        void (*on_forget)(std::uint32_t image_index) = nullptr;
        void (*on_forget_all)() = nullptr;
    };

    explicit OverlayRegistry(std::span<const ProgramImage> images);
    ~OverlayRegistry();
    OverlayRegistry(const OverlayRegistry&) = delete;
    OverlayRegistry& operator=(const OverlayRegistry&) = delete;
    OverlayRegistry(OverlayRegistry&&) = delete;
    OverlayRegistry& operator=(OverlayRegistry&&) = delete;

    [[nodiscard]] static const OverlayRegistry* Active() noexcept;
    [[nodiscard]] std::string FormatUnboundCall(std::uint32_t address, const char* name) const;

    [[nodiscard]] std::span<const ProgramImage> All() const { return m_images; }

    [[nodiscard]] std::optional<std::uint32_t> ImageIndex(const ProgramImage& image) const;

    [[nodiscard]] const ProgramImage* Find(std::uint32_t destination,
                                           std::uint32_t first_word) const;
    [[nodiscard]] const ProgramImage* Named(const char* name) const;
    void Activate(const ProgramImage& image, bool reset_mutable = true);
    void ForgetOverlapping(std::uint32_t begin, std::uint32_t end);

    [[nodiscard]] std::span<const ProgramImage* const> Installed() const { return m_installed; }

    // No-op shims kept until src/game/emi.cpp drops these calls.
    void SetPendingTransferImage(std::optional<std::uint32_t> /*index*/) noexcept {}

    void NotifyChanged() const noexcept {}

    void SetSlotHooks(SlotHooks hooks) { m_slot_hooks = hooks; }

private:
    template <typename Pred> [[nodiscard]] const ProgramImage* FindImage(Pred&& pred) const
    {
        for (const ProgramImage& image : m_images)
        {
            if (pred(image))
            {
                return &image;
            }
        }
        return nullptr;
    }

    void Forget(const ProgramImage& image);

    std::vector<ProgramImage> m_images;
    std::vector<const ProgramImage*> m_installed;
    SlotHooks m_slot_hooks{};
    const OverlayRegistry* m_prev_active = nullptr;
};

[[nodiscard]] std::string FormatUnboundCall(const OverlayRegistry* registry, std::uint32_t address,
                                            const char* name);

} // namespace machine
