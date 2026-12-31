#include "report.h"

#include <format>
#include <iostream>
#include <map>

static std::function<void(const std::string &, const std::string &)> current_listener;
static std::map<std::string, std::vector<std::string>> places_by_reason;

void not_read(const std::string &where, const std::string &why)
{
    if (current_listener)
        current_listener(where, why);
    else
        places_by_reason[why].push_back(where);
}

void listen_to_not_read(std::function<void(const std::string &, const std::string &)> listener)
{
    current_listener = std::move(listener);
}

void print_not_read(bool verbose)
{
    const size_t shown_places = 5;
    for (const auto &[why, places] : places_by_reason)
    {
        std::cerr << std::format("Not read: {} ({})\n", why, places.size());
        size_t count = verbose ? places.size() : std::min(places.size(), shown_places);
        for (size_t i = 0; i < count; i++)
            std::cerr << "    " << places[i] << "\n";
        if (count < places.size())
            std::cerr << std::format("    and {} more, --verbose lists them\n", places.size() - count);
    }
}
