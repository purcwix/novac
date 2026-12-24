#pragma once
#include <cstdint>
#include <string>

namespace novac
{
    // A whole random, valid, terminating Nova program with `statements` statements (nested ones count).
    // Same (statements, seed) always gives the same program.
    std::string generateRandomProgram(int statements, uint64_t seed);
}
