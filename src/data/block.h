#pragma once

#include <vector>
#include <cstdint>

// A block of continuous data
class block_t
{
    std::vector<uint8_t> data_;

public:
    block_t(const std::vector<uint8_t> &data) : data_(data) {}

    void *data() { return data_.data(); }
    size_t size() const { return data_.size(); }
    void dump() const;
};
