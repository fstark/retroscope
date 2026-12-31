#include "archive.h"

#include "file/disk.h"
#include "file/file.h"
#include "file/folder.h"
#include "mfs/mfs_fork.h"
#include "report.h"
#include "utils.h"

#include <algorithm>
#include <cstdlib>
#include <ctime>
#include <filesystem>
#include <fstream>
#include <fcntl.h>
#include <spawn.h>
#include <sys/stat.h>
#include <sys/wait.h>
#include <unistd.h>

extern char **environ;
namespace fs = std::filesystem;

//  Returns the exit code of unar, or -1 if it can't be started
static int run_unar(std::vector<std::string> arguments)
{
    arguments.insert(arguments.begin(), "unar");
    std::vector<char *> raw;
    for (auto &argument : arguments)
        raw.push_back(argument.data());
    raw.push_back(nullptr);

    posix_spawn_file_actions_t actions;
    posix_spawn_file_actions_init(&actions);
    posix_spawn_file_actions_addopen(&actions, 0, "/dev/null", O_RDONLY, 0);
    posix_spawn_file_actions_addopen(&actions, 1, "/dev/null", O_WRONLY, 0);
    posix_spawn_file_actions_addopen(&actions, 2, "/dev/null", O_WRONLY, 0);
    pid_t pid;
    int error = posix_spawnp(&pid, "unar", &actions, nullptr, raw.data(), environ);
    posix_spawn_file_actions_destroy(&actions);
    if (error)
        return -1;
    int status = 0;
    waitpid(pid, &status, 0);
    return WIFEXITED(status) && WEXITSTATUS(status) != 127 ? WEXITSTATUS(status) : -1;
}

bool can_open_archives()
{
    static const bool there = run_unar({"-v"}) == 0;
    return there;
}

//  A new folder for one archive, deleted with this object
class temporary_folder_t
{
    fs::path path_;

public:
    temporary_folder_t()
    {
        std::string name = (fs::temp_directory_path() / "retroscope.XXXXXX").string();
        if (!mkdtemp(name.data()))
            throw std::runtime_error("cannot make a temporary folder");
        path_ = name;
    }
    ~temporary_folder_t()
    {
        std::error_code ignored;
        fs::remove_all(path_, ignored);
    }
    const fs::path &path() const { return path_; }
};

static std::vector<uint8_t> read_all(const fs::path &path)
{
    std::ifstream file(path, std::ios::binary);
    return {std::istreambuf_iterator<char>(file), {}};
}

//  macOS writes "é" as "e" and an accent. The disks, and so all the other names, have one character.
static std::string composed(std::string name)
{
    static const std::vector<std::pair<std::string, std::string>> letters = []
    {
        std::vector<std::pair<std::string, std::string>> result;
        auto add = [&](const std::string &accent, std::initializer_list<std::pair<const char *, const char *>> list)
        {
            for (auto [base, letter] : list)
                result.emplace_back(base + accent, letter);
        };
        add("\u0300", {{"A", "À"}, {"E", "È"}, {"I", "Ì"}, {"O", "Ò"}, {"U", "Ù"}, {"a", "à"}, {"e", "è"}, {"i", "ì"}, {"o", "ò"}, {"u", "ù"}});
        add("\u0301", {{"A", "Á"}, {"E", "É"}, {"I", "Í"}, {"O", "Ó"}, {"U", "Ú"}, {"a", "á"}, {"e", "é"}, {"i", "í"}, {"o", "ó"}, {"u", "ú"}});
        add("\u0302", {{"A", "Â"}, {"E", "Ê"}, {"I", "Î"}, {"O", "Ô"}, {"U", "Û"}, {"a", "â"}, {"e", "ê"}, {"i", "î"}, {"o", "ô"}, {"u", "û"}});
        add("\u0303", {{"A", "Ã"}, {"N", "Ñ"}, {"O", "Õ"}, {"a", "ã"}, {"n", "ñ"}, {"o", "õ"}});
        add("\u0308", {{"A", "Ä"}, {"E", "Ë"}, {"I", "Ï"}, {"O", "Ö"}, {"U", "Ü"}, {"Y", "Ÿ"}, {"a", "ä"}, {"e", "ë"}, {"i", "ï"}, {"o", "ö"}, {"u", "ü"}, {"y", "ÿ"}});
        add("\u030A", {{"A", "Å"}, {"a", "å"}});
        add("\u0327", {{"C", "Ç"}, {"c", "ç"}});
        return result;
    }();
    for (const auto &[two, one] : letters)
        for (size_t at = name.find(two); at != std::string::npos; at = name.find(two, at))
            name.replace(at, two.size(), one);
    std::replace(name.begin(), name.end(), ':', '/'); // the two are swapped on macOS
    return name;
}

static uint32_t mac_date(const struct timespec &time)
{
    //  A Mac keeps its local time, and unar has read it as ours
    struct tm local;
    localtime_r(&time.tv_sec, &local);
    int64_t seconds = int64_t(timegm(&local)) + 2082844800;
    return seconds > 0 && seconds < 0x100000000 ? static_cast<uint32_t>(seconds) : 0;
}

static std::unique_ptr<fork_t> memory_fork(std::vector<uint8_t> bytes)
{
    return bytes.empty() ? nullptr : std::make_unique<mfs_fork_t>(std::move(bytes));
}

//  The resource fork, type and creator are beside the file, in an AppleDouble file
static std::shared_ptr<File> read_file(const std::shared_ptr<Disk> &disk, const fs::path &path, const fs::path &double_path)
{
    const size_t entry_size = 12, header_size = 26;
    std::vector<uint8_t> resources;
    std::string type = "    ", creator = "    ";
    finder_details_t details;
    auto extra = read_all(double_path);
    if (extra.size() >= header_size && be32(extra.data()) == 0x00051607)
    {
        uint16_t count = be16(extra.data() + 24);
        for (size_t i = 0; i < count && header_size + (i + 1) * entry_size <= extra.size(); i++)
        {
            const uint8_t *entry = extra.data() + header_size + i * entry_size;
            uint64_t kind = be32(entry), offset = be32(entry + 4), length = be32(entry + 8);
            if (offset + length > extra.size())
                continue;
            if (kind == 2)
                resources.assign(extra.begin() + offset, extra.begin() + offset + length);
            else if (kind == 9 && length >= 8)
            {
                type = string_from_code(be32(extra.data() + offset));
                creator = string_from_code(be32(extra.data() + offset + 4));
                std::copy_n(extra.begin() + offset, std::min<uint64_t>(length, 32), details.info.begin());
            }
        }
    }

    auto file = std::make_shared<File>(disk, composed(path.filename().string()), type, creator,
                                       memory_fork(read_all(path)), memory_fork(std::move(resources)));
    file->set_finder_details(details);
    struct stat status;
    if (stat(path.c_str(), &status) == 0 || stat(double_path.c_str(), &status) == 0)
#ifdef __APPLE__
        file->set_dates(mac_date(status.st_birthtimespec), mac_date(status.st_mtimespec));
#else
        file->set_dates(0, mac_date(status.st_mtim));
#endif
    return file;
}

static void read_folder(const std::shared_ptr<Disk> &disk, const fs::path &path, const std::shared_ptr<Folder> &folder)
{
    std::vector<fs::directory_entry> entries;
    for (const auto &entry : fs::directory_iterator(path))
        entries.push_back(entry);
    std::sort(entries.begin(), entries.end());

    for (const auto &entry : entries)
    {
        auto name = entry.path().filename().string();
        if (entry.is_symlink())
            continue;
        if (entry.is_directory())
        {
            auto inner = std::make_shared<Folder>(composed(name));
            folder->add_folder(inner);
            read_folder(disk, entry.path(), inner);
        }
        else if (!entry.is_regular_file())
            continue;
        else if (!name.starts_with("._"))
            folder->add_file(read_file(disk, entry.path(), path / ("._" + name)));
        else if (auto data_path = path / name.substr(2); !fs::exists(data_path))
            //  A file without a data fork, as most applications are, only has its companion
            folder->add_file(read_file(disk, data_path, entry.path()));
    }
}

std::shared_ptr<Folder> open_archive(datasource_t &source, const std::string &name, bool is_mac_archive)
{
    if (!can_open_archives())
        return nullptr;

    temporary_folder_t temporary;
    auto archive = temporary.path() / "archive", output = temporary.path() / "files";
    {
        auto block = source.read_block(0, source.size());
        std::ofstream(archive, std::ios::binary).write(static_cast<const char *>(block.data()), block.size());
    }
    fs::create_directory(output);

    std::vector<std::string> arguments = {"-q", "-f", "-D", "-nr", "-nq", "-forks", "hidden", "-p", "", "-o", output.string()};
    if (is_mac_archive)
        arguments.insert(arguments.end(), {"-e", "macintosh"});
    arguments.push_back(archive.string());
    int result = run_unar(arguments);

    auto root = std::make_shared<Folder>(name);
    read_folder(std::make_shared<Disk>(name, source.description()), output, root);
    if (root->files().empty() && root->folders().empty())
        return nullptr;
    if (result != 0)
        not_read(source.description(), "archive opened, but unar says that a part of it is damaged or missing");
    return root;
}
