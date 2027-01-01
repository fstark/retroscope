#pragma once

#include <map>
#include <memory>
#include <string>
#include "data/datasource.h"

/**
 * Archives that StuffIt cut in parts, to fit on floppies.
 * Each part starts with the same header, where only the number of the part and a checksum change.
 */
class split_archives_t
{
    struct archive_t
    {
        std::map<int, std::shared_ptr<datasource_t>> parts; // by number
        bool complete = false;
    };
    std::map<std::string, archive_t> archives_; // by header

public:
    /**
     * Keep this part, until all the others are there. A second copy of a part is ignored.
     * @return The archive, if this was the last missing part. If not, nullptr
     */
    std::shared_ptr<datasource_t> add(const std::shared_ptr<datasource_t> &part);

    /** Report the archives that still miss a part, with not_read() */
    void report_missing() const;
};

/** Is it a part of such an archive? */
bool is_archive_part(datasource_t &source);

/** The name of the archive that this is a part of */
std::string split_archive_name(datasource_t &part);
