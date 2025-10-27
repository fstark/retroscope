#pragma once

#include <memory>
#include <vector>
#include <string>

// Forward declarations
class Disk;
class File;
class Folder;

/**
 * Abstract base class for implementing the Visitor pattern on filesystem structures.
 * Provides hooks for visiting files and folders in a hierarchical filesystem.
 * Implementations can override specific methods to perform operations during traversal.
 */
class file_visitor_t
{
public:
	virtual ~file_visitor_t() = default;
	
	/**
	 * Called before visiting any files or folders on a disk.
	 * @param disk Shared pointer to the disk being visited
	 */
	virtual void pre_visit(std::shared_ptr<Disk> disk);
	
	/**
	 * Called after visiting all files and folders.
	 */
	virtual void post_visit();
	
	/**
	 * Called when visiting a file.
	 * @param file Shared pointer to the file being visited
	 */
	virtual void visit_file(std::shared_ptr<File> file) = 0;
	
	/**
	 * Called before visiting a folder and its contents.
	 * @param folder Shared pointer to the folder being visited
	 * @return True to continue visiting folder contents, false to skip
	 */
	virtual bool pre_visit_folder(std::shared_ptr<Folder> folder);
	
	/**
	 * Called after visiting a folder and all its contents.
	 * @param folder Shared pointer to the folder that was visited
	 */
	virtual void post_visit_folder(std::shared_ptr<Folder> folder);
};

/**
 * Recursively visit a folder and all its contents using the visitor pattern.
 * @param folder The folder to visit
 * @param visitor The visitor implementation to use
 */
void visit_folder(std::shared_ptr<Folder> folder, file_visitor_t &visitor);

/**
 * Convert a path vector to a human-readable string representation.
 * @param path_vector Vector of folders representing a path
 * @return String representation of the path
 */
std::string path_string(const std::vector<std::shared_ptr<Folder>> &path_vector);