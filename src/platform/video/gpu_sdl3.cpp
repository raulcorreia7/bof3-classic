#include "base/bits.h"
#include "base/endian.h"
#include "base/log.h"
#include "console/gpu/video.h"
#include "platform/video/psx_spv.h"
#include "platform/video/sdl_video_internal.h"
#include "platform/video/video.h"

#include <SDL3/SDL_error.h>
#include <SDL3/SDL_gpu.h>
#include <SDL3/SDL_properties.h>
#include <SDL3/SDL_rect.h>
#include <SDL3/SDL_video.h>

#include <algorithm>
#include <array>
#include <atomic>
#include <bit>
#include <cmath>
#include <cstddef>
#include <cstdint>
#include <cstring>
#include <format>
#include <memory>
#include <optional>
#include <string>
#include <string_view>
#include <type_traits>
#include <utility>

namespace host
{
namespace
{

template <typename T, void (*ReleaseFn)(SDL_GPUDevice*, T*)> class BoundHandle
{
public:
    constexpr BoundHandle() noexcept = default;

    constexpr BoundHandle(SDL_GPUDevice* dev, T* handle) noexcept
        : m_dev(handle != nullptr ? dev : nullptr), m_handle(handle)
    {
    }

    BoundHandle(BoundHandle&& other) noexcept
        : m_dev(std::exchange(other.m_dev, nullptr)),
          m_handle(std::exchange(other.m_handle, nullptr))
    {
    }

    BoundHandle& operator=(BoundHandle&& other) noexcept
    {
        if (this != &other)
        {
            Reset(std::exchange(other.m_dev, nullptr), std::exchange(other.m_handle, nullptr));
        }
        return *this;
    }

    BoundHandle(const BoundHandle&) = delete;
    BoundHandle& operator=(const BoundHandle&) = delete;

    ~BoundHandle() noexcept { Reset(); }

    void Reset(SDL_GPUDevice* dev = nullptr, T* handle = nullptr) noexcept
    {
        if (m_dev != nullptr && m_handle != nullptr)
        {
            ReleaseFn(m_dev, m_handle);
        }
        m_dev = handle != nullptr ? dev : nullptr;
        m_handle = handle;
    }

    [[nodiscard]] T* Get() const noexcept { return m_handle; }

    explicit operator bool() const noexcept { return m_handle != nullptr; }

private:
    SDL_GPUDevice* m_dev = nullptr;
    T* m_handle = nullptr;
};

using GpuDeviceHandle = std::unique_ptr<SDL_GPUDevice, decltype(&SDL_DestroyGPUDevice)>;
using GpuTextureHandle = BoundHandle<SDL_GPUTexture, SDL_ReleaseGPUTexture>;
using GpuBufferHandle = BoundHandle<SDL_GPUBuffer, SDL_ReleaseGPUBuffer>;
using GpuTransferBufferHandle = BoundHandle<SDL_GPUTransferBuffer, SDL_ReleaseGPUTransferBuffer>;
using GpuPipelineHandle = BoundHandle<SDL_GPUGraphicsPipeline, SDL_ReleaseGPUGraphicsPipeline>;
using GpuSamplerHandle = BoundHandle<SDL_GPUSampler, SDL_ReleaseGPUSampler>;
using GpuShaderHandle = BoundHandle<SDL_GPUShader, SDL_ReleaseGPUShader>;
using GpuFenceHandle = BoundHandle<SDL_GPUFence, SDL_ReleaseGPUFence>;
using GpuWindowClaimHandle = BoundHandle<SDL_Window, SDL_ReleaseWindowFromGPUDevice>;

constexpr int kVramWidth = 1024;
constexpr int kVramHeight = 512;
constexpr std::uint32_t kVramBytes =
    static_cast<std::uint32_t>(kVramWidth) * static_cast<std::uint32_t>(kVramHeight) * 4U;
constexpr std::size_t kMaxVertices = 4096U;
constexpr std::size_t kMaxIndices = (kMaxVertices / 4U) * 6U;
constexpr std::uint32_t kGpuRingAlign = 16U;
constexpr std::uint32_t kGpuRingSlots = 4U;

constexpr std::uint16_t kTpageMask = 0x01FFU;
constexpr std::uint16_t kTpagePolygonBit = 0x2000U;
constexpr std::uint16_t kTpageDitherBit = 0x4000U;
constexpr std::uint16_t kTpageNoTextureBit = 0x8000U;
constexpr std::uint8_t kSemiAlpha = 0x80U;
constexpr std::uint8_t kOpaqueAlpha = 0xFFU;
constexpr std::uint32_t kDefaultTwin = 0x0000FFFFU;

constexpr std::size_t kVramTileRows = 32U;
constexpr int kVramTileShift = 4;
constexpr int kVramTileCols = kVramWidth >> kVramTileShift;

constexpr std::array<std::uint16_t, 6> kQuadIdx = {0U, 1U, 2U, 2U, 1U, 3U};

using VramTileMask = std::array<std::uint64_t, kVramTileRows>;

struct GpuVertex
{
    std::int16_t x = 0;
    std::int16_t y = 0;
    std::int16_t u = 0;
    std::int16_t v = 0;
    std::uint16_t clut = 0;
    std::uint16_t tpage = 0;
    std::uint8_t r = 0;
    std::uint8_t g = 0;
    std::uint8_t b = 0;
    std::uint8_t a = 0;
    std::uint32_t twin = kDefaultTwin;
    std::int16_t u_min = 0;
    std::int16_t v_min = 0;
    std::int16_t u_max = 0;
    std::int16_t v_max = 0;
};

static_assert(std::is_trivially_copyable_v<GpuVertex>);

struct QuadDesc
{
    int x0 = 0;
    int y0 = 0;
    int x1 = 0;
    int y1 = 0;
    int u0 = 0;
    int v0 = 0;
    int u1 = 0;
    int v1 = 0;
    GpuVertex tmpl{};
    bool textured = false;
    bool semi = false;
    bool check_hazard = false;
    bool raw_vram = false;
};

enum class SurfaceState : std::uint8_t
{
    Active = 0,
    Lost = 1,
    RestorePending = 2,
};

constexpr Uint32 AlignRingBytes(Uint32 bytes) noexcept
{
    return (bytes + kGpuRingAlign - 1U) & ~(kGpuRingAlign - 1U);
}

constexpr std::uint32_t kVbufBatchBytes =
    static_cast<std::uint32_t>(kMaxVertices * sizeof(GpuVertex));
constexpr std::uint32_t kIbufBatchBytes =
    static_cast<std::uint32_t>(kMaxIndices * sizeof(std::uint16_t));
constexpr std::uint32_t kVbufRingBytes = kVbufBatchBytes * kGpuRingSlots;
constexpr std::uint32_t kIbufRingBytes = kIbufBatchBytes * kGpuRingSlots;
constexpr std::uint32_t kVtxTransferRingBytes =
    (AlignRingBytes(kVbufBatchBytes) + AlignRingBytes(kIbufBatchBytes)) * kGpuRingSlots;

SDL_GPUTextureLocation TexLoc(SDL_GPUTexture* tex, int x, int y) noexcept
{
    return {tex, 0U, 0U, static_cast<Uint32>(x), static_cast<Uint32>(y), 0U};
}

SDL_GPUTextureRegion TexRegion(SDL_GPUTexture* tex, const SDL_Rect& r) noexcept
{
    const auto u = [](int v) noexcept { return static_cast<Uint32>(v); };
    return {tex, 0U, 0U, u(r.x), u(r.y), 0U, u(r.w), u(r.h), 1U};
}

struct RingCursor
{
    Uint32 used = 0U;
    bool needs_cycle = true;

    void Reset() noexcept
    {
        used = 0U;
        needs_cycle = true;
    }

    [[nodiscard]] std::pair<Uint32, bool> Alloc(Uint32 bytes, Uint32 capacity) noexcept
    {
        const Uint32 aligned = AlignRingBytes(used);
        const bool cycle = needs_cycle || aligned + bytes > capacity;
        const Uint32 offset = cycle ? 0U : aligned;
        used = offset + bytes;
        needs_cycle = false;
        return {offset, cycle};
    }
};

SDL_Rect ClampToVram(const SDL_Rect& r) noexcept
{
    const int x0 = std::clamp(r.x, 0, kVramWidth);
    const int y0 = std::clamp(r.y, 0, kVramHeight);
    return {x0, y0, std::clamp(r.x + r.w, x0, kVramWidth) - x0,
            std::clamp(r.y + r.h, y0, kVramHeight) - y0};
}

SDL_Rect UnionRect(const SDL_Rect& a, const SDL_Rect& b) noexcept
{
    if (a.w <= 0 || a.h <= 0)
    {
        return b;
    }
    if (b.w <= 0 || b.h <= 0)
    {
        return a;
    }
    const int x0 = std::min(a.x, b.x);
    const int y0 = std::min(a.y, b.y);
    return {x0, y0, std::max(a.x + a.w, b.x + b.w) - x0, std::max(a.y + a.h, b.y + b.h) - y0};
}

std::uint64_t VramTileRowMask(int x0, int x1) noexcept
{
    const int t0 = std::clamp(x0 >> kVramTileShift, 0, kVramTileCols - 1);
    const int t1 = std::clamp((x1 - 1) >> kVramTileShift, t0, kVramTileCols - 1);
    const int count = t1 - t0 + 1;
    return count >= kVramTileCols
               ? ~0ULL
               : (((1ULL << static_cast<unsigned>(count)) - 1ULL) << static_cast<unsigned>(t0));
}

bool ApplyTileMask(VramTileMask* write_tiles, const VramTileMask* read_tiles, const SDL_Rect& area,
                   bool wrap_x = false) noexcept
{
    const SDL_Rect c = ClampToVram(area);
    if (c.w <= 0 || c.h <= 0)
    {
        return false;
    }
    std::uint64_t mask = VramTileRowMask(c.x, c.x + c.w);
    if (wrap_x && area.x + area.w > kVramWidth)
    {
        mask |= VramTileRowMask(0, std::min(area.x + area.w - kVramWidth, kVramWidth));
    }
    for (int row = c.y >> kVramTileShift; row <= (c.y + c.h - 1) >> kVramTileShift; ++row)
    {
        const auto idx = static_cast<std::size_t>(row);
        if (write_tiles != nullptr)
        {
            (*write_tiles)[idx] |= mask;
        }
        if (read_tiles != nullptr && ((*read_tiles)[idx] & mask) != 0ULL)
        {
            return true;
        }
    }
    return false;
}

void MarkTileBits(VramTileMask& tiles, const SDL_Rect& area, bool wrap_x = false) noexcept
{
    (void)ApplyTileMask(&tiles, nullptr, area, wrap_x);
}

bool OverlapsTileBits(const VramTileMask& tiles, const SDL_Rect& area, bool wrap_x = false) noexcept
{
    return ApplyTileMask(nullptr, &tiles, area, wrap_x);
}

bool TilesOverlap(const VramTileMask& a, const VramTileMask& b) noexcept
{
    for (std::size_t row = 0U; row < kVramTileRows; ++row)
    {
        if ((a[row] & b[row]) != 0ULL)
        {
            return true;
        }
    }
    return false;
}

SDL_Rect TileMaskBounds(const VramTileMask& tiles) noexcept
{
    std::uint64_t cols = 0ULL;
    int r0 = static_cast<int>(kVramTileRows);
    int r1 = -1;
    for (int row = 0; row < static_cast<int>(kVramTileRows); ++row)
    {
        if (const std::uint64_t bits = tiles[static_cast<std::size_t>(row)]; bits != 0ULL)
        {
            cols |= bits;
            r0 = std::min(r0, row);
            r1 = row;
        }
    }
    if (cols == 0ULL)
    {
        return {0, 0, 0, 0};
    }
    const int c0 = std::countr_zero(cols);
    const int c1 = (kVramTileCols - 1) - std::countl_zero(cols);
    return {c0 << kVramTileShift, r0 << kVramTileShift, (c1 - c0 + 1) << kVramTileShift,
            (r1 - r0 + 1) << kVramTileShift};
}

template <typename Fn>
void VisitSampleRects(std::uint16_t tpage, std::uint16_t clut, Fn&& fn) noexcept
{
    const int bpp = std::min(static_cast<int>((tpage >> 7U) & 3U), 2);
    fn(SDL_Rect{static_cast<int>(tpage & 0xFU) * 64, static_cast<int>((tpage >> 4U) & 1U) * 256,
                64 << static_cast<unsigned>(bpp), 256});
    if (bpp < 2)
    {
        fn(SDL_Rect{static_cast<int>(clut & 63U) * 16, static_cast<int>((clut >> 6U) & 511U),
                    bpp != 0 ? 256 : 16, 1});
    }
}

SDL_GPUDevice* CreateVulkanGpuDevice(bool debug_mode)
{
    for (const std::uint32_t ver : {(1U << 22U) | (1U << 12U), 1U << 22U, 0U})
    {
        const SDL_PropertiesID props = SDL_CreateProperties();
        if (props == 0U)
        {
            continue;
        }
        SDL_SetBooleanProperty(props, SDL_PROP_GPU_DEVICE_CREATE_SHADERS_SPIRV_BOOLEAN, true);
        SDL_SetBooleanProperty(props, SDL_PROP_GPU_DEVICE_CREATE_DEBUGMODE_BOOLEAN, debug_mode);
        SDL_SetStringProperty(props, SDL_PROP_GPU_DEVICE_CREATE_NAME_STRING, "vulkan");
        for (const char* feat :
             {SDL_PROP_GPU_DEVICE_CREATE_FEATURE_CLIP_DISTANCE_BOOLEAN,
              SDL_PROP_GPU_DEVICE_CREATE_FEATURE_DEPTH_CLAMPING_BOOLEAN,
              SDL_PROP_GPU_DEVICE_CREATE_FEATURE_INDIRECT_DRAW_FIRST_INSTANCE_BOOLEAN,
              SDL_PROP_GPU_DEVICE_CREATE_FEATURE_ANISOTROPY_BOOLEAN})
        {
            SDL_SetBooleanProperty(props, feat, false);
        }
        SDL_GPUVulkanOptions vk_opts{};
        if (ver != 0U)
        {
            vk_opts.vulkan_api_version = ver;
            SDL_SetPointerProperty(props, SDL_PROP_GPU_DEVICE_CREATE_VULKAN_OPTIONS_POINTER,
                                   &vk_opts);
        }
        SDL_GPUDevice* dev = SDL_CreateGPUDeviceWithProperties(props);
        SDL_DestroyProperties(props);
        if (dev != nullptr)
        {
            return dev;
        }
    }
    return nullptr;
}

GpuPipelineHandle CreateSpvPipeline(SDL_GPUDevice* dev, const std::uint8_t* vs_spv,
                                    std::size_t vs_len, const std::uint8_t* fs_spv,
                                    std::size_t fs_len, std::uint32_t vs_ubos,
                                    SDL_GPUTextureFormat format, Uint32 pitch = 0U,
                                    const SDL_GPUVertexAttribute* attribs = nullptr,
                                    Uint32 num_attribs = 0U)
{
    if ((SDL_GetGPUShaderFormats(dev) & SDL_GPU_SHADERFORMAT_SPIRV) == 0U)
    {
        core::Log::Error("video", "SDL_GPU device does not support Vulkan SPIR-V shaders");
        return {};
    }
    const auto make_shader = [dev](const std::uint8_t* spv, std::size_t len,
                                   SDL_GPUShaderStage stage, std::uint32_t samplers,
                                   std::uint32_t ubos)
    {
        SDL_GPUShaderCreateInfo info{};
        info.stage = stage;
        info.format = SDL_GPU_SHADERFORMAT_SPIRV;
        info.code = spv;
        info.code_size = len;
        info.entrypoint = "main";
        info.num_samplers = samplers;
        info.num_uniform_buffers = ubos;
        SDL_GPUShader* shader = SDL_CreateGPUShader(dev, &info);
        if (shader == nullptr)
        {
            core::Log::Error("video", "SDL_CreateGPUShader: {}", SDL_GetError());
        }
        return GpuShaderHandle{dev, shader};
    };
    const GpuShaderHandle vs = make_shader(vs_spv, vs_len, SDL_GPU_SHADERSTAGE_VERTEX, 0U, vs_ubos);
    const GpuShaderHandle fs = make_shader(fs_spv, fs_len, SDL_GPU_SHADERSTAGE_FRAGMENT, 1U, 1U);
    if (!vs || !fs)
    {
        return {};
    }
    const SDL_GPUVertexBufferDescription vb_desc{0U, pitch, SDL_GPU_VERTEXINPUTRATE_VERTEX, 0U};
    SDL_GPUColorTargetDescription target{};
    target.format = format;
    SDL_GPUGraphicsPipelineCreateInfo info{};
    info.rasterizer_state.enable_depth_clip = true;
    info.vertex_shader = vs.Get();
    info.fragment_shader = fs.Get();
    if (attribs != nullptr && num_attribs > 0U)
    {
        info.vertex_input_state = {&vb_desc, 1U, attribs, num_attribs};
    }
    info.primitive_type = SDL_GPU_PRIMITIVETYPE_TRIANGLELIST;
    info.multisample_state.sample_count = SDL_GPU_SAMPLECOUNT_1;
    info.target_info.color_target_descriptions = &target;
    info.target_info.num_color_targets = 1U;
    info.target_info.depth_stencil_format = SDL_GPU_TEXTUREFORMAT_INVALID;
    SDL_GPUGraphicsPipeline* pipe = SDL_CreateGPUGraphicsPipeline(dev, &info);
    if (pipe == nullptr)
    {
        core::Log::Error("video", "SDL_CreateGPUGraphicsPipeline: {}", SDL_GetError());
    }
    return {dev, pipe};
}

SDL_GPURenderPass* BeginClearPass(SDL_GPUCommandBuffer* cmd, SDL_GPUTexture* tex,
                                  SDL_FColor color) noexcept
{
    SDL_GPUColorTargetInfo target{};
    target.texture = tex;
    target.clear_color = color;
    target.load_op = SDL_GPU_LOADOP_CLEAR;
    target.store_op = SDL_GPU_STOREOP_STORE;
    return SDL_BeginGPURenderPass(cmd, &target, 1U, nullptr);
}

void ClearColorTarget(SDL_GPUCommandBuffer* cmd, SDL_GPUTexture* tex, SDL_FColor color) noexcept
{
    if (SDL_GPURenderPass* pass = BeginClearPass(cmd, tex, color); pass != nullptr)
    {
        SDL_EndGPURenderPass(pass);
    }
}

void ConvertRgb5551ToRgba(const std::uint16_t* src, std::uint8_t* dst, std::size_t pixels) noexcept
{
    const auto c8 = [](unsigned c5) noexcept
    { return static_cast<std::uint8_t>((c5 << 3U) | (c5 >> 2U)); };
    for (std::size_t i = 0U; i < pixels; ++i, dst += 4)
    {
        const std::uint16_t v = src[i];
        dst[0] = c8(v & 31U);
        dst[1] = c8((v >> 5U) & 31U);
        dst[2] = c8((v >> 10U) & 31U);
        dst[3] = (v & 0x8000U) != 0U ? kOpaqueAlpha : 0U;
    }
}

void ConvertRgbaToRgb5551Words(const std::uint8_t* src, std::uint32_t* dst,
                               std::size_t pixels) noexcept
{
    const auto pack = [](const std::uint8_t* p) noexcept
    {
        const auto c5 = [](std::uint8_t c) noexcept
        { return ((static_cast<unsigned>(c) * 31U) + 127U) / 255U; };
        return static_cast<std::uint16_t>(c5(p[0]) | (c5(p[1]) << 5U) | (c5(p[2]) << 10U) |
                                          (p[3] >= 0x80U ? 0x8000U : 0U));
    };
    const std::size_t pairs = pixels / 2U;
    for (std::size_t i = 0U; i < pairs; ++i, src += 8)
    {
        dst[i] = static_cast<std::uint32_t>(pack(src)) |
                 (static_cast<std::uint32_t>(pack(src + 4)) << 16U);
    }
    if ((pixels & 1U) != 0U)
    {
        std::array<std::uint8_t, 2> tail{};
        core::WriteLe16(tail.data(), pack(src));
        std::memcpy(&dst[pairs], tail.data(), tail.size());
    }
}

void SetVertexColor(GpuVertex& v, std::uint32_t word, bool shade_tex, bool is_semi) noexcept
{
    v.r = shade_tex ? static_cast<std::uint8_t>(word) : std::uint8_t{0x80U};
    v.g = shade_tex ? static_cast<std::uint8_t>(word >> 8U) : std::uint8_t{0x80U};
    v.b = shade_tex ? static_cast<std::uint8_t>(word >> 16U) : std::uint8_t{0x80U};
    v.a = is_semi ? kSemiAlpha : kOpaqueAlpha;
}

std::pair<std::int16_t, std::int16_t> ComputeAxisUv(std::array<GpuVertex, 4>& verts,
                                                    std::size_t n_verts,
                                                    std::int16_t GpuVertex::* uv_member,
                                                    std::int16_t GpuVertex::* pos_member,
                                                    bool unwrap) noexcept
{
    std::int16_t uv_min = verts[0].*uv_member;
    std::int16_t uv_max = uv_min;
    for (std::size_t i = 1U; i < n_verts; ++i)
    {
        uv_min = std::min(uv_min, verts[i].*uv_member);
        uv_max = std::max(uv_max, verts[i].*uv_member);
    }
    if (!unwrap || uv_max - uv_min <= 128)
    {
        return {uv_min, uv_max};
    }
    std::int16_t pos_min = verts[0].*pos_member;
    std::int16_t pos_max = pos_min;
    std::int16_t wrap_min = 512;
    std::int16_t wrap_max = 0;
    for (std::size_t i = 0U; i < n_verts; ++i)
    {
        pos_min = std::min(pos_min, verts[i].*pos_member);
        pos_max = std::max(pos_max, verts[i].*pos_member);
        const std::int16_t raw = verts[i].*uv_member;
        const auto u = static_cast<std::int16_t>(raw < 128 ? raw + 256 : raw);
        wrap_min = std::min(wrap_min, u);
        wrap_max = std::max(wrap_max, u);
    }
    const int raw_span = uv_max - uv_min;
    const int wrap_span = wrap_max - wrap_min;
    const int pos_span = pos_max - pos_min;
    if ((wrap_span == 1 && pos_span > 2) || wrap_span >= raw_span ||
        (wrap_span > 128 && std::abs(wrap_span - pos_span) >= std::abs(raw_span - pos_span)))
    {
        return {uv_min, uv_max};
    }
    for (std::size_t i = 0U; i < n_verts; ++i)
    {
        if (verts[i].*uv_member < 128)
        {
            verts[i].*uv_member = static_cast<std::int16_t>(verts[i].*uv_member + 256);
        }
    }
    return {wrap_min, wrap_max};
}

bool ValidTriangleSpan(const GpuVertex& a, const GpuVertex& b, const GpuVertex& c) noexcept
{
    return (std::max({a.x, b.x, c.x}) - std::min({a.x, b.x, c.x})) < kVramWidth &&
           (std::max({a.y, b.y, c.y}) - std::min({a.y, b.y, c.y})) < kVramHeight;
}

struct LineDda
{
    static constexpr std::int64_t kOne = std::int64_t{1} << 32U;
    static constexpr std::int64_t kHalf = kOne / 2;

    std::int64_t step_x = 0;
    std::int64_t step_y = 0;
    std::int64_t cx = 0;
    std::int64_t cy = 0;

    static LineDda Create(int x0, int y0, int dx, int dy, int steps) noexcept
    {
        return {(static_cast<std::int64_t>(dx) * kOne) / steps,
                (static_cast<std::int64_t>(dy) * kOne) / steps,
                (static_cast<std::int64_t>(x0) * kOne) + kHalf - (dx < 0 ? 1 : 0),
                (static_cast<std::int64_t>(y0) * kOne) + kHalf - (dy < 0 ? 1 : 0)};
    }

    [[nodiscard]] std::pair<int, int> Pos() const noexcept
    {
        return {static_cast<int>(cx >> 32U), static_cast<int>(cy >> 32U)};
    }

    void Advance() noexcept
    {
        cx += step_x;
        cy += step_y;
    }
};

std::uint32_t LerpLineColor(std::uint32_t c0, std::uint32_t c1, int step, int steps) noexcept
{
    const auto ch = [&](unsigned shift) noexcept -> std::uint32_t
    {
        const auto a = static_cast<std::int64_t>((c0 >> shift) & 0xFFU);
        const auto b = static_cast<std::int64_t>((c1 >> shift) & 0xFFU);
        const std::int64_t val =
            (a * LineDda::kOne) + LineDda::kHalf + ((((b - a) * LineDda::kOne) / steps) * step);
        return static_cast<std::uint32_t>(std::clamp<std::int64_t>(val >> 32U, 0, 255)) << shift;
    };
    return ch(0U) | ch(8U) | ch(16U);
}

class VulkanVideo final : public IHostVideo
{
public:
    VulkanVideo() = default;

    ~VulkanVideo() override
    {
        if (m_device)
        {
            SubmitCmd();
            SDL_WaitForGPUIdle(m_device.get());
        }
    }

    VulkanVideo(const VulkanVideo&) = delete;
    VulkanVideo& operator=(const VulkanVideo&) = delete;

    [[nodiscard]] bool Init(SDL_Window* window, bool gpu_debug, std::string& error_out)
    {
        const auto fail = [&](std::string msg)
        {
            error_out = std::move(msg);
            return false;
        };
        if (window == nullptr)
        {
            return fail("Vulkan presentation requires a window.");
        }
        m_device.reset(CreateVulkanGpuDevice(gpu_debug));
        if (!m_device)
        {
            return fail(std::format(
                "Vulkan graphics driver is unavailable ({}). Install or update Vulkan drivers.",
                SDL_GetError()));
        }
        SDL_GPUDevice* dev = m_device.get();
        core::Log::Info("video", "SDL_GPU with driver {}", SDL_GetGPUDeviceDriver(dev));
        m_window = window;
        if (!SDL_ClaimWindowForGPUDevice(dev, m_window))
        {
            return fail(std::format("Vulkan presentation failed ({}).", SDL_GetError()));
        }
        m_window_claim.Reset(dev, m_window);

        const auto make_tex = [dev](SDL_GPUTextureUsageFlags usage)
        {
            const SDL_GPUTextureCreateInfo info{SDL_GPU_TEXTURETYPE_2D,
                                                SDL_GPU_TEXTUREFORMAT_R8G8B8A8_UNORM,
                                                usage,
                                                static_cast<Uint32>(kVramWidth),
                                                static_cast<Uint32>(kVramHeight),
                                                1U,
                                                1U,
                                                SDL_GPU_SAMPLECOUNT_1,
                                                0U};
            return GpuTextureHandle{dev, SDL_CreateGPUTexture(dev, &info)};
        };
        const auto make_buf = [dev](SDL_GPUBufferUsageFlags usage, Uint32 bytes)
        {
            const SDL_GPUBufferCreateInfo info{usage, bytes, 0U};
            return GpuBufferHandle{dev, SDL_CreateGPUBuffer(dev, &info)};
        };
        const auto make_xfer = [dev](SDL_GPUTransferBufferUsage usage, Uint32 bytes)
        {
            const SDL_GPUTransferBufferCreateInfo info{usage, bytes, 0U};
            return GpuTransferBufferHandle{dev, SDL_CreateGPUTransferBuffer(dev, &info)};
        };

        m_vram_1x = make_tex(SDL_GPU_TEXTUREUSAGE_COLOR_TARGET | SDL_GPU_TEXTUREUSAGE_SAMPLER);
        m_vram_sample = make_tex(SDL_GPU_TEXTUREUSAGE_SAMPLER);
        SDL_GPUSamplerCreateInfo sinfo{};
        sinfo.min_filter = SDL_GPU_FILTER_NEAREST;
        sinfo.mag_filter = SDL_GPU_FILTER_NEAREST;
        sinfo.mipmap_mode = SDL_GPU_SAMPLERMIPMAPMODE_NEAREST;
        sinfo.address_mode_u = SDL_GPU_SAMPLERADDRESSMODE_CLAMP_TO_EDGE;
        sinfo.address_mode_v = SDL_GPU_SAMPLERADDRESSMODE_CLAMP_TO_EDGE;
        sinfo.address_mode_w = SDL_GPU_SAMPLERADDRESSMODE_CLAMP_TO_EDGE;
        sinfo.max_anisotropy = 1.0F;
        m_sampler.Reset(dev, SDL_CreateGPUSampler(dev, &sinfo));
        m_vbuf = make_buf(SDL_GPU_BUFFERUSAGE_VERTEX, kVbufRingBytes);
        m_ibuf = make_buf(SDL_GPU_BUFFERUSAGE_INDEX, kIbufRingBytes);
        m_vtx_transfer = make_xfer(SDL_GPU_TRANSFERBUFFERUSAGE_UPLOAD, kVtxTransferRingBytes);
        m_upload_transfer = make_xfer(SDL_GPU_TRANSFERBUFFERUSAGE_UPLOAD, kVramBytes);
        m_download_transfer = make_xfer(SDL_GPU_TRANSFERBUFFERUSAGE_DOWNLOAD, kVramBytes);
        if (!m_vram_1x || !m_vram_sample || !m_sampler || !m_vbuf || !m_ibuf || !m_vtx_transfer ||
            !m_upload_transfer || !m_download_transfer)
        {
            return fail(std::format("Vulkan buffer/texture creation failed ({}).", SDL_GetError()));
        }

        static constexpr std::array<SDL_GPUVertexAttribute, 6> kPsxAttribs = {{
            {0U, 0U, SDL_GPU_VERTEXELEMENTFORMAT_SHORT2,
             static_cast<Uint32>(offsetof(GpuVertex, x))},
            {1U, 0U, SDL_GPU_VERTEXELEMENTFORMAT_SHORT2,
             static_cast<Uint32>(offsetof(GpuVertex, u))},
            {2U, 0U, SDL_GPU_VERTEXELEMENTFORMAT_USHORT2,
             static_cast<Uint32>(offsetof(GpuVertex, clut))},
            {3U, 0U, SDL_GPU_VERTEXELEMENTFORMAT_UBYTE4_NORM,
             static_cast<Uint32>(offsetof(GpuVertex, r))},
            {4U, 0U, SDL_GPU_VERTEXELEMENTFORMAT_UBYTE4,
             static_cast<Uint32>(offsetof(GpuVertex, twin))},
            {5U, 0U, SDL_GPU_VERTEXELEMENTFORMAT_SHORT4,
             static_cast<Uint32>(offsetof(GpuVertex, u_min))},
        }};
        m_psx_pipe = CreateSpvPipeline(dev, kPsxVertSpv, kPsxVertSpvLen, kPsxFragSpv,
                                       kPsxFragSpvLen, 1U, SDL_GPU_TEXTUREFORMAT_R8G8B8A8_UNORM,
                                       static_cast<Uint32>(sizeof(GpuVertex)), kPsxAttribs.data(),
                                       static_cast<Uint32>(kPsxAttribs.size()));
        if (!m_psx_pipe)
        {
            return fail(std::format("Vulkan pipeline creation failed ({}).", SDL_GetError()));
        }
        ConfigureVSync();
        return true;
    }

    void Present(bool flush = true) override
    {
        if (!m_device || m_surface_state.load(std::memory_order_acquire) == SurfaceState::Lost)
        {
            return;
        }
        SurfaceState expected = SurfaceState::RestorePending;
        if (m_surface_state.compare_exchange_strong(expected, SurfaceState::Active,
                                                    std::memory_order_acq_rel,
                                                    std::memory_order_acquire))
        {
            FlushBuffer();
            SubmitCmd();
            SDL_WaitForGPUIdle(m_device.get());
            m_swapchain_acquire_warned = false;
            m_applied_present_mode.reset();
            m_present_pipe.Reset();
            m_present_pipe_format = SDL_GPU_TEXTUREFORMAT_INVALID;
            ConfigureVSync();
        }
        if (flush)
        {
            FlushBuffer();
        }
        const bool visible =
            m_window_claim && m_window != nullptr &&
            (SDL_GetWindowFlags(m_window) & (SDL_WINDOW_HIDDEN | SDL_WINDOW_MINIMIZED)) == 0U;
        if (SDL_GPUCommandBuffer* cmd = visible ? AcquireCmd() : nullptr; cmd != nullptr)
        {
            SDL_GPUTexture* swapchain = nullptr;
            Uint32 sc_w = 0U;
            Uint32 sc_h = 0U;
            if (!SDL_WaitAndAcquireGPUSwapchainTexture(cmd, m_window, &swapchain, &sc_w, &sc_h))
            {
                if (!m_swapchain_acquire_warned)
                {
                    m_swapchain_acquire_warned = true;
                    core::Log::Warn("video", "SDL_WaitAndAcquireGPUSwapchainTexture failed: {}",
                                    SDL_GetError());
                }
            }
            else
            {
                m_swapchain_acquire_warned = false;
                if (const SDL_GPUTextureFormat fmt =
                        (swapchain != nullptr && sc_w > 0U && sc_h > 0U)
                            ? SDL_GetGPUSwapchainTextureFormat(m_device.get(), m_window)
                            : SDL_GPU_TEXTUREFORMAT_INVALID;
                    fmt != SDL_GPU_TEXTUREFORMAT_INVALID)
                {
                    if (!m_frame.display_on)
                    {
                        ClearColorTarget(cmd, swapchain, {0.0F, 0.0F, 0.0F, 1.0F});
                    }
                    else
                    {
                        EnsurePresentPipeline(fmt);
                        const PresentLayout layout = ComputePresentLayout(
                            static_cast<int>(sc_w), static_cast<int>(sc_h),
                            {m_frame.display_x, m_frame.display_y, m_frame.display_w,
                             m_frame.display_h},
                            ConsoleDisplayAspect(m_disp_horiz, m_disp_v_lines, m_display_pal));
                        if (SDL_GPURenderPass* pass =
                                (m_present_pipe && m_sampler && layout.src.w > 0 &&
                                 layout.src.h > 0 && layout.dst.w > 0 && layout.dst.h > 0)
                                    ? BeginClearPass(cmd, swapchain, {0.0F, 0.0F, 0.0F, 1.0F})
                                    : nullptr;
                            pass != nullptr)
                        {
                            const auto f = [](int v) noexcept { return static_cast<float>(v); };
                            const SDL_GPUViewport vp{f(layout.dst.x),
                                                     f(layout.dst.y),
                                                     f(layout.dst.w),
                                                     f(layout.dst.h),
                                                     0.0F,
                                                     1.0F};
                            const SDL_GPUTextureSamplerBinding bind{m_vram_1x.Get(),
                                                                    m_sampler.Get()};
                            const std::array<float, 5> ubo{f(layout.src.x), f(layout.src.y),
                                                           f(layout.src.w), f(layout.src.h),
                                                           m_frame.color_24bit ? 1.0F : 0.0F};
                            SDL_BindGPUGraphicsPipeline(pass, m_present_pipe.Get());
                            SDL_SetGPUViewport(pass, &vp);
                            SDL_BindGPUFragmentSamplers(pass, 0U, &bind, 1U);
                            SDL_PushGPUFragmentUniformData(cmd, 0U, ubo.data(), sizeof(ubo));
                            SDL_DrawGPUPrimitives(pass, 3U, 1U, 0U, 0U);
                            SDL_EndGPURenderPass(pass);
                        }
                    }
                }
            }
        }
        SubmitCmd();
    }

    [[nodiscard]] std::string_view RendererName() const noexcept override { return "vulkan"; }

    [[nodiscard]] bool IsDriverVsyncActive() const noexcept override
    {
        return m_applied_present_mode == SDL_GPU_PRESENTMODE_VSYNC;
    }

    void OnSurfaceLost() noexcept override
    {
        m_surface_state.store(SurfaceState::Lost, std::memory_order_release);
    }

    void OnSurfaceRestored() noexcept override
    {
        m_surface_state.store(SurfaceState::RestorePending, std::memory_order_release);
    }

    void Reset() override
    {
        FlushBuffer();
        m_cur_tpage = 0U;
        m_cur_twin = kDefaultTwin;
        m_tex_flip_x = m_tex_flip_y = m_dither_flag = m_set_mask = m_check_mask = false;
    }

    void HardReset() override
    {
        Reset();
        m_frame = {.display_w = 256};
        m_display_pal = false;
        m_disp_horiz = 256;
        m_disp_v_lines = 240;
        m_draw_offset_x = m_draw_offset_y = m_area_start_x = m_area_start_y = 0;
        m_area_end_x = kVramWidth - 1;
        m_area_end_y = kVramHeight - 1;
        m_scissor = {0, 0, kVramWidth, kVramHeight};
        if (SDL_GPUCommandBuffer* cmd = (m_device && m_vram_1x) ? AcquireCmd() : nullptr;
            cmd != nullptr)
        {
            ClearColorTarget(cmd, m_vram_1x.Get(), {0.0F, 0.0F, 0.0F, 0.0F});
            MarkTileBits(m_vram_dirty_tiles, {0, 0, kVramWidth, kVramHeight});
        }
    }

    void DisplayEnable(bool on) override { m_frame.display_on = on; }

    void DisplayArea(unsigned int x, unsigned int y) override
    {
        m_frame.display_x = static_cast<int>(x & 1023U);
        m_frame.display_y = static_cast<int>(y & 511U);
    }

    void DisplayHorizontalRange(unsigned int start, unsigned int end) override
    {
        m_disp_horiz = end > start ? static_cast<int>((end - start) / 10U) : 256;
    }

    void DisplayVerticalRange(unsigned int start, unsigned int end) override
    {
        m_disp_v_lines = end > start ? static_cast<int>(end - start) : 240;
    }

    void SetDisplayMode(const psx::VideoDisplayMode& mode) override
    {
        const auto [w, h] = DecodeDisplayResolution(mode);
        m_frame.display_w = w;
        m_frame.display_h = h;
        m_frame.color_24bit = mode.rgb24 != 0U;
        m_display_pal = mode.pal != 0U;
    }

    void SetTexpageMode(const psx::VideoTexpageMode& mode) override
    {
        m_cur_tpage = PackTpageMode(mode);
        m_dither_flag = mode.dither != 0U;
        m_tex_flip_x = mode.tex_flip_x != 0U;
        m_tex_flip_y = mode.tex_flip_y != 0U;
    }

    void SetTextureWindow(unsigned int mask_x, unsigned int mask_y, unsigned int off_x,
                          unsigned int off_y) override
    {
        m_cur_twin = PackTextureWindow(mask_x, mask_y, off_x, off_y);
    }

    void SetAreaStart(int x, int y) override
    {
        m_area_start_x = x;
        m_area_start_y = y;
        UpdateScissor();
    }

    void SetAreaEnd(int x, int y) override
    {
        m_area_end_x = x;
        m_area_end_y = y;
        UpdateScissor();
    }

    void SetOffset(int x, int y) override
    {
        const int next_x = core::SignExtend<11U>(static_cast<std::uint32_t>(x));
        const int next_y = core::SignExtend<11U>(static_cast<std::uint32_t>(y));
        if (next_x != m_draw_offset_x || next_y != m_draw_offset_y)
        {
            FlushBuffer();
            m_draw_offset_x = next_x;
            m_draw_offset_y = next_y;
        }
    }

    void SetMask(int set_mask, int check_mask) override
    {
        const bool next_set = set_mask != 0;
        const bool next_check = check_mask != 0;
        if (next_set != m_set_mask || next_check != m_check_mask)
        {
            FlushBuffer();
            m_set_mask = next_set;
            m_check_mask = next_check;
        }
    }

    void ClearImage(const psx::VideoRect& rect, std::uint8_t r, std::uint8_t g,
                    std::uint8_t b) override
    {
        if (rect.w <= 0 || rect.h <= 0 || !m_device || !m_vram_1x)
        {
            return;
        }
        FlushBuffer();
        const auto spans = [](int pos, int len, int lim) noexcept
        {
            const int p = pos & (lim - 1);
            const int l = std::min(len, lim);
            return std::array<std::pair<int, int>, 2>{
                {{p, std::min(l, lim - p)}, {0, std::max(0, p + l - lim)}}};
        };
        const GpuVertex tmpl{
            .tpage = kTpageNoTextureBit, .r = r, .g = g, .b = b, .a = kOpaqueAlpha};
        for (const auto& [sy, sh] : spans(rect.y, rect.h, kVramHeight))
        {
            for (const auto& [sx, sw] : spans(rect.x, rect.w, kVramWidth))
            {
                if (sh > 0 && sw > 0)
                {
                    EmitQuad({.x0 = sx,
                              .y0 = sy,
                              .x1 = sx + sw,
                              .y1 = sy + sh,
                              .tmpl = tmpl,
                              .raw_vram = true});
                }
            }
        }
        FlushBatch(true);
    }

    void LoadImage(const psx::VideoRect& rect, const std::uint32_t* pixels) override
    {
        if (pixels == nullptr || rect.w <= 0 || rect.h <= 0 ||
            rect.w * rect.h > kVramWidth * kVramHeight || !m_device || !m_vram_1x)
        {
            return;
        }
        FlushBuffer();
        const SDL_Rect area = ClampToVram({rect.x, rect.y, rect.w, rect.h});
        const std::size_t count =
            static_cast<std::size_t>(rect.w) * static_cast<std::size_t>(rect.h);
        const auto bytes = static_cast<Uint32>(count * 4U);
        if (area.w <= 0 || area.h <= 0 || bytes > kVramBytes)
        {
            return;
        }
        const auto [base_offset, cycle] = m_upload_ring.Alloc(bytes, kVramBytes);
        auto* base = static_cast<std::uint8_t*>(
            SDL_MapGPUTransferBuffer(m_device.get(), m_upload_transfer.Get(), cycle));
        if (base == nullptr)
        {
            return;
        }
        ConvertRgb5551ToRgba(reinterpret_cast<const std::uint16_t*>(pixels), base + base_offset,
                             count);
        SDL_UnmapGPUTransferBuffer(m_device.get(), m_upload_transfer.Get());

        if (SDL_GPUCommandBuffer* cmd = AcquireCmd(); cmd != nullptr)
        {
            const auto offset =
                base_offset +
                static_cast<Uint32>((((area.y - rect.y) * rect.w) + (area.x - rect.x)) * 4);
            SDL_GPUCopyPass* copy = SDL_BeginGPUCopyPass(cmd);
            const SDL_GPUTextureTransferInfo src{m_upload_transfer.Get(), offset,
                                                 static_cast<Uint32>(rect.w),
                                                 static_cast<Uint32>(area.h)};
            const SDL_GPUTextureRegion dst = TexRegion(m_vram_1x.Get(), area);
            SDL_UploadToGPUTexture(copy, &src, &dst, false);
            SDL_EndGPUCopyPass(copy);
            MarkTileBits(m_vram_dirty_tiles, area);
        }
    }

    void StoreImage(const psx::VideoRect& rect, std::uint32_t* pixels) override
    {
        if (pixels == nullptr || rect.w <= 0 || rect.h <= 0 || rect.x < 0 || rect.y < 0 ||
            rect.x + rect.w > kVramWidth || rect.y + rect.h > kVramHeight || !m_device ||
            !m_vram_1x)
        {
            return;
        }
        FlushBuffer();
        if (SDL_GPUCommandBuffer* cmd = AcquireCmd(); cmd != nullptr)
        {
            SDL_GPUCopyPass* copy = SDL_BeginGPUCopyPass(cmd);
            const SDL_GPUTextureRegion region =
                TexRegion(m_vram_1x.Get(), {rect.x, rect.y, rect.w, rect.h});
            const SDL_GPUTextureTransferInfo transfer{m_download_transfer.Get(), 0U,
                                                      static_cast<Uint32>(rect.w),
                                                      static_cast<Uint32>(rect.h)};
            SDL_DownloadFromGPUTexture(copy, &region, &transfer);
            SDL_EndGPUCopyPass(copy);
            SDL_GPUDevice* dev = m_device.get();
            const GpuFenceHandle fence(dev, SDL_SubmitGPUCommandBufferAndAcquireFence(m_cmd));
            ResetSubmittedCmd();
            if (fence)
            {
                SDL_GPUFence* raw = fence.Get();
                SDL_WaitForGPUFences(dev, true, &raw, 1U);
            }
            if (const auto* mapped = static_cast<const std::uint8_t*>(
                    SDL_MapGPUTransferBuffer(dev, m_download_transfer.Get(), false));
                mapped != nullptr)
            {
                ConvertRgbaToRgb5551Words(mapped, pixels,
                                          static_cast<std::size_t>(rect.w) *
                                              static_cast<std::size_t>(rect.h));
                SDL_UnmapGPUTransferBuffer(dev, m_download_transfer.Get());
            }
        }
    }

    void MoveImage(const psx::VideoRect& rect, unsigned int dst_x, unsigned int dst_y) override
    {
        if ((std::cmp_equal(rect.x, dst_x) && std::cmp_equal(rect.y, dst_y)) || !m_device ||
            !m_vram_1x)
        {
            return;
        }
        FlushBuffer();
        const int sx = std::clamp<int>(rect.x, 0, kVramWidth - 1);
        const int sy = std::clamp<int>(rect.y, 0, kVramHeight - 1);
        const int dx = std::clamp(static_cast<int>(dst_x), 0, kVramWidth - 1);
        const int dy = std::clamp(static_cast<int>(dst_y), 0, kVramHeight - 1);
        const int cw = std::clamp<int>(rect.w, 0, std::min(kVramWidth - sx, kVramWidth - dx));
        const int ch = std::clamp<int>(rect.h, 0, std::min(kVramHeight - sy, kVramHeight - dy));
        if (SDL_GPUCommandBuffer* cmd = (cw > 0 && ch > 0) ? AcquireCmd() : nullptr; cmd != nullptr)
        {
            SDL_GPUCopyPass* copy = SDL_BeginGPUCopyPass(cmd);
            const SDL_GPUTextureLocation src = TexLoc(m_vram_1x.Get(), sx, sy);
            const SDL_GPUTextureLocation mid = TexLoc(m_vram_sample.Get(), sx, sy);
            const SDL_GPUTextureLocation dst = TexLoc(m_vram_1x.Get(), dx, dy);
            SDL_CopyGPUTextureToTexture(copy, &src, &mid, static_cast<Uint32>(cw),
                                        static_cast<Uint32>(ch), 1U, false);
            SDL_CopyGPUTextureToTexture(copy, &mid, &dst, static_cast<Uint32>(cw),
                                        static_cast<Uint32>(ch), 1U, false);
            SDL_EndGPUCopyPass(copy);
            MarkTileBits(m_vram_dirty_tiles, {dx, dy, cw, ch});
        }
    }

    int PushPrim(const std::uint32_t* packets, int max_len) override
    {
        if (packets == nullptr || max_len <= 0)
        {
            return 0;
        }
        const auto code = static_cast<std::uint8_t>((packets[0] >> 24U) & 0xFFU);
        const bool textured = (code & 0x04U) != 0U;
        const PrimFlags flags{
            .code = code,
            .textured = textured,
            .gouraud = (code & 0x10U) != 0U,
            .semi = (code & 0x02U) != 0U,
            .shade = (code & 1U) == 0U || !textured,
        };
        const auto kind = static_cast<std::uint8_t>(code & 0x60U);
        if (kind == 0x20U)
        {
            return PushPolygon(packets, max_len, flags);
        }
        if (kind == 0x40U)
        {
            return PushLine(packets, max_len, flags);
        }
        if (kind == 0x60U && max_len > 1)
        {
            return PushRect(packets, max_len, flags);
        }
        return 1;
    }

    void FlushBuffer() override { FlushBatch(false); }

    [[nodiscard]] psx::FrameInfo GetFrameInfo() const override { return m_frame; }

private:
    struct PrimFlags
    {
        std::uint8_t code = 0U;
        bool textured = false;
        bool gouraud = false;
        bool semi = false;
        bool shade = false;
    };

    struct LinePoint
    {
        int x = 0;
        int y = 0;
        std::uint32_t color = 0U;
    };

    int PushPolygon(const std::uint32_t* packets, int max_len, const PrimFlags& flags)
    {
        const bool quad = (flags.code & 0x08U) != 0U;
        const std::size_t n_verts = quad ? 4U : 3U;
        std::array<GpuVertex, 4> verts{};
        std::uint16_t clut = 0U;
        std::uint32_t color_word = packets[0];
        int at = 1;
        for (std::size_t i = 0U; i < n_verts && at < max_len; ++i)
        {
            SetVertexColor(verts[i], color_word, flags.shade, flags.semi);
            const std::uint32_t xy = packets[at];
            ++at;
            verts[i].x = static_cast<std::int16_t>(core::SignExtend<11U>(xy));
            verts[i].y = static_cast<std::int16_t>(core::SignExtend<11U>(xy >> 16U));
            if (flags.textured && at < max_len)
            {
                const std::uint32_t uv = packets[at];
                ++at;
                verts[i].u = static_cast<std::int16_t>(uv & 0xFFU);
                verts[i].v = static_cast<std::int16_t>((uv >> 8U) & 0xFFU);
                if (i == 0U)
                {
                    clut = static_cast<std::uint16_t>(uv >> 16U);
                }
                else if (i == 1U)
                {
                    m_cur_tpage = static_cast<std::uint16_t>((uv >> 16U) & kTpageMask);
                }
            }
            if (flags.gouraud && i + 1U < n_verts && at < max_len)
            {
                color_word = packets[at];
                ++at;
            }
        }
        SubmitPolygon(verts, n_verts, quad, clut, flags);
        return at;
    }

    void SubmitPolygon(std::array<GpuVertex, 4>& verts, std::size_t n_verts, bool quad,
                       std::uint16_t clut, const PrimFlags& flags)
    {
        const auto [u_min, u_max] = ComputeAxisUv(verts, n_verts, &GpuVertex::u, &GpuVertex::x,
                                                  flags.textured && (m_cur_twin & 0xFFU) == 0xFFU);
        const auto [v_min, v_max] =
            ComputeAxisUv(verts, n_verts, &GpuVertex::v, &GpuVertex::y,
                          flags.textured && ((m_cur_twin >> 8U) & 0xFFU) == 0xFFU);
        const bool dither = flags.shade && (flags.gouraud || flags.textured) && m_dither_flag;
        const auto packed_tpage = static_cast<std::uint16_t>(
            (m_cur_tpage & kTpageMask) | (flags.textured ? 0U : kTpageNoTextureBit) |
            kTpagePolygonBit | (dither ? kTpageDitherBit : 0U));
        for (std::size_t i = 0U; i < n_verts; ++i)
        {
            verts[i].clut = clut;
            verts[i].tpage = packed_tpage;
            verts[i].twin = m_cur_twin;
            verts[i].u_min = u_min;
            verts[i].v_min = v_min;
            verts[i].u_max = u_max;
            verts[i].v_max = v_max;
        }
        const bool t0 = ValidTriangleSpan(verts[0], verts[1], verts[2]);
        const bool t1 = quad && ValidTriangleSpan(verts[2], verts[1], verts[3]);
        const std::uint16_t* idx = kQuadIdx.data() + (t0 ? 0U : 3U);
        const std::size_t n_idx = (t0 ? 3U : 0U) + (t1 ? 3U : 0U);
        const SDL_Rect box =
            n_idx != 0U ? ClipVertexBounds(verts.data(), n_verts) : SDL_Rect{0, 0, 0, 0};
        if (box.w > 0 && box.h > 0)
        {
            FlushForHazard(flags.textured, flags.semi, m_cur_tpage, clut, box, n_verts, n_idx);
            AppendVertices(verts.data(), n_verts, idx, n_idx, flags.textured, flags.semi, box,
                           m_cur_tpage, clut);
        }
    }

    void EmitFlatLineSegment(LineDda& dda, int steps, bool horiz, std::uint32_t color,
                             GpuVertex& tmpl, bool semi)
    {
        auto [rx0, ry0] = dda.Pos();
        auto [rx1, ry1] = dda.Pos();
        const auto flush_run = [&]()
        {
            SetVertexColor(tmpl, color, true, semi);
            EmitQuad({.x0 = std::min(rx0, rx1),
                      .y0 = std::min(ry0, ry1),
                      .x1 = std::max(rx0, rx1) + 1,
                      .y1 = std::max(ry0, ry1) + 1,
                      .tmpl = tmpl,
                      .semi = semi});
        };
        for (int i = 1; i <= steps; ++i)
        {
            dda.Advance();
            const auto [cx, cy] = dda.Pos();
            if (horiz ? (cy == ry0) : (cx == rx0))
            {
                rx1 = cx;
                ry1 = cy;
                continue;
            }
            flush_run();
            rx0 = cx;
            rx1 = cx;
            ry0 = cy;
            ry1 = cy;
        }
        flush_run();
    }

    void EmitLineSegment(const LinePoint& p0, const LinePoint& p1, GpuVertex& tmpl, bool semi)
    {
        const int dx = p1.x - p0.x;
        const int dy = p1.y - p0.y;
        if (std::abs(dx) >= kVramWidth || std::abs(dy) >= kVramHeight)
        {
            return;
        }
        const SDL_Rect raw{std::min(p0.x, p1.x) + m_draw_offset_x,
                           std::min(p0.y, p1.y) + m_draw_offset_y, std::abs(dx) + 1,
                           std::abs(dy) + 1};
        SDL_Rect seg_box{};
        if (!SDL_GetRectIntersection(&raw, &m_scissor, &seg_box))
        {
            return;
        }
        FlushForHazard(false, semi, m_cur_tpage, 0U, seg_box, 4U, 6U);
        const int steps = std::max(std::abs(dx), std::abs(dy));
        if (steps == 0)
        {
            SetVertexColor(tmpl, p0.color, true, semi);
            EmitQuad({.x0 = p0.x,
                      .y0 = p0.y,
                      .x1 = p0.x + 1,
                      .y1 = p0.y + 1,
                      .tmpl = tmpl,
                      .semi = semi});
            return;
        }
        LineDda dda = LineDda::Create(p0.x, p0.y, dx, dy, steps);
        if ((p0.color & 0x00FFFFFFU) == (p1.color & 0x00FFFFFFU))
        {
            EmitFlatLineSegment(dda, steps, std::abs(dx) >= std::abs(dy), p0.color, tmpl, semi);
            return;
        }
        for (int i = 0; i <= steps; ++i)
        {
            const auto [cx, cy] = dda.Pos();
            SetVertexColor(tmpl, LerpLineColor(p0.color, p1.color, i, steps), true, semi);
            EmitQuad({.x0 = cx, .y0 = cy, .x1 = cx + 1, .y1 = cy + 1, .tmpl = tmpl, .semi = semi});
            dda.Advance();
        }
    }

    int PushLine(const std::uint32_t* packets, int max_len, const PrimFlags& flags)
    {
        const int raw_pts = static_cast<int>((static_cast<unsigned>(flags.code) >> 2U) & 3U) + 1;
        const int points = std::max(2, raw_pts);
        std::array<LinePoint, 4> pts{};
        std::uint32_t color = packets[0];
        std::size_t parsed = 0U;
        int at = 1;
        for (int i = 0; i < points && at < max_len; ++i)
        {
            const std::uint32_t xy = packets[at];
            ++at;
            pts[parsed] = {core::SignExtend<11U>(xy), core::SignExtend<11U>(xy >> 16U), color};
            ++parsed;
            if (flags.gouraud && i + 1 < points && at < max_len)
            {
                color = packets[at];
                ++at;
            }
        }
        if (raw_pts != 1 && at < max_len)
        {
            ++at;
        }
        GpuVertex tmpl{.tpage = static_cast<std::uint16_t>((m_cur_tpage & kTpageMask) |
                                                           kTpageNoTextureBit |
                                                           (m_dither_flag ? kTpageDitherBit : 0U)),
                       .twin = m_cur_twin};
        for (std::size_t s = 0U; s + 1U < parsed; ++s)
        {
            EmitLineSegment(pts[s], pts[s + 1U], tmpl, flags.semi);
        }
        return at;
    }

    int PushRect(const std::uint32_t* packets, int max_len, const PrimFlags& flags)
    {
        int at = 1;
        const std::uint32_t xy = packets[at];
        ++at;
        const int x = core::SignExtend<11U>(xy);
        const int y = core::SignExtend<11U>(xy >> 16U);
        int tu = 0;
        int tv = 0;
        std::uint16_t clut = 0U;
        if (flags.textured && at < max_len)
        {
            const std::uint32_t uv = packets[at];
            ++at;
            tu = static_cast<int>(uv & 0xFFU);
            tv = static_cast<int>((uv >> 8U) & 0xFFU);
            clut = static_cast<std::uint16_t>(uv >> 16U);
        }
        static constexpr std::array<int, 4> kTileSizes = {0, 1, 8, 16};
        int w = kTileSizes[(static_cast<unsigned>(flags.code) >> 3U) & 3U];
        int h = w;
        if (w == 0 && at < max_len)
        {
            const std::uint32_t wh = packets[at];
            ++at;
            w = static_cast<int>(wh & 0x3FFU);
            h = static_cast<int>((wh >> 16U) & 0x1FFU);
        }
        if (w > 0 && h > 0)
        {
            GpuVertex tmpl{
                .clut = clut,
                .tpage = static_cast<std::uint16_t>((m_cur_tpage & kTpageMask) |
                                                    (flags.textured ? 0U : kTpageNoTextureBit)),
                .twin = m_cur_twin,
                .u_min = static_cast<std::int16_t>(m_tex_flip_x ? (tu - w + 1) : tu),
                .v_min = static_cast<std::int16_t>(m_tex_flip_y ? (tv - h + 1) : tv),
                .u_max = static_cast<std::int16_t>(m_tex_flip_x ? tu : (tu + w - 1)),
                .v_max = static_cast<std::int16_t>(m_tex_flip_y ? tv : (tv + h - 1))};
            SetVertexColor(tmpl, packets[0], flags.shade, flags.semi);
            EmitQuad({.x0 = x,
                      .y0 = y,
                      .x1 = x + w,
                      .y1 = y + h,
                      .u0 = m_tex_flip_x ? (tu + 1) : tu,
                      .v0 = m_tex_flip_y ? (tv + 1) : tv,
                      .u1 = m_tex_flip_x ? (tu + 1 - w) : (tu + w),
                      .v1 = m_tex_flip_y ? (tv + 1 - h) : (tv + h),
                      .tmpl = tmpl,
                      .textured = flags.textured,
                      .semi = flags.semi,
                      .check_hazard = true});
        }
        return at;
    }

    [[nodiscard]] SDL_GPUCommandBuffer* AcquireCmd()
    {
        if (m_cmd == nullptr && m_device)
        {
            m_cmd = SDL_AcquireGPUCommandBuffer(m_device.get());
            if (m_cmd == nullptr)
            {
                core::Log::Error("video", "SDL_AcquireGPUCommandBuffer: {}", SDL_GetError());
            }
        }
        return m_cmd;
    }

    void ResetSubmittedCmd() noexcept
    {
        m_cmd = nullptr;
        m_upload_ring.Reset();
        m_vtx_transfer_ring.Reset();
        m_vbuf_ring.Reset();
        m_ibuf_ring.Reset();
    }

    void SubmitCmd()
    {
        if (m_cmd != nullptr)
        {
            SDL_SubmitGPUCommandBuffer(m_cmd);
            ResetSubmittedCmd();
        }
    }

    void ConfigureVSync()
    {
        SDL_GPUDevice* dev = m_device.get();
        if (dev == nullptr || !m_window_claim || m_window == nullptr)
        {
            return;
        }
        SDL_GPUPresentMode mode = SDL_GPU_PRESENTMODE_VSYNC;
#ifndef __ANDROID__
        if (SDL_WindowSupportsGPUPresentMode(dev, m_window, SDL_GPU_PRESENTMODE_MAILBOX))
        {
            mode = SDL_GPU_PRESENTMODE_MAILBOX;
        }
        else if (SDL_WindowSupportsGPUPresentMode(dev, m_window, SDL_GPU_PRESENTMODE_IMMEDIATE))
        {
            mode = SDL_GPU_PRESENTMODE_IMMEDIATE;
        }
#endif
        if (m_applied_present_mode != mode &&
            SDL_SetGPUSwapchainParameters(dev, m_window, SDL_GPU_SWAPCHAINCOMPOSITION_SDR, mode))
        {
            m_applied_present_mode = mode;
        }
    }

    void EnsurePresentPipeline(SDL_GPUTextureFormat fmt)
    {
        if (m_present_pipe && m_present_pipe_format == fmt)
        {
            return;
        }
        m_present_pipe = CreateSpvPipeline(m_device.get(), kPresentVertSpv, kPresentVertSpvLen,
                                           kPresentFragSpv, kPresentFragSpvLen, 0U, fmt);
        m_present_pipe_format = m_present_pipe ? fmt : SDL_GPU_TEXTUREFORMAT_INVALID;
    }

    void ResetBatchBuffer() noexcept
    {
        m_vertex_count = m_index_count = 0U;
        m_batch_has_texture = m_batch_has_semitrans = false;
        m_pending_tiles.fill(0ULL);
        m_batch_sample_tiles.fill(0ULL);
    }

    [[nodiscard]] SDL_Rect ClipVertexBounds(const GpuVertex* verts,
                                            std::size_t count) const noexcept
    {
        int x0 = verts[0].x;
        int x1 = x0;
        int y0 = verts[0].y;
        int y1 = y0;
        for (std::size_t i = 1U; i < count; ++i)
        {
            x0 = std::min<int>(x0, verts[i].x);
            x1 = std::max<int>(x1, verts[i].x);
            y0 = std::min<int>(y0, verts[i].y);
            y1 = std::max<int>(y1, verts[i].y);
        }
        const SDL_Rect raw{x0 + m_draw_offset_x, y0 + m_draw_offset_y, x1 - x0 + 1, y1 - y0 + 1};
        SDL_Rect clipped{};
        return SDL_GetRectIntersection(&raw, &m_scissor, &clipped) ? clipped : SDL_Rect{0, 0, 0, 0};
    }

    void FlushForHazard(bool is_textured, bool is_semi, std::uint16_t tpage, std::uint16_t clut,
                        const SDL_Rect& box, std::size_t need_verts, std::size_t need_indices)
    {
        bool tex_hazard = false;
        if (is_textured && m_vertex_count != 0U)
        {
            VisitSampleRects(
                tpage, clut, [&](const SDL_Rect& r) noexcept
                { tex_hazard = tex_hazard || OverlapsTileBits(m_pending_tiles, r, true); });
        }
        if (m_vertex_count + need_verts > kMaxVertices ||
            m_index_count + need_indices > kMaxIndices || tex_hazard ||
            ((is_semi || m_check_mask) && OverlapsTileBits(m_pending_tiles, box)))
        {
            FlushBuffer();
        }
    }

    void AppendVertices(const GpuVertex* verts, std::size_t n_verts, const std::uint16_t* idx,
                        std::size_t n_idx, bool is_textured, bool is_semi, const SDL_Rect& box,
                        std::uint16_t tpage = 0U, std::uint16_t clut = 0U)
    {
        const auto base = static_cast<std::uint16_t>(m_vertex_count);
        std::memcpy(&m_vertices[m_vertex_count], verts, n_verts * sizeof(GpuVertex));
        for (std::size_t i = 0U; i < n_idx; ++i)
        {
            m_indices[m_index_count + i] = static_cast<std::uint16_t>(base + idx[i]);
        }
        m_vertex_count += n_verts;
        m_index_count += n_idx;
        m_batch_has_texture = m_batch_has_texture || is_textured;
        m_batch_has_semitrans = m_batch_has_semitrans || is_semi;
        MarkTileBits(m_pending_tiles, box);
        if (is_textured)
        {
            VisitSampleRects(tpage, clut, [&](const SDL_Rect& r) noexcept
                             { MarkTileBits(m_batch_sample_tiles, r, true); });
        }
    }

    void EmitQuad(const QuadDesc& q)
    {
        std::array<GpuVertex, 4> verts = {q.tmpl, q.tmpl, q.tmpl, q.tmpl};
        verts[0].x = verts[2].x = static_cast<std::int16_t>(q.x0);
        verts[1].x = verts[3].x = static_cast<std::int16_t>(q.x1);
        verts[0].y = verts[1].y = static_cast<std::int16_t>(q.y0);
        verts[2].y = verts[3].y = static_cast<std::int16_t>(q.y1);
        verts[0].u = verts[2].u = static_cast<std::int16_t>(q.u0);
        verts[1].u = verts[3].u = static_cast<std::int16_t>(q.u1);
        verts[0].v = verts[1].v = static_cast<std::int16_t>(q.v0);
        verts[2].v = verts[3].v = static_cast<std::int16_t>(q.v1);
        if (q.raw_vram)
        {
            AppendVertices(verts.data(), 4U, kQuadIdx.data(), 6U, false, false,
                           {q.x0, q.y0, q.x1 - q.x0, q.y1 - q.y0});
            return;
        }
        const SDL_Rect box = ClipVertexBounds(verts.data(), 4U);
        if (box.w <= 0 || box.h <= 0)
        {
            return;
        }
        if (q.check_hazard)
        {
            FlushForHazard(q.textured, q.semi, m_cur_tpage, q.tmpl.clut, box, 4U, 6U);
        }
        else if (m_vertex_count + 4U > kMaxVertices || m_index_count + 6U > kMaxIndices)
        {
            FlushBuffer();
        }
        AppendVertices(verts.data(), 4U, kQuadIdx.data(), 6U, q.textured, q.semi, box, m_cur_tpage,
                       q.tmpl.clut);
    }

    void UpdateScissor()
    {
        const int width = m_area_end_x - m_area_start_x + 1;
        const int height = m_area_end_y - m_area_start_y + 1;
        const SDL_Rect next = (width <= 0 || height <= 0)
                                  ? SDL_Rect{0, 0, 0, 0}
                                  : ClampToVram({m_area_start_x, m_area_start_y, width, height});
        if (next.x != m_scissor.x || next.y != m_scissor.y || next.w != m_scissor.w ||
            next.h != m_scissor.h)
        {
            FlushBuffer();
            m_scissor = next;
        }
    }

    void FlushBatch(bool is_clear)
    {
        if (m_vertex_count == 0U || m_index_count == 0U)
        {
            return;
        }
        if ((!is_clear && (m_scissor.w <= 0 || m_scissor.h <= 0)) || !m_device)
        {
            ResetBatchBuffer();
            return;
        }
        SDL_GPUCommandBuffer* cmd = AcquireCmd();
        SDL_GPUDevice* dev = m_device.get();
        const auto vtx_bytes = static_cast<Uint32>(m_vertex_count * sizeof(GpuVertex));
        const auto idx_bytes = static_cast<Uint32>(m_index_count * sizeof(std::uint16_t));
        const Uint32 vtx_aligned = AlignRingBytes(vtx_bytes);
        const auto [xfer_off, xfer_cycle] =
            cmd != nullptr
                ? m_vtx_transfer_ring.Alloc(vtx_aligned + idx_bytes, kVtxTransferRingBytes)
                : std::pair<Uint32, bool>{0U, false};
        auto* mapped = cmd != nullptr ? static_cast<std::uint8_t*>(SDL_MapGPUTransferBuffer(
                                            dev, m_vtx_transfer.Get(), xfer_cycle))
                                      : nullptr;
        if (mapped == nullptr)
        {
            ResetBatchBuffer();
            return;
        }
        std::memcpy(mapped + xfer_off, m_vertices.data(), vtx_bytes);
        std::memcpy(mapped + xfer_off + vtx_aligned, m_indices.data(), idx_bytes);
        SDL_UnmapGPUTransferBuffer(dev, m_vtx_transfer.Get());

        const auto [vbuf_off, vbuf_cycle] = m_vbuf_ring.Alloc(vtx_bytes, kVbufRingBytes);
        const auto [ibuf_off, ibuf_cycle] = m_ibuf_ring.Alloc(idx_bytes, kIbufRingBytes);

        const bool sync_tex =
            m_batch_has_texture && TilesOverlap(m_vram_dirty_tiles, m_batch_sample_tiles);
        SDL_Rect copy_1x = sync_tex ? TileMaskBounds(m_vram_dirty_tiles) : SDL_Rect{0, 0, 0, 0};
        if (!is_clear && (m_batch_has_semitrans || m_check_mask))
        {
            copy_1x = UnionRect(copy_1x, TileMaskBounds(m_pending_tiles));
        }

        SDL_GPUCopyPass* copy = SDL_BeginGPUCopyPass(cmd);
        const SDL_GPUTransferBufferLocation vsrc{m_vtx_transfer.Get(), xfer_off};
        const SDL_GPUBufferRegion vdst{m_vbuf.Get(), vbuf_off, vtx_bytes};
        const SDL_GPUTransferBufferLocation isrc{m_vtx_transfer.Get(), xfer_off + vtx_aligned};
        const SDL_GPUBufferRegion idst{m_ibuf.Get(), ibuf_off, idx_bytes};
        SDL_UploadToGPUBuffer(copy, &vsrc, &vdst, vbuf_cycle);
        SDL_UploadToGPUBuffer(copy, &isrc, &idst, ibuf_cycle);
        if (copy_1x.w > 0 && copy_1x.h > 0)
        {
            const SDL_GPUTextureLocation csrc = TexLoc(m_vram_1x.Get(), copy_1x.x, copy_1x.y);
            const SDL_GPUTextureLocation cdst = TexLoc(m_vram_sample.Get(), copy_1x.x, copy_1x.y);
            SDL_CopyGPUTextureToTexture(copy, &csrc, &cdst, static_cast<Uint32>(copy_1x.w),
                                        static_cast<Uint32>(copy_1x.h), 1U, false);
        }
        if (sync_tex)
        {
            m_vram_dirty_tiles.fill(0ULL);
        }
        SDL_EndGPUCopyPass(copy);

        SDL_GPUColorTargetInfo color_target{};
        color_target.texture = m_vram_1x.Get();
        color_target.load_op = SDL_GPU_LOADOP_LOAD;
        color_target.store_op = SDL_GPU_STOREOP_STORE;
        if (SDL_GPURenderPass* pass = SDL_BeginGPURenderPass(cmd, &color_target, 1U, nullptr);
            pass != nullptr)
        {
            const SDL_GPUViewport viewport{
                0.0F, 0.0F, static_cast<float>(kVramWidth), static_cast<float>(kVramHeight),
                0.0F, 1.0F};
            const SDL_Rect scissor = is_clear ? SDL_Rect{0, 0, kVramWidth, kVramHeight} : m_scissor;
            const SDL_GPUBufferBinding vb{m_vbuf.Get(), vbuf_off};
            const SDL_GPUBufferBinding ib{m_ibuf.Get(), ibuf_off};
            const SDL_GPUTextureSamplerBinding sampler{m_vram_sample.Get(), m_sampler.Get()};
            const std::array<float, 4> vubo{is_clear ? 0.0F : static_cast<float>(m_draw_offset_x),
                                            is_clear ? 0.0F : static_cast<float>(m_draw_offset_y),
                                            static_cast<float>(kVramWidth),
                                            static_cast<float>(kVramHeight)};
            const std::array<std::uint32_t, 4> fubo{(!is_clear && m_set_mask) ? 1U : 0U,
                                                    (!is_clear && m_check_mask) ? 1U : 0U, 0U, 0U};
            SDL_BindGPUGraphicsPipeline(pass, m_psx_pipe.Get());
            SDL_SetGPUViewport(pass, &viewport);
            SDL_SetGPUScissor(pass, &scissor);
            SDL_BindGPUVertexBuffers(pass, 0U, &vb, 1U);
            SDL_BindGPUIndexBuffer(pass, &ib, SDL_GPU_INDEXELEMENTSIZE_16BIT);
            SDL_PushGPUVertexUniformData(cmd, 0U, vubo.data(), sizeof(vubo));
            SDL_BindGPUFragmentSamplers(pass, 0U, &sampler, 1U);
            SDL_PushGPUFragmentUniformData(cmd, 0U, fubo.data(), sizeof(fubo));
            SDL_DrawGPUIndexedPrimitives(pass, static_cast<Uint32>(m_index_count), 1U, 0U, 0, 0U);
            SDL_EndGPURenderPass(pass);
        }
        for (std::size_t row = 0U; row < kVramTileRows; ++row)
        {
            m_vram_dirty_tiles[row] |= m_pending_tiles[row];
        }
        ResetBatchBuffer();
    }

    // Destruction order matters: m_device and m_window_claim must outlive all GPU resources below.
    SDL_Window* m_window = nullptr;
    GpuDeviceHandle m_device{nullptr, SDL_DestroyGPUDevice};
    GpuWindowClaimHandle m_window_claim;
    GpuTextureHandle m_vram_1x;
    GpuTextureHandle m_vram_sample;
    GpuSamplerHandle m_sampler;
    GpuBufferHandle m_vbuf;
    GpuBufferHandle m_ibuf;
    GpuTransferBufferHandle m_vtx_transfer;
    GpuTransferBufferHandle m_upload_transfer;
    GpuTransferBufferHandle m_download_transfer;
    GpuPipelineHandle m_psx_pipe;
    GpuPipelineHandle m_present_pipe;
    SDL_GPUTextureFormat m_present_pipe_format = SDL_GPU_TEXTUREFORMAT_INVALID;
    SDL_GPUCommandBuffer* m_cmd = nullptr;
    RingCursor m_upload_ring{};
    RingCursor m_vtx_transfer_ring{};
    RingCursor m_vbuf_ring{};
    RingCursor m_ibuf_ring{};
    std::atomic<SurfaceState> m_surface_state{SurfaceState::Active};
    std::optional<SDL_GPUPresentMode> m_applied_present_mode;
    bool m_swapchain_acquire_warned = false;

    std::array<GpuVertex, kMaxVertices> m_vertices{};
    std::array<std::uint16_t, kMaxIndices> m_indices{};
    std::size_t m_vertex_count = 0U;
    std::size_t m_index_count = 0U;
    bool m_batch_has_texture = false;
    bool m_batch_has_semitrans = false;
    VramTileMask m_pending_tiles{};
    VramTileMask m_batch_sample_tiles{};
    VramTileMask m_vram_dirty_tiles{};

    std::uint16_t m_cur_tpage = 0U;
    std::uint32_t m_cur_twin = kDefaultTwin;
    bool m_tex_flip_x = false;
    bool m_tex_flip_y = false;
    bool m_dither_flag = false;
    bool m_set_mask = false;
    bool m_check_mask = false;

    psx::FrameInfo m_frame{.display_w = 256};
    bool m_display_pal = false;
    int m_disp_horiz = 256;
    int m_disp_v_lines = 240;
    int m_draw_offset_x = 0;
    int m_draw_offset_y = 0;
    int m_area_start_x = 0;
    int m_area_start_y = 0;
    int m_area_end_x = kVramWidth - 1;
    int m_area_end_y = kVramHeight - 1;
    SDL_Rect m_scissor{0, 0, kVramWidth, kVramHeight};
};

}

std::unique_ptr<IHostVideo> CreateVulkanVideo(SDL_Window* window, bool gpu_debug,
                                              std::string& error_out)
{
    error_out.clear();
    auto video = std::make_unique<VulkanVideo>();
    return video->Init(window, gpu_debug, error_out) ? std::unique_ptr<IHostVideo>(std::move(video))
                                                     : nullptr;
}

}
