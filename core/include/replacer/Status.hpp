#pragma once
#include <string>

namespace replacer {

struct Status {
    bool ok = true;
    std::string message;
    explicit operator bool() const { return ok; }
};

}  // namespace replacer
