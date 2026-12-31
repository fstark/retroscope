#pragma once

#include <functional>
#include <string>
#include <vector>

/**
 * What retroscope couldn't read. Nothing is left out silently: the list is printed at the end,
 * on the error output, so it never mixes with the results.
 */
void not_read(const std::string &where, const std::string &why);

/**
 * Send what couldn't be read to a function, instead of the list. nullptr to go back to the list.
 */
void listen_to_not_read(std::function<void(const std::string &where, const std::string &why)> listener);

/**
 * Print the list, grouped by reason.
 * @param verbose False to print at most a few places for each reason
 */
void print_not_read(bool verbose);
