#include "data/range_datasource.h"
#include <format>
#include <stdexcept>

range_datasource_t::range_datasource_t(std::shared_ptr<datasource_t> source, uint64_t offset, uint64_t size)
    : source_(std::move(source)), offset_(offset), size_(size)
{
    if (offset + size > source_->size())
    {
        throw std::out_of_range("Range exceeds source size");
    }
}

std::string range_datasource_t::description() const
{
    return source_->description() + std::format(" [offset={}, size={}]", offset_, size_);
}

uint64_t range_datasource_t::size() const
{
    return size_;
}

block_t range_datasource_t::read_block(uint64_t offset, uint64_t size)
{
    if (offset + size > size_)
    {
        throw std::out_of_range("Read beyond end of range");
    }
    return source_->read_block(offset + offset_, size);
}
