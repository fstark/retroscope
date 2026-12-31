#include "file/disk.h"

#include "data/datasource.h"

Disk::Disk(const std::string &name, const std::string &path, std::shared_ptr<datasource_t> source)
    : name_(name), path_(path), source_(std::move(source))
{
}