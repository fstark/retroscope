#pragma once

#include <stdexcept>
#include <string>
#include <vector>
#include "data/datasource.h"

/** A data source whose bytes are in memory, such as a disk image that had to be decompressed. */
class memory_datasource_t : public datasource_t
{
    std::vector<uint8_t> bytes_;
    std::string description_;

public:
    memory_datasource_t(std::vector<uint8_t> bytes, const std::string &description)
        : bytes_(std::move(bytes)), description_(description) {}

    std::string description() const override { return description_; }
    uint64_t size() const override { return bytes_.size(); }
    block_t read_block(uint64_t offset, uint64_t size) override
    {
        if (offset + size > bytes_.size())
            throw std::out_of_range("Read beyond end of data");
        return block_t({bytes_.begin() + offset, bytes_.begin() + offset + size});
    }
};
