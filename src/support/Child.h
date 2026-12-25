// WSmacOS © 2026 Marek Wesołowski - wesmar
// This program once more, in a process of its own: a failure there does not take this one along.
#pragma once
#include "support/Common.h"
#include "support/Handle.h"
#include <string>
#include <vector>

namespace WM {

struct Child {
    KernelHandle process;
    KernelHandle output;  // the read end of its standard output, which ends with the process
    DWORD id = 0;
};

// `input` is what the process reads from its standard input: other programs cannot see it there.
Result<Child> StartSelf(const std::vector<std::wstring>& arguments, const std::string& input = {});

// All that it says, until it ends.
std::string ReadToEnd(const Child& child);

}  // namespace WM
