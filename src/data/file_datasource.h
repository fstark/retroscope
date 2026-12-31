#pragma once

#include <fstream>
#include <filesystem>
#include "data/datasource.h"

class file_datasource_t : public datasource_t
{
    std::ifstream file_;
    uint64_t size_;
    std::string description_;

public:
    file_datasource_t(const std::filesystem::path &file_path, const std::string &description);

    std::string description() const override;
    uint64_t size() const override;
    block_t read_block(uint64_t offset, uint64_t size) override;
};
