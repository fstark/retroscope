#pragma once

#include <string>
#include <cstdint>
#include "data/block.h"

//  The interface to a data source
class datasource_t
{
public:
    virtual std::string description() const = 0;
    virtual ~datasource_t() = default;
    virtual block_t read_block(uint64_t offset, uint64_t size) = 0;
    virtual uint64_t size() const = 0;
};
