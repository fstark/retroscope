#pragma once

#include <map>
#include <string>
#include <vector>

/**
 * What retroscope couldn't read. Nothing is left out silently: the list is printed at the end,
 * on the error output, so it never mixes with the results.
 */
void not_read(const std::string &where, const std::string &why);

/**
 * Print the list, grouped by reason.
 * @param verbose False to print at most a few places for each reason
 */
void print_not_read(bool verbose);
