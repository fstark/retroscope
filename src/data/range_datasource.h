#pragma once

#include <memory>
#include "data/datasource.h"

class range_datasource_t : public datasource_t
{
    std::shared_ptr<datasource_t> source_;
    uint64_t offset_;
    uint64_t size_;

public:
    range_datasource_t(std::shared_ptr<datasource_t> source, uint64_t offset, uint64_t size);

    std::string description() const override;
    uint64_t size() const override;
    block_t read_block(uint64_t offset, uint64_t size) override;
};
