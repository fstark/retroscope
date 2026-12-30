#include "data/fork_datasource.h"
#include "file/file.h"
#include <stdexcept>

uint64_t fork_datasource_t::size() const
{
    return file_->data_size();
}

block_t fork_datasource_t::read_block(uint64_t offset, uint64_t size)
{
    if (offset + size > file_->data_size())
        throw std::out_of_range("Read beyond end of file");
    if (size == 0)
        return block_t({});

    auto data = file_->read_data(static_cast<uint32_t>(offset), static_cast<uint32_t>(size));
    if (data.size() != size)
        throw std::runtime_error("Error reading from file");
    return block_t(data);
}
