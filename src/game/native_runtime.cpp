#include "game/native_runtime.h"

#include "base/log.h"

#include "native_slots.h"
#include "runtime/images.h"
#include "runtime/overlay_registry.h"

#include <algorithm>
#include <cstddef>
#include <cstdint>
#include <span>
#include <vector>

// NOLINTBEGIN(readability-identifier-naming)
extern "C"
{
    void Area_RunSetupRecords(std::uint8_t* script);
    int Bof3SetupPartEndsStream(const std::uint8_t* bytes, std::size_t size, std::size_t* offset);
    void Port_RunAreaSetupRecords(std::uint8_t* script);
    std::uint32_t* Bof3NativeEmiStepPtr(void);
}

// NOLINTEND(readability-identifier-naming)

namespace bof3
{
namespace
{

struct NativeTables
{
    std::vector<machine::ProgramImage> images;
    std::vector<machine::StateRegion> regions;
};

void AppendImageRegions(const NativeImage& img, std::vector<machine::StateRegion>& regions)
{
    for (int c = 0; c < img.state_chunk_count; ++c)
    {
        const NativeStateChunk& chunk = img.state_chunks[c];
        for (int r = 0; r < chunk.count; ++r)
        {
            const NativeStateRegion& reg = chunk.regions[r];
            if (reg.ptr == nullptr || reg.size == 0UL)
            {
                continue;
            }
            regions.push_back(
                machine::StateRegion{.ptr = reg.ptr, .size = static_cast<std::size_t>(reg.size)});
        }
    }
}

NativeTables BuildNativeTables()
{
    native_state_capture_init();

    NativeTables tables;
    tables.images.reserve(static_cast<std::size_t>(native_image_count));
    for (int i = 0; i < native_image_count; ++i)
    {
        const NativeImage& img = native_images[i];
        tables.images.push_back(machine::ProgramImage{
            .name = img.id,
            .destination = static_cast<std::uint32_t>(img.lo),
            .first_word = static_cast<std::uint32_t>(img.module_id),
            .code_begin = static_cast<std::uint32_t>(img.lo),
            .code_end = static_cast<std::uint32_t>(img.hi),
            .is_resident = img.is_resident != 0,
        });
        AppendImageRegions(img, tables.regions);
    }

    return tables;
}

const NativeTables& Tables()
{
    static const NativeTables s_tables = BuildNativeTables();
    return s_tables;
}

void OnSlotActivate(std::uint32_t index, bool reset_mutable)
{
    const int image = static_cast<int>(index);
    if (image < 0 || image >= native_image_count)
    {
        return;
    }
    if (reset_mutable && native_images[image].is_resident == 0)
    {
        native_image_reset(image);
    }
    native_slot_load(image);
}

void OnSlotForget(std::uint32_t index)
{
    const int image = static_cast<int>(index);
    if (image < 0 || image >= native_image_count)
    {
        return;
    }
    native_slot_unload(image);
}

void OnSlotForgetAll()
{
    native_slot_reset();
}

bool RunSetupParts(std::uint8_t* script, std::size_t size, std::span<const NativeStateRegion> rest)
{
    const std::uint8_t* bytes = script;
    std::size_t offset = 0;
    std::vector<std::uint8_t> joined;
    const auto append = [&joined](const std::uint8_t* data, std::size_t count)
    {
        joined.reserve(joined.size() + count);
        for (std::size_t i = 0; i < count; ++i)
        {
            joined.push_back(data[i]);
        }
    };
    while (Bof3SetupPartEndsStream(bytes, size, &offset) == 0)
    {
        if (rest.empty())
        {
            return false;
        }
        append(bytes, size);
        bytes = static_cast<const std::uint8_t*>(rest.front().ptr);
        size = rest.front().size;
        rest = rest.subspan(1U);
    }
    if (!joined.empty())
    {
        append(bytes, size);
        script = joined.data();
    }
    Area_RunSetupRecords(script);
    return true;
}

}

extern "C" void Port_RunAreaSetupRecords(std::uint8_t* script)
{
    if (script == nullptr)
    {
        return;
    }
    const auto address = reinterpret_cast<std::uintptr_t>(script);
    const auto holds_script = [address](const NativeStateRegion& region)
    { return address - reinterpret_cast<std::uintptr_t>(region.ptr) < region.size; };
    for (const NativeImage& image :
         std::span(native_images, static_cast<std::size_t>(native_image_count)))
    {
        for (const NativeStateChunk& chunk :
             std::span(image.state_chunks, static_cast<std::size_t>(image.state_chunk_count)))
        {
            const std::span records(chunk.regions, static_cast<std::size_t>(chunk.count));
            const auto part = std::ranges::find_if(records, holds_script);
            if (part == records.end())
            {
                continue;
            }
            const std::size_t size =
                part->size - (address - reinterpret_cast<std::uintptr_t>(part->ptr));
            const auto next = static_cast<std::size_t>(part - records.begin()) + 1U;
            if (!RunSetupParts(script, size, records.subspan(next)))
            {
                core::Log::Error("game", "area setup stream has no end: {}", image.id);
            }
            return;
        }
    }
    Area_RunSetupRecords(script);
}

std::span<const machine::ProgramImage> NativeProgramImages()
{
    return Tables().images;
}

std::span<const machine::StateRegion> NativeStateRegions()
{
    return Tables().regions;
}

machine::OverlayRegistry::SlotHooks NativeSlotHooks()
{
    return {
        .on_activate = &OnSlotActivate,
        .on_forget = &OnSlotForget,
        .on_forget_all = &OnSlotForgetAll,
    };
}

int NativeFindImageByEmi(int emi_slot, int emi_entry) noexcept
{
    return native_find_image_by_emi(emi_slot, emi_entry);
}

std::uint32_t* NativeEmiStepPtr()
{
    return Bof3NativeEmiStepPtr();
}

void NativeResetAll()
{
    native_state_reset_all();
}

}
