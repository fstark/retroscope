#pragma once

#include <string>
#include <vector>
#include <memory>
#include "file/finder_details.h"

// Forward declarations
class File;

/**
 * Represents a folder in a Mac filesystem (MFS/HFS).
 * Folders can contain both files and subfolders, forming a hierarchical directory structure.
 * Provides methods to manage contained items and navigate the folder hierarchy.
 */
class Folder : public std::enable_shared_from_this<Folder>
{
private:
	std::string name_;
	std::string sane_name_;
	std::vector<std::shared_ptr<File>> files_;
	std::vector<std::shared_ptr<Folder>> folders_;
	Folder *parent_;
	uint32_t created_ = 0;
	uint32_t modified_ = 0;
	finder_details_t finder_details_;
	std::shared_ptr<Folder> retained_folder_;

public:
	/**
	 * Construct a Folder with the given name.
	 * @param name The folder name (will be sanitized for display)
	 */
	Folder(const std::string &name);

	~Folder();

	/**
	 * Add a file to this folder.
	 * @param file Shared pointer to the file to add
	 */
	void add_file(std::shared_ptr<File> file);

	/**
	 * Add a subfolder to this folder.
	 * @param folder Shared pointer to the folder to add
	 */
	void add_folder(std::shared_ptr<Folder> folder);

	/**
	 * Get the sanitized folder name.
	 * @return The folder name suitable for display
	 */
	const std::string &name() const { return sane_name_; }

	/** The name as it is on the disk, in UTF-8. */
	const std::string &raw_name() const { return name_; }

	/** Dates as those of a file, and what the Finder keeps: its window, its place. */
	uint32_t created() const { return created_; }
	uint32_t modified() const { return modified_; }
	const finder_details_t &finder_details() const { return finder_details_; }
	void set_details(uint32_t created, uint32_t modified, const finder_details_t &details)
	{
		created_ = created;
		modified_ = modified;
		finder_details_ = details;
	}

	/**
	 * Get all files contained in this folder.
	 * @return Vector of shared pointers to files
	 */
	const std::vector<std::shared_ptr<File>> &files() const { return files_; }

	/**
	 * Get all subfolders contained in this folder.
	 * @return Vector of shared pointers to subfolders
	 */
	const std::vector<std::shared_ptr<Folder>> &folders() const { return folders_; }

	/**
	 * Get the parent folder containing this folder.
	 * @return Pointer to parent folder, or nullptr if at root
	 */
	Folder *parent() const { return parent_; }

	/**
	 * Set the parent folder for this folder.
	 * @param parent Pointer to the parent folder
	 */
	void set_parent(Folder *parent) { parent_ = parent; }

	/**
	 * Get the retained parent folder reference.
	 * @return Shared pointer to retained parent, or nullptr
	 */
	std::shared_ptr<Folder> retained_folder() const { return retained_folder_; }

	/**
	 * Retain a reference to the parent folder hierarchy.
	 * Ensures parent folders stay alive while this folder exists.
	 */
	void retain_folder();

	/**
	 * Release all contained files and folders recursively.
	 * Clears all references to contained items.
	 */
	void release();

	/**
	 * Get the full path from root to this folder.
	 * @return Vector of folders from root to this folder
	 */
	std::vector<std::shared_ptr<Folder>> path();
};