#include "data/file_datasource.h"
#include <stdexcept>
#include <vector>

file_datasource_t::file_datasource_t(const std::filesystem::path &file_path, const std::string &description)
    : file_(file_path, std::ios::binary), description_(description)
{
    if (!file_.is_open())
    {
        throw std::runtime_error("Cannot open file: " + file_path.string());
    }

    size_ = std::filesystem::file_size(file_path);
}

std::string file_datasource_t::description() const
{
    return description_;
}

uint64_t file_datasource_t::size() const
{
    return size_;
}

block_t file_datasource_t::read_block(uint64_t offset, uint64_t size)
{
    if (offset + size > size_)
    {
        throw std::out_of_range("Read beyond end of file");
    }

    std::vector<uint8_t> data(size);
    file_.seekg(offset);
    file_.read(reinterpret_cast<char *>(data.data()), size);

    if (!file_.good())
    {
        throw std::runtime_error("Error reading from file");
    }

    return block_t(data);
}
