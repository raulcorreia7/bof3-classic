#include "console/kernel/kernel.h"

#include "base/log.h"
#include "console/bus/console.h"
#include "console/kernel/vsync.h"

#include <algorithm>
#include <array>
#include <cstddef>
#include <cstdint>
#include <memory>

#if defined(__SANITIZE_ADDRESS__)
  #define PSX_KERNEL_ASAN 1
#elif defined(__has_feature)
  #if __has_feature(address_sanitizer)
    #define PSX_KERNEL_ASAN 1
  #endif
#endif

#if defined(PSX_KERNEL_ASAN) && defined(__linux__)
  #define PSX_KERNEL_USE_UCONTEXT 1
  #include <sanitizer/common_interface_defs.h>
  #include <ucontext.h>
  #include <vector>
#else
  #define PSX_KERNEL_USE_UCONTEXT 0
  #define MINICORO_IMPL
  #define MCO_NO_MULTITHREAD
  #include <minicoro.h>
#endif

namespace
{
constexpr std::uint32_t thread_id_base = 0xFF000000U;
constexpr std::int32_t invalid_thread_id = -1;
constexpr std::uint32_t thread_index_mask = 0xFFFFU;
constexpr int max_threads = 8;
constexpr std::size_t stack_size = std::size_t{128U} * 1024U;
constexpr std::size_t main_stack_size = std::size_t{1024U} * 1024U;

using ThreadEntryFn = std::int32_t (*)();

#if PSX_KERNEL_USE_UCONTEXT
struct Fiber
{
    ucontext_t ctx{};
    ucontext_t caller_ctx{};
    std::vector<std::byte> stack;
    void (*fn)(int) = nullptr;
    int index = 0;
    bool dead = false;
    void* caller_fake_stack = nullptr;
    const void* caller_stack_bottom = nullptr;
    std::size_t caller_stack_size = 0;
};
#endif

#if !PSX_KERNEL_USE_UCONTEXT
struct McoCoroDeleter
{
    void operator()(mco_coro* coro) const noexcept
    {
        if (coro != nullptr)
        {
            mco_destroy(coro);
        }
    }
};

using UniqueCoro = std::unique_ptr<mco_coro, McoCoroDeleter>;
#endif

struct KernelState
{
    void (*main_fn)() = nullptr;
    std::array<ThreadEntryFn, max_threads> entry{};
#if PSX_KERNEL_USE_UCONTEXT
    std::array<std::unique_ptr<Fiber>, max_threads> coro{};
    Fiber* active_fiber = nullptr;
#else
    std::array<UniqueCoro, max_threads> coro{};
#endif
    std::array<bool, max_threads> open{};
    std::array<std::uint8_t, max_threads> resume_sites{};
    int current = 0;
    int next = 0;
    bool at_vsync = false;
    psx::ProgramRunner program_runner = nullptr;
};

KernelState kernel;

void RunThreadBody(int index)
{
    if (index == 0)
    {
        kernel.main_fn();
        return;
    }
    const auto self = static_cast<std::size_t>(index);
    kernel.entry[self]();
    kernel.open[self] = false;
    kernel.resume_sites[self] = 0;
    kernel.next = 0;
}

#if PSX_KERNEL_USE_UCONTEXT
void FiberTrampoline(int index)
{
    Fiber& fiber = *kernel.coro[static_cast<std::size_t>(index)];
    __sanitizer_finish_switch_fiber(nullptr, &fiber.caller_stack_bottom, &fiber.caller_stack_size);
    fiber.fn(fiber.index);
    fiber.dead = true;
    __sanitizer_start_switch_fiber(nullptr, fiber.caller_stack_bottom, fiber.caller_stack_size);
    setcontext(&fiber.caller_ctx);
}

bool CreateFiber(int index, std::size_t fiber_stack_size)
{
    const auto slot = static_cast<std::size_t>(index);
    auto fiber = std::make_unique<Fiber>();
    fiber->stack.resize(fiber_stack_size);
    fiber->fn = RunThreadBody;
    fiber->index = index;
    if (getcontext(&fiber->ctx) != 0)
    {
        return false;
    }
    fiber->ctx.uc_stack.ss_sp = fiber->stack.data();
    fiber->ctx.uc_stack.ss_size = fiber->stack.size();
    fiber->ctx.uc_link = nullptr;
    makecontext(&fiber->ctx, reinterpret_cast<void (*)()>(FiberTrampoline), 1, index);
    kernel.coro[slot] = std::move(fiber);
    return true;
}

void DestroyFiber(std::size_t slot)
{
    kernel.coro[slot].reset();
}

void ResumeActiveFiber(std::size_t slot)
{
    Fiber& fiber = *kernel.coro[slot];
    if (fiber.dead)
    {
        return;
    }
    kernel.active_fiber = &fiber;
    __sanitizer_start_switch_fiber(&fiber.caller_fake_stack, fiber.stack.data(),
                                   fiber.stack.size());
    swapcontext(&fiber.caller_ctx, &fiber.ctx);
    kernel.active_fiber = nullptr;
    __sanitizer_finish_switch_fiber(fiber.caller_fake_stack, nullptr, nullptr);
}

void YieldCurrentFiber()
{
    Fiber& fiber = *kernel.active_fiber;
    void* fiber_fake_stack = nullptr;
    __sanitizer_start_switch_fiber(&fiber_fake_stack, fiber.caller_stack_bottom,
                                   fiber.caller_stack_size);
    swapcontext(&fiber.ctx, &fiber.caller_ctx);
    __sanitizer_finish_switch_fiber(fiber_fake_stack, &fiber.caller_stack_bottom,
                                    &fiber.caller_stack_size);
}

bool IsMainFiberDead()
{
    return kernel.coro[0] == nullptr || kernel.coro[0]->dead;
}
#else
void MinicoroEntry(mco_coro* co)
{
    const auto index = static_cast<int>(reinterpret_cast<std::intptr_t>(mco_get_user_data(co)));
    RunThreadBody(index);
}

bool CreateFiber(int index, std::size_t fiber_stack_size)
{
    const auto slot = static_cast<std::size_t>(index);
    kernel.coro[slot].reset();
    mco_desc desc = mco_desc_init(MinicoroEntry, fiber_stack_size);
    desc.user_data = reinterpret_cast<void*>(static_cast<std::intptr_t>(index));
    mco_coro* raw = nullptr;
    if (mco_create(&raw, &desc) != MCO_SUCCESS)
    {
        return false;
    }
    kernel.coro[slot].reset(raw);
    return true;
}

void DestroyFiber(std::size_t slot)
{
    kernel.coro[slot].reset();
}

void ResumeActiveFiber(std::size_t slot)
{
    mco_resume(kernel.coro[slot].get());
}

void YieldCurrentFiber()
{
    mco_yield(mco_running());
}

bool IsMainFiberDead()
{
    return mco_status(kernel.coro[0].get()) == MCO_DEAD;
}
#endif

void SwitchTo(int index)
{
    if (index == kernel.current)
    {
        return;
    }
    kernel.next = index;
    YieldCurrentFiber();
}

}

namespace psx
{
void SetProgramRunner(ProgramRunner runner)
{
    kernel.program_runner = runner;
}

bool StartGame(void (*entry)())
{
    ShutdownKernel();
    kernel.main_fn = entry;
    return CreateFiber(0, main_stack_size);
}

void ShutdownKernel()
{
    for (std::size_t i = 0; i < kernel.coro.size(); ++i)
    {
        DestroyFiber(i);
        kernel.open[i] = false;
        kernel.entry[i] = nullptr;
    }
#if PSX_KERNEL_USE_UCONTEXT
    kernel.active_fiber = nullptr;
#endif
    kernel.current = 0;
    kernel.next = 0;
    kernel.at_vsync = false;
    kernel.resume_sites.fill(0);
}

bool ResumeGame()
{
    for (;;)
    {
        kernel.at_vsync = false;
        kernel.next = kernel.current;
        ResumeActiveFiber(static_cast<std::size_t>(kernel.current));
        if (IsMainFiberDead())
        {
            return false;
        }
        if (kernel.at_vsync)
        {
            return true;
        }
        kernel.current = kernel.next;
    }
}

void YieldAtVSync()
{
    kernel.at_vsync = true;
    YieldCurrentFiber();
}

void YieldOneVBlank()
{
    ActiveConsole()->events.SetPendingVBlanks(1);
    YieldAtVSync();
}

bool IsInGameFiber() noexcept
{
#if PSX_KERNEL_USE_UCONTEXT
    return kernel.active_fiber != nullptr;
#else
    return mco_running() != nullptr;
#endif
}

void SetResumeSite(std::uint8_t site) noexcept
{
    kernel.resume_sites[static_cast<std::size_t>(kernel.current)] = site;
}

bool AnyThreadAtResumeSite(int (*matches)(std::uint8_t)) noexcept
{
    return std::ranges::any_of(kernel.resume_sites, matches);
}

}

// NOLINTBEGIN(readability-identifier-naming)
extern "C"
{
    std::int32_t OpenTh(std::int32_t (*func)(), [[maybe_unused]] std::uint32_t sp,
                        [[maybe_unused]] std::uint32_t gp)
    {
        for (int i = 1; i < max_threads; ++i)
        {
            const auto slot = static_cast<std::size_t>(i);
            if (kernel.open[slot] || i == kernel.current)
            {
                continue;
            }
            kernel.entry[slot] = func;
            if (!CreateFiber(i, stack_size))
            {
                break;
            }
            kernel.open[slot] = true;
            return static_cast<std::int32_t>(thread_id_base | static_cast<std::uint32_t>(i));
        }
        core::Log::Warn(
            "game", "the game asked for a thread but all of them are in use; the request failed");
        return invalid_thread_id;
    }

    std::int32_t CloseTh(std::int32_t thread)
    {
        const auto index =
            static_cast<std::size_t>(static_cast<std::uint32_t>(thread) & thread_index_mask);
        if (index == 0 || index >= max_threads)
        {
            return 0;
        }
        kernel.open[index] = false;
        kernel.resume_sites[index] = 0;
        return 1;
    }

    std::int32_t ChangeTh(std::int32_t thread)
    {
        const auto index =
            static_cast<std::size_t>(static_cast<std::uint32_t>(thread) & thread_index_mask);
        if (index >= max_threads || (index != 0 && !kernel.open[index]))
        {
            return 0;
        }
        SwitchTo(static_cast<int>(index));
        return 1;
    }

    std::int32_t Exec(void* exec, [[maybe_unused]] std::int32_t argc, [[maybe_unused]] char** argv)
    {
        constexpr std::uintptr_t header_to_exec = offsetof(psx::ExecHeader, pc0);
        const auto* header = reinterpret_cast<const psx::ExecHeader*>(
            reinterpret_cast<std::uintptr_t>(exec) - header_to_exec);
        if (kernel.program_runner == nullptr)
        {
            return 0;
        }
        return static_cast<std::int32_t>(kernel.program_runner(*header));
    }

    std::uint32_t GetSp(void)
    {
        return 0;
    }

    std::uint32_t SetSp([[maybe_unused]] std::uint32_t value)
    {
        return 0;
    }

    void FlushCache(void) {}
}
// NOLINTEND(readability-identifier-naming)
