#include "base/os.h"

#include "platform/window/shared_library.h"
#include "runtime/game_module.h"
#include "runtime/game_module_loader.h"

#include <cstdio>
#include <filesystem>
#include <fstream>
#include <ios>
#include <string>
#include <system_error>

namespace
{

bool ExpectFailure(const std::filesystem::path& path, const machine::GameModuleHost& host,
                   const machine::SharedLibraryOps& ops, const char* expected_substr,
                   const char* label)
{
    std::string error;
    if (machine::LoadedGameModule::Load(path, host, ops, error).has_value())
    {
        std::fprintf(stderr, "FAIL [%s]: expected load failure\n", label);
        return false;
    }
    if (error.find(expected_substr) == std::string::npos)
    {
        std::fprintf(stderr, "FAIL [%s]: expected \"%s\" in \"%s\"\n", label, expected_substr,
                     error.c_str());
        return false;
    }
    return true;
}

}

int main(int argc, char** argv)
{
    if (argc < 4)
    {
        std::fprintf(stderr, "usage: %s <valid> <bad-abi> <no-entry>\n", argv[0]);
        return 2;
    }

    const std::string default_name = machine::DefaultGameModuleFilename();
    if (default_name != "game.so" && default_name != "game.dylib" && default_name != "game.dll")
    {
        std::fprintf(stderr, "FAIL [default-name]: unexpected filename \"%s\"\n",
                     default_name.c_str());
        return 1;
    }
    if (default_name != core::SharedLibraryFilename("game"))
    {
        std::fprintf(stderr, "FAIL [default-name]: mismatch with SharedLibraryFilename\n");
        return 1;
    }

    {
        std::string invalid_err;
        if (host::FindSharedLibraryFunction(nullptr, "sym", invalid_err) != nullptr ||
            invalid_err.empty())
        {
            std::fprintf(stderr, "FAIL [null-handle]: expected error for null shared library\n");
            return 1;
        }
    }

    const std::filesystem::path valid_path = argv[1];
    const std::filesystem::path bad_abi_path = argv[2];
    const std::filesystem::path no_entry_path = argv[3];
    const machine::SharedLibraryOps ops{
        .open = &host::OpenSharedLibrary,
        .find_function = &host::FindSharedLibraryFunction,
        .close = &host::CloseSharedLibrary,
    };

    const machine::GameModuleHost good_host{.host_version = "0.1.1-test"};
    machine::GameModuleHost wrong_abi_host = good_host;
    wrong_abi_host.abi_version = machine::kGameModuleAbiVersion + 1U;
    machine::GameModuleHost wrong_id_host = good_host;
    wrong_id_host.module_id = "bof3-enhanced";

    const std::filesystem::path corrupt_path =
        valid_path.parent_path() / "classic_corrupt_module_fixture.tmp";
    {
        std::ofstream out(corrupt_path, std::ios::binary | std::ios::trunc);
        out << "not a shared library";
    }

    bool ok =
        ExpectFailure(valid_path.parent_path() / "does_not_exist_game.bin", good_host, ops,
                      "failed to load game module", "missing") &&
        ExpectFailure(corrupt_path, good_host, ops, "failed to load game module", "corrupt") &&
        ExpectFailure(no_entry_path, good_host, ops, "missing entry symbol", "no-entry") &&
        ExpectFailure(bad_abi_path, good_host, ops, "ABI version mismatch", "bad-abi") &&
        ExpectFailure(valid_path, wrong_abi_host, ops, "rejected host ABI", "wrong-abi") &&
        ExpectFailure(valid_path, wrong_id_host, ops, "rejected host ABI", "wrong-id");

    std::error_code ec;
    std::filesystem::remove(corrupt_path, ec);

    if (ok)
    {
        std::string error;
        auto loaded = machine::LoadedGameModule::Load(valid_path, good_host, ops, error);
        if (!loaded.has_value())
        {
            std::fprintf(stderr, "FAIL [valid]: %s\n", error.c_str());
            ok = false;
        }
        else if (loaded->GameDescriptor().serial != "SLUS-00422" || loaded->IsLoadingTitle())
        {
            std::fprintf(stderr, "FAIL [valid]: unexpected descriptor payload\n");
            ok = false;
        }
    }

    if (!ok)
    {
        return 1;
    }
    std::printf("classic_game_module_test: PASS\n");
    return 0;
}
