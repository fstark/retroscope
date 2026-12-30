#pragma once

#include <memory>
#include <string>
#include "data/datasource.h"

class File;

/**
 * The data fork of a file, as a data source: this is how a disk image inside a disk is read.
 */
class fork_datasource_t : public datasource_t
{
    std::shared_ptr<File> file_;
    std::string description_;

public:
    fork_datasource_t(std::shared_ptr<File> file, const std::string &description)
        : file_(std::move(file)), description_(description) {}

    std::string description() const override { return description_; }
    uint64_t size() const override;
    block_t read_block(uint64_t offset, uint64_t size) override;
};
