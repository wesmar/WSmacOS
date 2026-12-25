// WSmacOS © 2026 Marek Wesołowski - wesmar
// Types and clicks by a script: macOS Recovery has no agent of ours, its Terminal is reached with
// keys only. Steps are separated by ';', each "<second>:<text>" from the script's start, where '|'
// is Return and '^x' is Command + Shift + X, or "<second>@<x>,<y>", a click at that place of the
// picture, in thousandths of its width and height.
#pragma once
#include "input/InputDevice.h"
#include "support/PipeServer.h"
#include <optional>
#include <string>
#include <thread>
#include <vector>

namespace WM::Input {

struct TypedStep {
    std::uint32_t second;
    std::wstring text;
    std::optional<std::pair<std::uint32_t, std::uint32_t>> click;
};

// Nullopt when the script is not in that form or has a character the US layout lacks.
std::optional<std::vector<TypedStep>> ParseScript(const std::wstring& script);

class Typist {
public:
    explicit Typist(InputDevice& device) noexcept : m_device(device) {}
    ~Typist() { m_server.End(); }  // the thread's destructor joins
    Typist(const Typist&) = delete;
    Typist& operator=(const Typist&) = delete;

    Result<> Open();
    // Types these steps, then the script of each "WSmacOS.exe type", one after the other.
    void Start(std::vector<TypedStep> first);

private:
    void Work(const std::vector<TypedStep>& first);
    bool Type(const std::vector<TypedStep>& steps);

    InputDevice& m_device;
    PipeServer m_server;
    std::jthread m_thread;
};

// Has the running machine of this Windows session type a script; returns when that is done.
Result<> TypeOnMachine(const std::wstring& script);

}  // namespace WM::Input
