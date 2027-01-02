#include "base/bits.h"
#include "base/endian.h"
#include "base/log.h"
#include "console/gpu/video.h"
#include "platform/video/psx_spv.h"
#include "platform/video/sdl_video_internal.h"
#include "platform/video/video.h"

#include <SDL3/SDL_error.h>
#include <SDL3/SDL_gpu.h>
#include <SDL3/SDL_pixels.h>
#include <SDL3/SDL_properties.h>
#include <SDL3/SDL_rect.h>
#include <SDL3/SDL_stdinc.h>
#include <SDL3/SDL_video.h>

#include <algorithm>
#include <array>
#include <atomic>
#include <bit>
#include <cmath>
#include <cstddef>
#include <cstdint>
#include <cstring>
#include <expected>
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
        : dev_(handle != nullptr ? dev : nullptr), handle_(handle)
    {
    }

    BoundHandle(BoundHandle&& other) noexcept
        : dev_(std::exchange(other.dev_, nullptr)), handle_(std::exchange(other.handle_, nullptr))
    {
    }

    BoundHandle& operator=(BoundHandle&& other) noexcept
    {
        if (this != &other)
        {
            Reset(std::exchange(other.dev_, nullptr), std::exchange(other.handle_, nullptr));
        }
        return *this;
    }

    BoundHandle(const BoundHandle&) = delete;
    BoundHandle& operator=(const BoundHandle&) = delete;

    ~BoundHandle() noexcept { Reset(); }

    void Reset(SDL_GPUDevice* dev = nullptr, T* handle = nullptr) noexcept
    {
        if (dev_ != nullptr && handle_ != nullptr)
        {
            ReleaseFn(dev_, handle_);
        }
        dev_ = handle != nullptr ? dev : nullptr;
        handle_ = handle;
    }

    [[nodiscard]] T* Get() const noexcept { return handle_; }

    explicit operator bool() const noexcept { return handle_ != nullptr; }

private:
    SDL_GPUDevice* dev_ = nullptr;
    T* handle_ = nullptr;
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

constexpr int vram_width = 1024;
constexpr int vram_height = 512;
constexpr std::uint32_t vram_bytes =
    static_cast<std::uint32_t>(vram_width) * static_cast<std::uint32_t>(vram_height) * 4U;
constexpr std::size_t max_vertices = 4096U;
constexpr std::size_t max_indices = (max_vertices / 4U) * 6U;
constexpr std::uint32_t gpu_ring_align = 16U;
constexpr std::uint32_t gpu_ring_slots = 4U;

constexpr std::uint16_t tpage_mask = 0x01FFU;
constexpr std::uint16_t tpage_polygon_bit = 0x2000U;
constexpr std::uint16_t tpage_dither_bit = 0x4000U;
constexpr std::uint16_t tpage_no_texture_bit = 0x8000U;
constexpr std::uint8_t semi_alpha = 0x80U;
constexpr std::uint8_t opaque_alpha = 0xFFU;
constexpr std::uint32_t default_twin = 0x0000FFFFU;

constexpr std::size_t vram_tile_rows = 32U;
constexpr int vram_tile_shift = 4;
constexpr int vram_tile_cols = vram_width >> vram_tile_shift;

constexpr std::array<std::uint16_t, 6> quad_idx = {0U, 1U, 2U, 2U, 1U, 3U};

using VramTileMask = std::array<std::uint64_t, vram_tile_rows>;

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
    std::uint32_t twin = default_twin;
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
    return (bytes + gpu_ring_align - 1U) & ~(gpu_ring_align - 1U);
}

constexpr std::uint32_t vbuf_batch_bytes =
    static_cast<std::uint32_t>(max_vertices * sizeof(GpuVertex));
constexpr std::uint32_t ibuf_batch_bytes =
    static_cast<std::uint32_t>(max_indices * sizeof(std::uint16_t));
constexpr std::uint32_t vbuf_ring_bytes = vbuf_batch_bytes * gpu_ring_slots;
constexpr std::uint32_t ibuf_ring_bytes = ibuf_batch_bytes * gpu_ring_slots;
constexpr std::uint32_t vtx_transfer_ring_bytes =
    (AlignRingBytes(vbuf_batch_bytes) + AlignRingBytes(ibuf_batch_bytes)) * gpu_ring_slots;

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
    const int x0 = std::clamp(r.x, 0, vram_width);
    const int y0 = std::clamp(r.y, 0, vram_height);
    return {x0, y0, std::clamp(r.x + r.w, x0, vram_width) - x0,
            std::clamp(r.y + r.h, y0, vram_height) - y0};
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
    const int t0 = std::clamp(x0 >> vram_tile_shift, 0, vram_tile_cols - 1);
    const int t1 = std::clamp((x1 - 1) >> vram_tile_shift, t0, vram_tile_cols - 1);
    const int count = t1 - t0 + 1;
    return count >= vram_tile_cols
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
    if (wrap_x && area.x + area.w > vram_width)
    {
        mask |= VramTileRowMask(0, std::min(area.x + area.w - vram_width, vram_width));
    }
    for (int row = c.y >> vram_tile_shift; row <= (c.y + c.h - 1) >> vram_tile_shift; ++row)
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
    for (std::size_t row = 0U; row < vram_tile_rows; ++row)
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
    int r0 = static_cast<int>(vram_tile_rows);
    int r1 = -1;
    for (int row = 0; row < static_cast<int>(vram_tile_rows); ++row)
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
    const int c1 = (vram_tile_cols - 1) - std::countl_zero(cols);
    return {c0 << vram_tile_shift, r0 << vram_tile_shift, (c1 - c0 + 1) << vram_tile_shift,
            (r1 - r0 + 1) << vram_tile_shift};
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
        dst[3] = (v & 0x8000U) != 0U ? opaque_alpha : 0U;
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
    v.a = is_semi ? semi_alpha : opaque_alpha;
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
    return (std::max({a.x, b.x, c.x}) - std::min({a.x, b.x, c.x})) < vram_width &&
           (std::max({a.y, b.y, c.y}) - std::min({a.y, b.y, c.y})) < vram_height;
}

struct LineDda
{
    static constexpr std::int64_t one = std::int64_t{1} << 32U;
    static constexpr std::int64_t half = one / 2;

    std::int64_t step_x = 0;
    std::int64_t step_y = 0;
    std::int64_t cx = 0;
    std::int64_t cy = 0;

    static LineDda Create(int x0, int y0, int dx, int dy, int steps) noexcept
    {
        return {(static_cast<std::int64_t>(dx) * one) / steps,
                (static_cast<std::int64_t>(dy) * one) / steps,
                (static_cast<std::int64_t>(x0) * one) + half - (dx < 0 ? 1 : 0),
                (static_cast<std::int64_t>(y0) * one) + half - (dy < 0 ? 1 : 0)};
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
            (a * LineDda::one) + LineDda::half + ((((b - a) * LineDda::one) / steps) * step);
        return static_cast<std::uint32_t>(std::clamp<std::int64_t>(val >> 32U, 0, 255)) << shift;
    };
    return ch(0U) | ch(8U) | ch(16U);
}

class VulkanVideo final : public psx::Video
{
public:
    VulkanVideo() = default;

    ~VulkanVideo() override
    {
        if (device_)
        {
            SubmitCmd();
            SDL_WaitForGPUIdle(device_.get());
        }
    }

    VulkanVideo(const VulkanVideo&) = delete;
    VulkanVideo& operator=(const VulkanVideo&) = delete;

    [[nodiscard]] std::expected<void, std::string> Init(SDL_Window* window, bool gpu_debug)
    {
        if (window == nullptr)
        {
            return std::unexpected("Vulkan presentation requires a window.");
        }
        device_.reset(CreateVulkanGpuDevice(gpu_debug));
        if (!device_)
        {
            return std::unexpected(std::format(
                "Vulkan graphics driver is unavailable ({}). Install or update Vulkan drivers.",
                SDL_GetError()));
        }
        SDL_GPUDevice* dev = device_.get();
        core::Log::Info("video", "SDL_GPU with driver {}", SDL_GetGPUDeviceDriver(dev));
        window_ = window;
        if (!SDL_ClaimWindowForGPUDevice(dev, window_))
        {
            return std::unexpected(std::format("Vulkan presentation failed ({}).", SDL_GetError()));
        }
        window_claim_.Reset(dev, window_);

        const auto make_tex = [dev](SDL_GPUTextureUsageFlags usage)
        {
            const SDL_GPUTextureCreateInfo info{SDL_GPU_TEXTURETYPE_2D,
                                                SDL_GPU_TEXTUREFORMAT_R8G8B8A8_UNORM,
                                                usage,
                                                static_cast<Uint32>(vram_width),
                                                static_cast<Uint32>(vram_height),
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

        vram_1x_ = make_tex(SDL_GPU_TEXTUREUSAGE_COLOR_TARGET | SDL_GPU_TEXTUREUSAGE_SAMPLER);
        vram_sample_ = make_tex(SDL_GPU_TEXTUREUSAGE_SAMPLER);
        SDL_GPUSamplerCreateInfo sinfo{};
        sinfo.min_filter = SDL_GPU_FILTER_NEAREST;
        sinfo.mag_filter = SDL_GPU_FILTER_NEAREST;
        sinfo.mipmap_mode = SDL_GPU_SAMPLERMIPMAPMODE_NEAREST;
        sinfo.address_mode_u = SDL_GPU_SAMPLERADDRESSMODE_CLAMP_TO_EDGE;
        sinfo.address_mode_v = SDL_GPU_SAMPLERADDRESSMODE_CLAMP_TO_EDGE;
        sinfo.address_mode_w = SDL_GPU_SAMPLERADDRESSMODE_CLAMP_TO_EDGE;
        sinfo.max_anisotropy = 1.0F;
        sampler_.Reset(dev, SDL_CreateGPUSampler(dev, &sinfo));
        vbuf_ = make_buf(SDL_GPU_BUFFERUSAGE_VERTEX, vbuf_ring_bytes);
        ibuf_ = make_buf(SDL_GPU_BUFFERUSAGE_INDEX, ibuf_ring_bytes);
        vtx_transfer_ = make_xfer(SDL_GPU_TRANSFERBUFFERUSAGE_UPLOAD, vtx_transfer_ring_bytes);
        upload_transfer_ = make_xfer(SDL_GPU_TRANSFERBUFFERUSAGE_UPLOAD, vram_bytes);
        download_transfer_ = make_xfer(SDL_GPU_TRANSFERBUFFERUSAGE_DOWNLOAD, vram_bytes);
        if (!vram_1x_ || !vram_sample_ || !sampler_ || !vbuf_ || !ibuf_ || !vtx_transfer_ ||
            !upload_transfer_ || !download_transfer_)
        {
            return std::unexpected(
                std::format("Vulkan buffer/texture creation failed ({}).", SDL_GetError()));
        }

        static constexpr std::array<SDL_GPUVertexAttribute, 6> psx_attribs = {{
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
        psx_pipe_ = CreateSpvPipeline(dev, psx_vert_spv, psx_vert_spv_len, psx_frag_spv,
                                      psx_frag_spv_len, 1U, SDL_GPU_TEXTUREFORMAT_R8G8B8A8_UNORM,
                                      static_cast<Uint32>(sizeof(GpuVertex)), psx_attribs.data(),
                                      static_cast<Uint32>(psx_attribs.size()));
        if (!psx_pipe_)
        {
            return std::unexpected(
                std::format("Vulkan pipeline creation failed ({}).", SDL_GetError()));
        }
        ConfigureVSync();
        return {};
    }

    void Present(bool flush = true) override
    {
        if (!device_ || surface_state_.load(std::memory_order_acquire) == SurfaceState::Lost)
        {
            return;
        }
        RestoreSurfaceIfPending();
        if (flush)
        {
            FlushBuffer();
        }
        const bool visible =
            window_claim_ && window_ != nullptr &&
            (SDL_GetWindowFlags(window_) & (SDL_WINDOW_HIDDEN | SDL_WINDOW_MINIMIZED)) == 0U;
        if (SDL_GPUCommandBuffer* cmd = visible ? AcquireCmd() : nullptr; cmd != nullptr)
        {
            PresentSwapchain(cmd);
        }
        SubmitCmd();
    }

    [[nodiscard]] std::string_view RendererName() const noexcept override { return "vulkan"; }

    [[nodiscard]] bool IsDriverVsyncActive() const noexcept override
    {
        return applied_present_mode_ == SDL_GPU_PRESENTMODE_VSYNC;
    }

    void OnSurfaceLost() noexcept override
    {
        surface_state_.store(SurfaceState::Lost, std::memory_order_release);
    }

    void OnSurfaceRestored() noexcept override
    {
        surface_state_.store(SurfaceState::RestorePending, std::memory_order_release);
    }

    void Reset() override
    {
        FlushBuffer();
        cur_tpage_ = 0U;
        cur_twin_ = default_twin;
        tex_flip_x_ = tex_flip_y_ = dither_flag_ = set_mask_ = check_mask_ = false;
    }

    void HardReset() override
    {
        Reset();
        frame_ = {.display_w = 256};
        display_pal_ = false;
        disp_horiz_ = 256;
        disp_v_lines_ = 240;
        draw_offset_x_ = draw_offset_y_ = area_start_x_ = area_start_y_ = 0;
        area_end_x_ = vram_width - 1;
        area_end_y_ = vram_height - 1;
        scissor_ = {0, 0, vram_width, vram_height};
        if (SDL_GPUCommandBuffer* cmd = (device_ && vram_1x_) ? AcquireCmd() : nullptr;
            cmd != nullptr)
        {
            ClearColorTarget(cmd, vram_1x_.Get(), {0.0F, 0.0F, 0.0F, 0.0F});
            MarkTileBits(vram_dirty_tiles_, {0, 0, vram_width, vram_height});
        }
    }

    void DisplayEnable(bool on) override { frame_.display_on = on; }

    void DisplayArea(unsigned int x, unsigned int y) override
    {
        frame_.display_x = static_cast<int>(x & 1023U);
        frame_.display_y = static_cast<int>(y & 511U);
    }

    void DisplayHorizontalRange(unsigned int start, unsigned int end) override
    {
        disp_horiz_ = end > start ? static_cast<int>((end - start) / 10U) : 256;
    }

    void DisplayVerticalRange(unsigned int start, unsigned int end) override
    {
        disp_v_lines_ = end > start ? static_cast<int>(end - start) : 240;
    }

    void SetDisplayMode(const psx::VideoDisplayMode& mode) override
    {
        const auto [w, h] = DecodeDisplayResolution(mode);
        frame_.display_w = w;
        frame_.display_h = h;
        frame_.color_24bit = mode.rgb24 != 0U;
        display_pal_ = mode.pal != 0U;
    }

    void SetTexpageMode(const psx::VideoTexpageMode& mode) override
    {
        cur_tpage_ = PackTpageMode(mode);
        dither_flag_ = mode.dither != 0U;
        tex_flip_x_ = mode.tex_flip_x != 0U;
        tex_flip_y_ = mode.tex_flip_y != 0U;
    }

    void SetTextureWindow(unsigned int mask_x, unsigned int mask_y, unsigned int off_x,
                          unsigned int off_y) override
    {
        cur_twin_ = PackTextureWindow(mask_x, mask_y, off_x, off_y);
    }

    void SetAreaStart(int x, int y) override
    {
        area_start_x_ = x;
        area_start_y_ = y;
        UpdateScissor();
    }

    void SetAreaEnd(int x, int y) override
    {
        area_end_x_ = x;
        area_end_y_ = y;
        UpdateScissor();
    }

    void SetOffset(int x, int y) override
    {
        const int next_x = core::SignExtend<11U>(static_cast<std::uint32_t>(x));
        const int next_y = core::SignExtend<11U>(static_cast<std::uint32_t>(y));
        if (next_x != draw_offset_x_ || next_y != draw_offset_y_)
        {
            FlushBuffer();
            draw_offset_x_ = next_x;
            draw_offset_y_ = next_y;
        }
    }

    void SetMask(int set_mask, int check_mask) override
    {
        const bool next_set = set_mask != 0;
        const bool next_check = check_mask != 0;
        if (next_set != set_mask_ || next_check != check_mask_)
        {
            FlushBuffer();
            set_mask_ = next_set;
            check_mask_ = next_check;
        }
    }

    void ClearImage(const psx::VideoRect& rect, std::uint8_t r, std::uint8_t g,
                    std::uint8_t b) override
    {
        if (rect.w <= 0 || rect.h <= 0 || !device_ || !vram_1x_)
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
            .tpage = tpage_no_texture_bit, .r = r, .g = g, .b = b, .a = opaque_alpha};
        for (const auto& [sy, sh] : spans(rect.y, rect.h, vram_height))
        {
            for (const auto& [sx, sw] : spans(rect.x, rect.w, vram_width))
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
            rect.w * rect.h > vram_width * vram_height || !device_ || !vram_1x_)
        {
            return;
        }
        FlushBuffer();
        const SDL_Rect area = ClampToVram({rect.x, rect.y, rect.w, rect.h});
        const std::size_t count =
            static_cast<std::size_t>(rect.w) * static_cast<std::size_t>(rect.h);
        const auto bytes = static_cast<Uint32>(count * 4U);
        if (area.w <= 0 || area.h <= 0 || bytes > vram_bytes)
        {
            return;
        }
        const auto [base_offset, cycle] = upload_ring_.Alloc(bytes, vram_bytes);
        auto* base = static_cast<std::uint8_t*>(
            SDL_MapGPUTransferBuffer(device_.get(), upload_transfer_.Get(), cycle));
        if (base == nullptr)
        {
            return;
        }
        ConvertRgb5551ToRgba(reinterpret_cast<const std::uint16_t*>(pixels), base + base_offset,
                             count);
        SDL_UnmapGPUTransferBuffer(device_.get(), upload_transfer_.Get());

        if (SDL_GPUCommandBuffer* cmd = AcquireCmd(); cmd != nullptr)
        {
            const auto offset =
                base_offset +
                static_cast<Uint32>((((area.y - rect.y) * rect.w) + (area.x - rect.x)) * 4);
            SDL_GPUCopyPass* copy = SDL_BeginGPUCopyPass(cmd);
            const SDL_GPUTextureTransferInfo src{upload_transfer_.Get(), offset,
                                                 static_cast<Uint32>(rect.w),
                                                 static_cast<Uint32>(area.h)};
            const SDL_GPUTextureRegion dst = TexRegion(vram_1x_.Get(), area);
            SDL_UploadToGPUTexture(copy, &src, &dst, false);
            SDL_EndGPUCopyPass(copy);
            MarkTileBits(vram_dirty_tiles_, area);
        }
    }

    void StoreImage(const psx::VideoRect& rect, std::uint32_t* pixels) override
    {
        if (pixels == nullptr || rect.w <= 0 || rect.h <= 0 || rect.x < 0 || rect.y < 0 ||
            rect.x + rect.w > vram_width || rect.y + rect.h > vram_height || !device_ || !vram_1x_)
        {
            return;
        }
        FlushBuffer();
        if (SDL_GPUCommandBuffer* cmd = AcquireCmd(); cmd != nullptr)
        {
            SDL_GPUCopyPass* copy = SDL_BeginGPUCopyPass(cmd);
            const SDL_GPUTextureRegion region =
                TexRegion(vram_1x_.Get(), {rect.x, rect.y, rect.w, rect.h});
            const SDL_GPUTextureTransferInfo transfer{download_transfer_.Get(), 0U,
                                                      static_cast<Uint32>(rect.w),
                                                      static_cast<Uint32>(rect.h)};
            SDL_DownloadFromGPUTexture(copy, &region, &transfer);
            SDL_EndGPUCopyPass(copy);
            SDL_GPUDevice* dev = device_.get();
            const GpuFenceHandle fence(dev, SDL_SubmitGPUCommandBufferAndAcquireFence(cmd_));
            ResetSubmittedCmd();
            if (fence)
            {
                SDL_GPUFence* raw = fence.Get();
                SDL_WaitForGPUFences(dev, true, &raw, 1U);
            }
            if (const auto* mapped = static_cast<const std::uint8_t*>(
                    SDL_MapGPUTransferBuffer(dev, download_transfer_.Get(), false));
                mapped != nullptr)
            {
                ConvertRgbaToRgb5551Words(mapped, pixels,
                                          static_cast<std::size_t>(rect.w) *
                                              static_cast<std::size_t>(rect.h));
                SDL_UnmapGPUTransferBuffer(dev, download_transfer_.Get());
            }
        }
    }

    void MoveImage(const psx::VideoRect& rect, unsigned int dst_x, unsigned int dst_y) override
    {
        if ((std::cmp_equal(rect.x, dst_x) && std::cmp_equal(rect.y, dst_y)) || !device_ ||
            !vram_1x_)
        {
            return;
        }
        FlushBuffer();
        const int sx = std::clamp<int>(rect.x, 0, vram_width - 1);
        const int sy = std::clamp<int>(rect.y, 0, vram_height - 1);
        const int dx = std::clamp(static_cast<int>(dst_x), 0, vram_width - 1);
        const int dy = std::clamp(static_cast<int>(dst_y), 0, vram_height - 1);
        const int cw = std::clamp<int>(rect.w, 0, std::min(vram_width - sx, vram_width - dx));
        const int ch = std::clamp<int>(rect.h, 0, std::min(vram_height - sy, vram_height - dy));
        if (SDL_GPUCommandBuffer* cmd = (cw > 0 && ch > 0) ? AcquireCmd() : nullptr; cmd != nullptr)
        {
            SDL_GPUCopyPass* copy = SDL_BeginGPUCopyPass(cmd);
            const SDL_GPUTextureLocation src = TexLoc(vram_1x_.Get(), sx, sy);
            const SDL_GPUTextureLocation mid = TexLoc(vram_sample_.Get(), sx, sy);
            const SDL_GPUTextureLocation dst = TexLoc(vram_1x_.Get(), dx, dy);
            SDL_CopyGPUTextureToTexture(copy, &src, &mid, static_cast<Uint32>(cw),
                                        static_cast<Uint32>(ch), 1U, false);
            SDL_CopyGPUTextureToTexture(copy, &mid, &dst, static_cast<Uint32>(cw),
                                        static_cast<Uint32>(ch), 1U, false);
            SDL_EndGPUCopyPass(copy);
            MarkTileBits(vram_dirty_tiles_, {dx, dy, cw, ch});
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

    [[nodiscard]] psx::FrameInfo GetFrameInfo() const override { return frame_; }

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
                    cur_tpage_ = static_cast<std::uint16_t>((uv >> 16U) & tpage_mask);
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
                                                  flags.textured && (cur_twin_ & 0xFFU) == 0xFFU);
        const auto [v_min, v_max] =
            ComputeAxisUv(verts, n_verts, &GpuVertex::v, &GpuVertex::y,
                          flags.textured && ((cur_twin_ >> 8U) & 0xFFU) == 0xFFU);
        const bool dither = flags.shade && (flags.gouraud || flags.textured) && dither_flag_;
        const auto packed_tpage = static_cast<std::uint16_t>(
            (cur_tpage_ & tpage_mask) | (flags.textured ? 0U : tpage_no_texture_bit) |
            tpage_polygon_bit | (dither ? tpage_dither_bit : 0U));
        for (std::size_t i = 0U; i < n_verts; ++i)
        {
            verts[i].clut = clut;
            verts[i].tpage = packed_tpage;
            verts[i].twin = cur_twin_;
            verts[i].u_min = u_min;
            verts[i].v_min = v_min;
            verts[i].u_max = u_max;
            verts[i].v_max = v_max;
        }
        const bool t0 = ValidTriangleSpan(verts[0], verts[1], verts[2]);
        const bool t1 = quad && ValidTriangleSpan(verts[2], verts[1], verts[3]);
        const std::uint16_t* idx = quad_idx.data() + (t0 ? 0U : 3U);
        const std::size_t n_idx = (t0 ? 3U : 0U) + (t1 ? 3U : 0U);
        const SDL_Rect box =
            n_idx != 0U ? ClipVertexBounds(verts.data(), n_verts) : SDL_Rect{0, 0, 0, 0};
        if (box.w > 0 && box.h > 0)
        {
            FlushForHazard(flags.textured, flags.semi, cur_tpage_, clut, box, n_verts, n_idx);
            AppendVertices(verts.data(), n_verts, idx, n_idx, flags.textured, flags.semi, box,
                           cur_tpage_, clut);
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
        if (std::abs(dx) >= vram_width || std::abs(dy) >= vram_height)
        {
            return;
        }
        const SDL_Rect raw{std::min(p0.x, p1.x) + draw_offset_x_,
                           std::min(p0.y, p1.y) + draw_offset_y_, std::abs(dx) + 1,
                           std::abs(dy) + 1};
        SDL_Rect seg_box{};
        if (!SDL_GetRectIntersection(&raw, &scissor_, &seg_box))
        {
            return;
        }
        FlushForHazard(false, semi, cur_tpage_, 0U, seg_box, 4U, 6U);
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
        GpuVertex tmpl{.tpage = static_cast<std::uint16_t>((cur_tpage_ & tpage_mask) |
                                                           tpage_no_texture_bit |
                                                           (dither_flag_ ? tpage_dither_bit : 0U)),
                       .twin = cur_twin_};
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
        static constexpr std::array<int, 4> tile_sizes = {0, 1, 8, 16};
        int w = tile_sizes[(static_cast<unsigned>(flags.code) >> 3U) & 3U];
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
                .tpage = static_cast<std::uint16_t>((cur_tpage_ & tpage_mask) |
                                                    (flags.textured ? 0U : tpage_no_texture_bit)),
                .twin = cur_twin_,
                .u_min = static_cast<std::int16_t>(tex_flip_x_ ? (tu - w + 1) : tu),
                .v_min = static_cast<std::int16_t>(tex_flip_y_ ? (tv - h + 1) : tv),
                .u_max = static_cast<std::int16_t>(tex_flip_x_ ? tu : (tu + w - 1)),
                .v_max = static_cast<std::int16_t>(tex_flip_y_ ? tv : (tv + h - 1))};
            SetVertexColor(tmpl, packets[0], flags.shade, flags.semi);
            EmitQuad({.x0 = x,
                      .y0 = y,
                      .x1 = x + w,
                      .y1 = y + h,
                      .u0 = tex_flip_x_ ? (tu + 1) : tu,
                      .v0 = tex_flip_y_ ? (tv + 1) : tv,
                      .u1 = tex_flip_x_ ? (tu + 1 - w) : (tu + w),
                      .v1 = tex_flip_y_ ? (tv + 1 - h) : (tv + h),
                      .tmpl = tmpl,
                      .textured = flags.textured,
                      .semi = flags.semi,
                      .check_hazard = true});
        }
        return at;
    }

    [[nodiscard]] SDL_GPUCommandBuffer* AcquireCmd()
    {
        if (cmd_ == nullptr && device_)
        {
            cmd_ = SDL_AcquireGPUCommandBuffer(device_.get());
            if (cmd_ == nullptr)
            {
                core::Log::Error("video", "SDL_AcquireGPUCommandBuffer: {}", SDL_GetError());
            }
        }
        return cmd_;
    }

    void ResetSubmittedCmd() noexcept
    {
        cmd_ = nullptr;
        upload_ring_.Reset();
        vtx_transfer_ring_.Reset();
        vbuf_ring_.Reset();
        ibuf_ring_.Reset();
    }

    void SubmitCmd()
    {
        if (cmd_ != nullptr)
        {
            SDL_SubmitGPUCommandBuffer(cmd_);
            ResetSubmittedCmd();
        }
    }

    void ConfigureVSync()
    {
        SDL_GPUDevice* dev = device_.get();
        if (dev == nullptr || !window_claim_ || window_ == nullptr)
        {
            return;
        }
        SDL_GPUPresentMode mode = SDL_GPU_PRESENTMODE_VSYNC;
#ifndef __ANDROID__
        if (SDL_WindowSupportsGPUPresentMode(dev, window_, SDL_GPU_PRESENTMODE_MAILBOX))
        {
            mode = SDL_GPU_PRESENTMODE_MAILBOX;
        }
        else if (SDL_WindowSupportsGPUPresentMode(dev, window_, SDL_GPU_PRESENTMODE_IMMEDIATE))
        {
            mode = SDL_GPU_PRESENTMODE_IMMEDIATE;
        }
#endif
        if (applied_present_mode_ != mode &&
            SDL_SetGPUSwapchainParameters(dev, window_, SDL_GPU_SWAPCHAINCOMPOSITION_SDR, mode))
        {
            applied_present_mode_ = mode;
        }
    }

    void EnsurePresentPipeline(SDL_GPUTextureFormat fmt)
    {
        if (present_pipe_ && present_pipe_format_ == fmt)
        {
            return;
        }
        present_pipe_ = CreateSpvPipeline(device_.get(), present_vert_spv, present_vert_spv_len,
                                          present_frag_spv, present_frag_spv_len, 0U, fmt);
        present_pipe_format_ = present_pipe_ ? fmt : SDL_GPU_TEXTUREFORMAT_INVALID;
    }

    void ResetBatchBuffer() noexcept
    {
        vertex_count_ = index_count_ = 0U;
        batch_has_texture_ = batch_has_semitrans_ = false;
        pending_tiles_.fill(0ULL);
        batch_sample_tiles_.fill(0ULL);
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
        const SDL_Rect raw{x0 + draw_offset_x_, y0 + draw_offset_y_, x1 - x0 + 1, y1 - y0 + 1};
        SDL_Rect clipped{};
        return SDL_GetRectIntersection(&raw, &scissor_, &clipped) ? clipped : SDL_Rect{0, 0, 0, 0};
    }

    void FlushForHazard(bool is_textured, bool is_semi, std::uint16_t tpage, std::uint16_t clut,
                        const SDL_Rect& box, std::size_t need_verts, std::size_t need_indices)
    {
        bool tex_hazard = false;
        if (is_textured && vertex_count_ != 0U)
        {
            VisitSampleRects(
                tpage, clut, [&](const SDL_Rect& r) noexcept
                { tex_hazard = tex_hazard || OverlapsTileBits(pending_tiles_, r, true); });
        }
        if (vertex_count_ + need_verts > max_vertices ||
            index_count_ + need_indices > max_indices || tex_hazard ||
            ((is_semi || check_mask_) && OverlapsTileBits(pending_tiles_, box)))
        {
            FlushBuffer();
        }
    }

    void AppendVertices(const GpuVertex* verts, std::size_t n_verts, const std::uint16_t* idx,
                        std::size_t n_idx, bool is_textured, bool is_semi, const SDL_Rect& box,
                        std::uint16_t tpage = 0U, std::uint16_t clut = 0U)
    {
        const auto base = static_cast<std::uint16_t>(vertex_count_);
        std::memcpy(&vertices_[vertex_count_], verts, n_verts * sizeof(GpuVertex));
        for (std::size_t i = 0U; i < n_idx; ++i)
        {
            indices_[index_count_ + i] = static_cast<std::uint16_t>(base + idx[i]);
        }
        vertex_count_ += n_verts;
        index_count_ += n_idx;
        batch_has_texture_ = batch_has_texture_ || is_textured;
        batch_has_semitrans_ = batch_has_semitrans_ || is_semi;
        MarkTileBits(pending_tiles_, box);
        if (is_textured)
        {
            VisitSampleRects(tpage, clut, [&](const SDL_Rect& r) noexcept
                             { MarkTileBits(batch_sample_tiles_, r, true); });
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
            AppendVertices(verts.data(), 4U, quad_idx.data(), 6U, false, false,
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
            FlushForHazard(q.textured, q.semi, cur_tpage_, q.tmpl.clut, box, 4U, 6U);
        }
        else if (vertex_count_ + 4U > max_vertices || index_count_ + 6U > max_indices)
        {
            FlushBuffer();
        }
        AppendVertices(verts.data(), 4U, quad_idx.data(), 6U, q.textured, q.semi, box, cur_tpage_,
                       q.tmpl.clut);
    }

    void UpdateScissor()
    {
        const int width = area_end_x_ - area_start_x_ + 1;
        const int height = area_end_y_ - area_start_y_ + 1;
        const SDL_Rect next = (width <= 0 || height <= 0)
                                  ? SDL_Rect{0, 0, 0, 0}
                                  : ClampToVram({area_start_x_, area_start_y_, width, height});
        if (next.x != scissor_.x || next.y != scissor_.y || next.w != scissor_.w ||
            next.h != scissor_.h)
        {
            FlushBuffer();
            scissor_ = next;
        }
    }

    void RestoreSurfaceIfPending()
    {
        SurfaceState expected = SurfaceState::RestorePending;
        if (!surface_state_.compare_exchange_strong(expected, SurfaceState::Active,
                                                    std::memory_order_acq_rel,
                                                    std::memory_order_acquire))
        {
            return;
        }
        FlushBuffer();
        SubmitCmd();
        SDL_WaitForGPUIdle(device_.get());
        swapchain_acquire_warned_ = false;
        applied_present_mode_.reset();
        present_pipe_.Reset();
        present_pipe_format_ = SDL_GPU_TEXTUREFORMAT_INVALID;
        ConfigureVSync();
    }

    void DrawSwapchainFrame(SDL_GPUCommandBuffer* cmd, SDL_GPUTexture* swapchain,
                            SDL_GPUTextureFormat fmt, Uint32 sc_w, Uint32 sc_h)
    {
        EnsurePresentPipeline(fmt);
        const PresentLayout layout = ComputePresentLayout(
            static_cast<int>(sc_w), static_cast<int>(sc_h),
            {frame_.display_x, frame_.display_y, frame_.display_w, frame_.display_h},
            ConsoleDisplayAspect(disp_horiz_, disp_v_lines_, display_pal_));
        if (!present_pipe_ || !sampler_ || layout.src.w <= 0 || layout.src.h <= 0 ||
            layout.dst.w <= 0 || layout.dst.h <= 0)
        {
            return;
        }
        SDL_GPURenderPass* pass = BeginClearPass(cmd, swapchain, {0.0F, 0.0F, 0.0F, 1.0F});
        if (pass == nullptr)
        {
            return;
        }
        const auto f = [](int v) noexcept { return static_cast<float>(v); };
        const SDL_GPUViewport vp{
            f(layout.dst.x), f(layout.dst.y), f(layout.dst.w), f(layout.dst.h), 0.0F, 1.0F};
        const SDL_GPUTextureSamplerBinding bind{vram_1x_.Get(), sampler_.Get()};
        const std::array<float, 5> ubo{f(layout.src.x), f(layout.src.y), f(layout.src.w),
                                       f(layout.src.h), frame_.color_24bit ? 1.0F : 0.0F};
        SDL_BindGPUGraphicsPipeline(pass, present_pipe_.Get());
        SDL_SetGPUViewport(pass, &vp);
        SDL_BindGPUFragmentSamplers(pass, 0U, &bind, 1U);
        SDL_PushGPUFragmentUniformData(cmd, 0U, ubo.data(), sizeof(ubo));
        SDL_DrawGPUPrimitives(pass, 3U, 1U, 0U, 0U);
        SDL_EndGPURenderPass(pass);
    }

    void PresentSwapchain(SDL_GPUCommandBuffer* cmd)
    {
        SDL_GPUTexture* swapchain = nullptr;
        Uint32 sc_w = 0U;
        Uint32 sc_h = 0U;
        if (!SDL_WaitAndAcquireGPUSwapchainTexture(cmd, window_, &swapchain, &sc_w, &sc_h))
        {
            if (!swapchain_acquire_warned_)
            {
                swapchain_acquire_warned_ = true;
                core::Log::Warn("video", "SDL_WaitAndAcquireGPUSwapchainTexture failed: {}",
                                SDL_GetError());
            }
            return;
        }
        swapchain_acquire_warned_ = false;
        if (swapchain == nullptr || sc_w == 0U || sc_h == 0U)
        {
            return;
        }
        const SDL_GPUTextureFormat fmt = SDL_GetGPUSwapchainTextureFormat(device_.get(), window_);
        if (fmt == SDL_GPU_TEXTUREFORMAT_INVALID)
        {
            return;
        }
        if (!frame_.display_on)
        {
            ClearColorTarget(cmd, swapchain, {0.0F, 0.0F, 0.0F, 1.0F});
            return;
        }
        DrawSwapchainFrame(cmd, swapchain, fmt, sc_w, sc_h);
    }

    struct BatchUpload
    {
        Uint32 vbuf_off = 0U;
        Uint32 ibuf_off = 0U;
    };

    std::optional<BatchUpload> UploadBatchBuffers(SDL_GPUCommandBuffer* cmd, bool is_clear)
    {
        SDL_GPUDevice* dev = device_.get();
        const auto vtx_bytes = static_cast<Uint32>(vertex_count_ * sizeof(GpuVertex));
        const auto idx_bytes = static_cast<Uint32>(index_count_ * sizeof(std::uint16_t));
        const Uint32 vtx_aligned = AlignRingBytes(vtx_bytes);
        const auto [xfer_off, xfer_cycle] =
            vtx_transfer_ring_.Alloc(vtx_aligned + idx_bytes, vtx_transfer_ring_bytes);
        auto* mapped = static_cast<std::uint8_t*>(
            SDL_MapGPUTransferBuffer(dev, vtx_transfer_.Get(), xfer_cycle));
        if (mapped == nullptr)
        {
            return std::nullopt;
        }
        std::memcpy(mapped + xfer_off, vertices_.data(), vtx_bytes);
        std::memcpy(mapped + xfer_off + vtx_aligned, indices_.data(), idx_bytes);
        SDL_UnmapGPUTransferBuffer(dev, vtx_transfer_.Get());

        const auto [vbuf_off, vbuf_cycle] = vbuf_ring_.Alloc(vtx_bytes, vbuf_ring_bytes);
        const auto [ibuf_off, ibuf_cycle] = ibuf_ring_.Alloc(idx_bytes, ibuf_ring_bytes);

        const bool sync_tex =
            batch_has_texture_ && TilesOverlap(vram_dirty_tiles_, batch_sample_tiles_);
        SDL_Rect copy_1x = sync_tex ? TileMaskBounds(vram_dirty_tiles_) : SDL_Rect{0, 0, 0, 0};
        if (!is_clear && (batch_has_semitrans_ || check_mask_))
        {
            copy_1x = UnionRect(copy_1x, TileMaskBounds(pending_tiles_));
        }

        SDL_GPUCopyPass* copy = SDL_BeginGPUCopyPass(cmd);
        const SDL_GPUTransferBufferLocation vsrc{vtx_transfer_.Get(), xfer_off};
        const SDL_GPUBufferRegion vdst{vbuf_.Get(), vbuf_off, vtx_bytes};
        const SDL_GPUTransferBufferLocation isrc{vtx_transfer_.Get(), xfer_off + vtx_aligned};
        const SDL_GPUBufferRegion idst{ibuf_.Get(), ibuf_off, idx_bytes};
        SDL_UploadToGPUBuffer(copy, &vsrc, &vdst, vbuf_cycle);
        SDL_UploadToGPUBuffer(copy, &isrc, &idst, ibuf_cycle);
        if (copy_1x.w > 0 && copy_1x.h > 0)
        {
            const SDL_GPUTextureLocation csrc = TexLoc(vram_1x_.Get(), copy_1x.x, copy_1x.y);
            const SDL_GPUTextureLocation cdst = TexLoc(vram_sample_.Get(), copy_1x.x, copy_1x.y);
            SDL_CopyGPUTextureToTexture(copy, &csrc, &cdst, static_cast<Uint32>(copy_1x.w),
                                        static_cast<Uint32>(copy_1x.h), 1U, false);
        }
        if (sync_tex)
        {
            vram_dirty_tiles_.fill(0ULL);
        }
        SDL_EndGPUCopyPass(copy);
        return BatchUpload{.vbuf_off = vbuf_off, .ibuf_off = ibuf_off};
    }

    void DrawBatchPass(SDL_GPUCommandBuffer* cmd, bool is_clear, const BatchUpload& upload)
    {
        SDL_GPUColorTargetInfo color_target{};
        color_target.texture = vram_1x_.Get();
        color_target.load_op = SDL_GPU_LOADOP_LOAD;
        color_target.store_op = SDL_GPU_STOREOP_STORE;
        SDL_GPURenderPass* pass = SDL_BeginGPURenderPass(cmd, &color_target, 1U, nullptr);
        if (pass == nullptr)
        {
            return;
        }
        const SDL_GPUViewport viewport{
            0.0F, 0.0F, static_cast<float>(vram_width), static_cast<float>(vram_height),
            0.0F, 1.0F};
        const SDL_Rect scissor = is_clear ? SDL_Rect{0, 0, vram_width, vram_height} : scissor_;
        const SDL_GPUBufferBinding vb{vbuf_.Get(), upload.vbuf_off};
        const SDL_GPUBufferBinding ib{ibuf_.Get(), upload.ibuf_off};
        const SDL_GPUTextureSamplerBinding sampler{vram_sample_.Get(), sampler_.Get()};
        const std::array<float, 4> vubo{is_clear ? 0.0F : static_cast<float>(draw_offset_x_),
                                        is_clear ? 0.0F : static_cast<float>(draw_offset_y_),
                                        static_cast<float>(vram_width),
                                        static_cast<float>(vram_height)};
        const std::array<std::uint32_t, 4> fubo{(!is_clear && set_mask_) ? 1U : 0U,
                                                (!is_clear && check_mask_) ? 1U : 0U, 0U, 0U};
        SDL_BindGPUGraphicsPipeline(pass, psx_pipe_.Get());
        SDL_SetGPUViewport(pass, &viewport);
        SDL_SetGPUScissor(pass, &scissor);
        SDL_BindGPUVertexBuffers(pass, 0U, &vb, 1U);
        SDL_BindGPUIndexBuffer(pass, &ib, SDL_GPU_INDEXELEMENTSIZE_16BIT);
        SDL_PushGPUVertexUniformData(cmd, 0U, vubo.data(), sizeof(vubo));
        SDL_BindGPUFragmentSamplers(pass, 0U, &sampler, 1U);
        SDL_PushGPUFragmentUniformData(cmd, 0U, fubo.data(), sizeof(fubo));
        SDL_DrawGPUIndexedPrimitives(pass, static_cast<Uint32>(index_count_), 1U, 0U, 0, 0U);
        SDL_EndGPURenderPass(pass);
    }

    void FlushBatch(bool is_clear)
    {
        if (vertex_count_ == 0U || index_count_ == 0U)
        {
            return;
        }
        if ((!is_clear && (scissor_.w <= 0 || scissor_.h <= 0)) || !device_)
        {
            ResetBatchBuffer();
            return;
        }
        SDL_GPUCommandBuffer* cmd = AcquireCmd();
        const auto upload = cmd != nullptr ? UploadBatchBuffers(cmd, is_clear) : std::nullopt;
        if (!upload)
        {
            ResetBatchBuffer();
            return;
        }
        DrawBatchPass(cmd, is_clear, *upload);
        for (std::size_t row = 0U; row < vram_tile_rows; ++row)
        {
            vram_dirty_tiles_[row] |= pending_tiles_[row];
        }
        ResetBatchBuffer();
    }

    // Destruction order matters: device_ and window_claim_ must outlive all GPU resources below.
    SDL_Window* window_ = nullptr;
    GpuDeviceHandle device_{nullptr, SDL_DestroyGPUDevice};
    GpuWindowClaimHandle window_claim_;
    GpuTextureHandle vram_1x_;
    GpuTextureHandle vram_sample_;
    GpuSamplerHandle sampler_;
    GpuBufferHandle vbuf_;
    GpuBufferHandle ibuf_;
    GpuTransferBufferHandle vtx_transfer_;
    GpuTransferBufferHandle upload_transfer_;
    GpuTransferBufferHandle download_transfer_;
    GpuPipelineHandle psx_pipe_;
    GpuPipelineHandle present_pipe_;
    SDL_GPUTextureFormat present_pipe_format_ = SDL_GPU_TEXTUREFORMAT_INVALID;
    SDL_GPUCommandBuffer* cmd_ = nullptr;
    RingCursor upload_ring_{};
    RingCursor vtx_transfer_ring_{};
    RingCursor vbuf_ring_{};
    RingCursor ibuf_ring_{};
    std::atomic<SurfaceState> surface_state_{SurfaceState::Active};
    std::optional<SDL_GPUPresentMode> applied_present_mode_;
    bool swapchain_acquire_warned_ = false;

    std::array<GpuVertex, max_vertices> vertices_{};
    std::array<std::uint16_t, max_indices> indices_{};
    std::size_t vertex_count_ = 0U;
    std::size_t index_count_ = 0U;
    bool batch_has_texture_ = false;
    bool batch_has_semitrans_ = false;
    VramTileMask pending_tiles_{};
    VramTileMask batch_sample_tiles_{};
    VramTileMask vram_dirty_tiles_{};

    std::uint16_t cur_tpage_ = 0U;
    std::uint32_t cur_twin_ = default_twin;
    bool tex_flip_x_ = false;
    bool tex_flip_y_ = false;
    bool dither_flag_ = false;
    bool set_mask_ = false;
    bool check_mask_ = false;

    psx::FrameInfo frame_{.display_w = 256};
    bool display_pal_ = false;
    int disp_horiz_ = 256;
    int disp_v_lines_ = 240;
    int draw_offset_x_ = 0;
    int draw_offset_y_ = 0;
    int area_start_x_ = 0;
    int area_start_y_ = 0;
    int area_end_x_ = vram_width - 1;
    int area_end_y_ = vram_height - 1;
    SDL_Rect scissor_{0, 0, vram_width, vram_height};
};

}

std::expected<std::unique_ptr<psx::Video>, std::string> CreateVulkanVideo(SDL_Window* window,
                                                                          bool gpu_debug)
{
    auto video = std::make_unique<VulkanVideo>();
    if (auto init = video->Init(window, gpu_debug); !init)
    {
        return std::unexpected(std::move(init.error()));
    }
    return video;
}

}
