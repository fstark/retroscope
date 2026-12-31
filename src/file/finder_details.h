#pragma once

#include <array>
#include <cstdint>

/**
 * What the Finder keeps about a file or a folder, as it is on an HFS disk: FInfo then FXInfo for a file,
 * DInfo then DXInfo for a folder.
 */
struct finder_details_t
{
    std::array<uint8_t, 32> info{};
    bool is_locked = false;
};
