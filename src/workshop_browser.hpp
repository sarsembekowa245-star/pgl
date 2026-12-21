#pragma once

#include <cstdint>
#include <filesystem>
#include <string>
#include <cstdlib>
#ifdef _WIN32
#include <windows.h>
#else
#include <spawn.h>
#include <fcntl.h>
#include <csignal>
#include <sys/wait.h>
#include <unistd.h>
#include <cerrno>
#endif

// The web process gets the native parent window ID and a private channel.
// Only numeric Workshop IDs are accepted from the browser.
class WorkshopBrowser {
    std::string lastGeometry, pending;
#ifdef _WIN32
    HANDLE process = nullptr, input = nullptr, output = nullptr;
    void closeChannel() {
        for (auto handle : {input, output, process}) if (handle) CloseHandle(handle);
        input = output = process = nullptr;
    }
#else
    pid_t pid = -1;
    int input = -1, output = -1;
    void closeChannel() {
        if (input >= 0) close(input);
        if (output >= 0) close(output);
        input = output = -1;
    }
#endif
public:
    bool failed = false;
    bool visible = false;
    ~WorkshopBrowser() { closeChannel(); }
    bool running() const {
#ifdef _WIN32
        return process != nullptr;
#else
        return input != -1;
#endif
    }

    bool start(std::uintptr_t parent) {
        namespace fs = std::filesystem;
        if (running()) return true;
        lastGeometry.clear();
        pending.clear();
        failed = true;
#ifdef _WIN32
        wchar_t module[32768];
        if (!GetModuleFileNameW(nullptr, module, 32768)) return false;
        auto exe = fs::path(module).parent_path() / "pgl_web.exe";
        auto command = L"\"" + exe.wstring() + L"\" " + std::to_wstring(parent);
        SECURITY_ATTRIBUTES attr{sizeof(SECURITY_ATTRIBUTES), nullptr, TRUE};
        HANDLE childIn{}, childOut{};
        if (!CreatePipe(&childIn, &input, &attr, 0)) return false;
        if (!CreatePipe(&output, &childOut, &attr, 0)) {
            CloseHandle(childIn);
            closeChannel();
            return false;
        }
        SetHandleInformation(input, HANDLE_FLAG_INHERIT, 0);
        SetHandleInformation(output, HANDLE_FLAG_INHERIT, 0);
        STARTUPINFOW si{};
        si.cb = sizeof(si);
        si.dwFlags = STARTF_USESTDHANDLES;
        si.hStdInput = childIn;
        si.hStdOutput = childOut;
        si.hStdError = GetStdHandle(STD_ERROR_HANDLE);
        PROCESS_INFORMATION pi{};
        bool ok = CreateProcessW(exe.c_str(), command.data(), nullptr, nullptr, TRUE,
                                 CREATE_NO_WINDOW, nullptr, nullptr, &si, &pi);
        CloseHandle(childIn);
        CloseHandle(childOut);
        if (!ok) { closeChannel(); return false; }
        CloseHandle(pi.hThread);
        process = pi.hProcess;
#else
        std::error_code ec;
        auto dir = fs::read_symlink("/proc/self/exe", ec).parent_path();
        if (const char* path = std::getenv("PGL_FONT_DIR")) dir = fs::path(path).parent_path();
        auto exe = (dir / "pgl_web").string();
        if (!dir.is_absolute() || access(exe.c_str(), X_OK)) return false;
        int toChild[2], fromChild[2];
        if (pipe2(toChild, O_CLOEXEC)) return false;
        if (pipe2(fromChild, O_CLOEXEC)) { close(toChild[0]); close(toChild[1]); return false; }
        input = toChild[1];
        output = fromChild[0];
        std::signal(SIGPIPE, SIG_IGN);
        fcntl(input, F_SETFL, O_NONBLOCK);
        fcntl(output, F_SETFL, O_NONBLOCK);
        std::string id = std::to_string(parent);
        char* argv[] = {exe.data(), id.data(), nullptr};
        posix_spawn_file_actions_t actions;
        int err = posix_spawn_file_actions_init(&actions);
        if (!err) {
            err = posix_spawn_file_actions_adddup2(&actions, toChild[0], STDIN_FILENO);
            if (!err) err = posix_spawn_file_actions_adddup2(&actions, fromChild[1], STDOUT_FILENO);
            if (!err) err = posix_spawn(&pid, exe.c_str(), &actions, nullptr, argv, environ);
            posix_spawn_file_actions_destroy(&actions);
        }
        close(toChild[0]);
        close(fromChild[1]);
        if (err) { closeChannel(); return false; }
#endif
        failed = false;
        return true;
    }

    void position(int x, int y, int w, int h) {
        if (!running()) return;
        auto msg = std::to_string(x) + " " + std::to_string(y) + " " +
                   std::to_string(w) + " " + std::to_string(h) + "\n";
        if (lastGeometry == msg) return;
#ifdef _WIN32
        DWORD n;
        if (!WriteFile(input, msg.data(), DWORD(msg.size()), &n, nullptr)) return;
#else
        if (write(input, msg.data(), msg.size()) != static_cast<ssize_t>(msg.size())) return;
#endif
        lastGeometry = msg;
    }

    std::string poll() {
        if (!running()) return {};
        char data[512];
#ifdef _WIN32
        DWORD avail = 0, count = 0;
        if (WaitForSingleObject(process, 0) != WAIT_TIMEOUT ||
            !PeekNamedPipe(output, nullptr, 0, nullptr, &avail, nullptr)) {
            closeChannel(); failed = true; return {};
        }
        if (avail && !ReadFile(output, data, sizeof(data), &count, nullptr)) return {};
#else
        if (waitpid(pid, nullptr, WNOHANG) == pid) {
            closeChannel(); failed = true; return {};
        }
        auto count = read(output, data, sizeof(data));
#endif
        if (count > 0) pending.append(data, count);
        auto end = pending.find('\n');
        if (end == pending.npos) {
            if (pending.size() > 1024) pending.clear();
            return {};
        }
        auto line = pending.substr(0, end);
        pending.erase(0, end + 1);
        if (line.compare(0, 8, "INSTALL ") != 0) return {};
        auto id = line.substr(8);
        if (id.empty() || id.size() > 20 || id.find_first_not_of("0123456789") != id.npos) return {};
        return id;
    }
};
