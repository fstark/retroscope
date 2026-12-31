#pragma once

#include <memory>
#include <string>

class datasource_t;

/**
 * Represents a disk or disk image containing a Mac filesystem.
 * Stores metadata about the disk including its name and file path.
 * Used to track the source of files and folders within the filesystem.
 */
class Disk
{
private:
	std::string name_;
	std::string path_;
	std::shared_ptr<datasource_t> source_;

public:
	/**
	 * Construct a Disk object.
	 * @param name The disk name or volume label
	 * @param path The filesystem path to the disk image or device
	 */
	Disk(const std::string &name, const std::string &path, std::shared_ptr<datasource_t> source = nullptr);

	/** The bytes of the disk, from its first block. nullptr for an archive or an index. */
	const std::shared_ptr<datasource_t> &source() const { return source_; }

	/**
	 * Get the disk name.
	 * @return The disk name or volume label
	 */
	const std::string &name() const { return name_; }

	/**
	 * Get the disk path.
	 * @return The filesystem path to the disk image or device
	 */
	const std::string &path() const { return path_; }
};