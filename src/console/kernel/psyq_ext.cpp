#include "console/kernel/psyq_ext.h"

#include "base/log.h"
#include "console/backend.h"
#include "console/bus/console.h"
#include "console/kernel/vsync.h"
#include "console/psyq/_backend.h"
#include "console/psyq/libetc.h"
#include "console/psyq/libgte.h"

#include <array>
#include <cstdarg>
#include <cstddef>
#include <cstdint>
#include <cstdio>
#include <format>
#include <span>

// NOLINTBEGIN(bugprone-reserved-identifier,readability-identifier-naming)
extern "C"
{
    void _SsSndPause(short access, short seq);
    void _SsSndReplay(short access, short seq);
    void SsUtSetReverbDepth(short left, short right);
    void SeAutoVol(short voice, short start, short end, short time);
    void SetAutoVol(short voice);
    extern void (*_autovol)(short voice);
    extern char _svm_auto_kof_mode;
    void PsxBackend_GteLdv0(void* v);
    void PsxBackend_GteRtv0(void);
    void PsxBackend_GteStsv(void* out);
    void PsxBackend_GteStlvnl(void* out);
}

// NOLINTEND(bugprone-reserved-identifier,readability-identifier-naming)

namespace
{
constexpr short voice_count = 24;
constexpr int matrix_dim = 3;
}

namespace psx
{
bool IsPalVideoMode()
{
    return GetVideoMode() != 0;
}

void SetPalVideoMode(bool pal)
{
    (void)SetVideoMode(pal ? MODE_PAL : MODE_NTSC);
}

void SetPadBuffer(int port, std::span<const char> buffer)
{
    static_assert(pad_buffer_size == static_cast<std::size_t>(PSYZ_PAD_BUF_LEN));
    PsxBackend_PadsSet(port, buffer.data(), static_cast<int>(buffer.size()));
}

}

// NOLINTBEGIN(bugprone-reserved-identifier,readability-identifier-naming)
extern "C"
{
#if !defined(__MINGW32__)
    void __main(void) {}
#endif

    void StCdInterrupt(void) {}

    int PsxBackend_QuitRequested(void)
    {
        return 0;
    }

#if defined(__GNUC__) || defined(__clang__)
    __attribute__((format(printf, 5, 6)))
#endif
    // NOLINTNEXTLINE(cert-dcl50-cpp)
    void PsxBackend_Log(unsigned int level, const char* file, unsigned int line, const char* func,
                        const char* fmt, ...)
    {
        if (level == 0U)
        {
            return;
        }
        constexpr std::array<core::LogLevel, 3> levels = {
            core::LogLevel::Info,
            core::LogLevel::Warn,
            core::LogLevel::Error,
        };
        const core::LogLevel mapped =
            (level - 1U) < levels.size() ? levels[level - 1U] : core::LogLevel::Error;
        constexpr std::size_t log_buf_size = 1024U;
        std::array<char, log_buf_size> buf{};
        va_list args;
        va_start(args, fmt);
        const int n = std::vsnprintf(buf.data(), buf.size(), fmt, args);
        va_end(args);
        if (n < 0)
        {
            buf[0] = '\0';
        }
        const char* safe_file = file != nullptr ? file : "";
        const char* safe_func = func != nullptr ? func : "";
        core::Log::Write(mapped, "psyz",
                         std::format("[{}:{}][{}] {}", safe_file, line, safe_func, buf.data()));
    }

    MATRIX* MulMatrix2(MATRIX* m0, MATRIX* m1)
    {
        SetRotMatrix(m0);
        for (int j = 0; j < matrix_dim; ++j)
        {
            SVECTOR column = {m1->m[0][j], m1->m[1][j], m1->m[2][j], 0};
            PsxBackend_GteLdv0(&column);
            PsxBackend_GteRtv0();
            PsxBackend_GteStsv(&column);
            m1->m[0][j] = column.vx;
            m1->m[1][j] = column.vy;
            m1->m[2][j] = column.vz;
        }
        return m1;
    }

    VECTOR* ApplyMatrix(MATRIX* m, SVECTOR* v0, VECTOR* v1)
    {
        SetRotMatrix(m);
        PsxBackend_GteLdv0(v0);
        PsxBackend_GteRtv0();
        PsxBackend_GteStlvnl(v1);
        return v1;
    }

    VECTOR* ApplyRotMatrix(SVECTOR* v0, VECTOR* v1)
    {
        PsxBackend_GteLdv0(v0);
        PsxBackend_GteRtv0();
        PsxBackend_GteStlvnl(v1);
        return v1;
    }

    SVECTOR* ApplyMatrixSV(MATRIX* m, SVECTOR* v0, SVECTOR* v1)
    {
        SetRotMatrix(m);
        PsxBackend_GteLdv0(v0);
        PsxBackend_GteRtv0();
        PsxBackend_GteStsv(v1);
        return v1;
    }

    void SsSepPause(short access, short seq)
    {
        _SsSndPause(access, seq);
    }

    void SsSepReplay(short access, short seq)
    {
        _SsSndReplay(access, seq);
    }

    void SsSetRVol(short left, short right)
    {
        SsUtSetReverbDepth(left, right);
    }

    short SsUtAutoVol(short voice, short start_vol, short end_vol, short delta_time)
    {
        _autovol = SetAutoVol;
        if (voice < 0 || voice >= voice_count)
        {
            return -1;
        }
        SeAutoVol(voice, start_vol, end_vol, delta_time);
        return 0;
    }

    void PsxBackend_Srand(unsigned int seed)
    {
        psx::ActiveConsole()->events.SetRandSeed(seed);
    }

    int PsxBackend_Rand(void)
    {
        return psx::ActiveConsole()->events.NextRand();
    }

    void SsSetAutoKeyOffMode(short mode)
    {
        _svm_auto_kof_mode = static_cast<char>(mode);
    }

    int32_t Psyq_csqrt(int32_t a)
    {
        return static_cast<int32_t>(SquareRoot12(a));
    }

    int32_t Psyq_VectorNormal(VECTOR* v0, VECTOR* v1)
    {
        SVECTOR out{};
        const auto sq = VectorNormalS(v0, &out);
        v1->vx = out.vx;
        v1->vy = out.vy;
        v1->vz = out.vz;
        return static_cast<int32_t>(sq);
    }
}
// NOLINTEND(bugprone-reserved-identifier,readability-identifier-naming)
