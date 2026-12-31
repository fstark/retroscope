#pragma once

#include <cstdint>
#include <map>
#include <memory>
#include <string>

class File;

/**
 * What the content of a file tells about it.
 */
struct file_info_t
{
    std::string version;      ///< Short version, from the 'vers' resources
    std::string version_long; ///< The longer text beside it, often with a copyright
    std::string signature;    ///< The text of the application's signature resource
    uint32_t minimum_kb = 0;  ///< Memory that it needs, from 'SIZE'. 0 if it doesn't say
    uint32_t preferred_kb = 0;
    std::map<std::string, int> resources; ///< Number of resources of each type
    std::string data_start;               ///< First 16 bytes of the data fork, in hexadecimal: they tell the format
    std::string data_md5;                 ///< Empty if the fork is empty
    std::string rsrc_md5;
    std::string error; ///< Why the file couldn't be read completely

    bool has_68k_code() const { return resources.contains("CODE"); }
    bool has_powerpc_code() const { return resources.contains("cfrg"); }

    /** The best answer to "which version is it?": the version, or else the signature. */
    const std::string &best_version() const { return version.empty() ? signature : version; }
};

file_info_t read_file_info(const File &file);

/** A Macintosh date as YYYY-MM-DD, or empty. */
std::string string_from_mac_date(uint32_t date);

/** The opposite. 0 if it is empty. */
uint32_t mac_date_from_string(const std::string &date);

/**
 * One line of JSON with all that we know about a file.
 * @param for_index True to add what an index needs to compare the contents
 */
std::string json_from_file(const File &file, bool for_index = false);

/** A text between quotes, for JSON. */
std::string json_quoted(const std::string &text);
