#pragma once

#include <string>
#include <vector>
#include <cstdint>
#include <memory>
#include "file/finder_details.h"

// Forward declarations
class Disk;
class Folder;
class fork_t;
struct file_info_t;

/**
 * Represents a file in a Mac filesystem (MFS/HFS).
 * Files have both data and resource forks, along with metadata like type and creator codes.
 * Provides methods to read fork contents and access file metadata.
 */
class File
{
private:
	std::shared_ptr<Disk> disk_;
	std::string name_;
	std::string sane_name_;
	std::string type_;
	std::string creator_;
	uint32_t data_size_;
	uint32_t rsrc_size_;
	Folder *parent_;
	std::shared_ptr<Folder> retained_folder_;
	std::unique_ptr<fork_t> data_fork_;
	std::unique_ptr<fork_t> rsrc_fork_;
	uint32_t created_ = 0;
	uint32_t modified_ = 0;
	finder_details_t finder_details_;
	std::shared_ptr<const file_info_t> known_info_;
	std::string known_content_;

public:
	/**
	 * Construct a File object.
	 * @param disk Shared pointer to the disk containing this file
	 * @param name The file name
	 * @param type Four-character type code
	 * @param creator Four-character creator code
	 * @param data_fork Fork for data content (takes ownership)
	 * @param rsrc_fork Fork for resource content (takes ownership)
	 */
	File(const std::shared_ptr<Disk> &disk,
		 const std::string &name, const std::string &type,
		 const std::string &creator,
		 std::unique_ptr<fork_t> data_fork,
		 std::unique_ptr<fork_t> rsrc_fork);

	~File();

	/**
	 * Get the disk containing this file.
	 * @return Shared pointer to the disk
	 */
	const std::shared_ptr<Disk> &disk() const { return disk_; }

	/**
	 * Get the sanitized file name.
	 * @return The file name suitable for display
	 */
	const std::string &name() const { return sane_name_; }

	/** The name as it is on the disk, in UTF-8. */
	const std::string &raw_name() const { return name_; }

	/**
	 * Get the file type code.
	 * @return Four-character type code
	 */
	const std::string &type() const { return type_; }

	/**
	 * Get the file creator code.
	 * @return Four-character creator code
	 */
	const std::string &creator() const { return creator_; }

	/**
	 * Dates, in seconds since 1 January 1904, in the local time of the Mac. 0 if unknown.
	 */
	uint32_t created() const { return created_; }
	uint32_t modified() const { return modified_; }
	void set_dates(uint32_t created, uint32_t modified)
	{
		created_ = created;
		modified_ = modified;
	}

	const finder_details_t &finder_details() const { return finder_details_; }
	void set_finder_details(const finder_details_t &details) { finder_details_ = details; }

	/**
	 * What an index says about this file, as its content can't be read. nullptr for a file on a disk.
	 */
	const std::shared_ptr<const file_info_t> &known_info() const { return known_info_; }
	void set_known(std::shared_ptr<const file_info_t> info, const std::string &resources_md5)
	{
		known_info_ = std::move(info);
		known_content_ = resources_md5;
	}

	/**
	 * MD5 of the resources, whatever their order in the fork. "0" if there are none.
	 */
	std::string resources_md5() const;

	/**
	 * Get the size of the data fork.
	 * @return Size in bytes
	 */
	uint32_t data_size() const { return data_size_; }

	/**
	 * Get the size of the resource fork.
	 * @return Size in bytes
	 */
	uint32_t rsrc_size() const { return rsrc_size_; }

	/**
	 * Get the parent folder containing this file.
	 * @return Pointer to parent folder, or nullptr if at root
	 */
	Folder *parent() const { return parent_; }

	/**
	 * Set the parent folder for this file.
	 * @param parent Pointer to the parent folder
	 */
	void set_parent(Folder *parent) { parent_ = parent; }

	/**
	 * Get the full path from root to this file.
	 * @return Vector of folders from root to parent
	 */
	std::vector<std::shared_ptr<Folder>> retained_path() const;

	/**
	 * Retain a reference to the parent folder hierarchy.
	 * Ensures parent folders stay alive while file exists.
	 */
	void retain_folder();

	/**
	 * Generate a unique key for this file based on metadata.
	 * @return String key combining name, type, creator, and sizes
	 */
	std::string key() const;

	/**
	 * Generate a content-based unique key including MD5 hashes.
	 * @return String key including content hashes of both forks
	 */
	std::string content_key() const;

private:
	// Calculate MD5 hash of resource fork, skipping filesystem metadata padding
	std::string calculate_rsrc_md5() const;

public:
	// Read methods using fork_t
	/**
	 * Read data from the data fork.
	 * @param offset Byte offset within the fork
	 * @param size Number of bytes to read (UINT32_MAX for all remaining)
	 * @return Vector containing the requested data
	 */
	std::vector<uint8_t> read_data(uint32_t offset = 0, uint32_t size = UINT32_MAX);

	/**
	 * Read data from the resource fork.
	 * @param offset Byte offset within the fork
	 * @param size Number of bytes to read (UINT32_MAX for all remaining)
	 * @return Vector containing the requested data
	 */
	std::vector<uint8_t> read_rsrc(uint32_t offset = 0, uint32_t size = UINT32_MAX);

	/**
	 * Read all data from the data fork.
	 * @return Vector containing all data fork content
	 */
	std::vector<uint8_t> read_data_all() const;

	/**
	 * Read all data from the resource fork.
	 * @return Vector containing all resource fork content
	 */
	std::vector<uint8_t> read_rsrc_all() const;
};
