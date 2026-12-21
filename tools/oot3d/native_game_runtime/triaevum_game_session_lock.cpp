#include "triaevum_game_session_lock.h"

#include <string>
#include <system_error>
#include <vector>

#if defined(_WIN32)
#ifndef NOMINMAX
#define NOMINMAX
#endif
#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#include <windows.h>
#else
#include <cerrno>
#include <cstring>
#include <fcntl.h>
#include <sys/file.h>
#include <unistd.h>
#endif

namespace Oot3dNativeGame {
namespace {

std::string Utf8(const std::filesystem::path &path) {
    const auto text = path.u8string();
    return {text.begin(), text.end()};
}

} // namespace

std::filesystem::path GameSessionLockPath(const std::filesystem::path &executableDirectory,
                                          const std::filesystem::path &profilePath) {
    if (profilePath.empty()) return {};
#if defined(_WIN32)
    const auto state = executableDirectory / "data";
#else
    (void)executableDirectory;
    const auto state = std::filesystem::absolute(profilePath).lexically_normal().parent_path();
#endif
    const auto activation = state / ".forge-activation";
    std::error_code error;
    if (std::filesystem::is_directory(activation, error)) return activation / "game-session.lock";
#if defined(_WIN32)
    // Cartridge installs have a receipt instead of a Forge activation.
    // The lock belongs to this install, never to a shared system folder.
    if (std::filesystem::is_regular_file(executableDirectory / "OcarinaQuest.install.json", error) &&
        std::filesystem::is_directory(state, error))
        return state / "game-session.lock";
#endif
    return {};
}

std::filesystem::path PendingUpdateJournal(const std::filesystem::path &executableDirectory,
                                           const std::filesystem::path &profilePath) {
    std::vector<std::filesystem::path> roots{executableDirectory, executableDirectory.parent_path()};
    if (!profilePath.empty()) {
        const auto folder = std::filesystem::absolute(profilePath).lexically_normal().parent_path();
#if defined(_WIN32)
        roots.push_back(folder.parent_path());
#else
        roots.push_back(folder);
#endif
    }
    for (const auto &root : roots) {
        if (root.empty()) continue;
        const auto journal = root / ".forge-update" / "journal.json";
        std::error_code error;
        if (std::filesystem::is_regular_file(journal, error)) return journal;
    }
    return {};
}

GameSessionLock::~GameSessionLock() {
    Release();
}

bool GameSessionLock::Held() const noexcept {
#if defined(_WIN32)
    return mHandle != nullptr;
#else
    return mDescriptor >= 0;
#endif
}

#if defined(_WIN32)

GameSessionLock::Result GameSessionLock::Acquire(const std::filesystem::path &path, std::string *error) {
    Release();
    // Shared access: Forge opens the same file to test and take the lock.
    HANDLE file = CreateFileW(path.c_str(), GENERIC_READ | GENERIC_WRITE,
                              FILE_SHARE_READ | FILE_SHARE_WRITE | FILE_SHARE_DELETE, nullptr, OPEN_ALWAYS,
                              FILE_ATTRIBUTE_NORMAL, nullptr);
    if (file == INVALID_HANDLE_VALUE) {
        if (error) *error = "cannot open " + Utf8(path) + ": " + std::system_category().message(GetLastError());
        return Result::Unavailable;
    }
    // The whole file, as Rust's File::try_lock locks it.
    OVERLAPPED overlapped{};
    if (!LockFileEx(file, LOCKFILE_EXCLUSIVE_LOCK | LOCKFILE_FAIL_IMMEDIATELY, 0, MAXDWORD, MAXDWORD,
                    &overlapped)) {
        const DWORD code = GetLastError();
        CloseHandle(file);
        if (code == ERROR_LOCK_VIOLATION || code == ERROR_IO_PENDING) return Result::Busy;
        if (error) *error = "cannot lock " + Utf8(path) + ": " + std::system_category().message(code);
        return Result::Unavailable;
    }
    mHandle = file;
    return Result::Held;
}

void GameSessionLock::Release() noexcept {
    if (mHandle == nullptr) return;
    // Closing the handle releases the lock.
    CloseHandle(static_cast<HANDLE>(mHandle));
    mHandle = nullptr;
}

#else

GameSessionLock::Result GameSessionLock::Acquire(const std::filesystem::path &path, std::string *error) {
    Release();
    const int descriptor = open(path.c_str(), O_RDWR | O_CREAT | O_CLOEXEC, 0600);
    if (descriptor < 0) {
        if (error) *error = "cannot open " + Utf8(path) + ": " + std::strerror(errno);
        return Result::Unavailable;
    }
    if (flock(descriptor, LOCK_EX | LOCK_NB) != 0) {
        const int code = errno;
        close(descriptor);
        if (code == EWOULDBLOCK) return Result::Busy;
        if (error) *error = "cannot lock " + Utf8(path) + ": " + std::strerror(code);
        return Result::Unavailable;
    }
    mDescriptor = descriptor;
    return Result::Held;
}

void GameSessionLock::Release() noexcept {
    if (mDescriptor < 0) return;
    close(mDescriptor);
    mDescriptor = -1;
}

#endif

bool RelaunchGameAfterExit(std::string *error) {
#if defined(_WIN32)
    std::wstring command = GetCommandLineW();
    if (command.empty()) {
        if (error != nullptr) *error = "no command line";
        return false;
    }
    // The new process finds this one's id in its environment and waits for it to end
    const std::wstring id = std::to_wstring(GetCurrentProcessId());
    SetEnvironmentVariableW(L"TRIAEVUM_RELAUNCH_AFTER_PID", id.c_str());
    STARTUPINFOW startup{};
    startup.cb = sizeof startup;
    PROCESS_INFORMATION process{};
    // None of this process's handles handed on: with its log file's the new game could not start its own log
    const BOOL started = CreateProcessW(nullptr, command.data(), nullptr, nullptr, FALSE, 0, nullptr, nullptr, &startup, &process);
    const DWORD failure = started ? 0 : GetLastError();
    SetEnvironmentVariableW(L"TRIAEVUM_RELAUNCH_AFTER_PID", nullptr);
    if (!started) {
        if (error != nullptr) *error = std::system_category().message(static_cast<int>(failure));
        return false;
    }
    CloseHandle(process.hThread);
    CloseHandle(process.hProcess);
    return true;
#else
    if (error != nullptr) *error = "restarting is not available on this system";
    return false;
#endif
}

void WaitForRelaunchingGame() noexcept {
#if defined(_WIN32)
    wchar_t text[32] = {};
    const DWORD length = GetEnvironmentVariableW(L"TRIAEVUM_RELAUNCH_AFTER_PID", text, 32);
    if (length == 0 || length >= 32) return;
    SetEnvironmentVariableW(L"TRIAEVUM_RELAUNCH_AFTER_PID", nullptr);   // Not handed on to anything this game starts
    const DWORD id = wcstoul(text, nullptr, 10);
    if (id == 0) return;
    if (HANDLE before = OpenProcess(SYNCHRONIZE, FALSE, id); before != nullptr) {
        WaitForSingleObject(before, 30000);
        CloseHandle(before);
    }
#endif
}

} // namespace Oot3dNativeGame
